// Copyright © 2026 Konstantin Köppe and Dominik König (Mellow Fellows) and contributors (see CONTRIBUTORS)
// SPDX-License-Identifier: LicenseRef-MellowFellows-Noncommercial-1.0
// See LICENSE.md.
#pragma once

#include <windows.h>
#include <intrin.h>

#include <map>
#include <set>
#include <string>
#include <tuple>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

#include "LESDK/Headers.hpp"
#include "core/base/engine.hpp"
#include "core/base/objref.hpp"
#include "core/lockstep/clock_rule.hpp"
#include "core/lockstep/game.hpp"
#include "core/lockstep/recorder.hpp"

namespace rec {
namespace inner {

namespace R = mecoop::record;
using mecoop::ObjRef;

uint32_t Bits(float f);
float FloatOf(uint32_t b);
std::string Fmt(char const* fmt, ...);

template <class... T>
struct Overload : T... {
    using T::operator()...;
};
template <class... T>
Overload(T...) -> Overload<T...>;

struct Range {
    uintptr_t base = 0, end = 0;
    bool Has(uintptr_t a) const { return a >= base && a < end; }
};
extern Range g_exe, g_mod, g_loader;

struct Caller {
    uintptr_t rva = 0, function = 0;
    bool known = false;
};

Caller ExeCaller();

extern uint64_t g_ticks;
struct Cost {
    uint64_t t0 = __rdtsc();
    ~Cost() { g_ticks += __rdtsc() - t0; }
};

enum : uint32_t {
    kLevelKismet = 1u << 0,
    kEvent = 1u << 1,
    kSequence = 1u << 2,
    kOp = 1u << 3,
    kVariable = 1u << 4,
    kPlotOp = 1u << 5,
    kConvNode = 1u << 6,
    kInternal = 1u << 7,
    kLatent = 1u << 8,
    kActor = 1u << 9,
    kWorldKnown = 1u << 10,
    kInWorld = 1u << 11,
    kCopy = 1u << 12,
    kSeqActLatent = 1u << 13,
    kDelay = 1u << 14,
    kUnnamedHashed = 1u << 16,
    kHostsEnd = 1u << 17,
    kPathSent = 1u << 18,
};
using storygame::StepKind;
enum class VarKind : uint8_t { None, Bool, Int, Float, String, Name, Object, ObjectList, Player, Group, Volume, Vector, StrRef, Self, Unread };

struct ObjInfo {
    mecoop::ObjRef<> self;
    uint32_t flags = 0;
    StepKind step = StepKind::None;
    VarKind var = VarKind::None;
    bool named = false;
    bool wideWarned = false;
    uint64_t pathHash = 0;
    uint64_t unnamedHash = 0;
    R::LevelRef level = 0;
    uint32_t ref = 0;
    std::string path;
    uint32_t serial = 0;
    uint32_t j[4] = {};
    bool updatePending = false;
    int32_t timedEnd = -1;
    int32_t activation = -1;
    std::vector<std::pair<uint32_t, uint32_t>> draws;
    uint32_t reads = 0;
    uint32_t foundHash = 0, foundAttaches = 0;
    uint8_t foundLines = 0;
    FoundCounts* found = nullptr;
    R::OpRef makerRef = 0;
    uint64_t makerHash = 0;
    uint32_t madePass = 0, madeN = 0;
    bool made = false;
    R::KeyRef key = 0;
};

struct LevelSeen {
    R::LevelRef ref = 0;
    uint16_t flags = 0;
    uint32_t generation = 0;
    ULevel* loaded = nullptr;
};

struct World {
    uint32_t number = 0;
    bool fromStart = false;
    uint32_t pass = 0;
    bool inLoad = false, switched = false;
    bool released = false;
    char const* arrivalWrong = nullptr;
    UWorld* before = nullptr;
    ObjRef<UWorld> beforeRef;
    std::string beforePath;
    std::string heldOld;
    ULevel* beforeLevel = nullptr;
    float beforeTime = -1;
    double loadStartUs = 0;
    unsigned teardownEvents = 0, teardownSubPasses = 0;
    unsigned teardownLogged = 0;
    R::Dictionaries dict;
    std::vector<std::string> opPaths, actorPaths;
    std::unordered_map<std::string, R::LevelRef> levelIndex;
    std::map<std::tuple<uint8_t, uint64_t, R::KeyRef>, R::OpRef> opIndex;
    std::unordered_map<uint64_t, R::ActorRef> actorIndex;
    std::map<std::tuple<R::OpRef, uint32_t, uint32_t>, R::KeyRef> keyIndex;
    std::unordered_map<R::KeyRef, R::ActorRef> keyedActors;
    std::map<std::tuple<uint8_t, uint32_t, uint64_t, std::string>, R::MemberRef> memberIndex;
    std::set<std::string> unnamedSaid;
    std::unordered_map<UObject*, ObjInfo> objs;
    std::unordered_map<uint64_t, mecoop::ObjRef<>> made;
    std::unordered_map<uint64_t, uint32_t> madeCounts;
    unsigned madeLogged = 0;
    ULevel* level = nullptr;
    UObject* root = nullptr;
    std::unordered_map<ULevelStreaming*, LevelSeen> levels;
    std::unordered_map<ULevelStreaming*, uint32_t> attaches;
    uint32_t attachTotal = 0;
    bool levelsListed = false;
    UObject* trigger = nullptr;
    int32_t triggerState = -1;
    bool triggerKnown = false;
    bool skip = false, skipKnown = false;
    std::vector<UObject*> nested;
    bool nestedKnown = false;
    clockrule::Written clock;
    bool havePrev = false;
    float lastTimeSeconds = 0, lastGameTime = 0, gameTimeBefore = 0;
    double deltaSum = 0;
    float storyClock = 0;
    unsigned gameTimeMismatches = 0;
    bool startPoint = false;
    unsigned activations = 0, events = 0, subPasses = 0;
    unsigned plotInLoad = 0, plotBeforePass1 = 0, plotBeforeStart = 0, plotAfterStart = 0;
    std::unordered_set<UObject*> admitted, unhookedSeen;
    unsigned records = 0;
    std::vector<UObject*> x4Nested;
    bool x4Known = false;
    unsigned x4Lines = 0;
    unsigned unitRuns = 0;
};
extern World g_w;

enum class Naming : uint8_t { Ids, Paths, Local };
R::ObjectName NameOf(UObject* o, Naming naming = Naming::Ids, unsigned depth = 0);
ObjInfo& Info(UObject* o);
uint64_t KeyIdentityOf(ObjInfo const& i);
R::OpRef InternOp(UObject* o, ObjInfo& i);
R::ActorRef InternActor(UObject* a, ObjInfo& i);
uint32_t ObjectBytes(R::ObjectName const& o);
std::string OpText(uint32_t world, R::OpRef ref);
std::string ObjText(uint32_t world, R::ObjectName const& o);
std::string ValueText(uint32_t world, R::Value const& v);
std::string ExactText(R::Exact const& e);

enum class Ctx : uint8_t { None, Pass, SubPass };
extern Ctx g_ctx;
extern bool g_ctxRecord;
extern bool g_ctxFull;
extern bool g_recording;
extern uint8_t g_role;
extern R::Record g_cur;
extern R::SubPass g_sub;
extern Replay* g_replay;
extern bool g_inPassEnd;
bool Replaying();

struct Frame {
    UObject* obj = nullptr;
    ObjInfo* info = nullptr;
    R::Slot slot = R::Slot::Update;
    uint32_t j = 0, q = 0;
    bool muted = false;
    bool sequence = false;
    bool watch = false;
    R::OutputBits outputsBefore;
    uint32_t varHashBefore = 0;
    int32_t seedBefore = 0;
    int32_t seedOwn = 0;
    bool seedSwapped = false;
    int32_t objectsBefore = -1;
    uint64_t identity = 0;
    bool dry = false;
    size_t scriptDepth = 0;
};
extern std::vector<Frame> g_frames;
extern unsigned g_overflow;
extern Frame g_closed;
extern uint32_t g_placeItems;
Frame const* PlaceFrame();
Frame const* CallPlaceFrame();
Frame const* TestFrame();
R::Place PlaceOf(Frame const& f);
std::vector<R::Placed>& Inputs();
int AddInput(R::Place const& place, R::Input&& input, UObject* by);

void EnsureWorld();
bool Switched(char const* what, UObject* by = nullptr, bool atReturn = false);
void GapPrologue(clockrule::Flush flush = clockrule::Flush::Items);
bool PushGap(R::GapItem&& item, bool pending = false);
void AddGap(R::GapItem&& item, USequenceOp* pendingEvent = nullptr);

struct HostCall {
    uint32_t world = 0, gap = 0;
    int64_t from = -1;
};
extern HostCall g_hostCall;

}
using namespace inner;
}
