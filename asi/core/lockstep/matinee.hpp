// Copyright © 2026 Konstantin Köppe and Dominik König (Mellow Fellows) and contributors (see CONTRIBUTORS)
// SPDX-License-Identifier: LicenseRef-MellowFellows-Noncommercial-1.0
// See LICENSE.md.
#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

class UObject;
class USequence;
class USequenceOp;

namespace matinee {

using UpdateFn = uint32_t (*)(USequenceOp* op, float deltaTime);

bool Install();
void Uninstall();

bool SplitOnPlayerTwo(UObject* op);
uint32_t ControlUpdate(USequenceOp* op, float deltaTime, UpdateFn original);
void StepPictures(float deltaSeconds, UObject* root);
void FrameEnd();
float ControlPosition(UObject* op, float native);
double PictureAhead(UObject* op);
bool ForceEnd(UObject* op);
void BeginUnit(float hostLastDelta, USequence* root, std::vector<USequence*> const& hosts);
void BeforeLevelLeaves(UObject* level);
void AfterLevelLeft();
void BetweenPasses();
bool BeforeDeActivated(UObject* op);
void Reset(char const* why);
void LogForCrash();
bool RunsDry(UObject const* matinee);
bool ControlDry(UObject* op);
void ApplyHost(UObject* op, float position, uint8_t flags, uint32_t pass, bool inPass);

UObject* InPicture();
bool Split(UObject* op);
bool AbortIsOurs(UObject* op);

struct TrackWork {
    UObject* op = nullptr;
    size_t scriptDepth = 0;
};
TrackWork const* InTrackWork();

struct Stats {
    uint64_t controlSteps = 0, pictureSteps = 0, corrections = 0, holds = 0, jumps = 0, foreign = 0, ends = 0, natives = 0;
};
Stats Totals();

void Command(std::string const& arg);

}
