// Copyright © 2026 Konstantin Köppe and Dominik König (Mellow Fellows) and contributors (see CONTRIBUTORS)
// SPDX-License-Identifier: LicenseRef-MellowFellows-Noncommercial-1.0
// See LICENSE.md.
#pragma once

#include "common/module_api.hpp"
#include "common/protocol.hpp"
#include "core/lockstep/conversation.hpp"
#include "core/ui/wheellook.hpp"

class UObject;
class UBioConversation;
class UBioSFHandler_Conversation;
struct FFrame;

namespace conversation {

bool Install();
void Uninstall();
void OnPhase(MECoopConversationPhase phase, bool allowed, bool started);
void SetRole(Role role);

void OnScriptCall(UObject* self, FFrame* stack);
void Tick();
bool HostMenu(bool open, bool redraw);
bool HostWheel(wheellook::Arrow* arrow);
bool OwnWheel(wheellook::Arrow* arrow);
void HostArrow(wheellook::Arrow const& arrow);
bool HostArrowNow(wheellook::Arrow* arrow);

UBioSFHandler_Conversation* WheelHandler();
bool RepairCamera(bool always);

}
