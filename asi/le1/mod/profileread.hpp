// Copyright © 2026 Konstantin Köppe and Dominik König (Mellow Fellows) and contributors (see CONTRIBUTORS)
// SPDX-License-Identifier: LicenseRef-MellowFellows-Noncommercial-1.0
// See LICENSE.md.
#pragma once

#include <string>

namespace profileread {

void SessionMovieModeOff(bool on, char const* why);
bool TutorialGate(bool on, int32_t answer = 1);
bool TutorialGateOn();
int32_t TutorialGateAnswer();
unsigned TutorialGateAnswers();
char const* SlotText();

void Command(std::string const& arg);
void Uninstall();

}
