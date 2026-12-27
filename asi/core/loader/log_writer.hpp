// Copyright © 2026 Konstantin Köppe and Dominik König (Mellow Fellows) and contributors (see CONTRIBUTORS)
// SPDX-License-Identifier: LicenseRef-MellowFellows-Noncommercial-1.0
// See LICENSE.md.
#pragma once

#include <cstddef>
#include <cstdint>

#include "core/base/module_api.hpp"

namespace mecoop::logwriter {

MECoopLogFile* Open(wchar_t const* path);
void Line(MECoopLogFile* file, char const* text, size_t size, size_t stampSize);
void Crash();
void Hold(MECoopLogFile* file, uint32_t ms, uint32_t mode);
void Limit(MECoopLogFile* file, uint32_t bytes);
bool Stats(MECoopLogFile* file, MECoopLogStats* stats);

}
