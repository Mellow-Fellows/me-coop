// Copyright © 2026 Konstantin Köppe and Dominik König (Mellow Fellows) and contributors (see CONTRIBUTORS)
// SPDX-License-Identifier: LicenseRef-MellowFellows-Noncommercial-1.0
// See LICENSE.md.
#pragma once

#include <cstdint>
#include <string>

#include "core/session/agree_wire.hpp"

class UBioSFHandler;

namespace agree {

bool InstallTalk();

bool OnDispatch(UBioSFHandler* handler, uint8_t command, void const* arguments);
bool CatchSkip();
unsigned Uncatch(uint8_t command);
char const* DeclineWhy();
void FrameStart();
void OnPartner(mecoop::proto::Agree const& m, uint32_t tag, uint8_t slot);
void OnHost(mecoop::proto::AgreeState const& m);
void PlayerGone(uint8_t slot);
void NewSession();
void NotStartedHere(uint32_t run);
std::wstring StateLine();
bool HostChecks();
bool PlayerOutOfStep(uint8_t slot);

void Command(std::string const& arg);

}
