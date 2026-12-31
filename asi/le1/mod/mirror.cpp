// Copyright © 2026 Konstantin Köppe and Dominik König (Mellow Fellows) and contributors (see CONTRIBUTORS)
// SPDX-License-Identifier: LicenseRef-MellowFellows-Noncommercial-1.0
// See LICENSE.md.
#include "mirror.hpp"

#include <windows.h>

#include <algorithm>
#include <cstring>
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include "LESDK/Headers.hpp"
#include "common/engine.hpp"
#include "core/base/log.hpp"
#include "agree.hpp"
#include "core/base/objref.hpp"
#include "common/protocol.hpp"
#include "core/ui/biosf.hpp"
#include "core/ui/menu_stream.hpp"
#include "msgbox.hpp"
#include "net.hpp"
#include "text.hpp"
#include "uilock.hpp"
#include "core/ui/wheellook.hpp"

using namespace mecoop;

namespace mirror {

void StartCareer();

namespace {

using menustream::Role;

bool g_menuGone = false;
double g_sinceMs = 0;
bool g_startHeld = false;
UBioSFHandler_NewCharacter* g_handler = nullptr;
unsigned g_clipLogged = 0;
proto::MenuCareer g_character{};
struct Talent {
    int id = 0, title = 0, desc = 0;
};
char const* g_giveUpDue = nullptr;
struct HostList {
    std::string label;
    std::vector<Talent> talents;
    uint64_t at = 0;
};
std::vector<HostList> g_lists;
size_t g_asks = 0;
struct FadeHold {
    bool held = false;
    std::string label;
    void* movie = nullptr;
} g_fade;
flash::Function* g_fadeFn = nullptr;
bool g_inFadeEnd = false;
UFunction* g_updateTalents = nullptr;
int g_talentsLocal = -1;
bool g_haveCharacter = false;
bool g_ended = false;
bool g_endHeld = false;
bool g_ownCall = false;
bool g_started = false;
bool g_gaveUp = false;
bool g_gaveUpInWorld = false;
bool g_testNoCareer = false;
constexpr char kSep = '\x1f';
UFunction* g_optionsEvent = nullptr;
constexpr uint8_t kOptionsExit = 4;
constexpr unsigned char kOptionsCreationMode = 2;
constexpr int kStartBoxA = 153362, kStartBoxB = 153363;
struct StartBox {
    uint32_t followed = 0;
    bool openDue = false;
    ObjRef<UBioSFHandler_MessageBox> handler;
    ObjRef<UBioSFHandler_PCOptions> options;
    proto::AgreeBox key;
    bool up = false;
    bool labelled = false;
    bool exitDue = false;
    bool passing = false;
} g_start;
bool g_followers[net::kPlayerSlots] = {};
uint32_t g_startCount = 0;

constexpr int kModeName = 3, kModeClass = 7, kModeSummary = 14, kForward = 0, kBackward = 1;

std::string AskLabel(flash::Movie const& movie) {
    int const mode = static_cast<int>(movie.Number("_root.guiMode", -1)), dir = static_cast<int>(movie.Number("_root.guiDirection", -1));
    bool const iconic = movie.Bool("_root.bIconicSelected") || movie.Bool("_root.bQuickSelected");
    bool const asks = (dir == kForward && ((mode == kModeName && iconic) || mode == kModeClass)) || (dir == kBackward && mode == kModeSummary && iconic);
    if (!asks) return {};
    std::string const index = std::to_string(static_cast<int>(movie.Number("_root.guiSelection.7", -1)));
    return movie.Text(("_root.classList." + index + ".classLabel").c_str());
}

bool TalentsReached() {
    return g_asks < g_lists.size() && menustream::Taken() >= g_lists[g_asks].at;
}

void OwnFadeEnd(flash::Movie const& movie, flash::Value* result, flash::Value const* args, unsigned count) {
    bool const was = std::exchange(g_inFadeEnd, true);
    movie.Invoke("_root.mecoop_doneFadeOut", result, args, count);
    g_inFadeEnd = was;
}

void FadeEndBody(flash::Movie const& movie, flash::CallParams const& call) {
    if (menustream::Now() == Role::Player && !g_gaveUp && !g_fade.held) {
        std::string const label = AskLabel(movie);
        if (!label.empty() && !TalentsReached()) {
            g_fade.held = true, g_fade.label = label, g_fade.movie = movie.Raw();
            Log("mirror: our creation's page change waits at its fade's end for the host's bonus talents for class %s (its list %zu: %s)", label.c_str(),
                g_asks + 1, g_asks < g_lists.size() ? "here, behind host inputs still queued" : "not here yet");
            return;
        }
    }
    OwnFadeEnd(movie, call.result, call.args, call.count);
}

void WrapCreation() {
    flash::Movie const movie = flash::Movie::Of(flash::FindPanel("NewCharacter"));
    if (!movie || !movie.Defined("_root.doneFadeOut") || movie.Defined("_root.mecoop_doneFadeOut")) return;
    if (!g_fadeFn) g_fadeFn = new flash::Function(&FadeEndBody);
    flash::Value fn;
    movie.Copy("_root.doneFadeOut", "_root.mecoop_doneFadeOut");
    movie.CreateFunction(&fn, g_fadeFn);
    movie.Set("_root.doneFadeOut", fn);
    Log("mirror: our creation movie's doneFadeOut wrapped (the bonus talents' ask at a fade's end: %s)",
        menustream::Now() == Role::Host ? "its list behind our stream's events so far" : "the page change waits for the host's list");
}

bool RunHeldFade() {
    flash::Movie const movie = flash::Movie::Of(flash::FindPanel("NewCharacter"));
    g_fade.held = false;
    if (!movie || movie.Raw() != g_fade.movie || !movie.Defined("_root.mecoop_doneFadeOut")) return false;
    OwnFadeEnd(movie, nullptr, nullptr, 0);
    return true;
}

void UnwrapCreation(char const* why) {
    if (g_fade.held) Log("mirror: our creation's held page change runs (%s): %s", why, RunHeldFade() ? "done" : "its movie is gone");
    flash::Movie const movie = flash::Movie::Of(flash::FindPanel("NewCharacter"));
    if (!movie || !movie.Defined("_root.mecoop_doneFadeOut")) return;
    movie.Copy("_root.mecoop_doneFadeOut", "_root.doneFadeOut");
    movie.Set("_root.mecoop_doneFadeOut", flash::Value());
    Log("mirror: our creation movie's own doneFadeOut back (%s)", why);
}

double NowMs() {
    return static_cast<double>(GetTickCount64());
}

bool InMenuWorld() {
    APlayerController* pc = LocalPlayerController();
    if (!pc) return false;
    std::string name = FullName(pc);
    std::transform(name.begin(), name.end(), name.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return name.find(" entrymenu.") != std::string::npos;
}

void BeginCareer(Role role) {
    menustream::End();
    menustream::Begin(role, 0);
    g_handler = nullptr, g_haveCharacter = false, g_endHeld = false, g_ended = false, g_started = false, g_gaveUp = false;
    g_gaveUpInWorld = false, g_menuGone = false;
    g_sinceMs = NowMs();
    g_startHeld = false;
    g_clipLogged = 0;
    g_lists.clear(), g_asks = 0, g_giveUpDue = nullptr;
    g_fade = {};
    g_start = {};
    Log("mirror: %s the new career's creation", role == Role::Host ? "sending our menus' input for" : "following the host's input in");
}

void End(char const* why) {
    if (menustream::Now() == Role::None) return;
    Log("mirror: ended (%s)", why);
    UnwrapCreation(why);
    menustream::End();
    g_startHeld = false;
    g_giveUpDue = nullptr;
    g_start.openDue = false, g_start.exitDue = false, g_start.up = false;
}

UBioSFHandler_NewCharacter* CreationHandler() {
    if (!g_handler)
        if (UBioSFPanel* panel = flash::FindPanel("NewCharacter"); panel && panel->m_DefaultHandler &&
                                                                   panel->m_DefaultHandler->IsA(UBioSFHandler_NewCharacter::StaticClass()))
            g_handler = static_cast<UBioSFHandler_NewCharacter*>(panel->m_DefaultHandler);
    return g_handler;
}

void GiveUpCreation(char const* why) {
    if (g_gaveUp) return;
    g_gaveUp = true, g_gaveUpInWorld = !InMenuWorld();
    menustream::Stop();
    g_endHeld = false, g_fade = {};
    Log("mirror: WARNING our copy of the host's new career can't follow (%s): out of our creation, we load the host's first save", why);
    if (UBioSFHandler_NewCharacter* handler = CreationHandler(); handler && flash::FindPanel("NewCharacter")) {
        UBioSFHandler_NewCharacter_execHandleEvent_Parms back{};
        back.nCommand = 6;
        g_ownCall = true;
        CallFunction(handler, L"HandleEvent", &back, true);
        g_ownCall = false;
        g_handler = nullptr;
    }
    net::JoinFromHostSave(why);
}

char const* InFlight(std::string const&, UBioSFPanel* p, char const* name) {
    if (p && _stricmp(name, "MessageBox") == 0 && msgbox::HandlerOf(p))
        if (flash::Movie const box = flash::Movie::Of(p); box && !box.Text("_root.sPendingEvent").empty()) return "a box's answer, sent at its fade-out's end";
    return nullptr;
}

bool ReleaseFade() {
    if (!g_fade.held || !TalentsReached()) return false;
    Log("mirror: the host's bonus talents for class %s are here: our creation's held page change runs", g_fade.label.c_str());
    if (!RunHeldFade()) Log("mirror: WARNING our creation's movie is gone: its held page change can't run");
    return true;
}

void CannotFollow(char const* why) {
    g_startHeld = false;
    GiveUpCreation(why);
}

void AfterInputs() {
    if (ReleaseFade()) return;
    if (g_fade.held && (g_startHeld || g_haveCharacter)) {
        Log("mirror: WARNING the host's creation ended without its bonus talents for class %s, which our held page change waits for",
            g_fade.label.c_str());
        g_startHeld = false;
        return GiveUpCreation("the host's bonus talents never came");
    }
    if (g_fade.held) return;
    if (std::exchange(g_startHeld, false)) {
        Log("mirror: the host's inputs before its career start are in: ours starts");
        StartCareer();
    }
}

}

std::string Text(FString const& s) {
    return s.Length() ? ToUtf8(std::wstring_view(*s, s.Length())) : std::string();
}

std::vector<std::string> Split(char const* text, size_t size) {
    std::vector<std::string> parts;
    std::string cur;
    for (size_t i = 0; i < size && text[i]; ++i) {
        if (text[i] == kSep) parts.push_back(cur), cur.clear();
        else cur += text[i];
    }
    return parts;
}

FString Wide(std::string const& s) {
    return FString(FromUtf8(s).c_str());
}

namespace {

bool UpdateTalents(UObject* self, FFrame* stack) {
    std::string const label = stack->Locals ? Text(*reinterpret_cast<FString const*>(stack->Locals)) : std::string();
    size_t const ask = g_asks++;
    UBioSFPanel* const panel = static_cast<UBioSFHandler_NewCharacter*>(self)->oPanel;
    if (!panel) return Log("mirror: WARNING our creation's talent list has no panel"), g_giveUpDue = "our creation's panel is gone", true;
    static std::vector<Talent> const none;
    bool const have = ask < g_lists.size();
    if (have && g_lists[ask].label != label) {
        Log("mirror: WARNING the host's bonus talents %zu are for class %s, our creation asks for class %s", ask + 1, g_lists[ask].label.c_str(),
            label.c_str());
        g_giveUpDue = "the host's creation went another way at its bonus talents";
    } else if (!have && g_inFadeEnd) {
        Log("mirror: WARNING the host's bonus talents for class %s aren't here at our fade's end", label.c_str());
        g_giveUpDue = "the host's bonus talents never came";
    } else if (!have) {
        Log("mirror: the host's bonus talents for class %s aren't here yet at our class page's leave: an empty list until its fade's end", label.c_str());
    }
    std::vector<Talent> const& list = have ? g_lists[ask].talents : none;
    flash::Movie const movie = flash::Movie::Of(panel);
    if (!movie) return Log("mirror: WARNING our creation's talent list has no movie"), g_giveUpDue = "our creation's movie is gone", true;
    flash::Value size(static_cast<int>(list.size()));
    movie.Invoke("_root.createTalentList", nullptr, &size, 1);
    for (size_t i = 0; i < list.size(); ++i) {
        flash::Value const args[4] = {flash::Value(static_cast<int>(i)), flash::Value(list[i].id), flash::Value(list[i].title), flash::Value(list[i].desc)};
        movie.Invoke("_root.populateTalentChoice", nullptr, args, 4);
    }
    if (have) Log("mirror: our talent page built from the host's bonus talents for class %s: %zu", label.c_str(), list.size());
    return true;
}

}

void OnScriptReturn(UObject*, FFrame* stack) {
    if (menustream::Now() != Role::Host || !g_updateTalents || stack->Node != g_updateTalents || !stack->Locals) return;
    auto const* locals = reinterpret_cast<uint8_t const*>(stack->Locals);
    std::string const label = Text(*reinterpret_cast<FString const*>(locals));
    TArray<FUnlockedBonusTalentInfo> const& list = *reinterpret_cast<TArray<FUnlockedBonusTalentInfo> const*>(locals + g_talentsLocal);
    std::string text = label + kSep;
    for (FUnlockedBonusTalentInfo const& t : list)
        text += std::to_string(t.nBonusTalentID) + kSep + std::to_string(t.srTitle) + kSep + std::to_string(t.srDesc) + kSep;
    text += '\x1e';
    if (text.size() > proto::kMaxCareerText) return Log("mirror: WARNING our bonus talents for class %s not sent: too long (%zu)", label.c_str(), text.size());
    proto::MenuTalents m{};
    m.text = std::move(text);
    if (g_inFadeEnd) menustream::Flush();
    net::SendMenu(m);
    Log("mirror: our bonus talents for class %s sent: %u", label.c_str(), static_cast<unsigned>(list.Count()));
}

void OnHostMenuTalents(proto::MenuTalents const& m) {
    if (menustream::Now() != Role::Player || g_gaveUp) return;
    std::string label, field;
    std::vector<std::string> fields;
    for (char const c : m.text) {
        if (c == kSep) fields.push_back(field), field.clear();
        else if (c == '\x1e') {
            if (fields.empty()) continue;
            HostList& list = g_lists.emplace_back();
            list.label = fields[0], list.at = menustream::Received();
            for (size_t i = 1; i + 2 < fields.size(); i += 3)
                list.talents.push_back({std::atoi(fields[i].c_str()), std::atoi(fields[i + 1].c_str()), std::atoi(fields[i + 2].c_str())});
            fields.clear();
        } else field += c;
    }
}

void OnCreationCommand(UObject* self, UBioSFHandler_NewCharacter_execHandleEvent_Parms const* parms) {
    g_handler = static_cast<UBioSFHandler_NewCharacter*>(self);
    if (menustream::Now() != Role::Host || (parms->nCommand != 3 && parms->nCommand != 5)) return;
    proto::MenuCareer m{};
    m.command = parms->nCommand;
    m.male = g_handler->m_bMaleSelected != 0;
    m.templ = g_handler->m_nCurrentTemplate;
    std::string text;
    for (unsigned i = 0; i < parms->lstArguments.Count(); ++i) text += Text(parms->lstArguments.GetData()[i]) + kSep;
    text += Text(g_handler->m_sMaleName) + kSep + Text(g_handler->m_sFemaleName) + kSep + Text(g_handler->m_sCode) + kSep;
    if (text.size() > proto::kMaxCareerText) return Log("mirror: WARNING our character's data is too long to send");
    m.text = std::move(text);
    menustream::Flush();
    if (g_testNoCareer) return void((g_testNoCareer = false, Log("net test: our character not sent to the client (nocareer)")));
    net::SendMenu(m);
    Log("mirror: our creation ended: its character sent (command %u, %u arguments)", m.command, parms->lstArguments.Count());
}

void EndCreation() {
    if (!g_handler) return Log("mirror: WARNING the host's creation ended; ours isn't known");
    proto::MenuCareer const& m = g_character;
    std::vector<std::string> parts = Split(m.text.data(), m.text.size());
    if (parts.size() < 3) return Log("mirror: WARNING the host's character data is incomplete");
    std::string male = parts[parts.size() - 3], female = parts[parts.size() - 2], code = parts[parts.size() - 1];
    parts.resize(parts.size() - 3);
    g_handler->m_bMaleSelected = m.male ? 1 : 0;
    g_handler->m_nCurrentTemplate = m.templ;
    UBioSFHandler_NewCharacter_execSetCustomName_Parms names{};
    names.sMaleName = Wide(male), names.sFemaleName = Wide(female);
    CallFunction(g_handler, L"SetCustomName", &names, true);
    if (m.command == 5 && !code.empty()) {
        UBioSFHandler_NewCharacter_execApplyNewCode_Parms face{};
        face.sInputCode = Wide(code);
        CallFunction(g_handler, L"ApplyNewCode", &face, true);
    }
    UBioSFHandler_NewCharacter_execHandleEvent_Parms end{};
    end.nCommand = m.command;
    for (auto const& a : parts) end.lstArguments.Add(Wide(a));
    g_ownCall = true;
    CallFunction(g_handler, L"HandleEvent", &end, true);
    g_ownCall = false;
    g_endHeld = false, g_ended = true;
    Log("mirror: our creation ended with the host's character (command %u, %zu arguments)", m.command, parts.size());
}

UBioSFPanel* StartPanel() {
    UBioSFHandler_MessageBox* h = g_start.handler.Held();
    UBioSFPanel* p = h ? h->oPanel : nullptr;
    return p && flash::IsOpen(p) && !p->bToBeRemoved && msgbox::HandlerOf(p) == h ? p : nullptr;
}

void* StartMovie() {
    UBioSFPanel* p = g_start.handler.Kept() ? StartPanel() : nullptr;
    return p ? flash::Movie::Of(p).Raw() : nullptr;
}

void OpenStartBox() {
    UBioSFManager* m = flash::Manager();
    UMassEffectGuiManager* gui = m && m->IsA(UMassEffectGuiManager::StaticClass()) ? static_cast<UMassEffectGuiManager*>(m) : nullptr;
    if (!gui) return Log("mirror: WARNING no GUI manager for the new career's start box: the Accept stays held");
    UMassEffectGuiManager_execCreateMessageBox_Parms made{};
    if (!CallFunction(gui, L"CreateMessageBox", &made, true) || !made.ReturnValue)
        return Log("mirror: WARNING the GUI manager made no box for the new career's start: the Accept stays held");
    std::wstring const ask = text::W(text::GameId::CareerStartAsk);
    UBioSFHandler_MessageBox_execDisplayMessageBoxEx_Parms shown{};
    new (&shown.sGamepadMessage) FString(ask.c_str());
    new (&shown.sPCMessage) FString(ask.c_str());
    shown.stParams.srAText = kStartBoxA, shown.stParams.srBText = kStartBoxB;
    bool const ok = CallFunction(made.ReturnValue, L"DisplayMessageBoxEx", &shown, true);
    shown.sGamepadMessage.~FString(), shown.sPCMessage.~FString();
    if (!ok) return Log("mirror: WARNING the new career's start box didn't show: the Accept stays held");
    g_start.handler = made.ReturnValue, g_start.labelled = false;
    if (!StartPanel()) return g_start.handler = nullptr, Log("mirror: WARNING the new career's start box showed no panel: the Accept stays held");
    g_start.up = true;
    Log("mirror: the new career's start box %u is up: every player answers it (Begin, or Not yet)", g_start.key.item);
}

bool PressStartBox(UBioSFPanel* panel, bool a) {
    flash::Movie const movie = flash::Movie::Of(panel);
    if (!movie || !movie.Bool(a ? "_root.bAIsValidInput" : "_root.bBIsValidInput")) return false;
    flash::Value result;
    return movie.Invoke(a ? "aOnPress" : "bOnPress", &result);
}

void RunOptionsExit() {
    UBioSFHandler_PCOptions* h = g_start.options.Held();
    if (!h || !h->oPanel || !flash::IsOpen(h->oPanel)) return Log("mirror: WARNING our Options screen is gone: its exit isn't run");
    UBioSFHandler_PCOptions_execHandleEvent_Parms exit{};
    exit.nCommand = kOptionsExit;
    g_start.passing = true;
    CallFunction(h, L"HandleEvent", &exit, true);
    g_start.passing = false;
    g_start.options = nullptr;
}

void StartBoxFrame() {
    if (g_start.openDue && !(menustream::Now() == Role::Host && menustream::ButtonDown())) g_start.openDue = false, OpenStartBox();
    UBioSFPanel* const panel = g_start.up ? StartPanel() : nullptr;
    if (g_start.up && !panel) {
        g_start.up = false;
        Log("mirror: the new career's start box %u closed with no answer of the check: we stay on the Options screen", g_start.key.item);
    }
    if (panel && !g_start.labelled) {
        flash::Movie const movie = flash::Movie::Of(panel);
        if (movie && !movie.Text("_root.sAButtonText").empty()) {
            std::string const ask = text::U(text::GameId::CareerStartAsk), a = text::U(text::GameId::CareerStartBegin), b = text::U(text::GameId::CareerStartNotYet);
            movie.Set("_root.sAButtonText", flash::Value(a.c_str()));
            movie.Set("_root.sBButtonText", flash::Value(b.c_str()));
            movie.Set("_root.sGamepadMessage", flash::Value(ask.c_str()));
            movie.Set("_root.sPCMessage", flash::Value(ask.c_str()));
            flash::Value pad(movie.Bool("_root.bUsingGamepad"));
            movie.Invoke("_root.RefreshButtonHelp", nullptr, &pad, 1);
            g_start.labelled = true;
            Log("mirror: the new career's start box shows: %s [%s] [%s]", ask.c_str(), a.c_str(), b.c_str());
        }
    }
    if (std::exchange(g_start.exitDue, false)) {
        Log("mirror: every player began: our Options screen exits (the new career starts)");
        RunOptionsExit();
    }
}

void StartCareer() {
    if (g_gaveUp) return;
    if (!CreationHandler()) return GiveUpCreation("the host's new career started; our character creation isn't known");
    if (!g_haveCharacter) return GiveUpCreation("the host's new career started before its character came");
    if (!g_ended) Log("mirror: our creation didn't reach its end: it ends with the host's character now"), EndCreation();
    if (UBioSFPanel* box = g_start.up ? StartPanel() : nullptr) g_start.up = false, PressStartBox(box, true), Log("mirror: our start box closes: the host's career started");
    if (g_start.options.Held()) RunOptionsExit();
    net::CareerStart();
    Log("mirror: the host's new career started: ours starts");
    alignas(16) unsigned char none[16] = {};
    g_ownCall = true;
    CallFunction(g_handler, L"StartNewGameEx", none, true);
    g_ownCall = false;
    g_started = true;
}

UFunction* g_startNewCareer = nullptr;
UFunction* g_creationCommand = nullptr;
UFunction* g_startNewGameEx = nullptr;

void OnProcessEvent(UObject* self, UFunction* function, void* parms) {
    UFunction* const startNewCareer = g_startNewCareer;
    UFunction* const creationCommand = g_creationCommand;
    if (!parms || !self || !function) return;
    if (function == creationCommand) return OnCreationCommand(self, static_cast<UBioSFHandler_NewCharacter_execHandleEvent_Parms*>(parms));
    if (function != startNewCareer) return;
    if (static_cast<UBioSFHandler_MainMenu_execHandleEvent_Parms*>(parms)->nCommand != 1) return;
    session::LobbyInfo lobby = net::Lobby();
    if (!lobby.hosting || !lobby.partner || menustream::Now() != Role::None) return;
    BeginCareer(Role::Host);
    for (int slot = 1; slot <= net::kPlayerSlots; ++slot) g_followers[slot - 1] = net::PlayerFollowsCreation(slot);
    proto::MenuStart start{proto::MenuKind::NewCareer};
    net::HostPageOptions(&start);
    net::SendMenu(start);
}

template <class Wire>
menustream::Event FromWire(Wire const& m) {
    menustream::Event e;
    static_assert(sizeof e.event == sizeof m.event);
    e.panel = m.panel, e.mouse = m.mouse, e.where = m.where;
    memcpy(e.event, m.event, sizeof e.event);
    return e;
}

template <class Wire>
Wire ToWire(menustream::Event const& e) {
    Wire m{};
    static_assert(sizeof e.event == sizeof m.event);
    m.panel = e.panel, m.mouse = e.mouse, m.where = e.where;
    memcpy(m.event, e.event, sizeof m.event);
    return m;
}

void ToPlayers(menustream::Event const& e) {
    proto::MenuInput m = ToWire<proto::MenuInput>(e);
    m.passes = static_cast<uint8_t>(e.passes), m.from = e.from, m.frame = e.frame;
    net::SendMenu(m);
}

void ToHost(menustream::Event const& e) {
    proto::MenuPartnerInput m = ToWire<proto::MenuPartnerInput>(e);
    m.seen = e.seen;
    net::SendMenu(m);
}

[[maybe_unused]] bool const g_streamGameSet = (menustream::SetGame({
    .ToPlayers = ToPlayers,
    .ToHost = ToHost,
    .OwnSlot = net::OwnSlot,
    .CannotFollow = CannotFollow,
    .Points = [](menustream::Event const& e) {
        proto::MenuPointer m;
        m.panel = e.panel, m.where = e.where;
        net::SendMenu(m);
    },
    .Local = [](void* movie) { return movie == StartMovie(); },
    .WindowActive = flash::WindowActive,
    .BeforeNext = ReleaseFade,
    .InFlight = InFlight,
    .HostWentOn = [] { return g_startHeld; },
}), true);

bool OnMovieEvent(void* movie, void const* event) {
    return menustream::OnMovieEvent(movie, event);
}

UFunction* StartNewGameEx() {
    return g_startNewGameEx;
}

UFunction* CreationCommand() {
    return g_creationCommand;
}

bool Install() {
    g_startNewCareer = UObject::FindObject<UFunction>(L"Function SFXGame.BioSFHandler_MainMenu.HandleEvent");
    g_creationCommand = UObject::FindObject<UFunction>(L"Function SFXGame.BioSFHandler_NewCharacter.HandleEvent");
    g_startNewGameEx = UObject::FindObject<UFunction>(L"Function SFXGame.BioSFHandler_NewCharacter.StartNewGameEx");
    g_updateTalents = UObject::FindObject<UFunction>(L"Function SFXGame.BioSFHandler_NewCharacter.UpdateBonusTalentList");
    g_optionsEvent = UObject::FindObject<UFunction>(L"Function SFXGame.BioSFHandler_PCOptions.HandleEvent");
    g_talentsLocal = -1;
    for (UField* f = g_updateTalents ? g_updateTalents->Children : nullptr; f; f = f->Next)
        if (f->IsA(UProperty::StaticClass()) && f->Name == SFXName(L"aUnlockedBonusTalentInfo", 0))
            g_talentsLocal = static_cast<UProperty*>(f)->Offset;
    if (g_updateTalents && g_talentsLocal < 0) Log("mirror: WARNING UpdateBonusTalentList has no local aUnlockedBonusTalentInfo");
    return menustream::Ready() && g_startNewCareer && g_creationCommand && g_startNewGameEx && g_updateTalents && g_talentsLocal >= 0 && g_optionsEvent;
}

void OnScriptCall(UObject* self, FFrame* stack) {
    if (menustream::Now() != Role::Host || stack->Node != StartNewGameEx()) return;
    g_handler = static_cast<UBioSFHandler_NewCharacter*>(self);
    menustream::Flush();
    proto::MenuStart start{proto::MenuKind::CareerStart};
    net::HostPageOptions(&start);
    net::SendMenu(start);
    net::CareerStart();
    Log("mirror: our new career starts");
}

bool ScriptOverride(UObject* self, FFrame* stack, void*) {
    if (menustream::Now() != Role::None && !g_gaveUp && !g_start.passing && g_optionsEvent && stack->Node == g_optionsEvent && stack->Locals &&
        *reinterpret_cast<uint8_t const*>(stack->Locals) == kOptionsExit &&
        static_cast<UBioSFHandler_PCOptions*>(self)->m_nGuiMode == kOptionsCreationMode) {
        g_start.options = static_cast<UBioSFHandler_PCOptions*>(self);
        if (menustream::Now() == Role::Player) return Log("mirror: the Options screen's Accept held: the career starts with the host's, once every player began"), true;
        if (g_start.up || g_start.openDue) return Log("mirror: the Options screen's Accept again while our start box is up: nothing more"), true;
        g_start.key = {};
        g_start.key.kind = proto::AgreeBoxKind::CareerStart, g_start.key.item = ++g_startCount;
        g_start.openDue = true;
        Log("mirror: the Options screen's Accept (%u in this hosting) held: every player answers our start box first", g_startCount);
        return true;
    }
    if (menustream::Now() != Role::Player || g_ownCall) return false;
    if (stack->Node == g_updateTalents && g_updateTalents) return UpdateTalents(self, stack);
    if (stack->Node == CreationCommand() && stack->Locals) {
        uint8_t command = *reinterpret_cast<uint8_t const*>(stack->Locals);
        if (command != 3 && command != 5) return false;
        if (g_ended) return true;
        g_handler = static_cast<UBioSFHandler_NewCharacter*>(self);
        if (g_haveCharacter) EndCreation();
        else g_endHeld = true, Log("mirror: our creation's end waits for the host's character");
        return true;
    }
    if (stack->Node == StartNewGameEx()) {
        Log("mirror: our creation's Accept; our new career starts with the host's");
        return true;
    }
    return false;
}

void OnHostMenuCareer(proto::MenuCareer const& m) {
    if (menustream::Now() != Role::Player || g_gaveUp) return;
    g_character = m;
    g_haveCharacter = true;
    if (g_endHeld) EndCreation();
}

void OnHostMenuStart(proto::MenuStart const& m) {
    if (m.kind == proto::MenuKind::CareerStart) {
        net::ClientChosenOptions(m);
        net::HostCareerStartArrived();
        if (menustream::Now() != Role::Player && !g_gaveUp) {
            BeginCareer(Role::Player);
            return GiveUpCreation("the host's new career started while we weren't following its creation");
        }
        if (menustream::Now() != Role::Player || g_started) return;
        if (uint64_t const waiting = menustream::Received() - menustream::Taken(); waiting && !g_gaveUp) {
            g_startHeld = true;
            Log("mirror: the host's new career started; ours waits for its %zu inputs still queued for its menu %s", static_cast<size_t>(waiting),
                menustream::NextPanel());
            return;
        }
        return StartCareer();
    }
    UBioSFPanel* menu = flash::FindPanel("MainMenu");
    if (!menu || !menu->m_DefaultHandler) {
        BeginCareer(Role::Player);
        return GiveUpCreation("our main menu isn't open");
    }
    BeginCareer(Role::Player);
    net::ClientPageOptions(m);
    UBioSFHandler_MainMenu_execHandleEvent_Parms parms{};
    parms.nCommand = 1;
    CallFunction(menu->m_DefaultHandler, L"HandleEvent", &parms, true);
    menustream::Opened();
}

void OnHostMenuInput(proto::MenuInput const& m) {
    menustream::Event e = FromWire(m);
    e.passes = static_cast<menustream::Passes>(std::min<uint8_t>(m.passes, 2)), e.from = m.from, e.frame = m.frame;
    menustream::FromHost(e);
}

bool OnPartnerMenuInput(int slot, proto::MenuPartnerInput const& m) {
    menustream::Event e = FromWire(m);
    e.seen = m.seen;
    return menustream::FromPlayer(slot, e);
}

void OnOtherMenuPointer(proto::MenuPointer const& m) {
    menustream::OtherPointer(m.slot, 0, m.panel.c_str(), m.where);
}

void OnPlayerGone(int slot) {
    if (slot >= 1 && slot <= net::kPlayerSlots) g_followers[slot - 1] = false;
    if (!menustream::PlayerGone(slot)) return;
    proto::MenuPointer gone;
    gone.slot = static_cast<uint8_t>(slot);
    net::SendMenu(gone);
}

void OnClipEvent(uint32_t eventId, bool after) {
    if (menustream::Now() == Role::None || after) return;
    if (eventId != 0x400 && eventId != 0x800 && eventId != 0x2000) return;
    if (g_clipLogged < 60) ++g_clipLogged, Log("mirror: a clip's %s ran in a movie (frame start %llu)", eventId == 0x400 ? "onPress" : eventId == 0x800 ? "onRelease" : "onRollOver",
                                   static_cast<unsigned long long>(menustream::Frame()));
}

bool Pointer(unsigned i, CreationPointer* out) {
    menustream::Pointer p;
    if (!menustream::PointerOf(i, &p)) return false;
    if (i == 0) out->rgb = wheellook::kShepardRgb, out->whose = "the host's";
    else out->rgb = wheellook::PlayerRgb(static_cast<int>(i)), out->whose = i == 1 ? "player 2's" : "player 3's";
    out->panel = std::move(p.panel), out->where = std::move(p.where);
    return true;
}

void FrameStart() {
    if (menustream::Now() == Role::None) return;
    if (menustream::Now() == Role::Host) menustream::FrameStart();
    if (menustream::Now() == Role::Player && g_giveUpDue) GiveUpCreation(std::exchange(g_giveUpDue, nullptr));
    if (menustream::Now() != Role::None && !g_gaveUp) WrapCreation();
    if (menustream::Now() == Role::Player) {
        menustream::FrameStart();
        if (!g_gaveUp && menustream::Received() == menustream::Taken()) AfterInputs();
    }
    if (menustream::Now() != Role::None && !g_gaveUp) StartBoxFrame();
    if (menustream::Now() != Role::None && g_gaveUp && (g_start.up || g_start.openDue)) {
        UBioSFPanel* const panel = g_start.up ? StartPanel() : nullptr;
        g_start.up = false, g_start.openDue = false;
        if (panel) PressStartBox(panel, false);
        Log("mirror: our start box %u closed: we gave up on the creation", g_start.key.item);
    }
    bool menu = flash::FindPanel("MainMenu") != nullptr;
    if (!menu) g_menuGone = true;
    session::LobbyInfo lobby = net::Lobby();
    if (g_gaveUp) {
        if (!InMenuWorld()) End(g_gaveUpInWorld ? "given up in a world of ours: the join waits for the host's first save" : "the host's save loaded");
        else if (!lobby.joining) End("the session ended");
        return;
    }
    if (g_menuGone && menu) End("back in the main menu");
    else if (!InMenuWorld()) End("the new career's world");
    else if (menustream::Now() == Role::Host ? !lobby.partner : !lobby.joining) End("the session ended");
}

bool Following() {
    return menustream::Now() == Role::Player;
}

bool GaveUp() {
    return menustream::Now() == Role::Player && g_gaveUp;
}

void Uninstall() {
    UnwrapCreation("the module unloads");
    g_fade = {};
}

void SetTestNoCareer(bool on) {
    if (on == g_testNoCareer) return;
    g_testNoCareer = on;
    Log("net test: our next creation's character %s", on ? "isn't sent to the client" : "is sent as usual");
}

bool Leading() {
    return menustream::Now() == Role::Host;
}

bool PlayerFollows(int slot) {
    return menustream::Now() == Role::Host && slot >= 1 && slot <= net::kPlayerSlots && g_followers[slot - 1] && net::PlayerFollowsCreation(slot);
}

bool HostStartBox(proto::AgreeBox* key, UBioSFPanel** panel, proto::AgreeBoxRule* rule) {
    UBioSFPanel* const p = menustream::Now() == Role::Host && g_start.up ? StartPanel() : nullptr;
    if (!p) return false;
    *key = g_start.key, *panel = p, *rule = proto::AgreeBoxRule::ReadyCancel;
    return true;
}

bool ClientStartBox(proto::AgreeBox* key, UBioSFPanel** panel, proto::AgreeBoxRule* rule) {
    UBioSFPanel* const p = menustream::Now() == Role::Player && !g_gaveUp && g_start.up ? StartPanel() : nullptr;
    if (!p) return false;
    uilock::MarkShared(p, agree::BoxCatch());
    *key = g_start.key, *panel = p, *rule = proto::AgreeBoxRule::ReadyCancel;
    return true;
}

bool CommitStartBox(UBioSFPanel* panel, uint8_t button) {
    bool const a = button == msgbox::kA;
    if (menustream::Now() != Role::Host || !g_start.up || !PressStartBox(panel, a)) return false;
    g_start.up = false;
    proto::AgreeBox const key = g_start.key;
    agree::OnHostBoxAnswer(key, a);
    if (a) g_start.exitDue = true;
    Log("mirror: our start box %u answered %s", key.item, a ? "Begin: the new career starts at our next frame start" : "Not yet: every player stays on the Options screen");
    return true;
}

void FollowStartBox(proto::AgreeBox const& key, proto::AgreeEvent event) {
    if (menustream::Now() != Role::Player || g_gaveUp) return;
    if (event == proto::AgreeEvent::None) {
        if (key.item <= g_start.followed) return;
        g_start.followed = key.item, g_start.key = key, g_start.openDue = true;
        Log("mirror: the host's ready check of its start box %u runs: ours opens at our frame start", key.item);
        return;
    }
    bool const committed = event == proto::AgreeEvent::Committed;
    g_start.followed = std::max(g_start.followed, key.item);
    if (g_start.openDue && key == g_start.key) {
        g_start.openDue = false;
        return Log("mirror: the host's check of its start box %u ended before ours opened (%s)", key.item, committed ? "every player began" : "not yet");
    }
    if (!g_start.up || !(key == g_start.key)) return;
    UBioSFPanel* const panel = StartPanel();
    g_start.up = false;
    if (panel && !PressStartBox(panel, committed)) Log("mirror: WARNING our start box %u took no press: it stays until the game closes it", key.item);
    Log("mirror: the host's check of our start box %u ended: %s", key.item, committed ? "every player began (the career starts with the host's)" : "not yet: we stay on the Options screen");
}

}
