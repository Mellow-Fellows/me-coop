// Copyright © 2026 Konstantin Köppe and Dominik König (Mellow Fellows) and contributors (see CONTRIBUTORS)
// SPDX-License-Identifier: LicenseRef-MellowFellows-Noncommercial-1.0
// See LICENSE.md.
#pragma once

#include <cstdint>
#include <string>
#include <string_view>

#include "core/base/module_api.hpp"

namespace mecoop {

std::wstring ExeDir();

std::wstring InstanceName();

std::wstring DataDir(std::wstring_view sub = {});

std::string ToUtf8(std::wstring_view s);
std::wstring FromUtf8(std::string_view s);

bool LogHasWriter();
bool LogOpen(std::wstring const& path);
void LogClose();
void Log(char const* fmt, ...);
void LogCrash();

MECoopLogFile* LogOwnFile();
MECoopLogFile* LogFileAt(std::wstring const& path);
void LogHold(MECoopLogFile* file, uint32_t ms, bool inside);
void LogLimit(MECoopLogFile* file, uint32_t bytes);
bool LogStats(MECoopLogFile* file, MECoopLogStats* stats);

}
