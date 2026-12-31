// Copyright © 2026 Konstantin Köppe and Dominik König (Mellow Fellows) and contributors (see CONTRIBUTORS)
// SPDX-License-Identifier: LicenseRef-MellowFellows-Noncommercial-1.0
// See LICENSE.md.
#include <windows.h>

#include <cstdint>
#include <string>

#include "LESDK/Headers.hpp"
#include "common/construct.hpp"
#include "common/engine.hpp"
#include "core/base/reflect.hpp"
#include "core/ui/gfx.hpp"
#include "core/ui/padicon.hpp"
#include "core/ui/pointers.hpp"

namespace {

constexpr uintptr_t kValueReleaseRva = 0xdb81e0;

void ReleaseValue(void* iface, flash::Value* value, void* data) {
    using ReleaseFn = void (*)(void* iface, flash::Value* value, void* data);
    auto release = reinterpret_cast<ReleaseFn>(reinterpret_cast<uintptr_t>(GetModuleHandleW(nullptr)) + kValueReleaseRva);
    release(iface, value, data);
}

UObject* Construct(UClass* cls, UObject* outer, std::string const& name) { return mecoop::ConstructObject(cls, outer, name); }

bool Call(UObject* object, wchar_t const* function, void* parms) { return mecoop::CallFunction(object, function, parms, true); }

[[maybe_unused]] bool const g_gfxSet =
    (flash::SetGfx({ReleaseValue, Construct, mecoop::EngineFindObject, Call, flash::Gfx::Fontlib::Yes}), true);

[[maybe_unused]] bool const g_pointersSet = (pointers::SetGame({0x16862e0, 0x1b9bc30, mecoop::FindFunction, mecoop::ProcessEventAny}), true);

[[maybe_unused]] bool const g_iconsSet = (padicon::SetTextures({
    padicon::Icon{"GUI_SF_SharedAssets.XBox_ControllerIcons_I4", 128},
    padicon::Icon{"GUI_SF_SharedAssets.XBox_ControllerIcons_I1", 128},
    padicon::Icon{"GUI_SF_SharedAssets.XBox_ControllerIcons_IC", 128},
    padicon::Icon{"GUI_SF_SharedAssets.XBox_ControllerIcons_I9", 128},
    padicon::Icon{"GUI_SF_SharedAssets.XBox_ControllerIcons_I21", 128},
    padicon::Icon{"GUI_SF_SharedAssets.XBox_ControllerIcons_I24", 128},
    padicon::Icon{"GUI_SF_SharedAssets.XBox_ControllerIcons_I27", 128},
    padicon::Icon{"GUI_SF_SharedAssets.XBox_ControllerIcons_I2A", 128},
    padicon::Icon{"GUI_SF_SharedAssets.XBox_ControllerIcons_I1B", 128},
    padicon::Icon{"GUI_SF_SharedAssets.XBox_ControllerIcons_I1E", 128},
    padicon::Icon{"GUI_SF_SharedAssets.XBox_ControllerIcons_I3C", 256},
    padicon::Icon{"GUI_SF_SharedAssets.XBox_ControllerIcons_I3F", 256},
    padicon::Icon{"GUI_SF_SharedAssets.XBox_ControllerIcons_I33", 256},
    padicon::Icon{"GUI_SF_SharedAssets.XBox_ControllerIcons_I39", 256},
    padicon::Icon{"GUI_SF_SharedAssets.XBox_ControllerIcons_I36", 256},
    padicon::Icon{"GUI_SF_SharedAssets.XBox_ControllerIcons_I42", 128},
    padicon::Icon{"GUI_SF_SharedAssets.XBox_ControllerIcons_I45", 128},
}), true);

}
