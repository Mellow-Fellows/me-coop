// Copyright © 2026 Konstantin Köppe and Dominik König (Mellow Fellows) and contributors (see CONTRIBUTORS)
// SPDX-License-Identifier: LicenseRef-MellowFellows-Noncommercial-1.0
// See LICENSE.md.
#pragma once

#include <cstdint>
#include <optional>
#include <string>

#include "core/session/protocol.hpp"

namespace mecoop::host_saves {

void SetSaveFolder(std::wstring (*folder)());

bool Hold(proto::SaveFile const& save);
std::optional<proto::SaveFile> TakeDue();
void DropHeld();

bool NameOk(std::string const& name);
char const* Write(proto::SaveFile const& save, std::string* local);
bool Forget(char const* why);

}
