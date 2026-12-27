// Copyright © 2026 Konstantin Köppe and Dominik König (Mellow Fellows) and contributors (see CONTRIBUTORS)
// SPDX-License-Identifier: LicenseRef-MellowFellows-Noncommercial-1.0
// See LICENSE.md.
#pragma once

#include <optional>
#include <string>

#include "core/session/lobby.hpp"

namespace last_session {

std::string Host();
std::string Role();
bool CanRejoin();
bool CanForget();
void Forget();
std::optional<std::string> Record(mecoop::session::LobbyInfo const& lobby);

}
