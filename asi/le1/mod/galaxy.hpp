// Copyright © 2026 Konstantin Köppe and Dominik König (Mellow Fellows) and contributors (see CONTRIBUTORS)
// SPDX-License-Identifier: LicenseRef-MellowFellows-Noncommercial-1.0
// See LICENSE.md.
#pragma once

#include <cstdint>
#include <string>

#include "common/protocol.hpp"
#include "core/lockstep/record.hpp"

class AActor;
class UBioSFPanel;
class UObject;
class UFunction;

namespace galaxy {

bool Install();
void Uninstall();

void Observe();

void FillCheck(mecoop::proto::MapCheck* out);
uint16_t CheckDiffers(mecoop::proto::MapCheck const& host);

AActor* Crosshair();

enum class Close { NoMap, Closed, Stayed };
Close CloseHostsMap();

void OnHostClose(uint32_t gap);
void OnHostConfirm(mecoop::record::UiClose const& answer, uint32_t gap);
void OnHostCommand(mecoop::record::ScreenCommand const& command, uint8_t world, uint32_t gap, uint32_t item);
std::string HoldFor(mecoop::record::ScreenCommand const& command, bool first);

void OnProcessEvent(UObject* self, UFunction* function, void* parms);

void FrameStart();

void OnRequest(mecoop::proto::ScreenRequest const& m);
bool OnAnswer(mecoop::proto::ScreenAnswer const& m);
bool HostConfirmBox(mecoop::proto::AgreeBox* key, UBioSFPanel** panel, mecoop::proto::AgreeBoxRule* rule);
bool ClientConfirmBox(mecoop::proto::AgreeBox* key, UBioSFPanel** panel, mecoop::proto::AgreeBoxRule* rule);
void Command(std::string const& arg);
void NewSession();

struct CrosshairPlace {
    int level = 0;
    bool shown = false;
    float x = 0, y = 0, z = 0;
    bool zooming = false;
    int32_t pitch = 0, yaw = 0, roll = 0;
    uint32_t opening = 0;
};
UBioSFPanel* HostMap(CrosshairPlace* out);

}
