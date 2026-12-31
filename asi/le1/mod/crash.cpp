// Copyright © 2026 Konstantin Köppe and Dominik König (Mellow Fellows) and contributors (see CONTRIBUTORS)
// SPDX-License-Identifier: LicenseRef-MellowFellows-Noncommercial-1.0
// See LICENSE.md.
#include "crash.hpp"

#include <windows.h>

#include <cstdio>
#include <cstring>

#include "core/base/log.hpp"
#include "core/net/signs.hpp"
#include "common/module_api.hpp"

using namespace mecoop;

namespace crash {
namespace {

constexpr int kMaxFrames = 64;

LPTOP_LEVEL_EXCEPTION_FILTER g_previousFilter = nullptr;
void (*g_extra)() = nullptr;
void (*g_tell)() = nullptr;
DWORD g_gameThread = 0;
LONG g_telling = 0;
constexpr DWORD kTellMs = 2500;

void DescribeAddress(DWORD64 address, char* out, size_t size) {
    HMODULE module = nullptr;
    char name[MAX_PATH] = "?";
    if (GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                           reinterpret_cast<LPCSTR>(address), &module) &&
        module) {
        GetModuleFileNameA(module, name, sizeof name);
        char const* base = strrchr(name, '\\');
        snprintf(out, size, "%s+0x%llx", base ? base + 1 : name,
                 static_cast<unsigned long long>(address - reinterpret_cast<DWORD64>(module)));
    } else {
        snprintf(out, size, "0x%llx", static_cast<unsigned long long>(address));
    }
}

char const* UnwindFrame(CONTEXT* c, bool faultFrame) {
    __try {
        DWORD64 base = 0;
        PRUNTIME_FUNCTION function = RtlLookupFunctionEntry(faultFrame ? c->Rip : c->Rip - 1, &base, nullptr);
        if (function) {
            void* handlerData = nullptr;
            DWORD64 establisher = 0;
            RtlVirtualUnwind(UNW_FLAG_NHANDLER, base, c->Rip, function, c, &handlerData, &establisher, nullptr);
        } else {
            MEMORY_BASIC_INFORMATION mbi;
            if (!VirtualQuery(reinterpret_cast<void*>(c->Rsp), &mbi, sizeof mbi) || mbi.State != MEM_COMMIT) return "no stack to read there";
            c->Rip = *reinterpret_cast<DWORD64 const*>(c->Rsp);
            c->Rsp += 8;
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return "the unwind itself faulted";
    }
    return c->Rip ? nullptr : "the stack's bottom";
}

void RunExtra() {
    __try {
        g_extra();
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        Log("CRASH:   the mod's own lines faulted");
    }
}

DWORD WINAPI TellThread(void*) {
    __try {
        g_tell();
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        Log("CRASH:   telling the partner faulted: it sees a lost connection");
    }
    return 0;
}

bool InThisModule(DWORD64 address) {
    HMODULE module = nullptr, ours = nullptr;
    GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT, reinterpret_cast<LPCSTR>(&InThisModule), &ours);
    return GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT, reinterpret_cast<LPCSTR>(address),
                              &module) &&
           module == ours;
}

void TellPartner() {
    if (!g_tell || InterlockedExchange(&g_telling, 1)) return;
    if (g_gameThread && GetCurrentThreadId() != g_gameThread) {
        HANDLE game = OpenThread(THREAD_SUSPEND_RESUME | THREAD_GET_CONTEXT, FALSE, g_gameThread);
        CONTEXT c{};
        c.ContextFlags = CONTEXT_CONTROL;
        bool const held = game && SuspendThread(game) != static_cast<DWORD>(-1) && GetThreadContext(game, &c);
        if (game) CloseHandle(game);
        if (!held) return Log("CRASH: the game thread can't be held: the partner isn't told (it sees a lost connection)");
        if (InThisModule(c.Rip)) return Log("CRASH: the game thread stands in the mod's code: the partner isn't told (it sees a lost connection)");
    }
    HANDLE t = CreateThread(nullptr, 0, &TellThread, nullptr, 0, nullptr);
    if (!t) return Log("CRASH: no thread to tell the partner: it sees a lost connection");
    if (WaitForSingleObject(t, kTellMs) != WAIT_OBJECT_0) Log("CRASH: telling the partner took over %lu ms: going on", kTellMs);
    CloseHandle(t);
}

LONG WINAPI CrashFilter(EXCEPTION_POINTERS* info) {
    signs::Hush();
    LogCrash();
    if (info->ExceptionRecord->ExceptionCode == MECOOP_GAME_STOPPED_EXCEPTION) {
        char const* why = info->ExceptionRecord->NumberParameters > 0 ? reinterpret_cast<char const*>(info->ExceptionRecord->ExceptionInformation[0]) : nullptr;
        Log("CRASH: the game stopped: %s (the loader's watchdog; every thread's stack in loader.log)", why ? why : "no reason given");
        Log("CRASH: on thread %lu (the game's: %lu)", GetCurrentThreadId(), g_gameThread);
        if (g_extra) RunExtra();
        return g_previousFilter ? g_previousFilter(info) : EXCEPTION_CONTINUE_SEARCH;
    }
    char where[300];
    CONTEXT c = *info->ContextRecord;
    DescribeAddress(c.Rip, where, sizeof where);
    Log("CRASH: exception 0x%08lx at %s (rip 0x%llx), access %llu at 0x%llx", info->ExceptionRecord->ExceptionCode, where,
        static_cast<unsigned long long>(c.Rip),
        info->ExceptionRecord->NumberParameters > 1 ? static_cast<unsigned long long>(info->ExceptionRecord->ExceptionInformation[0]) : 0ull,
        info->ExceptionRecord->NumberParameters > 1 ? static_cast<unsigned long long>(info->ExceptionRecord->ExceptionInformation[1]) : 0ull);
    Log("CRASH: on thread %lu (the game's: %lu)", GetCurrentThreadId(), g_gameThread);
    Log("CRASH: rax 0x%llx rbx 0x%llx rcx 0x%llx rdx 0x%llx rsi 0x%llx rdi 0x%llx rbp 0x%llx rsp 0x%llx", c.Rax, c.Rbx, c.Rcx, c.Rdx, c.Rsi, c.Rdi, c.Rbp, c.Rsp);
    Log("CRASH: r8 0x%llx r9 0x%llx r10 0x%llx r11 0x%llx r12 0x%llx r13 0x%llx r14 0x%llx r15 0x%llx", c.R8, c.R9, c.R10, c.R11, c.R12, c.R13, c.R14, c.R15);
    Log("CRASH:   #0 %s (rsp 0x%llx)", where, c.Rsp);
    for (int frame = 1; frame < kMaxFrames; ++frame) {
        DWORD64 const below = c.Rsp;
        char const* end = UnwindFrame(&c, frame == 1);
        if (!end && c.Rsp <= below) end = "the stack doesn't move";
        if (end) {
            Log("CRASH:   the unwind ends after frame %d: %s", frame - 1, end);
            break;
        }
        DescribeAddress(c.Rip, where, sizeof where);
        Log("CRASH:   #%d %s (rsp 0x%llx)", frame, where, c.Rsp);
        if (frame == kMaxFrames - 1) Log("CRASH:   the list stops at %d frames, the stack goes on", kMaxFrames);
    }
    if (g_extra) RunExtra();
    TellPartner();
    return g_previousFilter ? g_previousFilter(info) : EXCEPTION_CONTINUE_SEARCH;
}

}

void Install(void (*extra)(), void (*tell)()) {
    g_extra = extra, g_tell = tell;
    g_previousFilter = SetUnhandledExceptionFilter(CrashFilter);
}

void Uninstall() {
    SetUnhandledExceptionFilter(g_previousFilter);
}

void NoteGameThread() {
    g_gameThread = GetCurrentThreadId();
}

}
