// Copyright © 2026 Konstantin Köppe and Dominik König (Mellow Fellows) and contributors (see CONTRIBUTORS)
// SPDX-License-Identifier: LicenseRef-MellowFellows-Noncommercial-1.0
// See LICENSE.md.
#pragma once

#define LESDK_CHECK_OVERRIDE 1
#define LESDK_CHECK(cond, msg) ((cond) ? (void)0 : ::MECoopSdkCheckFailed(#cond, msg, __FILE__, __LINE__))

void MECoopSdkCheckFailed(char const* condition, char const* message, char const* file, int line);
