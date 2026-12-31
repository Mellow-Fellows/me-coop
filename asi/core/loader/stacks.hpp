// Copyright © 2026 Konstantin Köppe and Dominik König (Mellow Fellows) and contributors (see CONTRIBUTORS)
// SPDX-License-Identifier: LicenseRef-MellowFellows-Noncommercial-1.0
// See LICENSE.md.
#pragma once

#include <windows.h>

#include <algorithm>
#include <cstdint>
#include <cstring>

namespace mecoop::stacks {

constexpr size_t kStackCopyBytes = 128 * 1024;
constexpr int kMaxStackFrames = 24;
constexpr size_t kStackSlack = 4096;

struct StackCopy {
    uint8_t* buffer = nullptr;
    uint64_t from = 0;
    size_t bytes = 0;
    uint64_t Begin() const { return reinterpret_cast<uint64_t>(buffer); }
    bool Original(uint64_t v) const { return v >= from && v < from + bytes; }
    bool Copied(uint64_t v) const { return v >= Begin() && v < Begin() + bytes; }
    void Rebase(DWORD64& r) const {
        if (Original(r)) r = r - from + Begin();
    }
    void RebaseAll(CONTEXT& c) const {
        for (DWORD64* r : {&c.Rsp, &c.Rbp, &c.Rbx, &c.Rsi, &c.Rdi, &c.R12, &c.R13, &c.R14, &c.R15}) Rebase(*r);
    }
    void Take(uint64_t rsp, size_t limit) {
        from = 0, bytes = 0;
        MEMORY_BASIC_INFORMATION mbi;
        auto* sp = reinterpret_cast<BYTE const*>(rsp);
        if (VirtualQuery(sp, &mbi, sizeof mbi) && mbi.State == MEM_COMMIT) {
            size_t left = static_cast<size_t>(static_cast<BYTE const*>(mbi.BaseAddress) + mbi.RegionSize - sp);
            from = rsp, bytes = std::min(limit, left) & ~size_t{7};
            memcpy(buffer, sp, bytes);
        }
        memset(buffer + bytes, 0, limit + kStackSlack - bytes);
    }
};

struct Walk {
    uint64_t frames[kMaxStackFrames];
    int count = 0, walked = 0, scanned = 0;
    char const* end = "the frame limit";
};

Walk WalkCopy(CONTEXT c, StackCopy const& stack);

void DescribeCode(uint64_t address, char* out, size_t size);

void LogFrames(DWORD id, Walk const& w, bool probe);

void Prepare();

uint64_t ThreadStart(HANDLE thread);

}
