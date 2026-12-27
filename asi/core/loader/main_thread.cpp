// Copyright © 2026 Konstantin Köppe and Dominik König (Mellow Fellows) and contributors (see CONTRIBUTORS)
// SPDX-License-Identifier: LicenseRef-MellowFellows-Noncommercial-1.0
// See LICENSE.md.
#include "core/loader/main_thread.hpp"

#include <windows.h>
#include <tlhelp32.h>

#include <atomic>

#include "core/base/log.hpp"
#include "core/loader/import_slot.hpp"

namespace mecoop::mainthread {
namespace {

constexpr DWORD kWaitMs = 60'000;

using CounterFn = BOOL WINAPI(LARGE_INTEGER* count);
CounterFn* g_counter = nullptr;
void** g_slot = nullptr;
void (*g_install)() = nullptr;
void (*g_never)() = nullptr;
DWORD g_mainThread = 0;
ULONGLONG g_since = 0;
std::atomic<bool> g_taken{false};

DWORD MainThread() {
    HANDLE const all = CreateToolhelp32Snapshot(TH32CS_SNAPTHREAD, 0);
    if (all == INVALID_HANDLE_VALUE) return 0;
    DWORD first = 0;
    ULONGLONG firstMade = ~0ull;
    THREADENTRY32 entry{};
    entry.dwSize = sizeof entry;
    for (BOOL more = Thread32First(all, &entry); more; more = Thread32Next(all, &entry)) {
        if (entry.th32OwnerProcessID != GetCurrentProcessId()) continue;
        HANDLE const thread = OpenThread(THREAD_QUERY_LIMITED_INFORMATION, FALSE, entry.th32ThreadID);
        if (!thread) continue;
        FILETIME made, ended, kernel, user;
        if (GetThreadTimes(thread, &made, &ended, &kernel, &user)) {
            ULONGLONG const at = (ULONGLONG{made.dwHighDateTime} << 32) | made.dwLowDateTime;
            if (at < firstMade) firstMade = at, first = entry.th32ThreadID;
        }
        CloseHandle(thread);
    }
    CloseHandle(all);
    return first;
}

BOOL WINAPI Counter(LARGE_INTEGER* count) {
    if (GetCurrentThreadId() == g_mainThread && !g_taken.exchange(true)) {
        loader::SetSlot(g_slot, reinterpret_cast<void*>(g_counter));
        Log("main thread: here %llu ms after the attach asked for it", GetTickCount64() - g_since);
        g_install();
    }
    return g_counter(count);
}

DWORD WINAPI Wait(void*) {
    for (bool told = false;; told = true) {
        Sleep(kWaitMs);
        bool const ours = *const_cast<void* volatile*>(g_slot) == reinterpret_cast<void*>(&Counter);
        if (!ours && !g_taken.exchange(true)) {
            Log("main thread: WARNING another program took the slot of QueryPerformanceCounter: nothing is hooked");
            g_never();
        }
        if (g_taken) return 0;
        if (!told) Log("main thread: WARNING no QueryPerformanceCounter call within %lu s; the hooks go in when it comes", kWaitMs / 1000);
    }
}

}

bool Once(void (*install)(), void (*never)()) {
    g_install = install;
    g_never = never;
    g_mainThread = MainThread();
    if (!g_mainThread) {
        Log("main thread: WARNING not found");
        return false;
    }
    g_slot = loader::ImportSlot("main thread", L"kernel32.dll", "QueryPerformanceCounter");
    if (!g_slot) return false;
    g_counter = reinterpret_cast<CounterFn*>(*g_slot);
    g_since = GetTickCount64();
    HANDLE const wait = CreateThread(nullptr, 0, Wait, nullptr, 0, nullptr);
    if (!wait) {
        Log("main thread: WARNING no thread to wait for it");
        return false;
    }
    CloseHandle(wait);
    Log("main thread: %lu; the hooks go in at its next QueryPerformanceCounter", g_mainThread);
    if (loader::SetSlot(g_slot, reinterpret_cast<void*>(&Counter))) return true;
    Log("main thread: WARNING the slot can't be written");
    return g_taken.exchange(true);
}

}
