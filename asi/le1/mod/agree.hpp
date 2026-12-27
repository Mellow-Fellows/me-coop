// Copyright © 2026 Konstantin Köppe and Dominik König (Mellow Fellows) and contributors (see CONTRIBUTORS)
// SPDX-License-Identifier: LicenseRef-MellowFellows-Noncommercial-1.0
// See LICENSE.md.
#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include "common/protocol.hpp"
#include "core/session/agree.hpp"
#include "core/session/agree_box.hpp"
#include "uilock.hpp"

class UBioSFPanel;
class UObject;
struct FFrame;

namespace agree {

bool Install();
bool ScriptOverride(UObject* self, FFrame* stack, void* result);

uilock::Catch const& BoxCatch();

}
