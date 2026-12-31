// Copyright © 2026 Konstantin Köppe and Dominik König (Mellow Fellows) and contributors (see CONTRIBUTORS)
// SPDX-License-Identifier: LicenseRef-MellowFellows-Noncommercial-1.0
// See LICENSE.md.
#include "core/ui/menu_stream.hpp"

#include <windows.h>

#include <algorithm>
#include <chrono>
#include <cstddef>
#include <cstring>
#include <deque>
#include <set>
#include <string>
#include <utility>
#include <vector>

#include "LESDK/Headers.hpp"
#include "core/base/log.hpp"
#include "core/session/players.hpp"
#include "core/ui/biosf.hpp"

using namespace mecoop;

namespace menustream {
namespace {

constinit Game g_game;

using HandleEventFn = unsigned (*)(void* movie, void const* event);
constexpr size_t kHandleEvent = 0x180;
constexpr int kMouseMove = 1, kMouseDown = 2, kMouseUp = 3, kMouseWheel = 4, kKeyDown = 5;
constexpr int kKeyUp = 6, kChar = 13;
constexpr float kOff = -100;

bool IsMouse(int type) {
    return type >= kMouseMove && type <= kMouseWheel;
}

bool IsKey(int type) {
    return type == kKeyUp - 1 || type == kKeyUp;
}

bool IsStep(int type) {
    return (type >= kMouseDown && type <= kKeyUp) || type == kChar;
}

bool IsInput(int type) {
    return (type >= kMouseMove && type <= kKeyUp) || type == kChar;
}

int TypeOf(void const* event) {
    return *static_cast<int const*>(event);
}

Role g_role = Role::None;
bool g_stopped = false;
bool g_injecting = false;
bool g_waitLogged = false;
char const* g_waitWhy = nullptr;
uint64_t g_frames = 0;
uint64_t g_injectFrame = 0;
int g_logged = 0;
double NowMs() { return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now().time_since_epoch()).count(); }
struct {
    void* movie = nullptr;
    std::string panel;
    place::Place now, before;
    std::string taker;
    bool drags = false;
    bool moved = false;
    uint8_t from = 0;
    uint32_t frame = 0;
} g_mouse;
struct {
    void* movie = nullptr;
    place::Place where;
    std::string taker;
    bool step = true;
} g_said;
struct {
    void* movie = nullptr;
    std::string panel;
    place::Place where;
    float at[2] = {};
    bool fresh = false;
} g_anchor;
struct {
    void* movie = nullptr;
    float at[2] = {};
    void* advanced = nullptr;
    float advancedAt[2] = {};
} g_mouseHere;
unsigned g_elsewhereLogged = 0;
place::Held g_pressed;
void* g_letGo = nullptr;
struct MenuPointer {
    bool have = false;
    bool hidden = false;
    std::string panel;
    place::Place where;

    bool At(Event const& m) {
        if (hidden && have && TypeOf(m.event) == kMouseMove && where.stage[0] == m.where.stage[0] && where.stage[1] == m.where.stage[1]) return false;
        have = true, hidden = false, panel = m.panel, where = m.where;
        return true;
    }
    bool Hide() { return !std::exchange(hidden, true) && have; }
};
struct {
    MenuPointer p;
    void* movie = nullptr;
    std::string saidPanel;
    place::Place said;
    double saidMs = 0;
} g_mine;
struct OpeningQueue {
    uint32_t number = 0;
    std::deque<Event> queue;
    void (*skips)(Event const& e) = nullptr;
    bool closed = false;
    MenuPointer others[session::kSlots + 1];
};
std::deque<OpeningQueue> g_openings;
constexpr size_t kMostOpenings = 8;
uint32_t g_opening = 0;
uint32_t g_lastNumber = 0;
unsigned g_strayLogged = 0;
Event g_ownDrag{};
bool g_haveOwnDrag = false;
struct OwnButton {
    bool down = false;
    void* movie = nullptr;
    std::string panel;
    float stage[2] = {};
    place::Held pressed;
    bool active = false;
} g_own;
unsigned g_ownSent = 0, g_ownLogged = 0;
bool g_batchOpen = false;
uint32_t g_batchFrame = 0, g_streamTaken = 0;
bool g_stepSinceMove = true;
struct {
    double fromMs = 0;
    unsigned frames = 0;
    double fps = 0;
    bool said = false;
    unsigned passed = 0;
} g_pace;
constexpr double kBehindMs = 500;
uint32_t g_hostFrame = 0;
struct StreamStep {
    uint8_t from = 0;
    bool turns = false;
    bool voids = true;
};
std::vector<StreamStep> g_streamSteps;
size_t g_settled = 0;
std::string g_rested;
bool g_takingItem = false;
bool g_takingPad = false;
struct Partner {
    MenuPointer pointer;
    bool held = false;
    bool down = false;
};
Partner g_partners[session::kSlots];
struct PartnerItem {
    int slot = 0;
    Event m{};
    bool force = false;
    int leads = 0;
    bool left = false;
};
std::deque<PartnerItem> g_partnerQueue;
uint8_t g_partnerFrom = 0;
std::string g_partnerDropTag;
unsigned g_partnerTaken = 0, g_partnerDropped = 0, g_partnerLogged = 0;
unsigned g_hostMovesHeld = 0;
unsigned g_refusedLogged = 0;
unsigned g_missingLogged = 0;
std::string g_takingOn;
uint8_t g_lastMouseFrom = 0;
bool g_buttonDown = false;
uint8_t g_downBy = 0;
void* g_downMovie = nullptr;
std::string g_downPanel;
struct OwedRelease {
    void* movie = nullptr;
    std::string panel;
    bool left = false;
};
std::vector<OwedRelease> g_owed;
bool g_ownRelease = false;
std::set<std::string> g_mouseKnown;
Event g_refusedMove{};
bool g_haveRefusedMove = false;
std::vector<Event> g_outbox;
uint64_t g_inputsReceived = 0, g_inputsTaken = 0;

void SetType(Event* e, int type) {
    int32_t const t = type;
    memcpy(e->event, &t, sizeof t);
}

bool IsLeft(void const* event) {
    int32_t button;
    memcpy(&button, static_cast<uint8_t const*>(event) + 16, sizeof button);
    return button == 0;
}

void* MovieOf(std::string const& panel) {
    return flash::Movie::Of(g_game.PanelOf ? g_game.PanelOf(panel) : flash::FindPanel(panel.c_str())).Raw();
}

Passes PassesAt(bool drags, std::string const& taker) {
    return drags ? Passes::Drag : taker.empty() ? Passes::Nothing : Passes::No;
}

bool Drags(void* movie) {
    return movie && ((g_buttonDown && movie == g_downMovie) || movie == g_letGo);
}

void Released() {
    if (std::exchange(g_letGo, nullptr)) g_pressed = {};
}

void Look(void* movie, std::string const& panel, float const (&stage)[2], uint8_t from) {
    bool const drags = Drags(movie), same = g_mouse.movie == movie && g_mouse.now.stage[0] == stage[0] && g_mouse.now.stage[1] == stage[1];
    g_mouse.from = from;
    if (same && g_mouse.frame == g_hostFrame && g_mouse.drags == drags) return;
    float const at[2] = {stage[0], stage[1]};
    if (!same) g_mouse.movie = movie, g_mouse.panel = panel;
    g_mouse.before = std::move(g_mouse.now);
    g_mouse.now = place::Of(movie, at, drags ? &g_pressed : nullptr, &g_mouse.taker);
    g_mouse.drags = drags, g_mouse.frame = g_hostFrame;
}

bool Counts(bool step) {
    if (!g_mouse.movie) return false;
    if (MovieOf(g_mouse.panel) != g_mouse.movie) return g_mouse = {}, false;
    if (g_said.movie != g_mouse.movie || (g_said.step && g_mouse.moved)) return true;
    place::Place const &now = g_mouse.now, &said = g_said.where;
    if (now == said) return false;
    if (step || g_mouse.drags || (said.held && !now.held) || g_mouse.taker != g_said.taker) return true;
    return now.stage[0] == said.stage[0] && now.stage[1] == said.stage[1] && now == g_mouse.before;
}

void Say(bool step) {
    bool const counts = Counts(step);
    g_mouse.moved = false;
    if (!counts) return;
    Event e{};
    SetType(&e, kMouseMove);
    e.panel = g_mouse.panel, e.mouse = true, e.where = g_mouse.now, e.from = g_mouse.from, e.frame = g_mouse.frame;
    e.passes = PassesAt(g_mouse.drags, g_mouse.taker);
    g_outbox.push_back(e);
    g_said = {g_mouse.movie, g_mouse.now, g_mouse.taker, false};
}

void Put(Event const& e, bool step) {
    if (step && !e.ended && g_mouse.panel == e.panel) Say(true);
    g_outbox.push_back(e);
    if (step) g_said.step = true;
    if (step) g_streamSteps.push_back({e.from, !e.own && !e.ended && g_game.Turns && g_game.Turns(e)});
}

bool Bytes(void* movie, Event const& m, uint8_t (&event)[kEventBytes], float (&at)[2]) {
    memcpy(event, m.event, sizeof event);
    bool named = true;
    if (m.mouse) {
        flash::StageTransform const t = flash::Movie(movie).Transform();
        named = place::Here(movie, m.where, g_pressed, at);
        if (int const type = TypeOf(event); !named && (type == kMouseDown || type == kMouseUp) && g_missingLogged++ < 12)
            Log("mirror: WARNING %s event %d is on %s, which isn't here: taken at the sender's stage place %.1f,%.1f", m.panel.c_str(), type, m.where.clip.c_str(), at[0], at[1]);
        float x = t.sx != 0 ? t.PixelX(at[0]) : 0, y = t.sy != 0 ? t.PixelY(at[1]) : 0;
        memcpy(event + 4, &x, sizeof x);
        memcpy(event + 8, &y, sizeof y);
    }
    return named;
}

struct LastClick {
    void* movie = nullptr;
    uint8_t from = 0;
} g_lastClick;
void Before(void* movie, void const* event, Event const& m) {
    if (g_game.Before) g_game.Before(m);
    if (m.own || TypeOf(event) != kMouseUp || !IsLeft(event) || m.from == kNobody) return;
    if (g_game.ForgetClick && (g_lastClick.movie != movie || g_lastClick.from != m.from)) g_game.ForgetClick(movie);
    g_lastClick = {movie, m.from};
}

void Handle(void* movie, void const* event, Event const& m) {
    Before(movie, event, m);
    reinterpret_cast<HandleEventFn>((*reinterpret_cast<void***>(movie))[kHandleEvent / 8])(movie, event);
}

bool RunOwn(Event const& m) {
    if (!g_game.TakeOwn) return false;
    bool const was = std::exchange(g_injecting, true);
    bool const ran = g_game.TakeOwn(m);
    g_injecting = was;
    return ran;
}

bool Refused(Event const& m, char const* whose) {
    if (m.own || m.ended || IsInput(TypeOf(m.event))) return false;
    if (g_refusedLogged < 12) ++g_refusedLogged, Log("mirror: WARNING %s %s event %d refused: no input event", whose, m.panel.c_str(), TypeOf(m.event));
    return true;
}

Event Checked(Event m) {
    if (m.own || m.ended) memset(m.event, 0, sizeof m.event), m.where = {};
    m.mouse = !m.own && !m.ended && IsMouse(TypeOf(m.event));
    return m;
}

void PressElsewhere(void* movie, std::string const& panel, float const (&at)[2]) {
    if (g_mouseHere.advanced != movie || g_elsewhereLogged >= 12) return;
    std::string found, there;
    place::Of(movie, g_mouseHere.advancedAt, nullptr, &found), place::Of(movie, at, nullptr, &there);
    if (found == there) return;
    ++g_elsewhereLogged;
    Log("mirror: WARNING a press on %s's %s: our movie's mouse was on %s before it", panel.c_str(), there.empty() ? "nothing" : there.c_str(), found.empty() ? "nothing" : found.c_str());
}

bool Inject(Event const& m) {
    if (m.own) {
        if (!RunOwn(m)) return false;
        ++g_streamTaken, g_stepSinceMove = true;
        return true;
    }
    void* const movie = MovieOf(m.panel);
    if (!movie) return false;
    if (!g_game.CopyTakes || g_game.CopyTakes(m)) {
        alignas(8) uint8_t event[kEventBytes];
        float at[2] = {};
        Bytes(movie, m, event, at);
        bool const left = m.mouse && IsLeft(event);
        if (left && TypeOf(event) == kMouseDown) PressElsewhere(movie, m.panel, at), g_pressed = place::Press(movie, at, m.where.clip), g_letGo = nullptr;
        if (m.mouse) {
            g_mouseHere.movie = movie, g_mouseHere.at[0] = at[0], g_mouseHere.at[1] = at[1];
            g_anchor = {};
            if (!m.where.clip.empty() && !m.where.held) g_anchor = {movie, m.panel, m.where, {at[0], at[1]}, true};
        } else {
            g_anchor = {};
        }
        g_injecting = true;
        Handle(movie, event, m);
        g_injecting = false;
        if (left && TypeOf(event) == kMouseUp) g_letGo = movie;
    }
    if (IsStep(TypeOf(m.event))) ++g_streamTaken, g_stepSinceMove = true;
    else g_stepSinceMove = false;
    return true;
}

void Follow() {
    if (std::exchange(g_anchor.fresh, false) || g_stopped || g_role != Role::Player || !g_anchor.movie || g_pressed.movie) return;
    if (MovieOf(g_anchor.panel) != g_anchor.movie) return void(g_anchor = {});
    float at[2];
    Event e{};
    SetType(&e, kMouseMove);
    e.mouse = true, e.where = g_anchor.where;
    alignas(8) uint8_t event[kEventBytes];
    if (!Bytes(g_anchor.movie, e, event, at)) return;
    if (at[0] == g_anchor.at[0] && at[1] == g_anchor.at[1]) return;
    memcpy(g_anchor.at, at, sizeof at);
    g_mouseHere.movie = g_anchor.movie, g_mouseHere.at[0] = g_anchor.at[0], g_mouseHere.at[1] = g_anchor.at[1];
    g_injecting = true;
    reinterpret_cast<HandleEventFn>((*reinterpret_cast<void***>(g_anchor.movie))[kHandleEvent / 8])(g_anchor.movie, event);
    g_injecting = false;
}

void FlushOwnDrag() {
    if (!std::exchange(g_haveOwnDrag, false)) return;
    UBioSFPanel* const focus = flash::FocusPanel();
    if (!focus || flash::Movie::Of(focus).Raw() != g_own.movie) return;
    g_mine.said = g_ownDrag.where, g_mine.saidPanel = g_ownDrag.panel, g_mine.saidMs = NowMs();
    g_game.ToHost(g_ownDrag), ++g_ownSent;
}

void PointerDue() {
    if (!g_mine.p.have || g_mine.p.hidden || NowMs() - g_mine.saidMs < kPointerMs) return;
    UBioSFPanel* const focus = flash::FocusPanel();
    if (!focus || flash::Movie::Of(focus).Raw() != g_mine.movie) return;
    Event e{};
    e.panel = g_mine.p.panel, e.mouse = true, e.where = place::Of(g_mine.movie, g_mine.p.where.stage, g_own.down ? &g_own.pressed : nullptr);
    if (e.panel == g_mine.saidPanel && e.where == g_mine.said) return;
    SetType(&e, kMouseMove);
    g_mine.said = e.where, g_mine.saidPanel = e.panel, g_mine.saidMs = NowMs();
    e.opening = Opening();
    if (g_role == Role::Host) return g_game.Points ? g_game.Points(e) : void();
    e.seen = g_streamTaken;
    g_game.ToHost(e), ++g_ownSent;
}

void TellHidden() {
    Event e{};
    e.opening = g_opening;
    if (g_game.Points) g_game.Points(e);
}

void Points(void* movie, Event const& m) {
    if (g_mine.p.At(m)) g_mine.movie = movie;
}

void Enter() {
    g_mine = {}, g_haveOwnDrag = false, g_own = {}, g_lastClick = {}, g_anchor = {}, g_mouseHere = {}, g_pressed = {}, g_letGo = nullptr;
    g_batchOpen = false, g_batchFrame = 0, g_streamTaken = 0, g_stepSinceMove = true;
    g_waitLogged = false, g_waitWhy = nullptr;
    g_injectFrame = g_frames;
}

OpeningQueue* OpeningOf(uint32_t number) {
    auto const it = std::find_if(g_openings.begin(), g_openings.end(), [number](OpeningQueue const& o) { return o.number == number; });
    return it == g_openings.end() ? nullptr : &*it;
}

void Ended() {
    uint32_t const number = g_openings.front().number;
    g_openings.pop_front();
    if (g_openings.empty()) g_role = Role::None;
    else Enter();
    Log("mirror: the host's opening %u is over here, every step of it taken%s", number,
        g_openings.empty() ? "" : (": its opening " + std::to_string(g_openings.front().number) + " next").c_str());
}

void DropsClosed() {
    size_t dropped = 0;
    uint32_t const opening = Opening();
    while (!g_stopped && !g_openings.empty() && g_openings.front().closed && !g_openings.front().queue.empty() && !g_openings.front().queue.front().ended) {
        OpeningQueue& o = g_openings.front();
        Event const e = o.queue.front();
        auto* const skips = o.skips;
        o.queue.pop_front(), ++g_inputsTaken, ++dropped;
        if (!e.own && !IsStep(TypeOf(e.event))) continue;
        ++g_streamTaken;
        if (e.own && skips) skips(e);
    }
    if (dropped) Log("mirror: %zu waiting inputs of the host's opening %u skipped: our copy of it is closed", dropped, opening), g_waitLogged = false;
}

void ReleaseOwn();

void SendRelease(place::Place const& where) {
    Event up{};
    up.panel = g_own.panel, up.mouse = true, up.where = where;
    SetType(&up, kMouseUp);
    up.opening = Opening(), up.seen = g_streamTaken, g_own.down = false;
    FlushOwnDrag(), g_game.ToHost(up), ++g_ownSent;
}

void ForwardOwn(void* movie, void const* event) {
    if (g_stopped) return;
    int const type = TypeOf(event);
    if (!IsInput(type)) {
        if (g_ownLogged < 12) ++g_ownLogged, Log("mirror: our own event %d stays ours (a window's own event)", type);
        return;
    }
    UBioSFPanel* focus = flash::FocusPanel();
    bool const onTop = focus && flash::Movie::Of(focus).Raw() == movie, releases = type == kMouseUp && IsLeft(event);
    if (releases && g_own.down && (!onTop || g_own.movie != movie)) return LetGo();
    if (!onTop) {
        if (!IsMouse(type) && g_ownLogged < 12) ++g_ownLogged, Log("mirror: our own key event %d dropped: our focused menu isn't that movie", type);
        return;
    }
    Event m{};
    char const* tag = focus->nmTag.GetName();
    m.panel = tag ? tag : "";
    memcpy(m.event, event, sizeof m.event);
    m.opening = Opening(), m.seen = g_streamTaken;
    m.pad = IsKey(type) && g_game.OnPad && g_game.OnPad();
    if (IsMouse(type)) {
        flash::StageTransform const t = flash::Movie(movie).Transform();
        float x, y;
        memcpy(&x, static_cast<uint8_t const*>(event) + 4, sizeof x);
        memcpy(&y, static_cast<uint8_t const*>(event) + 8, sizeof y);
        m.mouse = true;
        m.where.stage[0] = t.StageX(x), m.where.stage[1] = t.StageY(y);
    }
    if (g_game.Refuses) {
        m.from = static_cast<uint8_t>(g_game.OwnSlot());
        if (g_game.Refuses(m)) return;
    }
    if (IsMouse(type)) {
        Points(movie, m);
        if (g_own.movie == movie) g_own.stage[0] = m.where.stage[0], g_own.stage[1] = m.where.stage[1];
        if (type == kMouseMove) {
            if (g_own.down) m.where = place::Of(movie, m.where.stage, &g_own.pressed), g_ownDrag = m, g_haveOwnDrag = true;
            return;
        }
        FlushOwnDrag();
        place::Held const pressed = g_own.down ? g_own.pressed : place::Held{};
        if (type == kMouseDown && IsLeft(event))
            g_own = {true, movie, m.panel, {m.where.stage[0], m.where.stage[1]}, place::Press(movie, m.where.stage), g_game.WindowActive && g_game.WindowActive()};
        m.where = place::Of(movie, m.where.stage, &pressed);
    }
    if (releases) g_own.down = false;
    g_game.ToHost(m);
    ++g_ownSent;
    Log("mirror: our own %s event %d goes to the host (stage %.1f,%.1f, the host's steps seen %u)%s%s", m.panel.c_str(), type, m.where.stage[0], m.where.stage[1], m.seen,
        m.where.clip.empty() ? "" : " on ", m.where.clip.c_str());
}

void TakeEvent(void* movie, void const* event, Event const& m, uint8_t from) {
    Event e = m;
    e.from = from, e.frame = g_hostFrame, e.seen = 0;
    g_partnerFrom = from, g_takingItem = true, g_takingPad = m.pad, g_takingOn = m.where.clip;
    Handle(movie, event, e);
    g_partnerFrom = 0, g_takingItem = false, g_takingPad = false;
}

int Holder() {
    if (!g_buttonDown) return -1;
    UBioSFPanel* const focus = flash::FocusPanel();
    return focus && flash::Movie::Of(focus).Raw() == g_downMovie ? g_downBy : -1;
}

void HoldEnds(void* into) {
    if (into != g_downMovie) std::erase_if(g_owed, [](OwedRelease const& o) { return o.movie == g_downMovie; }), g_owed.push_back({g_downMovie, g_downPanel});
    g_buttonDown = false;
    if (into && into == g_downMovie) g_letGo = into;
    else g_pressed = {};
}

std::vector<OwedRelease>::iterator OwedOnTop() {
    UBioSFPanel* const focus = flash::FocusPanel();
    void* const movie = focus ? flash::Movie::Of(focus).Raw() : nullptr;
    return std::find_if(g_owed.begin(), g_owed.end(), [movie](OwedRelease const& o) { return movie && o.movie == movie; });
}

bool GiveOwed() {
    auto const o = OwedOnTop();
    if (o == g_owed.end()) return false;
    void* const movie = o->movie;
    Event off{};
    off.panel = o->panel, off.mouse = true, off.where.stage[0] = kOff, off.where.stage[1] = kOff;
    SetType(&off, o->left ? kMouseUp : kMouseMove);
    if (!std::exchange(o->left, true)) Log("mirror: %s gets the release that went to another menu", off.panel.c_str());
    else g_owed.erase(o);
    alignas(8) uint8_t event[kEventBytes];
    float at[2];
    Bytes(movie, off, event, at);
    TakeEvent(movie, event, off, kNobody);
    return true;
}

bool NextItem() {
    bool const advanced = !std::exchange(g_ownRelease, false);
    if (g_partnerQueue.empty() || !advanced) return false;
    int const holder = Holder();
    if (holder < 0) return true;
    auto const at = [](size_t i) { return g_partnerQueue.begin() + static_cast<std::ptrdiff_t>(i); };
    bool earlier[session::kSlots + 1] = {};
    for (size_t i = 0; i < g_partnerQueue.size(); ++i) {
        int const slot = g_partnerQueue[i].slot;
        if (std::exchange(earlier[slot], true) || (slot != holder && g_partnerQueue[i].m.mouse)) continue;
        std::rotate(at(0), at(i), at(i + 1));
        if (!g_partnerQueue.front().leads) return true;
        for (size_t j = i + 1; j < g_partnerQueue.size(); ++j)
            if (g_partnerQueue[j].slot == slot) return std::rotate(at(1), at(j), at(j + 1)), true;
        return true;
    }
    return false;
}

void DropDrag(int slot) {
    bool& held = g_partners[slot - 1].held;
    held = false;
    for (PartnerItem const& it : g_partnerQueue)
        if (it.slot == slot && !it.m.own && IsLeft(it.m.event) && (TypeOf(it.m.event) == kMouseDown || TypeOf(it.m.event) == kMouseUp)) held = TypeOf(it.m.event) == kMouseDown;
    for (auto it = g_partnerQueue.begin(); it != g_partnerQueue.end();) {
        if (it->slot != slot) {
            ++it;
            continue;
        }
        if (it->m.own || it->leads || TypeOf(it->m.event) != kMouseMove) return;
        it = g_partnerQueue.erase(it);
    }
}

bool PartnerInFlight() {
    if (OwedOnTop() != g_owed.end()) return true;
    if (Holder() == 0) return std::any_of(g_partnerQueue.begin(), g_partnerQueue.end(), [](PartnerItem const& it) { return it.slot == 0; });
    if (!g_partnerQueue.empty()) return true;
    for (Partner const& p : g_partners)
        if (p.held || p.down) return true;
    return false;
}

bool LeavesFirst(PartnerItem const& it) {
    if (!g_game.pressFromElsewhere || it.left || it.m.own || TypeOf(it.m.event) != kMouseMove || g_buttonDown) return false;
    if (!g_mouseKnown.contains(it.m.panel)) return true;
    return !g_partnerQueue.empty() && g_partnerQueue.front().slot == it.slot && !g_partnerQueue.front().m.own &&
           TypeOf(g_partnerQueue.front().m.event) == kMouseDown;
}

void Undelivered(PartnerItem const& it) {
    if (it.m.own || TypeOf(it.m.event) != kMouseUp || !IsLeft(it.m.event)) return;
    if (it.slot && !std::exchange(g_partners[it.slot - 1].down, false)) return;
    if (g_buttonDown && g_downBy == it.slot) HoldEnds(nullptr);
}

void TellDropped(int slot, Event const& e, int type) {
    if (g_game.Dropped && slot && (e.own || type == kMouseDown || type == kKeyDown)) g_game.Dropped(slot, e);
}

void Settle() {
    if (!g_game.Turns || !g_game.Rests) return;
    UBioSFPanel* const focus = flash::FocusPanel();
    char const* const tag = focus ? focus->nmTag.GetName() : nullptr;
    std::string now = tag ? g_game.Rests(tag) : std::string();
    if (!now.empty()) now = std::string(tag) + " " + now;
    if (!now.empty() && now == g_rested)
        for (size_t i = g_settled; i < g_streamSteps.size(); ++i) g_streamSteps[i].voids = !g_streamSteps[i].turns;
    g_rested = std::move(now), g_settled = g_streamSteps.size();
}

void TakePartnerItem(PartnerItem const& it) {
    UBioSFPanel* const focus = flash::FocusPanel();
    void* const movie = focus ? flash::Movie::Of(focus).Raw() : nullptr;
    char const* const tag = focus ? focus->nmTag.GetName() : nullptr;
    if (!movie || !tag) return Undelivered(it);
    alignas(8) uint8_t event[kEventBytes] = {};
    float at[2] = {};
    int const type = TypeOf(it.m.event);
    int const player = it.slot + 1;
    if (_stricmp(tag, it.m.panel.c_str()) != 0) {
        ++g_partnerDropped;
        if (g_partnerDropTag != it.m.panel)
            g_partnerDropTag = it.m.panel,
            Log("mirror: player %d's input into its %s dropped: our menu on top is %s", player, it.m.panel.c_str(), tag);
        TellDropped(it.slot, it.m, type);
        return Undelivered(it);
    }
    g_partnerDropTag.clear();
    int const step = it.leads ? it.leads : type;
    bool const releases = step == kMouseUp && it.slot && (g_partners[it.slot - 1].down || !IsLeft(it.m.event));
    if (it.slot && !it.force && !releases && (it.m.own || IsStep(step))) {
        for (size_t i = it.m.seen; i < g_streamSteps.size(); ++i) {
            if (StreamStep const& s = g_streamSteps[i]; s.from == it.slot || s.from == kNobody || !s.voids) continue;
            if (g_game.SameSince && g_game.SameSince(it.slot, it.m)) break;
            ++g_partnerDropped;
            TellDropped(it.slot, it.m, step);
            if (it.m.own) return Log("mirror: player %d's %s step %u dropped: it hadn't seen our menu's step %zu yet (seen %u)", player, it.m.panel.c_str(), it.m.own, i, it.m.seen);
            Log("mirror: player %d's %s event %d dropped: it hadn't seen our menu's step %zu yet (seen %u)", player, it.m.panel.c_str(), step, i,
                it.m.seen);
            if (it.leads && !g_partnerQueue.empty() && g_partnerQueue.front().slot == it.slot && TypeOf(g_partnerQueue.front().m.event) == it.leads)
                g_partnerQueue.pop_front();
            if (step == kMouseDown) DropDrag(it.slot);
            return;
        }
    }
    if (g_game.Refuses && !it.m.own && !it.force) {
        Event asked = it.m;
        asked.from = static_cast<uint8_t>(it.slot), asked.seen = 0;
        if (it.leads) SetType(&asked, it.leads);
        if (g_game.Refuses(asked)) {
            if (it.slot) ++g_partnerDropped;
            TellDropped(it.slot, it.m, step);
            if (it.slot || type != kMouseMove) Log("mirror: player %d's %s event %d dropped: the game refuses it now", it.slot + 1, it.m.panel.c_str(), step);
            if (it.leads && !g_partnerQueue.empty() && g_partnerQueue.front().slot == it.slot && TypeOf(g_partnerQueue.front().m.event) == it.leads)
                g_partnerQueue.pop_front();
            if (it.slot && step == kMouseDown) DropDrag(it.slot);
            return;
        }
    }
    if (it.m.own) {
        Event e = it.m;
        e.from = static_cast<uint8_t>(it.slot), e.frame = g_hostFrame, e.seen = 0;
        Put(e, true);
        size_t const last = g_outbox.size() - 1, step = g_streamSteps.size() - 1;
        if (RunOwn(e)) return ++g_partnerTaken, Log("mirror: player %d's %s step %u taken by our movie", player, e.panel.c_str(), e.own);
        if (last >= g_outbox.size() || step >= g_streamSteps.size()) return;
        g_outbox.erase(g_outbox.begin() + static_cast<std::ptrdiff_t>(last)), g_streamSteps.erase(g_streamSteps.begin() + static_cast<std::ptrdiff_t>(step));
        ++g_partnerDropped;
        TellDropped(it.slot, it.m, type);
        Log("mirror: player %d's %s step %u refused by our menu", player, e.panel.c_str(), e.own);
        return;
    }
    if (LeavesFirst(it)) {
        PartnerItem again = it;
        again.left = true;
        g_partnerQueue.push_front(std::move(again));
        Event off = it.m;
        off.where = {{kOff, kOff}, {}, {}};
        Bytes(movie, off, event, at);
        return TakeEvent(movie, event, off, kNobody);
    }
    if (it.leads && !g_partnerQueue.empty() && g_partnerQueue.front().slot == it.slot && TypeOf(g_partnerQueue.front().m.event) == it.leads)
        g_partnerQueue.front().force = true;
    Bytes(movie, it.m, event, at);
    if (it.slot) {
        ++g_partnerTaken;
        if (type == kMouseDown && IsLeft(event)) g_partners[it.slot - 1].down = true;
        if (type == kMouseUp && IsLeft(event)) g_partners[it.slot - 1].down = false;
        if (type != kMouseMove)
            Log("mirror: player %d's %s event %d taken by our movie (stage %.1f,%.1f)", player, it.m.panel.c_str(), type, it.m.where.stage[0], it.m.where.stage[1]);
        else if (g_partnerLogged < 12)
            ++g_partnerLogged, Log("mirror: player %d's %s move taken by our movie (stage %.1f,%.1f)", player, it.m.panel.c_str(), it.m.where.stage[0], it.m.where.stage[1]);
    } else if (it.m.mouse && type != kMouseMove) {
        Log("mirror: our own %s event %d taken after a player's click (stage %.1f,%.1f)", it.m.panel.c_str(), type, it.m.where.stage[0], it.m.where.stage[1]);
    }
    TakeEvent(movie, event, it.m, static_cast<uint8_t>(it.slot));
    if (type == kMouseUp && IsLeft(event) && g_buttonDown && g_downBy == it.slot) HoldEnds(movie);
}

char const* InFlight(std::string const& tag) {
    if (g_frames - g_injectFrame <= 1) return "our last injection's processing";
    UBioSFManager* const manager = flash::Manager();
    for (unsigned i = 0; manager && i < manager->m_lstPanels.Count(); ++i) {
        UBioSFPanel* const p = manager->m_lstPanels.GetData()[i];
        char const* const name = p ? p->nmTag.GetName() : nullptr;
        if (!p || p->bToBeRemoved || !name) continue;
        if (_stricmp(name, tag.c_str()) == 0 && (!p->bInitialized || !flash::Movie::Of(p).Raw())) return "the panel's load";
        if (char const* const why = g_game.InFlight ? g_game.InFlight(tag, p, name) : nullptr) return why;
    }
    return g_game.InFlight ? g_game.InFlight(tag, nullptr, "") : nullptr;
}

bool HostWentOn() {
    if (g_game.HostWentOn && g_game.HostWentOn()) return true;
    std::deque<Event> const& queue = g_openings.front().queue;
    for (size_t i = 1; i < queue.size(); ++i)
        if (TypeOf(queue[i].event) != kMouseMove) return true;
    return false;
}

bool PassesOver(std::deque<Event> const& queue) {
    if (queue.size() < 2 || queue[0].own || queue[0].passes == Passes::No || !queue[1].mouse || TypeOf(queue[1].event) != kMouseMove || queue[1].panel != queue[0].panel) return false;
    return queue[0].passes == Passes::Drag ? queue[1].passes == Passes::Drag : !g_stepSinceMove;
}

void TellPace() {
    double const now = NowMs();
    if (++g_pace.frames, now - g_pace.fromMs >= 1000) g_pace.fps = g_pace.fromMs ? g_pace.frames * 1000 / (now - g_pace.fromMs) : 0, g_pace.fromMs = now, g_pace.frames = 0;
    std::deque<Event> const* const queue = g_openings.empty() ? nullptr : &g_openings.front().queue;
    if (!queue || queue->empty()) {
        if (std::exchange(g_pace.said, false)) Log("mirror: our copy is up to the host's menu again (%.0f frames a second here, %u moves passed over so far)", g_pace.fps, g_pace.passed);
        return;
    }
    if (g_pace.said || now - queue->front().came < kBehindMs) return;
    g_pace.said = true;
    Log("mirror: our copy of %s is %.0f ms behind the host's: %zu inputs wait, %.0f frames a second here", queue->front().panel.c_str(), now - queue->front().came, queue->size(), g_pace.fps);
}

void Pump() {
    if (g_stopped) return;
    auto const waits = [] { return !g_openings.empty() && !g_openings.front().queue.empty(); };
    TellPace();
    DropsClosed();
    if (waits() && g_openings.front().closed) return ++g_inputsTaken, Ended();
    while (waits()) {
        if (g_game.BeforeNext && g_game.BeforeNext()) return;
        if (!waits()) return;
        Event const front = g_openings.front().queue.front();
        uint32_t const opening = g_openings.front().number;
        if (g_batchOpen && front.frame != g_batchFrame) return;
        if (front.ended) return ++g_inputsTaken, Ended();
        if (PassesOver(g_openings.front().queue)) {
            g_openings.front().queue.pop_front(), ++g_inputsTaken, ++g_pace.passed;
            continue;
        }
        if (Inject(front)) {
            if (g_stopped || g_role != Role::Player || Opening() != opening) return;
            g_batchOpen = true, g_batchFrame = front.frame;
            g_openings.front().queue.pop_front(), ++g_inputsTaken;
            g_injectFrame = g_frames;
            g_waitLogged = false;
            continue;
        }
        char const* const flight = InFlight(front.panel);
        size_t const waiting = g_openings.front().queue.size();
        if (!g_waitLogged || (flight && flight != g_waitWhy)) {
            g_waitLogged = true, g_waitWhy = flight;
            Log("mirror: the host's menu %s isn't open here yet: %zu inputs wait for it (in flight here: %s; %.0f frames a second here)", front.panel.c_str(), waiting,
                flight ? flight : "nothing yet", g_pace.fps);
        }
        if (!flight && HostWentOn()) {
            Log("mirror: WARNING the host's menu %s isn't open here and nothing here brings it, the host gone on past it; %zu inputs dropped",
                front.panel.c_str(), waiting);
            Stop();
            return g_game.CannotFollow("a menu of the host's never opened here");
        }
        return;
    }
}

void ReleaseOwn() {
    if (g_role == Role::None || g_stopped || !g_own.down) return;
    if (g_role == Role::Player) {
        Log("mirror: our button came up outside %s: the host gets its release", g_own.panel.c_str());
        return SendRelease({{kOff, kOff}, {}, {}});
    }
    g_own.down = false;
    if (g_buttonDown && g_downBy == 0) return HoldEnds(nullptr);
    for (size_t i = g_partnerQueue.size(); i-- > 0;) {
        PartnerItem const& it = g_partnerQueue[i];
        if (it.slot != 0 || !it.m.mouse) continue;
        bool const press = TypeOf(it.m.event) == kMouseDown;
        g_partnerQueue.erase(g_partnerQueue.begin() + static_cast<std::ptrdiff_t>(i));
        if (press) break;
    }
}

}

void SetGame(Game const& game) {
    g_game = game;
}

bool Ready() {
    if (g_game.ToPlayers && g_game.ToHost && g_game.OwnSlot && g_game.CannotFollow) return true;
    Log("mirror: ERROR a part of the game's side isn't set (menustream::SetGame)");
    return false;
}

Role Now() {
    return g_role;
}

uint32_t Opening() {
    if (g_role == Role::Host) return g_opening;
    return g_role == Role::Player && !g_openings.empty() ? g_openings.front().number : 0;
}

uint32_t NewNumber() {
    return ++g_lastNumber;
}

static void Send() {
    for (Event& m : g_outbox) m.opening = g_opening, g_game.ToPlayers(m);
    g_outbox.clear();
}

void Begin(Role role, uint32_t opening) {
    if (role == Role::Player && g_role == Role::Player) {
        if (g_stopped || OpeningOf(opening)) return;
        if (g_openings.size() >= kMostOpenings) {
            Log("mirror: WARNING the host's opening %u would be the %zuth to wait here: our copy of %u never ends", opening, g_openings.size() + 1, g_openings.front().number);
            Stop();
            return g_game.CannotFollow("our copy of a menu of the host's never ended");
        }
        g_openings.emplace_back().number = opening;
        return Log("mirror: the host's opening %u waits behind %u, whose steps aren't all taken here", opening, g_openings.front().number);
    }
    if (role == Role::Host && g_role == Role::Host) Close();
    else if (g_role != Role::None) End();
    g_role = role, g_stopped = false;
    g_logged = 0;
    g_mouse = {}, g_said = {}, g_pace = {}, g_missingLogged = 0, g_elsewhereLogged = 0;
    g_frames = 0;
    g_ownSent = 0, g_ownLogged = 0;
    Enter();
    g_openings.clear();
    if (role == Role::Player) g_openings.emplace_back().number = opening;
    g_opening = role == Role::Host ? opening : 0;
    g_hostFrame = 0, g_streamSteps.clear(), g_settled = 0, g_rested.clear(), g_takingItem = false;
    for (Partner& p : g_partners) p = {};
    g_partnerQueue.clear(), g_partnerFrom = 0, g_partnerDropTag.clear(), g_partnerTaken = 0, g_partnerDropped = 0, g_partnerLogged = 0, g_hostMovesHeld = 0, g_lastMouseFrom = 0;
    g_outbox.clear(), g_inputsTaken = g_inputsReceived;
    g_takingPad = false, g_buttonDown = false, g_ownRelease = false, g_owed.clear(), g_mouseKnown.clear(), g_refusedLogged = 0, g_haveRefusedMove = false, g_strayLogged = 0;
}

void Close() {
    if (g_role != Role::Host) return;
    Event e{};
    e.ended = true;
    e.frame = g_hostFrame + 1;
    g_mouse = {};
    Put(e, true);
    Send();
    End();
}

void End() {
    if (g_role == Role::None) return;
    if (g_role == Role::Host)
        Log("mirror: the players' input our movie took: %u, dropped %u; our own moves held back during their clicks: %u", g_partnerTaken,
            g_partnerDropped, g_hostMovesHeld);
    else Log("mirror: our own input sent to the host: %u", g_ownSent);
    g_role = Role::None;
    g_openings.clear(), g_opening = 0;
    g_mouse = {}, g_pressed = {}, g_letGo = nullptr, g_anchor = {};
    g_haveOwnDrag = false, g_own = {}, g_mine = {};
    for (Partner& p : g_partners) p = {};
    g_partnerQueue.clear(), g_streamSteps.clear(), g_settled = 0, g_rested.clear(), g_outbox.clear();
    g_waitLogged = false;
    g_buttonDown = false, g_owed.clear();
}

void Stop() {
    ReleaseOwn();
    g_stopped = true;
    for (OpeningQueue& o : g_openings) o.queue.clear();
}

void Flush() {
    Say(false);
    Send();
}

uint32_t Own(uint8_t own, char const* panel, std::string text) {
    if (g_role == Role::None || g_stopped || !own) return 0;
    if (g_role == Role::Player && g_injecting) return 0;
    Event e{};
    e.panel = panel, e.own = own, e.text = std::move(text);
    if (g_role == Role::Host) {
        e.frame = g_hostFrame + 1;
        Put(e, true);
        return Steps();
    }
    e.opening = Opening(), e.seen = g_streamTaken;
    FlushOwnDrag();
    g_game.ToHost(e);
    ++g_ownSent;
    Log("mirror: our own %s step %u goes to the host (the host's steps seen %u)", panel, own, e.seen);
    return g_ownSent;
}

void PageTurned(char const* panel) {
    if (g_role != Role::Host) return;
    g_mouseKnown.erase(panel), g_said.step = true;
    size_t dropped = 0;
    std::deque<PartnerItem> stay;
    for (PartnerItem& it : g_partnerQueue) {
        if (it.slot || it.force) {
            stay.push_back(std::move(it));
            continue;
        }
        ++dropped;
        Undelivered(it);
    }
    g_partnerQueue = std::move(stay);
    g_haveRefusedMove = false;
    if (dropped) Log("mirror: our %s shows another page: %zu waiting inputs of our own were for the one before", panel, dropped);
}

bool OnMovieEvent(void* movie, void const* event) {
    if (g_injecting || g_role == Role::None || !movie || !event) return true;
    if (g_game.Local && g_game.Local(movie)) {
        if (TypeOf(event) == kMouseUp && IsLeft(event)) LetGo();
        return true;
    }
    if (g_role == Role::Player) return ForwardOwn(movie, event), false;
    UBioSFPanel* focus = flash::FocusPanel();
    if (!focus || flash::Movie::Of(focus).Raw() != movie) {
        if (TypeOf(event) == kMouseUp && IsLeft(event)) LetGo();
        return true;
    }
    Event m{};
    char const* tag = focus->nmTag.GetName();
    m.panel = tag ? tag : "";
    memcpy(m.event, event, sizeof m.event);
    m.from = g_partnerFrom;
    m.frame = g_hostFrame;
    int type = TypeOf(event);
    m.pad = g_takingItem ? g_takingPad : IsKey(type) && g_game.OnPad && g_game.OnPad();
    flash::StageTransform const t = IsMouse(type) ? flash::Movie(movie).Transform() : flash::StageTransform{};
    float x = 0, y = 0;
    if (IsMouse(type)) {
        memcpy(&x, static_cast<uint8_t const*>(event) + 4, sizeof x);
        memcpy(&y, static_cast<uint8_t const*>(event) + 8, sizeof y);
        m.mouse = true;
        m.where.stage[0] = t.StageX(x), m.where.stage[1] = t.StageY(y);
    }
    if (!g_takingItem && IsInput(type)) {
        if (g_game.Refuses && g_game.Refuses(m)) {
            if (type == kMouseMove) g_refusedMove = m, g_haveRefusedMove = true;
            else if (type != kMouseUp && type != kKeyUp) Log("mirror: our own %s event %d (key %d) dropped: the game refuses it now", m.panel.c_str(), type, IsKey(type) ? m.event[4] : 0);
            return false;
        }
        if (type == kMouseMove) g_haveRefusedMove = false;
    }
    if (IsMouse(type)) {
        if (!g_takingItem) {
            Points(movie, m);
            if (type == kMouseDown && IsLeft(event)) g_own = {true, movie, m.panel, {}, place::Press(movie, m.where.stage), g_game.WindowActive && g_game.WindowActive()};
            if (type == kMouseUp && IsLeft(event)) g_own.down = false;
            if (g_own.movie == movie) g_own.stage[0] = m.where.stage[0], g_own.stage[1] = m.where.stage[1];
        }
        bool const inFlight = !g_takingItem && PartnerInFlight();
        if (inFlight && type == kMouseMove) return ++g_hostMovesHeld, false;
        bool const unplaced = g_game.pressFromElsewhere && !g_takingItem && !g_buttonDown && (type == kMouseMove || type == kMouseDown) &&
                              !g_mouseKnown.contains(m.panel);
        if (inFlight || (!g_takingItem && type != kMouseMove && g_lastMouseFrom != 0) || unplaced) {
            Event held{};
            held.panel = m.panel, memcpy(held.event, m.event, sizeof held.event), held.mouse = true, held.where = m.where;
            Event move = held;
            SetType(&move, kMouseMove);
            g_partnerQueue.push_back({0, move, false});
            if (type == kMouseMove) return false;
            g_partnerQueue.push_back({0, held, false});
            if (inFlight || g_lastMouseFrom != 0) Log("mirror: our own %s mouse event %d waits for a player's click (its move to our place first)", m.panel.c_str(), type);
            else Log("mirror: our own %s mouse event %d waits: the first on that menu (a move off the buttons and one to our place first)", m.panel.c_str(), type);
            return false;
        }
        g_lastMouseFrom = m.from;
        if (g_game.pressFromElsewhere && type == kMouseMove) g_mouseKnown.insert(m.panel);
        if (g_logged < 6)
            ++g_logged, Log("mirror: %s mouse %d at %.1f,%.1f px -> stage %.1f,%.1f (transform %.4f %.4f %.1f %.1f)", m.panel.c_str(), type, x, y,
                            m.where.stage[0], m.where.stage[1], t.sx, t.sy, t.ox, t.oy);
        if (type == kMouseMove && !g_takingItem) {
            Look(movie, m.panel, m.where.stage, 0), g_mouse.moved = true;
            return true;
        }
        if (type != kMouseMove && g_mouse.movie == movie) Say(true);
        if (m.from != kNobody) {
            Look(movie, m.panel, m.where.stage, m.from);
            m.where = g_mouse.now;
            if (type == kMouseMove) m.passes = PassesAt(g_mouse.drags, g_mouse.taker);
        }
    } else {
        if (m.pad && !g_takingItem && HidePointer(0, g_opening)) TellHidden();
        if (m.pad && !g_takingItem && g_game.Before) return g_partnerQueue.push_back({0, m, false}), false;
        if (g_logged < 12) {
            ++g_logged;
            Log("mirror: %s event %d (%02x %02x %02x %02x %02x %02x %02x %02x)", m.panel.c_str(), type, m.event[4], m.event[5], m.event[6], m.event[7],
                m.event[8], m.event[9], m.event[16], m.event[17]);
        }
    }
    if (!IsInput(type)) return true;
    if (type == kMouseDown && IsLeft(event)) {
        if (g_buttonDown && g_downMovie != movie) HoldEnds(movie);
        g_buttonDown = true, g_downBy = m.from, g_downMovie = movie, g_downPanel = m.panel, g_pressed = place::Press(movie, m.where.stage, g_takingItem ? g_takingOn : std::string()), g_letGo = nullptr;
    }
    if (type == kMouseUp && IsLeft(event)) {
        if (g_buttonDown && (g_downMovie == movie || g_downBy == m.from)) HoldEnds(movie);
        g_ownRelease = !g_takingItem;
    }
    if (!g_takingItem) Before(movie, event, m);
    Put(m, IsStep(type));
    if (m.mouse) {
        g_said = {movie, m.where, m.from == kNobody ? std::string() : g_mouse.taker, IsStep(type)};
        if (m.from == kNobody) g_mouse = {};
        else if (type != kMouseMove) Look(movie, m.panel, m.where.stage, m.from);
        g_mouse.moved = false;
        if (type == kMouseDown && g_mouse.movie) g_said.where = g_mouse.now;
    }
    return true;
}

bool Putting() {
    return g_injecting || g_takingItem;
}

void FromHost(Event const& m) {
    if (g_role != Role::Player || g_stopped || Refused(m, "the host's")) return;
    OpeningQueue* const o = OpeningOf(m.opening);
    if (!o) {
        if (g_strayLogged++ < 12) Log("mirror: WARNING a step of the host's opening %u, which never began here, dropped", m.opening);
        return;
    }
    o->queue.push_back(Checked(m)), o->queue.back().came = NowMs(), ++g_inputsReceived;
}

bool FromPlayer(int slot, Event const& e) {
    if (g_role != Role::Host || slot < 1 || slot > session::kSlots || Refused(e, "a player's")) return false;
    if (e.opening != g_opening) {
        ++g_partnerDropped;
        TellDropped(slot, e, TypeOf(e.event));
        if (g_strayLogged++ < 12) Log("mirror: player %d's input in opening %u dropped: ours is %u", slot + 1, e.opening, g_opening);
        return false;
    }
    Event const m = Checked(e);
    if (m.own) return g_partnerQueue.push_back({slot, m}), false;
    Partner& p = g_partners[slot - 1];
    int const type = TypeOf(m.event);
    bool const shows = m.mouse && p.pointer.At(m);
    auto push = [&](Event const& e) { g_partnerQueue.push_back({slot, e}); };
    if (type == kMouseMove) {
        if (!p.held) return shows;
        auto const last = std::find_if(g_partnerQueue.rbegin(), g_partnerQueue.rend(), [slot](PartnerItem const& it) { return it.slot == slot; });
        if (last != g_partnerQueue.rend() && !last->m.own && TypeOf(last->m.event) == kMouseMove) last->m = m;
        else push(m);
        return shows;
    }
    if (m.mouse) {
        Event move = m;
        SetType(&move, kMouseMove);
        g_partnerQueue.push_back({slot, move, false, type});
        push(m);
        if (type == kMouseDown && IsLeft(m.event)) p.held = true;
        if (type == kMouseUp && IsLeft(m.event)) p.held = false;
        return true;
    }
    push(m);
    return false;
}

bool HidePointer(int slot, uint32_t opening) {
    if (g_role != Role::Host || opening != g_opening || slot < 0 || slot > session::kSlots) return false;
    if (slot) return g_partners[slot - 1].pointer.Hide();
    if (!g_mine.p.Hide() || g_mine.saidPanel.empty()) return false;
    g_mine.saidPanel.clear();
    return true;
}

void OtherPointer(int slot, uint32_t opening, char const* panel, place::Place const& where) {
    if (g_role != Role::Player || slot < 0 || slot > session::kSlots || slot == g_game.OwnSlot()) return;
    if (!*panel) {
        bool had = false;
        for (OpeningQueue& o : g_openings) had = std::exchange(o.others[slot], {}).have || had;
        if (had) Log("mirror: player %d's pointer over our creation is gone (it left%s)", slot + 1, g_game.OnPad ? ", or plays on a pad" : "");
        return;
    }
    OpeningQueue* const o = OpeningOf(opening);
    if (!o) return;
    MenuPointer& p = o->others[slot];
    if (!p.have) Log("mirror: player %d's pointer shows over our creation (the host's word)", slot + 1);
    p.have = true, p.panel = panel, p.where = where;
}

bool PlayerGone(int slot) {
    if (g_role != Role::Host || slot < 1 || slot > session::kSlots) return false;
    Partner& p = g_partners[slot - 1];
    std::erase_if(g_partnerQueue, [slot](PartnerItem const& it) { return it.slot == slot; });
    bool const down = p.down && p.pointer.have;
    if (down) {
        Event up{};
        up.panel = p.pointer.panel, up.mouse = true, up.where = p.pointer.where;
        SetType(&up, kMouseUp);
        g_partnerQueue.push_back({slot, up, true});
    }
    Log("mirror: player %d left our creation: its pointer gone%s", slot + 1, down ? ", its held button released" : "");
    p = {};
    p.down = down;
    return true;
}

void LetGo() {
    if (!g_injecting && !g_takingItem) ReleaseOwn();
}

void ReleaseWhenAway() {
    if (!g_own.down || g_stopped || !g_own.active || g_game.WindowActive()) return;
    Log("mirror: another window came to the front with our button down in %s: released", g_own.panel.c_str());
    if (g_role == Role::Player) {
        return SendRelease(MovieOf(g_own.panel) == g_own.movie ? place::Of(g_own.movie, g_own.stage, &g_own.pressed) : place::Place{{g_own.stage[0], g_own.stage[1]}, {}, {}});
    }
    g_own.down = false;
    Event up{};
    up.panel = g_own.panel, up.mouse = true, up.where.stage[0] = g_own.stage[0], up.where.stage[1] = g_own.stage[1];
    SetType(&up, kMouseMove), g_partnerQueue.push_back({0, up, true});
    SetType(&up, kMouseUp), g_partnerQueue.push_back({0, up, true});
}

void FrameStart() {
    if (g_role != Role::None) ReleaseWhenAway();
    if (g_role == Role::Host) {
        Say(false);
        Send();
        PointerDue();
        if (g_game.AtRest) g_game.AtRest();
        Settle();
        ++g_hostFrame;
        Released();
        if (UBioSFPanel* const focus = flash::FocusPanel(); g_mouse.movie && focus && flash::Movie::Of(focus).Raw() == g_mouse.movie) Look(g_mouse.movie, g_mouse.panel, g_mouse.now.stage, g_mouse.from);
        if (g_haveRefusedMove && !g_game.Refuses(g_refusedMove)) g_partnerQueue.push_back({0, g_refusedMove}), g_haveRefusedMove = false;
        if (!GiveOwed() && NextItem()) {
            PartnerItem const it = g_partnerQueue.front();
            g_partnerQueue.pop_front();
            TakePartnerItem(it);
        }
    }
    if (g_role == Role::Player) ++g_frames, g_batchOpen = false, Released(), g_mouseHere.advanced = g_mouseHere.movie, memcpy(g_mouseHere.advancedAt, g_mouseHere.at, sizeof g_mouseHere.at), FlushOwnDrag(), PointerDue(), Pump(), Follow();
}

void Opened() {
    g_injectFrame = g_frames;
}

place::Held const& Pressed() {
    return g_pressed;
}

bool ButtonDown() {
    return g_buttonDown;
}

uint64_t Frame() {
    return g_role == Role::Host ? g_hostFrame : g_frames;
}

uint64_t Received() {
    return g_inputsReceived;
}

uint64_t Taken() {
    return g_inputsTaken;
}

size_t Skip(char const* panel) {
    if (g_openings.empty()) return 0;
    size_t const dropped = std::erase_if(g_openings.front().queue, [panel](Event const& e) {
        if (_stricmp(e.panel.c_str(), panel) != 0) return false;
        ++g_inputsTaken;
        if (e.own || IsStep(TypeOf(e.event))) ++g_streamTaken;
        return true;
    });
    if (dropped) Log("mirror: %zu waiting inputs for the host's %s skipped: our game is past it", dropped, panel), g_waitLogged = false;
    return dropped;
}

void SkipOpening(uint32_t opening, void (*own)(Event const& e)) {
    if (g_role != Role::Player || g_stopped) return;
    OpeningQueue* const o = OpeningOf(opening);
    if (!o) return;
    o->closed = true, o->skips = own;
    DropsClosed();
}

bool Stopped() {
    return g_stopped;
}

uint32_t Steps() {
    return g_role == Role::Host ? static_cast<uint32_t>(g_streamSteps.size()) : g_streamTaken;
}

bool PanelComing() {
    return !g_stopped && *NextPanel() && InFlight(NextPanel());
}

char const* NextPanel() {
    return g_openings.empty() || g_openings.front().queue.empty() ? "" : g_openings.front().queue.front().panel.c_str();
}

bool PointerOf(unsigned who, Pointer* out) {
    MenuPointer const* p = nullptr;
    if (who >= 1 && who <= session::kSlots && g_role == Role::Host) p = &g_partners[who - 1].pointer;
    else if (who <= session::kSlots && g_role == Role::Player && !g_stopped && !g_openings.empty() && static_cast<int>(who) != g_game.OwnSlot())
        p = &g_openings.front().others[who];
    if (!p || !p->have || p->hidden) return false;
    out->panel = p->panel, out->where = p->where;
    return true;
}

}
