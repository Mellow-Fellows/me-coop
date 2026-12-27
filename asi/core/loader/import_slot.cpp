// Copyright © 2026 Konstantin Köppe and Dominik König (Mellow Fellows) and contributors (see CONTRIBUTORS)
// SPDX-License-Identifier: LicenseRef-MellowFellows-Noncommercial-1.0
// See LICENSE.md.
#include "core/loader/import_slot.hpp"

#include <windows.h>

#include <algorithm>

#include "core/base/log.hpp"

namespace mecoop::loader {

static bool Write(void** slot, void* value) {
    MEMORY_BASIC_INFORMATION mbi;
    if (!VirtualQuery(slot, &mbi, sizeof mbi)) return false;
    bool const code = mbi.Protect & (PAGE_EXECUTE | PAGE_EXECUTE_READ | PAGE_EXECUTE_READWRITE | PAGE_EXECUTE_WRITECOPY);
    DWORD old;
    if (!VirtualProtect(slot, sizeof *slot, code ? PAGE_EXECUTE_READWRITE : PAGE_READWRITE, &old)) return false;
    InterlockedExchangePointer(slot, value);
    VirtualProtect(slot, sizeof *slot, old, &old);
    return true;
}

void** ImportSlot(char const* what, wchar_t const* dll, char const* api) {
    HMODULE const module = GetModuleHandleW(dll);
    void* const address = module ? reinterpret_cast<void*>(GetProcAddress(module, api)) : nullptr;
    if (!address) {
        Log("%s: WARNING Windows has no %s", what, api);
        return nullptr;
    }
    auto* base = reinterpret_cast<BYTE*>(GetModuleHandleW(nullptr));
    auto* nt = reinterpret_cast<IMAGE_NT_HEADERS64*>(base + reinterpret_cast<IMAGE_DOS_HEADER*>(base)->e_lfanew);
    BYTE* const end = base + nt->OptionalHeader.SizeOfImage;
    void** found = nullptr;
    unsigned hits = 0;
    MEMORY_BASIC_INFORMATION mbi;
    for (BYTE* at = base; at < end && VirtualQuery(at, &mbi, sizeof mbi); at = static_cast<BYTE*>(mbi.BaseAddress) + mbi.RegionSize) {
        DWORD const p = mbi.Protect & 0xff;
        bool const readable = p == PAGE_READONLY || p == PAGE_READWRITE || p == PAGE_WRITECOPY || p == PAGE_EXECUTE_READ ||
                              p == PAGE_EXECUTE_READWRITE || p == PAGE_EXECUTE_WRITECOPY;
        if (mbi.State != MEM_COMMIT || !readable || (mbi.Protect & PAGE_GUARD)) continue;
        auto* words = static_cast<void**>(mbi.BaseAddress);
        size_t const count = std::min<size_t>(mbi.RegionSize, end - static_cast<BYTE*>(mbi.BaseAddress)) / sizeof(void*);
        for (size_t i = 0; i < count; ++i)
            if (words[i] == address) found = &words[i], ++hits;
    }
    if (hits != 1) {
        Log("%s: WARNING the address of %s is in %u places of the image (expected 1)", what, api, hits);
        return nullptr;
    }
    Log("%s: the slot of %s at rva 0x%llx", what, api, static_cast<unsigned long long>(reinterpret_cast<BYTE*>(found) - base));
    return found;
}

bool SetSlot(void** slot, void* value) {
    static SRWLOCK lock = SRWLOCK_INIT;
    AcquireSRWLockExclusive(&lock);
    bool const set = Write(slot, value);
    ReleaseSRWLockExclusive(&lock);
    return set;
}

}
