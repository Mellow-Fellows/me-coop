// Copyright © 2026 Konstantin Köppe and Dominik König (Mellow Fellows) and contributors (see CONTRIBUTORS)
// SPDX-License-Identifier: LicenseRef-MellowFellows-Noncommercial-1.0
// See LICENSE.md.
#include "mirror.hpp"

#include <windows.h>

#include <algorithm>
#include <cstring>
#include <deque>
#include <map>
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include "LESDK/Headers.hpp"
#include "common/engine.hpp"
#include "common/log.hpp"
#include "agree.hpp"
#include "common/objref.hpp"
#include "common/protocol.hpp"
#include "flash.hpp"
#include "msgbox.hpp"
#include "net.hpp"
#include "text.hpp"
#include "uilock.hpp"
#include "wheellook.hpp"

using namespace mecoop;

namespace mirror {

void StartCareer();

namespace {

using HandleEventFn = unsigned (*)(void* movie, void const* event);
constexpr size_t kHandleEvent = 0x180;
constexpr int kMouseMove = 1, kMouseDown = 2, kMouseUp = 3, kMouseWheel = 4;
constexpr int kKeyUp = 6, kChar = 13;

bool IsMouse(int type) {
    return type >= kMouseMove && type <= kMouseWheel;
}

bool IsStep(int type) {
    return (type >= kMouseDown && type <= kKeyUp) || type == kChar;
}

int TypeOf(void const* event) {
    return *static_cast<int const*>(event);
}

enum class Role { None, Host, Client };
Role g_role = Role::None;
bool g_menuGone = false;
bool g_injecting = false;
double g_sinceMs = 0;
bool g_startHeld = false;
bool g_waitLogged = false;
char const* g_waitWhy = nullptr;
uint64_t g_frames = 0;
uint64_t g_injectFrame = 0;
int g_logged = 0;
std::deque<proto::MenuInput> g_queue;
proto::MenuInput g_pendingMove{};
bool g_haveMove = false;
UBioSFHandler_NewCharacter* g_handler = nullptr;
struct MenuPointer {
    bool have = false;
    std::string panel;
    float stage[2] = {};
};
MenuPointer g_hostPointer;
MenuPointer g_otherPointers[net::kPlayerSlots];
proto::MenuPartnerInput g_ownMove{};
bool g_haveOwnMove = false;
unsigned g_ownSent = 0, g_ownLogged = 0;
bool g_batchOpen = false;
uint32_t g_batchFrame = 0, g_streamTaken = 0;
uint32_t g_hostFrame = 0;
std::vector<uint8_t> g_streamFrom;
bool g_takingItem = false;
struct Partner {
    MenuPointer pointer;
    bool held = false;
    bool down = false;
};
Partner g_partners[net::kPlayerSlots];
struct PartnerItem {
    int slot = 0;
    proto::MenuPartnerInput m{};
    bool force = false;
    int leads = 0;
};
std::deque<PartnerItem> g_partnerQueue;
uint8_t g_partnerFrom = 0;
std::string g_partnerDropTag;
unsigned g_partnerTaken = 0, g_partnerDropped = 0, g_partnerLogged = 0;
unsigned g_hostMovesHeld = 0;
unsigned g_clipLogged = 0;
uint8_t g_lastMouseFrom = 0;
proto::MenuCareer g_character{};
std::vector<proto::MenuInput> g_outbox;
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
uint64_t g_inputsReceived = 0, g_inputsTaken = 0;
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
    bool mouseDown = false;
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
    return g_asks < g_lists.size() && g_inputsTaken >= g_lists[g_asks].at;
}

void OwnFadeEnd(flash::Movie const& movie, flash::Value* result, flash::Value const* args, unsigned count) {
    bool const was = std::exchange(g_inFadeEnd, true);
    movie.Invoke("_root.mecoop_doneFadeOut", result, args, count);
    g_inFadeEnd = was;
}

void FadeEndBody(flash::Movie const& movie, flash::CallParams const& call) {
    if (g_role == Role::Client && !g_gaveUp && !g_fade.held) {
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
        g_role == Role::Host ? "its list behind our stream's events so far" : "the page change waits for the host's list");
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

void Begin(Role role) {
    g_role = role;
    g_handler = nullptr, g_haveCharacter = false, g_endHeld = false, g_ended = false, g_started = false, g_gaveUp = false;
    g_gaveUpInWorld = false, g_menuGone = false;
    g_sinceMs = NowMs();
    g_logged = 0;
    g_queue.clear();
    g_haveMove = false;
    g_waitLogged = false, g_startHeld = false;
    g_frames = 0, g_injectFrame = 0;
    g_hostPointer = {}, g_haveOwnMove = false, g_ownSent = 0, g_ownLogged = 0;
    for (MenuPointer& p : g_otherPointers) p = {};
    g_batchOpen = false, g_batchFrame = 0, g_streamTaken = 0;
    g_hostFrame = 0, g_streamFrom.clear(), g_takingItem = false;
    for (Partner& p : g_partners) p = {};
    g_partnerQueue.clear(), g_partnerFrom = 0, g_partnerDropTag.clear(), g_partnerTaken = 0, g_partnerDropped = 0, g_partnerLogged = 0, g_hostMovesHeld = 0, g_clipLogged = 0, g_lastMouseFrom = 0;
    g_outbox.clear(), g_lists.clear(), g_asks = 0, g_inputsReceived = 0, g_inputsTaken = 0, g_giveUpDue = nullptr;
    g_fade = {};
    g_start = {};
    Log("mirror: %s the new career's creation", role == Role::Host ? "sending our menus' input for" : "following the host's input in");
}

void End(char const* why) {
    if (g_role == Role::None) return;
    Log("mirror: ended (%s)", why);
    UnwrapCreation(why);
    if (g_role == Role::Host)
        Log("mirror: the players' input our movie took: %u, dropped %u; our own moves held back during their clicks: %u", g_partnerTaken,
            g_partnerDropped, g_hostMovesHeld);
    else Log("mirror: our own input sent to the host: %u", g_ownSent);
    g_role = Role::None;
    g_queue.clear();
    g_haveMove = false;
    g_haveOwnMove = false, g_hostPointer = {};
    for (MenuPointer& p : g_otherPointers) p = {};
    for (Partner& p : g_partners) p = {};
    g_partnerQueue.clear(), g_streamFrom.clear(), g_outbox.clear();
    g_waitLogged = false, g_startHeld = false;
    g_giveUpDue = nullptr;
    g_start.openDue = false, g_start.exitDue = false, g_start.up = false, g_start.mouseDown = false;
}

void FlushMove() {
    if (g_haveMove) g_outbox.push_back(g_pendingMove), g_haveMove = false;
    for (proto::MenuInput const& m : g_outbox) net::SendMenu(m);
    g_outbox.clear();
}

bool Inject(proto::MenuInput const& m) {
    UBioSFPanel* panel = flash::FindPanel(m.panel.c_str());
    void* movie = flash::Movie::Of(panel).Raw();
    if (!movie) return false;
    alignas(8) uint8_t event[sizeof m.event];
    memcpy(event, m.event, sizeof event);
    if (m.mouse) {
        flash::StageTransform const t = flash::Movie(movie).Transform();
        float x = t.sx != 0 ? t.PixelX(m.stage[0]) : 0, y = t.sy != 0 ? t.PixelY(m.stage[1]) : 0;
        memcpy(event + 4, &x, sizeof x);
        memcpy(event + 8, &y, sizeof y);
    }
    g_injecting = true;
    reinterpret_cast<HandleEventFn>((*reinterpret_cast<void***>(movie))[kHandleEvent / 8])(movie, event);
    g_injecting = false;
    if (IsStep(TypeOf(event))) ++g_streamTaken;
    if (m.mouse && m.from == 0) g_hostPointer.have = true, g_hostPointer.panel = m.panel, g_hostPointer.stage[0] = m.stage[0], g_hostPointer.stage[1] = m.stage[1];
    return true;
}

void FlushOwnMove() {
    if (g_haveOwnMove) net::SendMenu(g_ownMove), g_haveOwnMove = false, ++g_ownSent;
}

void ForwardOwn(void* movie, void const* event) {
    if (g_gaveUp) return;
    int const type = TypeOf(event);
    if (!(type >= kMouseMove && type <= kKeyUp) && type != kChar) {
        if (g_ownLogged < 12) ++g_ownLogged, Log("mirror: our own event %d stays ours (a window's own event)", type);
        return;
    }
    UBioSFPanel* focus = flash::FocusPanel();
    if (!focus || flash::Movie::Of(focus).Raw() != movie) {
        if (!IsMouse(type) && g_ownLogged < 12) ++g_ownLogged, Log("mirror: our own key event %d dropped: our focused menu isn't that movie", type);
        return;
    }
    proto::MenuPartnerInput m{};
    char const* tag = focus->nmTag.GetName();
    m.panel = tag ? tag : "";
    memcpy(m.event, event, sizeof m.event);
    m.seen = g_streamTaken;
    if (IsMouse(type)) {
        flash::StageTransform const t = flash::Movie(movie).Transform();
        float x, y;
        memcpy(&x, static_cast<uint8_t const*>(event) + 4, sizeof x);
        memcpy(&y, static_cast<uint8_t const*>(event) + 8, sizeof y);
        m.mouse = true;
        m.stage[0] = t.StageX(x), m.stage[1] = t.StageY(y);
        if (type == kMouseMove) {
            g_ownMove = m, g_haveOwnMove = true;
            return;
        }
    }
    FlushOwnMove();
    net::SendMenu(m);
    ++g_ownSent;
    Log("mirror: our own %s event %d goes to the host (stage %.1f,%.1f, the host's steps seen %u)", m.panel.c_str(), type, m.stage[0], m.stage[1], m.seen);
}

void TakeEvent(void* movie, void const* event, int from) {
    g_partnerFrom = static_cast<uint8_t>(from), g_takingItem = true;
    reinterpret_cast<HandleEventFn>((*reinterpret_cast<void***>(movie))[kHandleEvent / 8])(movie, event);
    g_partnerFrom = 0, g_takingItem = false;
}

bool PartnerInFlight() {
    if (!g_partnerQueue.empty()) return true;
    for (Partner const& p : g_partners)
        if (p.held) return true;
    return false;
}

void TakePartnerItem(PartnerItem const& it) {
    UBioSFPanel* const focus = flash::FocusPanel();
    void* const movie = focus ? flash::Movie::Of(focus).Raw() : nullptr;
    char const* const tag = focus ? focus->nmTag.GetName() : nullptr;
    if (!movie || !tag) return;
    alignas(8) uint8_t event[sizeof it.m.event] = {};
    int const type = TypeOf(it.m.event);
    int const player = it.slot + 1;
    if (_stricmp(tag, it.m.panel.c_str()) != 0) {
        ++g_partnerDropped;
        if (g_partnerDropTag != it.m.panel)
            g_partnerDropTag = it.m.panel,
            Log("mirror: player %d's input into its %s dropped: our menu on top is %s", player, it.m.panel.c_str(), tag);
        return;
    }
    g_partnerDropTag.clear();
    int const step = it.leads ? it.leads : type;
    bool const releases = step == kMouseUp && it.slot && g_partners[it.slot - 1].down;
    if (it.slot && !it.force && !releases && IsStep(step)) {
        for (size_t i = it.m.seen; i < g_streamFrom.size(); ++i) {
            if (g_streamFrom[i] == it.slot) continue;
            ++g_partnerDropped;
            Log("mirror: player %d's %s event %d dropped: it hadn't seen our menu's step %zu yet (seen %u)", player, it.m.panel.c_str(), step, i,
                it.m.seen);
            if (it.leads && !g_partnerQueue.empty() && g_partnerQueue.front().slot == it.slot && TypeOf(g_partnerQueue.front().m.event) == it.leads)
                g_partnerQueue.pop_front();
            if (step == kMouseDown) g_partners[it.slot - 1].held = false;
            return;
        }
    }
    if (it.leads && !g_partnerQueue.empty() && g_partnerQueue.front().slot == it.slot && TypeOf(g_partnerQueue.front().m.event) == it.leads)
        g_partnerQueue.front().force = true;
    memcpy(event, it.m.event, sizeof event);
    if (it.m.mouse) {
        flash::StageTransform const t = flash::Movie(movie).Transform();
        float x = t.sx != 0 ? t.PixelX(it.m.stage[0]) : 0, y = t.sy != 0 ? t.PixelY(it.m.stage[1]) : 0;
        memcpy(event + 4, &x, sizeof x);
        memcpy(event + 8, &y, sizeof y);
    }
    if (it.slot) {
        ++g_partnerTaken;
        if (type == kMouseDown) g_partners[it.slot - 1].down = true;
        if (type == kMouseUp) g_partners[it.slot - 1].down = false;
        if (type != kMouseMove)
            Log("mirror: player %d's %s event %d taken by our movie (stage %.1f,%.1f)", player, it.m.panel.c_str(), type, it.m.stage[0], it.m.stage[1]);
        else if (g_partnerLogged < 12)
            ++g_partnerLogged, Log("mirror: player %d's %s move taken by our movie (stage %.1f,%.1f)", player, it.m.panel.c_str(), it.m.stage[0], it.m.stage[1]);
    } else if (type != kMouseMove) {
        Log("mirror: our own %s event %d taken after a player's click (stage %.1f,%.1f)", it.m.panel.c_str(), type, it.m.stage[0], it.m.stage[1]);
    }
    TakeEvent(movie, event, it.slot);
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
    g_queue.clear(), g_haveMove = false, g_endHeld = false, g_fade = {};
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

char const* InFlight(std::string const& tag) {
    if (g_frames - g_injectFrame <= 1) return "our last injection's processing";
    UBioSFManager* const manager = flash::Manager();
    for (unsigned i = 0; manager && i < manager->m_lstPanels.Count(); ++i) {
        UBioSFPanel* const p = manager->m_lstPanels.GetData()[i];
        char const* const name = p ? p->nmTag.GetName() : nullptr;
        if (!p || p->bToBeRemoved || !name) continue;
        if (_stricmp(name, tag.c_str()) == 0 && (!p->bInitialized || !flash::Movie::Of(p).Raw())) return "the panel's load";
        if (_stricmp(name, "MessageBox") == 0 && msgbox::HandlerOf(p))
            if (flash::Movie const box = flash::Movie::Of(p); box && !box.Text("_root.sPendingEvent").empty()) return "a box's answer, sent at its fade-out's end";
    }
    return nullptr;
}

bool HostWentOn() {
    if (g_startHeld) return true;
    for (size_t i = 1; i < g_queue.size(); ++i)
        if (TypeOf(g_queue[i].event) != kMouseMove) return true;
    return false;
}

void Pump() {
    if (g_gaveUp) return g_queue.clear();
    auto releases = [] {
        if (!g_fade.held || !TalentsReached()) return false;
        Log("mirror: the host's bonus talents for class %s are here: our creation's held page change runs", g_fade.label.c_str());
        if (!RunHeldFade()) Log("mirror: WARNING our creation's movie is gone: its held page change can't run");
        return true;
    };
    while (!g_queue.empty()) {
        if (releases()) return;
        proto::MenuInput const& front = g_queue.front();
        if (g_batchOpen && front.frame != g_batchFrame) return;
        if (Inject(front)) {
            g_batchOpen = true, g_batchFrame = front.frame;
            g_queue.pop_front(), ++g_inputsTaken;
            g_injectFrame = g_frames;
            g_waitLogged = false;
            continue;
        }
        char const* const flight = InFlight(g_queue.front().panel);
        if (!g_waitLogged || (flight && flight != g_waitWhy)) {
            g_waitLogged = true, g_waitWhy = flight;
            Log("mirror: the host's menu %s isn't open here yet: %zu inputs wait for it (in flight here: %s)", g_queue.front().panel.c_str(), g_queue.size(),
                flight ? flight : "nothing yet");
        }
        if (!flight && HostWentOn()) {
            Log("mirror: WARNING the host's menu %s isn't open here and nothing here brings it, the host gone on past it; %zu inputs dropped",
                g_queue.front().panel.c_str(), g_queue.size());
            g_startHeld = false;
            return GiveUpCreation("a menu of the host's never opened here");
        }
        return;
    }
    if (releases()) return;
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
    if (g_role != Role::Host || !g_updateTalents || stack->Node != g_updateTalents || !stack->Locals) return;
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
    if (g_inFadeEnd) FlushMove();
    net::SendMenu(m);
    Log("mirror: our bonus talents for class %s sent: %u", label.c_str(), static_cast<unsigned>(list.Count()));
}

void OnHostMenuTalents(proto::MenuTalents const& m) {
    if (g_role != Role::Client || g_gaveUp) return;
    std::string label, field;
    std::vector<std::string> fields;
    for (char const c : m.text) {
        if (c == kSep) fields.push_back(field), field.clear();
        else if (c == '\x1e') {
            if (fields.empty()) continue;
            HostList& list = g_lists.emplace_back();
            list.label = fields[0], list.at = g_inputsReceived;
            for (size_t i = 1; i + 2 < fields.size(); i += 3)
                list.talents.push_back({std::atoi(fields[i].c_str()), std::atoi(fields[i + 1].c_str()), std::atoi(fields[i + 2].c_str())});
            fields.clear();
        } else field += c;
    }
}

void OnCreationCommand(UObject* self, UBioSFHandler_NewCharacter_execHandleEvent_Parms const* parms) {
    g_handler = static_cast<UBioSFHandler_NewCharacter*>(self);
    if (g_role != Role::Host || (parms->nCommand != 3 && parms->nCommand != 5)) return;
    proto::MenuCareer m{};
    m.command = parms->nCommand;
    m.male = g_handler->m_bMaleSelected != 0;
    m.templ = g_handler->m_nCurrentTemplate;
    std::string text;
    for (unsigned i = 0; i < parms->lstArguments.Count(); ++i) text += Text(parms->lstArguments.GetData()[i]) + kSep;
    text += Text(g_handler->m_sMaleName) + kSep + Text(g_handler->m_sFemaleName) + kSep + Text(g_handler->m_sCode) + kSep;
    if (text.size() > proto::kMaxCareerText) return Log("mirror: WARNING our character's data is too long to send");
    m.text = std::move(text);
    FlushMove();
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
    std::wstring const ask = text::W(text::Id::CareerStartAsk);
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
    if (g_start.openDue && !(g_role == Role::Host && g_start.mouseDown)) g_start.openDue = false, OpenStartBox();
    UBioSFPanel* const panel = g_start.up ? StartPanel() : nullptr;
    if (g_start.up && !panel) {
        g_start.up = false;
        Log("mirror: the new career's start box %u closed with no answer of the check: we stay on the Options screen", g_start.key.item);
    }
    if (panel && !g_start.labelled) {
        flash::Movie const movie = flash::Movie::Of(panel);
        if (movie && !movie.Text("_root.sAButtonText").empty()) {
            std::string const ask = text::U(text::Id::CareerStartAsk), a = text::U(text::Id::CareerStartBegin), b = text::U(text::Id::CareerStartNotYet);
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
    net::LobbyInfo lobby = net::Lobby();
    if (!lobby.hosting || !lobby.partner || g_role != Role::None) return;
    Begin(Role::Host);
    for (int slot = 1; slot <= net::kPlayerSlots; ++slot) g_followers[slot - 1] = net::PlayerFollowsCreation(slot);
    net::SendMenu(proto::MenuStart{proto::MenuKind::NewCareer});
}

bool OnMovieEvent(void* movie, void const* event) {
    if (g_injecting || g_role == Role::None || !movie || !event) return true;
    if (movie == StartMovie()) return true;
    if (g_role == Role::Client) return ForwardOwn(movie, event), false;
    UBioSFPanel* focus = flash::FocusPanel();
    if (!focus || flash::Movie::Of(focus).Raw() != movie) {
        if (TypeOf(event) == kMouseUp) g_start.mouseDown = false;
        return true;
    }
    proto::MenuInput m{};
    char const* tag = focus->nmTag.GetName();
    m.panel = tag ? tag : "";
    memcpy(m.event, event, sizeof m.event);
    m.from = g_partnerFrom;
    m.frame = g_hostFrame;
    int type = TypeOf(event);
    if (IsMouse(type)) {
        flash::StageTransform const t = flash::Movie(movie).Transform();
        float x, y;
        memcpy(&x, static_cast<uint8_t const*>(event) + 4, sizeof x);
        memcpy(&y, static_cast<uint8_t const*>(event) + 8, sizeof y);
        m.mouse = true;
        m.stage[0] = t.StageX(x), m.stage[1] = t.StageY(y);
        bool const inFlight = !g_takingItem && PartnerInFlight();
        if (inFlight && type == kMouseMove) return ++g_hostMovesHeld, false;
        if (inFlight || (!g_takingItem && type != kMouseMove && g_lastMouseFrom != 0)) {
            proto::MenuPartnerInput held{};
            held.panel = m.panel, memcpy(held.event, m.event, sizeof held.event), held.mouse = true, held.stage[0] = m.stage[0], held.stage[1] = m.stage[1];
            proto::MenuPartnerInput move = held;
            int32_t const moveType = kMouseMove;
            memcpy(move.event, &moveType, sizeof moveType);
            g_partnerQueue.push_back({0, move, false}), g_partnerQueue.push_back({0, held, false});
            Log("mirror: our own %s mouse event %d waits for a player's click (its move to our place first)", m.panel.c_str(), type);
            return false;
        }
        g_lastMouseFrom = m.from;
        if (g_logged < 6)
            ++g_logged, Log("mirror: %s mouse %d at %.1f,%.1f px -> stage %.1f,%.1f (transform %.4f %.4f %.1f %.1f)", m.panel.c_str(), type, x, y,
                            m.stage[0], m.stage[1], t.sx, t.sy, t.ox, t.oy);
        if (type == kMouseMove && !m.from) {
            g_pendingMove = m, g_haveMove = true;
            return true;
        }
    } else if (g_logged < 12) {
        ++g_logged;
        Log("mirror: %s event %d (%02x %02x %02x %02x %02x %02x %02x %02x)", m.panel.c_str(), type, m.event[4], m.event[5], m.event[6], m.event[7],
            m.event[8], m.event[9], m.event[16], m.event[17]);
    }
    if (type == kMouseDown) g_start.mouseDown = true;
    if (type == kMouseUp) g_start.mouseDown = false;
    if (g_haveMove) g_outbox.push_back(g_pendingMove), g_haveMove = false;
    g_outbox.push_back(m);
    if (IsStep(type)) g_streamFrom.push_back(m.from);
    return true;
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
    return g_startNewCareer && g_creationCommand && g_startNewGameEx && g_updateTalents && g_talentsLocal >= 0 && g_optionsEvent;
}

void OnScriptCall(UObject* self, FFrame* stack) {
    if (g_role != Role::Host || stack->Node != StartNewGameEx()) return;
    g_handler = static_cast<UBioSFHandler_NewCharacter*>(self);
    FlushMove();
    net::SendMenu(proto::MenuStart{proto::MenuKind::CareerStart});
    net::CareerStart();
    Log("mirror: our new career starts");
}

bool ScriptOverride(UObject* self, FFrame* stack, void*) {
    if (g_role != Role::None && !g_gaveUp && !g_start.passing && g_optionsEvent && stack->Node == g_optionsEvent && stack->Locals &&
        *reinterpret_cast<uint8_t const*>(stack->Locals) == kOptionsExit &&
        static_cast<UBioSFHandler_PCOptions*>(self)->m_nGuiMode == kOptionsCreationMode) {
        g_start.options = static_cast<UBioSFHandler_PCOptions*>(self);
        if (g_role == Role::Client) return Log("mirror: the Options screen's Accept held: the career starts with the host's, once every player began"), true;
        if (g_start.up || g_start.openDue) return Log("mirror: the Options screen's Accept again while our start box is up: nothing more"), true;
        g_start.key = {};
        g_start.key.kind = proto::AgreeBoxKind::CareerStart, g_start.key.item = ++g_startCount;
        g_start.openDue = true;
        Log("mirror: the Options screen's Accept (%u in this hosting) held: every player answers our start box first", g_startCount);
        return true;
    }
    if (g_role != Role::Client || g_ownCall) return false;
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
    if (g_role != Role::Client || g_gaveUp) return;
    g_character = m;
    g_haveCharacter = true;
    if (g_endHeld) EndCreation();
}

void OnHostMenuStart(proto::MenuStart const& m) {
    if (m.kind == proto::MenuKind::CareerStart) {
        net::HostCareerStartArrived();
        if (g_role != Role::Client && !g_gaveUp) {
            Begin(Role::Client);
            return GiveUpCreation("the host's new career started while we weren't following its creation");
        }
        if (g_role != Role::Client || g_started) return;
        if (!g_queue.empty() && !g_gaveUp) {
            g_startHeld = true;
            Log("mirror: the host's new career started; ours waits for its %zu inputs still queued for its menu %s", g_queue.size(),
                g_queue.front().panel.c_str());
            return;
        }
        return StartCareer();
    }
    UBioSFPanel* menu = flash::FindPanel("MainMenu");
    if (!menu || !menu->m_DefaultHandler) {
        Begin(Role::Client);
        return GiveUpCreation("our main menu isn't open");
    }
    Begin(Role::Client);
    UBioSFHandler_MainMenu_execHandleEvent_Parms parms{};
    parms.nCommand = 1;
    CallFunction(menu->m_DefaultHandler, L"HandleEvent", &parms, true);
    g_injectFrame = g_frames;
}

void OnHostMenuInput(proto::MenuInput const& m) {
    if (g_role != Role::Client || g_gaveUp) return;
    g_queue.push_back(m), ++g_inputsReceived;
}

bool OnPartnerMenuInput(int slot, proto::MenuPartnerInput const& m) {
    if (g_role != Role::Host || slot < 1 || slot > net::kPlayerSlots) return false;
    Partner& p = g_partners[slot - 1];
    int const type = TypeOf(m.event);
    if (m.mouse) p.pointer.have = true, p.pointer.panel = m.panel, p.pointer.stage[0] = m.stage[0], p.pointer.stage[1] = m.stage[1];
    auto push = [&](proto::MenuPartnerInput const& e) { g_partnerQueue.push_back({slot, e}); };
    if (type == kMouseMove) {
        if (!p.held) return true;
        if (!g_partnerQueue.empty() && g_partnerQueue.back().slot == slot && TypeOf(g_partnerQueue.back().m.event) == kMouseMove)
            g_partnerQueue.back().m = m;
        else push(m);
        return true;
    }
    if (m.mouse) {
        proto::MenuPartnerInput move = m;
        int32_t const moveType = kMouseMove;
        memcpy(move.event, &moveType, sizeof moveType);
        g_partnerQueue.push_back({slot, move, false, type});
        push(m);
        if (type == kMouseDown) p.held = true;
        if (type == kMouseUp) p.held = false;
        return true;
    }
    push(m);
    return false;
}

void OnOtherMenuPointer(proto::MenuPointer const& m) {
    if (g_role != Role::Client || m.slot < 1 || m.slot > net::kPlayerSlots || m.slot == net::OwnSlot()) return;
    MenuPointer& p = g_otherPointers[m.slot - 1];
    if (m.panel.empty()) {
        if (p.have) Log("mirror: player %d's pointer over our creation is gone (it left)", m.slot + 1);
        p = {};
        return;
    }
    if (!p.have) Log("mirror: player %d's pointer shows over our creation (the host's relay)", m.slot + 1);
    p.have = true, p.panel = m.panel, p.stage[0] = m.stage[0], p.stage[1] = m.stage[1];
}

void OnPlayerGone(int slot) {
    if (slot >= 1 && slot <= net::kPlayerSlots) g_followers[slot - 1] = false;
    if (g_role != Role::Host || slot < 1 || slot > net::kPlayerSlots) return;
    Partner& p = g_partners[slot - 1];
    std::erase_if(g_partnerQueue, [slot](PartnerItem const& it) { return it.slot == slot; });
    bool const down = p.down;
    if (down && p.pointer.have) {
        proto::MenuPartnerInput up{};
        up.panel = p.pointer.panel, up.mouse = true, up.stage[0] = p.pointer.stage[0], up.stage[1] = p.pointer.stage[1];
        int32_t const upType = kMouseUp;
        memcpy(up.event, &upType, sizeof upType);
        g_partnerQueue.push_back({slot, up, true});
    }
    Log("mirror: player %d left our creation: its pointer gone%s", slot + 1, down ? ", its held button released" : "");
    p = {};
    proto::MenuPointer gone;
    gone.slot = static_cast<uint8_t>(slot);
    net::SendMenu(gone);
}

void OnClipEvent(uint32_t eventId, bool after) {
    if (g_role == Role::None || after) return;
    if (eventId != 0x400 && eventId != 0x800 && eventId != 0x2000) return;
    if (g_clipLogged < 60) ++g_clipLogged, Log("mirror: a clip's %s ran in a movie (frame start %llu)", eventId == 0x400 ? "onPress" : eventId == 0x800 ? "onRelease" : "onRollOver",
                                   static_cast<unsigned long long>(g_role == Role::Host ? g_hostFrame : g_frames));
}

bool Pointer(unsigned i, CreationPointer* out) {
    MenuPointer const* p = nullptr;
    if (i == 0 && g_role == Role::Client && !g_gaveUp) p = &g_hostPointer, out->rgb = wheellook::kShepardRgb, out->whose = "the host's";
    else if (i >= 1 && i <= net::kPlayerSlots && g_role == Role::Host) p = &g_partners[i - 1].pointer;
    else if (i >= 1 && i <= net::kPlayerSlots && g_role == Role::Client && !g_gaveUp && static_cast<int>(i) != net::OwnSlot()) p = &g_otherPointers[i - 1];
    if (i >= 1) out->rgb = wheellook::PlayerRgb(static_cast<int>(i)), out->whose = i == 1 ? "player 2's" : "player 3's";
    if (!p || !p->have) return false;
    out->panel = p->panel, out->stageX = p->stage[0], out->stageY = p->stage[1];
    return true;
}

void FrameStart() {
    if (g_role == Role::None) return;
    if (g_role == Role::Host) {
        FlushMove();
        ++g_hostFrame;
        if (!g_partnerQueue.empty()) {
            PartnerItem const it = g_partnerQueue.front();
            g_partnerQueue.pop_front();
            TakePartnerItem(it);
        }
    }
    if (g_role == Role::Client && g_giveUpDue) GiveUpCreation(std::exchange(g_giveUpDue, nullptr));
    if (g_role != Role::None && !g_gaveUp) WrapCreation();
    if (g_role == Role::Client) ++g_frames, g_batchOpen = false, FlushOwnMove(), Pump();
    if (g_role != Role::None && !g_gaveUp) StartBoxFrame();
    if (g_role != Role::None && g_gaveUp && (g_start.up || g_start.openDue)) {
        UBioSFPanel* const panel = g_start.up ? StartPanel() : nullptr;
        g_start.up = false, g_start.openDue = false;
        if (panel) PressStartBox(panel, false);
        Log("mirror: our start box %u closed: we gave up on the creation", g_start.key.item);
    }
    bool menu = flash::FindPanel("MainMenu") != nullptr;
    if (!menu) g_menuGone = true;
    net::LobbyInfo lobby = net::Lobby();
    if (g_gaveUp) {
        if (!InMenuWorld()) End(g_gaveUpInWorld ? "given up in a world of ours: the join waits for the host's first save" : "the host's save loaded");
        else if (!lobby.joining) End("the session ended");
        return;
    }
    if (g_menuGone && menu) End("back in the main menu");
    else if (!InMenuWorld()) End("the new career's world");
    else if (g_role == Role::Host ? !lobby.partner : !lobby.joining) End("the session ended");
}

bool Following() {
    return g_role == Role::Client;
}

bool GaveUp() {
    return g_role == Role::Client && g_gaveUp;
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
    return g_role == Role::Host;
}

bool PlayerFollows(int slot) {
    return g_role == Role::Host && slot >= 1 && slot <= net::kPlayerSlots && g_followers[slot - 1] && net::PlayerFollowsCreation(slot);
}

bool HostStartBox(proto::AgreeBox* key, UBioSFPanel** panel, proto::AgreeBoxRule* rule) {
    UBioSFPanel* const p = g_role == Role::Host && g_start.up ? StartPanel() : nullptr;
    if (!p) return false;
    *key = g_start.key, *panel = p, *rule = proto::AgreeBoxRule::ReadyCancel;
    return true;
}

bool ClientStartBox(proto::AgreeBox* key, UBioSFPanel** panel, proto::AgreeBoxRule* rule) {
    UBioSFPanel* const p = g_role == Role::Client && !g_gaveUp && g_start.up ? StartPanel() : nullptr;
    if (!p) return false;
    uilock::MarkShared(p, agree::BoxCatch());
    *key = g_start.key, *panel = p, *rule = proto::AgreeBoxRule::ReadyCancel;
    return true;
}

bool CommitStartBox(UBioSFPanel* panel, uint8_t button) {
    bool const a = button == msgbox::kA;
    if (g_role != Role::Host || !g_start.up || !PressStartBox(panel, a)) return false;
    g_start.up = false;
    proto::AgreeBox const key = g_start.key;
    agree::OnHostBoxAnswer(key, a);
    if (a) g_start.exitDue = true;
    Log("mirror: our start box %u answered %s", key.item, a ? "Begin: the new career starts at our next frame start" : "Not yet: every player stays on the Options screen");
    return true;
}

void FollowStartBox(proto::AgreeBox const& key, proto::AgreeEvent event) {
    if (g_role != Role::Client || g_gaveUp) return;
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
