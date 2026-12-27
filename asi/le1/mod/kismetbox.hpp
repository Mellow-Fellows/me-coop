// Copyright © 2026 Konstantin Köppe and Dominik König (Mellow Fellows) and contributors (see CONTRIBUTORS)
// SPDX-License-Identifier: LicenseRef-MellowFellows-Noncommercial-1.0
// See LICENSE.md.
#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include "common/protocol.hpp"
#include "core/lockstep/record.hpp"

class UObject;
class UFunction;
class UBioSFPanel;

namespace kismetbox {

bool Install();

bool HostPassStarts(bool playersOnly, mecoop::record::HeldUnit* unit, uint32_t* notedPass);
void HostPassEnded(uint32_t world, uint32_t pass, bool playersOnly);
mecoop::proto::PausedUnit HostPausedUnit(uint8_t* world, uint32_t* pass);
unsigned HostBoxAnswers();
UBioSFPanel* TutorialBox();
bool StepBox(UBioSFPanel* panel);
bool HostNotedScreen(uint32_t* pass);
UBioSFPanel* HostNotedBox();
void OnProcessEvent(UObject* self, UFunction* function, void* parms);

void OnReplayPaused(uint32_t pass);
void FrameStart();
bool ApplyUnitRuns(mecoop::record::UnitRuns const& runs, uint32_t gap);
enum class Copy { None, Held, Closed, Missing };
Copy CopyOf(uint8_t world, uint32_t pass, mecoop::proto::PausedUnit unit, uint32_t opener = 0);
char const* CopyName(Copy copy);
bool CreditsRunning();
void CloseCredits();
bool Marked();
enum class Answer { Closed, Queued, Diverged };
Answer ApplyHostAnswer(mecoop::record::UiClose const& answer, UObject* op, uint32_t gap, uint32_t item);

bool OnForcedEnd(UObject* step, uint8_t button);

bool OnTimedEnd(UObject* step);

bool HostReadyBox(mecoop::proto::AgreeBox* key, UBioSFPanel** panel, mecoop::proto::AgreeBoxRule* rule);
bool ClientReadyBox(mecoop::proto::AgreeBox* key, UBioSFPanel** panel, mecoop::proto::AgreeBoxRule* rule);
mecoop::proto::AgreePlace HostOpenedAt();
mecoop::proto::AgreePlace ClientOpenedAt();
void HostReadyWaiting(std::vector<UBioSFPanel*>* out);
bool ClientCopyOtherRule(mecoop::proto::AgreeBox const& key, mecoop::proto::AgreeBoxRule hostRule, char const** ours);
void NoCopy(uint8_t world, uint32_t pass, char const* why);

void Command(std::string const& arg);

}
