// Copyright © 2026 Konstantin Köppe and Dominik König (Mellow Fellows) and contributors (see CONTRIBUTORS)
// SPDX-License-Identifier: LicenseRef-MellowFellows-Noncommercial-1.0
// See LICENSE.md.
#pragma once

#include <windows.h>

#include <atomic>
#include <cstdint>

#include "core/loader/stacks.hpp"

namespace mecoop::watchdog {

struct RenderThreadTable {
    struct Global {
        uintptr_t rva;
        uintptr_t namedAt;
    };
    Global healthy;
    Global error;
    Global threaded;
    Global thread;
    Global exiting;
    Global reportGate;
    uintptr_t threadIdLeaRva;
};

struct RenderState {
    bool known = false;
    int healthy = 1, threaded = 0, reportGate = 0, exiting = 0;
    DWORD thread = 0;
    char const* presence = "none";
    char error[400] = "";
};

struct Watch {
    ULONGLONG stopMs;
    HANDLE wake = nullptr;
    void (*woken)() = nullptr;
    void (*poll)(uint64_t ticks, double stopped) = nullptr;
};

void Prepare(RenderThreadTable const& render);
void Start(Watch const& watch);

inline std::atomic<uint64_t> g_ticks{0};
inline std::atomic<uint64_t> g_frameTicks{0};
inline void Tick() { g_ticks.fetch_add(1, std::memory_order_relaxed); }
inline void FrameTick() { g_frameTicks.fetch_add(1, std::memory_order_relaxed); }

DWORD GameThread();
DWORD OwnThread();

DWORD RenderThreadId();
RenderState ReadRenderState();
void LogRenderState(RenderState const& s);

stacks::StackCopy DumpCopy();
void LogAllThreads(double seconds, bool frameStartOnly);

}
