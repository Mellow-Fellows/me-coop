// Copyright © 2026 Konstantin Köppe and Dominik König (Mellow Fellows) and contributors (see CONTRIBUTORS)
// SPDX-License-Identifier: LicenseRef-MellowFellows-Noncommercial-1.0
// See LICENSE.md.
#include "core/ui/shared_screens.hpp"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstring>
#include <span>
#include <string>

#include "LESDK/Headers.hpp"
#include "core/base/log.hpp"
#include "core/ui/biosf.hpp"

using namespace mecoop;

namespace sharedscreens {
namespace {

using menustream::Event;
constexpr int kMouseMove = 1, kButtonDown = 2, kButtonUp = 3, kKeyDown = 5;

constinit std::array<Screen, 24> g_screens{};
constinit size_t g_count = 0;
constinit Side g_side{};
void (*g_cannotFollow)(char const* why) = nullptr;

std::span<Screen const> Screens() { return {g_screens.data(), std::min(g_count, g_screens.size())}; }

UBioSFPanel* PanelOf(Screen const& s) { return s.find ? s.find() : flash::FindPanel(s.panel); }
UBioSFPanel* SharedPanel(Screen const& s) {
    UBioSFPanel* const p = PanelOf(s);
    return p && (!s.shared || s.shared(p)) ? p : nullptr;
}

Screen const* ScreenOf(void* movie) {
    for (Screen const& s : Screens())
        if (UBioSFPanel* const p = SharedPanel(s); p && flash::Movie::Of(p).Raw() == movie) return &s;
    return nullptr;
}
Screen const* ScreenOf(std::string const& panel) {
    Screen const* first = nullptr;
    for (Screen const& s : Screens()) {
        if (_stricmp(panel.c_str(), s.panel) != 0) continue;
        if (SharedPanel(s)) return &s;
        if (!first) first = &s;
    }
    return first;
}

int TypeOf(Event const& e) {
    int type;
    std::memcpy(&type, e.event, sizeof type);
    return type;
}

void PointerGone(int from, uint32_t opening) {
    if (menustream::HidePointer(from, opening)) g_side.pointer({opening, from, {}, {}}, from);
}

bool SetStream() {
    menustream::SetGame({
        .ToPlayers = g_side.toPlayers,
        .ToHost = [](Event const& e) {
            if (Screen const* const s = ScreenOf(e.panel); s && s->hostAlone && TypeOf(e) != kMouseMove) {
                if (s->ownPress && s->ownPress(e)) return;
                if (e.pad) OwnPointerGone();
                if ((TypeOf(e) == kButtonDown || TypeOf(e) == kKeyDown) && g_side.hostAlonePress) g_side.hostAlonePress();
                return;
            }
            g_side.toHost(e);
        },
        .OwnSlot = g_side.ownSlot,
        .CannotFollow = [](char const* why) {
            if (g_cannotFollow) g_cannotFollow(why);
        },
        .Local = [](void* movie) { return !ScreenOf(movie); },
        .WindowActive = flash::WindowActive,
        .BeforeNext = [] {
            for (Screen const& s : Screens())
                if (s.beforeNext && s.beforeNext()) return true;
            return false;
        },
        .PanelOf = [](std::string const& panel) -> UBioSFPanel* {
            Screen const* const s = ScreenOf(panel);
            return s ? PanelOf(*s) : flash::FindPanel(panel.c_str());
        },
        .InFlight = [](std::string const& panel, UBioSFPanel* open, char const* tag) -> char const* {
            for (Screen const& s : Screens())
                if (char const* const why = s.inFlight ? s.inFlight(panel, open, tag) : nullptr) return why;
            return nullptr;
        },
        .TakeOwn = [](Event const& e) {
            Screen const* const s = ScreenOf(e.panel);
            return s && s->takeOwn && s->takeOwn(e);
        },
        .OnPad = g_side.onPad,
        .Before = [](Event const& e) {
            if (Screen const* const s = ScreenOf(e.panel); s && s->before) s->before(e);
        },
        .CopyTakes = [](Event const& e) {
            Screen const* const s = ScreenOf(e.panel);
            return !s || !s->copyTakes || s->copyTakes(e);
        },
        .ForgetClick = g_side.forgetClick,
        .Refuses = [](Event const& e) {
            Screen const* const s = ScreenOf(e.panel);
            return s && s->refuses && s->refuses(e);
        },
        .SameSince = [](int slot, Event const& e) {
            Screen const* const s = ScreenOf(e.panel);
            return s && s->sameSince && s->sameSince(slot, e);
        },
        .Dropped = [](int slot, Event const& e) {
            if (g_side.dropped) g_side.dropped(slot, e.panel);
        },
        .AtRest = [] {
            for (Screen const& s : Screens())
                if (s.atRest) s.atRest();
        },
        .Turns = [](Event const& e) {
            Screen const* const s = ScreenOf(e.panel);
            return s && s->turns && s->turns(e);
        },
        .Rests = [](std::string const& panel) {
            Screen const* const s = ScreenOf(panel);
            return s && s->rests ? s->rests() : std::string();
        },
        .pressFromElsewhere = true,
        .skipStillMoves = true,
        .ToShared = [](std::string const& panel, void* movie, float stage[2]) {
            if (Screen const* const s = ScreenOf(panel); s && s->toShared) s->toShared(movie, stage);
        },
        .FromShared = [](std::string const& panel, void* movie, float stage[2]) {
            if (Screen const* const s = ScreenOf(panel); s && s->fromShared) s->fromShared(movie, stage);
        },
    });
    return true;
}

}

bool Add(Screen const& screen) {
    if (g_count < g_screens.size()) g_screens[g_count] = screen;
    return ++g_count, true;
}

bool SetSide(Side const& side) { return g_side = side, SetStream(); }

bool Ready() {
    if (g_count > g_screens.size()) return Log("shared screens: ERROR %zu screens, room for %zu: the last ones would be each player's own", g_count, g_screens.size()), false;
    if (!g_side.hosting || !g_side.ownSlot || !g_side.toPlayers || !g_side.toHost || !g_side.pointer) return Log("shared screens: ERROR a part of the game's side isn't set"), false;
    return menustream::Ready();
}

bool Up() {
    for (Screen const& s : Screens())
        if (SharedPanel(s)) return true;
    return false;
}

void EachUp(std::function<void(char const* panel, std::string const& shows)> const& screen) {
    for (Screen const& s : Screens())
        if (s.up ? s.up() : SharedPanel(s) != nullptr) screen(s.panel, s.shows ? s.shows() : s.rests ? s.rests() : std::string("open"));
}

void Begin(menustream::Role role, uint32_t opening, void (*cannotFollow)(char const* why)) {
    g_cannotFollow = cannotFollow;
    menustream::Begin(role, opening);
}

UBioSFPanel* PointedAt(menustream::Pointer* p) {
    Screen const* const s = ScreenOf(p->panel);
    UBioSFPanel* const panel = s ? SharedPanel(*s) : nullptr;
    void* const movie = flash::Movie::Of(panel).Raw();
    if (!movie) return nullptr;
    if (s->fromShared) {
        float stage[2] = {p->stageX, p->stageY};
        s->fromShared(movie, stage);
        p->stageX = stage[0], p->stageY = stage[1];
    }
    return panel;
}

void OwnPointerGone() {
    uint32_t const opening = menustream::Opening();
    int const slot = g_side.ownSlot();
    if (!g_side.hosting() && slot && opening) g_side.pointer({opening, slot, {}, {}}, 0);
}

bool OnMovieEvent(void* movie, void const* event) {
    int type = 0, button = 0;
    if (event) std::memcpy(&type, event, sizeof type), std::memcpy(&button, static_cast<char const*>(event) + 16, sizeof button);
    auto const dropped = [type, button] {
        if (type == kButtonUp && button == 0) menustream::LetGo();
        return false;
    };
    for (Screen const& s : Screens())
        if (movie && s.keepsOff && s.keepsOff(movie)) return dropped();
    if (menustream::Now() != menustream::Role::None && movie && event)
        if (Screen const* const s = ScreenOf(movie)) {
            if (s->drops && s->drops(event)) {
                if (type == kButtonDown || type == kKeyDown) Log("shared screens: a press on %s dropped (event %d): it takes no input now", s->panel, type);
                return dropped();
            }
            if (s->keeps && !menustream::Putting() && s->keeps(movie, event)) return dropped();
        }
    return menustream::OnMovieEvent(movie, event);
}

void PlayerGone(int slot) {
    if (menustream::PlayerGone(slot)) g_side.pointer({menustream::Opening(), slot, {}, {}}, slot);
}

void FromPlayer(int slot, Event const& e) {
    Screen const* const s = ScreenOf(e.panel);
    if (!s) return;
    if (s->shared && !s->shared(PanelOf(*s))) {
        if (TypeOf(e) == kButtonUp) menustream::FromPlayer(slot, e);
        return;
    }
    if (e.pad) PointerGone(slot, e.opening);
    if (s->hostAlone && (e.own || TypeOf(e) != kMouseMove)) return;
    if (menustream::FromPlayer(slot, e)) g_side.pointer({e.opening, slot, e.panel, {e.stage[0], e.stage[1]}}, slot);
}

void PointerFrom(int from, PointerWord const& p) {
    if (from == 0) menustream::OtherPointer(p.slot, p.opening, p.panel.c_str(), p.stage);
    else if (p.panel.empty()) PointerGone(from, p.opening);
}

}
