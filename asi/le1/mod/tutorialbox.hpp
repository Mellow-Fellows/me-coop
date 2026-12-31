// Copyright © 2026 Konstantin Köppe and Dominik König (Mellow Fellows) and contributors (see CONTRIBUTORS)
// SPDX-License-Identifier: LicenseRef-MellowFellows-Noncommercial-1.0
// See LICENSE.md.
#pragma once

#include <cstdint>
#include <string>

#include "common/protocol.hpp"
#include "core/lockstep/record.hpp"
#include "kismetbox.hpp"

class UBioSFPanel;
class UFunction;
class UObject;
struct FFrame;

namespace tutorialbox {

bool Install();

std::string NameOf(FFrame* stack);
void HostShown(std::string const& name, bool shown);

void FrameStart();
void OnProcessEvent(UObject* self, UFunction* function, void* parms);

bool HostUp();
bool HostPausedUnit(uint8_t* world, uint32_t* pass, uint32_t* opener);

void OnHostItem(mecoop::record::ScreenCommand const& item, uint8_t world, uint32_t gap, uint32_t index);
bool CopyUp();
kismetbox::Copy CopyOf(uint8_t world, uint32_t pass, uint32_t opener);
void CopyMissing(char const* why);
void CloseCopy(char const* why);

bool HostBox(mecoop::proto::AgreeBox* key, UBioSFPanel** panel, mecoop::proto::AgreeBoxRule* rule);
bool ClientBox(mecoop::proto::AgreeBox* key, UBioSFPanel** panel, mecoop::proto::AgreeBoxRule* rule);

void NewSession();

}
