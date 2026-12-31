// Copyright © 2026 Konstantin Köppe and Dominik König (Mellow Fellows) and contributors (see CONTRIBUTORS)
// SPDX-License-Identifier: LicenseRef-MellowFellows-Noncommercial-1.0
// See LICENSE.md.
#pragma once

#include <cstdint>
#include <string>

#include "game/record_items.hpp"

class ABioPawn;
class AActor;
class APawn;
struct FFrame;
struct FVector;
namespace mecoop::proto {
struct Knockdown;
struct PawnAnim;
}

namespace knockrecord {

bool Install();
void Uninstall();
void FrameStart();
void NewWorld();
void NewSession();
void LogStats();
void LogMay();

void ScriptStarts(ABioPawn* pawn, FFrame* stack);
void ScriptReturns(FFrame* stack);
bool MayFall(ABioPawn* pawn, bool scripted);
bool TestBusy();
void Answered(ABioPawn* pawn, bool yes, bool putOff);
void Down(ABioPawn* pawn, bool* cleared);
void ClearLeft(ABioPawn* pawn);
void PastDoor(uint32_t id);

struct HitAt {
    bool inPass = false, sub = false;
    int index = -1;
    uint64_t serial = 0;
};
void HostHit(AActor* target, FFrame* stack, HitAt const& at, float const (&momentum)[3]);

void ClientHit(AActor* target, FFrame* stack, bool knockedDown, FVector const& momentum, FVector const& at);
void ClientHitNotRun(uint32_t id, APawn* pawn, bool knockedDown);
void Apply(mecoop::proto::Knockdown const& m);
void Untaken(uint32_t id, mecoop::record::Knockdown const& k, uint32_t pass);
void MatineeTook(uint32_t id);
bool Performing();

void SetTestMiss(unsigned n);
void SetTestBusy(unsigned n);
void SetTestNoObject(unsigned n);
void SetTestUncounted(unsigned n);
bool TestMiss();
bool TestNoObject();

uint16_t Knocks(uint32_t id);
uint16_t Handled(uint32_t id);
bool PartnerHadAll(int slot, uint32_t id);
void FillAnim(uint32_t id, APawn* pawn, mecoop::proto::PawnAnim* out);
enum : uint8_t { kKnocks = 1, kStranded = 2, kPastDoor = 4 };
uint8_t AtCheck(mecoop::proto::PawnAnim const& host, mecoop::proto::PawnAnim const& ours, std::string* text);
void PartnerKnocks(int slot, uint32_t id, uint16_t knocks);

}
