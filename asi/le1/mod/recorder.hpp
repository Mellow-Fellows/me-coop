// Copyright © 2026 Konstantin Köppe and Dominik König (Mellow Fellows) and contributors (see CONTRIBUTORS)
// SPDX-License-Identifier: LicenseRef-MellowFellows-Noncommercial-1.0
// See LICENSE.md.
#pragma once

#include <cstdint>
#include <string>
#include <utility>
#include <vector>

#include "common/module_api.hpp"
#include "common/protocol.hpp"
#include "common/record.hpp"

class UObject;
class AActor;
class USequenceOp;

class ULevelStreaming;

namespace rec {

using Slot = mecoop::record::Slot;

bool Install();
void Uninstall();

void ClientTick(bool after);
void FrameEnd();
void OnMapLoad(bool after, bool loaded);
void OnStartPoint();
void OnLevelVisibility(UObject* world, UObject* streamingLevel, bool add, bool after);
void OnGarbageCollect(uintptr_t callerRva, bool fullPurge, bool after);

void StampBetweenPasses();
bool ShownAfterFlushedCollect(AActor const* a);

bool RecordSquad(AActor* pawn, mecoop::record::SquadForm form, UObject* named, bool member);
bool RecordHit(AActor* target, mecoop::record::Hit hit);
bool Recording();
bool InReplayedUnit();
bool TakeHostHit(AActor* target, mecoop::record::Hit* out);
bool RecordCollision(AActor* pawn, uint8_t bits);
void OnHostTrigger();
struct CallPlace {
    bool ok = false;
    mecoop::record::Place place{};
    UObject* by = nullptr;
};
CallPlace PlaceForCall();
bool RecordPlaceableSet(CallPlace const& at, AActor* placeable, bool taken, bool completed);
enum class HostAnswer { NotAsked, None, Found };
HostAnswer TakeHostPlaceableSet(AActor* placeable, mecoop::record::PlaceableSet* out);

class SequenceUpdate {
public:
    SequenceUpdate(UObject* sequence, float deltaSeconds, uint32_t depth);
    ~SequenceUpdate();
    SequenceUpdate(SequenceUpdate const&) = delete;
    SequenceUpdate& operator=(SequenceUpdate const&) = delete;

private:
    uint32_t depth_;
    int what_;
};

class OpCall {
public:
    OpCall(USequenceOp* op, mecoop::record::Slot slot);
    ~OpCall();
    uint32_t Done(uint32_t result) {
        done_ = result;
        return result;
    }
    OpCall(OpCall const&) = delete;
    OpCall& operator=(OpCall const&) = delete;

private:
    USequenceOp* op_;
    mecoop::record::Slot slot_;
    int pushed_;
    uint32_t done_ = 0;
};

void OnActivateEvent(UObject* event, UObject* originator, UObject* instigator, void const* activateIndices, bool pushTop, bool fromQueued,
                     bool allowed);
void OnPlotWrite(int kind, int index, uint32_t raw, bool evaluateAchievement, bool go);
bool OnRand(uintptr_t callSiteRva, int* value);
void OnScriptCall(UObject* self, FFrame* stack);
void OnScriptReturn(UObject* self, FFrame* stack);
size_t ScriptDepth();
void OnRandomVariable(UObject* variable, void* value);
bool OnFindByTag(UObject* variable, int index, UObject*** answer);
struct FoundCounts {
    uint32_t reads = 0;
    uint32_t searches = 0;
    uint32_t answers = 0;
    uint32_t written = 0;
    uint32_t taken = 0;
    uint32_t late = 0;
    uint32_t unresolved = 0;
    uint32_t quiet = 0;
    uint32_t outsideNone = 0;
    uint32_t inLoad = 0;
    uint32_t deferred = 0;
};
FoundCounts& Found();
FoundCounts& FoundOf(UObject* variable);
void FindByTagCommand(std::string const& arg);
void OnConversation(UObject* conversation, UObject* owner, UObject* target, MECoopConversationPhase phase, bool allowed);
struct ItemPlace {
    bool recorded = false;
    uint32_t world = 0, gap = 0, index = 0;
};
ItemPlace OnTransition(mecoop::record::TransitionKind kind, UObject* conversation, int32_t arg, int32_t entry, uint32_t result, uint32_t state = 0);
bool BeginHostTransition();
void EndHostTransition();
void OnUiClose(mecoop::record::UiClose const& close);
ItemPlace OnScreenCommand(mecoop::record::ScreenCommand const& command);
void OnProcessEvent(UObject* self);
void OnBoxClose(mecoop::record::UiClose close, UObject* op, uint32_t pass);
class DrawWatch {
public:
    DrawWatch();
    ~DrawWatch();
    DrawWatch(DrawWatch const&) = delete;
    DrawWatch& operator=(DrawWatch const&) = delete;
    std::string Drew() const;

private:
    bool active_ = false;
    int32_t seedBefore_ = 0;
};
void OnSpawned(USequenceOp* factory, UObject* actor);
bool InActorFactoryCall();
std::vector<ULevelStreaming*> TakeChangedLevels();

UObject* FindMade(uint64_t makerPathHash, uint32_t pass, uint32_t n);
bool MadeKeyOf(UObject* o, uint64_t* makerPathHash, uint32_t* pass, uint32_t* n);
uint32_t NoteNativeSpawn(UObject* made);
void AdoptNativeSpawn(UObject* made, uint32_t n);
UObject* FindNativeSpawn(uint32_t n);
bool IsNativeSpawn(UObject* o);

void Command(std::string const& arg);

class Sink {
public:
    virtual ~Sink() = default;
    virtual void WorldBegin(uint32_t kismetWorld) = 0;
    virtual void Gap(uint32_t kismetWorld, uint32_t gap, mecoop::record::GapItem const& item, mecoop::record::Dictionaries const& dictionaries) = 0;
    virtual void Pass(mecoop::record::Record const& record, mecoop::record::Dictionaries const& dictionaries) = 0;
};
void SetSink(Sink* sink);

struct Here {
    uint64_t identity = 0;
    Slot slot = Slot::Update;
    uint32_t j = 0;
    bool after = false;
    uint32_t q = 0, t = 0;
};

class Replay {
public:
    virtual ~Replay() = default;
    virtual void Observe() = 0;
    virtual bool Due(Here const& here, bool ends) = 0;
    virtual bool FrameEnds(Here const& frame) = 0;
    virtual bool Answer(UObject* op, Slot slot, uint32_t j, mecoop::record::DrawSource source, uint32_t site, UObject* variable, uint32_t n,
                        uint32_t* value, mecoop::record::Value* answer = nullptr) = 0;
    virtual bool FindByTag(UObject* variable, uint32_t n) = 0;
    virtual bool SeatPending(UObject* op, uint32_t kind, uint32_t* value) = 0;
    virtual void PassEnd() = 0;
    virtual mecoop::record::Hit const* TakeHit(UObject* op, Slot slot, uint32_t j, uint32_t n, AActor* target) = 0;
    virtual mecoop::record::PlaceableSet const* TakePlaceableSet(UObject* op, Slot slot, uint32_t j, AActor* placeable, bool anyPlace) = 0;
};

bool InMapLoad();
std::string const& OldWorldHeld();
bool IsGameRoot(UObject* sequence);
UObject* CurrentRoot();
void BeginUnit(UObject* root, float delta, uint32_t pass, Replay* replay);
mecoop::record::Record const& EndUnit();
class SubPassBinder {
public:
    virtual ~SubPassBinder() = default;
    virtual Replay* SubPassStart(UObject* sequence) = 0;
    virtual void SubPassEnd(mecoop::record::SubPass const& ours) = 0;
};
void BeginTransition(SubPassBinder* binder);
void NoteHostCall();
void EndTransition();
mecoop::record::Dictionaries const& WorldDictionaries();
std::vector<mecoop::record::TraceItem> TakeGapTrace();
std::string OpPathOf(mecoop::record::OpRef ref);
uint64_t PathHashOf(UObject* o);
uint64_t OpIdentityOf(UObject* o);
bool QueueOp(UObject* sequence, UObject* op, bool pushTop);
bool CurrentCall(UObject** op, Slot* slot, uint32_t* j);
bool HostsEnd(UObject* op);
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
void SetTestLoadCollection(bool on);
mecoop::record::Writer PlotWriter();
bool PlotWriteByProfile();
bool ConversationEndPending();
void AddCareerProfileRows(UObject* profile);

uint32_t ClockUs();
uint64_t ClockUs64();
void SetHostClockOffsetUs(int64_t offset);
uint32_t HostStampHere(uint32_t hostUs);
uint32_t Mxcsr();
bool Sending();
bool Position(uint32_t* kismetWorld, uint32_t* pass, bool* inPass);
bool RecordPlace(uint32_t* kismetWorld, uint32_t* gap, uint32_t* items);
uint32_t CurrentUnit();
bool StepEndsAtHosts(UObject* op);
using TouchRequests = std::vector<std::pair<ULevelStreaming*, uint16_t>>;
TouchRequests RequestsBeforeTouch();
void TouchMadeRequests(TouchRequests const& before);
void OnRetouched(UObject* trigger, int32_t state);
void OnMatineeRestart(UObject* op);
void NoteSent(mecoop::proto::Row const& row, size_t bytes);
mecoop::proto::PathAnswer AnswerPaths(mecoop::proto::PathQuery const& query);

mecoop::wire::RefDecoder& ReceivedDictionaries();
mecoop::proto::DictionaryDecoder const& ReceivedEntries();
uint32_t KismetWorld();
uint32_t LevelGeneration(UObject* streamingLevel);
void ReceiveSessionStart();
void ReceiveFailed(mecoop::proto::Row const& row, mecoop::wire::Failure const& why, size_t length);
void Received(mecoop::proto::Pass const& m, size_t packetBytes);
void ReceivedGap(mecoop::proto::Row const& row, uint32_t gap, uint8_t kismetWorld, size_t packetBytes, unsigned items);
void ReceivedPaths(mecoop::proto::PathAnswer const& m);

}
