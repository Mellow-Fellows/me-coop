// Copyright © 2026 Konstantin Köppe and Dominik König (Mellow Fellows) and contributors (see CONTRIBUTORS)
// SPDX-License-Identifier: LicenseRef-MellowFellows-Noncommercial-1.0
// See LICENSE.md.
#include "screens.hpp"

#include <algorithm>
#include <utility>
#include <vector>

#include "LESDK/Headers.hpp"
#include "core/base/log.hpp"
#include "core/base/objref.hpp"
#include "kismet.hpp"

using namespace mecoop;

namespace stepscreens {

namespace {

struct Screen {
    ObjRef<USequenceOp> step;
    bool here = false;
    std::function<void()> close;
    std::function<void()> outcome;
};
std::vector<Screen> g_screens;
std::vector<std::function<void()>> g_orphaned;

void Orphan(Screen& s) {
    if (s.here && s.close) g_orphaned.push_back(std::move(s.close));
}
void DropOver() {
    for (Screen& s : g_screens)
        if (!s.step.Held()) Orphan(s);
    std::erase_if(g_screens, [](Screen const& s) { return !s.step.Held() || !s.step.Held()->bActive; });
}
Screen* Of(USequenceOp* step) {
    auto const it = std::find_if(g_screens.begin(), g_screens.end(), [&](Screen const& s) { return s.step.Held() == step; });
    return it == g_screens.end() ? nullptr : &*it;
}

}

void Began(USequenceOp* step, bool shownHere, std::function<void()> close) {
    std::erase_if(g_screens, [&](Screen const& s) { return s.step.Held() == step; });
    g_screens.push_back({step, shownHere, std::move(close), {}});
}

bool Outcome(USequenceOp* step, std::function<void()> apply) {
    DropOver();
    Screen* const s = Of(step);
    if (!s) return false;
    s->outcome = std::move(apply);
    return true;
}

void BeforeUpdate(USequenceOp* step) {
    if (g_screens.empty()) return;
    Screen* const s = Of(step);
    if (!s || !s->outcome) return;
    std::exchange(s->outcome, {})();
}

void HostEnded(USequenceOp* step) {
    Screen* const s = Of(step);
    if (!s) return;
    Screen const ended = std::move(*s);
    g_screens.erase(g_screens.begin() + (s - g_screens.data()));
    if (!ended.here || !ended.close) return;
    Log("screens: %s ended in the host's game: ours is taken down", kismet::PathOf(step).c_str());
    ended.close();
}

bool Open() {
    DropOver();
    return !g_screens.empty();
}

void Each(std::function<void(USequenceOp*, bool shownHere)> const& fn) {
    DropOver();
    for (Screen const& s : g_screens) fn(s.step.Held(), s.here);
}

void FrameStart() {
    if (g_screens.empty() && g_orphaned.empty()) return;
    DropOver();
    for (std::function<void()> const& close : std::exchange(g_orphaned, {})) close();
}

void MapLoad() {
    for (Screen& s : g_screens) Orphan(s);
    g_screens.clear();
}

}
