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

namespace codex {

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
void Asked(uint32_t sequence);
void Answered(uint32_t sequence);

void FillCheck(mecoop::proto::CodexCheck* out);
bool CheckDiffers(mecoop::proto::CodexCheck const& host);
uint32_t SelectedFold(int* section);

void Command(std::string const& arg);
void NewSession();

}
