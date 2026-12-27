// Copyright © 2026 Konstantin Köppe and Dominik König (Mellow Fellows) and contributors (see CONTRIBUTORS)
// SPDX-License-Identifier: LicenseRef-MellowFellows-Noncommercial-1.0
// See LICENSE.md.
#pragma once

#include <cstdint>
#include <functional>
#include <string>

#include "core/session/agree_wire.hpp"
#include "core/ui/wheellook.hpp"

class UBioConversation;
class UBioSFHandler_Conversation;

namespace agree::game {

bool HostWithPartner();
bool PlayerIn(int slot);
uint32_t EnteredTag(int slot);
bool ResyncHeld(int slot);
bool Follows();
bool OtherPlayerIn(int slot);
std::wstring PlayerName(int slot);
bool Send(mecoop::proto::Agree const& m);
void Send(mecoop::proto::AgreeState const& m);

UBioSFHandler_Conversation* WheelHandler();
constexpr int kNoReply = -1;
int ReplyAt(UBioSFHandler_Conversation* h, UBioConversation* c, uint8_t location);
void HostMenu(bool open, bool redraw);
void WheelDue();
bool WheelOverdue(unsigned frames);
bool RepliesMayCome();
std::wstring SkipKey();

bool PlayerArrow(int slot, wheellook::Arrow* arrow);
bool HostArrow(wheellook::Arrow* arrow);
bool OtherArrow(wheellook::Arrow* arrow, uint32_t* rgb);

void PlayPress(char const* sound);
void RunAgreed(char const* pressSound, std::function<void()> const& run);

}
