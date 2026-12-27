// Copyright © 2026 Konstantin Köppe and Dominik König (Mellow Fellows) and contributors (see CONTRIBUTORS)
// SPDX-License-Identifier: LicenseRef-MellowFellows-Noncommercial-1.0
// See LICENSE.md.
#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include "common/protocol.hpp"
#include "core/lockstep/record.hpp"

class UBioSFPanel;

namespace journal {

bool Install();
void Uninstall();

UBioSFPanel* Panel();
bool Started();

void HostFrameStart(bool followed);
std::vector<std::string> ViewArguments();
char const* RunRequest(mecoop::proto::ScreenRequest const& m, mecoop::proto::ScreenAnswerKind* kind);

void ClientFrameStart();
std::string HoldFor(mecoop::record::ScreenCommand const& item);
char const* RunItem(mecoop::record::ScreenCommand const& item);
void Restore(char const* why);

void FillCheck(mecoop::proto::JournalCheck* out);
bool CheckDiffers(mecoop::proto::JournalCheck const& host);

void Command(std::string const& arg);
void NewSession();

}
