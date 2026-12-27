// Copyright © 2026 Konstantin Köppe and Dominik König (Mellow Fellows) and contributors (see CONTRIBUTORS)
// SPDX-License-Identifier: LicenseRef-MellowFellows-Noncommercial-1.0
// See LICENSE.md.
#pragma once

#include <cstdint>
#include <string>

#include "common/protocol.hpp"
#include "core/lockstep/record.hpp"

class UBioSFHandler;
class UBioSFPanel;
class UFunction;
class UObject;

namespace partyselect {

bool Install();
void Uninstall();

void OnProcessEvent(UObject* self, UFunction* function, void* parms);

UBioSFPanel* Screen();
bool MovieStarted(UBioSFPanel* screen);

void Mark(UBioSFPanel* screen, uint8_t world, uint32_t pass);
bool Marked();
void FrameStart();

std::string HoldFor(mecoop::record::ScreenCommand const& command);
void OnHostCommand(mecoop::record::ScreenCommand const& command, uint8_t world, uint32_t gap, uint32_t item);
bool OnHostAnswer(mecoop::record::UiClose const& answer, uint32_t gap);
unsigned Confirmed();

struct Picture {
    uint8_t highlight = 0xFF;
    bool examine = false;
    uint8_t marks[2] = {0xFF, 0xFF};
};
UBioSFPanel* HostPicture(Picture* out);
void FollowPicture(Picture const& host, unsigned taken);

bool OnDispatch(UBioSFHandler* handler, uint8_t command, void const* arguments);
void OnRequest(mecoop::proto::ScreenRequest const& m);
bool OnAnswer(mecoop::proto::ScreenAnswer const& m);
bool HostConfirmBox(mecoop::proto::AgreeBox* key, UBioSFPanel** panel, mecoop::proto::AgreeBoxRule* rule);
bool ClientConfirmBox(mecoop::proto::AgreeBox* key, UBioSFPanel** panel, mecoop::proto::AgreeBoxRule* rule);
void Command(std::string const& arg);

void FillCheck(mecoop::proto::PartyCheck* out);
uint16_t CheckDiffers(mecoop::proto::PartyCheck const& host);

}
