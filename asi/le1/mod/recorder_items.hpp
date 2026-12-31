// Copyright © 2026 Konstantin Köppe and Dominik König (Mellow Fellows) and contributors (see CONTRIBUTORS)
// SPDX-License-Identifier: LicenseRef-MellowFellows-Noncommercial-1.0
// See LICENSE.md.
#pragma once

#include "core/lockstep/recorder.hpp"

namespace rec {

bool RecordSquad(AActor* pawn, mecoop::record::SquadForm form, UObject* named, bool member);
struct HitInput {
    bool sub = false;
    int index = -1;
};
bool RecordHit(AActor* target, mecoop::record::Hit hit, HitInput* at);
enum class HitSays { KnockedDown, Cleared };
bool SayOfHit(AActor* target, HitInput const& at, HitSays what);
bool RecordKnockdown(AActor* pawn, float const (&momentum)[3], float const (&place)[3], bool fell, bool cleared);
bool TakeHostKnockdown(AActor* pawn, mecoop::record::Knockdown* out);
bool TakeHostHit(AActor* target, mecoop::record::Hit* out);
bool RecordCollision(AActor* pawn, uint8_t bits);
struct CallPlace {
    bool ok = false;
    mecoop::record::Place place{};
    UObject* by = nullptr;
};
CallPlace PlaceForCall();
bool RecordPlaceableSet(CallPlace const& at, AActor* placeable, bool taken, bool completed);
enum class HostAnswer { NotAsked, None, Found };
HostAnswer TakeHostPlaceableSet(AActor* placeable, mecoop::record::PlaceableSet* out);

void OnUiClose(mecoop::record::UiClose const& close);
ItemPlace OnScreenCommand(mecoop::record::ScreenCommand const& command);
void OnBoxClose(mecoop::record::UiClose close, UObject* op, uint32_t pass);
uint32_t NoteNativeSpawn(UObject* made);
void AdoptNativeSpawn(UObject* made, uint32_t n);
UObject* FindNativeSpawn(uint32_t n);
bool IsNativeSpawn(UObject* o);

bool OnConversationTest(UObject* conversation, int32_t isEntry, int32_t index, uint32_t own, uint32_t* answer);
bool OnPlayerClear(uint32_t own, uint32_t* answer);
void OnPictureClear(UObject* op, uint32_t own);
void OnClearAtReturn(UObject* op, uint32_t n);
void OnPlayerReset();
bool OnStartCheck(UObject* behavior, bool before, uint32_t* answer);
enum class SeatAsk { Recorded, Gap, Answered, NoAnswer, NoPlace };
SeatAsk OnSeat(uint32_t kind, bool before, uint32_t* value, UObject* car = nullptr, std::vector<float>* places = nullptr);
bool SeatAnswerAt(UObject* op, uint32_t kind, uint32_t* value);
enum class HackOwnerAsk { Recorded, Answered, NoAnswer, NoPlace };
using HackOwnerAnswer = uint32_t (*)(UObject* step, void* ctx);
HackOwnerAsk OnHackOwner(uint32_t* value, UObject** step, HackOwnerAnswer hostAnswer = nullptr, void* ctx = nullptr);
enum class LootOwnerAsk { Recorded, Answered, NoAnswer, NoPlace };
using LootOwnerAnswer = uint32_t (*)(UObject* step, std::string* object);
LootOwnerAsk OnLootOwner(uint32_t* value, std::string* object, UObject** step, LootOwnerAnswer hostAnswer);
enum class TutorialGateAsk { Recorded, Answered, NoAnswer, NoPlace };
TutorialGateAsk OnTutorialGate(int32_t* option);
enum class TimerClockAsk { Recorded, Answered, NoAnswer, NoPlace };
TimerClockAsk OnTimerClock(UObject* op, uint32_t* flags, mecoop::record::Value* clock);
enum class FactoryTryAsk { Record, Answered, NoAnswer, NoPlace };
struct FactoryTry {
    uint32_t n = 0;
    bool made = false;
    size_t inputs = 0;
    std::vector<std::pair<uint32_t, uint32_t>> draws;
};
FactoryTryAsk OnFactoryTry(UObject* op, FactoryTry* t);
void FactoryTried(UObject* op, FactoryTry const& t, bool made);

void SetTestStartRefuse(unsigned n);
bool PlotWriteByProfile();
void AddCareerProfileRows(UObject* profile);

}
