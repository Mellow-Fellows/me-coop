// Copyright © 2026 Konstantin Köppe and Dominik König (Mellow Fellows) and contributors (see CONTRIBUTORS)
// SPDX-License-Identifier: LicenseRef-MellowFellows-Noncommercial-1.0
// See LICENSE.md.
#pragma once

#include <cstdint>
#include <string>

#include "core/base/story_api.hpp"
#include "core/lockstep/record.hpp"
#include "core/session/agreement.hpp"

class UObject;
class UBioConversation;

namespace conversation {

enum class Role { None, Host, Client };

bool Hook();
void Unhook();

bool Begins(mecoop::record::TransitionKind kind, UBioConversation* c, int32_t arg, uint32_t* result);
void Ended(uint32_t result);
bool Performing();

void Phase(MECoopConversationPhase phase, bool allowed, bool started);
bool TakeStart(UObject* conversation);
bool HoldsEnd(MECoopConversationPhase phase);
void OnEvent(UObject* event);
void RoleIs(Role role);
Role GetRole();

bool PerformHost(mecoop::record::Transition const& t, uint8_t world, uint32_t gap, uint32_t item, std::string* why);
bool PerformCut(uint64_t conversation, int entry, std::string* why);
char const* TransitionName(mecoop::record::TransitionKind kind);

UBioConversation* Running();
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

template <class F> void RecordForceReplies(F&& call) {
    RecordForceRepliesAround([](void* f) { (*static_cast<F*>(f))(); }, &call);
}

namespace game {

void Interruption(UBioConversation* c, int32_t* arg, uint32_t* state);
bool TakeInterruption(UBioConversation* c, int32_t arg, uint32_t state);

}

}
