// Copyright © 2026 Konstantin Köppe and Dominik König (Mellow Fellows) and contributors (see CONTRIBUTORS)
// SPDX-License-Identifier: LicenseRef-MellowFellows-Noncommercial-1.0
// See LICENSE.md.
#include "kismetbox.hpp"
#include "loot.hpp"

#include <windows.h>

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <string>
#include <utility>
#include <vector>

#include "LESDK/Headers.hpp"
#include "agree.hpp"
#include "common/engine.hpp"
#include "core/base/log.hpp"
#include "core/session/names.hpp"
#include "core/base/objref.hpp"
#include "core/base/reflect.hpp"
#include "core/ui/biosf.hpp"
#include "core/base/counters.hpp"
#include "core/lockstep/kismet.hpp"
#include "core/lockstep/lockstep.hpp"
#include "msgbox.hpp"
#include "net.hpp"
#include "notice.hpp"
#include "partyselect.hpp"
#include "recorder_items.hpp"
#include "screens.hpp"
#include "text.hpp"
#include "uilock.hpp"

using namespace mecoop;
namespace R = mecoop::record;
using Unit = mecoop::proto::PausedUnit;

namespace kismetbox {

namespace {

UFunction* g_messageInputPressed = nullptr;
UFunction* g_tutorialDismissed = nullptr;
UFunction* g_creditsCommand = nullptr;
UFunction* g_messageBoxUpdate = nullptr;
UClass* g_stepClass = nullptr;
UClass* g_worldClass = nullptr;

struct Box {
    UBioSFPanel* panel = nullptr;
    UBioSFHandler_MessageBox* handler = nullptr;
    UObject* object = nullptr;
    R::UiCloseKind kind = R::UiCloseKind::MessageStep;
};

bool KindOf(UObject* object, char const* function, R::UiCloseKind* kind) {
    if (!object || !g_stepClass || !g_worldClass) return false;
    if (strcmp(function, "MessageInputPressed") == 0 && object->IsA(g_stepClass)) return *kind = R::UiCloseKind::MessageStep, true;
    if (strcmp(function, "TutorialDismissed") == 0 && object->IsA(g_worldClass)) return *kind = R::UiCloseKind::Tutorial, true;
    return false;
}

bool FindBox(Box* out) {
    R::UiCloseKind kind{};
    msgbox::Box b;
    if (!msgbox::FindTop([&kind](UObject* object, char const* function) { return KindOf(object, function, &kind); }, &b)) return false;
    if (out) *out = {b.panel, b.handler, b.object, kind};
    return true;
}

struct ButtonPair {
    int a, b;
};
constexpr ButtonPair kLeavePairs[] = {{173640, 173641}, {184195, 184196}, {166332, 166331}};

int g_testRule = -1;

bool RuleOf(UObject* step, proto::AgreeBoxRule* rule) {
    if (!step || !g_stepClass || !step->IsA(g_stepClass)) return false;
    auto const* m = static_cast<UBioSeqAct_ShowMessage const*>(step);
    if (m->srAButton == 0) return false;
    if (m->srBButton == 0) return *rule = proto::AgreeBoxRule::Ready, true;
    if (g_testRule >= 0) return *rule = static_cast<proto::AgreeBoxRule>(g_testRule), true;
    for (ButtonPair const& p : kLeavePairs)
        if (m->srAButton == p.a && m->srBButton == p.b) return *rule = proto::AgreeBoxRule::ReadyCancel, true;
    return *rule = proto::AgreeBoxRule::Pick, true;
}

bool RuleOfKind(R::UiCloseKind kind, UObject* object, proto::AgreeBoxRule* rule) {
    if (kind == R::UiCloseKind::Tutorial) return *rule = proto::AgreeBoxRule::Ready, true;
    return kind == R::UiCloseKind::MessageStep && RuleOf(object, rule);
}

bool SharedRule(Box const& b, proto::AgreeBoxRule* rule) {
    return RuleOfKind(b.kind, b.object, rule);
}

struct Note {
    bool on = false;
    uint32_t world = 0, pass = 0;
    Unit unit = Unit::None;
    uint32_t box = 0;
    proto::AgreePlace opened;
    bool answered = false;
    bool offSeen = false;
    UFunction* lastFunction = nullptr;
    ObjRef<> lastSelf;
} g_note;
bool g_passPlayersOnly = false;
unsigned g_hostLines = 0, g_offLines = 0;

bool g_due = false;
uint32_t g_duePass = 0;
struct OurBox {
    ObjRef<UBioSFPanel> panel;
    ObjRef<UBioSFHandler_MessageBox> handler;
    ObjRef<> object;
    R::UiCloseKind kind = R::UiCloseKind::MessageStep;
    uint8_t world = 0;
    uint32_t pass = 0;
    uint32_t box = 0;
    proto::AgreePlace opened;
    proto::AgreeBoxRule rule = proto::AgreeBoxRule::Ready;
    bool forgotten = false;
} g_mark;
bool g_applying = false;
unsigned g_ownLines = 0, g_runsLines = 0;
unsigned g_hostAnswers = 0;
struct OurCopy {
    bool known = false;
    uint8_t world = 0;
    uint32_t pass = 0;
    Unit unit = Unit::None;
    Copy state = Copy::None;
} g_copy;
std::vector<OurCopy> g_closed;

struct Credits {
    bool on = false;
    uint8_t world = 0;
    bool endHeld = false;
    bool skipPressed = false;
    uint64_t scrolledUs = 0;
} g_credits;
constexpr uint8_t kCreditScrollComplete = 3, kCreditsCancel = 4;

UBioSFHandler_Credits* CreditsHandler() {
    UBioSFPanel* panel = flash::FindPanel("Credits");
    UBioSFHandler* h = panel && !panel->bToBeRemoved ? panel->m_DefaultHandler : nullptr;
    return h && h->IsA(UBioSFHandler_Credits::StaticClass()) ? static_cast<UBioSFHandler_Credits*>(h) : nullptr;
}

UBioSFPanel* SquadScreen() {
    return partyselect::Screen();
}

proto::AgreeBox KeyOf(uint8_t world, uint32_t pass, uint32_t box) {
    return {proto::AgreeBoxKind::StoryBox, world, pass, box};
}

int g_testKeyShift = 0;

proto::AgreeBox OurKey() {
    return KeyOf(g_mark.world, static_cast<uint32_t>(static_cast<int64_t>(g_mark.pass) + g_testKeyShift), g_mark.box);
}

bool MarkBox(Box const& b, uint8_t world, uint32_t pass, uint32_t box, proto::AgreePlace opened, char const* how) {
    proto::AgreeBoxRule rule{};
    if (!SharedRule(b, &rule)) {
        Log("kismetbox: WARNING our box from pass %u (%s, %s; context %d)%s has no rule both players answer it by: not marked", pass,
            R::UiCloseName(b.kind), kismet::PathOf(b.object).c_str(), b.handler->nInputCallbackContext, how);
        net::Diverged("our copy of the host's box has no rule both players answer it by");
        return false;
    }
    uilock::MarkShared(b.panel, agree::BoxCatch());
    g_mark = {};
    g_mark.panel = b.panel, g_mark.handler = b.handler, g_mark.object = b.object, g_mark.kind = b.kind, g_mark.world = world, g_mark.pass = pass;
    g_mark.box = box, g_mark.opened = opened, g_mark.rule = rule;
    if (rule == proto::AgreeBoxRule::Pick)
        Log("kismetbox: our box from pass %u marked (%s, %s; context %d)%s: shared for both players' pick (its key %u/%u/%u, rule %s): the "
            "button both pick answers it, by the host's answer",
            pass, R::UiCloseName(b.kind), kismet::PathOf(b.object).c_str(), b.handler->nInputCallbackContext, how, world, pass, box, proto::AgreeBoxRuleName(rule));
    else
        Log("kismetbox: our box from pass %u marked (%s, %s; context %d)%s: shared for the ready check (its key %u/%u/%u, rule %s): %s, "
            "by the host's answer",
            pass, R::UiCloseName(b.kind), kismet::PathOf(b.object).c_str(), b.handler->nInputCallbackContext, how, world, pass, box, proto::AgreeBoxRuleName(rule),
            rule == proto::AgreeBoxRule::ReadyCancel ? "both players' Yes answers it, either No cancels" : "both players' OK closes it");
    return true;
}

void ForgetReady(char const* why) {
    if (!g_mark.panel.Kept() || g_mark.forgotten) return;
    Log("kismetbox: our box from pass %u's ready check forgotten without the host's answer (%s)", g_mark.pass, why);
    agree::BoxMissing(OurKey(), why);
    g_mark.forgotten = true;
}

bool PlayersOnlyNow() {
    APlayerController* pc = LocalPlayerController();
    return pc && pc->WorldInfo && pc->WorldInfo->bPlayersOnly;
}

bool NotedUp() {
    return g_note.unit == Unit::Box ? FindBox(nullptr) : g_note.unit == Unit::Screen && SquadScreen();
}

std::string ExeFrames() {
    void* frames[40];
    USHORT const count = RtlCaptureStackBackTrace(1, 40, frames, nullptr);
    auto* base = reinterpret_cast<BYTE*>(GetModuleHandleW(nullptr));
    auto* nt = reinterpret_cast<IMAGE_NT_HEADERS64*>(base + reinterpret_cast<IMAGE_DOS_HEADER*>(base)->e_lfanew);
    std::string text;
    for (USHORT i = 0; i < count; ++i) {
        auto* a = static_cast<BYTE*>(frames[i]);
        if (a < base || a >= base + nt->OptionalHeader.SizeOfImage) continue;
        char buf[24];
        snprintf(buf, sizeof buf, " 0x%llx", static_cast<unsigned long long>(a - base));
        text += buf;
    }
    return text.empty() ? " none" : text;
}

void WatchOff(UObject* self, UFunction* function) {
    bool const on = PlayersOnlyNow();
    if (on) g_note.offSeen = false;
    if (on || g_note.offSeen) {
        if (function) g_note.lastFunction = function, g_note.lastSelf = self;
        return;
    }
    g_note.offSeen = true;
    if (NotedUp())
        counters::Add("kismetbox: the host's players-only went off with its paused unit up:", g_note.unit == Unit::Box ? "a box" : "the squad screen",
                      "from pass %u", g_note.pass);
    if (NotedUp() && g_offLines++ < 20) {
        UObject* const last = g_note.lastSelf.Held();
        std::string const after = last ? kismet::PathOf(last) : "-", afterFunction = g_note.lastFunction ? kismet::PathOf(g_note.lastFunction) : "-";
        char const* kind = g_note.unit == Unit::Box ? "a box" : "the squad screen";
        if (function)
            Log("kismetbox: the host's players-only went off with its paused unit from pass %u still up (%s), after %s . %s, before %s . %s; the exe's frames:%s",
                g_note.pass, kind, after.c_str(), afterFunction.c_str(), self ? kismet::PathOf(self).c_str() : "-", kismet::PathOf(function).c_str(),
                ExeFrames().c_str());
        else
            Log("kismetbox: the host's players-only went off with its paused unit from pass %u still up (%s), after %s . %s, seen at the frame start; the exe's frames:%s",
                g_note.pass, kind, after.c_str(), afterFunction.c_str(), ExeFrames().c_str());
    }
    if (function) g_note.lastFunction = function, g_note.lastSelf = self;
}

bool BoxUp(UBioSFPanel const* panel) {
    for (UBioSFPanel* p : flash::Panels("MessageBox"))
        if (p == panel && !p->bToBeRemoved) return true;
    return false;
}

bool PressCopy(UBioSFPanel* panel, UBioSFHandler_MessageBox* h, uint8_t button) {
    g_applying = true;
    msgbox::Press(h, button);
    g_applying = false;
    return !uilock::IsMarked(panel) && !BoxUp(panel);
}

Answer AfterMarkedPress(uint8_t world, uint32_t pass, uint32_t next, uint8_t button, proto::AgreePlace opened, char const* at) {
    g_mark = {};
    bool const playersOnly = PlayersOnlyNow();
    if (Box queued; playersOnly && FindBox(&queued)) {
        Log("kismetbox: the host answered our box from pass %u with command %u %s: ours too, and another box of the unit's is up", pass, button, at);
        return MarkBox(queued, world, pass, next, opened, " (the unit's next box: players-only still)") ? Answer::Queued : Answer::Diverged;
    }
    Log("kismetbox: the host answered our box from pass %u with command %u %s: ours too, its box closed (players-only %s)", pass, button, at,
        playersOnly ? "still on" : "off");
    if (g_copy.state == Copy::Held && g_copy.unit == Unit::Box) g_copy.state = Copy::Closed;
    return Answer::Closed;
}

struct ForcedClose {
    ObjRef<> step;
    uint8_t button = 0;
    uint32_t pass = 0;
};
std::vector<ForcedClose> g_forced;

std::vector<ObjRef<>> g_timedReleased;
constexpr float kTimedHeld = 1e-3f;
unsigned g_timedLines = 0;

void PressForced() {
    uilock::Owned owned("a forced end of a host's step");
    std::vector<ForcedClose> forced;
    forced.swap(g_forced);
    for (ForcedClose const& f : forced) {
        UObject* step = f.step.Held();
        msgbox::Box b;
        if (!step || !msgbox::Find([step](UObject* object, char const* function) { return object == step && !strcmp(function, "MessageInputPressed"); }, &b)) {
            Log("kismetbox: our copy of the box whose step the host's pass %u ended is gone before its press (%s)", f.pass, msgbox::BoxesText().c_str());
            continue;
        }
        bool const ours = g_mark.panel.Is(b.panel);
        uint32_t const pass = ours ? g_mark.pass : f.pass, next = g_mark.box + 1;
        uint8_t const world = g_mark.world;
        APlayerController* pc = LocalPlayerController();
        bool const playersOnly = PlayersOnlyNow();
        if (!PressCopy(b.panel, b.handler, f.button)) {
            Log("kismetbox: WARNING our copy of the box whose step the host's pass %u ended stayed up after the host's button %u (%s)", f.pass, f.button,
                msgbox::BoxesText().c_str());
            net::Diverged("our copy of a host's box stayed up after its step's forced end");
            continue;
        }
        if (pc && pc->WorldInfo) pc->WorldInfo->bPlayersOnly = playersOnly;
        char at[64];
        snprintf(at, sizeof at, "at the forced end of its step in pass %u", f.pass);
        if (ours) {
            proto::AgreePlace opened{world, f.pass + 1, 0};
            lockstep::ReplayPlace(&opened.kismetWorld, &opened.gap, &opened.items);
            AfterMarkedPress(world, pass, next, f.button, opened, at);
        } else {
            Log("kismetbox: the host's pass %u ended our copy's step (%s) with its button %u and no answer item: our copy pressed with it", f.pass,
                kismet::PathOf(step).c_str(), f.button);
        }
    }
}

}

bool Install() {
    UObject* step = EngineFindObject("SFXGame.BioSeqAct_ShowMessage.MessageInputPressed");
    UObject* tutorial = EngineFindObject("SFXGame.BioWorldInfo.TutorialDismissed");
    if (!step || !step->IsA(UFunction::StaticClass()) || !tutorial || !tutorial->IsA(UFunction::StaticClass()))
        return Log("kismetbox: WARNING the boxes' input delegates not found (MessageInputPressed %d, TutorialDismissed %d): their answers can't be recorded",
                   step != nullptr, tutorial != nullptr),
               false;
    g_messageInputPressed = static_cast<UFunction*>(step), g_tutorialDismissed = static_cast<UFunction*>(tutorial);
    UObject* update = EngineFindObject("SFXGame.BioSeqAct_ShowMessage.MessageBoxUpdate");
    if (!update || !update->IsA(UFunction::StaticClass()))
        return Log("kismetbox: WARNING BioSeqAct_ShowMessage.MessageBoxUpdate not found: a timed story box can't be held for the host's end"), false;
    g_messageBoxUpdate = static_cast<UFunction*>(update);
    UObject* credits = EngineFindObject("SFXGame.BioSFHandler_Credits.HandleEvent");
    if (!credits || !credits->IsA(UFunction::StaticClass()) || !UBioSFHandler_Credits::StaticClass())
        return Log("kismetbox: WARNING BioSFHandler_Credits.HandleEvent not found: player 2's credits can't be held for the host's end"), false;
    g_creditsCommand = static_cast<UFunction*>(credits);
    g_stepClass = UBioSeqAct_ShowMessage::StaticClass(), g_worldClass = ABioWorldInfo::StaticClass();
    if (!g_stepClass || !g_worldClass)
        return Log("kismetbox: WARNING the boxes' delegate classes not found (BioSeqAct_ShowMessage %d, BioWorldInfo %d)", g_stepClass != nullptr,
                   g_worldClass != nullptr),
               false;
    return true;
}

bool HostPassStarts(bool playersOnly, R::HeldUnit* unit, uint32_t* notedPass) {
    g_passPlayersOnly = playersOnly;
    if (g_credits.on && !CreditsHandler()) g_credits = {}, Log("kismetbox: our credits ended");
    if (!g_note.on) return false;
    if (!NotedUp()) {
        g_note.on = false;
        return false;
    }
    *unit = g_note.unit == Unit::Box ? R::HeldUnit::Box : R::HeldUnit::Screen;
    *notedPass = g_note.pass;
    return true;
}

void HostPassEnded(uint32_t world, uint32_t pass, bool playersOnly) {
    loot::HostPassEnded(playersOnly && !g_passPlayersOnly);
    if (!playersOnly || g_passPlayersOnly) return;
    Box b;
    if (!FindBox(&b)) {
        if (SquadScreen()) {
            g_note = {};
            g_note.on = true, g_note.world = world, g_note.pass = pass, g_note.unit = Unit::Screen;
            counters::Add("kismetbox: the host's paused unit noted:", "the squad screen", "pass %u of world %u", pass, world);
            if (g_hostLines++ < 200)
                Log("kismetbox: the host's pass %u of world %u set players-only with the squad screen up: the paused unit, its accept and answer "
                    "are items", pass, world);
            return;
        }
        if (CreditsHandler()) {
            g_credits = {}, g_credits.on = true, g_credits.world = static_cast<uint8_t>(world);
            Log("kismetbox: the host's pass %u of world %u opened the credits: each game shows its own, no pause of ours is reported while they run", pass,
                world);
            return;
        }
        if (screens::HostLootOpened(world, pass)) return;
        if (screens::HostShopOpened(world, pass)) return;
        if (screens::HostLockerOpened(world, pass)) return;
        if (screens::HostSpecializationOpened(world, pass)) return;
        if (g_hostLines++ < 20)
            Log("kismetbox: the host's pass %u of world %u set players-only with no box of the paused unit's up (%s): its close isn't an item", pass,
                world, msgbox::BoxesText().c_str());
        return;
    }
    g_note = {};
    g_note.on = true, g_note.world = world, g_note.pass = pass, g_note.unit = Unit::Box;
    g_note.opened = {static_cast<uint8_t>(world), pass + 1, 0};
    counters::Add("kismetbox: the host's paused unit noted:", std::string(R::UiCloseName(b.kind)) + " (" + kismet::PathOf(b.object) + ")",
                  "pass %u of world %u, context %d", pass, world, b.handler->nInputCallbackContext);
    if (g_hostLines++ < 200)
        Log("kismetbox: the host's pass %u of world %u set players-only with %s up (%s, context %d): its answer is an item", pass, world,
            R::UiCloseName(b.kind), kismet::PathOf(b.object).c_str(), b.handler->nInputCallbackContext);
}

void OnProcessEvent(UObject* self, UFunction* function, void* parms) {
    if (g_note.on) WatchOff(self, function);
    if (function && function == g_creditsCommand && parms && g_credits.on && !g_applying && lockstep::Driven()) {
        auto* const p = static_cast<UBioSFHandler_Credits_execHandleEvent_Parms*>(parms);
        if (p->nCommand != kCreditScrollComplete && p->nCommand != kCreditsCancel) return;
        if (p->nCommand == kCreditsCancel) g_credits.skipPressed = true;
        else if (!g_credits.scrolledUs) g_credits.scrolledUs = rec::ClockUs64();
        if (!std::exchange(g_credits.endHeld, true))
            Log("kismetbox: our credits' own end (%s) held until the host's end", p->nCommand == kCreditsCancel ? "our skip" : "their scroll's end");
        p->nCommand = 0;
        return;
    }
    if (function && function == g_messageBoxUpdate && self && parms && lockstep::Driven() && self->IsA(g_stepClass)) {
        auto* const step = static_cast<UBioSeqAct_ShowMessage*>(self);
        auto* const p = static_cast<UBioSeqAct_ShowMessage_execMessageBoxUpdate_Parms*>(parms);
        auto released = std::find_if(g_timedReleased.begin(), g_timedReleased.end(), [step](ObjRef<> const& r) { return r.Held() == step; });
        if (released != g_timedReleased.end() && step->m_fRemainingDisplayTime > kTimedHeld) g_timedReleased.erase(released), released = g_timedReleased.end();
        if (step->m_fRemainingDisplayTime - p->fDeltaT > 0) return;
        if (released != g_timedReleased.end()) {
            g_timedReleased.erase(released);
            counters::Add("kismetbox: a timed story box ended by the host's end of its step");
            if (g_timedLines++ < 30) Log("kismetbox: the timed box of %s ends: the host's end of its step released it", kismet::PathOf(step).c_str());
            return;
        }
        if (step->bActive) {
            if (step->m_fRemainingDisplayTime > kTimedHeld) {
                counters::Add("kismetbox: a timed story box's count ran out here, held (its end is the host's)");
                if (g_timedLines++ < 30) Log("kismetbox: the timed box of %s ran out here: held until the host's end of its step", kismet::PathOf(step).c_str());
            }
            p->fDeltaT = 0, step->m_fRemainingDisplayTime = kTimedHeld;
        }
        return;
    }
    if (!function || (function != g_messageInputPressed && function != g_tutorialDismissed) || !self || !parms) return;
    bool const step = function == g_messageInputPressed;
    uint32_t a = 0, y = 0;
    int32_t context = 0;
    if (step) {
        auto const* p = static_cast<UBioSeqAct_ShowMessage_execMessageInputPressed_Parms const*>(parms);
        a = p->bAPressed, context = p->nContext, y = p->bYPressed;
    } else {
        auto const* p = static_cast<ABioWorldInfo_execTutorialDismissed_Parms const*>(parms);
        a = p->bAButtonPressed, context = p->nContext;
    }
    R::UiClose answer;
    answer.kind = step ? R::UiCloseKind::MessageStep : R::UiCloseKind::Tutorial;
    answer.command = y ? msgbox::kY : a ? msgbox::kA : msgbox::kB;
    answer.context = context;
    if (g_note.on && g_note.unit == Unit::Box) {
        proto::AgreeBoxRule rule{};
        if (RuleOfKind(answer.kind, self, &rule))
            agree::OnHostBoxAnswer(KeyOf(static_cast<uint8_t>(g_note.world), g_note.pass, g_note.box), a != 0);
        ++g_note.box;
        g_note.answered = true;
        ++g_hostAnswers;
        rec::OnBoxClose(answer, step ? self : nullptr, g_note.pass);
        uint32_t world = 0, gap = 0, items = 0;
        if (rec::RecordPlace(&world, &gap, &items)) g_note.opened = {static_cast<uint8_t>(world), gap, items};
        return;
    }
    if (g_applying) return;
    if (!lockstep::Driven()) return;
    if (g_mark.panel.Kept() && self == g_mark.object.Held()) {
        Log("kismetbox: WARNING our own answer %u to our copy of the host's box from pass %u (%s, %s, context %d): a divergence", answer.command,
            g_mark.pass, R::UiCloseName(answer.kind), kismet::PathOf(self).c_str(), context);
        ForgetReady("our own answer to our copy of the host's box");
        net::Diverged("player 2's own answer to its copy of the host's box");
        return;
    }
    if (g_ownLines++ < 20)
        Log("kismetbox: our own answer %u to %s (%s, context %d) with no box of ours marked: a box no replayed pass opened, ours as before",
            answer.command, R::UiCloseName(answer.kind), kismet::PathOf(self).c_str(), context);
}

bool HostNotedScreen(uint32_t* pass) {
    if (!g_note.on || g_note.unit != Unit::Screen) return false;
    *pass = g_note.pass;
    return true;
}

bool StepBox(UBioSFPanel* panel) {
    UBioSFHandler_MessageBox* h = msgbox::HandlerOf(panel);
    UObject* object = nullptr;
    char const* function = nullptr;
    R::UiCloseKind kind{};
    return h && msgbox::DelegateOf(h, &object, &function) && KindOf(object, function, &kind);
}

UBioSFPanel* TutorialBox() {
    std::vector<UBioSFPanel*> const panels = flash::Panels("MessageBox");
    for (auto it = panels.rbegin(); it != panels.rend(); ++it) {
        UBioSFPanel* p = *it;
        UBioSFHandler_MessageBox* h = p && !p->bToBeRemoved ? msgbox::HandlerOf(p) : nullptr;
        UObject* object = nullptr;
        char const* function = nullptr;
        R::UiCloseKind kind{};
        if (h && msgbox::DelegateOf(h, &object, &function) && KindOf(object, function, &kind) && kind == R::UiCloseKind::Tutorial) return p;
    }
    return nullptr;
}

UBioSFPanel* HostNotedBox() {
    if (lockstep::Driven() || !g_note.on || g_note.unit != Unit::Box) return nullptr;
    Box b;
    return FindBox(&b) ? b.panel : nullptr;
}

Unit HostPausedUnit(uint8_t* world, uint32_t* pass) {
    if (!g_note.on) return Unit::None;
    *world = static_cast<uint8_t>(g_note.world), *pass = g_note.pass;
    if (g_note.unit == Unit::Box) return FindBox(nullptr) ? Unit::Box : Unit::None;
    return g_note.unit == Unit::Screen && SquadScreen() ? Unit::Screen : Unit::None;
}

unsigned HostBoxAnswers() {
    return g_hostAnswers;
}

void OnReplayPaused(uint32_t pass) {
    g_due = true, g_duePass = pass;
}

bool CreditsRunning() {
    return g_credits.on;
}

void CloseCredits() {
    UBioSFHandler_Credits* h = CreditsHandler();
    if (!h) return Log("kismetbox: the host's credits ended: ours are gone already");
    UBioSFHandler_Credits_execHandleEvent_Parms p{};
    p.nCommand = kCreditsCancel;
    g_applying = true;
    CallFunction(h, L"HandleEvent", &p, true);
    g_applying = false;
    Log("kismetbox: our credits closed at the host's end (their cancel): %s", CreditsHandler() ? "WARNING still up" : "gone");
}

void ClientCreditsTick() {
    if (!g_credits.on) return;
    uint8_t world = 0;
    uint32_t pass = 0;
    if (!lockstep::ReplayedPass(&world, &pass) || world != g_credits.world) return void(g_credits = {});
    bool const skip = std::exchange(g_credits.skipPressed, false);
    if ((!skip && !g_credits.scrolledUs) || !CreditsHandler()) return;
    constexpr uint64_t kScrolledNoteAfterUs = 1000000;
    if (g_credits.scrolledUs && rec::ClockUs64() - g_credits.scrolledUs >= kScrolledNoteAfterUs)
        notice::Answer(text::W(text::Id::WaitingFor, {names::Host()}), text::W(text::GameId::StoryEndsWithTheirCredits), notice::kShortMs, {}, "info");
    else if (skip)
        notice::Answer(text::W(text::Id::WaitingForPlayerToSkip, {names::Host()}), text::W(text::GameId::OnlyHostSkipsCredits, {names::Host()}),
                       notice::kShortMs, {}, "info");
}

void FrameStart() {
    if (lockstep::Driven()) ClientCreditsTick();
    else if (g_credits.on && !net::IsHost()) g_credits = {};
    if (!lockstep::Driven()) {
        g_timedReleased.clear();
        if (g_note.on) WatchOff(nullptr, nullptr);
        if (g_note.on && std::exchange(g_note.answered, false) && !(PlayersOnlyNow() && FindBox(nullptr))) g_note.on = false;
        g_due = false;
        g_forced.clear();
        g_mark = {};
        g_copy = {}, g_closed.clear();
        partyselect::FrameStart();
        return;
    }
    g_note.on = false;
    PressForced();
    if (g_mark.panel.Kept() && !uilock::IsMarked(g_mark.panel.Raw())) {
        uilock::End end{};
        if (!uilock::TakeEnd(g_mark.panel.Raw(), &end)) {
            Log("kismetbox: WARNING our box from pass %u's mark ended with no end kept (a read our frame starts missed): our mark reset", g_mark.pass);
        } else if (end == uilock::End::Unowned && g_mark.forgotten) {
            Log("kismetbox: our box from pass %u went with no decision of the host's: our own answer's, its divergence marked already", g_mark.pass);
        } else if (end == uilock::End::Unowned) {
            Log("kismetbox: WARNING our box from pass %u went with no decision of the host's (%s): a divergence", g_mark.pass, msgbox::BoxesText().c_str());
            ForgetReady("our box went with no decision of the host's");
            net::Diverged("player 2's copy of the host's box went with no decision of the host's");
        } else {
            Log("kismetbox: our box from pass %u went: %s", g_mark.pass, uilock::EndName(end));
        }
        g_mark = {};
        if (g_copy.state == Copy::Held && g_copy.unit == Unit::Box) g_copy.state = Copy::Closed;
    }
    partyselect::FrameStart();
    if (g_copy.state == Copy::Held && g_copy.unit == Unit::Screen && !partyselect::Marked()) g_copy.state = Copy::Closed;
    if (!std::exchange(g_due, false)) return;
    uint8_t world = 0;
    uint32_t replayed = 0;
    lockstep::ReplayedPass(&world, &replayed);
    if (g_copy.known && g_copy.state == Copy::Closed) g_closed.push_back(g_copy);
    g_copy = {};
    g_copy.known = true, g_copy.world = world, g_copy.pass = g_duePass;
    Box b;
    if (FindBox(&b)) {
        g_copy.unit = Unit::Box;
        g_copy.state = MarkBox(b, world, g_duePass, 0, {world, g_duePass + 1, 0}, "") ? Copy::Held : Copy::Missing;
        return;
    }
    if (UBioSFPanel* screen = SquadScreen()) {
        g_copy.unit = Unit::Screen, g_copy.state = Copy::Held;
        return partyselect::Mark(screen, world, g_duePass);
    }
    if (CreditsHandler()) {
        g_copy = {};
        g_credits = {}, g_credits.on = true, g_credits.world = world;
        return Log("kismetbox: our credits up from pass %u: they run until the host's end", g_duePass);
    }
    if (screens::ReplayLootOpened(world, g_duePass)) return void(g_copy = {});
    if (screens::ReplayShopOpened(world, g_duePass)) return void(g_copy = {});
    if (screens::ReplayLockerOpened(world, g_duePass)) return void(g_copy = {});
    if (screens::ReplaySpecializationOpened(world, g_duePass)) return void(g_copy = {});
    g_copy.state = Copy::Missing;
    Log("kismetbox: players-only from pass %u with no box of the paused unit's up here (%s): not marked, the host's pause holds us as before",
        g_duePass, msgbox::BoxesText().c_str());
}

Copy CopyOf(uint8_t world, uint32_t pass, Unit unit, uint32_t opener) {
    if (unit == Unit::Menu) return screens::CopyOf(world, pass, opener);
    std::erase_if(g_closed, [&](OurCopy const& c) { return c.world != world || c.pass < pass; });
    for (OurCopy const& c : g_closed)
        if (c.pass == pass && c.unit == unit) return Copy::Closed;
    if (!g_copy.known || g_copy.world != world || g_copy.pass != pass) return Copy::None;
    if (g_copy.state != Copy::Missing && g_copy.unit != unit) return Copy::Missing;
    return g_copy.state;
}

char const* CopyName(Copy copy) {
    switch (copy) {
        case Copy::None: return "no replayed pass of ours set players-only there";
        case Copy::Held: return "our own copy holds us";
        case Copy::Closed: return "our copy went at the host's answer";
        case Copy::Missing: return "our pass set players-only with no copy of the host's UI up";
    }
    return "?";
}

bool Marked() {
    return lockstep::Driven() && ((g_mark.panel.Kept() && uilock::IsMarked(g_mark.panel.Raw())) || partyselect::Marked() || screens::HoldsUs());
}

bool BoxMarked() {
    return lockstep::Driven() && g_mark.panel.Kept() && uilock::IsMarked(g_mark.panel.Raw());
}

bool HostReadyBox(proto::AgreeBox* key, UBioSFPanel** panel, proto::AgreeBoxRule* rule) {
    if (lockstep::Driven() || !g_note.on || g_note.unit != Unit::Box) return false;
    Box b;
    if (!FindBox(&b) || !SharedRule(b, rule)) return false;
    *key = KeyOf(static_cast<uint8_t>(g_note.world), g_note.pass, g_note.box), *panel = b.panel;
    return true;
}

bool ClientReadyBox(proto::AgreeBox* key, UBioSFPanel** panel, proto::AgreeBoxRule* rule) {
    if (!lockstep::Driven() || !g_mark.panel.Kept() || g_mark.forgotten) return false;
    UBioSFPanel* p = g_mark.panel.Held();
    if (!p || !uilock::IsShared(p)) return false;
    *key = OurKey(), *panel = p, *rule = g_mark.rule;
    return true;
}

proto::AgreePlace HostOpenedAt() {
    return g_note.opened;
}

proto::AgreePlace ClientOpenedAt() {
    return g_mark.opened;
}

void HostReadyWaiting(std::vector<UBioSFPanel*>* out) {
    out->clear();
    if (lockstep::Driven() || !g_note.on || g_note.unit != Unit::Box) return;
    for (UBioSFPanel* p : flash::Panels("MessageBox")) {
        UBioSFHandler_MessageBox* h = msgbox::HandlerOf(p);
        UObject* object = nullptr;
        char const* function = nullptr;
        R::UiCloseKind kind{};
        if (!h || !msgbox::DelegateOf(h, &object, &function) || !KindOf(object, function, &kind)) continue;
        proto::AgreeBoxRule rule{};
        if (SharedRule({p, h, object, kind}, &rule)) out->push_back(p);
    }
}

bool ClientCopyOtherRule(proto::AgreeBox const& key, proto::AgreeBoxRule hostRule, char const** ours) {
    if (!BoxMarked() || !(OurKey() == key) || g_mark.rule == hostRule) return false;
    *ours = proto::AgreeBoxRuleName(g_mark.rule);
    return true;
}

void NoCopy(uint8_t world, uint32_t pass, char const* why) {
    agree::StoryBoxMissing(proto::AgreeBoxKind::StoryBox, world, pass, why);
}

bool ApplyUnitRuns(R::UnitRuns const& runs, uint32_t gap) {
    if (runs.unit == R::HeldUnit::Menu) return screens::ApplyUnitRuns(runs, gap);
    bool const box = runs.unit == R::HeldUnit::Box;
    char const* kind = box ? "a box" : "the squad screen";
    bool const held = box ? BoxMarked() : partyselect::Marked();
    if (!held || !g_copy.known || g_copy.pass != runs.pass) {
        Log("kismetbox: WARNING the host's pass %u runs with its paused unit from pass %u up (%s), and ours %s (our copy from pass %u, %s)", gap, runs.pass,
            kind, !held ? "isn't up and marked" : g_copy.known ? "is another pass's" : "has no pass noted", g_copy.known ? g_copy.pass : 0,
            msgbox::BoxesText().c_str());
        net::Diverged("the host's pass runs with its paused unit up, and our copy of it isn't up");
        return false;
    }
    APlayerController* pc = LocalPlayerController();
    if (!pc || !pc->WorldInfo || !pc->WorldInfo->bPlayersOnly) return true;
    pc->WorldInfo->bPlayersOnly = false;
    counters::Add("kismetbox: the host's pass ran with its paused unit up, our players-only off:", kind, "pass %u from pass %u", gap, runs.pass);
    if (g_runsLines++ < 20)
        Log("kismetbox: the host's pass %u runs with its paused unit from pass %u up (%s): our players-only off, our copy stays up and marked", gap,
            runs.pass, kind);
    return true;
}

bool OnTimedEnd(UObject* step) {
    if (!step || !step->IsA(g_stepClass)) return false;
    auto* const m = static_cast<UBioSeqAct_ShowMessage*>(step);
    if (m->srAButton != 0 || m->srBButton != 0 || m->fDisplayTime <= 0) return false;
    if (m->m_fRemainingDisplayTime > kTimedHeld) m->m_fRemainingDisplayTime = kTimedHeld;
    g_timedReleased.emplace_back(step);
    return true;
}

bool OnForcedEnd(UObject* step, uint8_t button) {
    msgbox::Box b;
    if (!msgbox::Find([step](UObject* object, char const* function) { return object == step && !strcmp(function, "MessageInputPressed"); }, &b))
        return false;
    uint8_t world = 0;
    uint32_t replayed = 0;
    lockstep::ReplayedPass(&world, &replayed);
    g_forced.push_back({step, button, replayed + 1});
    return true;
}

void Command(std::string const& arg) {
    if (arg == "test rule off" || arg == "test rule ready" || arg == "test rule readycancel" || arg == "test rule pick") {
        g_testRule = arg == "test rule off"          ? -1
                     : arg == "test rule ready"       ? static_cast<int>(proto::AgreeBoxRule::Ready)
                     : arg == "test rule readycancel" ? static_cast<int>(proto::AgreeBoxRule::ReadyCancel)
                                                      : static_cast<int>(proto::AgreeBoxRule::Pick);
        if (g_testRule < 0) return Log("kismetbox: test: a two-button message step's rule read from its buttons again");
        return Log("kismetbox: test: every two-button message step read as %s here (a plant: a linked text that went otherwise)",
                   proto::AgreeBoxRuleName(static_cast<proto::AgreeBoxRule>(g_testRule)));
    }
    int shift = 0;
    if (arg == "test keyshift off" || sscanf(arg.c_str(), "test keyshift %d", &shift) == 1) {
        g_testKeyShift = arg == "test keyshift off" ? 0 : shift;
        if (!g_testKeyShift) return Log("kismetbox: test: our copies' keys name their own pass again");
        return Log("kismetbox: test: our copies' keys name a pass %d off their own (a plant: a key derived otherwise than the host's)", g_testKeyShift);
    }
    if (!arg.empty() && arg != "status") return Log("usage: kismetbox [status] | kismetbox test rule ready|readycancel|pick|off | kismetbox test keyshift <n>|off");
    Box b;
    bool const up = FindBox(&b);
    proto::AgreeBoxRule rule{};
    bool const shared = up && SharedRule(b, &rule);
    char const* const ruleText = shared ? proto::AgreeBoxRuleName(rule) : "none";
    if (!lockstep::Driven())
        return Log("kismetbox: status side=host note=%d pass=%u box=%u up=%d rule=%s shared=%d test=%s", g_note.on && g_note.unit == Unit::Box ? 1 : 0, g_note.pass,
                   g_note.box, up ? 1 : 0, ruleText, shared ? 1 : 0, g_testRule < 0 ? "off" : proto::AgreeBoxRuleName(static_cast<proto::AgreeBoxRule>(g_testRule)));
    proto::AgreeBox const key = OurKey();
    Log("kismetbox: status side=p2 marked=%d key=%u/%u/%u up=%d rule=%s shared=%d test=%s", BoxMarked() ? 1 : 0, key.kismetWorld, key.gap, key.item,
        up ? 1 : 0, BoxMarked() ? proto::AgreeBoxRuleName(g_mark.rule) : ruleText, BoxMarked() ? (g_mark.forgotten ? 0 : 1) : (shared ? 1 : 0),
        g_testRule < 0 ? "off" : proto::AgreeBoxRuleName(static_cast<proto::AgreeBoxRule>(g_testRule)));
}

Answer ApplyHostAnswer(R::UiClose const& answer, UObject* op, uint32_t gap, uint32_t item) {
    if (!BoxMarked()) {
        Log("kismetbox: WARNING the host answered %s with command %u at gap %u, and no box of ours is marked (%s)", R::UiCloseName(answer.kind),
            answer.command, gap, msgbox::BoxesText().c_str());
        net::Diverged("the host answered a box its pass opened, and ours isn't marked");
        return Answer::Diverged;
    }
    uint32_t const pass = g_mark.pass;
    uint8_t const world = g_mark.world;
    uint32_t const next = g_mark.box + 1;
    UBioSFPanel* panel = g_mark.panel.Held();
    UBioSFHandler_MessageBox* h = g_mark.handler.Held();
    UObject* object = g_mark.object.Held();
    R::UiCloseKind kind{};
    UObject* bound = nullptr;
    char const* function = nullptr;
    char const* why = nullptr;
    if (!panel || !h || !object || !msgbox::DelegateOf(h, &bound, &function) || bound != object || !KindOf(bound, function, &kind))
        why = "our marked box changed before the host's answer";
    else if (answer.kind != g_mark.kind) why = "our box is of another kind than the host's";
    else if (answer.kind == R::UiCloseKind::MessageStep && op != object) why = "our box is another step's than the host's";
    else if (h->nInputCallbackContext != answer.context) why = "our box has another context than the host's";
    else if (!msgbox::IsButton(answer.command)) why = "the host's answer isn't a box's button";
    if (why) {
        Log("kismetbox: WARNING the host answered %s with command %u (context %d, %s) at gap %u, and ours from pass %u is %s (%s, context %d): %s",
            R::UiCloseName(answer.kind), answer.command, answer.context, op ? kismet::PathOf(op).c_str() : "no step", gap, pass, R::UiCloseName(g_mark.kind),
            object ? kismet::PathOf(object).c_str() : "gone", h ? h->nInputCallbackContext : -1, why);
        net::Diverged(why);
        return Answer::Diverged;
    }
    if (!PressCopy(panel, h, answer.command)) {
        Log("kismetbox: WARNING the host answered our box from pass %u with command %u at gap %u, and ours stayed up (%s)", pass, answer.command, gap,
            msgbox::BoxesText().c_str());
        net::Diverged("our box stayed up after the host's answer");
        return Answer::Diverged;
    }
    char at[32];
    snprintf(at, sizeof at, "at gap %u", gap);
    return AfterMarkedPress(world, pass, next, answer.command, {world, gap, item + 1}, at);
}

}
