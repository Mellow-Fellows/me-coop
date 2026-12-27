// Copyright © 2026 Konstantin Köppe and Dominik König (Mellow Fellows) and contributors (see CONTRIBUTORS)
// SPDX-License-Identifier: LicenseRef-MellowFellows-Noncommercial-1.0
// See LICENSE.md.
#include "movie.hpp"

#include <windows.h>

#include <algorithm>
#include <atomic>
#include <vector>

#include "LESDK/Headers.hpp"
#include "common/engine.hpp"
#include "core/base/loader_guard.hpp"
#include "core/session/names.hpp"
#include "core/base/counters.hpp"
#include "core/base/log.hpp"
#include "common/module_api.hpp"
#include "core/base/reflect.hpp"
#include "core/lockstep/lockstep.hpp"
#include "notice.hpp"
#include "net.hpp"
#include "core/lockstep/recorder.hpp"

using namespace mecoop;

namespace movie {

namespace {

constexpr uintptr_t kMovieGlobalRva = 0x1b9b410;
constexpr uintptr_t kGameVtableRva = 0x12220c8, kBaseVtableRva = 0x11af3d0;
constexpr size_t kPlayingSlot = 0x58 / 8;

using PlayingFn = int (*)(void* player, wchar_t const* name);
uintptr_t g_base = 0;
MECoopLoaderSetMovieSkipBlockFn* g_setBlock = nullptr;
MECoopLoaderMovieSkipsFn* g_skips = nullptr;
uint32_t g_blockedShown = 0, g_skippedShown = 0;

void* Player() {
    void* player = *reinterpret_cast<void**>(g_base + kMovieGlobalRva);
    if (!player) return nullptr;
    uintptr_t vtable = *reinterpret_cast<uintptr_t*>(player);
    return vtable == g_base + kGameVtableRva || vtable == g_base + kBaseVtableRva ? player : nullptr;
}

bool Playing() {
    void* player = Player();
    if (!player) return false;
    auto playing = reinterpret_cast<PlayingFn>((*reinterpret_cast<void***>(player))[kPlayingSlot]);
    return playing(player, L"") != 0;
}

double NowMs() {
    LARGE_INTEGER now, frequency;
    QueryPerformanceCounter(&now);
    QueryPerformanceFrequency(&frequency);
    return static_cast<double>(now.QuadPart) * 1000.0 / static_cast<double>(frequency.QuadPart);
}

struct Stretch {
    bool on = false;
    double sinceMs = 0, lastFrameMs = 0, longestFrameMs = 0;
    float worldTime = 0, storyTime = 0;
    uint32_t pass = 0;
    unsigned frames = 0;
} g_stretch;
double g_lastFrameMs = 0;
float g_dilation = 1.0f;
unsigned g_dilationLines = 0;

uint32_t PassNow() {
    uint32_t world = 0, pass = 0;
    bool inPass = false;
    uint8_t hostWorld = 0;
    if (lockstep::Driven()) lockstep::ReplayedPass(&hostWorld, &pass);
    else rec::Position(&world, &pass, &inPass);
    return pass;
}

constexpr uintptr_t kMovieStepsRva = 0x1b9ec88;
struct MovieSteps {
    void** data;
    int32_t count, max;
};

}

void OnMapLoadEntry() {
    if (!g_base) return;
    auto* steps = reinterpret_cast<MovieSteps*>(g_base + kMovieStepsRva);
    if (steps->count <= 0) return;
    Log("movie: a map load starts with %d story movie step(s) of the old world still running: taken out of the game's movie queue, which would "
        "hold back every later movie",
        steps->count);
    steps->count = 0;
}

bool Install() {
    g_base = reinterpret_cast<uintptr_t>(GetModuleHandleW(nullptr));
    HMODULE loader = GetModuleHandleW(MECOOP_LOADER_FILE);
    g_setBlock = loader ? reinterpret_cast<MECoopLoaderSetMovieSkipBlockFn*>(GetProcAddress(loader, MECOOP_LOADER_SETMOVIESKIPBLOCK)) : nullptr;
    g_skips = loader ? reinterpret_cast<MECoopLoaderMovieSkipsFn*>(GetProcAddress(loader, MECOOP_LOADER_MOVIESKIPS)) : nullptr;
    if (g_skips) g_skips(&g_blockedShown, &g_skippedShown);
    return g_setBlock && g_skips;
}

void Uninstall() {
    if (g_setBlock) g_setBlock(false);
}

void FrameStart() {
    if (!g_base) return;
    double now = NowMs();
    double frameMs = g_lastFrameMs ? now - g_lastFrameMs : 0;
    g_lastFrameMs = now;
    if (!g_setBlock || !g_skips) return;
    g_setBlock(lockstep::Driven());
    uint32_t blocked = 0, skipped = 0;
    g_skips(&blocked, &skipped);
    if (blocked != g_blockedShown) {
        g_blockedShown = blocked;
        Log("movie: our skip of a movie blocked (%u so far): only Shepard's player skips, no note", blocked);
    }
    if (skipped != g_skippedShown)
        g_skippedShown = skipped, Log("movie: our player's skip key reached the movie player (%u so far; it skips only a movie its config lists)", skipped);
    if (APlayerController* p = LocalPlayerController(); p && p->WorldInfo && p->WorldInfo->TimeDilation != g_dilation) {
        {
            float const now = p->WorldInfo->TimeDilation;
            counters::Add("movie: X15: time dilation", now == 1.0f && g_dilation < 1.0f ? "back to 1.000 from slow motion" : now < 1.0f ? "slow motion" : "other",
                          "%.3f (was %.3f)", now, g_dilation);
        }
        if (g_dilationLines++ < 400)
            Log("movie: X15: time dilation %.3f (was %.3f) at our frame start, pass %u", p->WorldInfo->TimeDilation, g_dilation, PassNow());
        g_dilation = p->WorldInfo->TimeDilation;
    }
    APlayerController* pc = LocalPlayerController();
    AWorldInfo* world = pc ? pc->WorldInfo : nullptr;
    bool playing = world && Playing();
    if (playing && !g_stretch.on) {
        g_stretch = {};
        g_stretch.on = true, g_stretch.sinceMs = now, g_stretch.lastFrameMs = frameMs;
        g_stretch.worldTime = world->TimeSeconds, g_stretch.storyTime = world->GameTimeSeconds, g_stretch.pass = PassNow();
        Log("movie: X17: a movie plays from here (world time %.3f, story time %.3f, pass %u; the frame before it took %.0f ms)", world->TimeSeconds,
            world->GameTimeSeconds, g_stretch.pass, frameMs);
    } else if (playing) {
        ++g_stretch.frames;
        g_stretch.longestFrameMs = std::max(g_stretch.longestFrameMs, frameMs);
    } else if (g_stretch.on) {
        g_stretch.on = false;
        Log("movie: X17: the movie ended after %.0f ms: world time +%.3f, story time +%.3f, passes +%u, %u frames (longest %.0f ms; this one %.0f ms)",
            now - g_stretch.sinceMs, world ? world->TimeSeconds - g_stretch.worldTime : 0.f, world ? world->GameTimeSeconds - g_stretch.storyTime : 0.f,
            PassNow() - g_stretch.pass, g_stretch.frames, g_stretch.longestFrameMs, frameMs);
    }
}

}
