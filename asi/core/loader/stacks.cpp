// Copyright © 2026 Konstantin Köppe and Dominik König (Mellow Fellows) and contributors (see CONTRIBUTORS)
// SPDX-License-Identifier: LicenseRef-MellowFellows-Noncommercial-1.0
// See LICENSE.md.
#include "core/loader/stacks.hpp"

#include <cstdio>

#include "core/base/log.hpp"

namespace mecoop::stacks {
namespace {

constexpr int kFramesPerLine = 4;

bool IsCode(uint64_t v) {
    MEMORY_BASIC_INFORMATION mbi;
    return v >= 0x10000 && VirtualQuery(reinterpret_cast<void*>(v), &mbi, sizeof mbi) && mbi.State == MEM_COMMIT &&
           (mbi.Protect & (PAGE_EXECUTE | PAGE_EXECUTE_READ | PAGE_EXECUTE_READWRITE | PAGE_EXECUTE_WRITECOPY));
}

int UnwindOnCopy(CONTEXT* c, bool topFrame) {
    __try {
        DWORD64 base = 0;
        PRUNTIME_FUNCTION function = RtlLookupFunctionEntry(topFrame ? c->Rip : c->Rip - 1, &base, nullptr);
        if (!function) {
            if (!topFrame) return 1;
            c->Rip = *reinterpret_cast<DWORD64 const*>(c->Rsp);
            c->Rsp += 8;
            return 0;
        }
        void* handlerData = nullptr;
        DWORD64 establisher = 0;
        RtlVirtualUnwind(UNW_FLAG_NHANDLER, base, c->Rip, function, c, &handlerData, &establisher, nullptr);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return 2;
    }
    return 0;
}

using NtQueryInformationThreadFn = LONG(WINAPI*)(HANDLE, int, void*, ULONG, ULONG*);

NtQueryInformationThreadFn g_queryThread = nullptr;

}

void DescribeCode(uint64_t address, char* out, size_t size) {
    HMODULE module = nullptr;
    char name[MAX_PATH] = "?";
    if (GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT, reinterpret_cast<LPCSTR>(address),
                           &module) &&
        module) {
        GetModuleFileNameA(module, name, sizeof name);
        char const* base = strrchr(name, '\\');
        snprintf(out, size, "%s+0x%llx", base ? base + 1 : name, static_cast<unsigned long long>(address - reinterpret_cast<uint64_t>(module)));
    } else {
        snprintf(out, size, "0x%llx", static_cast<unsigned long long>(address));
    }
}

Walk WalkCopy(CONTEXT c, StackCopy const& stack) {
    Walk w;
    w.frames[w.count++] = c.Rip;
    stack.RebaseAll(c);
    for (;;) {
        if (w.count == kMaxStackFrames) break;
        if (!stack.Copied(c.Rsp)) {
            w.end = c.Rsp == stack.Begin() + stack.bytes ? "the stack's bottom" : "the stack copy's end";
            break;
        }
        DWORD64 const below = c.Rsp;
        int const step = UnwindOnCopy(&c, w.count == 1);
        if (step == 1) {
            w.end = nullptr;
            break;
        }
        if (step == 2) {
            w.end = "the unwind faulted";
            break;
        }
        stack.RebaseAll(c);
        if (c.Rsp > stack.Begin() + stack.bytes) {
            w.end = "the stack copy's end";
            break;
        }
        if (!c.Rip) {
            w.end = "the stack's bottom";
            break;
        }
        if (c.Rsp <= below) {
            w.end = "the stack doesn't move";
            break;
        }
        w.frames[w.count++] = c.Rip;
        ++w.walked;
    }
    if (!w.end) {
        w.end = "no unwind data, then a scan";
        if (stack.Copied(c.Rsp)) {
            auto const* word = reinterpret_cast<uint64_t const*>(c.Rsp);
            auto const* last = reinterpret_cast<uint64_t const*>(stack.buffer + stack.bytes);
            for (; word < last && w.count < kMaxStackFrames; ++word)
                if (IsCode(*word)) w.frames[w.count++] = *word, ++w.scanned;
        }
    }
    return w;
}

void LogFrames(DWORD id, Walk const& w, bool probe) {
    char where[300], line[480];
    size_t used = 0;
    int inLine = 0;
    auto flush = [&] {
        if (probe) Log("first chance:   %lu: %s", id, line);
        else Log("watchdog:   %lu: %s", id, line);
        used = 0, inLine = 0;
    };
    for (int j = 0; j < w.count; ++j) {
        DescribeCode(w.frames[j], where, sizeof where);
        for (int attempt = 0; attempt < 2; ++attempt) {
            if (inLine == kFramesPerLine || attempt == 1) flush();
            int n = snprintf(line + used, sizeof line - used, "%s#%d %s %s", inLine ? "  " : "", j, j == 0 ? "rip" : j <= w.walked ? "walked" : "scanned",
                             where);
            if (n >= 0 && static_cast<size_t>(n) < sizeof line - used) {
                used += static_cast<size_t>(n), ++inLine;
                break;
            }
            line[used] = 0;
            if (!inLine) {
                used = sizeof line - 1, ++inLine;
                break;
            }
        }
    }
    if (inLine) flush();
}

void Prepare() {
    g_queryThread = reinterpret_cast<NtQueryInformationThreadFn>(GetProcAddress(GetModuleHandleW(L"ntdll.dll"), "NtQueryInformationThread"));
}

uint64_t ThreadStart(HANDLE thread) {
    uint64_t start = 0;
    if (g_queryThread) g_queryThread(thread, 9, &start, sizeof start, nullptr);
    return start;
}

}
