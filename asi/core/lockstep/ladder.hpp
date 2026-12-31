// Copyright © 2026 Konstantin Köppe and Dominik König (Mellow Fellows) and contributors (see CONTRIBUTORS)
// SPDX-License-Identifier: LicenseRef-MellowFellows-Noncommercial-1.0
// See LICENSE.md.
#pragma once

#include <cstdint>
#include <string>

#include "core/lockstep/ladder_rule.hpp"

namespace ladder {

void Diverged(char const* why, uint64_t place = 0, char const* cause = nullptr);
void Resync(char const* why);

bool Marked();
std::string const& Why();
bool ResyncAsked();
std::string& Where();

void HostDiverged(std::string why);
std::string const& HostWhy();
void HostWorldLoaded();

bool Repairing();
bool Repaired();
void InSync();
uint32_t OutOfSync(uint32_t check, uint32_t gap, uint32_t mismatch, uint32_t stays);
void Landed(uint32_t check, uint32_t gap, unsigned wrote, unsigned same, unsigned missing);
void EqualAt(uint32_t check, uint32_t parts);

void SaveLoaded();
void NewWorld();
void FirstCheck(bool equal);
void StandsStill(double now, bool inHostWorld, bool saveComing, bool cantGoOn, bool unmarkedToo = false);
bool RepeatKnown();
void ForgetRepeats();
void Reset();

}
