// Copyright © 2026 Konstantin Köppe and Dominik König (Mellow Fellows) and contributors (see CONTRIBUTORS)
// SPDX-License-Identifier: LicenseRef-MellowFellows-Noncommercial-1.0
// See LICENSE.md.
#pragma once

#include <cstddef>
#include <cstdint>
#include <functional>
#include <string>
#include <string_view>
#include <vector>

#include "core/lockstep/record.hpp"
#include "core/net/link.hpp"
#include "game/sync_game.hpp"

class AActor;
class ABioTriggerStream;
class AController;
class APawn;
class APlayerController;
class AWorldInfo;
class UBioConversation;
class UInterpTrackInst;
class UInterpTrackMove;
class UObject;
class USequenceOp;
class UStruct;
namespace lockstep::inner {
struct Stream;
}
namespace check {
class Hashes;
struct Verdict;
enum class FixResult : uint8_t;
}
namespace mecoop::proto {
struct PathQuery;
struct StateCheck;
struct ScriptDetail;
struct ScriptQuery;
struct ScriptFix;
struct FixItem;
struct SyncVerdict;
struct RedItems;
struct RedNames;
enum class WorldCause : uint8_t;
}

namespace net {

bool SendPathQuery(mecoop::proto::PathQuery const& m);
void FollowHostClear(char const* where);
struct InputKept {
    APlayerController* pc = nullptr;
    unsigned char move = 0, look = 0, shareMove = 0, shareLook = 0;
};
InputKept KeepInput();
void PutBackInput(InputKept const& k);
void LevelStatesOwed();
char const* CauseText(mecoop::proto::WorldCause cause);
uint32_t HostActorId(AActor* actor);
void NoteNamedInNativeSpawn(AActor* actor);
bool HostDestroyBegun(AActor* actor);
void HostSendActorPath(uint64_t hash, std::string const& path);
void HostScanSynced();
void OnKismetSpawn(AActor* actor);
void BeginHostCall();
void EndHostCall();
uint32_t ClientActorId(AActor* actor);
AActor* ClientSyncedActor(uint32_t id);
struct OwnRemovalScope {
    explicit OwnRemovalScope(AActor* actor);
    ~OwnRemovalScope();
    OwnRemovalScope(OwnRemovalScope const&) = delete;
    OwnRemovalScope& operator=(OwnRemovalScope const&) = delete;
};
AActor* ClientSyncedNamed(uint32_t id);
void HeldLevelUnloadAsked(std::string const& package);
void LevelDeathsEnd(std::string const& package);
bool PawnInListNow(std::string const& path);
std::string ClientLevelActorPath(uint32_t id);
ABioTriggerStream* CurrentStreamTrigger();
bool ClientInSession();
bool FollowsHost();
APawn* StoryPlayer();
bool StoryRides();
int OwnSlot();
uint32_t HostConversationRun();
uint32_t OurWorldNumber();
bool OurWorldLive();
void ApplyHostPlot(int kind, int index, uint32_t raw, bool evaluateAchievement);
AController* OurCompanionForm(APawn** companion = nullptr);
void BeginDrivenUnit();
void EndDrivenUnit();
void AfterReplayedPass(uint32_t pass);
void ApplyEffect(Effect const& effect);
void HostPassStarts();
void ApplyHostTrigger(ABioTriggerStream* trigger, int32_t hostState);
void TraceMismatch(uint32_t pass, uint64_t place);
void Diverged(char const* why, uint64_t place = 0);
bool DivergedHere(char const* why);
bool ClientLoading();
bool ClientAtStartPoint();
void OnPaired(uint8_t hostWorld);
void HostBlocksOnLoad(uint32_t pass);

bool Welcomed();
std::string const& MapName();
bool WorldFromResync();
void OnDivergence();
std::string PartNames(uint32_t mask);
void ReportTraceMismatch(uint32_t pass);
bool ResyncFailedHere(char const* why);
void AskLadderResync();
enum class AfterStepTwo : uint8_t { Resync, Stays, AskAgain };
AfterStepTwo StepTwoFailed(uint32_t parts, uint32_t mismatch, std::string const& why);
struct ItemApart {
    uint32_t id = 0, part = 0;
    std::string path;
};
void ItemsDiffer(std::vector<ItemApart> const& items);
void EndSessionForRepeat(char const* why, char const* cause, uint64_t place, float since);
bool ClientSettled();
bool ClientInLoad();
bool ClientInResync();
bool HostCouldPause();

double ClockMs();
uint32_t HashedParts();
void FillHashes(check::Hashes& hashes);
void ForEachWorldItem(std::function<void(uint8_t part, UObject* o, char const* what, uint32_t value, std::string const& text)> const& item);
uint32_t JudgedParts();
void ForEachJudgedItem(std::function<void(uint16_t part, std::string const& name, char const* what, std::string const& text)> const& item);
void ForEachStoryTimer(std::function<void(uint32_t id, float value, std::string const& name)> const& timer);
bool IsCompanionForm(UObject* controller, APawn** companion);
std::string LevelLabel(std::string const& package);
void BeforeCheck();
void FillCheck(mecoop::proto::StateCheck& m);
uint32_t StampAtPlace(mecoop::proto::StateCheck const& m);
uint32_t StampAtPlace(mecoop::proto::ScriptDetail const& m);
uint32_t StampAtPlace(mecoop::proto::ScriptFix const& m);
void SendToHost(mecoop::proto::SyncVerdict const& m);
void SendToHost(mecoop::proto::ScriptQuery const& m);
void SendToHost(mecoop::proto::RedItems const& m);
void SendToPlayer(int slot, mecoop::proto::RedNames const& m);
void SendPlotToCompare();
void PlayerInSync(int slot);
check::Verdict& OurVerdict();
void CheckComes(mecoop::proto::StateCheck const& msg);
uint32_t DifferingParts(mecoop::proto::StateCheck const& msg, uint32_t* stays);
uint32_t DifferingReplays(mecoop::proto::StateCheck const& msg);
bool Unsettled();
void RedLines(mecoop::proto::StateCheck const& msg, uint32_t mismatch);
void WriteParts(uint32_t fresh);
bool DescribeFix(UObject* o, char const* what, mecoop::proto::FixItem& item);
check::FixResult ApplyFix(UObject* o, mecoop::proto::FixItem const& item);
std::string NameObject(UObject* o, uint32_t* id, bool* player);
UObject* NamedObject(uint32_t id, bool player, std::string const& ref);

uint8_t EnvelopeWorld();
bool RecordMayGo(mecoop::proto::Row const& row);
size_t SendRecord(mecoop::link::Conn to, mecoop::proto::Row const& row, std::vector<uint8_t> const& bytes);
void RecordsStopped();
void PassQueued();
void PassFlushed();
void HostWorldBegins(uint32_t world);
void FillWorldBegin(mecoop::proto::WorldBegin& m, uint32_t from);
void HostWorldBegan(mecoop::proto::WorldBegin const& m);

}

namespace storygame {

void OurSession(uint8_t* role, uint8_t* world);

struct LevelNeed {
    std::string object;
    char const* cause = nullptr;
    std::string absent, coming;
};
bool NeedsLevel(net::Effect const& effect, LevelNeed* need);
bool CountsLevels(net::Effect const& effect);
bool IsCastImpact(net::Effect const& effect);
std::string EffectName(net::Effect const& effect);

struct Place {
    uint8_t world = 0;
    uint32_t gap = 0, item = 0;
};

bool CopyUp();
bool MenuCopyUp();
bool IsAnswer(mecoop::record::GapItem const& item);
bool IsMenuCall(mecoop::record::GapItem const& item);
mecoop::record::OpRef const* AnsweredStep(mecoop::record::GapItem const& item);
bool IsScreenItem(mecoop::record::GapItem const& item);
std::string HoldFor(mecoop::record::GapItem const& item, bool first);
bool MayEndHold(mecoop::record::GapItem const& item);
void PrepareMenuCall(mecoop::record::GapItem const& item, uint32_t gap);
enum class Applied : uint8_t { Done, Closed, Diverged };
Applied ApplyScreenItem(mecoop::record::GapItem const& item, UObject* step, Place const& place);
bool RunsWithCopyUp(mecoop::record::UnitRuns const& runs, uint32_t gap);
struct WaitingMenu {
    char const* cause = nullptr;
    char const* menu = nullptr;
};
WaitingMenu MenuWaiting();
void OnReplayPaused(uint32_t pass);
bool OwnPauseInPass();
bool HostRunsWithUnitUp(bool playersOnly, mecoop::record::UnitRuns* runs);
void HostPassEnded(uint32_t world, uint32_t pass, bool playersOnly);

class HostsClosing {
public:
    explicit HostsClosing(char const* what);
    ~HostsClosing();
    HostsClosing(HostsClosing const&) = delete;
    HostsClosing& operator=(HostsClosing const&) = delete;
};

bool PerformTransition(mecoop::record::Transition const& transition, Place const& place, std::string* why);
char const* TransitionName(mecoop::record::TransitionKind kind);

void ApplySeatChange(uint32_t kind, uint32_t value, UObject* vehicle, std::vector<float> const& places, uint32_t gap);

bool TravelComing();
bool TravelReplayed();
void FollowTravel(std::string const& area, std::string const& startPoint, bool skipCall);

void OnSessionEnd(char const* why);
void OnDrivenEnd();

}

namespace storygame {

enum class StepKind : uint8_t { None, DeltaOnly, ClockOnly, Matinee, World, Undecided };
StepKind StepKindOf(UObject* op, StepKind engine);
enum class EndOf : uint8_t { Itself, Host, NotJudged };
EndOf EndOfStep(UObject* op);
bool IsResultLink(USequenceOp* op, std::wstring_view link);
bool IsAnimationDraw(uintptr_t site);
bool IsRandomVariableDraw(uintptr_t site);
bool IsDamageStep(UObject* op);
bool IsAiCommandStep(UObject* op);
bool FindDrawFunctions();
bool DrawsForItself(UObject* object, UStruct* function);

bool IsProfilePush(uintptr_t function);
bool OnlyHostWrites(uintptr_t function, UObject* step);
bool OnlyHostCalls(UObject* step, mecoop::record::Slot slot);

char const* DrawName(mecoop::record::DrawSource source);
char const* InputName(size_t index);
uint32_t InputBytes(mecoop::record::GameInput const& input);
uint32_t GapBytes(mecoop::record::GameGapItem const& item);
std::string DrawText(uint32_t world, mecoop::record::Draw const& draw);
std::string InputText(uint32_t world, mecoop::record::GameInput const& input);
std::string GapText(uint32_t world, mecoop::record::GameGapItem const& item);
void LogItems();
bool RecordTalkCut(UBioConversation* c);
void ItemsForget();
void ItemsUnitStarts();
void ItemsUnitEnds(bool sub);
void ItemsHostCallStarts();
void GapDiffs(bool passStart);
bool IsCallDraw(mecoop::record::DrawSource source);

mecoop::record::Exact const* ExactOf(mecoop::record::GameInput const& input);
char const* DrawWords(mecoop::record::DrawSource source);
char const* InputWords(mecoop::record::GameInput const& input);
std::string InputWhat(mecoop::record::GameInput const& input);
std::string Coming(lockstep::inner::Stream const& s, mecoop::record::GameInput const& input);
std::string Coming(lockstep::inner::Stream const& s, mecoop::record::GameGapItem const& item);
std::string DrawComing(lockstep::inner::Stream const& s, mecoop::record::Draw const& draw);
bool ApplyInput(lockstep::inner::Stream const& s, mecoop::record::GameInput const& input);
bool ApplyGapItem(lockstep::inner::Stream const& s, mecoop::record::GameGapItem const& item);
bool NamesTrigger(mecoop::record::GameInput const& input);
bool NamesTrigger(mecoop::record::GameGapItem const& item);
bool ApplyGapDraw(lockstep::inner::Stream const& s, mecoop::record::Draw const& draw, uint32_t gap);
bool IsPictureDraw(mecoop::record::DrawSource source);
void TakePictureDraw(UObject* matinee, mecoop::record::Draw const& draw);
char const* UntakenHow(mecoop::record::GameInput const& input);
void TakeUntaken(lockstep::inner::Stream const& s, mecoop::record::GameInput const& input, uint32_t pass, uint64_t op);
void UnitDone();
std::string ItemCountsText();
void BeforeHostEvent(UObject* event);

float StoryTime(AWorldInfo* world);
bool PawnIsDead(APawn* pawn);
UObject* MakeMember(UObject* holder, std::string const& field);
bool PlotWriteByProfile();

using StepUpdate = uint32_t (*)(USequenceOp* op, float deltaTime);
using StepStart = void (*)(USequenceOp* op);
void BeforeStepUpdate(USequenceOp* op);
void AfterStepUpdate(USequenceOp* op);
bool EndAtHosts(USequenceOp* op, StepUpdate original, float deltaTime, mecoop::record::OutputBits const& hostOutputs);
char const* RefuseOwnEnd(USequenceOp* op);
bool HostsOutcomeOnly(USequenceOp* op);
bool OnlyHostRuns(USequenceOp* op);
bool NamesSpawnsOf(USequenceOp* factory);
bool MakesNothing(USequenceOp* factory);
bool FoldsNames();
bool LooksByItsGroup(UInterpTrackMove* track);
AActor* GesturesOf(UInterpTrackInst* inst);
enum class LevelWait : uint8_t { None, Shown, All };
LevelWait WaitsForOurLevels(USequenceOp* op);
void StartStep(USequenceOp* op, StepStart original);
void HookStepsOwn(USequenceOp* op);
void UnhookStepsOwn();

}
