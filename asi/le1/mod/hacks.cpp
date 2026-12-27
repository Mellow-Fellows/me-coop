// Copyright © 2026 Konstantin Köppe and Dominik König (Mellow Fellows) and contributors (see CONTRIBUTORS)
// SPDX-License-Identifier: LicenseRef-MellowFellows-Noncommercial-1.0
// See LICENSE.md.
#include "hacks.hpp"

#include <algorithm>
#include <cstring>
#include <string>
#include <utility>
#include <vector>

#include "LESDK/Headers.hpp"
#include "common/engine.hpp"
#include "core/base/log.hpp"
#include "core/base/objref.hpp"
#include "core/base/reflect.hpp"
#include "core/base/counters.hpp"
#include "core/ui/biosf.hpp"
#include "core/lockstep/kismet.hpp"
#include "kismet_reach.hpp"
#include "core/lockstep/lockstep.hpp"
#include "net.hpp"
#include "notice.hpp"
#include "recorder_items.hpp"

using namespace mecoop;
using kismet::PathOf;
namespace R = mecoop::record;

namespace hacks {

namespace {

constexpr char kTag[] = "SkillGame";

UFunction* g_showSkill = nullptr;
UFunction* g_initSkill = nullptr;
bool g_installed = false;

struct Own {
    ObjRef<UBioSFPanel> panel;
    ObjRef<UBioSkillGame_Handler> handler;
    bool known = false;
    bool formDue = false;
    bool paused = false;
    bool running = false;
    uint32_t interaction = 0;
    bool mission = false;
    bool objectRead = false;
    ObjRef<ABioArtPlaceable> object;
    int useCase = -1;
    ObjRef<ULevelStreaming> level;
    bool countdownWarned = false;
    bool closing = false;
    bool removeDue = false;
    bool consequence = false;
    std::string why;
};
Own g_own;

struct Show {
    FFrame* frame;
    UBioSFPanel* before;
};
std::vector<Show> g_shows;

struct Partner {
    uint32_t interaction = 0;
    int useCase = -1;
    ObjRef<ULevelStreaming> level;
    bool countdownWarned = false;
    bool cancelDue = false;
    uint8_t code = 0;
    std::string why;
};
Partner g_partners[2];
struct Item {
    uint32_t interaction;
    uint8_t code;
    std::string why;
    int slot = 1;
};
std::vector<Item> g_items;

bool g_session = false;
int g_testCountdown = -1;
bool g_testNoReaction = false;
uint64_t g_modesUntil = 0;
uint64_t g_modesNext = 0;
unsigned g_cancels = 0, g_running = 0, g_pausedForms = 0;
unsigned g_playerCancels[net::kPlayerSlots] = {};

bool Session() {
    return net::HostWithPartner() || net::ClientInSession();
}

ABioPlayerController* BioPc() {
    APlayerController* pc = LocalPlayerController();
    return pc && pc->IsA(ABioPlayerController::StaticClass()) ? static_cast<ABioPlayerController*>(pc) : nullptr;
}

ABioWorldInfo* World() {
    APlayerController* pc = LocalPlayerController();
    return pc && pc->WorldInfo && pc->WorldInfo->IsA(ABioWorldInfo::StaticClass()) ? static_cast<ABioWorldInfo*>(pc->WorldInfo) : nullptr;
}

UMassEffectGuiManager* Gui() {
    UBioSFManager* m = flash::Manager();
    return m && m->IsA(UMassEffectGuiManager::StaticClass()) ? static_cast<UMassEffectGuiManager*>(m) : nullptr;
}

UBioSFPanel* HackPanel() {
    UBioSFPanel* p = flash::FindPanel(kTag);
    return p && !p->bToBeRemoved ? p : nullptr;
}

std::string ModeState() {
    std::string out;
    ABioPlayerController* pc = BioPc();
    USFXGameModeManager* m = pc ? pc->GameModeManager : nullptr;
    out += "mode " + (m ? std::to_string(m->CurrentMode) : std::string("?"));
    USFXGameModeBase* gui = m && m->GameModes.Count() > 7 ? m->GameModes.GetData()[7] : nullptr;
    if (gui && gui->IsA(USFXGameModeGUI::StaticClass())) {
        auto* g = static_cast<USFXGameModeGUI*>(gui);
        out += ", gui active " + std::to_string(g->bIsActive ? 1 : 0) + " [";
        for (unsigned i = 0; i < g->StackedGuis.Count(); ++i) {
            SFXName const& n = g->StackedGuis.GetData()[i];
            out += (i ? " " : "") + std::string(n.GetName() ? n.GetName() : "?");
            if (n.Number) out += "_" + std::to_string(n.Number - 1);
        }
        out += "]";
    }
    if (pc) out += ", ignore move " + std::to_string(pc->bIgnoreMoveInput) + " look " + std::to_string(pc->bIgnoreLookInput);
    if (ABioWorldInfo* w = World()) out += ", players-only " + std::to_string(w->bPlayersOnly ? 1 : 0);
    if (UMassEffectGuiManager* g = Gui()) {
        out += ", saved " + std::to_string(g->m_bGameWasPaused ? 1 : 0) + ", panels [";
        for (unsigned i = 0; i < g->m_lstPanels.Count(); ++i) {
            UBioSFPanel* p = g->m_lstPanels.GetData()[i];
            char const* t = p ? p->nmTag.GetName() : nullptr;
            out += (i ? " " : "") + std::string(t ? t : "?") + (p && p->bToBeRemoved ? "(removing)" : "");
        }
        out += "]";
    }
    return out;
}

void LogModes(char const* when) {
    Log("hacks: modes %s: %s", when, ModeState().c_str());
}

ULevelStreaming* LevelOf(UObject* object) {
    ABioWorldInfo* w = World();
    UObject* level = object;
    while (level && !level->IsA(ULevel::StaticClass())) level = level->Outer;
    for (unsigned i = 0; w && level && i < w->StreamingLevels.Count(); ++i)
        if (ULevelStreaming* l = w->StreamingLevels.GetData()[i]; l && reinterpret_cast<UObject*>(l->LoadedLevel) == level) return l;
    return nullptr;
}

bool LevelLeaves(ObjRef<ULevelStreaming> const& ref) {
    ULevelStreaming* l = ref.Get();
    return l && (!l->bShouldBeVisible || !l->LoadedLevel);
}

int UseCaseOf(ABioArtPlaceable* object) {
    if (!object || !object->m_oBehavior) return -1;
    UBioArtPlaceableBehavior_execGetUseCase_Parms p{};
    CallFunction(object->m_oBehavior, L"GetUseCase", &p, true);
    return p.ReturnValue;
}

char const* ObjectChanged(ABioArtPlaceable* object, int useCaseAtStart, ObjRef<ULevelStreaming> const& level) {
    if (LevelLeaves(level)) return "the hacked object's level is asked out";
    if (!object) return nullptr;
    int const now = UseCaseOf(object);
    if (useCaseAtStart >= 0 && now != useCaseAtStart) return "the hacked object's use changed";
    if (!object->m_oBehavior || !object->m_oBehavior->bActive || object->bTickIsDisabled) return "the hacked object went off";
    return nullptr;
}

std::string FormText(bool known, bool paused) {
    return !known ? "its form unknown (found up)" : paused ? "the paused form (a story countdown runs)" : "a personal hack";
}

void GiveBack(char const* why) {
    ABioWorldInfo* w = World();
    UMassEffectGuiManager* gui = Gui();
    if (!w || !gui) return;
    bool const was = w->bPlayersOnly != 0;
    w->bPlayersOnly = gui->m_bGameWasPaused;
    g_own.running = true;
    ++g_running;
    Log("hacks: our hack runs the world (%s): players-only %d -> %d (the value ShowSkillGame saved); no pause sent, nothing to the partner", why,
        was ? 1 : 0, w->bPlayersOnly ? 1 : 0);
}

void Freeze(char const* why) {
    ABioWorldInfo* w = World();
    if (!w) return;
    w->bPlayersOnly = 1;
    g_own.running = false;
    Log("hacks: our hack holds the world again (%s): players-only on, the game alone's form", why);
}

void Adopt(UBioSFPanel* panel, char const* how) {
    g_own = {};
    g_own.panel = panel;
    UBioSFHandler* h = panel->m_DefaultHandler;
    if (h && h->IsA(UBioSkillGame_Handler::StaticClass())) g_own.handler = static_cast<UBioSkillGame_Handler*>(h);
    bool paused = false, mission = false;
    uint32_t interaction = 0;
    if (net::HostWithPartner()) {
        UBioSkillGame_Handler* handler = g_own.handler.Get();
        if (strcmp(how, "found up")) g_own.formDue = true;
        else if (handler && handler->m_oDependent) g_own.known = true, g_own.paused = HostPausedForm(handler->m_oDependent, "our hack");
        else Log("hacks: WARNING our hack found up has no hacked object on its handler: no form decided, the game's own freeze stands");
    } else if (net::ClientOwnHackForm(&interaction, &paused, &mission)) {
        g_own.known = true, g_own.paused = paused, g_own.interaction = interaction, g_own.mission = mission;
    } else if (net::ClientInSession()) {
        Log("hacks: WARNING our hack panel opened with no host's answer for its form: the game's own freeze stands");
    }
    if (g_own.known && g_own.paused) ++g_pausedForms;
    Log("hacks: our hack panel %s: %s%s; %s", how, g_own.formDue ? "its form at its object's read" : FormText(g_own.known, g_own.paused).c_str(),
        g_own.interaction ? (" (our use " + std::to_string(g_own.interaction) + (g_own.mission ? ", a mission hack)" : ", an object's hack)")).c_str() : "",
        Session() ? "a session" : "no session (the game's own freeze)");
}

void KillGuiTimer(ABioWorldInfo* w, wchar_t const* name) {
    if (!w->TimerList) return;
    UBioTimerList_execKillTimer_Parms p;
    new (&p.i_sTimerName) FString(name);
    CallFunction(w->TimerList, L"KillTimer", &p, true);
    p.i_sTimerName.~FString();
}

void ReleaseOwnGuiMode(ABioPlayerController* pc) {
    USFXGameModeManager* m = pc ? pc->GameModeManager : nullptr;
    if (!m) return;
    USFXGameModeBase* mode = m->GameModes.Count() > 7 ? m->GameModes.GetData()[7] : nullptr;
    if (!mode || !mode->IsA(USFXGameModeGUI::StaticClass())) return Log("hacks: WARNING no GUI mode to give our hack's entries back to");
    auto* gui = static_cast<USFXGameModeGUI*>(mode);
    int own = -1, tag = -1;
    for (unsigned i = 0; i < gui->StackedGuis.Count(); ++i) {
        SFXName const& n = gui->StackedGuis.GetData()[i];
        char const* text = n.GetName();
        if (!text || n.Number != 0) continue;
        if (own < 0 && !strcmp(text, "None")) own = static_cast<int>(i);
        else if (tag < 0 && !strcmp(text, kTag)) tag = static_cast<int>(i);
    }
    USFXGameModeManager_eventDisableMode_Parms p{};
    p.Mode = 7;
    if (own >= 0) p.ModeSpecifier = gui->StackedGuis.GetData()[own];
    for (int i : {std::max(own, tag), std::min(own, tag)})
        if (i >= 0) gui->StackedGuis.Erase(static_cast<unsigned>(i));
    if (gui->StackedGuis.Count()) return LogModes("our hack's GUI entries erased, the mode left to its other users");
    CallFunction(m, L"DisableMode", &p, true);
    LogModes("our hack's GUI mode given back (no other user): the game's DisableMode(7)");
}

void Cancel() {
    g_own.removeDue = false;
    LogModes("before our cancel");
    UBioSFPanel* panel = g_own.panel.Get();
    bool const up = panel && flash::IsOpen(panel) && !panel->bToBeRemoved;
    ABioPlayerController* pc = BioPc();
    if (up) {
        if (ABioWorldInfo* w = World())
            for (wchar_t const* timer : {L"HandleSkillGameButtonTimeout", L"HandleSkillGameDisplayButton"}) KillGuiTimer(w, timer);
        flash::ClosePanel(panel);
        ReleaseOwnGuiMode(pc);
        if (g_own.paused || !g_own.running)
            if (ABioWorldInfo* w = World(); w && Gui()) w->bPlayersOnly = Gui()->m_bGameWasPaused;
    }
    char const* cancel = "none (the host's, or the reload's)";
    UBioSkillGame_Handler* h = g_own.handler.Get();
    if (g_own.consequence && h) {
        UObject* dependent = h->m_oDependent;
        if (dependent && dependent->IsA(UBioSeqAct_SkillGame::StaticClass())) {
            UBioSeqAct_SkillGame_execOnCancel_Parms p{};
            CallFunction(dependent, L"OnCancel", &p, true);
            cancel = "the step's OnCancel";
        } else {
            UBioSkillGame_Handler_eventEndSkillGame_Parms p{};
            p.bCompleted = 0, p.bNoSalvage = 0, p.bGameCanceled = 1;
            CallFunction(h, L"EndSkillGame", &p, true);
            cancel = "EndSkillGame(0, 0, 1)";
        }
    }
    ++g_cancels;
    counters::Add("hacks: our hack cancelled", g_own.why);
    Log("hacks: our hack cancelled (%s): its panel %s, the cancel %s; players-only %d", g_own.why.c_str(), up ? "removed" : "gone already", cancel,
        World() ? World()->bPlayersOnly : -1);
    LogModes("after our cancel");
    g_modesUntil = GetTickCount64() + 10000, g_modesNext = 0;
    g_own = {};
}

void CloseOwn(char const* why, bool consequence, bool now, bool note) {
    if (!g_own.panel.Get() || g_own.closing) return;
    g_own.closing = true, g_own.removeDue = true, g_own.consequence = consequence, g_own.why = why;
    Log("hacks: our hack closes: %s (%s)", why, now ? "now" : "at our next frame start");
    if (note) notice::Interrupted(notice::Personal::Hack);
    if (now) Cancel();
}

void RecordItems() {
    if (g_items.empty() || rec::CurrentUnit()) return;
    std::vector<Item> items = std::move(g_items);
    g_items.clear();
    for (Item const& i : items) {
        R::ScreenCommand item;
        item.screen = R::Screen::CharacterRecord, item.call = R::MenuCall::HackClose, item.command = i.code, item.interaction = i.interaction;
        item.page = static_cast<uint8_t>(i.slot);
        rec::ItemPlace const place = rec::OnScreenCommand(item);
        Log("hacks: player %d's hack (use %u) closed here (%s): its HackClose item %s", i.slot + 1, i.interaction, i.why.c_str(),
            place.recorded ? ("in gap " + std::to_string(place.gap)).c_str() : "not recorded (no records: the player's own load or session's end takes it)");
    }
}

void CancelPartner(int slot, char const* why, uint8_t code, bool consequence) {
    net::PartnerHack p;
    if (!net::HostPlayerHack(slot, &p)) return;
    net::HostCancelPartnerHack(p.slot, why, consequence);
    ++g_playerCancels[slot - 1];
    counters::Add("hacks: a player's hack cancelled", why, "player %d's hack (use %u)", slot + 1, p.interaction);
    g_items.push_back({p.interaction, code, why, slot});
    g_partners[slot - 1] = {};
    RecordItems();
}

}

bool Install() {
    if (g_installed) return true;
    UObject* o = EngineFindObject("SFXGame.MassEffectGuiManager.ShowSkillGame");
    g_showSkill = o && o->IsA(UFunction::StaticClass()) ? static_cast<UFunction*>(o) : nullptr;
    if (!g_showSkill) return Log("hacks: WARNING ShowSkillGame isn't found: no personal hacks"), false;
    UObject* init = EngineFindObject("SFXGame.BioSkillGame_Handler.InitializeSkillGameData");
    g_initSkill = init && init->IsA(UFunction::StaticClass()) ? static_cast<UFunction*>(init) : nullptr;
    if (!g_initSkill) return Log("hacks: WARNING InitializeSkillGameData isn't found: no personal hacks"), false;
    g_installed = true;
    return true;
}

void Uninstall() {
    if (g_own.closing && g_own.removeDue) Cancel();
    else if (g_own.running && g_own.panel.Get()) Freeze("our module unloads: the session ended");
    RecordItems();
    g_own = {}, g_partners[0] = {}, g_partners[1] = {}, g_items.clear(), g_shows.clear(), g_session = false;
    g_installed = false;
}

void OnScriptCall(UObject* self, FFrame* stack) {
    if (!g_installed) return;
    if (stack->Node == g_showSkill) return g_shows.push_back({stack, HackPanel()});
    if (stack->Node != g_initSkill || !g_own.formDue || self != g_own.handler.Raw()) return;
    auto const* p = reinterpret_cast<UBioSkillGame_Handler_eventInitializeSkillGameData_Parms const*>(stack->Locals);
    g_own.formDue = false, g_own.known = true;
    g_own.paused = HostPausedForm(p->oDependent, "our hack");
    if (g_own.paused) ++g_pausedForms;
    LogModes("at our hack's open");
    if (Session() && !g_own.paused) GiveBack("its open in a session");
}

void OnScriptReturn(UObject*, FFrame* stack) {
    if (!g_installed || g_shows.empty() || g_shows.back().frame != stack) return;
    UBioSFPanel* const before = g_shows.back().before;
    g_shows.pop_back();
    UBioSFPanel* const now = HackPanel();
    if (!now || now == before) return;
    Adopt(now, "opened");
    if (Session() && g_own.known && !g_own.paused && !g_own.formDue) GiveBack("its open in a session");
}

void Interrupt(char const* why, uint8_t code, When when) {
    if (!g_installed || !net::HostWithPartner()) return;
    bool const now = when == When::Now;
    bool const ownPaused = g_own.known && g_own.paused;
    if (g_own.panel.Get() && !g_own.closing && !(ownPaused && when == When::Later)) {
        if (when == When::Gone) Log("hacks: our hack left to the game's own close: %s", why);
        else CloseOwn(why, true, now, true);
    }
    for (int slot = 1; slot <= 2; ++slot) {
        net::PartnerHack p;
        if (!net::HostPlayerHack(slot, &p) || (p.paused && when == When::Later)) continue;
        if (when == When::Gone) {
            CancelPartner(slot, why, code, false);
            continue;
        }
        if (now) {
            CancelPartner(slot, why, code, true);
            continue;
        }
        Partner& pr = g_partners[slot - 1];
        if (!pr.cancelDue || pr.interaction != p.interaction) {
            pr.interaction = p.interaction, pr.cancelDue = true, pr.code = code, pr.why = why;
            net::HostHoldPartnerHack(p.slot);
            Log("hacks: player %d's hack (use %u) closes: %s (cancelled at our next frame start)", slot + 1, p.interaction, why);
        }
    }
}

bool HostCountdownRuns() {
    if (g_testCountdown >= 0) return g_testCountdown != 0;
    UMassEffectGuiManager* const gui = Gui();
    UBioSFHandler_DesignerUI* const h = gui ? gui->m_oDUIHandler : nullptr;
    if (!h) return false;
    auto running = [](FBioDUITimerDetails const& t) {
        uint32_t flags = 0;
        memcpy(&flags, reinterpret_cast<uint8_t const*>(&t) + 0x10, sizeof flags);
        return (flags & 0x18u) == 0x18u;
    };
    return running(h->stModalTimer) || running(h->stPassiveTimer);
}

bool HostPausedForm(UObject* hacked, char const* whose) {
    if (HostCountdownRuns()) {
        Log("hacks: %s's form: paused (a story countdown runs)", whose);
        return true;
    }
    if (!hacked || !hacked->IsA(ABioArtPlaceable::StaticClass())) return false;
    UObject* const reaction = kismet::HackUseReaction(static_cast<ABioArtPlaceable*>(hacked));
    if (!reaction) return false;
    if (g_testNoReaction) {
        Log("hacks: test: %s's object %s runs its own Kismet under a hack (%s): taken as not (the plant), personal", whose, PathOf(hacked).c_str(),
            PathOf(reaction).c_str());
        return false;
    }
    Log("hacks: %s's form: paused (its object %s runs its own Kismet under a hack: %s)", whose, PathOf(hacked).c_str(), PathOf(reaction).c_str());
    return true;
}

bool PersonalUp() {
    return g_installed && g_own.running && !g_own.closing && g_own.panel.Get() && HackPanel() == g_own.panel.Raw();
}

bool OwnPausedForm() {
    return g_installed && g_own.known && g_own.paused && !g_own.closing && g_own.panel.Get() && HackPanel() == g_own.panel.Raw();
}

bool OwnsGuiEntry(SFXName const& name, int* unnamedLeft) {
    if (!PersonalUp()) return false;
    char const* text = name.GetName();
    if (text && name.Number == 0 && !strcmp(text, kTag)) return true;
    if (text && name.Number == 0 && !strcmp(text, "None") && *unnamedLeft > 0) return --*unnamedLeft, true;
    return false;
}

ABioArtPlaceable* OwnHackObject() {
    if (!g_own.panel.Get() || g_own.closing) return nullptr;
    UBioSkillGame_Handler* h = g_own.handler.Get();
    UObject* d = h ? h->m_oDependent : nullptr;
    return d && d->IsA(ABioArtPlaceable::StaticClass()) ? static_cast<ABioArtPlaceable*>(d) : nullptr;
}

void FrameStart() {
    if (!g_installed) return;
    g_shows.clear();
    if (g_own.panel.Kept() && !g_own.closing && HackPanel() != g_own.panel.Raw()) {
        Log("hacks: our hack panel closed by its own end (its decision, a game over's or a load's clear)");
        g_own = {};
    }
    if (g_own.formDue && g_own.panel.Get() && !g_own.closing) {
        g_own.formDue = false;
        Log("hacks: WARNING our hack's InitializeSkillGameData didn't come with its open: no form decided, the game's own freeze stands");
    }
    if (g_modesUntil) {
        uint64_t const now = GetTickCount64();
        if (now >= g_modesNext) g_modesNext = now + 1000, LogModes(now >= g_modesUntil ? "10 s after a cancel" : "after a cancel");
        if (now >= g_modesUntil) g_modesUntil = 0;
    }
    if (g_own.closing && g_own.removeDue) Cancel();
    if (!g_own.panel.Kept())
        if (UBioSFPanel* p = HackPanel()) {
            Adopt(p, "found up");
            ABioWorldInfo* w = World();
            g_own.running = Session() && w && !w->bPlayersOnly;
        }
    SessionTick();
    bool const host = net::HostWithPartner();
    for (int slot = 1; slot <= 2; ++slot) {
        Partner& pr = g_partners[slot - 1];
        if (!pr.cancelDue) continue;
        net::PartnerHack p;
        if (host && net::HostPlayerHack(slot, &p) && p.interaction == pr.interaction) {
            std::string const why = pr.why;
            CancelPartner(slot, why.c_str(), pr.code, true);
        } else {
            pr = {};
        }
    }
    RecordItems();
    if (!host) return;
    if (g_own.panel.Get() && !g_own.closing) {
        UBioSkillGame_Handler* h = g_own.handler.Get();
        UObject* d = h ? h->m_oDependent : nullptr;
        if (!g_own.objectRead && d) {
            g_own.objectRead = true;
            if (d->IsA(ABioArtPlaceable::StaticClass())) {
                auto* object = static_cast<ABioArtPlaceable*>(d);
                g_own.object = object, g_own.useCase = UseCaseOf(object), g_own.level = LevelOf(object);
            } else {
                g_own.mission = true, g_own.level = LevelOf(d);
            }
            Log("hacks: our hack is on %s (use case %d; its level %s)", PathOf(d).c_str(), g_own.useCase,
                g_own.level.Kept() ? PathOf(g_own.level.Raw()).c_str() : "the persistent level's");
        }
        if (g_own.objectRead && Session()) {
            if (char const* why = ObjectChanged(g_own.object.Get(), g_own.useCase, g_own.level)) CloseOwn(why, true, true, true);
            else
                for (int slot = 1; slot <= 2; ++slot)
                    if (net::PartnerHack p; net::HostPlayerHack(slot, &p) && p.object && g_own.object.Get() == p.object) {
                        CloseOwn("another player hacks that object already", true, true, true);
                        break;
                    }
        }
        if (g_own.running && !g_own.closing && !g_own.countdownWarned && HostCountdownRuns()) {
            g_own.countdownWarned = true;
            Log("hacks: WARNING a story countdown started under our personal hack: it stays personal (its clock runs through it)");
        }
    }
    for (int slot = 1; slot <= 2; ++slot) {
        Partner& pr = g_partners[slot - 1];
        net::PartnerHack p;
        if (!net::HostPlayerHack(slot, &p)) {
            if (!pr.cancelDue) pr = {};
            continue;
        }
        if (pr.interaction != p.interaction) {
            pr = {};
            pr.interaction = p.interaction, pr.useCase = UseCaseOf(p.object), pr.level = LevelOf(p.mission ? p.step : p.object);
        }
        if (char const* why = ObjectChanged(p.mission ? nullptr : p.object, pr.useCase, pr.level))
            CancelPartner(slot, why, R::kHackCloseObject, true);
        else if (!p.paused && !pr.countdownWarned && HostCountdownRuns()) {
            pr.countdownWarned = true;
            Log("hacks: WARNING a story countdown started under player %d's personal hack (use %u): it stays personal", slot + 1, p.interaction);
        }
    }
}

void SessionTick() {
    if (!g_installed) return;
    bool const s = Session();
    if (s == g_session) return;
    g_session = s;
    if (!s) g_partners[0] = {}, g_partners[1] = {}, g_items.clear();
    if (!g_own.panel.Get() || g_own.closing) return;
    if (!s && g_own.running) Freeze("the session ended with it up");
}

void OnHostItem(R::ScreenCommand const& item, uint32_t gap) {
    if (!g_installed || item.call != R::MenuCall::HackClose) return;
    if (R::PersonalOwner(item) != net::OwnSlot()) return counters::Add("hacks: the host's close of another player's hack passed");
    bool const ours = g_own.panel.Get() && !g_own.closing && g_own.interaction == item.interaction;
    bool const note = item.command != R::kLootCloseGameOver && item.command != R::kHackCloseLoad;
    if (ours) {
        g_own.closing = true, g_own.removeDue = true, g_own.consequence = false;
        g_own.why = "the host's close (code " + std::to_string(item.command) + ")";
        if (note) notice::Interrupted(notice::Personal::Hack);
        Cancel();
    }
    bool const use = net::ClientHackClosed(item.interaction);
    counters::Add("hacks: the host's close of our hack", ours ? "removed" : "closed already");
    Log("hacks: the host's close of our hack (use %u, code %u) at gap %u: our panel %s; our use %s", item.interaction, item.command, gap,
        ours ? "removed" : "closed already", use ? "ended here" : "ended before");
}

bool OwnHacking() {
    return g_installed && HackPanel() != nullptr;
}

void Command(std::string const& arg) {
    if (arg == "test countdown on" || arg == "test countdown off") {
        g_testCountdown = arg == "test countdown on" ? 1 : 0;
        return Log("hacks: test: the countdown answer forced %s (a plant: every hack's form from now)", g_testCountdown ? "on" : "off");
    }
    if (arg == "test reaction off" || arg == "test reaction on") {
        g_testNoReaction = arg == "test reaction off";
        return Log("hacks: test: an object's own Kismet under a hack %s", g_testNoReaction ? "ignored (a plant: such hacks personal)" : "decides again");
    }
    if (arg == "modes") return LogModes("now");
    if (arg == "test countdown auto") {
        g_testCountdown = -1;
        return Log("hacks: test: the countdown answer is the designer timers' own again");
    }
    ABioWorldInfo* w = World();
    Log("hacks: status: own %s%s%s, running %d, closing %d; countdown %d%s; players-only %d; cancels %u, running forms %u, paused forms %u",
        g_own.panel.Get() ? "up, " : "none", g_own.panel.Get() ? FormText(g_own.known, g_own.paused).c_str() : "",
        g_own.interaction ? (", use " + std::to_string(g_own.interaction)).c_str() : "", g_own.running ? 1 : 0, g_own.closing ? 1 : 0,
        HostCountdownRuns() ? 1 : 0, g_testCountdown >= 0 ? " (forced)" : "", w ? w->bPlayersOnly : -1, g_cancels, g_running, g_pausedForms);
    if (net::ClientInSession()) return;
    for (int slot = 1; slot <= net::kPlayerSlots; ++slot) {
        net::PartnerHack p;
        bool const hack = net::HostPlayerHack(slot, &p);
        Log("hacks: status: player %d's hack %s; cancelled by us %u", slot + 1,
            hack ? ("use " + std::to_string(p.interaction) + (p.mission ? " (mission)" : " (object)") + (p.paused ? ", paused form" : ", personal")).c_str() : "none",
            g_playerCancels[slot - 1]);
    }
}

}
