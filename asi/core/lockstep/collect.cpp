// Copyright © 2026 Konstantin Köppe and Dominik König (Mellow Fellows) and contributors (see CONTRIBUTORS)
// SPDX-License-Identifier: LicenseRef-MellowFellows-Noncommercial-1.0
// See LICENSE.md.
#include "core/lockstep/collect.hpp"
#include "core/lockstep/levelstate.hpp"

#include <windows.h>

#include <cstdint>
#include <algorithm>
#include <iterator>
#include <string>
#include <vector>

#include "LESDK/Headers.hpp"
#include "core/base/engine.hpp"
#include "core/base/log.hpp"
#include "core/lockstep/lockstep.hpp"
#include "core/lockstep/game.hpp"
#include "core/lockstep/recorder.hpp"

using namespace mecoop;

namespace collect {
namespace {

constexpr uintptr_t kCollectGarbageRva = engine::kSync.collectGarbage;
constexpr uint64_t kKeepFlags = engine::kSync.collectKeep;
using CollectGarbageFn = void(uint64_t keepFlags, uint32_t fullPurge);
constexpr uintptr_t kPeriodicReturnRva = engine::kSync.periodicCollectReturn;
constexpr double kBoundMs = 180000;
constexpr unsigned kLines = 20;

double NowMs() {
    LARGE_INTEGER freq, now;
    QueryPerformanceFrequency(&freq);
    QueryPerformanceCounter(&now);
    return static_cast<double>(now.QuadPart) * 1000.0 / static_cast<double>(freq.QuadPart);
}

bool g_own = false;
bool g_plant = false, g_plantFull = false;
bool g_following = false;
unsigned g_periodicSkips = 0;
double g_firstSkipMs = 0;
unsigned g_skipped = 0, g_lines = 0, g_ownLines = 0;
uintptr_t g_refusedCallers[32] = {};
unsigned g_refusedCount = 0;
constexpr uintptr_t kPendingUnloadsCountRva = engine::kSync.pendingUnloads + engine::kArrayCount;
constexpr uintptr_t kPendingUnloadsDataRva = engine::kSync.pendingUnloads;
std::vector<std::string> g_flipLevels;
bool g_flipLoadDue = false, g_flipShow = false;
unsigned g_flipMs = 0;
double g_flipUnloadAt = 0;
bool g_armed = false;
std::vector<ULevelStreaming*> g_set;
bool g_ran = false;
OwnRun g_run;
unsigned g_armedLines = 0;
unsigned g_calls = 0;

bool Following() {
    return net::ClientInSession() && lockstep::Driven() && !net::ClientLoading() && !rec::InMapLoad();
}

template <typename F> void ForEachPendingUnload(F&& f) {
    uintptr_t const base = reinterpret_cast<uintptr_t>(GetModuleHandleW(nullptr));
    auto* const* data = *reinterpret_cast<ULevelStreaming* const* const*>(base + kPendingUnloadsDataRva);
    uint32_t const n = EngineUnloads();
    for (uint32_t k = 0; data && k < n; ++k)
        if (data[k]) f(data[k]);
}

ULevelStreaming* StreamingOf(std::string const& package) {
    APlayerController* pc = LocalPlayerController();
    AWorldInfo* world = pc ? pc->WorldInfo : nullptr;
    for (unsigned k = 0; world && k < world->StreamingLevels.Count(); ++k) {
        ULevelStreaming* l = world->StreamingLevels.GetData()[k];
        if (l && package == levelstate::NameOf(l)) return l;
    }
    return nullptr;
}

}

void Run(bool fullPurge, char const* why) {
    auto* collect = reinterpret_cast<CollectGarbageFn*>(reinterpret_cast<uintptr_t>(GetModuleHandleW(nullptr)) + kCollectGarbageRva);
    g_own = true;
    collect(kKeepFlags, fullPurge ? 1u : 0u);
    g_own = false;
    if (g_ownLines++ < 200) Log("collect: a collection of ours (full purge %d): %s", fullPurge ? 1 : 0, why);
}

bool Allow(uintptr_t callerRva, bool fullPurge) {
    ++g_calls;
    if (g_own || !Following()) return true;
    if (g_armed && PendingIs(g_set)) {
        g_ran = true, g_run = {static_cast<uint32_t>(g_set.size()), static_cast<uint32_t>(callerRva), fullPurge};
        g_armed = false;
        g_periodicSkips = 0, g_firstSkipMs = 0;
        if (g_armedLines++ < 200)
            Log("collect: the host's collection that purged levels ran at our own ask, our pending-unload list holding exactly its levels "
                "(caller rva 0x%llx, full purge %d, %zu levels pending unload)",
                static_cast<unsigned long long>(callerRva), fullPurge ? 1 : 0, g_set.size());
        return true;
    }
    ++g_skipped;
    if (callerRva == kPeriodicReturnRva && ++g_periodicSkips == 1) g_firstSkipMs = NowMs();
    bool first = true;
    for (unsigned i = 0; i < g_refusedCount; ++i) first &= g_refusedCallers[i] != callerRva;
    if (first && g_refusedCount < std::size(g_refusedCallers)) {
        g_refusedCallers[g_refusedCount++] = callerRva;
        Log("collect: the first refusal of caller rva 0x%llx (full purge %d) while we follow the host's collections",
            static_cast<unsigned long long>(callerRva), fullPurge ? 1 : 0);
    }
    if (g_lines++ < kLines)
        Log("collect: our own collection (caller rva 0x%llx, full purge %d) skipped: we collect at the host's Collect items (%u skipped, "
            "%u periodic since the host's last)",
            static_cast<unsigned long long>(callerRva), fullPurge ? 1 : 0, g_skipped, g_periodicSkips);
    return false;
}

void AtHostItem(bool fullPurge) {
    g_periodicSkips = 0, g_firstSkipMs = 0;
    Run(fullPurge, "at the host's Collect item");
}

uint32_t EngineUnloads() {
    int32_t const n = *reinterpret_cast<int32_t const*>(reinterpret_cast<uintptr_t>(GetModuleHandleW(nullptr)) + kPendingUnloadsCountRva);
    return n > 0 ? static_cast<uint32_t>(n) : 0u;
}

void PendingUnloads(std::vector<ULevelStreaming*>* out) {
    out->clear();
    ForEachPendingUnload([&](ULevelStreaming* l) {
        if (std::find(out->begin(), out->end(), l) == out->end()) out->push_back(l);
    });
}

bool OnPendingList(ULevelStreaming const* level) {
    bool on = false;
    ForEachPendingUnload([&](ULevelStreaming* l) { on = on || l == level; });
    return on;
}

bool PendingIs(std::vector<ULevelStreaming*> const& set) {
    bool same = EngineUnloads() > 0 || set.empty();
    ForEachPendingUnload([&](ULevelStreaming* l) { same = same && std::find(set.begin(), set.end(), l) != set.end(); });
    for (ULevelStreaming* l : set) same = same && OnPendingList(l);
    return same;
}

void PlantFlip(std::vector<std::string> levels, unsigned ms, bool show) {
    if (g_flipUnloadAt) Log("net test: the last flip's unload not run yet: replaced (a plant)");
    g_flipLevels = std::move(levels), g_flipMs = ms, g_flipShow = show, g_flipLoadDue = true, g_flipUnloadAt = 0;
    Log("net test: %zu levels asked loaded (shown %d) at our next frame start and unloaded %u ms later (a plant)", g_flipLevels.size(), show ? 1 : 0, ms);
}

void ArmPurge(std::vector<ULevelStreaming*> set) {
    if (g_ran) return;
    g_set = std::move(set), g_armed = true;
}

bool Armed() {
    return g_armed;
}

bool TakeRun(OwnRun* out) {
    if (!g_ran) return false;
    if (out) *out = g_run;
    g_ran = false;
    return true;
}

bool RunWaiting() {
    return g_ran;
}

void Disarm() {
    g_armed = false, g_ran = false, g_set.clear();
}

unsigned Calls() {
    return g_calls;
}

void HostCollected() {
    g_periodicSkips = 0, g_firstSkipMs = 0;
}

void PlantNext(bool fullPurge) {
    g_plant = true, g_plantFull = fullPurge;
    Log("net test: one collection at our next frame start, with the periodic call's keep flags, full purge %d (a plant)", fullPurge ? 1 : 0);
}

void FrameStart() {
    if (g_flipLoadDue || (g_flipUnloadAt && NowMs() >= g_flipUnloadAt)) {
        bool const load = g_flipLoadDue;
        std::string text;
        for (std::string const& package : g_flipLevels)
            if (ULevelStreaming* l = StreamingOf(package)) {
                text += (text.empty() ? "" : ", ") + package + (l->LoadedLevel ? " (loaded)" : " (not loaded)");
                l->bShouldBeLoaded = load, l->bShouldBeVisible = load && g_flipShow;
            }
        Log("net test: the flip's levels asked %s: %s", load ? "loaded" : "unloaded", text.c_str());
        if (load) g_flipLoadDue = false, g_flipUnloadAt = NowMs() + g_flipMs;
        else g_flipUnloadAt = 0;
    }
    bool const following = Following();
    if (following != g_following) {
        g_following = following;
        g_periodicSkips = 0, g_firstSkipMs = 0;
        Disarm();
        if (following) Log("collect: we follow the host's collections from here: ours only at its Collect items (%u skipped so far)", g_skipped);
        else Log("collect: our own collections run again (%u skipped while we followed)", g_skipped);
    }
    if (following && g_firstSkipMs && NowMs() - g_firstSkipMs > kBoundMs) {
        Log("collect: WARNING %.0f s since our first skipped periodic collection (%u skipped) and no Collect of the host's came: the host's "
            "world collects nothing (the memory bound)",
            (NowMs() - g_firstSkipMs) / 1000, g_periodicSkips);
        g_firstSkipMs = NowMs();
        net::Diverged("the host's collections stopped coming while we skip our own");
    }
    if (!g_plant) return;
    g_plant = false;
    Run(g_plantFull, g_plantFull ? "the test's plant, a full purge as the block step's" : "the test's plant, as the world tick's periodic one");
}

}
