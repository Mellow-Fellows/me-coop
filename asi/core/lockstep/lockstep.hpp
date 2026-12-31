// Copyright © 2026 Konstantin Köppe and Dominik König (Mellow Fellows) and contributors (see CONTRIBUTORS)
// SPDX-License-Identifier: LicenseRef-MellowFellows-Noncommercial-1.0
// See LICENSE.md.
#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include "core/base/story_api.hpp"
#include "game/sync_game.hpp"
#include "core/lockstep/record.hpp"
#include "core/lockstep/game.hpp"

class UObject;
class ULevelStreaming;

namespace lockstep {

void SessionStart();
void SessionEnd(char const* why);

void Received(mecoop::proto::Pass const& m, double enetMs);
void ReceivedGap(uint8_t kismetWorld, uint32_t gap, mecoop::record::GapItem const& item);
void ReceivedWorldBegin(mecoop::proto::WorldBegin const& m);
void ReceivedWorldEnd(mecoop::proto::WorldEnd const& m);
void ReceivedEffect(uint8_t kismetWorld, uint32_t gap, net::Effect const& effect);
void NoteHostPath(uint8_t kismetWorld, uint64_t hash, std::string const& path);

void OnMapLoad(bool after, mecoop::proto::WorldCause cause, uint32_t resync, std::string const& map);
void OnCareerStart();
enum class TravelGate { Hold, Release, Drop };
TravelGate OldWorldGate(std::string const& area);
void ApplyOldWorldTail();

bool PrefetchActive();
void NotePrefetched(std::string const& package);

bool HoldPlayerForLevels(APawn* pawn);
void ReleaseHeldPlayer(char const* why);
void HeldPlayerTaken(APawn* pawn);
bool HostsLevelsHere();
void FrameStart(bool loading);
void FrameMark();

bool Drives(UObject* sequence, uint32_t depth);
void OnWorldKismet(UObject* root, float deltaSeconds, MECoopSequenceUpdateFn* original, uint32_t* done);
bool Driven();
bool HostCollectionAhead(std::string const& package);
bool HostPreloaded(UObject* op);
bool Replayed(uint32_t pass);
bool InUnit();
bool RequestsDifferHere();
bool HostAsksShow(std::string const& package, bool* known);
bool HostShowsSetUp(std::string const& package, bool* known);
uint16_t HostRequested(ULevelStreaming* level, bool* known);
bool OurShowComing(std::string const& package);
void NotePositionedCheck();
void LogForCrash();
void LevelRemoved(UObject* level, std::string const& name);
bool InPass();
bool TestRefusesStart(UObject* conversation);
bool TestDropsEnd(uint32_t gap);
bool HostBound();
bool HostWorldOver();
bool HeldInHostsEndedWorld();
bool HostRanOnPastOurPause();
bool Stalled();
bool StalledForGood();
bool ReplayedGameTime(float* gameTime);
bool ReplayedPass(uint8_t* hostKismetWorld, uint32_t* pass);
bool ReplayPlace(uint8_t* hostKismetWorld, uint32_t* gap, uint32_t* items);
bool PlayersOnlyByReplay();
bool HostTimeDilation(float* value);
std::string StallText();
bool StallOnPrecondition();
bool StallOnLoad();
double StallSeconds();
bool Applying();
enum class CallWriteAnswer { NotInCall, GoesAhead, Blocked };
CallWriteAnswer InCallWrite(int kind, int index, uint32_t raw, bool profile);

mecoop::record::TimedEnd const* TakeHostEnd(UObject* op, mecoop::record::Slot slot, uint32_t j);
mecoop::record::Running const* TakeHostRunning(UObject* op, uint32_t j);
void WriteVars(UObject* op, std::vector<mecoop::record::VarValue> const& vars, bool afterPublish);
void Undecided(UObject* op, char const* how);
void DelayStarted(UObject* op);
void DelayBeforeUpdate(UObject* op, bool* restarts);
void DelayAfterUpdate(UObject* op, bool restarts);
enum class EndKind : uint8_t { Held, Forced, Native };
void NoteEnd(UObject* op, EndKind kind, mecoop::record::OutputBits const& ours, mecoop::record::OutputBits const& hosts);

bool TestFlipsEnd(UObject* op);
bool TestFlipsOwn(UObject* op);
bool TestSpoils(UObject* op);
bool GapEventAnswer(UObject* variable);
int TakeConvTest(uint32_t key, uint32_t* value);

UObject* KismetObject(uint64_t hash);
void Command(std::string const& arg);

}
