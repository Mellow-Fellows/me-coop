// Copyright © 2026 Konstantin Köppe and Dominik König (Mellow Fellows) and contributors (see CONTRIBUTORS)
// SPDX-License-Identifier: LicenseRef-MellowFellows-Noncommercial-1.0
// See LICENSE.md.
#pragma once

#include <cstdint>
#include <string>

#include "common/protocol.hpp"
#include "core/lockstep/record.hpp"

class ABioArtPlaceable;
class UBioInventory;
class UBioSFHandler;
class UObject;
struct FFrame;

namespace loot {

bool Install();
void Uninstall();

void OnScriptCall(UObject* self, FFrame* stack);
void OnScriptReturn(UObject* self, FFrame* stack);
bool ScriptOverride(UObject* self, FFrame* stack, void* result);
bool OnDispatch(UBioSFHandler* handler, uint8_t command);

void FrameStart();
void SessionTick();
void OnMapLoad();

void OnMoveToArea();
void BeforeSave(char const* why);
void HostPassEnded(bool turnedPlayersOnly);
void HostTutorialBox();

bool OwnScreenUp();

int ModeIndex();
bool CouldPause();

bool HostPartnerOpens(int slot, ABioArtPlaceable* crate, UBioInventory* list, uint32_t interaction);
bool HostScreenOver(ABioArtPlaceable* crate, int slot);
void HostOnRequest(mecoop::proto::ScreenRequest const& m);
bool OnAnswer(mecoop::proto::ScreenAnswer const& m);
std::string HoldFor(mecoop::record::ScreenCommand const& item);
void OnHostItem(mecoop::record::ScreenCommand const& item, uint32_t gap);
void HostHackSucceeded(ABioArtPlaceable* object, uint32_t interaction, int slot);

void HostCrateChanged(UBioInventory* list, char const* why);
void HostCrateSubsumed(UBioInventory* list, char const* why);
void HostStampCrates();
bool CrateCheck(ABioArtPlaceable* crate, uint32_t* value, std::string* text);
void FillCheck(int slot, uint32_t* personal, uint32_t* list);
bool OnMovieEvent(void* movie, void const* event);

void Command(std::string const& arg);

}
