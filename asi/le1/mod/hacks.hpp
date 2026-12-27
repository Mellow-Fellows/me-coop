// Copyright © 2026 Konstantin Köppe and Dominik König (Mellow Fellows) and contributors (see CONTRIBUTORS)
// SPDX-License-Identifier: LicenseRef-MellowFellows-Noncommercial-1.0
// See LICENSE.md.
#pragma once

#include <cstdint>
#include <string>

#include "core/lockstep/record.hpp"

class ABioArtPlaceable;
class UObject;
struct FFrame;
struct SFXName;

namespace hacks {

bool Install();
void Uninstall();

void OnScriptCall(UObject* self, FFrame* stack);
void OnScriptReturn(UObject* self, FFrame* stack);

void FrameStart();
void SessionTick();

enum class When : uint8_t {
    Later,
    Now,
    Gone,
};
void Interrupt(char const* why, uint8_t code, When when);

bool HostCountdownRuns();
bool HostPausedForm(UObject* hacked, char const* whose);

bool PersonalUp();
bool OwnPausedForm();
bool OwnsGuiEntry(SFXName const& name, int* unnamedLeft);

ABioArtPlaceable* OwnHackObject();

void OnHostItem(mecoop::record::ScreenCommand const& item, uint32_t gap);

bool OwnHacking();

void Command(std::string const& arg);

}
