// Copyright © 2026 Konstantin Köppe and Dominik König (Mellow Fellows) and contributors (see CONTRIBUTORS)
// SPDX-License-Identifier: LicenseRef-MellowFellows-Noncommercial-1.0
// See LICENSE.md.
#pragma once

#include <windows.h>

#include <cstdint>
#include <string>

#include "LESDK/Headers.hpp"
#include "core/base/makename.hpp"

namespace mecoop {

constexpr uintptr_t kStaticConstructObjectRva = 0x16d610, kGErrorRva = 0x16b66c8;

inline UObject* ConstructObject(UClass* cls, UObject* outer, std::string const& name, UObject* tmpl = nullptr) {
    using ConstructFn = UObject* (*)(UClass*, UObject*, SFXName, unsigned long long, UObject*, void*, UObject*, void*);
    auto const base = reinterpret_cast<uintptr_t>(GetModuleHandleW(nullptr));
    void* error = *reinterpret_cast<void**>(base + kGErrorRva);
    return reinterpret_cast<ConstructFn>(base + kStaticConstructObjectRva)(cls, outer, MakeName(name), 0, tmpl, error, nullptr, nullptr);
}

}
