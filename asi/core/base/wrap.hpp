// Copyright © 2026 Konstantin Köppe and Dominik König (Mellow Fellows) and contributors (see CONTRIBUTORS)
// SPDX-License-Identifier: LicenseRef-MellowFellows-Noncommercial-1.0
// See LICENSE.md.
#pragma once

#include <windows.h>

#include <cstdint>

#include "LESDK/Headers.hpp"
#include "core/base/log.hpp"

namespace wrap {

using NativeFn = void (*)(UObject* self, FFrame* stack, void* result);

struct Wrapped {
    wchar_t const* name;
    UFunction* function = nullptr;
    NativeFn original = nullptr;
    NativeFn* indexed = nullptr;
};

inline bool InGameImage(void const* p) {
    auto const base = reinterpret_cast<uintptr_t>(GetModuleHandleW(nullptr));
    auto const* nt = reinterpret_cast<IMAGE_NT_HEADERS const*>(base + reinterpret_cast<IMAGE_DOS_HEADER const*>(base)->e_lfanew);
    auto const a = reinterpret_cast<uintptr_t>(p);
    return a >= base && a < base + nt->OptionalHeader.SizeOfImage;
}

inline bool Wrap(Wrapped& w, NativeFn wrapper) {
    if (w.function) return true;
    UFunction* f = UObject::FindObject<UFunction>(w.name);
    if (!f) return false;
    if (!InGameImage(f->Func)) {
        mecoop::Log("wrap: WARNING %s's entry 0x%llx isn't the game's code (another module's wrapper): not wrapped", mecoop::ToUtf8(w.name).c_str(),
                    static_cast<unsigned long long>(reinterpret_cast<uintptr_t>(f->Func)));
        return false;
    }
    w.function = f;
    w.original = reinterpret_cast<NativeFn>(w.function->Func);
    w.function->Func = reinterpret_cast<void*>(wrapper);
    if (short i = w.function->iNative; i > 0 && GNatives && reinterpret_cast<NativeFn>(GNatives[i]) == w.original) {
        w.indexed = reinterpret_cast<NativeFn*>(&GNatives[i]);
        *w.indexed = wrapper;
    }
    return true;
}

inline bool IndexMissed(Wrapped const& w) {
    return w.function && w.function->iNative > 0 && !w.indexed;
}

inline void Unwrap(Wrapped& w) {
    if (w.indexed) *w.indexed = w.original;
    if (w.function) w.function->Func = reinterpret_cast<void*>(w.original);
    w.function = nullptr;
    w.indexed = nullptr;
}

}
