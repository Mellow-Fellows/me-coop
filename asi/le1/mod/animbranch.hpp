// Copyright © 2026 Konstantin Köppe and Dominik König (Mellow Fellows) and contributors (see CONTRIBUTORS)
// SPDX-License-Identifier: LicenseRef-MellowFellows-Noncommercial-1.0
// See LICENSE.md.
#pragma once

#include <cstdint>
#include <string>

class APawn;

namespace animbranch {

enum Child : int8_t { kNone = -1, kPosture = 0, kMount, kHesitate, kFall, kBiotic, kDead, kDying, kTech, kMatinee, kGetUp, kGestures };

struct Inputs {
    int8_t child = kNone;
    uint8_t matinee = 0;
    uint8_t gestures = 0;
    uint8_t gesturePriority = 0;
    uint8_t playDie = 0;
    uint8_t recover = 0;
    uint8_t physics = 0;
    uint8_t crouched = 0;
    int8_t explorePosture = -1;
    int8_t combatPosture = -1;
    bool operator==(Inputs const&) const = default;
};

bool Read(APawn* pawn, Inputs* out, bool lookup);
char const* ChildName(int child);
std::string Describe(Inputs const& in);

void Watch(char const* who, uint32_t id, APawn* pawn);
void Reset();

struct PowerNodes {
    int count = 0;
    int offIdle = 0;
    int bare = 0;
    int additives = 0;
    int additiveOff = 0;
    bool powerActive = false;
    std::string text;
    bool Stuck() const { return !powerActive && (offIdle > 0 || bare > 0); }
};
bool ReadPower(APawn* pawn, PowerNodes* out);
bool Lands(APawn* pawn);
int ResetPowerNodes(APawn* pawn);
void WatchPowerAfter(char const* why, APawn* pawn, bool ours);
void PowerWatchTick();

void NoteSceneStart(APawn* pawn);
void WatchOwnAfter(char const* why, APawn* pawn);
void CancelOwnWatch();

bool InstallStormChoice();
void UninstallStormChoice();
void DrivesBegin();
void DrivenSprint(APawn* pawn, bool sprint);
bool Sprints(APawn* pawn);

}
