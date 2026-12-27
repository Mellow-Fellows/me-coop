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
class UFunction;
class UObject;

namespace areamap {

bool Install();
void Uninstall();

UBioSFPanel* Panel();
bool Started();

void HostFrameStart(bool followed);
std::vector<std::string> ViewArguments();
char const* RunRequest(mecoop::proto::ScreenRequest const& m, mecoop::proto::ScreenAnswerKind* kind);
bool AsksBoxUp(mecoop::proto::ScreenCall const& call);

void ClientFrameStart();
std::string HoldFor(mecoop::record::ScreenCommand const& item);
char const* RunItem(mecoop::record::ScreenCommand const& item);
void Restore(char const* why);
void CloseBox(char const* why);
void BoxFrameStart();

bool HostReturnBox(mecoop::proto::AgreeBox* key, UBioSFPanel** panel, mecoop::proto::AgreeBoxRule* rule);
bool ClientReturnBox(mecoop::proto::AgreeBox* key, UBioSFPanel** panel, mecoop::proto::AgreeBoxRule* rule);
void OnProcessEvent(UObject* self, UFunction* function, void* parms);

bool OwnReticle(bool* shown, float* x, float* y);
constexpr int kPartnerChannels = 2;
void ShowPartner(int channel, bool have, bool shown, float x, float y, uint32_t rgb, char const* whose);

void FillCheck(mecoop::proto::AreaMapCheck* out);
bool CheckDiffers(mecoop::proto::AreaMapCheck const& host);

void Command(std::string const& arg);
void NewSession();

}
