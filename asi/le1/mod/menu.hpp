// Copyright © 2026 Konstantin Köppe and Dominik König (Mellow Fellows) and contributors (see CONTRIBUTORS)
// SPDX-License-Identifier: LicenseRef-MellowFellows-Noncommercial-1.0
// See LICENSE.md.
#pragma once

namespace menu {

void FrameStart();

void Command(std::string const& arg);
void CodeCommand(std::string const& arg);

bool InviteOpen();
bool InviteUp();

void Uninstall();

}
