// Copyright © 2026 Konstantin Köppe and Dominik König (Mellow Fellows) and contributors (see CONTRIBUTORS)
// SPDX-License-Identifier: LicenseRef-MellowFellows-Noncommercial-1.0
// See LICENSE.md.
#pragma once

#include <cstdint>
#include <string>

#include "common/module_api.hpp"
#include "common/protocol.hpp"
#include "common/record.hpp"
#include "wheellook.hpp"

class UObject;
class UBioConversation;
class UBioSFHandler_Conversation;
struct FFrame;

namespace conversation {

enum class Role { None, Host, Client };

bool Install();
void Uninstall();
void OnPhase(MECoopConversationPhase phase, bool allowed, bool started);
bool TakeStart(UObject* conversation);
bool HoldsEnd(MECoopConversationPhase phase);
void OnEvent(UObject* event);
void SetRole(Role role);
Role GetRole();

void OnScriptCall(UObject* self, FFrame* stack);
void Tick();
bool PerformHost(mecoop::record::Transition const& t, uint8_t world, uint32_t gap, uint32_t item, std::string* why);
char const* TransitionName(mecoop::record::TransitionKind kind);
bool HostMenu(bool open, bool redraw);
bool HostWheel(wheellook::Arrow* arrow);
bool OwnWheel(wheellook::Arrow* arrow);
void HostArrow(wheellook::Arrow const& arrow);
bool HostArrowNow(wheellook::Arrow* arrow);

UBioConversation* Running();
UBioSFHandler_Conversation* WheelHandler();
bool Places(mecoop::proto::ConvPlace* round, mecoop::proto::ConvPlace* line);
void NoteHostRun(uint32_t run);
char const* Differed();
bool TakeRepliesDue();
char const* TakeMissing();
char const* Lost(uint32_t* run);
uint32_t QueueReplyCalls();
enum class SkipTrial { Takes, Refused, Nothing };
SkipTrial TrySkip();
template <class F> void RecordForceReplies(F&& call);
void RecordForceRepliesAround(void (*call)(void*), void* context);
bool RepairCamera(bool always);

template <class F> void RecordForceReplies(F&& call) {
    RecordForceRepliesAround([](void* f) { (*static_cast<F*>(f))(); }, &call);
}

}
