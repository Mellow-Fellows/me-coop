// Copyright © 2026 Konstantin Köppe and Dominik König (Mellow Fellows) and contributors (see CONTRIBUTORS)
// SPDX-License-Identifier: LicenseRef-MellowFellows-Noncommercial-1.0
// See LICENSE.md.
#include "recorder.hpp"

#include <windows.h>
#include <intrin.h>
#include <xmmintrin.h>

#include <algorithm>
#include <cmath>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <map>
#include <set>
#include <sstream>
#include <tuple>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include "LESDK/Headers.hpp"
#include "common/engine.hpp"
#include "common/loader_guard.hpp"
#include "common/log.hpp"
#include "common/objref.hpp"
#include "common/reflect.hpp"
#include "classkey.hpp"
#include "collect.hpp"
#include "counters.hpp"
#include "kismet.hpp"
#include "kismetbox.hpp"
#include "levelstate.hpp"
#include "lockstep.hpp"
#include "matinee.hpp"
#include "net.hpp"
#include "screens.hpp"

using namespace mecoop;
namespace R = mecoop::record;

namespace rec {
void RecordFoundOf(UObject* variable, bool searched, bool member = false);

void CloseStrayHostCall();

namespace {

constexpr uintptr_t kWorldTickReturnRva = 0x41b2be;
constexpr uintptr_t kNewKismetTickingRva = 0x167b770, kStreamingGateRva = 0x16be7dc;
constexpr uintptr_t kGSRandSeedRva = 0x16c895c;
constexpr uintptr_t kObjBeginLoadCountRva = 0x16f0590;
constexpr uintptr_t kAsyncQueueCountRva = 0x17706b8;
constexpr uintptr_t kQueueSequenceOpRva = 0x53e280, kQueueDelayedRva = 0x53e160;
constexpr uintptr_t kPreloadQueueReturnRva = 0x3f200b;
constexpr size_t kQueueOpSlot = 0x488 / 8, kQueueDelayedSlot = 0x490 / 8;
constexpr uintptr_t kStoryFloatPublishRva = 0xabdfb0, kStoryIntPublishRva = 0xabe1f0;
constexpr uintptr_t kProfilePushRva = 0xa08d10;
constexpr uintptr_t kShowTutorialRva = 0xabfdf0;

constexpr size_t kMaxFrames = 256;
constexpr size_t kRingRecords = 256, kRingItems = 65536, kRecordItems = 16384;
constexpr uint32_t kX5Passes = 64;
constexpr double kPeriodicMs = 60000;

double NowUs() {
    static LARGE_INTEGER freq = [] {
        LARGE_INTEGER f;
        QueryPerformanceFrequency(&f);
        return f;
    }();
    LARGE_INTEGER t;
    QueryPerformanceCounter(&t);
    return static_cast<double>(t.QuadPart) * 1e6 / static_cast<double>(freq.QuadPart);
}

uint32_t Bits(float f) {
    uint32_t b;
    memcpy(&b, &f, sizeof b);
    return b;
}

float FloatOf(uint32_t b) {
    float f;
    memcpy(&f, &b, sizeof f);
    return f;
}

uint64_t SplitMix64(uint64_t x) {
    x += 0x9E3779B97F4A7C15ull;
    x = (x ^ (x >> 30)) * 0xBF58476D1CE4E5B9ull;
    x = (x ^ (x >> 27)) * 0x94D049BB133111EBull;
    return x ^ (x >> 31);
}

std::string Fmt(char const* fmt, ...) {
    va_list args;
    va_start(args, fmt);
    va_list copy;
    va_copy(copy, args);
    int n = vsnprintf(nullptr, 0, fmt, copy);
    va_end(copy);
    std::string out(n > 0 ? static_cast<size_t>(n) : 0, '\0');
    if (n > 0) vsnprintf(out.data(), out.size() + 1, fmt, args);
    va_end(args);
    return out;
}

std::string Utf8(FString const& s) {
    return s.Length() ? ToUtf8(std::wstring_view(s.Chars(), s.Length())) : std::string();
}

std::string NameText(SFXName const& n) {
    char const* text = n.GetName();
    std::string s = text ? text : "None";
    if (n.Number > 0) s += "_" + std::to_string(n.Number - 1);
    return s;
}

std::string ClassName(UClass* cls) {
    if (!cls) return "?";
    FString n = cls->GetName();
    return Utf8(n);
}

using ClassKey = classkey::Key;
ClassKey KeyOf(UClass* cls) {
    return classkey::Of(cls);
}
std::string KeyName(ClassKey k) {
    return classkey::Name(k);
}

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
Range g_exe, g_mod, g_loader;

Range RangeOf(HMODULE module) {
    if (!module) return {};
    auto* base = reinterpret_cast<BYTE*>(module);
    auto* nt = reinterpret_cast<IMAGE_NT_HEADERS64*>(base + reinterpret_cast<IMAGE_DOS_HEADER*>(base)->e_lfanew);
    return {reinterpret_cast<uintptr_t>(base), reinterpret_cast<uintptr_t>(base) + nt->OptionalHeader.SizeOfImage};
}

void InitRanges() {
    if (g_exe.base) return;
    g_exe = RangeOf(GetModuleHandleW(nullptr));
    HMODULE self = nullptr;
    GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                       reinterpret_cast<LPCWSTR>(&InitRanges), &self);
    g_mod = RangeOf(self);
    g_loader = RangeOf(GetModuleHandleW(MECOOP_LOADER_FILE));
}

uint32_t ExeDword(uintptr_t rva) {
    return g_exe.base ? *reinterpret_cast<uint32_t const*>(g_exe.base + rva) : 0;
}

int32_t Seed() {
    return g_exe.base ? *reinterpret_cast<int32_t const*>(g_exe.base + kGSRandSeedRva) : 0;
}

uintptr_t FunctionRva(uintptr_t address) {
    DWORD64 imageBase = 0;
    PRUNTIME_FUNCTION f = RtlLookupFunctionEntry(address, &imageBase, nullptr);
    if (!f || imageBase != g_exe.base) return 0;
    for (int hops = 0; hops < 16; ++hops) {
        auto const* info = reinterpret_cast<uint8_t const*>(imageBase + f->UnwindData);
        if (!((info[0] >> 3) & UNW_FLAG_CHAININFO)) break;
        f = reinterpret_cast<PRUNTIME_FUNCTION>(const_cast<uint8_t*>(info) + 4 + 2 * ((info[2] + 1u) & ~1u));
    }
    return f->BeginAddress;
}

struct Caller {
    uintptr_t rva = 0, function = 0;
    bool known = false;
};

Caller SequenceCaller() {
    void* frames[12];
    USHORT n = RtlCaptureStackBackTrace(1, 12, frames, nullptr);
    Caller c;
    bool loader = false;
    for (USHORT i = 0; i < n; ++i) {
        auto a = reinterpret_cast<uintptr_t>(frames[i]);
        if (g_loader.Has(a)) {
            loader = true;
            continue;
        }
        if (!loader) continue;
        if (g_exe.Has(a)) c.known = true, c.rva = a - g_exe.base;
        break;
    }
    return c;
}

Caller ExeCaller() {
    void* frames[12];
    USHORT n = RtlCaptureStackBackTrace(1, 12, frames, nullptr);
    Caller c;
    for (USHORT i = 0; i < n; ++i) {
        auto a = reinterpret_cast<uintptr_t>(frames[i]);
        if (g_mod.Has(a) || g_loader.Has(a)) continue;
        if (g_exe.Has(a)) c.known = true, c.rva = a - g_exe.base, c.function = FunctionRva(a);
        break;
    }
    return c;
}

uint64_t g_ticks = 0;
struct Cost {
    uint64_t t0 = __rdtsc();
    ~Cost() { g_ticks += __rdtsc() - t0; }
};

enum class Mode : uint8_t { Auto, On, Off };
Mode g_mode = Mode::Auto;
bool g_wanted = false;
bool g_recording = false;
uint8_t g_role = 0, g_d30 = 0;
bool g_d30Known = false;
Sink* g_sink = nullptr;
bool g_send = true;
unsigned g_dumpPending = 0;
uint32_t g_frameEnds = 0;
using CrtRandFn = int (*)();
CrtRandFn g_crtRand = nullptr;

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
enum class StepKind : uint8_t { None, DeltaOnly, ClockOnly, Matinee, World };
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
    uint32_t clockTime = 0, clockDilation = 0;
    bool clockKnown = false, dilationKnown = false;
    bool havePrev = false;
    float lastTimeSeconds = 0, lastGameTime = 0, gameTimeBefore = 0;
    double deltaSum = 0;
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
World g_w;

struct Notes {
    bool notFromStart = false, hooksLate = false, truncated = false, overflow = false;
    double passUs = 0;
    uint64_t recTicks = 0;
    uint32_t bytes = 0;
};
R::Record g_cur;
Notes g_curNotes;

enum class Ctx : uint8_t { None, Pass, SubPass };
Ctx g_ctx = Ctx::None;
bool g_ctxRecord = false;
bool g_ctxFull = false;
uint32_t g_ctxItems = 0;
R::SubPass g_sub;
uint16_t g_subOrdinal = 0;
uint32_t g_serial = 0;
double g_passStartUs = 0;
uint64_t g_order = 0;
unsigned g_passActivations = 0, g_passEvents[3] = {}, g_gapSubPasses = 0;
unsigned g_tickPasses = 0;
std::vector<std::pair<ULevelStreaming*, uint16_t>> g_requested;
size_t g_dictAtPass = 0;

struct ScriptCall {
    UObject* self;
    FFrame* stack;
};
std::vector<ScriptCall> g_calls;
UFunction* g_barkChance = nullptr;
std::unordered_set<UObject*> g_aiDrawsLogged;
uint32_t g_aiDrawsWorld = 0;
uint32_t g_aiDraws = 0;
struct {
    uint32_t inUnit = 0, outside = 0;
    uint32_t world = 0;
    std::unordered_set<UObject*> logged;
} g_trackDraws;
struct {
    uint32_t inCall = 0, outside = 0;
    uint32_t world = 0;
    std::set<std::pair<UObject*, uint32_t>> logged;
    std::map<uint32_t, uint32_t> sites;
} g_loadDraws;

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
    size_t scriptDepth = 0;
};
std::vector<Frame> g_frames;
struct PendingHit {
    int index;
    mecoop::ObjRef<AActor> target;
    float health;
    bool sub;
    bool destroyed;
};
std::vector<PendingHit> g_hits;
struct {
    UObject* obj = nullptr;
    R::Slot slot = R::Slot::Update;
    uint32_t j = 0, n = 0;
} g_hitPlace;
void FinalizeHits(bool sub);
bool Mutes(UObject* obj);
unsigned g_overflow = 0;
bool g_overflowLogged = false;
Frame g_closed;
bool g_closedValid = false, g_closedScripted = false;
Frame g_script;
uint32_t g_placeItems = 0;
bool g_scriptOpen = false;
R::Slot g_scriptFrom = R::Slot::Activated;

enum class Wait : uint8_t { Update, DeActivate, Trigger };
enum class What : uint8_t { Activation, End, TimedEndVars };
struct PendingHash {
    USequenceOp* op;
    What what;
    Wait wait;
    uint32_t index;
};
std::vector<PendingHash> g_pendingHashes;
struct PendingEvent {
    USequenceOp* event;
    uint32_t index;
    size_t depth;
};
std::vector<PendingEvent> g_pendingEvents;
struct PendingGap {
    mecoop::ObjRef<USequenceOp> event;
    uint32_t index = 0;
} g_pendingGap;
struct LateCheck {
    mecoop::ObjRef<USequenceOp> event;
    uint32_t hash = 0;
} g_late;
UObject* g_lastEvent = nullptr;
bool g_drawWatching = false;
std::vector<uint32_t> g_drawSites;
Replay* g_replay = nullptr;
SubPassBinder* g_binder = nullptr;
bool g_subBound = false;
SubPassBinder* g_subBinder = nullptr;
bool g_subPushed = false;
bool g_inReplayDue = false;
bool g_inPassEnd = false;

bool Replaying() {
    return g_replay && (g_ctx == Ctx::Pass || (g_ctx == Ctx::SubPass && g_subBound));
}

struct X1 {
    unsigned depth0 = 0, passes = 0, rootOther = 0, gui = 0, subPasses = 0, other = 0, unknown = 0, emptySubPasses = 0;
    unsigned convOutside = 0, multiTicks = 0;
    std::set<std::tuple<uintptr_t, ClassKey, int>> seen;
    std::unordered_map<uintptr_t, unsigned> subCallers;
    uint32_t newTicking = 0, gate = 0, mxcsr = 0;
    bool globalsKnown = false, unknownLogged = false;
} g_x1;

struct X3 {
    unsigned activations = 0, updates = 0, ends = 0, queueEventOwn = 0, queueSub = 0, queueOther = 0, itemsOutsideCalls = 0, late = 0;
    unsigned preloadsDropped = 0;
    unsigned logged[4] = {}, lateLogged = 0, queueLogged = 0;
    unsigned plotPass = 0, plotKismet = 0, plotVariable = 0, plotStep = 0, plotGap = 0, plotLoad = 0, plotNotGone = 0;
    std::unordered_map<uintptr_t, unsigned> plotCallers;
    struct Step {
        unsigned ends = 0, timedEnds = 0, running = 0, instantEnds = 0;
        unsigned seedMoves[3] = {}, seedOwn = 0;
        bool seedLogged[3] = {};
    };
    std::unordered_map<ClassKey, Step, classkey::Hash> steps;
} g_x3;

struct Totals {
    unsigned records = 0, gapItems = 0, inputs = 0, trace = 0, unnamed = 0, unread = 0, copiesUnkeyed = 0, collisions = 0, truncated = 0;
    unsigned copies = 0, spawns = 0, madeUnplaced = 0;
} g_tot;
std::unordered_map<ClassKey, unsigned, classkey::Hash> g_unreadClasses;

enum : uint8_t { kInEvent, kInPlot, kInTimedEnd, kInRunning, kInRand, kInRandomInt, kInRandomFloat, kInSeed, kInFindByTag, kInConvTest, kInPlayerClear, kInStartCheck, kInSeat, kInHackOwner, kInTimerClock, kInFactoryTry, kInLootOwner, kInTutorialGate, kInPreload, kInSquad, kInCollision, kInHit, kInPlaceableSet, kInMatinee, kInTrigger, kInKinds };
constexpr char const* kInNames[] = {"event", "plot write", "timed end", "running", "rand", "random int", "random float", "seed", "find-by-tag", "conversation test", "player clear", "start check", "seat", "hack owner", "timer clock", "factory try", "loot owner", "tutorial gate", "preload", "squad", "collision", "hit", "placeable change", "matinee restart", "streaming trigger"};
static_assert(std::size(kInNames) == kInKinds, "a kind without a name (the start check PR review's 1)");
static_assert(kInConvTest == kInRand + static_cast<uint8_t>(R::DrawSource::ConvTest));
static_assert(kInPlayerClear == kInRand + static_cast<uint8_t>(R::DrawSource::PlayerClear));
static_assert(kInStartCheck == kInRand + static_cast<uint8_t>(R::DrawSource::StartCheck));
static_assert(kInSeat == kInRand + static_cast<uint8_t>(R::DrawSource::Seat));
static_assert(kInHackOwner == kInRand + static_cast<uint8_t>(R::DrawSource::HackOwner));
static_assert(kInTimerClock == kInRand + static_cast<uint8_t>(R::DrawSource::TimerClock));
static_assert(kInFactoryTry == kInRand + static_cast<uint8_t>(R::DrawSource::FactoryTry));
static_assert(kInLootOwner == kInRand + static_cast<uint8_t>(R::DrawSource::LootOwner));
static_assert(kInTutorialGate == kInRand + static_cast<uint8_t>(R::DrawSource::TutorialGate));
static_assert(kInFindByTag == kInRand + static_cast<uint8_t>(R::DrawSource::FindByTag));
struct {
    unsigned recorded = 0, outside = 0, answered = 0, own = 0;
    unsigned picture = 0, atReturn = 0, notReplaying = 0;
    unsigned resets = 0;
    uint32_t loggedWorld = 0;
    unsigned logged = 0;
} g_clear;

struct {
    unsigned recorded = 0, refused = 0, outside = 0, answered = 0, own = 0;
    uint32_t loggedWorld = 0;
    unsigned logged = 0;
} g_startCheck;

struct InputStats {
    unsigned kinds[kInKinds] = {}, subPass = 0;
    std::map<std::tuple<ClassKey, uint8_t, uint8_t>, unsigned> by;
    std::unordered_map<uintptr_t, unsigned> randSites;
} g_in;

struct X10 {
    unsigned updates = 0;
    std::unordered_set<UObject*> seen;
    unsigned logged = 0;
    std::string first;
    unsigned reaches = 0;
} g_x10;

constexpr uintptr_t kLevelKismetAttached = 0x328;
constexpr unsigned kX6Lines = 80;
struct X6Entry {
    ULevelStreaming* level = nullptr;
    ULevel* loaded = nullptr;
    uint32_t attached = 0;
    bool visible = false;
} g_x6;
struct X6 {
    unsigned attaches = 0, shows = 0, detaches = 0, splitFrames = 0, lines = 0;
} g_x6Counts;

struct PendingCollect {
    bool pending = false, fullPurge = false, insidePass = false;
    uintptr_t callerRva = 0;
    uint32_t collections = 0;
    std::vector<ULevelStreaming*> purged;
    struct LevelAt {
        ULevelStreaming* level;
        uint16_t flags;
        uint32_t generation;
    };
    std::vector<LevelAt> levels;
    std::vector<UObject*> nested;
    bool nestedTaken = false;
};
PendingCollect g_collect;
PendingCollect const* g_flushing = nullptr;
bool g_stampInside = false;
unsigned g_collectLines = 0;
void FlushCollect();

constexpr unsigned kX18Lines = 60;
struct X18 {
    double startUs = 0;
    std::vector<ULevelStreaming*> purged;
    uint32_t all = 0;
    std::vector<PendingCollect::LevelAt> levels;
    std::vector<UObject*> nested;
    bool nestedTaken = false;
    unsigned collections = 0, lines = 0;
    std::unordered_map<uintptr_t, unsigned> callers;
} g_x18;

struct X12 {
    double startUs = 0;
    uint64_t startTsc = 0;
    unsigned passes = 0, quiet = 0, itemsMax = 0;
    double passUsSum = 0, passUsMax = 0;
    unsigned hist[64] = {};
    uint64_t recTicksSum = 0, recTicksMax = 0, items = 0, bytes = 0;
} g_x12;
double g_nextPeriodicUs = 0;

struct Entry {
    R::Record record;
    Notes notes;
    uint32_t items;
};
std::deque<Entry> g_ring;
size_t g_ringItems = 0;

StepKind StepKindOf(UObject* o, uint32_t& flags) {
    if (o->IsA(USeqAct_DelaySwitch::StaticClass()) || o->IsA(USeqAct_CameraFade::StaticClass())) return StepKind::DeltaOnly;
    if (o->IsA(USeqAct_Delay::StaticClass())) {
        flags |= kDelay;
        return o->IsA(UBioSeqAct_Delay::StaticClass()) ? StepKind::World : StepKind::ClockOnly;
    }
    if (o->IsA(USeqAct_Timer::StaticClass())) return StepKind::ClockOnly;
    if (o->IsA(UBioSeqAct_DUITimer::StaticClass())) return StepKind::ClockOnly;
    if (o->IsA(USeqAct_Interp::StaticClass())) return StepKind::Matinee;
    return StepKind::World;
}

VarKind VarKindOf(UObject* o) {
    if (o->IsA(USeqVar_Bool::StaticClass())) return VarKind::Bool;
    if (o->IsA(USeqVar_Int::StaticClass())) return VarKind::Int;
    if (o->IsA(USeqVar_Float::StaticClass())) return VarKind::Float;
    if (o->IsA(USeqVar_String::StaticClass())) return VarKind::String;
    if (o->IsA(USeqVar_Name::StaticClass())) return VarKind::Name;
    if (o->IsA(USeqVar_ObjectList::StaticClass())) return VarKind::ObjectList;
    if (o->IsA(USeqVar_Player::StaticClass())) return VarKind::Player;
    if (o->IsA(USeqVar_Group::StaticClass())) return VarKind::Group;
    if (o->IsA(USeqVar_ObjectVolume::StaticClass())) return VarKind::Volume;
    if (o->IsA(USeqVar_Object::StaticClass())) return VarKind::Object;
    if (o->IsA(USeqVar_Vector::StaticClass())) return VarKind::Vector;
    if (o->IsA(UBioSeqVar_StrRef::StaticClass())) return VarKind::StrRef;
    if (o->IsA(UInterpData::StaticClass())) return VarKind::Self;
    return VarKind::Unread;
}

UClass* (*const kHostsEndClasses[])() = {
    &USeqCond_IsAlive::StaticClass,
    &UBioSeqCond_InCombat::StaticClass,
    &UBioSeqCond_IsDriving::StaticClass,
    &UBioSeqCond_CheckChunkStatus::StaticClass,
    &UBioSeqAct_CheckIfInVolume::StaticClass,
    &UBioSeqAct_IsVehicle::StaticClass,
    &UBioSeqAct_IsAbilityEnabled::StaticClass,
    &USFXSeqAct_IsSquadInactive::StaticClass,
    &UBioSeqAct_AreChunksInstalled::StaticClass,
    &UBioSeqAct_GetPropertyPawn::StaticClass,
    &UBioSeqAct_GetPropertyArtPlaceable::StaticClass,
    &UBioSeqAct_GetPropertyVehicle::StaticClass,
    &UBioSeqAct_GetNearestObject::StaticClass,
    &UBioSeqAct_SetSuperMode::StaticClass,
    &UBioSeqAct_SetSuperModeWithWeapon::StaticClass,
    &UBioSeqAct_LockTarget::StaticClass,
    &UBioSeqAct_UnLockTarget::StaticClass,
    &UBioSeqAct_SetWeapon::StaticClass,
    &UBioSeqAct_HideAllWeapons::StaticClass,
    &UBioSeqAct_SetExploreCameraRotation::StaticClass,
    &UBioSeqAct_NonCombatArea::StaticClass,
    &UBioSeqAct_AddSquadToPerception::StaticClass,
    &UBioSeqAct_ClearSavedMap::StaticClass,
    &UBioSeqAct_GrantBonusTalent::StaticClass,
    &UBioSeqAct_IncreaseTalentMaxRank::StaticClass,
    &UBioSeqAct_LootHenchman::StaticClass,
    &UBioSeqAct_GetSquadInfo::StaticClass,
    &UBioSeqAct_GetUseCase::StaticClass,
    &USeqAct_GetDistance::StaticClass,
    &USeqAct_GetLocationAndRotation::StaticClass,
    &USeqAct_GetVelocity::StaticClass,
    &UBioSeqAct_DoActionInVolume::StaticClass,
    &UBioSeqAct_DoActionInRadius::StaticClass,
    &USFXSeqAct_FindTerrainHeight::StaticClass,
    &UBioSeqAct_GetSquad::StaticClass,
    &UBioSeqAct_GetEquippedWeapon::StaticClass,
    &UBioSeqAct_GetTalentRank::StaticClass,
    &UBioSeqAct_PMCheckConditional::StaticClass,
};
bool IsCheckDifficulty(UObject* o) {
    UClass* c = o->Class;
    if (!c || !c->Outer) return false;
    char const* name = c->Name.GetName();
    char const* outer = c->Outer->Name.GetName();
    return name && outer && std::string_view(name) == "BioSeqAct_CheckDifficulty" && std::string_view(outer) == "BIOC_BaseDLC_UNC";
}
bool HostsEndClass(UObject* o) {
    for (auto cls : kHostsEndClasses)
        if (o->IsA(cls())) return true;
    return IsCheckDifficulty(o);
}

struct NamedResult {
    UClass* (*cls)();
    wchar_t const* links[7];
};
NamedResult const kNamedResults[] = {
    {&UBioSeqAct_GetUseCase::StaticClass, {L"Use Case", L"CurrentState", L"State0", L"State1", L"Skill Level", L"New bPlayerOnly", nullptr}},
    {&UBioSeqAct_UseCover::StaticClass, {L"Slot", nullptr}},
};
bool IsResultLink(USequenceOp* op, FSeqVarLink const& link) {
    if (link.bWriteable) return true;
    if (!link.LinkDesc.Length()) return false;
    std::wstring_view const text(*link.LinkDesc);
    for (NamedResult const& r : kNamedResults) {
        if (!op->IsA(r.cls())) continue;
        for (wchar_t const* name : r.links)
            if (name && text == name) return true;
    }
    return false;
}

void Classify(UObject* o, ObjInfo& i) {
    if (o->IsA(USequenceObject::StaticClass())) {
        if (kismet::IsLevelKismet(o)) i.flags |= kLevelKismet;
        if (o->IsA(USequenceOp::StaticClass())) {
            i.flags |= kOp;
            if (o->IsA(USequence::StaticClass())) {
                i.flags |= kSequence;
            } else if (o->IsA(USequenceEvent::StaticClass())) {
                i.flags |= kEvent;
                if (kismet::IsConvNodeEvent(o)) i.flags |= kConvNode;
                if (kismet::IsInternalEvent(o)) i.flags |= kInternal;
            } else {
                if (o->IsA(UBioSeqAct_PMBase::StaticClass())) i.flags |= kPlotOp;
                if (o->IsA(USeqAct_Latent::StaticClass())) i.flags |= kSeqActLatent;
                if (static_cast<USequenceOp*>(o)->bLatentExecution) i.flags |= kLatent, i.step = StepKindOf(o, i.flags);
                else if (HostsEndClass(o)) i.flags |= kHostsEnd;
            }
        } else if (o->IsA(USequenceVariable::StaticClass())) {
            i.flags |= kVariable;
            if ((i.flags & kLevelKismet) &&
                (o->IsA(USeqVar_Group::StaticClass()) || o->IsA(USeqVar_ObjectVolume::StaticClass()) || o->IsA(USeqVar_Character::StaticClass()))) {
                Log("rec: WARNING %s computes its value from each game's own world (no host answer for its class: A:29)", kismet::PathOf(o).c_str());
                if (g_role == 2) net::Diverged("a variable computed from each game's own world (A:29)");
            }
            i.var = VarKindOf(o);
        }
    } else if (o->IsA(AActor::StaticClass())) {
        i.flags |= kActor;
    }
}

ObjInfo& Info(UObject* o) {
    ObjInfo& i = g_w.objs[o];
    if (i.self.Is(o)) return i;
    i = ObjInfo{};
    i.self = o;
    Classify(o, i);
    return i;
}

void Touch(ObjInfo& i) {
    if (i.serial == g_serial) return;
    i.serial = g_serial;
    memset(i.j, 0, sizeof i.j);
    i.draws.clear();
    i.reads = 0;
    i.updatePending = false;
    i.timedEnd = -1;
    i.activation = -1;
}

R::LevelRef InternLevel(std::string const& package) {
    auto [it, fresh] = g_w.levelIndex.try_emplace(package, 0);
    if (fresh) {
        g_w.dict.levels.push_back({package});
        it->second = static_cast<R::LevelRef>(g_w.dict.levels.size());
    }
    return it->second;
}

void NameObj(UObject* o, ObjInfo& i) {
    if (i.named) return;
    i.named = true;
    bool copy = false;
    std::string path = kismet::IdentityPath(o, &copy);
    if (copy && (i.flags & (kOp | kVariable))) i.flags |= kCopy;
    i.pathHash = R::PathHash(path);
    i.path = std::move(path);
}

R::LevelRef LevelOf(ObjInfo& i) {
    if (!i.level) i.level = InternLevel(i.path.substr(0, i.path.find('.')));
    return i.level;
}

R::KeyRef InternKey(ObjInfo& i) {
    if (i.key || !i.made) return i.key;
    auto [it, fresh] = g_w.keyIndex.try_emplace({i.makerRef, i.madePass, i.madeN}, 0);
    if (fresh) {
        g_w.dict.keys.push_back({i.makerRef, i.madePass, i.madeN});
        it->second = static_cast<R::KeyRef>(g_w.dict.keys.size());
    }
    return i.key = it->second;
}

uint64_t KeyIdentityOf(ObjInfo const& i) {
    return R::KeyIdentity(i.makerHash, i.madePass, i.madeN);
}

uint64_t IdentityOf(ObjInfo const& i) {
    return (i.flags & kCopy) && i.made ? R::CopyIdentity(i.pathHash, KeyIdentityOf(i)) : i.pathHash;
}

R::OpRef InternOp(UObject* o, ObjInfo& i) {
    if (i.ref) return i.ref;
    NameObj(o, i);
    R::OpForm form = i.flags & kCopy ? R::OpForm::Copy : R::OpForm::Placed;
    R::KeyRef keyRef = form == R::OpForm::Copy ? InternKey(i) : 0;
    auto key = std::make_tuple(static_cast<uint8_t>(form), i.pathHash, keyRef);
    if (auto it = g_w.opIndex.find(key); it != g_w.opIndex.end()) {
        std::string const& known = g_w.opPaths[it->second - 1];
        if (known != i.path && g_tot.collisions++ < 10)
            Log("rec: WARNING two objects with one path hash %016llx in world %u: %s and %s (the second shares the entry)",
                static_cast<unsigned long long>(i.pathHash), g_w.number, known.c_str(), i.path.c_str());
        return i.ref = it->second;
    }
    g_w.dict.ops.push_back({form, i.pathHash, LevelOf(i), keyRef});
    g_w.opPaths.push_back(i.path);
    i.ref = static_cast<R::OpRef>(g_w.dict.ops.size());
    g_w.opIndex.emplace(key, i.ref);
    if (form == R::OpForm::Copy && !keyRef) ++g_tot.copiesUnkeyed;
    return i.ref;
}

R::ActorRef InternActor(UObject* a, ObjInfo& i) {
    if (i.ref) return i.ref;
    if (R::KeyRef key = i.made ? InternKey(i) : 0) {
        auto [it, fresh] = g_w.keyedActors.try_emplace(key, 0);
        if (fresh) {
            g_w.dict.actors.push_back({R::ActorForm::Keyed, 0, 0, key});
            g_w.actorPaths.push_back(kismet::PathOf(a));
            it->second = static_cast<R::ActorRef>(g_w.dict.actors.size());
        }
        return i.ref = it->second;
    }
    NameObj(a, i);
    if (auto it = g_w.actorIndex.find(i.pathHash); it != g_w.actorIndex.end()) return i.ref = it->second;
    g_w.dict.actors.push_back({R::ActorForm::Placed, i.pathHash, LevelOf(i), 0});
    g_w.actorPaths.push_back(i.path);
    i.ref = static_cast<R::ActorRef>(g_w.dict.actors.size());
    g_w.actorIndex.emplace(i.pathHash, i.ref);
    return i.ref;
}

R::MemberRef InternMember(R::ObjectName const& holder, std::string const& chain) {
    auto [it, fresh] = g_w.memberIndex.try_emplace({static_cast<uint8_t>(holder.kind), holder.ref, holder.pathHash, chain}, 0);
    if (fresh) {
        g_w.dict.members.push_back({holder, chain});
        it->second = static_cast<R::MemberRef>(g_w.dict.members.size());
    }
    return it->second;
}

enum class Naming : uint8_t { Ids, Paths, Local };

R::ObjectName NameOf(UObject* o, Naming naming = Naming::Ids, unsigned depth = 0);

R::ObjectName MemberName(UObject* holder, std::string const& chain, Naming naming, unsigned depth) {
    if (depth >= 4) return {};
    R::ObjectName h = NameOf(holder, naming, depth + 1);
    if (h.kind != R::ObjectKind::Synced && h.kind != R::ObjectKind::Actor && h.kind != R::ObjectKind::Member) return {};
    R::ObjectName const local = naming == Naming::Local ? h : NameOf(holder, Naming::Local, depth + 1);
    uint64_t const identity = R::MemberIdentity(static_cast<uint8_t>(local.kind), local.pathHash, chain);
    return {R::ObjectKind::Member, naming != Naming::Local ? InternMember(h, chain) : 0u, identity};
}

R::ObjectName NameOf(UObject* o, Naming naming, unsigned depth) {
    R::ObjectName n;
    if (!o) return n;
    if (o->IsA(APlayerController::StaticClass())) return {R::ObjectKind::Player, 0, 0};
    APawn* formOf = nullptr;
    AController* const form = g_role == 2 ? net::OurCompanionForm(&formOf) : nullptr;
    if (o->IsA(AController::StaticClass()) && (o == form || static_cast<AController*>(o)->Pawn) && depth < 4) {
        APawn* const pawn = o == form ? formOf : static_cast<AController*>(o)->Pawn;
        R::ObjectName const h = NameOf(pawn, naming, depth + 1);
        R::ObjectName const local = naming == Naming::Local ? h : NameOf(pawn, Naming::Local, depth + 1);
        static std::string const chain = "Controller";
        return {R::ObjectKind::Member, naming != Naming::Local ? InternMember(h, chain) : 0u,
                R::MemberIdentity(static_cast<uint8_t>(local.kind), local.pathHash, chain)};
    }
    if (g_role != 2 && o->IsA(AActor::StaticClass())) net::NoteNamedInNativeSpawn(static_cast<AActor*>(o));
    ObjInfo& i = Info(o);
    if (i.flags & kActor) {
        if (naming == Naming::Ids)
            if (uint32_t id = g_role == 2 ? net::ClientActorId(static_cast<AActor*>(o)) : net::HostActorId(static_cast<AActor*>(o)))
                return {R::ObjectKind::Synced, id, 0};
        if (kismet::IsLoadedActor(o) || kismet::NamedSpawn(o)) {
            uint32_t ref = naming != Naming::Local ? InternActor(o, i) : (NameObj(o, i), 0u);
            if (naming == Naming::Ids && g_role != 2 && !(i.flags & kPathSent) && net::HostDestroyBegun(static_cast<AActor*>(o)))
                i.flags |= kPathSent, net::HostSendActorPath(i.pathHash, i.path);
            return {R::ObjectKind::Actor, ref, i.pathHash};
        }
        if (i.made && (naming == Naming::Local || InternKey(i))) return {R::ObjectKind::Actor, naming != Naming::Local ? InternActor(o, i) : 0u, KeyIdentityOf(i)};
        AActor* owner = nullptr;
        std::string chain;
        if (kismet::OwnedChain(static_cast<AActor*>(o), &owner, &chain))
            if (R::ObjectName m = MemberName(owner, chain, naming, depth); m.kind == R::ObjectKind::Member) return m;
        if (!(i.flags & kUnnamedHashed)) {
            char const* tag = static_cast<AActor*>(o)->Tag.GetName();
            i.unnamedHash = R::PathHash(kismet::ClassShortName(o) + ":" + (tag ? tag : "None"));
            i.flags |= kUnnamedHashed;
        }
        if (naming == Naming::Ids) {
            ++g_tot.unnamed;
            std::string const cls = kismet::ClassShortName(o);
            auto* const a = static_cast<AActor*>(o);
            counters::Add("rec: an actor an input named by its class and tag (no exact name)", cls, "%s", kismet::PathOf(o).c_str());
            if (g_w.unnamedSaid.insert(cls).second) {
                std::string members;
                if (o->IsA(ABioBaseSquad::StaticClass())) {
                    auto const& list = static_cast<ABioBaseSquad*>(o)->Members;
                    for (unsigned k = 0; k < list.Count(); ++k)
                        if (APawn* p = list.GetData()[k].SquadMember)
                            members += Fmt("%s%s (id %u)", members.empty() ? "" : ", ", kismet::PathOf(p).c_str(), g_role == 2 ? 0u : net::HostActorId(p));
                }
                Log("rec: an input names %s by its class and tag (no exact name): name number %d, owner %s, flags 0x%016llx%s%s", kismet::PathOf(o).c_str(),
                    a->Name.Number, a->Owner ? kismet::PathOf(a->Owner).c_str() : "None", static_cast<unsigned long long>([&] {
                        uint64_t f;
                        memcpy(&f, &o->ObjectFlags, sizeof f);
                        return f;
                    }()),
                    members.empty() ? "" : ", members ", members.c_str());
            }
        }
        return {R::ObjectKind::Unnamed, 0, i.unnamedHash};
    }
    bool below = false;
    if (!(i.flags & (kOp | kVariable)) && !o->IsA(USequenceObject::StaticClass()) && !kismet::IsLoadedActor(o)) {
        AActor* holder = nullptr;
        std::string chain;
        if (kismet::MemberChain(o, &holder, &chain)) {
            if (R::ObjectName m = MemberName(holder, chain, naming, depth); m.kind == R::ObjectKind::Member) return m;
            below = true;
        }
    }
    NameObj(o, i);
    bool const kismetObject = (i.flags & (kOp | kVariable)) || o->IsA(USequenceObject::StaticClass());
    if (naming != Naming::Ids || kismetObject) return {R::ObjectKind::Object, 0u, i.pathHash};
    if (!below && kismet::IsLoadedActor(o)) return {R::ObjectKind::Object, InternMember({}, kismet::PathOf(o)), i.pathHash};
    std::string const cls = kismet::ClassShortName(o);
    counters::Add("rec: an object an input named by its path hash alone (no exact name)", cls, "%s%s", kismet::PathOf(o).c_str(),
                  below ? " (below an actor of no exact name)" : "");
    if (g_w.unnamedSaid.insert("object " + cls).second)
        Log("rec: an input names %s by its path hash alone (no exact name)%s", kismet::PathOf(o).c_str(), below ? ": below an actor of no exact name" : "");
    return {R::ObjectKind::Object, 0u, i.pathHash};
}

R::Value ReadVariable(UObject* var, Naming naming) {
    R::Value v;
    if (!var) {
        v.kind = R::ValueKind::Object;
        return v;
    }
    ObjInfo& i = Info(var);
    auto objects = [&](TArray<UObject*> const& list) {
        v.kind = R::ValueKind::ObjectList;
        for (unsigned k = 0; k < list.Count(); ++k) v.objects.push_back(NameOf(list.GetData()[k], naming));
    };
    switch (i.var) {
        case VarKind::Bool:
            v.kind = R::ValueKind::Bool;
            v.bits = static_cast<USeqVar_Bool*>(var)->bValue ? 1 : 0;
            break;
        case VarKind::Int:
            v.kind = R::ValueKind::Int;
            v.bits = static_cast<uint32_t>(static_cast<USeqVar_Int*>(var)->IntValue);
            break;
        case VarKind::Float:
            v.kind = R::ValueKind::Float;
            v.bits = Bits(static_cast<USeqVar_Float*>(var)->FloatValue);
            break;
        case VarKind::String:
            v.kind = R::ValueKind::String;
            v.text = Utf8(static_cast<USeqVar_String*>(var)->StrValue);
            break;
        case VarKind::Name: {
            SFXName const& n = static_cast<USeqVar_Name*>(var)->NameValue;
            char const* text = n.GetName();
            v.kind = R::ValueKind::Name;
            v.text = text ? text : "None";
            v.number = n.Number;
            break;
        }
        case VarKind::Object:
            v.kind = R::ValueKind::Object;
            if (UObject* o = static_cast<USeqVar_Object*>(var)->ObjValue) v.objects.push_back(NameOf(o, naming));
            break;
        case VarKind::ObjectList: objects(static_cast<USeqVar_ObjectList*>(var)->ObjList); break;
        case VarKind::Player: {
            auto* p = static_cast<USeqVar_Player*>(var);
            TArray<UObject*> const& list = p->bReturnPawns ? p->PlayersPawns : p->Players;
            if (p->bAllPlayers) {
                objects(list);
                break;
            }
            v.kind = R::ValueKind::Object;
            UObject* o = p->PlayerIdx >= 0 && static_cast<unsigned>(p->PlayerIdx) < list.Count() ? list.GetData()[p->PlayerIdx] : p->ObjValue;
            if (o) v.objects.push_back(NameOf(o, naming));
            break;
        }
        case VarKind::Group: objects(static_cast<USeqVar_Group*>(var)->Actors); break;
        case VarKind::Volume: objects(static_cast<USeqVar_ObjectVolume*>(var)->ContainedObjects); break;
        case VarKind::Vector: {
            FVector const& vec = static_cast<USeqVar_Vector*>(var)->VectValue;
            v.kind = R::ValueKind::Vector;
            v.vec = {Bits(vec.X), Bits(vec.Y), Bits(vec.Z)};
            break;
        }
        case VarKind::StrRef:
            v.kind = R::ValueKind::StrRef;
            v.bits = static_cast<uint32_t>(static_cast<UBioSeqVar_StrRef*>(var)->m_srValue);
            break;
        case VarKind::Self:
            v.kind = R::ValueKind::Object;
            v.objects.push_back(NameOf(var, naming));
            break;
        default:
            v.kind = R::ValueKind::Unread;
            NameObj(var, i);
            v.objects.push_back({R::ObjectKind::Object, 0, i.pathHash});
            if (naming == Naming::Ids) ++g_tot.unread, ++g_unreadClasses[KeyOf(var->Class)];
            break;
    }
    return v;
}

enum class Links : uint8_t { All, Writable, Results };
void ReadVars(USequenceOp* op, Links which, Naming naming, std::vector<R::VarValue>* out, std::string* encodings) {
    auto const& links = op->VariableLinks;
    for (unsigned l = 0; l < links.Count() && l < 256; ++l) {
        FSeqVarLink const& link = links.GetData()[l];
        if (which == Links::Writable && !link.bWriteable) continue;
        if (which == Links::Results && !IsResultLink(op, link)) continue;
        for (unsigned k = 0; k < link.LinkedVariables.Count() && k < 256; ++k) {
            UObject* var = link.LinkedVariables.GetData()[k];
            R::Value value = ReadVariable(var, naming);
            if (encodings) R::AppendValue(*encodings, value);
            if (out && var) out->push_back({InternOp(var, Info(var)), std::move(value)});
        }
    }
}

uint32_t VarHash(USequenceOp* op) {
    std::string encodings;
    ReadVars(op, Links::All, Naming::Local, nullptr, &encodings);
    return R::VariableHash(encodings);
}

uint32_t InputMask(USequenceOp* op) {
    uint32_t mask = 0;
    for (unsigned i = 0; i < op->InputLinks.Count() && i < 32; ++i)
        if (op->InputLinks.GetData()[i].bHasImpulse) mask |= 1u << i;
    return mask;
}

R::OutputBits OutputMask(USequenceOp* op) {
    R::OutputBits mask;
    for (unsigned i = 0; i < op->OutputLinks.Count() && i < R::OutputBits::kWidth; ++i)
        if (op->OutputLinks.GetData()[i].bHasImpulse) mask.Set(i);
    return mask;
}

ULevel* WorldLevel() {
    if (g_w.level || g_w.inLoad) return g_w.level;
    APlayerController* pc = LocalPlayerController();
    UObject* level = pc && pc->WorldInfo ? pc->WorldInfo->Outer : nullptr;
    if (level && level->IsA(ULevel::StaticClass())) g_w.level = static_cast<ULevel*>(level);
    return g_w.level;
}

AWorldInfo* LevelWorldInfo(ULevel* level) {
    AActor* first = level && level->Actors.Count() ? level->Actors.GetData()[0] : nullptr;
    return first && first->IsA(AWorldInfo::StaticClass()) ? static_cast<AWorldInfo*>(first) : nullptr;
}

AWorldInfo* GameWorldInfo() {
    ULevel* level = WorldLevel();
    if (!level) return nullptr;
    APlayerController* pc = LocalPlayerController();
    if (pc && pc->WorldInfo && pc->WorldInfo->Outer == level) return pc->WorldInfo;
    return LevelWorldInfo(level);
}

bool GameLevel(AWorldInfo* wi, UObject* level) {
    if (!wi || !level) return false;
    if (level == wi->Outer) return true;
    for (unsigned i = 0; i < wi->StreamingLevels.Count(); ++i) {
        ULevelStreaming* l = wi->StreamingLevels.GetData()[i];
        if (l && reinterpret_cast<UObject*>(l->LoadedLevel) == level) return true;
    }
    return false;
}

bool InGameWorld(UObject* o, ObjInfo& i) {
    if (i.flags & kWorldKnown) return (i.flags & kInWorld) != 0;
    AWorldInfo* wi = GameWorldInfo();
    if (!wi) return false;
    i.flags |= kWorldKnown;
    UObject* top = (i.flags & kSequence) ? o : nullptr;
    for (UObject* p = o->Outer; p && p->IsA(USequence::StaticClass()); p = p->Outer) top = p;
    bool in = top && (top == g_w.root || GameLevel(wi, top->Outer));
    if (in) i.flags |= kInWorld;
    return in;
}

bool IsTop(Frame const* f) {
    return f && !g_frames.empty() && f == &g_frames.back();
}

Frame const* PlaceFrame() {
    if (!g_frames.empty() && g_frames.back().muted) return &g_frames.back();
    if (g_scriptOpen) return &g_script;
    if (g_closedValid) return &g_closed;
    return g_frames.empty() ? nullptr : &g_frames.back();
}

bool NotifiedScriptRuns() {
    if (!g_script.obj) return false;
    for (size_t i = g_frames.empty() ? 0 : g_frames.back().scriptDepth; i < g_calls.size(); ++i)
        if (g_calls[i].self == g_script.obj) return true;
    return false;
}

Frame const* CallPlaceFrame() {
    bool const effect = !g_frames.empty() && g_frames.back().muted;
    return !effect && NotifiedScriptRuns() ? &g_script : PlaceFrame();
}

R::Place PlaceOf(Frame const& f) {
    return {InternOp(f.obj, *f.info), f.slot, f.j, &f == &g_closed ? 0 : f.q};
}

R::Exact ExactNow() {
    return {PlaceFrame() == &g_closed, g_placeItems ? g_placeItems - 1 : 0};
}

bool CurrentPlace(R::Place& place) {
    Frame const* f = PlaceFrame();
    if (!f || f->muted) return false;
    if (IsTop(f) && f->sequence) ++g_x3.itemsOutsideCalls;
    place = PlaceOf(*f);
    return true;
}

void CloseScript() {
    g_scriptOpen = false;
}
void EndScript() {
    g_scriptOpen = false;
    g_script.obj = nullptr;
}

struct PassRestart {
    mecoop::ObjRef<> op;
    size_t depth = 0;
};
std::vector<PassRestart> g_passRestarts;

void ClearPlaces() {
    g_passRestarts.clear();
    g_frames.clear();
    g_overflow = 0;
    g_closedValid = g_closedScripted = false;
    EndScript();
    g_placeItems = 0;
}

std::vector<R::Placed>& Inputs() {
    return g_ctx == Ctx::SubPass ? g_sub.inputs : g_cur.inputs;
}

std::vector<R::TraceItem>& Trace() {
    return g_ctx == Ctx::SubPass ? g_sub.trace : g_cur.trace;
}

bool Room() {
    if (g_ctxFull) return false;
    if (++g_ctxItems <= kRecordItems) return true;
    g_ctxFull = true;
    g_curNotes.truncated = true;
    ++g_tot.truncated;
    Log("rec: WARNING pass %u of world %u has over %zu items: the rest of it isn't recorded", g_w.pass, g_w.number, kRecordItems);
    return false;
}

bool HereNow(Here* here) {
    Frame const* f = g_overflow ? nullptr : PlaceFrame();
    if (!f || f->muted) return false;
    bool after = f == &g_closed;
    *here = {f->identity, f->slot, f->j, after, after ? 0 : f->q, g_placeItems};
    return true;
}

void ReplayHere() {
    if (!Replaying() || g_inReplayDue) return;
    g_inReplayDue = true;
    for (Here here; HereNow(&here) && g_replay->Due(here, false);) {}
    g_inReplayDue = false;
}

int AddTrace(R::TraceItem&& item) {
    if (!Room()) return -1;
    ReplayHere();
    auto& trace = Trace();
    trace.push_back(std::move(item));
    ++g_placeItems;
    ++g_tot.trace;
    return static_cast<int>(trace.size() - 1);
}

uint8_t InputKind(R::Input const& in) {
    return std::visit(Overload{[](R::Event const&) -> uint8_t { return kInEvent; }, [](R::Plot const&) -> uint8_t { return kInPlot; },
                               [](R::TimedEnd const&) -> uint8_t { return kInTimedEnd; }, [](R::Running const&) -> uint8_t { return kInRunning; },
                               [](R::Draw const& d) -> uint8_t { return static_cast<uint8_t>(kInRand + static_cast<uint8_t>(d.source)); },
                               [](R::Preload const&) -> uint8_t { return kInPreload; }, [](R::Squad const&) -> uint8_t { return kInSquad; },
                               [](R::Collision const&) -> uint8_t { return kInCollision; }, [](R::Hit const&) -> uint8_t { return kInHit; },
                               [](R::PlaceableSet const&) -> uint8_t { return kInPlaceableSet; }, [](R::Matinee const&) -> uint8_t { return kInMatinee; },
                               [](R::Trigger const&) -> uint8_t { return kInTrigger; }},
                      in);
}

int AddInput(R::Place const& place, R::Input&& input, UObject* by) {
    if (!Room()) return -1;
    uint8_t kind = InputKind(input);
    ++g_in.kinds[kind];
    if (g_ctx == Ctx::SubPass) ++g_in.subPass;
    ++g_in.by[{KeyOf(by ? by->Class : nullptr), static_cast<uint8_t>(place.slot), kind}];
    if (auto const* d = std::get_if<R::Draw>(&input); d && d->source == R::DrawSource::NativeRand) ++g_in.randSites[d->siteRva];
    auto& inputs = Inputs();
    inputs.push_back({place, std::move(input)});
    ++g_tot.inputs;
    return static_cast<int>(inputs.size() - 1);
}

void NoteMade(UObject* maker, UObject* made, bool copy) {
    if (!made) return;
    bool placed = g_ctx != Ctx::None && !g_frames.empty() && !g_overflow && g_frames.back().obj == maker;
    if (placed && g_frames.back().muted) return;
    if (!placed) {
        ObjInfo& mi = Info(maker);
        if (!(mi.flags & kLevelKismet) || !InGameWorld(maker, mi)) return;
        if (g_tot.madeUnplaced++ < 10) {
            if (g_overflow)
                Log("rec H: WARNING %s made %s past the pass's nested-call cap (not keyed: the client can't find its own)",
                    kismet::PathOf(maker).c_str(), kismet::PathOf(made).c_str());
            else
                Log("rec H: WARNING %s made %s outside a level op's call (not keyed: the client can't find its own)", kismet::PathOf(maker).c_str(),
                    kismet::PathOf(made).c_str());
        }
        return;
    }
    ObjInfo& by = *g_frames.back().info;
    uint32_t record = g_ctx == Ctx::Pass ? g_w.pass : g_w.pass + 1;
    R::OpRef makerRef = InternOp(maker, by);
    uint32_t n = g_w.madeCounts[R::KeyIdentity(by.pathHash, record, 0)]++;
    ObjInfo& i = Info(made);
    i.made = true, i.makerRef = makerRef, i.makerHash = by.pathHash;
    i.madePass = record, i.madeN = n, i.key = 0, i.ref = 0;
    uint64_t identity = KeyIdentityOf(i);
    g_w.made[identity] = made;
    ++(copy ? g_tot.copies : g_tot.spawns);
    UObject* on = copy ? static_cast<USequenceEvent*>(made)->Originator : nullptr;
    R::ObjectName what;
    if (copy) {
        what = NameOf(on, Naming::Paths);
    } else {
        char const* tag = static_cast<AActor*>(made)->Tag.GetName();
        what = {R::ObjectKind::Unnamed, 0, R::PathHash(kismet::ClassShortName(made) + ":" + (tag ? tag : "None"))};
    }
    if (g_ctxRecord && !g_ctxFull) AddTrace(R::Made{InternKey(i), what, NameText(made->Name)});
    if (copy) counters::Add("rec H: copies made by", kismet::PathOf(maker));
    if (g_w.madeLogged++ < 20)
        Log("rec H: %s made %s %s in %s %u (n %u, key %016llx)%s%s", kismet::PathOf(maker).c_str(), copy ? "the copy" : "the actor",
            NameText(made->Name).c_str(), g_ctx == Ctx::Pass ? "pass" : "gap", record, n,
            static_cast<unsigned long long>(identity), copy ? " attached to " : "", copy ? (on ? kismet::PathOf(on).c_str() : "None") : "");
}

void FinalizeHash(PendingHash const& p) {
    if (p.what == What::TimedEndVars) {
        auto& inputs = Inputs();
        if (p.index < inputs.size())
            if (auto* t = std::get_if<R::TimedEnd>(&inputs[p.index].input)) t->vars.clear(), ReadVars(p.op, Links::Results, Naming::Ids, &t->vars, nullptr);
        return;
    }
    auto& trace = Trace();
    if (p.index >= trace.size()) return;
    uint32_t hash = VarHash(p.op);
    if (auto* a = std::get_if<R::Activation>(&trace[p.index])) a->varHash = hash;
    else if (auto* e = std::get_if<R::End>(&trace[p.index])) e->varHash = hash;
}

void FinalizeHashes(bool all) {
    if (g_pendingHashes.empty()) return;
    std::vector<PendingHash> keep;
    std::vector<PendingHash> pending;
    pending.swap(g_pendingHashes);
    for (PendingHash const& p : pending)
        if (all || p.wait == Wait::Trigger) FinalizeHash(p);
        else keep.push_back(p);
    keep.insert(keep.end(), g_pendingHashes.begin(), g_pendingHashes.end());
    g_pendingHashes.swap(keep);
}

void FinalizeFor(USequenceOp* op, Wait wait) {
    for (size_t k = 0; k < g_pendingHashes.size();) {
        if (g_pendingHashes[k].op == op && g_pendingHashes[k].wait == wait) {
            PendingHash p = g_pendingHashes[k];
            g_pendingHashes.erase(g_pendingHashes.begin() + static_cast<std::ptrdiff_t>(k));
            FinalizeHash(p);
        } else {
            ++k;
        }
    }
}

void Promote(USequenceOp* op, Wait from, Wait to) {
    for (PendingHash& p : g_pendingHashes)
        if (p.op == op && p.wait == from) p.wait = to;
}

void FinalizeEventsFrom(size_t depth) {
    for (size_t k = 0; k < g_pendingEvents.size();) {
        if (g_pendingEvents[k].depth < depth) {
            ++k;
            continue;
        }
        PendingEvent p = g_pendingEvents[k];
        g_pendingEvents.erase(g_pendingEvents.begin() + static_cast<std::ptrdiff_t>(k));
        auto& inputs = Inputs();
        if (p.index < inputs.size())
            if (auto* e = std::get_if<R::Event>(&inputs[p.index].input)) e->vars.clear(), ReadVars(p.event, Links::Writable, Naming::Ids, &e->vars, nullptr);
    }
}

void FinalizeAll() {
    FinalizeHashes(true);
    FinalizeEventsFrom(0);
}

struct DeferredFound {
    mecoop::ObjRef<> variable;
    bool searched = false;
};
std::vector<DeferredFound> g_foundDeferred;
void FinalizeGapEventItem(bool frameEnd);

void FinalizeGapEvent(bool frameEnd) {
    if (!g_pendingGap.event.Kept()) return;
    uint32_t const at = g_pendingGap.index;
    FinalizeGapEventItem(frameEnd);
    bool const placed = at < g_cur.gap.size() && std::holds_alternative<R::Event>(g_cur.gap[at]);
    if (placed && g_cur.gap.size() != at + 1) {
        Log("rec: WARNING the host's gap event at item %u of gap %u: %zu items went between it and its find-by-tag answers", at + 1, g_w.pass + 1,
            g_cur.gap.size() - at - 1);
        net::DivergedHere("items went between the host's gap event and its find-by-tag answers");
    }
    std::vector<DeferredFound> deferred;
    deferred.swap(g_foundDeferred);
    for (DeferredFound const& d : deferred)
        if (UObject* v = d.variable.Held()) RecordFoundOf(v, d.searched, true);
}

void FinalizeGapEventItem(bool frameEnd) {
    PendingGap p = g_pendingGap;
    g_pendingGap = {};
    if (p.index >= g_cur.gap.size()) return;
    auto* item = std::get_if<R::Event>(&g_cur.gap[p.index]);
    if (!item) return;
    USequenceOp* const event = p.event.Held();
    if (!event) {
        g_late = {};
        if (g_sink) g_sink->Gap(g_w.number, g_w.pass + 1, g_cur.gap[p.index], g_w.dict);
        return;
    }
    std::string encodings;
    item->vars.clear();
    ReadVars(event, Links::Writable, Naming::Ids, &item->vars, &encodings);
    g_late = frameEnd ? LateCheck{p.event, R::VariableHash(encodings)} : LateCheck{};
    if (g_sink) g_sink->Gap(g_w.number, g_w.pass + 1, g_cur.gap[p.index], g_w.dict);
}

void CheckLate() {
    LateCheck l = g_late;
    g_late = {};
    USequenceOp* const event = l.event.Held();
    if (!event) return;
    std::string encodings;
    ReadVars(event, Links::Writable, Naming::Ids, nullptr, &encodings);
    if (R::VariableHash(encodings) == l.hash) return;
    ++g_x3.late;
    if (g_x3.lateLogged++ < 10)
        Log("rec X3: late variable write: %s's writable variables changed after the frame end that ended its item (before pass %u of world %u)",
            kismet::PathOf(event).c_str(), g_w.pass + 1, g_w.number);
}

bool PushGap(R::GapItem&& item, bool pending = false) {
    if (g_cur.gap.size() >= kRecordItems) {
        if (!g_curNotes.truncated) {
            g_curNotes.truncated = true, ++g_tot.truncated;
            Log("rec: WARNING gap %u of world %u has over %zu items: the rest of it isn't recorded", g_w.pass + 1, g_w.number, kRecordItems);
        }
        return false;
    }
    g_cur.gap.push_back(std::move(item));
    ++g_tot.gapItems;
    if (!pending && g_sink) g_sink->Gap(g_w.number, g_w.pass + 1, g_cur.gap.back(), g_w.dict);
    return true;
}

uint16_t LevelFlags(ULevelStreaming* l) {
    uint16_t f = 0;
    if (l->bIsVisible) f |= R::kLevelVisible;
    if (l->LoadedLevel) f |= R::kLevelLoaded;
    if (l->bHasLoadRequestPending) f |= R::kLevelLoadPending;
    if (l->bHasUnloadRequestPending) f |= R::kLevelUnloadPending;
    if (l->bShouldBeLoaded) f |= R::kLevelShouldBeLoaded;
    if (l->bShouldBeVisible) f |= R::kLevelShouldBeVisible;
    return f;
}

uint16_t Requested(ULevelStreaming* l) {
    return static_cast<uint16_t>((l->bShouldBeLoaded ? R::kRequestLoaded : 0) | (l->bShouldBeVisible ? R::kRequestVisible : 0));
}

R::LevelRef StreamingRef(ULevelStreaming* l) {
    auto [it, fresh] = g_w.levels.try_emplace(l);
    if (fresh) it->second.ref = InternLevel(NameText(l->PackageName));
    return it->second.ref;
}

std::vector<ULevelStreaming*> g_levelsForTable;

void Diffs(AWorldInfo* wi, bool passStart) {
    if (!wi) return;
    PendingCollect const* found = g_collect.pending ? &g_collect : g_flushing;
    std::vector<PendingCollect::LevelAt> const* at = found ? &found->levels : nullptr;
    uint32_t time = Bits(wi->TimeSeconds), dilation = Bits(wi->TimeDilation);
    R::Clock clock;
    if (!passStart && (!g_w.clockKnown || time != g_w.clockTime)) clock.has |= R::kClockTimeSeconds;
    if (!g_w.dilationKnown || dilation != g_w.clockDilation) clock.has |= R::kClockTimeDilation;
    if (clock.has) {
        clock.timeSecondsBits = time, clock.timeDilationBits = dilation;
        if (clock.has & R::kClockTimeSeconds) g_w.clockTime = time, g_w.clockKnown = true;
        g_w.clockDilation = dilation, g_w.dilationKnown = true;
        PushGap(clock);
    }
    R::Levels levels;
    for (unsigned k = 0; k < wi->StreamingLevels.Count(); ++k) {
        ULevelStreaming* l = wi->StreamingLevels.GetData()[k];
        if (!l) continue;
        uint16_t flags = LevelFlags(l);
        uint32_t generation = rec::LevelGeneration(l);
        if (at)
            for (PendingCollect::LevelAt const& e : *at)
                if (e.level == l) flags = e.flags, generation = e.generation;
        bool fresh = !g_w.levels.count(l);
        R::LevelRef ref = StreamingRef(l);
        LevelSeen& s = g_w.levels[l];
        bool changed = fresh || !g_w.levelsListed;
        if (!fresh && (generation != s.generation || flags != s.flags)) changed = true;
        if (!fresh && g_role != 2 && levelstate::EngineHolds(s.flags) && !levelstate::EngineHolds(flags)) net::LevelDeathsEnd(NameText(l->PackageName));
        s.generation = generation;
        s.flags = flags, s.loaded = l->LoadedLevel;
        if (changed) levels.changed.push_back({ref, flags, s.generation});
        if (changed && g_role != 2) g_levelsForTable.push_back(l);
    }
    g_w.levelsListed = true;
    if (!levels.changed.empty()) PushGap(std::move(levels));
    ABioTriggerStream* trigger = net::CurrentStreamTrigger();
    int32_t state = trigger ? trigger->m_StoredStateIndex : -1;
    if (!g_w.triggerKnown || trigger != g_w.trigger || state != g_w.triggerState) {
        g_w.trigger = trigger, g_w.triggerState = state, g_w.triggerKnown = true;
        PushGap(R::Trigger{NameOf(trigger), state});
    }
    if (wi->IsA(ABioWorldInfo::StaticClass())) {
        bool skip = static_cast<ABioWorldInfo*>(wi)->m_bCinematicSkip != 0;
        if (!g_w.skipKnown || skip != g_w.skip) {
            g_w.skip = skip, g_w.skipKnown = true;
            PushGap(R::Skip{skip});
        }
    }
    if (auto* root = static_cast<USequence*>(g_w.root)) {
        std::vector<UObject*> list(root->NestedSequences.GetData(), root->NestedSequences.GetData() + root->NestedSequences.Count());
        if (found && found->nestedTaken) {
            std::vector<UObject*> kept;
            for (UObject* o : found->nested)
                if (std::find(list.begin(), list.end(), o) != list.end()) kept.push_back(o);
            list = std::move(kept);
        }
        bool const same = g_w.nestedKnown && g_w.nested == list;
        if (!same) {
            g_w.nested = std::move(list);
            g_w.nestedKnown = true;
            R::Nested nested;
            for (UObject* s : g_w.nested)
                if (s) nested.sequences.push_back(InternOp(s, Info(s)));
            PushGap(std::move(nested));
        }
    }
}

void DiffsAndCollect(AWorldInfo* wi, bool passStart) {
    bool const pending = g_collect.pending;
    Diffs(wi, passStart);
    FlushCollect();
    if (pending) Diffs(wi, passStart);
}

bool Switched(char const* what, UObject* by = nullptr, bool atReturn = false) {
    if (g_w.switched) return true;
    UWorld* now = GWorld ? *GWorld : nullptr;
    if (!now || !(g_w.released || atReturn)) return false;
    g_w.switched = true;
    g_w.level = now->PersistentLevel;
    if (!g_w.released) kismet::ForgetLevels();
    kismet::NoteLevelKismet(now->PersistentLevel, "at the map load");
    Log("rec X5: world %u: GWorld switched to the new world %s %.1f ms into the map load (seen at %s%s%s)", g_w.number, kismet::PathOf(now).c_str(),
        (NowUs() - g_w.loadStartUs) / 1000, what, now == g_w.before ? ", at the old world's address" : "",
        g_w.released ? "" : ", no release seen in the load (an anomaly: its WARNING at the return)");
    UObject* byLevel = by;
    while (byLevel && !byLevel->IsA(ULevel::StaticClass())) byLevel = byLevel->Outer;
    Log("rec X5: world %u at the switch: GWorld 0x%llx (its level 0x%llx), the old world 0x%llx (its level 0x%llx); what was seen: %s, its level 0x%llx "
        "(that level's world 0x%llx)",
        g_w.number, reinterpret_cast<unsigned long long>(now), reinterpret_cast<unsigned long long>(now->PersistentLevel),
        reinterpret_cast<unsigned long long>(g_w.before), reinterpret_cast<unsigned long long>(g_w.beforeLevel),
        by ? kismet::PathOf(by).c_str() : "-", reinterpret_cast<unsigned long long>(byLevel),
        reinterpret_cast<unsigned long long>(byLevel ? byLevel->Outer : nullptr));
    return true;
}

std::vector<mecoop::ObjRef<>> g_restartedMatinees;
unsigned g_matineeLines = 0;

uint8_t MatineeFlags(USeqAct_Interp* m) {
    return (m->bIsPlaying ? R::kMatineePlaying : 0) | (m->bPaused ? R::kMatineePaused : 0) | (m->bReversePlayback ? R::kMatineeReverse : 0);
}

void MatineeDiffs() {
    std::vector<mecoop::ObjRef<>> restarted;
    restarted.swap(g_restartedMatinees);
    for (mecoop::ObjRef<> const& r : restarted) {
        UObject* op = r.Held();
        if (!op) continue;
        auto* m = static_cast<USeqAct_Interp*>(op);
        if (!m->bIsPlaying) continue;
        counters::Add("rec: matinee restarted between passes, a gap item:", kismet::PathOf(op));
        if (g_matineeLines++ < 20)
            Log("rec: matinee %s restarted between passes %u and %u, to %.4f: a gap item", kismet::PathOf(op).c_str(), g_w.pass, g_w.pass + 1, m->Position);
        PushGap(R::Matinee{InternOp(op, Info(op)), Bits(m->Position), MatineeFlags(m)});
    }
}

void GapPrologue(bool passStart = false) {
    FinalizeGapEvent(false);
    DiffsAndCollect(GameWorldInfo(), passStart);
    if (!g_flushing) MatineeDiffs();
}

bool FlushHolds() {
    return g_collect.pending || !g_restartedMatinees.empty();
}

void AddGap(R::GapItem&& item, USequenceOp* pendingEvent = nullptr) {
    GapPrologue();
    if (PushGap(std::move(item), pendingEvent != nullptr) && pendingEvent) g_pendingGap = {pendingEvent, static_cast<uint32_t>(g_cur.gap.size() - 1)};
}

void RecordPassRestarts() {
    size_t const depth = g_frames.size() + 1;
    size_t from = g_passRestarts.size();
    while (from > 0 && g_passRestarts[from - 1].depth >= depth) --from;
    for (size_t k = from; k < g_passRestarts.size(); ++k) {
        UObject* op = g_passRestarts[k].op.Held();
        if (!op || g_ctxFull) continue;
        auto* m = static_cast<USeqAct_Interp*>(op);
        counters::Add("rec: matinee restarted inside a pass, a pass input:", kismet::PathOf(op));
        if (g_matineeLines++ < 20)
            Log("rec: matinee %s restarted inside pass %u by %s, to %.4f: a pass input at that call's return", kismet::PathOf(op).c_str(), g_w.pass,
                kismet::PathOf(g_closed.obj).c_str(), m->Position);
        AddInput(PlaceOf(g_closed), R::Matinee{InternOp(op, Info(op)), Bits(m->Position), MatineeFlags(m), R::Exact{true, g_placeItems}}, g_closed.obj);
    }
    g_passRestarts.resize(from);
}

bool Mutes(UObject* obj) {
    return (!g_frames.empty() && g_frames.back().muted) || !(Info(obj).flags & kLevelKismet);
}

int PushFrame(UObject* obj, R::Slot slot, bool sequence) {
    if (g_frames.capacity() < kMaxFrames) g_frames.reserve(kMaxFrames);
    ObjInfo& info = Info(obj);
    bool const muted = (!g_frames.empty() && g_frames.back().muted) || !(info.flags & kLevelKismet);
    if (!muted) {
        EndScript();
        g_closedValid = false;
        g_placeItems = 0;
    }
    if (g_frames.size() >= kMaxFrames) {
        ++g_overflow;
        g_curNotes.overflow = true;
        g_ctxFull = true;
        if (!g_overflowLogged)
            g_overflowLogged = true,
            Log("rec: WARNING more than %zu nested Kismet calls in pass %u of world %u: the pass's recording stops there", kMaxFrames, g_w.pass,
                g_w.number);
        return 2;
    }
    Frame f;
    f.obj = obj, f.info = &info, f.slot = slot, f.sequence = sequence;
    f.muted = muted;
    f.scriptDepth = g_calls.size();
    if (!f.muted) {
        Touch(info);
        f.j = ++info.j[static_cast<int>(slot)];
        if (Replaying()) NameObj(obj, info), f.identity = IdentityOf(info);
    }
    g_frames.push_back(f);
    return 1;
}

void PopFrame() {
    if (g_overflow) {
        g_placeItems = 0;
        --g_overflow;
        return;
    }
    if (g_frames.empty()) return void(g_placeItems = 0);
    if (g_frames.back().muted) {
        g_frames.pop_back();
        FinalizeEventsFrom(g_frames.size() + 1);
        return;
    }
    g_placeItems = 0;
    EndScript();
    g_closed = g_frames.back();
    g_frames.pop_back();
    g_closedValid = true, g_closedScripted = false;
    if (!g_passRestarts.empty()) RecordPassRestarts();
    FinalizeEventsFrom(g_frames.size() + 1);
}

void Admit(UObject* sequence) {
    if (g_w.admitted.count(sequence)) return;
    auto* s = static_cast<USequence*>(sequence);
    for (unsigned k = 0; k < s->SequenceObjects.Count(); ++k) {
        USequenceObject* o = s->SequenceObjects.GetData()[k];
        if (!o || net::OpHooksCover(o)) continue;
        g_curNotes.hooksLate = true;
        if (g_w.unhookedSeen.insert(sequence).second && g_w.unhookedSeen.size() <= 10)
            Log("rec X6: %s updated before its classes were hooked (%s first; pass %u of world %u)", kismet::PathOf(sequence).c_str(),
                kismet::ClassShortName(o).c_str(), g_w.pass, g_w.number);
        return;
    }
    g_w.admitted.insert(sequence);
}

void ReplayLeave(bool frameReturns, bool trigger) {
    if (!Replaying() || g_inReplayDue) return;
    g_inReplayDue = true;
    if (trigger) g_replay->Observe();
    bool late;
    do {
        late = false;
        for (Here here; HereNow(&here) && g_replay->Due(here, false);) {}
        Here left;
        if (HereNow(&left) && g_replay->Due(left, true)) late = true;
    } while (late);
    if (frameReturns && !g_frames.empty() && !g_overflow && !g_frames.back().muted) {
        Frame const& f = g_frames.back();
        Here frame{f.identity, f.slot, f.j, false, 0, 0};
        while (g_replay->FrameEnds(frame)) {}
    }
    g_inReplayDue = false;
}

void SetSeed(int32_t seed) {
    if (g_exe.base) *reinterpret_cast<int32_t*>(g_exe.base + kGSRandSeedRva) = seed;
}

void LogWorldGlobals() {
    uint32_t ticking = ExeDword(kNewKismetTickingRva), gate = ExeDword(kStreamingGateRva), mxcsr = _mm_getcsr();
    Log("rec X1: world %u: GBioNewKismetTicking %u, streaming gate (0x16be7dc) %u, MXCSR 0x%08x", g_w.number, ticking, gate, mxcsr);
    g_x1.newTicking = ticking, g_x1.gate = gate, g_x1.mxcsr = mxcsr, g_x1.globalsKnown = true;
}

void CheckGlobals() {
    uint32_t ticking = ExeDword(kNewKismetTickingRva), gate = ExeDword(kStreamingGateRva), mxcsr = _mm_getcsr();
    if (!g_x1.globalsKnown) {
        g_x1.newTicking = ticking, g_x1.gate = gate, g_x1.mxcsr = mxcsr, g_x1.globalsKnown = true;
        return;
    }
    if (ticking != g_x1.newTicking)
        Log("rec X1: %s changed from 0x%x to 0x%x at pass %u of world %u", "GBioNewKismetTicking", g_x1.newTicking, ticking, g_w.pass, g_w.number);
    if (gate != g_x1.gate) Log("rec X1: %s changed from 0x%x to 0x%x at pass %u of world %u", "the streaming gate", g_x1.gate, gate, g_w.pass, g_w.number);
    if (mxcsr != g_x1.mxcsr) Log("rec X1: %s changed from 0x%x to 0x%x at pass %u of world %u", "MXCSR", g_x1.mxcsr, mxcsr, g_w.pass, g_w.number);
    g_x1.newTicking = ticking, g_x1.gate = gate, g_x1.mxcsr = mxcsr;
}

void LogSummaries();

void ClearPending() {
    g_pendingHashes.clear();
    g_pendingEvents.clear();
    g_pendingGap = {};
    g_foundDeferred.clear();
    g_late = {};
}

void EndWorld() {
    g_hits.clear(), g_hitPlace = {};
    if (!g_w.number) return;
    FinalizeGapEvent(false);
    Log("rec: world %u ends after pass %u (%u records%s); its tail: %zu gap items after its last pass, not followed by one", g_w.number, g_w.pass,
        g_w.records, g_w.fromStart ? "" : ", numbered from the module's load", g_cur.gap.size());
    if (g_w.pass) LogSummaries();
}

void NoteWorldLevels() {
    UWorld* world = GWorld ? *GWorld : nullptr;
    if (!world || !EngineReady()) return;
    kismet::NoteLevelKismet(world->PersistentLevel, "at the module's start inside this world (an effect playing now counts as placed)");
    AWorldInfo* wi = GameWorldInfo();
    for (unsigned i = 0; wi && i < wi->StreamingLevels.Count(); ++i) {
        ULevelStreaming* l = wi->StreamingLevels.GetData()[i];
        if (l && l->LoadedLevel && (l->bIsVisible || *reinterpret_cast<uint32_t const*>(reinterpret_cast<BYTE const*>(l->LoadedLevel) + kLevelKismetAttached)))
            kismet::NoteLevelKismet(l->LoadedLevel, "at the module's start inside this world");
    }
}

std::vector<R::TraceItem> g_gapTrace;

void BeginWorld(bool fromStart) {
    g_gapTrace.clear();
    ClearPending();
    ClearPlaces();
    g_ctx = Ctx::None;
    World next;
    next.number = g_w.number + 1;
    next.fromStart = fromStart;
    g_w = std::move(next);
    g_cur = {};
    g_curNotes = {};
    g_dictAtPass = 0;
    g_recording = g_wanted;
    g_collect = {};
    g_x6Counts.lines = 0;
    g_restartedMatinees.clear(), g_matineeLines = 0;
    if (!fromStart) kismet::ForgetLevels(), NoteWorldLevels();
    LogWorldGlobals();
}

void EnsureWorld() {
    InitRanges();
    if (!g_w.number) BeginWorld(false);
}

uint32_t ObjectBytes(R::ObjectName const& o) {
    return o.kind == R::ObjectKind::None || o.kind == R::ObjectKind::Player ? 1 : o.kind == R::ObjectKind::Synced ? 5 : o.kind == R::ObjectKind::Member || o.kind == R::ObjectKind::Object ? 11 : 3;
}

uint32_t ValueBytes(std::vector<R::VarValue> const& vars) {
    uint32_t n = 0;
    for (R::VarValue const& v : vars)
        n += 3 + (v.value.kind == R::ValueKind::String || v.value.kind == R::ValueKind::Name ? 1 + static_cast<uint32_t>(v.value.text.size())
                  : v.value.kind == R::ValueKind::Vector                                     ? 12
                  : v.value.kind == R::ValueKind::VectorList ? 1 + 4 * static_cast<uint32_t>(v.value.vecs.size())
                  : v.value.kind == R::ValueKind::Object || v.value.kind == R::ValueKind::ObjectList || v.value.kind == R::ValueKind::Unread
                      ? 1 + 3 * static_cast<uint32_t>(v.value.objects.size())
                      : 4);
    return n;
}

uint32_t TraceBytes(R::TraceItem const& t) {
    return std::visit(Overload{[](R::Activation const&) -> uint32_t { return 11; }, [](R::UpdateInput const&) -> uint32_t { return 6; },
                               [](R::End const&) -> uint32_t { return 10; },
                               [](R::Fired const& f) -> uint32_t {
                                   return 6 + static_cast<uint32_t>(f.outputs.size()) + ObjectBytes(f.instigator) + ObjectBytes(f.originator);
                               },
                               [](R::PlotWritten const&) -> uint32_t { return 10; }, [](R::Request const&) -> uint32_t { return 5; },
                               [](R::Conversation const& c) -> uint32_t {
                                   return 6 + ObjectBytes(c.conversation) + ObjectBytes(c.owner) + ObjectBytes(c.target);
                               },
                               [](R::Made const& m) -> uint32_t { return 8 + ObjectBytes(m.made); },
                               [](R::Retouched const& r) -> uint32_t { return 5 + ObjectBytes(r.trigger); }},
                      t);
}

uint32_t DrawBytes(R::Draw const& d) {
    return d.source == R::DrawSource::FindByTag ? 5 + static_cast<uint32_t>(1 + 3 * d.answer.objects.size()) : 6;
}

uint32_t InputBytes(R::Input const& in) {
    return 5 + std::visit(Overload{[](R::Event const& e) -> uint32_t {
                                       return 11 + static_cast<uint32_t>(e.outputs.size()) + ObjectBytes(e.originator) + ObjectBytes(e.instigator) +
                                              ValueBytes(e.vars);
                                   },
                                   [](R::Plot const&) -> uint32_t { return 10; },
                                   [](R::TimedEnd const& t) -> uint32_t { return 7 + ValueBytes(t.vars); },
                                   [](R::Running const& r) -> uint32_t { return 6 + ValueBytes(r.vars); },
                                   [](R::Draw const& d) -> uint32_t { return DrawBytes(d); }, [](R::Preload const&) -> uint32_t { return 6; },
                                   [](R::Squad const& q) -> uint32_t { return 4 + ObjectBytes(q.pawn) + ObjectBytes(q.squad); },
                                   [](R::Collision const& c) -> uint32_t { return 3 + ObjectBytes(c.pawn); },
                                   [](R::Hit const& h) -> uint32_t {
                                       return 40 + ObjectBytes(h.target) + static_cast<uint32_t>(h.damageType.size() + h.bone.size() + h.causer.path.size() +
                                                                                                h.damageObject.path.size() + h.physMaterial.path.size());
                                   },
                                   [](R::PlaceableSet const& c) -> uint32_t { return 3 + ObjectBytes(c.placeable); },
                                   [](R::Matinee const&) -> uint32_t { return 9; },
                                   [](R::Trigger const& t) -> uint32_t { return 6 + ObjectBytes(t.trigger); }},
                          in);
}

uint32_t GapBytes(R::GapItem const& g) {
    return 4 + std::visit(Overload{[](R::Event const& e) -> uint32_t {
                                       return 12 + static_cast<uint32_t>(e.outputs.size()) + ObjectBytes(e.originator) + ObjectBytes(e.instigator) +
                                              ValueBytes(e.vars);
                                   },
                                   [](R::Plot const&) -> uint32_t { return 10; },
                                   [](R::Levels const& l) -> uint32_t { return 2 + 5 * static_cast<uint32_t>(l.changed.size()); },
                                   [](R::Trigger const& t) -> uint32_t { return 6 + ObjectBytes(t.trigger); },
                                   [](R::Nested const& n) -> uint32_t { return 2 + 2 * static_cast<uint32_t>(n.sequences.size()); },
                                   [](R::Clock const&) -> uint32_t { return 9; },
                                   [](R::SubPass const& s) -> uint32_t {
                                       uint32_t n = 12;
                                       for (R::Placed const& p : s.inputs) n += InputBytes(p.input);
                                       for (R::TraceItem const& t : s.trace) n += TraceBytes(t);
                                       return n;
                                   },
                                   [](R::Expect const& e) -> uint32_t { return TraceBytes(e.item); },
                                   [](R::Skip const&) -> uint32_t { return 1; },
                                   [](R::Transition const&) -> uint32_t { return 25; }, [](R::Preload const&) -> uint32_t { return 6; },
                                   [](R::Matinee const&) -> uint32_t { return 9; }, [](R::Draw const& d) -> uint32_t { return DrawBytes(d); },
                                   [](R::Squad const& q) -> uint32_t { return 4 + ObjectBytes(q.pawn) + ObjectBytes(q.squad); },
                                   [](R::Collision const& c) -> uint32_t { return 3 + ObjectBytes(c.pawn); },
                                   [](R::UiClose const& u) -> uint32_t { return u.kind == R::UiCloseKind::GalaxyMap ? 1 : u.kind == R::UiCloseKind::MessageStep ? 9 : 6; },
                                   [](R::UnitRuns const& u) -> uint32_t { return u.unit == R::HeldUnit::Menu ? 9 : 5; },
                                   [](R::Collect const&) -> uint32_t { return 7; },
                                   [](R::ScreenCommand const& m) -> uint32_t {
                                       if (m.screen == R::Screen::PartySelect || m.screen == R::Screen::CharacterRecord) {
                                           uint32_t n = m.screen == R::Screen::CharacterRecord ? 3 + 5 + 1 + 4 + 1 + (m.locks ? 2 : 0) : 3;
                                           if (m.screen == R::Screen::CharacterRecord && m.member != 0xFF) n += 1 + static_cast<uint32_t>(m.memberTag.size());
                                           if (m.screen == R::Screen::CharacterRecord && m.call == R::MenuCall::ToggleHelmet) n += 1;
                                           for (std::string const& a : m.arguments) n += 1 + static_cast<uint32_t>(a.size());
                                           return n;
                                       }
                                       return 10 + static_cast<uint32_t>(m.selected.size()) + (m.hasCursor ? 12 : 0);
                                   }},
                          g);
}

uint32_t EstimateBytes(R::Record const& r, size_t newDefinitions) {
    R::PassHeader const& h = r.header;
    uint32_t n = 13;
    if (h.flags & R::kHasGameTime) n += 4;
    if (h.flags & R::kHasTimeSeconds) n += 4;
    if (h.flags & R::kHasGapCount) n += 1;
    if (h.flags & R::kHasItems) n += 2;
    for (R::GapItem const& g : r.gap) n += GapBytes(g);
    for (R::Placed const& p : r.inputs) n += InputBytes(p.input);
    for (R::TraceItem const& t : r.trace) n += TraceBytes(t);
    return n + 10 * static_cast<uint32_t>(newDefinitions);
}

size_t DictionarySize() {
    return g_w.dict.levels.size() + g_w.dict.ops.size() + g_w.dict.actors.size() + g_w.dict.keys.size() + g_w.dict.members.size();
}

int Bucket(double us, int buckets = 64) {
    if (us < 1) return 0;
    return std::min(buckets - 1, static_cast<int>(std::log2(us) * 4) + 1);
}

double BucketTop(int b) {
    return std::exp2(b / 4.0);
}

void X12Pass(double passUs, uint64_t recTicks, unsigned items, uint32_t bytes) {
    if (!g_x12.passes) g_x12.startUs = NowUs(), g_x12.startTsc = __rdtsc();
    ++g_x12.passes;
    g_x12.passUsSum += passUs;
    g_x12.passUsMax = std::max(g_x12.passUsMax, passUs);
    ++g_x12.hist[Bucket(passUs)];
    g_x12.recTicksSum += recTicks;
    g_x12.recTicksMax = std::max(g_x12.recTicksMax, recTicks);
    g_x12.items += items;
    g_x12.itemsMax = std::max(g_x12.itemsMax, items);
    g_x12.bytes += bytes;
    if (!items) ++g_x12.quiet;
}

void LogX12() {
    if (!g_x12.passes) return;
    double nowUs = NowUs();
    double seconds = std::max(1e-6, (nowUs - g_x12.startUs) / 1e6);
    double ticksPerUs = std::max(1e-6, static_cast<double>(__rdtsc() - g_x12.startTsc) / std::max(1.0, nowUs - g_x12.startUs));
    unsigned target = (g_x12.passes * 99 + 99) / 100, seen = 0;
    double p99 = 0;
    for (int b = 0; b < 64; ++b) {
        seen += g_x12.hist[b];
        if (seen >= target) {
            p99 = BucketTop(b);
            break;
        }
    }
    double n = g_x12.passes;
    Log("rec X12: world %u passes %u in %.1f s (%.1f/s): pass %.1f us mean, p99 %.0f, max %.0f; recorder %.1f us mean, max %.0f; items "
        "%.2f/pass (max %u), est. %.1f B/pass, %.2f KB/s; quiet %.1f %%",
        g_w.number, g_x12.passes, seconds, n / seconds, g_x12.passUsSum / n, p99, g_x12.passUsMax,
        static_cast<double>(g_x12.recTicksSum) / ticksPerUs / n, static_cast<double>(g_x12.recTicksMax) / ticksPerUs,
        static_cast<double>(g_x12.items) / n, g_x12.itemsMax, static_cast<double>(g_x12.bytes) / n, static_cast<double>(g_x12.bytes) / 1024 / seconds,
        100.0 * g_x12.quiet / n);
    g_x12 = {};
}

enum : int { kNothing = 0, kPass = 1, kSubPass = 2, kFrameOk = 3, kFrameOver = 4 };
enum class Outer : uint8_t { Pass, RootOther, Gui, Sub, Other };

char const* OuterText(Outer k) {
    switch (k) {
        case Outer::Pass: return "game root, world tick";
        case Outer::RootOther: return "game root, another caller";
        case Outer::Gui: return "another world's root";
        case Outer::Sub: return "sub-pass";
        default: return "other";
    }
}

constexpr unsigned kX4Lines = 40;

void LogX4(USequence* root) {
    auto const& list = root->NestedSequences;
    bool same = g_w.x4Known && g_w.x4Nested.size() == list.Count();
    for (unsigned k = 0; same && k < list.Count(); ++k) same = g_w.x4Nested[k] == list.GetData()[k];
    if (same) return;
    g_w.x4Nested.assign(list.GetData(), list.GetData() + list.Count());
    g_w.x4Known = true;
    if (g_w.x4Lines++ >= kX4Lines) {
        if (g_w.x4Lines == kX4Lines + 1) Log("rec X4: world %u: more changes of the root's nested sequences, not logged", g_w.number);
        return;
    }
    std::string text;
    static constexpr char kLevelSuffix[] = ".TheWorld.PersistentLevel.Main_Sequence";
    for (UObject* s : g_w.x4Nested) {
        std::string path = s ? kismet::PathOf(s) : "None";
        size_t at = path.find(kLevelSuffix);
        if (at != std::string::npos && at + sizeof kLevelSuffix - 1 == path.size()) path.resize(at);
        text += (text.empty() ? "" : ", ") + path;
    }
    Log("rec X4: world %u pass %u: the root's nested sequences (%zu): %s", g_w.number, g_w.pass, g_w.x4Nested.size(), text.c_str());
}

void StartPass(USequence* root, float delta, AWorldInfo* wi) {
    g_recording = g_wanted;
    R::UnitRuns runs;
    bool const unitRuns = !g_replay && g_role != 2 &&
                          (kismetbox::HostPassStarts(wi->bPlayersOnly != 0, &runs.unit, &runs.pass) || screens::HostPassStarts(&runs));
    CloseStrayHostCall();
    if (g_w.inLoad) Switched("a pass");
    g_w.root = root;
    if (g_recording) {
        if (g_role != 2) net::HostPassStarts();
        FinalizeGapEvent(false);
        CheckLate();
        GapPrologue(true);
        if (g_role != 2) net::HostScanSynced();
        if (unitRuns) {
            AddGap(R::UnitRuns{runs});
            char const* const unit = runs.unit == R::HeldUnit::Box ? "a box" : runs.unit == R::HeldUnit::Screen ? "the squad screen" : "its followed menu";
            if (runs.unit == R::HeldUnit::Menu)
                counters::Add("rec: the host's pass starts with its paused unit still up:", unit, "pass %u of world %u from pass %u, opener %u", g_w.pass + 1,
                              g_w.number, runs.pass, runs.opener);
            else
                counters::Add("rec: the host's pass starts with its paused unit still up:", unit, "pass %u of world %u from pass %u", g_w.pass + 1, g_w.number,
                              runs.pass);
            if (g_w.unitRuns++ < 3 || g_w.unitRuns % 100 == 0)
                Log("rec: the host's pass %u of world %u starts with its paused unit from pass %u still up (%s%s; %u such passes): its UnitRuns item, player 2 runs it with its copy up",
                    g_w.pass + 1, g_w.number, runs.pass, runs.unit == R::HeldUnit::Box ? "a box" : runs.unit == R::HeldUnit::Screen ? "the squad screen" : "its followed menu, opener ",
                    runs.unit == R::HeldUnit::Menu ? std::to_string(runs.opener).c_str() : "", g_w.unitRuns);
        }
    }
    ++g_w.pass, ++g_serial, ++g_x1.passes, ++g_tickPasses;
    g_hitPlace = {};
    g_ctx = Ctx::Pass;
    g_ctxRecord = g_recording || g_replay, g_ctxFull = false, g_ctxItems = 0;
    g_passStartUs = NowUs();
    g_order = 0, g_passActivations = 0, g_passEvents[0] = g_passEvents[1] = g_passEvents[2] = 0;
    R::PassHeader& h = g_cur.header;
    h = {};
    h.pass = g_w.pass, h.deltaBits = Bits(delta);
    float time = wi->TimeSeconds, gameTime = wi->GameTimeSeconds;
    float predicted = g_w.lastTimeSeconds + delta;
    if (!g_w.havePrev || Bits(predicted) != Bits(time)) h.flags |= R::kHasTimeSeconds, h.timeSecondsBits = Bits(time);
    float predictedGame = g_w.lastGameTime + delta;
    if (g_w.havePrev && Bits(predictedGame) != Bits(gameTime)) ++g_w.gameTimeMismatches;
    if (g_w.pass == 1) g_w.gameTimeBefore = gameTime - delta;
    g_w.deltaSum += delta;
    g_w.lastTimeSeconds = time, g_w.lastGameTime = gameTime, g_w.havePrev = true;
    g_w.clockTime = Bits(time), g_w.clockKnown = true;
    h.gapCount = static_cast<uint32_t>(g_cur.gap.size());
    if (h.gapCount) h.flags |= R::kHasGapCount;
    g_curNotes.notFromStart = !g_w.fromStart;
    CheckGlobals();
    if (g_ctxRecord) {
        g_requested.clear();
        for (unsigned k = 0; k < wi->StreamingLevels.Count(); ++k)
            if (ULevelStreaming* l = wi->StreamingLevels.GetData()[k]) g_requested.push_back({l, Requested(l)});
    }
    if (g_w.pass == 1) Log("rec: world %u pass 1: the game root is %s", g_w.number, kismet::PathOf(root).c_str());
    LogX4(root);
    PushFrame(root, R::Slot::Update, true);
    Admit(root);
}

void LogX5Pass() {
    if (g_w.pass > kX5Passes || (g_role == 0 && g_mode != Mode::On)) return;
    Log("rec X5: world %u pass %u delta %.6f (0x%08x) activations %u events %u (world %u, internal %u, replays %u) sub-passes %u order %016llx",
        g_w.number, g_w.pass, FloatOf(g_cur.header.deltaBits), g_cur.header.deltaBits, g_passActivations,
        g_passEvents[0] + g_passEvents[1] + g_passEvents[2], g_passEvents[0], g_passEvents[2], g_passEvents[1], g_gapSubPasses,
        static_cast<unsigned long long>(g_order));
}

void EndPass() {
    if (g_replay) {
        ReplayLeave(true, true);
        g_replay->Observe();
        g_inReplayDue = g_inPassEnd = true;
        g_replay->PassEnd();
        g_inReplayDue = g_inPassEnd = false;
    }
    PopFrame();
    FinalizeAll();
    if (!g_replay) FinalizeHits(false);
    AWorldInfo* wi = GameWorldInfo();
    R::PassHeader& h = g_cur.header;
    if (wi && (h.pass == 1 || h.pass % 64 == 0)) h.flags |= R::kHasGameTime, h.gameTimeBits = Bits(wi->GameTimeSeconds);
    if (g_ctxRecord && wi) {
        for (unsigned k = 0; k < wi->StreamingLevels.Count(); ++k) {
            ULevelStreaming* l = wi->StreamingLevels.GetData()[k];
            if (!l) continue;
            uint16_t now = Requested(l);
            auto before = std::find_if(g_requested.begin(), g_requested.end(), [&](auto const& r) { return r.first == l; });
            if (before != g_requested.end() && before->second == now) continue;
            bool known = false;
            uint16_t const host = g_replay ? lockstep::HostRequested(l, &known) : 0;
            if (!known || host != now) AddTrace(R::Request{StreamingRef(l), now});
        }
    }
    if (!g_cur.inputs.empty() || !g_cur.trace.empty()) h.flags |= R::kHasItems;
    if (wi && wi->IsA(ABioWorldInfo::StaticClass()) && g_w.skipKnown) g_w.skip = static_cast<ABioWorldInfo*>(wi)->m_bCinematicSkip != 0;
    double passUs = NowUs() - g_passStartUs;
    bool recorded = g_ctxRecord;
    g_ctx = Ctx::None;
    bool const passEndedNote = recorded && g_recording && !g_replay && g_role != 2 && wi;
    bool const passPlayersOnly = wi && wi->bPlayersOnly != 0;
    uint32_t const endedPass = h.pass;
    ClearPlaces();
    LogX5Pass();
    if (!g_w.startPoint) g_w.activations += g_passActivations, g_w.events += g_passEvents[0] + g_passEvents[1] + g_passEvents[2];
    g_gapSubPasses = 0;
    unsigned items = 0;
    uint32_t bytes = 0;
    if (recorded) {
        g_cur.kismetWorld = g_w.number, g_cur.d30World = g_d30;
        for (R::GapItem const& g : g_cur.gap)
            if (auto const* s = std::get_if<R::SubPass>(&g)) items += static_cast<unsigned>(s->inputs.size() + s->trace.size());
        items += static_cast<unsigned>(g_cur.gap.size() + g_cur.inputs.size() + g_cur.trace.size());
        size_t dictionary = DictionarySize();
        bytes = EstimateBytes(g_cur, dictionary - std::min(dictionary, g_dictAtPass));
        g_dictAtPass = dictionary;
        g_curNotes.passUs = passUs, g_curNotes.recTicks = g_ticks, g_curNotes.bytes = bytes;
        if (g_sink) g_sink->Pass(g_cur, g_w.dict);
        g_ring.push_back({std::move(g_cur), g_curNotes, items});
        g_ringItems += items;
        while (g_ring.size() > kRingRecords || (g_ringItems > kRingItems && g_ring.size() > 1)) {
            g_ringItems -= g_ring.front().items;
            g_ring.pop_front();
        }
        ++g_tot.records, ++g_w.records;
    }
    X12Pass(passUs, g_ticks, items, bytes);
    g_ticks = 0;
    g_cur = {};
    g_curNotes = {};
    if (passEndedNote) kismetbox::HostPassEnded(g_w.number, endedPass, passPlayersOnly);
}

size_t g_subGapAt = 0;

void StartSubPass(USequence* sequence, float delta, Caller const& caller) {
    bool record = g_recording && !(g_w.inLoad && !Switched("a sub-pass"));
    if (g_recording && !record) ++g_w.teardownSubPasses;
    if (record) GapPrologue(), g_subGapAt = g_cur.gap.size();
    g_sub = {};
    g_sub.ordinal = g_subOrdinal++;
    ++g_serial, ++g_gapSubPasses;
    if (!g_w.startPoint) ++g_w.subPasses;
    g_ctx = Ctx::SubPass;
    g_subBound = g_binder && !g_replay;
    if (g_subBound) g_subBinder = g_binder, g_replay = g_binder->SubPassStart(sequence);
    g_subPushed = record;
    g_ctxRecord = record || g_subBound, g_ctxFull = false, g_ctxItems = 0;
    if (g_ctxRecord) {
        g_sub.sequence = InternOp(sequence, Info(sequence));
        g_sub.callerRva = static_cast<uint32_t>(caller.rva);
        g_sub.deltaBits = Bits(delta);
    }
    PushFrame(sequence, R::Slot::Update, true);
    if (!g_frames.empty() && !g_frames.back().muted) Admit(sequence);
}

void EndSubPass() {
    bool bound = std::exchange(g_subBound, false);
    if (bound && g_replay) {
        ReplayLeave(true, true);
        g_replay->Observe();
        g_inReplayDue = g_inPassEnd = true;
        g_replay->PassEnd();
        g_inReplayDue = g_inPassEnd = false;
    }
    PopFrame();
    FinalizeAll();
    if (!g_replay) FinalizeHits(true);
    bool record = g_subPushed;
    g_ctx = Ctx::None;
    ClearPlaces();
    if (bound) {
        g_replay = nullptr;
        std::exchange(g_subBinder, nullptr)->SubPassEnd(g_sub);
    }
    if (!record) return;
    if (g_sub.inputs.empty() && g_sub.trace.empty()) {
        ++g_x1.emptySubPasses;
        return;
    }
    if (g_cur.gap.size() != g_subGapAt) {
        Log("rec: WARNING the host's sub-pass in gap %u: %zu items went into the gap while it ran, ahead of its item", g_w.pass + 1,
            g_cur.gap.size() - std::min(g_cur.gap.size(), g_subGapAt));
        net::DivergedHere("items went into the host's gap while its sub-pass ran");
    }
    PushGap(std::move(g_sub));
}

int BeginOutermost(USequence* sequence, float delta) {
    EnsureWorld();
    ++g_x1.depth0;
    ULevel* level = WorldLevel();
    AWorldInfo* wi = GameWorldInfo();
    bool ui = sequence->IsA(UUISequence::StaticClass());
    bool gameRoot = !ui && wi && !sequence->ParentSequence && sequence->Outer == level;
    Caller caller = SequenceCaller();
    if (!caller.known) {
        ++g_x1.unknown;
        if (!g_x1.unknownLogged)
            g_x1.unknownLogged = true,
            Log("rec X1: WARNING a sequence update's caller isn't on the stack walk: taken for a sub-pass, not a pass");
    }
    Outer kind;
    if (gameRoot) {
        kind = caller.rva == kWorldTickReturnRva ? Outer::Pass : Outer::RootOther;
    } else if (ui) {
        kind = Outer::Other;
    } else if (!sequence->ParentSequence && sequence->Outer && sequence->Outer->IsA(ULevel::StaticClass()) && !GameLevel(wi, sequence->Outer)) {
        kind = Outer::Gui;
    } else {
        kind = kismet::IsLevelKismet(sequence) ? Outer::Sub : Outer::Other;
    }
    switch (kind) {
        case Outer::RootOther: ++g_x1.rootOther; break;
        case Outer::Gui: ++g_x1.gui; break;
        case Outer::Sub: ++g_x1.subPasses, ++g_x1.subCallers[caller.rva]; break;
        case Outer::Other: ++g_x1.other; break;
        default: break;
    }
    uintptr_t site = caller.known ? caller.rva : ~uintptr_t(1);
    if (g_x1.seen.insert({site, KeyOf(sequence->Class), static_cast<int>(kind)}).second)
        Log("rec X1: depth-0 update of %s (%s) from rva 0x%llx (function 0x%llx%s), world %u pass %u", kismet::PathOf(sequence).c_str(), OuterText(kind),
            static_cast<unsigned long long>(caller.rva),
            static_cast<unsigned long long>(caller.known ? FunctionRva(g_exe.base + caller.rva) : 0), caller.known ? "" : ", unknown", g_w.number, g_w.pass);
    switch (kind) {
        case Outer::Pass: StartPass(sequence, delta, wi); return kPass;
        case Outer::RootOther:
        case Outer::Sub: StartSubPass(sequence, delta, caller); return kSubPass;
        default: return kNothing;
    }
}

void OutsidePass(USequenceOp* op, R::Slot slot) {
    if (!g_recording) return;
    ObjInfo& info = Info(op);
    if (!(info.flags & kLevelKismet) || !InGameWorld(op, info)) return;
    int kind = static_cast<int>(slot);
    unsigned& n = slot == R::Slot::Activated ? g_x3.activations : slot == R::Slot::Update ? g_x3.updates : g_x3.ends;
    ++n;
    if (g_x3.logged[kind]++ >= 10) return;
    Caller c = ExeCaller();
    NameObj(op, info);
    Log("rec X3: %s %s outside a pass (caller 0x%llx, function 0x%llx)",
        slot == R::Slot::Activated ? "activation" : slot == R::Slot::Update ? "update" : "end", info.path.c_str(),
        static_cast<unsigned long long>(c.rva), static_cast<unsigned long long>(c.function));
}

using QueueOpFn = uint32_t (*)(UObject* sequence, UObject* op, uint32_t pushTop);
using QueueDelayedFn = uint32_t (*)(UObject* sequence, UObject* activator, void const* link, float delay);
QueueOpFn g_queueOp = nullptr;
QueueDelayedFn g_queueDelayed = nullptr;
std::vector<void**> g_queueVtables;

void OnQueue(UObject* sequence, UObject* op, bool pushTop, uintptr_t returnAddress) {
    Cost cost;
    if (g_ctx != Ctx::None) {
        if (!g_frames.empty() && g_frames.back().muted) return;
        ReplayLeave(false, true);
        if (g_ctx == Ctx::SubPass) ++g_x3.queueSub;
        FinalizeHashes(false);
        bool preload = !g_replay && g_ctxRecord && !g_ctxFull && sequence && op && returnAddress == g_exe.base + kPreloadQueueReturnRva &&
                       !g_frames.empty() && !g_frames.back().muted;
        Frame const* from = preload ? PlaceFrame() : nullptr;
        if (from && from->muted) from = &g_frames.back();
        if (from) AddInput(PlaceOf(*from), R::Preload{InternOp(sequence, Info(sequence)), InternOp(op, Info(op)), R::Exact{from == &g_closed, g_placeItems}}, op);
        CloseScript();
        g_closedValid = false;
        g_placeItems = 0;
        if (!g_frames.empty()) ++g_frames.back().q;
        if (g_ctxRecord && op) {
            ObjInfo& info = Info(op);
            NameObj(op, info);
            g_cur.queueHash = SplitMix64(g_cur.queueHash ^ SplitMix64(info.pathHash ^ (pushTop ? 1 : 0)));
        }
        return;
    }
    if (!g_recording || !op) return;
    if (op == g_lastEvent) {
        ++g_x3.queueEventOwn;
        return;
    }
    ObjInfo& info = Info(op);
    if (!(info.flags & kLevelKismet) || !InGameWorld(op, info)) return;
    if (!g_replay && sequence && returnAddress == g_exe.base + kPreloadQueueReturnRva)
        return AddGap(R::Preload{InternOp(sequence, Info(sequence)), InternOp(op, info)});
    ++g_x3.queueOther;
    if (g_x3.queueLogged++ >= 10) return;
    NameObj(op, info);
    uintptr_t rva = g_exe.Has(returnAddress) ? returnAddress - g_exe.base : 0;
    Log("rec X3: %s %s outside a pass (caller 0x%llx, function 0x%llx)", "queue call", info.path.c_str(), static_cast<unsigned long long>(rva),
        static_cast<unsigned long long>(rva ? FunctionRva(returnAddress) : 0));
}

void OnQueueDelayed(void const* link, float delay) {
    if (g_ctx == Ctx::None || !g_ctxRecord || !link) return;
    Cost cost;
    UObject* op = *static_cast<UObject* const*>(link);
    int32_t input;
    memcpy(&input, static_cast<uint8_t const*>(link) + 8, sizeof input);
    uint64_t hash = 0;
    if (op) {
        ObjInfo& info = Info(op);
        NameObj(op, info);
        hash = info.pathHash;
    }
    g_cur.queueHash = SplitMix64(g_cur.queueHash ^ SplitMix64(hash ^ (uint64_t(static_cast<uint32_t>(input)) << 32) ^ Bits(delay)));
}

bool DropOwnPreload(UObject* op, uintptr_t returnAddress) {
    if (!g_exe.base || returnAddress != g_exe.base + kPreloadQueueReturnRva || !op || !lockstep::Driven()) return false;
    ObjInfo& info = Info(op);
    if (!(info.flags & kLevelKismet)) return false;
    if (g_ctx == Ctx::SubPass && !g_subBound) return false;
    if (g_ctx != Ctx::None ? (g_frames.empty() || g_frames.back().muted) : !InGameWorld(op, info)) return false;
    if (g_ctx != Ctx::None) ReplayHere();
    auto& links = static_cast<USequenceOp*>(op)->InputLinks;
    if (links.Count() > 1 && !lockstep::HostPreloaded(op)) links.GetData()[1].bHasImpulse = 0;
    if (g_x3.preloadsDropped++ < 20)
        Log("rec: our matinee's preload queue of %s dropped (%s): the host's comes at its place", kismet::PathOf(op).c_str(),
            g_ctx == Ctx::None ? "outside a pass" : "in a driven unit");
    return true;
}

uint32_t QueueOpHook(UObject* sequence, UObject* op, uint32_t pushTop) {
    loaderguard::Frame frame;
    uintptr_t returnAddress = reinterpret_cast<uintptr_t>(__builtin_return_address(0));
    if (DropOwnPreload(op, returnAddress)) return 0;
    OnQueue(sequence, op, pushTop != 0, returnAddress);
    return g_queueOp(sequence, op, pushTop);
}

}

bool QueueOp(UObject* sequence, UObject* op, bool pushTop) {
    if (!sequence || !op || !sequence->IsA(USequence::StaticClass())) return false;
    reinterpret_cast<QueueOpFn>((*reinterpret_cast<void***>(sequence))[kQueueOpSlot])(sequence, op, pushTop ? 1 : 0);
    return true;
}

namespace {

uint32_t QueueDelayedHook(UObject* sequence, UObject* activator, void const* link, float delay) {
    loaderguard::Frame frame;
    OnQueueDelayed(link, delay);
    return g_queueDelayed(sequence, activator, link, delay);
}

bool WriteSlots(void** vtable, void* queueOp, void* queueDelayed) {
    DWORD old;
    void** first = vtable + kQueueOpSlot;
    if (!VirtualProtect(first, 2 * sizeof(void*), PAGE_READWRITE, &old)) return false;
    vtable[kQueueOpSlot] = queueOp;
    vtable[kQueueDelayedSlot] = queueDelayed;
    VirtualProtect(first, 2 * sizeof(void*), old, &old);
    return true;
}

bool PatchQueueSlots() {
    if (!g_queueVtables.empty()) return true;
    if (!loaderguard::Available())
        return Log("rec: WARNING the loader has no MECoopLoaderEnter/Leave (older loader): queue calls aren't counted (places' q stays 0)"), false;
    struct Expected {
        UClass* cls;
        uintptr_t vtableRva;
    } const expected[] = {{USequence::StaticClass(), 0x10f76b0},
                          {UPrefabSequence::StaticClass(), 0x10f7bd0},
                          {UPrefabSequenceContainer::StaticClass(), 0x10f80f0},
                          {USequenceReference::StaticClass(), 0x1105de8}};
    std::vector<void**> vtables;
    for (Expected const& e : expected) {
        UObject* cdo = e.cls ? e.cls->ClassDefaultObject : nullptr;
        void** vtable = cdo ? *reinterpret_cast<void***>(cdo) : nullptr;
        if (!vtable || reinterpret_cast<uintptr_t>(vtable) != g_exe.base + e.vtableRva ||
            reinterpret_cast<uintptr_t>(vtable[kQueueOpSlot]) != g_exe.base + kQueueSequenceOpRva ||
            reinterpret_cast<uintptr_t>(vtable[kQueueDelayedSlot]) != g_exe.base + kQueueDelayedRva)
            return Log("rec: WARNING %s's vtable or its queue slots aren't the expected ones (another build?): queue calls aren't counted",
                       ClassName(e.cls).c_str()),
                   false;
        vtables.push_back(vtable);
    }
    g_queueOp = reinterpret_cast<QueueOpFn>(g_exe.base + kQueueSequenceOpRva);
    g_queueDelayed = reinterpret_cast<QueueDelayedFn>(g_exe.base + kQueueDelayedRva);
    for (void** vtable : vtables)
        if (WriteSlots(vtable, reinterpret_cast<void*>(&QueueOpHook), reinterpret_cast<void*>(&QueueDelayedHook))) g_queueVtables.push_back(vtable);
    Log("rec: queue calls observed (vtable +0x488/+0x490 of Sequence, PrefabSequence, PrefabSequenceContainer, SequenceReference: %zu of 4)",
        g_queueVtables.size());
    return g_queueVtables.size() == vtables.size();
}

void UnpatchQueueSlots() {
    for (void** vtable : g_queueVtables)
        if (vtable[kQueueOpSlot] == reinterpret_cast<void*>(&QueueOpHook))
            WriteSlots(vtable, reinterpret_cast<void*>(g_queueOp), reinterpret_cast<void*>(g_queueDelayed));
    g_queueVtables.clear();
}

struct StateHash {
    uint64_t hash = 0;
    unsigned ops = 0, active = 0, delayed = 0, queued = 0, variables = 0;
};

uint64_t PathHashOf(UObject* o) {
    if (!o) return 0;
    ObjInfo& i = Info(o);
    NameObj(o, i);
    return i.pathHash;
}

StateHash HashKismetState() {
    StateHash s;
    kismet::ForEachLoadedObject([&](USequenceObject* o) {
        ObjInfo& info = Info(o);
        if (!(info.flags & kLevelKismet) || !(info.flags & (kOp | kVariable))) return true;
        NameObj(o, info);
        std::string b;
        if (info.flags & kVariable) {
            ++s.variables;
            R::AppendValue(b, ReadVariable(o, Naming::Local));
        } else {
            auto* op = static_cast<USequenceOp*>(o);
            ++s.ops;
            if (op->bActive) ++s.active;
            R::AppendU32(b, static_cast<uint32_t>(op->ActivateCount));
            R::AppendU8(b, op->bActive ? 1 : 0);
            R::AppendU32(b, InputMask(op));
            R::OutputBits outputs = OutputMask(op);
            R::AppendU64(b, outputs.lo), R::AppendU64(b, outputs.hi);
            for (unsigned k = 0; k < op->InputLinks.Count(); ++k) R::AppendU32(b, static_cast<uint32_t>(op->InputLinks.GetData()[k].QueuedActivations));
            if (info.flags & kEvent) {
                auto* e = static_cast<USequenceEvent*>(o);
                R::AppendU32(b, Bits(e->ActivationTime));
                R::AppendU32(b, static_cast<uint32_t>(e->TriggerCount));
            }
            if (info.flags & kDelay) R::AppendU32(b, Bits(static_cast<USeqAct_Delay*>(o)->RemainingTime));
            if (info.step == StepKind::Matinee) R::AppendU32(b, Bits(matinee::ControlPosition(o, static_cast<USeqAct_Interp*>(o)->Position)));
            if (info.flags & kSequence) {
                auto* seq = static_cast<USequence*>(o);
                for (unsigned k = 0; k < seq->ActiveSequenceOps.Count(); ++k) R::AppendU64(b, PathHashOf(seq->ActiveSequenceOps.GetData()[k]));
                for (unsigned k = 0; k < seq->DelayedActivatedOps.Count(); ++k) {
                    FActivateOp const& d = seq->DelayedActivatedOps.GetData()[k];
                    R::AppendU64(b, PathHashOf(d.Op));
                    R::AppendU32(b, static_cast<uint32_t>(d.InputIdx));
                    R::AppendU32(b, Bits(d.RemainingDelay));
                    ++s.delayed;
                }
                for (unsigned k = 0; k < seq->QueuedActivations.Count(); ++k) {
                    FQueuedActivationInfo const& q = seq->QueuedActivations.GetData()[k];
                    R::AppendU64(b, PathHashOf(q.ActivatedEvent));
                    R::AppendU32(b, q.ActivateIndices.Count());
                    for (unsigned x = 0; x < q.ActivateIndices.Count(); ++x) R::AppendU32(b, static_cast<uint32_t>(q.ActivateIndices.GetData()[x]));
                    R::AppendU8(b, q.bPushTop ? 1 : 0);
                    ++s.queued;
                }
            }
        }
        s.hash += SplitMix64(R::PathHash(b) ^ info.pathHash);
        return true;
    });
    return s;
}

std::string TopList(std::unordered_map<uintptr_t, unsigned> const& counts, size_t top) {
    std::vector<std::pair<uintptr_t, unsigned>> v(counts.begin(), counts.end());
    std::sort(v.begin(), v.end(), [](auto const& a, auto const& b) { return a.second > b.second; });
    std::string text;
    for (size_t k = 0; k < v.size() && k < top; ++k)
        text += Fmt("%s0x%llx %u", text.empty() ? "" : ", ", static_cast<unsigned long long>(v[k].first), v[k].second);
    return text.empty() ? "none" : text;
}

void LogSummaries() {
    Log("rec X1: %u outermost updates: game root from the world tick %u / other callers %u, another world's root %u, sub-passes %u (%u empty), "
        "other %u; caller unknown %u",
        g_x1.depth0, g_x1.passes, g_x1.rootOther, g_x1.gui, g_x1.subPasses, g_x1.emptySubPasses, g_x1.other, g_x1.unknown);
    if (g_w.pass)
        Log("rec X1: delta sum %.6f s against GameTimeSeconds %.6f s since pass 1 (%u passes whose GameTimeSeconds wasn't the previous plus the delta)",
            g_w.deltaSum, static_cast<double>(g_w.lastGameTime - g_w.gameTimeBefore), g_w.gameTimeMismatches);
    Log("rec X10: %u effect sequence updates inside passes (first: %s)", g_x10.updates, g_x10.first.empty() ? "none" : g_x10.first.c_str());
    Log("rec X6: %u Kismet attaches (%u before their level was visible), %u shows, %u detaches", g_x6Counts.attaches, g_x6Counts.splitFrames,
        g_x6Counts.shows, g_x6Counts.detaches);
    Log("rec X18: %u garbage collections; by caller: %s", g_x18.collections, TopList(g_x18.callers, 8).c_str());
    std::vector<std::pair<uintptr_t, unsigned>> callers(g_x1.subCallers.begin(), g_x1.subCallers.end());
    std::sort(callers.begin(), callers.end(), [](auto const& a, auto const& b) { return a.second > b.second; });
    for (size_t k = 0; k < callers.size() && k < 5; ++k)
        Log("rec X1:   sub-pass caller 0x%llx (function 0x%llx): %u", static_cast<unsigned long long>(callers[k].first),
            static_cast<unsigned long long>(callers[k].first ? FunctionRva(g_exe.base + callers[k].first) : 0), callers[k].second);
    if (g_recording || g_x3.plotPass || g_x3.plotGap) {
        Log("rec X3: outside passes: activations %u, updates %u, ends %u, queue calls %u (an event's own %u, in sub-passes %u, other %u), in-pass "
            "items outside op calls %u, late variable writes %u, conversation starts %u",
            g_x3.activations, g_x3.updates, g_x3.ends, g_x3.queueEventOwn + g_x3.queueSub + g_x3.queueOther, g_x3.queueEventOwn, g_x3.queueSub,
            g_x3.queueOther, g_x3.itemsOutsideCalls, g_x3.late, g_x1.convOutside);
        Log("rec X3: plot writes: in passes %u (Kismet's own %u, published variables %u, step-called %u), gaps %u, in loads %u, not let through %u; "
            "callers: %s",
            g_x3.plotPass, g_x3.plotKismet, g_x3.plotVariable, g_x3.plotStep, g_x3.plotGap, g_x3.plotLoad, g_x3.plotNotGone,
            TopList(g_x3.plotCallers, 8).c_str());
        std::vector<std::pair<ClassKey, X3::Step>> steps(g_x3.steps.begin(), g_x3.steps.end());
        std::sort(steps.begin(), steps.end(), [](auto const& a, auto const& b) { return a.second.ends > b.second.ends; });
        std::string text;
        for (size_t k = 0; k < steps.size() && k < 12; ++k)
            text += Fmt("%s%s %u (timed ends %u, running %u)", text.empty() ? "" : ", ", KeyName(steps[k].first).c_str(), steps[k].second.ends,
                        steps[k].second.timedEnds, steps[k].second.running);
        Log("rec X3: timed-step ends by class: %s", text.empty() ? "none" : text.c_str());
        std::sort(steps.begin(), steps.end(), [](auto const& a, auto const& b) { return a.second.instantEnds > b.second.instantEnds; });
        text.clear();
        for (size_t k = 0; k < steps.size() && k < 12 && steps[k].second.instantEnds; ++k)
            text += Fmt("%s%s %u", text.empty() ? "" : ", ", KeyName(steps[k].first).c_str(), steps[k].second.instantEnds);
        Log("rec X3: steps that ask the world (the end record's table), ends by class: %s", text.empty() ? "none" : text.c_str());
        text.clear();
        for (auto const& [cls, st] : steps)
            if (st.seedMoves[0] || st.seedMoves[1] || st.seedMoves[2])
                text += Fmt("%s%s %u/%u/%u (own %u)", text.empty() ? "" : ", ", KeyName(cls).c_str(), st.seedMoves[0], st.seedMoves[1], st.seedMoves[2],
                            st.seedOwn);
        Log("rec X3: seed moves by class (Activated/Update/DeActivated; on B, starts with no host value): %s", text.empty() ? "none" : text.c_str());
    }
    if (g_clear.recorded || g_clear.outside || g_clear.answered || g_clear.own || g_clear.picture || g_clear.atReturn || g_clear.notReplaying ||
        g_clear.resets)
        Log("rec X3: the player's clears: recorded %u, outside a recorded frame %u; the host's answers taken %u (at a matinee update's return %u), "
            "ours without one %u, a picture's %u, ours outside a replayed unit %u; the host's input resets between passes recorded %u",
            g_clear.recorded, g_clear.outside, g_clear.answered, g_clear.atReturn, g_clear.own, g_clear.picture, g_clear.notReplaying, g_clear.resets);
    if (g_aiDraws) Log("rec X3: the AI's draws in op calls (each game's own, AiDraw): %u", g_aiDraws);
    if (g_trackDraws.inUnit || g_trackDraws.outside)
        Log("rec X3: draws in split matinees' track work (the picture's, each game's own, ADR 0107): %u in a pass or sub-pass, %u outside any",
            g_trackDraws.inUnit, g_trackDraws.outside);
    if (g_loadDraws.inCall || g_loadDraws.outside) {
        std::string sites;
        for (auto const& [site, n] : g_loadDraws.sites) sites += Fmt("%s0x%x %u", sites.empty() ? "" : ", ", site, n);
        Log("rec X3: draws inside the object loader (each game's own, LoadDraw): %u in a level op's call, %u outside one; by site: %s",
            g_loadDraws.inCall, g_loadDraws.outside, sites.c_str());
    }
    if (g_startCheck.recorded || g_startCheck.outside || g_startCheck.answered || g_startCheck.own)
        Log("rec X3: the conversation starts' player checks: recorded %u (refused %u), outside a recorded frame %u; the host's answers taken %u, "
            "ours without one %u", g_startCheck.recorded, g_startCheck.refused, g_startCheck.outside, g_startCheck.answered, g_startCheck.own);
    LogX12();
}

char const* SlotText(R::Slot s);

void LogInputs() {
    if (!g_tot.inputs) return;
    unsigned const* k = g_in.kinds;
    Log("rec: in-pass inputs by kind: events %u, plot writes %u, timed ends %u, running %u, draws %u (rand %u, random int %u, random float %u, "
        "seed %u, find-by-tag %u, conversation tests %u), preloads %u, squads %u, collisions %u, hits %u, placeable changes %u, matinee restarts %u, streaming triggers %u; in sub-passes %u",
        k[kInEvent], k[kInPlot], k[kInTimedEnd], k[kInRunning],
        k[kInRand] + k[kInRandomInt] + k[kInRandomFloat] + k[kInSeed] + k[kInFindByTag] + k[kInConvTest], k[kInRand], k[kInRandomInt],
        k[kInRandomFloat], k[kInSeed], k[kInFindByTag], k[kInConvTest], k[kInPreload], k[kInSquad], k[kInCollision], k[kInHit], k[kInPlaceableSet], k[kInMatinee], k[kInTrigger], g_in.subPass);
    std::vector<std::pair<std::tuple<ClassKey, uint8_t, uint8_t>, unsigned>> by(g_in.by.begin(), g_in.by.end());
    std::sort(by.begin(), by.end(), [](auto const& a, auto const& b) { return a.second > b.second; });
    std::string text;
    for (size_t i = 0; i < by.size() && i < 12; ++i) {
        auto const& [cls, slot, kind] = by[i].first;
        text += Fmt("%s%s %s %s %u", text.empty() ? "" : ", ", KeyName(cls).c_str(), SlotText(static_cast<R::Slot>(slot)), kInNames[kind], by[i].second);
    }
    Log("rec: in-pass inputs by the step they are placed in (class, slot, kind; the top 12): %s", text.c_str());
    std::vector<std::pair<uintptr_t, unsigned>> sites(g_in.randSites.begin(), g_in.randSites.end());
    std::sort(sites.begin(), sites.end(), [](auto const& a, auto const& b) { return a.second > b.second; });
    text.clear();
    for (size_t i = 0; i < sites.size() && i < 8; ++i)
        text += Fmt("%s0x%llx (function 0x%llx) %u", text.empty() ? "" : ", ", static_cast<unsigned long long>(sites[i].first),
                    static_cast<unsigned long long>(FunctionRva(g_exe.base + sites[i].first)), sites[i].second);
    Log("rec: rand() draws by call site (the top 8): %s", text.empty() ? "none" : text.c_str());
}

void LogSent();

void LogStatus() {
    Log("rec: world %u (%s), pass %u, recording %s (mode %s, role %u); records %u, gap items %u, in-pass inputs %u, trace items %u, dictionary ops "
        "%zu actors %zu levels %zu keys %zu",
        g_w.number, g_w.fromStart ? "from its start" : "not from its start", g_w.pass, g_recording ? "on" : "off",
        g_mode == Mode::On ? "on" : g_mode == Mode::Off ? "off" : "auto", g_role, g_tot.records, g_tot.gapItems, g_tot.inputs, g_tot.trace,
        g_w.dict.ops.size(), g_w.dict.actors.size(), g_w.dict.levels.size(), g_w.dict.keys.size());
    std::string unread;
    for (auto const& [cls, n] : g_unreadClasses) unread += Fmt("%s%s %u", unread.empty() ? "" : ", ", KeyName(cls).c_str(), n);
    Log("rec: unnamed actors %u, variables not read %u (%s), made by Kismet: %u copies and %u spawns keyed (%u outside a level op's call), copies "
        "without a key %u, path hash collisions %u, records truncated %u, ring %zu records (%zu items)",
        g_tot.unnamed, g_tot.unread, unread.empty() ? "none" : unread.c_str(), g_tot.copies, g_tot.spawns, g_tot.madeUnplaced, g_tot.copiesUnkeyed,
        g_tot.collisions, g_tot.truncated, g_ring.size(), g_ringItems);
    LogInputs();
    LogSent();
}

std::string OpText(uint32_t world, R::OpRef ref) {
    if (!ref) return "none";
    if (world == g_w.number && ref <= g_w.opPaths.size()) return g_w.opPaths[ref - 1];
    return Fmt("op#%u", ref);
}

std::string LevelText(uint32_t world, R::LevelRef ref) {
    if (world == g_w.number && ref && ref <= g_w.dict.levels.size()) return g_w.dict.levels[ref - 1].package;
    return Fmt("level#%u", ref);
}

std::string ObjText(uint32_t world, R::ObjectName const& o) {
    switch (o.kind) {
        case R::ObjectKind::Synced: return Fmt("id %u", o.ref);
        case R::ObjectKind::Actor:
            if (world == g_w.number && o.ref && o.ref <= g_w.actorPaths.size()) return g_w.actorPaths[o.ref - 1];
            return Fmt("actor#%u", o.ref);
        case R::ObjectKind::Object: return Fmt("object %016llx", static_cast<unsigned long long>(o.pathHash));
        case R::ObjectKind::Unnamed: return Fmt("unnamed %016llx", static_cast<unsigned long long>(o.pathHash));
        case R::ObjectKind::Member:
            if (world == g_w.number && o.ref && o.ref <= g_w.dict.members.size())
                return "member " + g_w.dict.members[o.ref - 1].chain + " of " + ObjText(world, g_w.dict.members[o.ref - 1].holder);
            return Fmt("member %016llx", static_cast<unsigned long long>(o.pathHash));
        case R::ObjectKind::Player: return "the player's controller";
        default: return "None";
    }
}

std::string OutputsText(bool all, std::vector<int32_t> const& outputs) {
    if (all) return "all";
    std::string text;
    for (int32_t o : outputs) text += (text.empty() ? "" : ",") + std::to_string(o);
    return text.empty() ? "none" : text;
}

std::string ValueText(uint32_t world, R::Value const& v) {
    switch (v.kind) {
        case R::ValueKind::Bool: return v.bits ? "true" : "false";
        case R::ValueKind::Int: return std::to_string(static_cast<int32_t>(v.bits));
        case R::ValueKind::Float: return Fmt("%g", static_cast<double>(FloatOf(v.bits)));
        case R::ValueKind::StrRef: return Fmt("strref %u", v.bits);
        case R::ValueKind::String: return "\"" + v.text + "\"";
        case R::ValueKind::Name: return v.text + (v.number ? Fmt("#%d", v.number) : "");
        case R::ValueKind::Vector:
            return Fmt("(%g, %g, %g)", static_cast<double>(FloatOf(v.vec[0])), static_cast<double>(FloatOf(v.vec[1])),
                       static_cast<double>(FloatOf(v.vec[2])));
        case R::ValueKind::VectorList: {
            std::string text;
            for (size_t i = 0; i + 2 < v.vecs.size(); i += 3)
                text += Fmt("%s(%g, %g, %g)", text.empty() ? "" : ", ", static_cast<double>(FloatOf(v.vecs[i])),
                            static_cast<double>(FloatOf(v.vecs[i + 1])), static_cast<double>(FloatOf(v.vecs[i + 2])));
            return "[" + text + "]";
        }
        case R::ValueKind::Unread: return "unread " + (v.objects.empty() ? std::string("?") : ObjText(world, v.objects.front()));
        default: {
            std::string text;
            for (R::ObjectName const& o : v.objects) text += (text.empty() ? "" : ", ") + ObjText(world, o);
            return v.kind == R::ValueKind::ObjectList ? "[" + text + "]" : text.empty() ? "None" : text;
        }
    }
}

std::string VarsText(uint32_t world, std::vector<R::VarValue> const& vars) {
    std::string text;
    for (R::VarValue const& v : vars) text += " " + OpText(world, v.variable) + "=" + ValueText(world, v.value);
    return text;
}

char const* SlotText(R::Slot s) {
    switch (s) {
        case R::Slot::Activated: return "Activated";
        case R::Slot::Update: return "Update";
        case R::Slot::DeActivated: return "DeActivated";
        default: return "Script";
    }
}

std::string PlaceText(uint32_t world, R::Place const& p) {
    return Fmt("[%s %s j%u q%u]", OpText(world, p.op).c_str(), SlotText(p.slot), p.call, p.queueCalls);
}

std::string ExactText(R::Exact const& e) {
    return Fmt(" (%st%u)", e.after ? "after, " : "", e.items);
}

char const* PlotKindText(R::PlotKind k) {
    return k == R::PlotKind::Bool ? "bool" : k == R::PlotKind::Int ? "int" : "float";
}

char const* WriterText(R::Writer w) {
    switch (w) {
        case R::Writer::Gap: return "gap";
        case R::Writer::KismetPlotOp: return "Kismet plot op";
        case R::Writer::PlotVariable: return "published variable";
        case R::Writer::OpCall: return "step-called";
        case R::Writer::Load: return "load";
        default: return "unknown";
    }
}

std::string EventText(uint32_t world, R::Event const& e) {
    return Fmt("Event %s outputs %s pushTop %d queues %d originator %s instigator %s", OpText(world, e.event).c_str(),
               OutputsText(e.allOutputs, e.outputs).c_str(), e.pushTop ? 1 : 0, e.queues ? 1 : 0, ObjText(world, e.originator).c_str(),
               ObjText(world, e.instigator).c_str()) +
           VarsText(world, e.vars);
}

std::string PlotText(R::Plot const& p) {
    return Fmt("Plot %s %d = 0x%x (%s, caller 0x%x in 0x%x)", PlotKindText(p.kind), p.index, p.raw, WriterText(p.writer), p.callerRva, p.callerFunctionRva);
}

std::string TraceText(uint32_t world, R::TraceItem const& t) {
    return std::visit(
        Overload{[&](R::Activation const& a) { return Fmt("A %s inputs 0x%x vars %08x outputs %s", OpText(world, a.op).c_str(), a.inputs, a.varHash, R::HexOf(a.outputs).c_str()); },
                 [&](R::UpdateInput const& b) { return Fmt("B %s inputs 0x%x", OpText(world, b.op).c_str(), b.inputs); },
                 [&](R::End const& c) { return Fmt("C %s outputs %s vars %08x", OpText(world, c.op).c_str(), R::HexOf(c.outputs).c_str(), c.varHash); },
                 [&](R::Fired const& d) {
                     return Fmt("D %s outputs %s %s%s queues %d instigator %s originator %s", OpText(world, d.event).c_str(),
                                OutputsText(d.allOutputs, d.outputs).c_str(),
                                d.kind == R::EventKind::World ? "world" : d.kind == R::EventKind::Replay ? "replay" : "internal",
                                d.fromQueued ? " fromQueued" : "", d.queues ? 1 : 0, ObjText(world, d.instigator).c_str(), ObjText(world, d.originator).c_str());
                 },
                 [&](R::PlotWritten const& e) { return Fmt("E %s %d = 0x%x", PlotKindText(e.kind), e.index, e.raw); },
                 [&](R::Request const& f) { return Fmt("F %s requested 0x%x", LevelText(world, f.level).c_str(), f.requested); },
                 [&](R::Conversation const& g) {
                     return Fmt("G %s %s owner %s target %s %s", g.node ? "node" : "start", g.node ? OpText(world, g.node).c_str() : ObjText(world, g.conversation).c_str(),
                                ObjText(world, g.owner).c_str(), ObjText(world, g.target).c_str(), g.activated ? "activated" : "not activated");
                 },
                 [&](R::Made const& h) { return Fmt("H key %u %s", h.key, ObjText(world, h.made).c_str()); },
                 [&](R::Retouched const& r) { return Fmt("I retouched %s, state %d", ObjText(world, r.trigger).c_str(), r.state); }},
        t);
}

std::string DrawText(uint32_t world, R::Draw const& d) {
    static char const* const kSources[] = {"rand", "RandomInt", "RandomFloat", "seed", "FindByTag", "ConvTest", "PlayerClear", "StartCheck", "Seat", "HackOwner", "TimerClock", "FactoryTry", "LootOwner", "TutorialGate"};
    static_assert(std::size(kSources) == static_cast<size_t>(R::DrawSource::TutorialGate) + 1);
    if (d.source == R::DrawSource::FindByTag)
        return Fmt("Draw FindByTag %s n %u answer ", d.variable ? OpText(world, d.variable).c_str() : "-", d.n) + ValueText(world, d.answer);
    if (d.source == R::DrawSource::Seat)
        return Fmt("Draw Seat %s n %u result %u bForceExit %u player 2 drives %u DriverLeave failed %u placements 0x%x car ", d.siteRva == 1 ? "enter" : "exit",
                   d.n, d.value & 1u, (d.value >> 1) & 1u, (d.value >> 2) & 1u, (d.value >> 3) & 1u, (d.value >> 8) & 0xffu) +
               ValueText(world, d.answer);
    if (d.source == R::DrawSource::LootOwner)
        return Fmt("Draw LootOwner n %u owner %u interaction %u object ", d.n, R::LootOwnerOf(d.value), R::LootOwnerInteraction(d.value)) + ValueText(world, d.answer);
    if (d.source == R::DrawSource::TimerClock) {
        float cur = 0, end = 0, next = 0;
        memcpy(&cur, &d.answer.vec[0], 4), memcpy(&end, &d.answer.vec[1], 4), memcpy(&next, &d.answer.vec[2], 4);
        return Fmt("Draw TimerClock n %u flags 0x%x time %.9g end %.9g next interval %.9g", d.n, d.value, cur, end, next);
    }
    return Fmt("Draw %s site 0x%x %s n %u value 0x%x", kSources[static_cast<int>(d.source)], d.siteRva, d.variable ? OpText(world, d.variable).c_str() : "-", d.n,
               d.value);
}

std::string SquadItemText(uint32_t world, R::Squad const& q) {
    static char const* const kForms[] = {"None", "placed", "the player's", "hacked from", "made at run time", "owned by its pawn"};
    static_assert(std::size(kForms) == static_cast<size_t>(R::SquadForm::Owned) + 1);
    std::string t = Fmt("Squad %s: %s", ObjText(world, q.pawn).c_str(), kForms[static_cast<int>(q.form)]);
    if (q.form != R::SquadForm::None && q.form != R::SquadForm::Player) t += " " + ObjText(world, q.squad);
    if (q.form != R::SquadForm::None && !q.member) t += ", not in its member list";
    return t;
}

std::string MatineeItemText(uint32_t world, R::Matinee const& m) {
    return Fmt("Matinee %s at %.6f (0x%08x) flags 0x%x", OpText(world, m.op).c_str(), FloatOf(m.positionBits), m.positionBits, m.flags);
}

std::string CollisionItemText(uint32_t world, R::Collision const& c) {
    return Fmt("Collision %s: %d/%d/%d/%d", ObjText(world, c.pawn).c_str(), (c.bits & 1) ? 1 : 0, (c.bits & 2) ? 1 : 0, (c.bits & 4) ? 1 : 0,
               (c.bits & 8) ? 1 : 0);
}

std::string InputText(uint32_t world, R::Input const& in) {
    return std::visit(Overload{[&](R::Event const& e) { return EventText(world, e) + ExactText(e.exact); },
                               [&](R::Plot const& p) { return PlotText(p) + ExactText(p.exact); },
                               [&](R::TimedEnd const& t) {
                                   return Fmt("TimedEnd %s outputs %s", OpText(world, t.op).c_str(), R::HexOf(t.outputs).c_str()) +
                                          VarsText(world, t.vars);
                               },
                               [&](R::Running const& r) { return Fmt("Running %s outputs %s", OpText(world, r.op).c_str(), R::HexOf(r.outputs).c_str()) + VarsText(world, r.vars); },
                               [&](R::Draw const& d) { return DrawText(world, d); },
                               [&](R::Preload const& q) { return Fmt("Preload %s into %s", OpText(world, q.op).c_str(), OpText(world, q.sequence).c_str()) + ExactText(q.exact); },
                               [&](R::Squad const& q) { return SquadItemText(world, q) + ExactText(q.exact); },
                               [&](R::Collision const& c) { return CollisionItemText(world, c) + ExactText(c.exact); },
                               [&](R::Hit const& h) {
                                   return Fmt("Hit %s n %u: %.1f (health %.0f shield %.0f force %.0f before%s)", ObjText(world, h.target).c_str(), h.n,
                                              h.amount, h.health, h.shield, h.force, h.killed ? ", killed" : "");
                               },
                               [&](R::PlaceableSet const& c) {
                                   return Fmt("PlaceableSet %s %s%s", ObjText(world, c.placeable).c_str(), c.taken ? "taken" : "refused",
                                              c.completed ? ", completed in its call" : "");
                               },
                               [&](R::Matinee const& m) { return MatineeItemText(world, m) + ExactText(m.exact); },
                               [&](R::Trigger const& t) { return Fmt("Trigger %s state %d", ObjText(world, t.trigger).c_str(), t.state) + ExactText(t.exact); }},
                      in);
}

void DumpRecord(FILE* f, Entry const& entry) {
    R::Record const& r = entry.record;
    R::PassHeader const& h = r.header;
    uint32_t w = r.kismetWorld;
    fprintf(f, "pass %u world %u (D30 %u) delta %.6f (0x%08x) flags 0x%02x", h.pass, w, r.d30World, static_cast<double>(FloatOf(h.deltaBits)),
            h.deltaBits, h.flags);
    if (h.flags & R::kHasTimeSeconds) fprintf(f, " time %.6f", static_cast<double>(FloatOf(h.timeSecondsBits)));
    if (h.flags & R::kHasGameTime) fprintf(f, " game %.6f", static_cast<double>(FloatOf(h.gameTimeBits)));
    fprintf(f, " gap %u queue %016llx; %.1f us, recorder %llu ticks, est. %u B%s%s%s%s\n", h.gapCount, static_cast<unsigned long long>(r.queueHash),
            entry.notes.passUs, static_cast<unsigned long long>(entry.notes.recTicks), entry.notes.bytes, entry.notes.notFromStart ? ", not from the world's start" : "",
            entry.notes.hooksLate ? ", a sequence ran unhooked" : "", entry.notes.truncated ? ", truncated" : "", entry.notes.overflow ? ", frames overflowed" : "");
    for (size_t k = 0; k < r.gap.size(); ++k) {
        std::string text = std::visit(
            Overload{[&](R::Event const& e) { return EventText(w, e); }, [&](R::Plot const& p) { return PlotText(p); },
                     [&](R::Levels const& l) {
                         std::string t = "Levels";
                         for (R::LevelState const& s : l.changed) t += Fmt(" %s 0x%x g%u", LevelText(w, s.level).c_str(), s.flags, s.generation);
                         return t;
                     },
                     [&](R::Trigger const& t) { return Fmt("Trigger %s state %d", ObjText(w, t.trigger).c_str(), t.state); },
                     [&](R::Nested const& n) {
                         std::string t = "Nested";
                         for (R::OpRef s : n.sequences) t += " " + OpText(w, s);
                         return t;
                     },
                     [&](R::Clock const& c) {
                         return Fmt("Clock has %u time %.6f dilation %.6f", c.has, static_cast<double>(FloatOf(c.timeSecondsBits)),
                                    static_cast<double>(FloatOf(c.timeDilationBits)));
                     },
                     [&](R::SubPass const& s) {
                         std::string t = Fmt("SubPass %s caller 0x%x delta 0x%08x", OpText(w, s.sequence).c_str(), s.callerRva, s.deltaBits);
                         for (R::Placed const& p : s.inputs) t += "\n      in " + PlaceText(w, p.place) + " " + InputText(w, p.input);
                         for (R::TraceItem const& tr : s.trace) t += "\n      trace " + TraceText(w, tr);
                         return t;
                     },
                     [&](R::Expect const& e) { return "Expect " + TraceText(w, e.item); },
                     [&](R::Skip const& k) { return Fmt("Skip %s", k.on ? "on" : "off"); },
                     [&](R::Transition const& t) {
                         return Fmt("Transition %u(%d) of %016llx at entry %d -> %u, state 0x%x", static_cast<unsigned>(t.kind), t.arg,
                                    static_cast<unsigned long long>(t.conversation), t.entry, t.result, t.state);
                     },
                     [&](R::Preload const& q) { return Fmt("Preload %s into %s", OpText(w, q.op).c_str(), OpText(w, q.sequence).c_str()); },
                     [&](R::Matinee const& m) { return MatineeItemText(w, m); },
                     [&](R::Draw const& d) { return DrawText(w, d); }, [&](R::Squad const& q) { return SquadItemText(w, q); },
                     [&](R::Collision const& c) { return CollisionItemText(w, c); },
                     [&](R::UiClose const& u) { return Fmt("UiClose %s command %u context %d op %u", R::UiCloseName(u.kind), u.command, u.context, u.op); },
                     [&](R::Collect const& c) {
                         std::string names;
                         for (R::PurgedLevel const& p : c.purged) names += " " + LevelText(w, p.level);
                         return Fmt("Collect full purge %d, caller rva 0x%x, %u collections, %zu levels pending unload%s", c.fullPurge ? 1 : 0, c.callerRva,
                                    c.collections, c.purged.size(), names.c_str());
                     },
                     [&](R::UnitRuns const& u) {
                         if (u.unit == R::HeldUnit::Menu) return Fmt("UnitRuns the followed menu of opener %u after pass %u", u.opener, u.pass);
                         return Fmt("UnitRuns %s of pass %u", u.unit == R::HeldUnit::Box ? "a box" : "the squad screen", u.pass);
                     },
                     [&](R::ScreenCommand const& m) {
                         if (m.screen == R::Screen::CharacterRecord) {
                             std::string args;
                             for (std::string const& a : m.arguments) args += " \"" + a + "\"";
                             return Fmt("ScreenCommand the followed character screen's %s(%u) with%s on mode %u, opener %u, panels after 0x%x%s, member %u %s, talent %d, "
                                        "locks %u (0x%x)",
                                        R::MenuCallName(m.call), m.command, args.empty() ? " no arguments" : args.c_str(), m.mode, m.opener, m.panels,
                                        m.ends ? ", ends the follow" : "", m.member, m.memberTag.empty() ? "-" : m.memberTag.c_str(), m.talent, m.locks,
                                        m.lockBits);
                         }
                         if (m.screen == R::Screen::PartySelect) {
                             std::string args;
                             for (std::string const& a : m.arguments) args += " \"" + a + "\"";
                             return Fmt("ScreenCommand the squad screen's command %u with%s", m.command, args.empty() ? " no arguments" : args.c_str());
                         }
                         if (!m.command) return Fmt("ScreenCommand level change %u to level %u", m.commits, m.level);
                         return Fmt("ScreenCommand %u at level %u after %u level changes: did 0x%x, selected %s (%d), crosshair %s %.1f %.1f %.1f", m.command,
                                    m.level, m.commits, m.effects, m.selected.empty() ? "none" : m.selected.c_str(), m.index, m.hasCursor ? "at" : "none",
                                    m.cursor[0], m.cursor[1], m.cursor[2]);
                     }},
            r.gap[k]);
        fprintf(f, "  gap %u.%zu %s\n", h.pass, k + 1, text.c_str());
    }
    for (R::Placed const& p : r.inputs) fprintf(f, "  in %s %s\n", PlaceText(w, p.place).c_str(), InputText(w, p.input).c_str());
    for (R::TraceItem const& t : r.trace) fprintf(f, "  trace %s\n", TraceText(w, t).c_str());
}

void Dump(unsigned n) {
    n = std::min<unsigned>(n, static_cast<unsigned>(g_ring.size()));
    if (!n) return Log("rec dump: no records");
    Entry const& first = g_ring[g_ring.size() - n];
    Entry const& last = g_ring.back();
    std::wstring name = L"rec-w" + std::to_wstring(last.record.kismetWorld) + L"-p" + std::to_wstring(first.record.header.pass) + L"-" +
                        std::to_wstring(last.record.header.pass) + L".txt";
    std::wstring path = DataDir(L"dumps") + name;
    FILE* f = _wfopen(path.c_str(), L"wb");
    if (!f) return Log("rec dump: cannot open %s", ToUtf8(path).c_str());
    for (size_t k = g_ring.size() - n; k < g_ring.size(); ++k) DumpRecord(f, g_ring[k]);
    fclose(f);
    Log("rec dump: %u records (passes %u-%u of world %u) -> dumps\\%s", n, first.record.header.pass, last.record.header.pass, last.record.kismetWorld,
        ToUtf8(name).c_str());
}

struct Sent {
    unsigned messages[256] = {}, records = 0;
    uint64_t bytes[256] = {}, total = 0;
    double firstUs = 0, lastUs = 0;
} g_tx;

std::string KindsText(unsigned const (&messages)[256], uint64_t const (&bytes)[256]) {
    std::string text;
    for (proto::Row const& r : proto::kRows)
        if (unsigned n = messages[static_cast<uint8_t>(r.type)])
            text += Fmt("%s%s %u (%.1f KB)", text.empty() ? "" : ", ", r.name, n, static_cast<double>(bytes[static_cast<uint8_t>(r.type)]) / 1024);
    return text.empty() ? "none" : text;
}

void LogSent() {
    if (!g_tx.total) return;
    double seconds = std::max(1e-6, (g_tx.lastUs - g_tx.firstUs) / 1e6);
    unsigned records = std::max(1u, g_tx.records);
    Log("rec out: %u records to the client, %.1f KB, %.1f B per record with its gap messages (%.1f without the stage-1 send stamp), %.2f KB/s; "
        "by kind: %s",
        g_tx.records, static_cast<double>(g_tx.total) / 1024, static_cast<double>(g_tx.total) / records,
        static_cast<double>(g_tx.total) / records - 4, static_cast<double>(g_tx.total) / 1024 / seconds, KindsText(g_tx.messages, g_tx.bytes).c_str());
}

proto::DictionaryDecoder g_rxDict;
constexpr uint32_t kRxLoggedPasses = 16;
constexpr unsigned kRxWarnings = 10;
constexpr int kLagBuckets = 112;

struct RxCounts {
    unsigned records = 0, quiet = 0, gapMessages = 0, items = 0, defined = 0;
    uint64_t bytes = 0;
    double firstUs = 0, lastUs = 0;
    double lagSum = 0;
    int64_t lagMin = INT64_MAX, lagMax = INT64_MIN;
    unsigned lagHist[kLagBuckets] = {};
};
struct Rx {
    bool streaming = false;
    uint8_t world = 0;
    uint32_t lastPass = 0;
    unsigned gapSince = 0;
    uint64_t gapBytesSince = 0;
    size_t dictAtPass = 0;
    unsigned warnings = 0, failures = 0, worlds = 0;
    bool broken = false;
    size_t sizes[R::kDictionaries] = {};
    RxCounts window, inWorld, total;
    unsigned messages[256] = {}, items[256] = {};
    uint64_t bytes[256] = {};
} g_rx;

size_t RxDictionary() {
    return g_rxDict.Size(R::Dict::Level) + g_rxDict.Size(R::Dict::Op) + g_rxDict.Size(R::Dict::Actor) + g_rxDict.Size(R::Dict::Key) + g_rxDict.Size(R::Dict::Member);
}

void RxNoteSizes() {
    for (unsigned d = 0; d < R::kDictionaries; ++d) g_rx.sizes[d] = g_rxDict.Size(static_cast<R::Dict>(d));
}

void RxCount(RxCounts& c, double now, uint64_t bytes) {
    if (!c.firstUs) c.firstUs = now;
    c.lastUs = now;
    c.bytes += bytes;
}

double LagP99Ms(RxCounts const& c) {
    unsigned target = (c.records * 99 + 99) / 100, seen = 0;
    for (int b = 0; b < kLagBuckets; ++b)
        if ((seen += c.lagHist[b]) >= target) return BucketTop(b) / 1000;
    return 0;
}

void LogRxCounts(char const* what, RxCounts const& c) {
    if (!c.records && !c.gapMessages) return;
    double seconds = std::max(1e-6, (c.lastUs - c.firstUs) / 1e6);
    double records = std::max(1u, c.records);
    Log("rec in: %s: %u records (%.1f/s), %u gap messages, %u items, %u entries defined; %.1f B per record (%.1f without the stage-1 stamp), "
        "%.2f KB/s; quiet %.1f %%; lag from the host's pass %.2f ms mean, p99 %.1f, max %.1f, min %.2f",
        what, c.records, c.records / seconds, c.gapMessages, c.items, c.defined, static_cast<double>(c.bytes) / records,
        static_cast<double>(c.bytes) / records - 4, static_cast<double>(c.bytes) / 1024 / seconds, 100.0 * c.quiet / records,
        c.records ? c.lagSum / records / 1000 : 0.0, LagP99Ms(c), c.records ? static_cast<double>(c.lagMax) / 1000 : 0.0,
        c.records ? static_cast<double>(c.lagMin) / 1000 : 0.0);
}

void LogRxWorld() {
    Log("rec in: the host's Kismet world %u: %u records, %u gap messages after its last pass; its dictionaries levels %zu ops %zu actors %zu keys %zu",
        g_rx.world, g_rx.inWorld.records, g_rx.gapSince, g_rx.sizes[0], g_rx.sizes[1], g_rx.sizes[2], g_rx.sizes[3]);
    LogRxCounts("that world", g_rx.inWorld);
}

void LogReceived() {
    if (!g_rx.total.records && !g_rx.total.gapMessages && !g_rx.failures) return;
    LogRxCounts("since the last summary", g_rx.window);
    g_rx.window = {};
    LogRxCounts("in all", g_rx.total);
    Log("rec in: by kind: %s", KindsText(g_rx.messages, g_rx.bytes).c_str());
    std::string items;
    for (proto::ItemRow const& r : proto::kItemRows)
        if (unsigned n = g_rx.items[r.id]) items += Fmt("%s%s %u", items.empty() ? "" : ", ", r.name, n);
    Log("rec in: the records' items by kind: %s", items.empty() ? "none" : items.c_str());
    Log("rec in: %s Kismet world %u: %u records, dictionaries levels %zu ops %zu actors %zu keys %zu; %u worlds, %u messages not decoded",
        g_rx.streaming ? "the host's" : "no stream; the last", g_rx.world, g_rx.inWorld.records, g_rx.sizes[0], g_rx.sizes[1], g_rx.sizes[2],
        g_rx.sizes[3], g_rx.worlds, g_rx.failures);
}

void RxWorld(uint8_t world, char const* what, uint32_t at) {
    if (g_rx.streaming && world == g_rx.world) return;
    if (g_rx.streaming) LogRxWorld();
    g_rx.streaming = true, g_rx.world = world, g_rx.lastPass = 0, g_rx.gapSince = 0, g_rx.gapBytesSince = 0, g_rx.dictAtPass = 0;
    g_rx.warnings = 0, g_rx.broken = false, g_rx.inWorld = {};
    ++g_rx.worlds;
    Log("rec in: the host's Kismet world %u: its records begin with %s %u", world, what, at);
    if (at != 1)
        Log("rec in: WARNING the host's Kismet world %u's records begin at %s %u, not at its start: the dictionaries miss what came before", world,
            what, at);
}

bool RxWarn() {
    return g_rx.warnings++ < kRxWarnings;
}

std::string PathOfHash(uint64_t hash) {
    for (size_t i = 0; i < g_w.dict.ops.size(); ++i)
        if (g_w.dict.ops[i].pathHash == hash) return g_w.opPaths[i];
    for (size_t i = 0; i < g_w.dict.actors.size(); ++i)
        if (g_w.dict.actors[i].pathHash == hash) return g_w.actorPaths[i];
    for (auto const& [o, info] : g_w.objs)
        if (info.named && info.pathHash == hash && !info.path.empty()) return info.path;
    return {};
}

}

bool Install() {
    InitRanges();
    g_frames.reserve(kMaxFrames);
    if (HMODULE crt = GetModuleHandleW(L"ucrtbase.dll")) g_crtRand = reinterpret_cast<CrtRandFn>(GetProcAddress(crt, "rand"));
    g_barkChance = UObject::FindObject<UFunction>(L"Function SFXGame.BioPawn.HandleChatterEvent");
    bool queues = PatchQueueSlots() && g_barkChance && g_crtRand;
    EnsureWorld();
    return queues;
}

void Uninstall() {
    UnpatchQueueSlots();
    g_sink = nullptr;
}

void ClientTick(bool after) {
    if (after) return;
    if (!EngineReady()) return;
    EnsureWorld();
    MECoopModStatus status{};
    status.size = sizeof status;
    net::Status(status);
    g_role = status.role;
    uint8_t d30 = static_cast<uint8_t>(status.world);
    if (g_d30Known && d30 != g_d30)
        Log("rec: D30's world went from %u to %u at pass %u of Kismet world %u", g_d30, d30, g_w.pass, g_w.number);
    g_d30 = d30, g_d30Known = true;
    g_wanted = g_mode == Mode::On || (g_mode == Mode::Auto && g_role == 1);
    if (g_dumpPending) {
        unsigned n = g_dumpPending;
        g_dumpPending = 0;
        Dump(n);
    }
    double now = NowUs();
    if (!g_nextPeriodicUs) g_nextPeriodicUs = now + kPeriodicMs * 1000;
    if (now >= g_nextPeriodicUs) {
        g_nextPeriodicUs = now + kPeriodicMs * 1000;
        if (g_x12.passes) LogSummaries();
        if (g_rx.window.records || g_rx.window.gapMessages) LogRxCounts("the last minute", g_rx.window), g_rx.window = {};
    }
}

void FrameEnd() {
    Cost cost;
    ++g_frameEnds;
    FinalizeGapEvent(true);
    if (FlushHolds() && g_ctx == Ctx::None && !g_w.inLoad) GapPrologue();
    if (g_tickPasses > 1 && g_x1.multiTicks++ < 10)
        Log("rec X1: %u passes of the game root in one world tick (frame end %u)", g_tickPasses, g_frameEnds);
    g_tickPasses = 0;
}

bool g_testLoadCollection = false;

void SetTestLoadCollection(bool on) {
    if (on == g_testLoadCollection) return;
    g_testLoadCollection = on;
    Log("net test: %s", on ? "at our next map load's entry the recorder observes one planted collection (the old world still in GWorld)"
                           : "the planted collection at the next map load disarmed");
}

void OnMapLoad(bool after, bool loaded) {
    if (!EngineReady()) return;
    Cost cost;
    InitRanges();
    if (!after) {
        if (g_ctx != Ctx::None) Log("rec: WARNING a map load inside pass %u of world %u: its record is cut there", g_w.pass, g_w.number);
        g_levelsForTable.clear();
        EndWorld();
        BeginWorld(true);
        g_w.inLoad = true;
        g_w.before = GWorld ? *GWorld : nullptr;
        g_w.beforeRef = g_w.before, g_w.beforePath = g_w.before ? kismet::PathOf(g_w.before) : std::string();
        g_w.beforeLevel = g_w.before ? g_w.before->PersistentLevel : nullptr;
        if (AWorldInfo* old = LevelWorldInfo(g_w.beforeLevel)) g_w.beforeTime = old->RealTimeSeconds;
        g_w.loadStartUs = NowUs();
        if (g_sink) g_sink->WorldBegin(g_w.number);
        if (std::exchange(g_testLoadCollection, false)) {
            Log("rec: test: a planted collection observed at the map load's entry (caller rva 0), as the streaming update's partial one");
            OnGarbageCollect(0, false, false), OnGarbageCollect(0, false, true);
        }
        return;
    }
    if (!g_w.inLoad) return;
    Switched("the load's return", nullptr, true);
    g_w.inLoad = false;
    if (!loaded) Log("rec: WARNING world %u's map load failed: the world stays open", g_w.number);
    Log("rec X5: world %u: the map load returned after %.1f ms (GWorld %s); in it %u events and %u sub-passes of the old world's teardown not "
        "recorded, %u plot writes of the load",
        g_w.number, (NowUs() - g_w.loadStartUs) / 1000, g_w.switched ? "switched" : "not switched", g_w.teardownEvents, g_w.teardownSubPasses,
        g_w.plotInLoad);
    UWorld* now = GWorld ? *GWorld : nullptr;
    AWorldInfo* nowInfo = LevelWorldInfo(now ? now->PersistentLevel : nullptr);
    Log("rec X5: world %u at the load's return: GWorld 0x%llx (its level 0x%llx, its real time %.3f s), the recorder's level 0x%llx; the old world 0x%llx (its "
        "level 0x%llx, its real time %.3f s at the load's entry)",
        g_w.number, reinterpret_cast<unsigned long long>(now), reinterpret_cast<unsigned long long>(now ? now->PersistentLevel : nullptr),
        nowInfo ? nowInfo->RealTimeSeconds : -1.f, reinterpret_cast<unsigned long long>(g_w.level), reinterpret_cast<unsigned long long>(g_w.before),
        reinterpret_cast<unsigned long long>(g_w.beforeLevel), g_w.beforeTime);
    if (!g_w.released) g_w.arrivalWrong = "no release seen in the recorder's map load";
    else if (g_w.switched && now && g_w.level != now->PersistentLevel) g_w.arrivalWrong = "the recorder's arrival took another level than GWorld's";
    if (g_w.arrivalWrong)
        Log("rec: WARNING world %u: %s (the recorder's level 0x%llx, GWorld's 0x%llx at the load's return): a divergence at its start point",
            g_w.number, g_w.arrivalWrong, reinterpret_cast<unsigned long long>(g_w.level),
            reinterpret_cast<unsigned long long>(now ? now->PersistentLevel : nullptr));
}

void LogClasses(char const* when) {
    std::unordered_map<UClass*, unsigned> counts;
    unsigned ops = 0;
    kismet::ForEachLoadedOp([&](USequenceOp* op) {
        ++counts[op->Class], ++ops;
        return true;
    });
    std::vector<std::pair<std::string, unsigned>> byName;
    for (auto const& [cls, n] : counts) byName.push_back({ClassName(cls), n});
    std::sort(byName.begin(), byName.end());
    std::string text;
    for (auto const& [name, n] : byName) text += Fmt("%s%s %u", text.empty() ? "" : ", ", name.c_str(), n);
    Log("rec X9: world %u (%s): %u loaded ops in %zu classes: %s", g_w.number, when, ops, byName.size(), text.c_str());
}

void OnLevelVisibility(UObject*  , UObject* streamingLevel, bool add, bool after) {
    if (!streamingLevel || !EngineReady()) return;
    auto* l = static_cast<ULevelStreaming*>(streamingLevel);
    auto attachedOf = [](ULevel* level) { return level ? *reinterpret_cast<uint32_t const*>(reinterpret_cast<BYTE const*>(level) + kLevelKismetAttached) : 0u; };
    if (!after) {
        g_x6 = {l, l->LoadedLevel, attachedOf(l->LoadedLevel), l->bIsVisible != 0};
        if (add && l->LoadedLevel && !g_x6.attached) kismet::NoteLevelKismet(l->LoadedLevel, "before its Kismet attaches");
        return;
    }
    if (g_x6.level != l) return;
    bool visible = l->bIsVisible != 0;
    char const* what = nullptr;
    if (add) {
        bool attach = !g_x6.attached && (attachedOf(l->LoadedLevel) == 1 || (!g_x6.visible && visible));
        bool show = !g_x6.visible && visible;
        if (attach) ++g_x6Counts.attaches, ++g_w.attaches[l], ++g_w.attachTotal;
        if (show) ++g_x6Counts.shows;
        if (attach && !show) ++g_x6Counts.splitFrames;
        what = attach && show ? "its Kismet attached and the level shown in one call" : attach ? "its Kismet attached, the level not visible yet"
                                                                                       : show   ? "shown (its Kismet attached earlier)"
                                                                                                : nullptr;
    } else if (g_x6.visible && !visible) {
        ++g_x6Counts.detaches;
        kismet::ForgetLevel(g_x6.loaded);
        lockstep::LevelRemoved(g_x6.loaded, NameText(l->PackageName));
        what = "removed from the world (its Kismet detached)";
    }
    if (!what || g_x6Counts.lines >= kX6Lines) return;
    ++g_x6Counts.lines;
    Log("rec X6: level %s: %s, after pass %u of world %u%s", NameText(l->PackageName).c_str(), what, g_w.pass, g_w.number,
        g_ctx != Ctx::None ? " (inside a pass)" : "");
}

bool InHostCall();

void OnGarbageCollect(uintptr_t callerRva, bool fullPurge, bool after) {
    if (!after) {
        g_x18.startUs = NowUs(), g_x18.all = collect::EngineUnloads();
        collect::PendingUnloads(&g_x18.purged);
        g_x18.levels.clear(), g_x18.nested.clear(), g_x18.nestedTaken = false;
        if (g_role != 2 && g_recording && !g_replay && !g_w.inLoad) {
            if (AWorldInfo* wi = GameWorldInfo())
                for (unsigned k = 0; k < wi->StreamingLevels.Count(); ++k)
                    if (ULevelStreaming* l = wi->StreamingLevels.GetData()[k]) g_x18.levels.push_back({l, LevelFlags(l), rec::LevelGeneration(l)});
            if (auto* root = static_cast<USequence*>(g_w.root))
                g_x18.nested.assign(root->NestedSequences.GetData(), root->NestedSequences.GetData() + root->NestedSequences.Count()), g_x18.nestedTaken = true;
        }
        if (g_x18.all) counters::Add("collect: a collection purged levels", "purged", "%u levels", g_x18.all);
        if (callerRva == collect::kBlockStepRva && g_role != 2) net::HostBlocksOnLoad(g_w.pass);
        return;
    }
    if (g_w.inLoad && !g_w.switched) {
        UWorld* now = GWorld ? *GWorld : nullptr;
        if (!now && !g_w.released) {
            g_w.released = true, kismet::ForgetLevels();
            if (fullPurge && g_w.beforeRef.Held()) {
                g_w.arrivalWrong = "the old world outlived the load's collection", g_w.heldOld = g_w.beforePath;
                Log("rec: WARNING world %u: the old world %s outlived its map load's collection (still in the object table at its release): something "
                    "holds it alive (on a load of the same map, no new world: 2026-12-04's hang)",
                    g_w.number, g_w.beforePath.c_str());
            }
        }
        Log("rec X5: world %u: a collection inside the map load %.1f ms in (caller rva 0x%llx, full purge %d): GWorld 0x%llx (its level 0x%llx), "
            "the old world 0x%llx (its level 0x%llx)%s",
            g_w.number, (NowUs() - g_w.loadStartUs) / 1000, static_cast<unsigned long long>(callerRva), fullPurge ? 1 : 0,
            reinterpret_cast<unsigned long long>(now), reinterpret_cast<unsigned long long>(now ? now->PersistentLevel : nullptr),
            reinterpret_cast<unsigned long long>(g_w.before), reinterpret_cast<unsigned long long>(g_w.beforeLevel),
            !g_w.released ? ": the old world still in GWorld"
            : now         ? ": after the release, a world in GWorld not seen yet"
                          : ": the old world released, the next in GWorld is the new one");
    }
    if (g_role != 2 && g_recording && !g_replay && !g_w.inLoad) {
        if (InHostCall() && !g_x18.purged.empty()) {
            Log("rec: WARNING the host's collection (caller rva 0x%llx) purged %zu levels inside a conversation call (gap %u of world %u), where "
                "player 2 can't place its Collect",
                static_cast<unsigned long long>(callerRva), g_x18.purged.size(), g_w.pass + 1, g_w.number);
            net::DivergedHere("the host's collection purged levels inside a conversation call");
        }
        if (!g_collect.pending) g_collect = {true, fullPurge, g_ctx != Ctx::None, callerRva, 1, {}, std::move(g_x18.levels), std::move(g_x18.nested), g_x18.nestedTaken};
        else
            g_collect.fullPurge |= fullPurge, g_collect.insidePass |= g_ctx != Ctx::None, ++g_collect.collections, g_collect.levels = std::move(g_x18.levels),
            g_collect.nested = std::move(g_x18.nested), g_collect.nestedTaken = g_x18.nestedTaken;
        for (ULevelStreaming* l : g_x18.purged)
            if (std::find(g_collect.purged.begin(), g_collect.purged.end(), l) == g_collect.purged.end()) g_collect.purged.push_back(l);
    }
    ++g_x18.collections, ++g_x18.callers[callerRva];
    if (g_x18.lines++ < kX18Lines)
        Log("rec X18: a garbage collection (caller rva 0x%llx, full purge %d) in %.1f ms, after pass %u of world %u%s; %u levels pending unload",
            static_cast<unsigned long long>(callerRva), fullPurge ? 1 : 0, (NowUs() - g_x18.startUs) / 1000, g_w.pass, g_w.number,
            g_ctx != Ctx::None ? " (inside a pass)" : "", g_x18.all);
}

namespace {
void FlushCollect() {
    if (!g_collect.pending) return;
    PendingCollect const c = std::exchange(g_collect, {});
    if (!g_recording || g_replay || g_role == 2 || g_w.inLoad) return;
    if (c.insidePass) {
        Log("rec: WARNING the host collected garbage inside pass %u of world %u (caller rva 0x%llx), where no item records it: our own divergence",
            g_w.pass, g_w.number, static_cast<unsigned long long>(c.callerRva));
        net::DivergedHere("the host collected garbage inside a pass, where no item records it");
    }
    if (g_role != 2) {
        bool const was = std::exchange(g_stampInside, true);
        g_flushing = &c;
        net::HostScanSynced();
        g_flushing = nullptr;
        g_stampInside = was;
    }
    R::Collect item{c.fullPurge, static_cast<uint32_t>(c.callerRva), c.collections, {}};
    std::string names;
    for (ULevelStreaming* l : c.purged) {
        item.purged.push_back({StreamingRef(l)});
        if (names.size() < 300) names += (names.empty() ? "" : ", ") + NameText(l->PackageName);
    }
    if (!PushGap(std::move(item))) return;
    if (g_collectLines++ < 200)
        Log("rec: the host's collection (caller rva 0x%llx, full purge %d) after pass %u of world %u: its Collect item in gap %u (%u collections, "
            "%zu levels pending unload%s%s)",
            static_cast<unsigned long long>(c.callerRva), c.fullPurge ? 1 : 0, g_w.pass, g_w.number, g_w.pass + 1, c.collections, c.purged.size(),
            names.empty() ? "" : ": ", names.c_str());
}
}

void OnStartPoint() {
    if (!g_w.number || g_w.startPoint) return;
    g_w.startPoint = true;
    if (g_w.arrivalWrong) net::DivergedHere(g_w.arrivalWrong);
    if (g_role == 1) LogClasses("its start point");
    StateHash s = HashKismetState();
    Log("rec X5: world %u start point at pass %u (%.3f s of passes since the map load, %u activations, %u events, %u sub-passes, %u plot writes "
        "before pass 1); Kismet state hash %016llx (ops %u, active %u, delayed %u, queued %u, variables %u)",
        g_w.number, g_w.pass, g_w.deltaSum, g_w.activations, g_w.events, g_w.subPasses, g_w.plotBeforePass1, static_cast<unsigned long long>(s.hash),
        s.ops, s.active, s.delayed, s.queued, s.variables);
}

SequenceUpdate::SequenceUpdate(UObject* sequence, float deltaSeconds, uint32_t depth) : depth_(depth), what_(kNothing) {
    if (!sequence || !EngineReady()) return;
    Cost cost;
    if (depth == 0) {
        what_ = BeginOutermost(static_cast<USequence*>(sequence), deltaSeconds);
        return;
    }
    if (g_ctx == Ctx::None) return;
    if (!Mutes(sequence)) {
        ReplayLeave(false, true);
        FinalizeHashes(false);
    }
    what_ = PushFrame(sequence, R::Slot::Update, true) == 1 ? kFrameOk : kFrameOver;
    if (what_ != kFrameOk) return;
    if (!g_frames.back().muted) {
        Admit(sequence);
        return;
    }
    if (g_frames.size() < 2 || g_frames[g_frames.size() - 2].muted) return;
    ++g_x10.updates;
    if (g_x10.logged < 5 && g_x10.seen.insert(sequence).second) {
        ++g_x10.logged;
        std::string path = kismet::PathOf(sequence);
        g_x10.first += (g_x10.first.empty() ? "" : ", ") + path;
        Log("rec X10: effect sequence %s updated inside pass %u of world %u, under %s", path.c_str(), g_w.pass, g_w.number,
            kismet::PathOf(g_frames[g_frames.size() - 2].obj).c_str());
    }
}

SequenceUpdate::~SequenceUpdate() {
    if (what_ == kNothing) return;
    Cost cost;
    if (what_ == kPass) {
        EndPass();
    } else if (what_ == kSubPass) {
        EndSubPass();
    } else if (depth_ && g_ctx != Ctx::None) {
        bool const muted = what_ == kFrameOk && !g_frames.empty() && g_frames.back().muted;
        if (what_ == kFrameOk && !muted) ReplayLeave(true, true);
        if (!muted) FinalizeHashes(false);
        PopFrame();
    }
}

void NoteSeedMove(USequenceOp* op, R::Slot slot, bool own);

OpCall::OpCall(USequenceOp* op, R::Slot slot) : op_(op), slot_(slot), pushed_(0) {
    if (!op) return;
    Cost cost;
    if (g_ctx == Ctx::None) {
        OutsidePass(op, slot);
        return;
    }
    if (!Mutes(op)) {
        ReplayLeave(false, true);
        FinalizeHashes(false);
        FinalizeEventsFrom(0);
    }
    pushed_ = PushFrame(op, slot, false);
    if (pushed_ != 1) return;
    Frame& f = g_frames.back();
    if (f.muted) return;
    if (slot != R::Slot::Activated) f.seedBefore = Seed();
    ObjInfo& info = *f.info;
    bool record = g_ctxRecord && !g_ctxFull;
    if (slot == R::Slot::Activated && op->ParentSequence && op->IsA(USeqAct_AttachToEvent::StaticClass()))
        f.objectsBefore = static_cast<int32_t>(op->ParentSequence->SequenceObjects.Count());
    if (slot == R::Slot::Activated && !(info.flags & kEvent)) {
        info.updatePending = true;
        if (g_ctx == Ctx::Pass) {
            ++g_passActivations;
            NameObj(op, info);
            g_order = SplitMix64(g_order ^ SplitMix64(info.pathHash));
        }
        uint32_t hostSeed = 0;
        if (Replaying() && g_replay->Answer(op, slot, f.j, R::DrawSource::Seed, 0, nullptr, 0, &hostSeed))
            f.seedOwn = Seed(), f.seedSwapped = true, SetSeed(static_cast<int32_t>(hostSeed));
        if (!record) return;
        f.seedBefore = Seed();
        int index = AddTrace(R::Activation{InternOp(op, info), InputMask(op), 0, {}});
        if (index >= 0) g_pendingHashes.push_back({op, What::Activation, Wait::Update, static_cast<uint32_t>(index)});
        info.activation = index;
    } else if (slot == R::Slot::Update) {
        bool first = info.updatePending;
        info.updatePending = false;
        if (!record || !(info.flags & kLatent)) return;
        if (!first && op->bActive)
            if (uint32_t inputs = InputMask(op)) AddTrace(R::UpdateInput{InternOp(op, info), inputs});
        if (info.step == StepKind::World) f.watch = true, f.outputsBefore = OutputMask(op), f.varHashBefore = VarHash(op);
        else if (info.step == StepKind::Matinee) {
            f.watch = true, f.outputsBefore = OutputMask(op);
            if (static_cast<USequenceOp*>(op)->OutputLinks.Count() > R::OutputBits::kWidth && !info.wideWarned)
                info.wideWarned = true, Log("rec: WARNING matinee %s has %u outputs: its event keys past the 128th aren't the host's on the client",
                                            kismet::PathOf(op).c_str(), static_cast<USequenceOp*>(op)->OutputLinks.Count());
        }
    }
}

OpCall::~OpCall() {
    if (!pushed_) return;
    Cost cost;
    if (pushed_ != 1 || g_frames.empty()) {
        PopFrame();
        return;
    }
    Frame f = g_frames.back();
    if (f.objectsBefore >= 0 && op_->ParentSequence) {
        auto const& objects = op_->ParentSequence->SequenceObjects;
        for (unsigned k = static_cast<unsigned>(f.objectsBefore); k < objects.Count(); ++k)
            if (USequenceObject* o = objects.GetData()[k]; o && o->IsA(USequenceEvent::StaticClass())) NoteMade(op_, o, true);
    }
    bool left = f.muted;
    auto leave = [&] {
        if (left) return;
        left = true;
        ReplayLeave(true, false);
        f.q = g_frames.back().q;
    };
    if (slot_ != R::Slot::DeActivated) leave();
    if (!f.muted && g_ctxRecord && !g_ctxFull) {
        ObjInfo& info = *f.info;
        auto place = [&] { return PlaceOf(f); };
        switch (slot_) {
            case R::Slot::Activated: {
                int32_t seed = Seed();
                if (!(info.flags & kEvent) && seed != f.seedBefore) {
                    AddInput(place(), R::Draw{R::DrawSource::Seed, 0, 0, 0, static_cast<uint32_t>(f.seedBefore), {}}, op_);
                    NoteSeedMove(op_, R::Slot::Activated, !f.seedSwapped && Replaying());
                }
                break;
            }
            case R::Slot::Update:
                if (done_) {
                    Promote(op_, Wait::Update, Wait::DeActivate);
                    bool timed = (info.flags & kLatent) && (info.step == StepKind::World || info.step == StepKind::Matinee);
                    if (timed) {
                        R::Place at = place();
                        int index = AddInput(at, R::TimedEnd{at.op, {}, {}}, op_);
                        info.timedEnd = index;
                        if (index >= 0) g_pendingHashes.push_back({op_, What::TimedEndVars, Wait::DeActivate, static_cast<uint32_t>(index)});
                    }
                } else {
                    FinalizeFor(op_, Wait::Update);
                    if (f.watch) {
                        bool matinee = info.step == StepKind::Matinee;
                        R::OutputBits outputs = OutputMask(op_);
                        if (outputs != f.outputsBefore || (!matinee && VarHash(op_) != f.varHashBefore)) {
                            std::vector<R::VarValue> vars;
                            if (!matinee) ReadVars(op_, Links::Results, Naming::Ids, &vars, nullptr);
                            R::Place at = place();
                            AddInput(at, R::Running{at.op, outputs, std::move(vars)}, op_);
                            ++g_x3.steps[KeyOf(op_->Class)].running;
                        }
                    }
                }
                break;
            case R::Slot::DeActivated:
                if (info.flags & kLatent) {
                    R::OutputBits outputs = OutputMask(op_);
                    int index = AddTrace(R::End{InternOp(op_, info), outputs, 0});
                    leave();
                    if (index >= 0) g_pendingHashes.push_back({op_, What::End, Wait::Trigger, static_cast<uint32_t>(index)});
                    X3::Step& step = g_x3.steps[KeyOf(op_->Class)];
                    ++step.ends;
                    if (info.timedEnd >= 0) {
                        auto& inputs = Inputs();
                        if (static_cast<size_t>(info.timedEnd) < inputs.size())
                            if (auto* t = std::get_if<R::TimedEnd>(&inputs[static_cast<size_t>(info.timedEnd)].input)) {
                                t->outputs = outputs;
                            }
                        info.timedEnd = -1;
                        ++step.timedEnds;
                    }
                }
                if (!(info.flags & kLatent) && (info.flags & kHostsEnd)) {
                    R::Place at = place();
                    int index = AddInput(at, R::TimedEnd{at.op, OutputMask(op_), {}}, op_);
                    if (index >= 0) g_pendingHashes.push_back({op_, What::TimedEndVars, Wait::Trigger, static_cast<uint32_t>(index)});
                    ++g_x3.steps[KeyOf(op_->Class)].instantEnds;
                }
                if (!(info.flags & kLatent) && info.activation >= 0) {
                    auto& trace = Trace();
                    if (static_cast<size_t>(info.activation) < trace.size())
                        if (auto* a = std::get_if<R::Activation>(&trace[static_cast<size_t>(info.activation)]); a && a->op == InternOp(op_, info))
                            a->outputs = OutputMask(op_);
                    info.activation = -1;
                }
                leave();
                Promote(op_, Wait::DeActivate, Wait::Trigger);
                break;
            default: break;
        }
        if (slot_ != R::Slot::Activated && !(info.flags & kEvent) && Seed() != f.seedBefore) NoteSeedMove(op_, slot_, false);
    }
    leave();
    if (f.seedSwapped) SetSeed(f.seedOwn);
    PopFrame();
    if (g_role != 2 && !f.muted && g_ctxRecord && !g_ctxFull) net::HostScanSynced();
}

void NoteSeedMove(USequenceOp* op, R::Slot slot, bool own) {
    X3::Step& s = g_x3.steps[KeyOf(op->Class)];
    int const k = slot == R::Slot::Activated ? 0 : slot == R::Slot::Update ? 1 : 2;
    ++s.seedMoves[k];
    if (own) ++s.seedOwn;
    if (!std::exchange(s.seedLogged[k], true))
        Log("rec X3: %s's %s moved the engine's seed%s (%s)", ClassName(op->Class).c_str(), SlotText(slot), own ? " with no host value here" : "",
            kismet::PathOf(op).c_str());
}

bool InEffectFrame() {
    return g_ctx != Ctx::None && !g_frames.empty() && g_frames.back().muted;
}

void EffectReach(std::string const& what) {
    if (!InEffectFrame()) return;
    size_t k = g_frames.size() - 1;
    while (k > 0 && g_frames[k - 1].muted) --k;
    if (g_x10.reaches++ < 10)
        Log("rec: WARNING effect Kismet %s reached the story: %s, in pass %u of world %u (a placed sequence taken for an effect's copy?)",
            kismet::PathOf(g_frames[k].obj).c_str(), what.c_str(), g_w.pass, g_w.number);
}

std::vector<R::TraceItem> TakeGapTrace() {
    std::vector<R::TraceItem> out;
    out.swap(g_gapTrace);
    return out;
}

void OnActivateEvent(UObject* event, UObject* originator, UObject* instigator, void const* activateIndices, bool pushTop, bool fromQueued,
                     bool allowed) {
    if (!event || !EngineReady()) return;
    Cost cost;
    EnsureWorld();
    g_lastEvent = event;
    ObjInfo& info = Info(event);
    if (!(info.flags & kLevelKismet) || !(info.flags & kEvent)) return;
    bool inPass = g_ctx != Ctx::None;
    if (!inPass && g_w.inLoad && !Switched("an event", event)) {
        if (g_recording) ++g_w.teardownEvents;
        if (g_w.teardownLogged++ < 3) {
            UWorld* now = GWorld ? *GWorld : nullptr;
            UObject* level = event;
            while (level && !level->IsA(ULevel::StaticClass())) level = level->Outer;
            Log("rec X5: world %u: an event in the map load %.1f ms in, not the new world's yet: %s, instigator %s, its level 0x%llx (that level's world "
                "0x%llx); GWorld 0x%llx (its level 0x%llx), the old world 0x%llx (its level 0x%llx)",
                g_w.number, (NowUs() - g_w.loadStartUs) / 1000, kismet::PathOf(event).c_str(), instigator ? kismet::PathOf(instigator).c_str() : "None",
                reinterpret_cast<unsigned long long>(level), reinterpret_cast<unsigned long long>(level ? level->Outer : nullptr),
                reinterpret_cast<unsigned long long>(now), reinterpret_cast<unsigned long long>(now ? now->PersistentLevel : nullptr),
                reinterpret_cast<unsigned long long>(g_w.before), reinterpret_cast<unsigned long long>(g_w.beforeLevel));
        }
        return;
    }
    if (!InGameWorld(event, info)) return;
    if (inPass && InEffectFrame()) EffectReach("its level event " + kismet::PathOf(event));
    bool conv = (info.flags & kConvNode) != 0;
    R::EventKind kind = fromQueued ? R::EventKind::Replay : (info.flags & kInternal) ? R::EventKind::Internal : R::EventKind::World;
    if (g_ctx == Ctx::Pass && allowed) ++g_passEvents[static_cast<int>(kind)];
    if (!allowed) {
        if (inPass) ReplayHere();
        return;
    }
    bool const gapTrace = !inPass && !g_recording && lockstep::Driven();
    if (inPass ? !g_ctxRecord || g_ctxFull : !g_recording && !gapTrace) return;
    bool queues = kismet::ActivationQueues(event);
    auto const* indices = static_cast<TArray<int> const*>(activateIndices);
    std::vector<int32_t> outputs;
    if (indices) outputs.assign(indices->GetData(), indices->GetData() + indices->Count());
    R::OpRef ref = InternOp(event, info);
    R::ObjectName byTrace = NameOf(instigator, Naming::Paths), fromTrace = NameOf(originator, Naming::Paths);
    R::TraceItem trace = conv ? R::TraceItem{R::Conversation{{}, fromTrace, byTrace, ref, allowed && !queues}}
                              : R::TraceItem{R::Fired{ref, indices == nullptr, outputs, byTrace, fromTrace, fromQueued, kind, queues}};
    bool input = kind == R::EventKind::World && !conv && allowed;
    if (gapTrace) {
        if (!input && g_gapTrace.size() < 4096) g_gapTrace.push_back(std::move(trace));
        else if (!input && g_gapTrace.size() == 4096) g_gapTrace.push_back(std::move(trace)), net::Diverged("our gap's trace past its cap");
        return;
    }
    R::ObjectName by = input ? NameOf(instigator) : R::ObjectName{}, from = input ? NameOf(originator) : R::ObjectName{};
    if (inPass) {
        AddTrace(std::move(trace));
        R::Place place;
        if (!input || !CurrentPlace(place)) return;
        int index = AddInput(place, R::Event{ref, from, by, indices == nullptr, std::move(outputs), pushTop, queues, {}, ExactNow()}, PlaceFrame()->obj);
        if (index >= 0) g_pendingEvents.push_back({static_cast<USequenceOp*>(event), static_cast<uint32_t>(index), g_frames.size()});
        return;
    }
    if (input) AddGap(R::Event{ref, from, by, indices == nullptr, std::move(outputs), pushTop, queues, {}}, static_cast<USequenceOp*>(event));
    else AddGap(R::Expect{std::move(trace)});
}

DrawWatch::DrawWatch() {
    if (g_drawWatching || !EngineReady()) return;
    g_drawWatching = active_ = true;
    g_drawSites.clear();
    seedBefore_ = Seed();
}

DrawWatch::~DrawWatch() {
    if (active_) g_drawWatching = false;
}

std::string DrawWatch::Drew() const {
    if (!active_) return {};
    std::string text;
    if (!g_drawSites.empty()) {
        text = Fmt("rand %zu (", g_drawSites.size());
        for (size_t k = 0; k < g_drawSites.size() && k < 4; ++k) text += Fmt("%s0x%x", k ? ", " : "", g_drawSites[k]);
        text += g_drawSites.size() > 4 ? ", ...)" : ")";
    }
    if (Seed() != seedBefore_) text += text.empty() ? "the engine's seed moved" : ", the engine's seed moved";
    return text;
}

void OnSpawned(USequenceOp* factory, UObject* actor) {
    if (!factory || !actor || !EngineReady()) return;
    {
        Cost cost;
        NoteMade(factory, actor, false);
    }
    net::OnKismetSpawn(static_cast<AActor*>(actor));
}

namespace {
constexpr char kNativeMakerPath[] = "native:BioActorBehavior.SpawnActorFromType";

uint64_t NativeMakerHash() {
    static uint64_t const hash = R::PathHash(kNativeMakerPath);
    return hash;
}

R::OpRef NativeMakerRef() {
    auto const key = std::make_tuple(static_cast<uint8_t>(R::OpForm::Placed), NativeMakerHash(), R::KeyRef{0});
    if (auto it = g_w.opIndex.find(key); it != g_w.opIndex.end()) return it->second;
    g_w.dict.ops.push_back({R::OpForm::Placed, NativeMakerHash(), 0, 0});
    g_w.opPaths.push_back(kNativeMakerPath);
    auto const ref = static_cast<R::OpRef>(g_w.dict.ops.size());
    g_w.opIndex.emplace(key, ref);
    return ref;
}

void KeyNative(UObject* made, uint32_t n) {
    ObjInfo& i = Info(made);
    i.made = true, i.makerRef = NativeMakerRef(), i.makerHash = NativeMakerHash();
    i.madePass = 0, i.madeN = n, i.key = 0, i.ref = 0;
    g_w.made[KeyIdentityOf(i)] = made;
}
}

uint32_t NoteNativeSpawn(UObject* made) {
    EnsureWorld();
    uint32_t const n = g_w.madeCounts[R::KeyIdentity(NativeMakerHash(), 0, 0)]++;
    KeyNative(made, n);
    return n;
}

void AdoptNativeSpawn(UObject* made, uint32_t n) {
    EnsureWorld();
    KeyNative(made, n);
}

bool IsNativeSpawn(UObject* o) {
    if (!o) return false;
    EnsureWorld();
    ObjInfo const& i = Info(o);
    return i.made && i.makerHash == NativeMakerHash();
}

UObject* FindNativeSpawn(uint32_t n) {
    return FindMade(NativeMakerHash(), 0, n);
}

UObject* FindMade(uint64_t makerPathHash, uint32_t pass, uint32_t n) {
    EnsureWorld();
    auto it = g_w.made.find(R::KeyIdentity(makerPathHash, pass, n));
    return it == g_w.made.end() ? nullptr : it->second.Held();
}

bool MadeKeyOf(UObject* o, uint64_t* makerPathHash, uint32_t* pass, uint32_t* n) {
    if (!o) return false;
    EnsureWorld();
    ObjInfo const& i = Info(o);
    if (!i.made) return false;
    *makerPathHash = i.makerHash, *pass = i.madePass, *n = i.madeN;
    return true;
}

R::Writer WriterInContext(Caller const& c) {
    if (c.function == kStoryFloatPublishRva || c.function == kStoryIntPublishRva) return R::Writer::PlotVariable;
    Frame const* f = PlaceFrame();
    bool plotOp = f && (f->info->flags & kPlotOp) &&
                  ((f == &g_script && g_scriptFrom == R::Slot::Activated) || (IsTop(f) && f->slot == R::Slot::Activated));
    return plotOp ? R::Writer::KismetPlotOp : R::Writer::OpCall;
}

bool NativeTutorialWrite(Caller const& c) {
    if (c.function != kShowTutorialRva || WriterInContext(c) != R::Writer::OpCall) return false;
    Frame const* f = PlaceFrame();
    return f && !f->muted && !f->obj->IsA(UBioSeqAct_ShowTutorial::StaticClass()) && !f->obj->IsA(UBioSeqAct_ShowLatentTutorial::StaticClass());
}

void OnPlotWrite(int kind, int index, uint32_t raw, bool evaluateAchievement, bool go) {
    if (!EngineReady()) return;
    Cost cost;
    EnsureWorld();
    bool profileInLoad = false;
    if (g_w.inLoad) {
        ++g_w.plotInLoad, ++g_x3.plotLoad;
        if (!g_recording || !PlotWriteByProfile()) return;
        profileInLoad = true;
    }
    if (profileInLoad) {
        R::PlotKind plotKind = kind == 0 ? R::PlotKind::Bool : kind == 1 ? R::PlotKind::Int : R::PlotKind::Float;
        return AddGap(R::Plot{plotKind, index, raw, evaluateAchievement, R::Writer::Load, 0, static_cast<uint32_t>(kProfilePushRva)});
    }
    if (!g_w.pass) ++g_w.plotBeforePass1;
    else if (!g_w.startPoint) ++g_w.plotBeforeStart;
    else ++g_w.plotAfterStart;
    if (!go) ++g_x3.plotNotGone;
    bool inPass = g_ctx != Ctx::None;
    if (inPass ? !g_ctxRecord || g_ctxFull : !g_recording) return;
    Caller c = ExeCaller();
    ++g_x3.plotCallers[c.function];
    R::PlotKind plotKind = kind == 0 ? R::PlotKind::Bool : kind == 1 ? R::PlotKind::Int : R::PlotKind::Float;
    R::Plot plot{plotKind, index, raw, evaluateAchievement, R::Writer::Gap, static_cast<uint32_t>(c.rva), static_cast<uint32_t>(c.function)};
    if (!inPass) {
        ++g_x3.plotGap;
        return AddGap(std::move(plot));
    }
    ++g_x3.plotPass;
    if (InEffectFrame()) EffectReach(Fmt("plot %s %d", kind == 0 ? "bool" : kind == 1 ? "int" : "float", index));
    bool const tutorial = NativeTutorialWrite(c);
    if (tutorial) Log("rec: a native tutorial's write of plot bool %d at pass %u of world %u: an input, no trace item", index, g_w.pass, g_w.number);
    else AddTrace(R::PlotWritten{plotKind, index, raw});
    plot.writer = WriterInContext(c);
    if (plot.writer == R::Writer::PlotVariable) return void(++g_x3.plotVariable);
    if (plot.writer == R::Writer::KismetPlotOp) return void(++g_x3.plotKismet);
    ++g_x3.plotStep;
    plot.exact = ExactNow();
    if (tutorial) plot.exact.items = g_placeItems;
    R::Place place;
    if (CurrentPlace(place)) AddInput(place, std::move(plot), PlaceFrame()->obj);
}

bool RecordSquad(AActor* pawn, R::SquadForm form, UObject* named, bool member) {
    if (!EngineReady() || g_w.inLoad) return false;
    R::Squad item{NameOf(pawn), form, {}, member, {}};
    if (form == R::SquadForm::Placed || form == R::SquadForm::Hacked) {
        ObjInfo& i = Info(named);
        item.squad = {R::ObjectKind::Actor, InternActor(named, i), i.pathHash};
    } else if (form == R::SquadForm::Owned) {
        char const* tag = static_cast<AActor*>(named)->Tag.GetName();
        item.squad = {R::ObjectKind::Unnamed, 0, R::PathHash(kismet::ClassShortName(named) + ":" + (tag ? tag : "None"))};
    } else if (form == R::SquadForm::Other) {
        item.squad = NameOf(named);
    }
    if (g_ctx == Ctx::None) {
        if (!g_recording) return false;
        AddGap(std::move(item));
        return true;
    }
    if (!g_ctxRecord || g_ctxFull) return false;
    Frame const* f = PlaceFrame();
    if (!f || f->muted) return false;
    item.exact = {f == &g_closed, g_placeItems};
    return AddInput(PlaceOf(*f), std::move(item), f->obj) >= 0;
}

namespace {

uint32_t NextHitN(Frame const& f) {
    if (g_hitPlace.obj != f.obj || g_hitPlace.slot != f.slot || g_hitPlace.j != f.j) g_hitPlace = {f.obj, f.slot, f.j, 0};
    return g_hitPlace.n++;
}

void FinalizeHits(bool sub) {
    if (g_hits.empty()) return;
    auto& inputs = sub ? g_sub.inputs : g_cur.inputs;
    std::unordered_map<AActor*, size_t> last;
    for (size_t i = 0; i < g_hits.size(); ++i)
        if (g_hits[i].sub == sub && g_hits[i].health > 0) last[g_hits[i].target.Raw()] = i;
    for (auto const& [raw, i] : last) {
        PendingHit const& p = g_hits[i];
        if (p.index < 0 || static_cast<size_t>(p.index) >= inputs.size()) continue;
        if (auto* hit = std::get_if<R::Hit>(&inputs[static_cast<size_t>(p.index)].input)) hit->killed = net::HitKilled(p.target.Held(), p.destroyed);
    }
    g_hits.erase(std::remove_if(g_hits.begin(), g_hits.end(), [&](PendingHit const& p) { return p.sub == sub; }), g_hits.end());
}

}

bool Recording() {
    return EngineReady() && !g_w.inLoad && !g_replay && g_ctx != Ctx::None && g_ctxRecord && !g_ctxFull;
}

bool InReplayedUnit() {
    return Replaying();
}

bool RecordHit(AActor* target, R::Hit hit) {
    if (!Recording() || !target) return false;
    Frame const* f = CallPlaceFrame();
    if (!f || f->muted) return false;
    hit.target = NameOf(target), hit.n = NextHitN(*f), hit.killed = false;
    float const health = hit.health;
    int const index = AddInput(PlaceOf(*f), std::move(hit), f->obj);
    if (index < 0) return false;
    g_hits.push_back({index, target, health, g_ctx == Ctx::SubPass, target->bDeleteMe != 0});
    return true;
}

bool TakeHostHit(AActor* target, R::Hit* out) {
    if (!Replaying() || g_ctx == Ctx::None || !target) return false;
    Frame const* f = CallPlaceFrame();
    if (!f || f->muted) return false;
    R::Hit const* hit = g_replay->TakeHit(f->obj, f->slot, f->j, NextHitN(*f), target);
    if (!hit) return false;
    *out = *hit;
    return true;
}

CallPlace PlaceForCall() {
    CallPlace c;
    if (!Recording()) return c;
    Frame const* f = CallPlaceFrame();
    if (!f || f->muted) return c;
    c.ok = true, c.place = PlaceOf(*f), c.by = f->obj;
    return c;
}

bool RecordPlaceableSet(CallPlace const& at, AActor* placeable, bool taken, bool completed) {
    if (!at.ok || !Recording() || !placeable) return false;
    return AddInput(at.place, R::PlaceableSet{NameOf(placeable), taken, completed}, at.by) >= 0;
}

HostAnswer TakeHostPlaceableSet(AActor* placeable, R::PlaceableSet* out) {
    if (!Replaying() || g_ctx == Ctx::None || !placeable) return HostAnswer::NotAsked;
    Frame const* f = CallPlaceFrame();
    if (!f || f->muted) return HostAnswer::NotAsked;
    R::PlaceableSet const* set = g_replay->TakePlaceableSet(f->obj, f->slot, f->j, placeable, g_inPassEnd);
    if (!set) return HostAnswer::None;
    *out = *set;
    return HostAnswer::Found;
}

bool RecordCollision(AActor* pawn, uint8_t bits) {
    if (!EngineReady() || g_w.inLoad) return false;
    R::Collision item{NameOf(pawn), bits, {}};
    if (g_ctx == Ctx::None) {
        if (!g_recording) return false;
        AddGap(std::move(item));
        return true;
    }
    if (!g_ctxRecord || g_ctxFull) return false;
    Frame const* f = PlaceFrame();
    if (!f || f->muted) return false;
    item.exact = {f == &g_closed, g_placeItems};
    return AddInput(PlaceOf(*f), std::move(item), f->obj) >= 0;
}

void OnHostTrigger() {
    if (!EngineReady() || g_w.inLoad || g_ctx == Ctx::None || !g_ctxRecord || g_ctxFull) return;
    ABioTriggerStream* trigger = net::CurrentStreamTrigger();
    int32_t const state = trigger ? trigger->m_StoredStateIndex : -1;
    if (g_w.triggerKnown && trigger == g_w.trigger && state == g_w.triggerState) return;
    Frame const* f = PlaceFrame();
    if (!f || f->muted) {
        g_w.trigger = trigger, g_w.triggerState = state, g_w.triggerKnown = true;
        Log("rec: WARNING the streaming trigger changed to %s (state %d) inside pass %u of world %u outside a level step's call, where no item records it: our own divergence",
            trigger ? kismet::PathOf(trigger).c_str() : "None", state, g_w.pass, g_w.number);
        net::DivergedHere("the host's streaming trigger changed inside a pass outside a level step's call, where no item records it");
        return;
    }
    R::Trigger item{NameOf(trigger), state, {f == &g_closed, g_placeItems}};
    if (AddInput(PlaceOf(*f), std::move(item), f->obj) < 0) return;
    g_w.trigger = trigger, g_w.triggerState = state, g_w.triggerKnown = true;
    static unsigned logged = 0;
    if (logged++ < 40)
        Log("rec: the streaming trigger changed to %s (state %d) inside pass %u of world %u, in %s: a pass input at its place",
            trigger ? kismet::PathOf(trigger).c_str() : "None", state, g_w.pass, g_w.number, kismet::PathOf(f->obj).c_str());
}

bool AnimationDraw(uintptr_t rva) {
    return (rva >= 0x2f4be0 && rva < 0x2f4ea7) || (rva >= 0x2f57b0 && rva < 0x2f595b) || rva == 0xc0409e || rva == 0xc199e4;
}

bool LoaderEndsScripts() {
    HMODULE loader = GetModuleHandleW(MECOOP_LOADER_FILE);
    auto* hooks = loader ? reinterpret_cast<MECoopLoaderHooksFn*>(GetProcAddress(loader, MECOOP_LOADER_HOOKS)) : nullptr;
    return hooks && (hooks() & MECOOP_HOOK_SCRIPTEND);
}

void OnScriptCall(UObject* self, FFrame* stack) {
    static bool const ends = LoaderEndsScripts();
    if (!ends) return;
    if (g_calls.capacity() < 256) g_calls.reserve(256);
    g_calls.push_back({self, stack});
}

void OnScriptReturn(UObject*, FFrame* stack) {
    for (size_t i = g_calls.size(); i-- > 0;)
        if (g_calls[i].stack == stack) return g_calls.resize(i);
}

size_t ScriptDepth() {
    return g_calls.size();
}

size_t AiCall(size_t from) {
    static UClass* const ai = ABioAiController::StaticClass();
    static UClass* const squad = ABioBaseSquad::StaticClass();
    for (size_t i = g_calls.size(); i-- > from;) {
        UObject* o = g_calls[i].self;
        if (o && (o->IsA(ai) || o->IsA(squad))) return i + 1;
        if (g_barkChance && g_calls[i].stack && g_calls[i].stack->Node == g_barkChance) return i + 1;
    }
    return 0;
}

std::string CallsText(size_t from, size_t most) {
    std::string text;
    for (size_t i = g_calls.size(), shown = 0; i-- > from && shown < most; ++shown) {
        UObject* o = g_calls[i].self;
        UStruct* fn = g_calls[i].stack ? g_calls[i].stack->Node : nullptr;
        char const* cls = o && o->Class ? o->Class->Name.GetName() : nullptr;
        char const* name = fn ? fn->Name.GetName() : nullptr;
        text += Fmt("%s%s's %s", text.empty() ? "" : " < ", cls ? cls : "?", name ? name : "?");
    }
    return text;
}

void LogDrawCalls(uintptr_t site, Frame const* f) {
    static unsigned lines = 0;
    if (lines >= 40) return;
    ++lines;
    size_t const from = f == &g_closed ? (g_frames.empty() ? 0 : g_frames.back().scriptDepth) : f->scriptDepth;
    std::string const text = CallsText(from, 4);
    Log("rec: our draw (site 0x%x) without the host's value, under: %s", static_cast<uint32_t>(site), text.empty() ? "no script call in the op's" : text.c_str());
}

bool TrackWorkDraw(uintptr_t site) {
    matinee::TrackWork const* w = matinee::InTrackWork();
    if (!w) return false;
    bool const inUnit = g_ctx != Ctx::None;
    ++(inUnit ? g_trackDraws.inUnit : g_trackDraws.outside);
    if (g_trackDraws.world != g_w.number) g_trackDraws.world = g_w.number, g_trackDraws.logged.clear();
    if (g_trackDraws.logged.size() < 64 && g_trackDraws.logged.insert(w->op).second) {
        std::string const calls = CallsText(w->scriptDepth, 6);
        Log("rec: a draw (site 0x%x) in %s's tracks (%s), under: %s: the picture's, each game's own (ADR 0107)", static_cast<uint32_t>(site),
            kismet::PathOf(w->op).c_str(), inUnit ? "in a pass or sub-pass" : "outside any pass",
            calls.empty() ? "no script call in its step" : calls.c_str());
    }
    return true;
}

bool LoadDraw(uintptr_t site) {
    if (static_cast<int32_t>(ExeDword(kObjBeginLoadCountRva)) <= 0) return false;
    Frame const* f = g_ctx != Ctx::None ? PlaceFrame() : nullptr;
    UObject* op = f && !f->muted && !(IsTop(f) && f->sequence) ? f->obj : nullptr;
    ++(op ? g_loadDraws.inCall : g_loadDraws.outside);
    ++g_loadDraws.sites[static_cast<uint32_t>(site)];
    if (g_loadDraws.world != g_w.number) g_loadDraws.world = g_w.number, g_loadDraws.logged.clear();
    if (g_loadDraws.logged.size() < 64 && g_loadDraws.logged.insert({op, static_cast<uint32_t>(site)}).second)
        Log("rec: a draw (site 0x%x) inside the object loader (depth %d, the async queue %d) in %s: the load's, each game's own",
            static_cast<uint32_t>(site), static_cast<int32_t>(ExeDword(kObjBeginLoadCountRva)), static_cast<int32_t>(ExeDword(kAsyncQueueCountRva)),
            op ? kismet::PathOf(op).c_str() : "no level op's call");
    return true;
}

bool AiDraw(uintptr_t site, Frame const* f) {
    size_t const from = f == &g_closed ? (g_frames.empty() ? 0 : g_frames.back().scriptDepth) : f->scriptDepth;
    if (size_t const at = AiCall(from)) {
        size_t const i = at - 1;
        UObject* o = g_calls[i].self;
        ++g_aiDraws;
        if (g_aiDrawsWorld != g_w.number) g_aiDrawsWorld = g_w.number, g_aiDrawsLogged.clear();
        UObject* op = f->obj;
        if (g_aiDrawsLogged.size() < 64 && g_aiDrawsLogged.insert(op).second) {
            UStruct* fn = g_calls[i].stack ? g_calls[i].stack->Node : nullptr;
            char const* cls = o->Class ? o->Class->Name.GetName() : nullptr;
            char const* name = fn ? fn->Name.GetName() : nullptr;
            Log("rec: the AI's or a bark's draw (site 0x%x) in %s, under %s's %s: each game's own", static_cast<uint32_t>(site),
                op ? kismet::PathOf(op).c_str() : "no op", cls ? cls : "?", name ? name : "?");
        }
        return true;
    }
    return false;
}

bool InDamageStep() {
    static UClass* const aoe = UBioSeqAct_AOECauseDamage::StaticClass();
    static UClass* const bio = UBioSeqAct_CauseDamage::StaticClass();
    static UClass* const engine = USeqAct_CauseDamage::StaticClass();
    auto damage = [](UObject* o) { return o && (o->IsA(aoe) || o->IsA(bio) || o->IsA(engine)); };
    if ((g_scriptOpen || NotifiedScriptRuns()) && damage(g_script.obj)) return true;
    for (auto it = g_frames.rbegin(); it != g_frames.rend(); ++it)
        if (damage(it->obj)) return true;
    return false;
}

bool RandomVariableDraw(uintptr_t rva) {
    return rva == 0x528f5f || rva == 0x528fc1 || rva == 0x528fd6;
}

bool InAiCommandStep() {
    static UClass* const classes[] = {UBioSeqAct_MoveToObject::StaticClass(),      UBioSeqAct_FireWeaponAt::StaticClass(),
                                      UBioSeqAct_UsePowerOn::StaticClass(),        UBioSeqAct_UseCover::StaticClass(),
                                      UBioSeqAct_ThrowGrenadeAt::StaticClass(),    UBioSeqAct_FollowSquadLeader::StaticClass(),
                                      UBioSeqAct_RandomWalk::StaticClass(),        UBioSeqAct_WalkWaypointSet::StaticClass(),
                                      UBioSeqAct_SarenUsePower::StaticClass(),     UBioSeqAct_TempLookAt::StaticClass(),
                                      UBioSeqAct_ResumeWalking::StaticClass()};
    auto command = [](UObject* o) {
        if (!o) return false;
        for (UClass* c : classes)
            if (c && o->IsA(c)) return true;
        return false;
    };
    if (g_scriptOpen && command(g_script.obj)) return true;
    for (auto it = g_frames.rbegin(); it != g_frames.rend(); ++it)
        if (command(it->obj)) return true;
    return false;
}

bool OnRand(uintptr_t callSiteRva, int* value) {
    if (AnimationDraw(callSiteRva) || TrackWorkDraw(callSiteRva) || RandomVariableDraw(callSiteRva) || LoadDraw(callSiteRva) || InDamageStep() ||
        InAiCommandStep() || net::ReplayingHostHit())
        return false;
    if (g_drawWatching && !AiCall(0)) g_drawSites.push_back(static_cast<uint32_t>(callSiteRva));
    if (g_ctx == Ctx::None || !g_ctxRecord || g_ctxFull || !value) return false;
    Frame const* f = PlaceFrame();
    if (!f || f->muted || (IsTop(f) && f->sequence)) return false;
    if (AiDraw(callSiteRva, f)) return false;
    if (!g_crtRand) return false;
    Cost cost;
    ObjInfo& info = *f->info;
    Touch(info);
    uint32_t n = 0;
    auto site = static_cast<uint32_t>(callSiteRva);
    auto it = std::find_if(info.draws.begin(), info.draws.end(), [&](auto const& d) { return d.first == site; });
    if (it == info.draws.end()) info.draws.push_back({site, 1});
    else n = it->second++;
    uint32_t host = 0;
    bool const replaying = Replaying();
    if (replaying && g_replay->Answer(f->obj, f->slot, f->j, R::DrawSource::NativeRand, site, nullptr, n, &host)) {
        *value = static_cast<int>(host);
    } else {
        *value = g_crtRand();
        if (replaying) LogDrawCalls(site, f);
    }
    AddInput(PlaceOf(*f), R::Draw{R::DrawSource::NativeRand, site, 0, n, static_cast<uint32_t>(*value), {}}, f->obj);
    return true;
}

void OnRandomVariable(UObject* variable, void* value) {
    if (g_ctx == Ctx::None || !g_ctxRecord || g_ctxFull || !variable || !value) return;
    Frame const* f = PlaceFrame();
    if (!f || f->muted) return;
    Cost cost;
    ObjInfo& vi = Info(variable);
    if (!(vi.flags & kLevelKismet)) return;
    Touch(vi);
    uint32_t n = vi.reads++;
    R::DrawSource source = vi.var == VarKind::Int ? R::DrawSource::RandomInt : R::DrawSource::RandomFloat;
    uint32_t host = 0;
    if (Replaying() && g_replay->Answer(f->obj, f->slot, f->j, source, 0, variable, n, &host)) memcpy(value, &host, sizeof host);
    uint32_t bits;
    memcpy(&bits, value, sizeof bits);
    AddInput(PlaceOf(*f), R::Draw{source, 0, InternOp(variable, vi), n, bits, {}}, f->obj);
}

FoundCounts g_found;
std::map<std::string, FoundCounts> g_foundBy;
bool g_foundEmptyBefore = false;

FoundCounts& Found() {
    return g_found;
}

FoundCounts& FoundOf(UObject* variable) {
    ObjInfo& vi = Info(variable);
    if (!vi.found) vi.found = &g_foundBy[kismet::PathOf(variable)];
    return *vi.found;
}

void LogFound(char const* what, FoundCounts const& c) {
    Log("findbytag%s%s reads=%u searches=%u answers=%u written=%u taken=%u late=%u unresolved=%u quiet=%u outsideNone=%u inLoad=%u deferred=%u", *what ? " " : "",
        what, c.reads, c.searches, c.answers, c.written, c.taken, c.late, c.unresolved, c.quiet, c.outsideNone, c.inLoad, c.deferred);
}

void FindByTagCommand(std::string const& arg) {
    if (arg.empty()) return LogFound("", g_found);
    bool any = false;
    for (auto const& [path, c] : g_foundBy)
        if (path.size() >= arg.size() && path.compare(path.size() - arg.size(), arg.size(), arg) == 0) any = true, LogFound(path.c_str(), c);
    if (!any) LogFound(arg.c_str(), FoundCounts{});
}

bool ComputedPerRead(UObject* v) {
    if (!v->IsA(UBioSeqVar_ObjectFindByTag::StaticClass())) return false;
    FString const& tag = static_cast<UBioSeqVar_ObjectFindByTag*>(v)->m_sObjectTagToFind;
    std::wstring_view const t(tag.Length() ? tag.Chars() : L"", tag.Length());
    auto is = [&](std::wstring_view name) { return t.size() == name.size() && !_wcsnicmp(t.data(), name.data(), name.size()); };
    return is(L"Speaker") || is(L"Listener") || is(L"Player");
}

bool FieldEmpty(UObject* v) {
    if (v->IsA(USeqVar_ObjectList::StaticClass())) return static_cast<USeqVar_ObjectList*>(v)->ObjList.Count() == 0;
    return static_cast<USeqVar_Object*>(v)->ObjValue == nullptr;
}

UObject** FieldRef(UObject* v, int index) {
    if (v->IsA(USeqVar_ObjectList::StaticClass())) {
        auto& list = static_cast<USeqVar_ObjectList*>(v)->ObjList;
        return index >= 0 && static_cast<unsigned>(index) < list.Count() ? &list.GetData()[index] : nullptr;
    }
    FString const& tag = static_cast<UBioSeqVar_ObjectFindByTag*>(v)->m_sObjectTagToFind;
    std::wstring_view const t(tag.Length() ? tag.Chars() : L"", tag.Length());
    bool const none = t.empty() || (t.size() == 4 && !_wcsnicmp(t.data(), L"None", 4));
    if (index != 0 || !GWorld || !*GWorld || none) return nullptr;
    return &static_cast<USeqVar_Object*>(v)->ObjValue;
}

void NoteNoneOutside(UObject* variable) {
    ++FoundOf(variable).outsideNone;
    if (g_found.outsideNone++ < 10) Log("lockstep: find-by-tag read outside a pass, None here: %s", kismet::PathOf(variable).c_str());
}

bool HeldDead(UObject* variable) {
    if (variable->IsA(USeqVar_ObjectList::StaticClass())) {
        auto const& list = static_cast<USeqVar_ObjectList*>(variable)->ObjList;
        for (unsigned k = 0; k < list.Count(); ++k)
            if (UObject* o = list.GetData()[k]; o && !levelstate::LiveHere(o)) return true;
        return false;
    }
    UObject* o = static_cast<USeqVar_Object*>(variable)->ObjValue;
    return o && !levelstate::LiveHere(o);
}

void RecordFound(UObject* variable, ObjInfo& vi, bool searched, bool member = false) {
    if (!g_recording || g_role == 2) return;
    if (g_w.inLoad && !Switched("a find-by-tag read")) return void(++g_found.inLoad);
    R::Value const local = ReadVariable(variable, Naming::Local);
    std::string encoding;
    R::AppendValue(encoding, local);
    uint32_t const hash = R::VariableHash(encoding);
    bool const attached = vi.foundAttaches != g_w.attachTotal + 1;
    bool const due = hash != vi.foundHash || (searched && !local.objects.empty()) || (attached && !HeldDead(variable));
    if (!due) return;
    if (g_ctx != Ctx::None && (!g_ctxRecord || g_ctxFull)) return;
    if (g_ctx == Ctx::None && g_pendingGap.event.Kept()) {
        auto const queued = std::find_if(g_foundDeferred.begin(), g_foundDeferred.end(), [&](DeferredFound const& d) { return d.variable.Is(variable); });
        if (queued == g_foundDeferred.end()) g_foundDeferred.push_back({variable, searched});
        else queued->searched |= searched;
        ++FoundOf(variable).deferred;
        if (g_found.deferred++ < 10)
            Log("rec: find-by-tag %s read while a gap event is pending: checked again at the event's finalization, recorded right after its item if due", kismet::PathOf(variable).c_str());
        return;
    }
    R::Draw item{};
    item.source = R::DrawSource::FindByTag;
    item.variable = InternOp(variable, vi);
    item.n = g_ctx != Ctx::None ? vi.reads - 1 : 0;
    item.answer = ReadVariable(variable, Naming::Ids);
    if (g_ctx != Ctx::None) {
        R::Place place{item.variable, R::Slot::Activated, 0, 0};
        CurrentPlace(place);
        if (AddInput(place, std::move(item), variable) < 0) return;
    } else if (member) {
        PushGap(std::move(item));
    } else {
        AddGap(std::move(item));
    }
    vi.foundHash = hash, vi.foundAttaches = g_w.attachTotal + 1;
    ++g_found.answers, ++FoundOf(variable).answers;
    if (!local.objects.empty() && vi.foundLines++ < 3)
        Log("rec: find-by-tag %s: an answer at %s %u of world %u", kismet::PathOf(variable).c_str(), g_ctx != Ctx::None ? "pass" : "gap", g_w.pass + (g_ctx == Ctx::None),
            g_w.number);
}

void RecordFoundOf(UObject* variable, bool searched, bool member) {
    RecordFound(variable, Info(variable), searched, member);
}

bool OnFindByTag(UObject* variable, int index, UObject*** answer) {
    if (!variable || !EngineReady()) return false;
    if (index != 0 && !variable->IsA(USeqVar_ObjectList::StaticClass())) return false;
    ObjInfo& vi = Info(variable);
    if (!(vi.flags & kLevelKismet) || ComputedPerRead(variable)) return false;
    if (index != 0) {
        if (!answer || !lockstep::Driven()) return false;
        *answer = FieldRef(variable, index);
        return true;
    }
    if (answer) {
        ++g_found.reads, ++FoundOf(variable).reads;
        if (!lockstep::Driven()) return g_foundEmptyBefore = FieldEmpty(variable), false;
        if (g_ctx != Ctx::None) {
            Touch(vi);
            uint32_t const n = vi.reads++;
            if (Replaying()) g_replay->FindByTag(variable, n);
        }
        if (g_ctx == Ctx::None) lockstep::GapEventAnswer(variable);
        *answer = FieldRef(variable, index);
        if (g_ctx == Ctx::None && (!*answer || !**answer)) NoteNoneOutside(variable);
        return true;
    }
    bool const searched = std::exchange(g_foundEmptyBefore, false);
    if (searched && net::ClientInSession()) ++g_found.searches, ++FoundOf(variable).searches;
    if (g_ctx != Ctx::None) Touch(vi), ++vi.reads;
    RecordFound(variable, vi, searched);
    return false;
}

void OnConversation(UObject* conversation, UObject* owner, UObject* target, MECoopConversationPhase phase, bool allowed) {
    if (phase != MECoopConversationPhase::BeforeStart || !EngineReady()) return;
    Cost cost;
    if (g_ctx == Ctx::None) {
        ++g_x1.convOutside;
        return;
    }
    if (InEffectFrame()) EffectReach("the start of " + kismet::PathOf(conversation));
    if (!g_ctxRecord || g_ctxFull) return;
    AddTrace(R::Conversation{NameOf(conversation, Naming::Paths), NameOf(owner, Naming::Paths), NameOf(target, Naming::Paths), 0, allowed});
}

struct EndBetween {
    uint32_t world = 0, afterPass = 0;
    bool known = false;
} g_endBetween;

struct HostCall {
    uint32_t world = 0, gap = 0;
    int64_t from = -1;
} g_hostCall;
bool InHostCall() { return g_hostCall.from >= 0; }
unsigned g_hostCallLines = 0;

enum class ConvSite : uint8_t { None, D1, D2, D3, D4, P1, P2, P3, P4 };
ConvSite ClassifyConvTest(uintptr_t inner, uintptr_t next) {
    switch (inner) {
        case 0xc86e28: return ConvSite::D1;
        case 0xc7f3b5: return ConvSite::D2;
        case 0xc7d254: return next == 0xc7e402 ? ConvSite::D3 : next == 0xc8355b ? ConvSite::P1 : next == 0xc84b2f ? ConvSite::P2 : next == 0xc86c0c ? ConvSite::P3 : ConvSite::None;
        case 0xc7c8c7: return next == 0xc7de81 ? ConvSite::D4 : next == 0xc8365e ? ConvSite::P4 : ConvSite::None;
        default: return ConvSite::None;
    }
}

uint32_t ConvTestKey(ConvSite site, int32_t isEntry, int32_t index) {
    return static_cast<uint32_t>(site) | (isEntry ? 0x80u : 0u) | (static_cast<uint32_t>(index & 0xffffff) << 8);
}

uint32_t g_convCallN = 0;
std::map<std::pair<UObject*, int32_t>, uint32_t> g_replyAnswers;
struct ConvTestCounts {
    unsigned host = 0, answered = 0, differed = 0, queued = 0, own = 0, unknownSite = 0;
} g_conv;

bool OnConversationTest(UObject* conversation, int32_t isEntry, int32_t index, uint32_t own, uint32_t* answer) {
    if (!conversation || !EngineReady()) return false;
    void* frames[12];
    USHORT const count = RtlCaptureStackBackTrace(1, 12, frames, nullptr);
    uintptr_t exe[2] = {};
    int found = 0;
    for (USHORT i = 0; i < count && found < 2; ++i) {
        auto a = reinterpret_cast<uintptr_t>(frames[i]);
        if (g_mod.Has(a) || g_loader.Has(a)) continue;
        if (g_exe.Has(a)) exe[found++] = a - g_exe.base;
    }
    ConvSite site = ClassifyConvTest(exe[0], exe[1]);
    if (site == ConvSite::None) {
        if (g_conv.unknownSite++ < 5)
            Log("rec: WARNING a conversation test from an unknown pair (0x%llx, 0x%llx): taken as a decision", static_cast<unsigned long long>(exe[0]),
                static_cast<unsigned long long>(exe[1]));
        site = ConvSite::D1;
    }
    bool const decision = site <= ConvSite::D4;
    uint32_t const key = ConvTestKey(site, isEntry, index);
    if (site == ConvSite::D1) g_replyAnswers.clear();
    auto differs = [&](uint32_t host) {
        if (host != own)
            counters::Add("rec: the host's conversation test differed from ours:", "site " + std::to_string(static_cast<int>(site)) + ", " +
                          (isEntry ? "entry " : "reply ") + std::to_string(index) + " of " + kismet::PathOf(conversation));
        if (host != own && g_conv.differed++ < 20)
            Log("rec: the host's conversation test differed from ours: site %d, %s %d of %s: the host's %u, ours %u", static_cast<int>(site),
                isEntry ? "entry" : "reply", index, kismet::PathOf(conversation).c_str(), host, own);
    };
    if (!Replaying() && !lockstep::Driven()) {
        if (!decision || !g_recording) return false;
        if (g_ctx != Ctx::None) {
            if (!g_ctxRecord || g_ctxFull) return false;
            Frame const* f = PlaceFrame();
            if (!f || f->muted) return false;
            ObjInfo& info = *f->info;
            uint32_t n = 0;
            uint32_t const site32 = 0xC0000000u | key;
            auto it = std::find_if(info.draws.begin(), info.draws.end(), [&](auto const& d) { return d.first == site32; });
            if (it == info.draws.end()) info.draws.push_back({site32, 1});
            else n = it->second++;
            AddInput(PlaceOf(*f), R::Draw{R::DrawSource::ConvTest, key, 0, n, own, {}}, f->obj);
        } else if (g_hostCall.from >= 0) {
            AddGap(R::Draw{R::DrawSource::ConvTest, key, 0, g_convCallN++, own, {}});
        } else if (g_conv.host++ < 5) {
            Log("rec: WARNING a conversation decision (site %d) outside a pass and a transition's call: not recorded", static_cast<int>(site));
        }
        return false;
    }
    if (!decision) {
        if (site != ConvSite::P4 || isEntry) return false;
        auto it = g_replyAnswers.find({conversation, index});
        if (it == g_replyAnswers.end()) return false;
        *answer = it->second;
        return true;
    }
    uint32_t host = 0;
    bool have = false;
    if (Replaying()) {
        Frame const* f = PlaceFrame();
        if (f && !f->muted) {
            ObjInfo& info = *f->info;
            uint32_t n = 0;
            uint32_t const site32 = 0xC0000000u | key;
            auto it = std::find_if(info.draws.begin(), info.draws.end(), [&](auto const& d) { return d.first == site32; });
            if (it == info.draws.end()) info.draws.push_back({site32, 1});
            else n = it->second++;
            have = g_replay->Answer(f->obj, f->slot, f->j, R::DrawSource::ConvTest, key, nullptr, n, &host);
            if (g_ctxRecord && !g_ctxFull) AddInput(PlaceOf(*f), R::Draw{R::DrawSource::ConvTest, key, 0, n, have ? host : own, {}}, f->obj);
        }
    } else {
        int const taken = lockstep::TakeConvTest(key, &host);
        if (taken == 1) have = true;
        else if (taken == 0) net::Diverged("a conversation decision outside a replayed pass and a performed transition");
    }
    if (!have) return ++g_conv.own, false;
    ++g_conv.answered;
    differs(host);
    if (site == ConvSite::D4 && !isEntry) g_replyAnswers[{conversation, index}] = host;
    *answer = host;
    return true;
}

constexpr uint32_t kPlayerClearSite = 0xB0000000u;

bool OnPlayerClear(uint32_t own, uint32_t* answer) {
    if (!EngineReady()) return false;
    if (g_clear.loggedWorld != g_w.number) g_clear.loggedWorld = g_w.number, g_clear.logged = 0;
    auto nth = [](ObjInfo& info) {
        auto it = std::find_if(info.draws.begin(), info.draws.end(), [](auto const& d) { return d.first == kPlayerClearSite; });
        if (it == info.draws.end()) return info.draws.push_back({kPlayerClearSite, 1}), 0u;
        return it->second++;
    };
    if (!Replaying() && !lockstep::Driven()) {
        if (!g_recording) return false;
        Frame const* f = g_ctx != Ctx::None && g_ctxRecord && !g_ctxFull ? CallPlaceFrame() : nullptr;
        if (!f || f->muted) {
            ++g_clear.outside;
            if (g_clear.logged++ < 5)
                Log("rec: the player's clear (bIsPlayer %u) outside a recorded frame (%s): not recorded; the share counts its reset if it makes one",
                    own, g_ctx == Ctx::None ? (g_hostCall.from >= 0 ? "a transition's call" : "between passes")
                    : !g_ctxRecord || g_ctxFull ? "a pass not recorded" : f ? "a muted frame" : "no op frame");
            return false;
        }
        uint32_t const n = nth(*f->info);
        AddInput(PlaceOf(*f), R::Draw{R::DrawSource::PlayerClear, 0, 0, n, own, {}}, f->obj);
        ++g_clear.recorded;
        if (g_clear.logged++ < 5) Log("rec: the player's clear in %s (n %u): bIsPlayer %u recorded", kismet::PathOf(f->obj).c_str(), n, own);
        return false;
    }
    Frame const* f = Replaying() ? CallPlaceFrame() : nullptr;
    if (!f || f->muted) {
        ++g_clear.notReplaying;
        if (g_clear.logged++ < 5)
            Log("rec: the player's clear (bIsPlayer %u) outside a replayed unit's op frame (%s): nothing asked; our counters are our own there",
                own, !Replaying() ? "not replaying" : f ? "a muted frame" : "no op frame");
        return false;
    }
    uint32_t const n = nth(*f->info);
    uint32_t host = 0;
    bool const have = g_replay->Answer(f->obj, f->slot, f->j, R::DrawSource::PlayerClear, 0, nullptr, n, &host);
    if (g_ctxRecord && !g_ctxFull) AddInput(PlaceOf(*f), R::Draw{R::DrawSource::PlayerClear, 0, 0, n, have ? host : own, {}}, f->obj);
    if (!have) return ++g_clear.own, false;
    ++g_clear.answered;
    if (g_clear.logged++ < 5)
        Log("rec: the player's clear in %s (n %u): the host's bIsPlayer %u, ours %u", kismet::PathOf(f->obj).c_str(), n, host, own);
    *answer = host;
    return true;
}

void OnPlayerReset() {
    if (!EngineReady() || !g_recording || g_w.inLoad || Replaying() || lockstep::Driven()) return;
    if (g_ctx != Ctx::None || g_hostCall.from >= 0) return;
    if (g_clear.loggedWorld != g_w.number) g_clear.loggedWorld = g_w.number, g_clear.logged = 0;
    AddGap(R::Draw{R::DrawSource::PlayerClear, 0, 0, 0, 1, {}});
    ++g_clear.resets;
    if (g_clear.logged++ < 5)
        Log("rec: our player's input reset between passes (its restart): a gap item in gap %u of world %u, followed there by player 2", g_w.pass + 1,
            g_w.number);
}

void OnPictureClear(UObject* op, uint32_t own) {
    if (!EngineReady()) return;
    if (g_clear.loggedWorld != g_w.number) g_clear.loggedWorld = g_w.number, g_clear.logged = 0;
    ++g_clear.picture;
    if (g_clear.logged++ < 5)
        Log("rec: the player's clear (bIsPlayer %u) in %s's picture: the picture's; the host's, if it made one, comes at its update's return", own,
            op ? kismet::PathOf(op).c_str() : "?");
}

void OnClearAtReturn(UObject* op, uint32_t n) {
    ++g_clear.atReturn, ++g_clear.answered;
    if (!op) return;
    ObjInfo& info = Info(op);
    auto it = std::find_if(info.draws.begin(), info.draws.end(), [](auto const& d) { return d.first == kPlayerClearSite; });
    if (it == info.draws.end()) info.draws.push_back({kPlayerClearSite, n + 1});
    else it->second = std::max(it->second, n + 1);
}

constexpr uint32_t kStartCheckSite = 0xB1000000u;
unsigned g_testStartRefuse = 0;

void SetTestStartRefuse(unsigned n) {
    g_testStartRefuse = n;
    Log("net test: the next %u conversation starts' player checks refuse here", n);
}

bool OnStartCheck(UObject* behavior, bool before, uint32_t* answer) {
    if (!EngineReady() || !answer) return false;
    if (g_startCheck.loggedWorld != g_w.number) g_startCheck.loggedWorld = g_w.number, g_startCheck.logged = 0;
    auto nth = [](ObjInfo& info) {
        auto it = std::find_if(info.draws.begin(), info.draws.end(), [](auto const& d) { return d.first == kStartCheckSite; });
        if (it == info.draws.end()) return info.draws.push_back({kStartCheckSite, 1}), 0u;
        return it->second++;
    };
    if (!Replaying() && !lockstep::Driven()) {
        if (!g_recording || (before && !g_testStartRefuse)) return false;
        bool const planted = before;
        if (planted) {
            --g_testStartRefuse, *answer = 0;
            Log("net test: a conversation start's player check refused here without the game's own (%u more)", g_testStartRefuse);
        }
        Frame const* f = g_ctx != Ctx::None && g_ctxRecord && !g_ctxFull ? PlaceFrame() : nullptr;
        if (!f || f->muted) {
            ++g_startCheck.outside;
            if (g_startCheck.logged < 40 && g_startCheck.logged++ < 5)
                Log("rec: WARNING a conversation start's player check (%u) outside a recorded frame (%s): not recorded", *answer,
                    g_ctx == Ctx::None ? "between passes" : !g_ctxRecord || g_ctxFull ? "a pass not recorded" : f ? "a muted frame" : "no op frame");
            return planted;
        }
        uint32_t const n = nth(*f->info);
        AddInput(PlaceOf(*f), R::Draw{R::DrawSource::StartCheck, 0, 0, n, *answer ? 1u : 0u, {}}, f->obj);
        ++g_startCheck.recorded;
        if (!*answer) ++g_startCheck.refused;
        if (g_startCheck.logged < 40 && (g_startCheck.logged < 5 || !*answer))
            ++g_startCheck.logged, Log("rec: the conversation start's player check in %s (n %u): %s, recorded", kismet::PathOf(f->obj).c_str(), n,
                                       *answer ? "released" : "refused (the start waits)");
        return planted;
    }
    if (!before || !Replaying()) return false;
    Frame const* f = PlaceFrame();
    if (!f || f->muted) return false;
    uint32_t const n = nth(*f->info);
    uint32_t host = 0;
    if (!g_replay->Answer(f->obj, f->slot, f->j, R::DrawSource::StartCheck, 0, nullptr, n, &host)) return ++g_startCheck.own, false;
    if (g_ctxRecord && !g_ctxFull) AddInput(PlaceOf(*f), R::Draw{R::DrawSource::StartCheck, 0, 0, n, host, {}}, f->obj);
    ++g_startCheck.answered;
    if (g_startCheck.logged < 40 && (g_startCheck.logged < 5 || !host))
        ++g_startCheck.logged, Log("rec: the conversation start's player check in %s (n %u): the host's %s taken", kismet::PathOf(f->obj).c_str(), n,
                                   host ? "release" : "refusal (the start waits)");
    *answer = host;
    (void)behavior;
    return true;
}

constexpr uint32_t kHackOwnerSite = 0xB3000000u;
struct {
    unsigned recorded = 0, outside = 0, answered = 0, own = 0;
    uint32_t loggedWorld = 0;
    unsigned logged = 0;
} g_hackOwner;

bool HackStepStart(Frame const* f) {
    return f && !f->muted && f->obj && f->obj->IsA(UBioSeqAct_SkillGame::StaticClass()) && f->slot == rec::Slot::Activated;
}

HackOwnerAsk OnHackOwner(uint32_t* value, UObject** step, HackOwnerAnswer hostAnswer, void* ctx) {
    if (!EngineReady() || !value) return HackOwnerAsk::NoPlace;
    if (g_hackOwner.loggedWorld != g_w.number) g_hackOwner.loggedWorld = g_w.number, g_hackOwner.logged = 0;
    auto nth = [](ObjInfo& info) {
        auto it = std::find_if(info.draws.begin(), info.draws.end(), [](auto const& d) { return d.first == kHackOwnerSite; });
        if (it == info.draws.end()) return info.draws.push_back({kHackOwnerSite, 1}), 0u;
        return it->second++;
    };
    if (!Replaying() && !lockstep::Driven()) {
        if (!g_recording) return HackOwnerAsk::NoPlace;
        Frame const* f = g_ctx != Ctx::None && g_ctxRecord && !g_ctxFull ? PlaceFrame() : nullptr;
        if (!HackStepStart(f)) {
            ++g_hackOwner.outside;
            if (f && f->obj && f->obj->IsA(UBioSeqAct_SkillGame::StaticClass()) && g_hackOwner.logged++ < 20)
                Log("rec: WARNING a mission hack's ShowSkillGame in %s outside its Activated (slot %u, %s): its owner not recorded",
                    kismet::PathOf(f->obj).c_str(), static_cast<unsigned>(f->slot), f->muted ? "a muted frame" : "its frame");
            return HackOwnerAsk::NoPlace;
        }
        uint32_t const n = nth(*f->info);
        if (hostAnswer) *value = hostAnswer(f->obj, ctx);
        AddInput(PlaceOf(*f), R::Draw{R::DrawSource::HackOwner, 0, 0, n, *value, {}}, f->obj);
        ++g_hackOwner.recorded;
        if (step) *step = f->obj;
        R::HackOwnerOf const o(*value);
        if (o.slot)
            Log("rec: a mission hack's start in %s (n %u): the hack is the partner's (its use %u), recorded for slot %d; %s", kismet::PathOf(f->obj).c_str(), n,
                o.interaction, o.slot, o.paused ? "the paused form (a story countdown runs)" : "a personal hack");
        else
            Log("rec: a mission hack's start in %s (n %u): the hack is the host's player's, recorded; %s", kismet::PathOf(f->obj).c_str(), n,
                o.paused ? "the paused form (a story countdown runs)" : "a personal hack");
        return HackOwnerAsk::Recorded;
    }
    if (!Replaying()) return HackOwnerAsk::NoPlace;
    Frame const* f = PlaceFrame();
    if (!HackStepStart(f)) {
        if (f && f->obj && f->obj->IsA(UBioSeqAct_SkillGame::StaticClass())) {
            if (step) *step = f->obj;
            ++g_hackOwner.own;
            if (g_hackOwner.logged++ < 20)
                Log("rec: WARNING a mission hack's ShowSkillGame in %s outside its Activated in our replay (slot %u, %s): no place for the host's "
                    "answer",
                    kismet::PathOf(f->obj).c_str(), static_cast<unsigned>(f->slot), f->muted ? "a muted frame" : "its frame");
            net::Diverged("a mission hack's start outside its step's Activated in our replay");
            return HackOwnerAsk::NoAnswer;
        }
        return HackOwnerAsk::NoPlace;
    }
    if (step) *step = f->obj;
    uint32_t const n = nth(*f->info);
    uint32_t host = 0;
    if (!g_replay->Answer(f->obj, f->slot, f->j, R::DrawSource::HackOwner, 0, nullptr, n, &host)) return ++g_hackOwner.own, HackOwnerAsk::NoAnswer;
    if (g_ctxRecord && !g_ctxFull) AddInput(PlaceOf(*f), R::Draw{R::DrawSource::HackOwner, 0, 0, n, host, {}}, f->obj);
    ++g_hackOwner.answered;
    R::HackOwnerOf const o(host);
    if (o.slot && o.slot == net::OwnSlot())
        Log("rec: a mission hack's start in %s (n %u): the host's answer taken: the hack is ours (player %d's, our use %u); %s", kismet::PathOf(f->obj).c_str(), n,
            o.slot + 1, o.interaction, o.paused ? "the paused form (a story countdown runs)" : "a personal hack");
    else if (o.slot)
        Log("rec: a mission hack's start in %s (n %u): the host's answer taken: the hack is the other player's (slot %d, its use %u); %s",
            kismet::PathOf(f->obj).c_str(), n, o.slot, o.interaction, o.paused ? "the paused form (a story countdown runs)" : "a personal hack");
    else
        Log("rec: a mission hack's start in %s (n %u): the host's answer taken: the hack is the host's player's; %s", kismet::PathOf(f->obj).c_str(), n,
            o.paused ? "the paused form" : "a personal hack");
    *value = host;
    return HackOwnerAsk::Answered;
}

constexpr uint32_t kLootOwnerSite = 0xB6000000u;

bool LootStepStart(Frame const* f) {
    return f && !f->muted && f->obj && f->obj->IsA(UBioSeqAct_PopupLootGui::StaticClass()) &&
           (f->slot == rec::Slot::Activated || f->slot == rec::Slot::Script);
}

LootOwnerAsk OnLootOwner(uint32_t* value, std::string* object, UObject** step, LootOwnerAnswer hostAnswer) {
    if (!EngineReady() || !value || !object) return LootOwnerAsk::NoPlace;
    auto nth = [](ObjInfo& info) {
        auto it = std::find_if(info.draws.begin(), info.draws.end(), [](auto const& d) { return d.first == kLootOwnerSite; });
        if (it == info.draws.end()) return info.draws.push_back({kLootOwnerSite, 1}), 0u;
        return it->second++;
    };
    bool const replay = Replaying();
    if (!replay && (lockstep::Driven() || !g_recording || g_ctx == Ctx::None || !g_ctxRecord || g_ctxFull)) {
        Log("rec: a loot screen's owner with no place: recording %d, context %d, record %d, full %d", g_recording ? 1 : 0, static_cast<int>(g_ctx),
            g_ctxRecord ? 1 : 0, g_ctxFull ? 1 : 0);
        return LootOwnerAsk::NoPlace;
    }
    Frame const* f = PlaceFrame();
    if (!LootStepStart(f)) {
        Log("rec: a loot screen's owner with no place: the frame %s, slot %u, muted %d, frames %zu", f && f->obj ? kismet::PathOf(f->obj).c_str() : "none",
            f ? static_cast<unsigned>(f->slot) : 0u, f && f->muted ? 1 : 0, g_frames.size());
        return LootOwnerAsk::NoPlace;
    }
    if (step) *step = f->obj;
    uint32_t const n = nth(*f->info);
    if (!replay) {
        *value = hostAnswer ? hostAnswer(f->obj, object) : R::kLootOwnerShared;
        R::Value answer;
        if (*value != R::kLootOwnerShared) answer.kind = R::ValueKind::String, answer.text = *object;
        AddInput(PlaceOf(*f), R::Draw{R::DrawSource::LootOwner, 0, 0, n, *value, answer}, f->obj);
        if (*value != R::kLootOwnerShared)
            Log("rec: a loot screen's owner in %s (n %u): %s (use %u), over %s's list, recorded", kismet::PathOf(f->obj).c_str(), n,
                R::LootOwnerOf(*value) == R::kLootOwnerHost ? "the host's player's own" : R::LootOwnerSlot(*value) == 2 ? "player 3's own" : "player 2's own",
                R::LootOwnerInteraction(*value), object->c_str());
        return LootOwnerAsk::Recorded;
    }
    uint32_t host = 0;
    R::Value answer;
    if (!g_replay->Answer(f->obj, f->slot, f->j, R::DrawSource::LootOwner, 0, nullptr, n, &host, &answer)) return LootOwnerAsk::NoAnswer;
    if (g_ctxRecord && !g_ctxFull) AddInput(PlaceOf(*f), R::Draw{R::DrawSource::LootOwner, 0, 0, n, host, answer}, f->obj);
    *value = host;
    *object = answer.kind == R::ValueKind::String ? answer.text : std::string();
    if (host != R::kLootOwnerShared)
        Log("rec: a loot screen's owner in %s (n %u): the host's answer taken: %s (use %u), over %s's list", kismet::PathOf(f->obj).c_str(), n,
            R::LootOwnerOf(host) == R::kLootOwnerHost             ? "the host's player's own"
            : R::LootOwnerSlot(host) == net::OwnSlot()            ? "ours"
            : R::LootOwnerSlot(host) == 2                          ? "the other player's (player 3's)"
                                                                   : "the other player's (player 2's)",
            R::LootOwnerInteraction(host), object->c_str());
    return LootOwnerAsk::Answered;
}

constexpr uint32_t kTutorialGateSite = 0xB7000000u;

bool TutorialStepStart(Frame const* f) {
    return f && !f->muted && f->obj &&
           (f->obj->IsA(UBioSeqAct_ShowTutorial::StaticClass()) || f->obj->IsA(UBioSeqAct_ShowLatentTutorial::StaticClass())) &&
           (f->slot == rec::Slot::Activated || f->slot == rec::Slot::Script);
}

struct {
    unsigned recorded = 0, answered = 0, outside = 0, logged = 0;
} g_tutorialGate;

TutorialGateAsk OnTutorialGate(int32_t* option) {
    if (!EngineReady() || !option) return TutorialGateAsk::NoPlace;
    auto nth = [](ObjInfo& info) {
        auto it = std::find_if(info.draws.begin(), info.draws.end(), [](auto const& d) { return d.first == kTutorialGateSite; });
        if (it == info.draws.end()) return info.draws.push_back({kTutorialGateSite, 1}), 0u;
        return it->second++;
    };
    bool const replay = Replaying();
    bool const player = !replay && (lockstep::Driven() || net::ClientInSession());
    Frame const* f = replay || (!player && g_recording && g_ctx != Ctx::None && g_ctxRecord && !g_ctxFull) ? PlaceFrame() : nullptr;
    if (!TutorialStepStart(f)) {
        if (!player && !replay) {
            Frame const* g = g_ctx != Ctx::None ? PlaceFrame() : nullptr;
            if (g && !g->muted && g->obj && (g->obj->IsA(UBioSeqAct_ShowTutorial::StaticClass()) || g->obj->IsA(UBioSeqAct_ShowLatentTutorial::StaticClass())) &&
                g_tutorialGate.logged++ < 20)
                Log("rec: WARNING a tutorial step's gate in %s with no place: recording %d, record %d, full %d (slot %u): the players get no answer",
                    kismet::PathOf(g->obj).c_str(), g_recording ? 1 : 0, g_ctxRecord ? 1 : 0, g_ctxFull ? 1 : 0, static_cast<unsigned>(g->slot));
            return TutorialGateAsk::NoPlace;
        }
        ++g_tutorialGate.outside;
        if (g_tutorialGate.logged++ < 20)
            Log("rec: WARNING a tutorial's option read on a player outside a replayed tutorial step (frame %s, slot %u, %s): no host's answer, off",
                f && f->obj ? kismet::PathOf(f->obj).c_str() : "none", f ? static_cast<unsigned>(f->slot) : 0u, replay ? "replaying" : "not replaying");
        net::Diverged("a tutorial's option read on a player outside a replayed tutorial step");
        return TutorialGateAsk::NoAnswer;
    }
    uint32_t const n = nth(*f->info);
    if (!replay) {
        uint32_t const value = *option == 1 ? 1u : 0u;
        AddInput(PlaceOf(*f), R::Draw{R::DrawSource::TutorialGate, 0, 0, n, value, {}}, f->obj);
        ++g_tutorialGate.recorded;
        Log("rec: a tutorial step's gate in %s (n %u): the tutorials option reads %s here, recorded for the players", kismet::PathOf(f->obj).c_str(), n,
            value ? "on" : "off");
        return TutorialGateAsk::Recorded;
    }
    uint32_t host = 0;
    if (!g_replay->Answer(f->obj, f->slot, f->j, R::DrawSource::TutorialGate, 0, nullptr, n, &host)) return TutorialGateAsk::NoAnswer;
    if (g_ctxRecord && !g_ctxFull) AddInput(PlaceOf(*f), R::Draw{R::DrawSource::TutorialGate, 0, 0, n, host, {}}, f->obj);
    ++g_tutorialGate.answered;
    Log("rec: a tutorial step's gate in %s (n %u): the host's answer taken: %s (our profile's own %d, not used)", kismet::PathOf(f->obj).c_str(), n,
        host ? "on" : "off", *option);
    *option = host ? 1 : 0;
    return TutorialGateAsk::Answered;
}

constexpr uint32_t kTimerClockSite = 0xB4000000u;
TimerClockAsk OnTimerClock(UObject* op, uint32_t* flags, R::Value* clock) {
    if (!EngineReady() || !op || !flags || !clock) return TimerClockAsk::NoPlace;
    auto nth = [](ObjInfo& info) {
        auto it = std::find_if(info.draws.begin(), info.draws.end(), [](auto const& d) { return d.first == kTimerClockSite; });
        if (it == info.draws.end()) return info.draws.push_back({kTimerClockSite, 1}), 0u;
        return it->second++;
    };
    bool const replay = Replaying();
    if (!replay && lockstep::Driven()) return TimerClockAsk::NoPlace;
    if (!replay && (!g_recording || g_ctx == Ctx::None || !g_ctxRecord || g_ctxFull)) return TimerClockAsk::NoPlace;
    Frame const* f = PlaceFrame();
    if (!f || f->muted || f->obj != op || f->slot != rec::Slot::Update) return TimerClockAsk::NoPlace;
    uint32_t const n = nth(*f->info);
    if (!replay) {
        AddInput(PlaceOf(*f), R::Draw{R::DrawSource::TimerClock, 0, 0, n, *flags, *clock}, f->obj);
        return TimerClockAsk::Recorded;
    }
    uint32_t host = 0;
    R::Value answer;
    if (!g_replay->Answer(f->obj, f->slot, f->j, R::DrawSource::TimerClock, 0, nullptr, n, &host, &answer)) return TimerClockAsk::NoAnswer;
    if (g_ctxRecord && !g_ctxFull) AddInput(PlaceOf(*f), R::Draw{R::DrawSource::TimerClock, 0, 0, n, host, answer}, f->obj);
    *flags = host, *clock = answer;
    return TimerClockAsk::Answered;
}

Frame const* FactoryUpdate(UObject* op) {
    if (g_ctx == Ctx::None || g_frames.empty() || g_overflow) return nullptr;
    Frame const& f = g_frames.back();
    return !f.muted && !f.sequence && f.obj == op && f.slot == rec::Slot::Update ? &f : nullptr;
}

constexpr uint32_t kFactoryTrySite = 0xB5000000u;
FactoryTryAsk OnFactoryTry(UObject* op, FactoryTry* t) {
    if (!EngineReady() || !op || !t) return FactoryTryAsk::NoPlace;
    bool const replay = Replaying();
    if (!replay && (lockstep::Driven() || !g_recording || !g_ctxRecord || g_ctxFull)) return FactoryTryAsk::NoPlace;
    Frame const* f = FactoryUpdate(op);
    if (!f) return FactoryTryAsk::NoPlace;
    auto& draws = f->info->draws;
    auto it = std::find_if(draws.begin(), draws.end(), [](auto const& d) { return d.first == kFactoryTrySite; });
    if (it == draws.end()) draws.push_back({kFactoryTrySite, 1}), t->n = 0;
    else t->n = it->second++;
    t->inputs = Inputs().size(), t->draws = draws;
    if (!replay) return FactoryTryAsk::Record;
    uint32_t host = 0;
    if (!g_replay->Answer(op, f->slot, f->j, R::DrawSource::FactoryTry, 0, nullptr, t->n, &host)) return FactoryTryAsk::NoAnswer;
    t->made = host != 0;
    return FactoryTryAsk::Answered;
}

void FactoryTried(UObject* op, FactoryTry const& t, bool made) {
    Frame const* f = FactoryUpdate(op);
    if (!f || !g_ctxRecord || g_ctxFull) return;
    auto& inputs = Inputs();
    if (!made && inputs.size() > t.inputs) {
        if (std::all_of(inputs.begin() + static_cast<ptrdiff_t>(t.inputs), inputs.end(), [](R::Placed const& p) { return std::holds_alternative<R::Draw>(p.input); })) {
            inputs.erase(inputs.begin() + static_cast<ptrdiff_t>(t.inputs), inputs.end());
            f->info->draws = t.draws;
        } else {
            Log("rec: WARNING the actor factory %s's refused try recorded more than draws: they stay", kismet::PathOf(op).c_str());
        }
    }
    AddInput(PlaceOf(*f), R::Draw{R::DrawSource::FactoryTry, 0, 0, t.n, made ? 1u : 0u, {}}, op);
}

constexpr uint32_t kSeatSite = 0xB2000000u;
struct {
    unsigned recorded = 0, outside = 0, answered = 0, own = 0;
    uint32_t loggedWorld = 0;
    unsigned logged = 0;
} g_seat;

bool SeatAnswerAt(UObject* op, uint32_t kind, uint32_t* value) {
    return Replaying() && op && value && g_replay->SeatPending(op, kind, value);
}

SeatAsk OnSeat(uint32_t kind, bool before, uint32_t* value, UObject* car, std::vector<float>* places) {
    if (!EngineReady() || !value || (kind != 1 && kind != 2)) return SeatAsk::NoPlace;
    if (g_seat.loggedWorld != g_w.number) g_seat.loggedWorld = g_w.number, g_seat.logged = 0;
    auto nth = [kind](ObjInfo& info) {
        uint32_t const site = kSeatSite + kind;
        auto it = std::find_if(info.draws.begin(), info.draws.end(), [site](auto const& d) { return d.first == site; });
        if (it == info.draws.end()) return info.draws.push_back({site, 1}), 0u;
        return it->second++;
    };
    char const* const what = kind == 1 ? "enter" : "exit";
    if (!Replaying() && !lockstep::Driven()) {
        if (!g_recording || before || g_role == 2) return SeatAsk::NoPlace;
        R::Value answer;
        if (kind == 2 && places && !places->empty()) {
            answer.kind = R::ValueKind::VectorList;
            for (float f : *places) answer.vecs.push_back(Bits(f));
        } else {
            answer.kind = R::ValueKind::Object;
            if (car) answer.objects.push_back(NameOf(car));
        }
        if (g_ctx == Ctx::None) {
            if (g_w.inLoad && !Switched("a seat change")) return ++g_seat.outside, SeatAsk::NoPlace;
            EnsureWorld();
            AddGap(R::Draw{R::DrawSource::Seat, kind, 0, 0, *value, std::move(answer)});
            ++g_seat.recorded;
            if (g_seat.logged++ < 20)
                Log("rec: the seat slot's %s between passes: result %u, bForceExit %u, its Draw item in gap %u of world %u", what, *value & 1u,
                    (*value >> 1) & 1u, g_w.pass + 1, g_w.number);
            return SeatAsk::Gap;
        }
        Frame const* f = g_ctxRecord && !g_ctxFull ? PlaceFrame() : nullptr;
        if (!f || f->muted) {
            ++g_seat.outside;
            return SeatAsk::NoPlace;
        }
        uint32_t const n = nth(*f->info);
        AddInput(PlaceOf(*f), R::Draw{R::DrawSource::Seat, kind, 0, n, *value, std::move(answer)}, f->obj);
        ++g_seat.recorded;
        if (g_seat.logged++ < 20)
            Log("rec: the seat slot's %s in %s (n %u): result %u, bForceExit %u, recorded", what, kismet::PathOf(f->obj).c_str(), n, *value & 1u,
                (*value >> 1) & 1u);
        return SeatAsk::Recorded;
    }
    if (places) places->clear();
    if (!before || !Replaying()) return SeatAsk::NoPlace;
    Frame const* f = PlaceFrame();
    if (!f || f->muted) return SeatAsk::NoPlace;
    uint32_t const n = nth(*f->info);
    uint32_t host = 0;
    R::Value answer;
    if (!g_replay->Answer(f->obj, f->slot, f->j, R::DrawSource::Seat, kind, nullptr, n, &host, &answer)) return ++g_seat.own, SeatAsk::NoAnswer;
    if (answer.kind == R::ValueKind::VectorList && places) {
        if (answer.vecs.size() % 3) {
            Log("rec: WARNING the host's seat %s in %s (n %u): its placements' list of %zu words isn't whole centres", what, kismet::PathOf(f->obj).c_str(), n,
                answer.vecs.size());
            net::Diverged("the host's seat placements not whole centres");
        } else {
            for (uint32_t b : answer.vecs) places->push_back(FloatOf(b));
        }
    }
    if (g_ctxRecord && !g_ctxFull) AddInput(PlaceOf(*f), R::Draw{R::DrawSource::Seat, kind, 0, n, host, {}}, f->obj);
    ++g_seat.answered;
    if (g_seat.logged++ < 20)
        Log("rec: the seat slot's %s in %s (n %u): the host's result %u, bForceExit %u taken", what, kismet::PathOf(f->obj).c_str(), n, host & 1u,
            (host >> 1) & 1u);
    *value = host;
    return SeatAsk::Answered;
}

bool BeginHostTransition() {
    if (!EngineReady() || !g_recording || g_ctx != Ctx::None || g_role == 2 || g_w.inLoad) return false;
    if (g_hostCall.from >= 0) {
        Log("rec: WARNING a conversation call began inside another one's (gap %u): the outer one's content goes on", g_w.pass + 1);
        return false;
    }
    Cost cost;
    EnsureWorld();
    GapPrologue();
    g_hostCall = {g_w.number, g_w.pass, static_cast<int64_t>(g_cur.gap.size())};
    g_convCallN = 0;
    net::BeginHostCall();
    return true;
}

void EndHostTransition() {
    if (g_hostCall.from < 0) return;
    g_hostCall = {};
    net::EndHostCall();
}

void CloseStrayHostCall() {
    if (g_hostCall.from < 0) return;
    Log("rec: WARNING a conversation call begun in gap %u of world %u was still open at a pass's start: closed", g_hostCall.gap + 1,
        g_hostCall.world);
    EndHostTransition();
}

ItemPlace OnTransition(mecoop::record::TransitionKind kind, UObject* conversation, int32_t arg, int32_t entry, uint32_t result, uint32_t state) {
    if (!EngineReady() || !g_recording || g_ctx != Ctx::None || g_role == 2 || g_w.inLoad) return {};
    Cost cost;
    EnsureWorld();
    ObjInfo& info = Info(conversation);
    NameObj(conversation, info);
    GapPrologue();
    if (std::any_of(g_cur.gap.begin(), g_cur.gap.end(), [](R::GapItem const& g) {
            auto const* c = std::get_if<R::Collect>(&g);
            return c && !c->purged.empty();
        }))
        counters::Add("rec: a host conversation call in the gap of a purging collection", kismet::PathOf(conversation));
    uint32_t inner = 0;
    if (g_hostCall.from >= 0 && g_hostCall.world == g_w.number && g_hostCall.gap == g_w.pass &&
        static_cast<size_t>(g_hostCall.from) <= g_cur.gap.size()) {
        inner = static_cast<uint32_t>(g_cur.gap.size() - static_cast<size_t>(g_hostCall.from));
        unsigned plots = 0, subs = 0, expects = 0;
        std::string other;
        for (size_t i = static_cast<size_t>(g_hostCall.from); i < g_cur.gap.size(); ++i) {
            R::GapItem const& g = g_cur.gap[i];
            if (std::holds_alternative<R::Plot>(g)) ++plots;
            else if (std::holds_alternative<R::SubPass>(g)) ++subs;
            else if (std::holds_alternative<R::Expect>(g)) ++expects;
            else if (auto const* d = std::get_if<R::Draw>(&g); d && d->source == R::DrawSource::ConvTest) continue;
            else other += Fmt("%s%s", other.empty() ? "" : ", ", R::GapItemName(g));
        }
        if (!other.empty() && g_hostCallLines++ < 20)
            Log("rec: the host's conversation call at gap %u made %u items: %u plot writes, %u sub-passes, %u expectations, and %s",
                g_w.pass + 1, inner, plots, subs, expects, other.c_str());
    } else if (g_hostCall.from >= 0) {
        Log("rec: WARNING the host's conversation call began in another gap (world %u gap %u, now world %u gap %u): its content not counted",
            g_hostCall.world, g_hostCall.gap + 1, g_w.number, g_w.pass + 1);
    } else {
        Log("rec: WARNING the host's conversation call at gap %u is recorded without its start: its content not counted", g_w.pass + 1);
    }
    size_t const before = g_cur.gap.size();
    AddGap(R::Transition{info.pathHash, kind, arg, entry, result, inner, state});
    if (kind == R::TransitionKind::End) g_endBetween = {g_w.number, g_w.pass, true};
    ItemPlace place;
    if (g_cur.gap.size() > before && std::holds_alternative<R::Transition>(g_cur.gap.back())) {
        place = {true, g_w.number, g_w.pass + 1, static_cast<uint32_t>(g_cur.gap.size() - 1)};
        if (g_cur.gap.size() != before + 1) {
            Log("rec: WARNING the host's conversation call at gap %u: %zu items went between its content and its Transition", g_w.pass + 1,
                g_cur.gap.size() - before - 1);
            net::DivergedHere("items went between the host's conversation call's content and its Transition");
        }
    }
    return place;
}

void OnUiClose(R::UiClose const& close) {
    if (!EngineReady() || !g_recording || g_role == 2 || g_w.inLoad) return;
    if (g_ctx != Ctx::None) {
        Log("rec: WARNING the host's %s closed inside %s %u of world %u, where no item records a close: our own divergence", R::UiCloseName(close.kind),
            g_ctx == Ctx::Pass ? "pass" : "a sub-pass in gap", g_ctx == Ctx::Pass ? g_w.pass : g_w.pass + 1, g_w.number);
        net::DivergedHere("a UI the host's passes opened closed inside a pass, where no item records it");
        return;
    }
    Cost cost;
    EnsureWorld();
    AddGap(R::UiClose{close});
    if (close.kind == R::UiCloseKind::MapConfirm)
        Log("rec: the host answered its galaxy map's confirm box with command %u (context %d): its UiClose item in gap %u of world %u", close.command,
            close.context, g_w.pass + 1, g_w.number);
    else Log("rec: the host's %s closed: its UiClose item in gap %u of world %u", R::UiCloseName(close.kind), g_w.pass + 1, g_w.number);
}

ItemPlace AddScreenCommand(R::ScreenCommand const& command) {
    size_t const before = g_cur.gap.size();
    AddGap(R::ScreenCommand{command});
    ItemPlace place;
    if (g_cur.gap.size() > before && std::holds_alternative<R::ScreenCommand>(g_cur.gap.back()))
        place = {true, g_w.number, g_w.pass + 1, static_cast<uint32_t>(g_cur.gap.size() - 1)};
    return place;
}

ItemPlace OnScreenCommand(R::ScreenCommand const& command) {
    if (!EngineReady() || !g_recording || g_role == 2 || g_w.inLoad) return {};
    if (command.screen == R::Screen::CharacterRecord) {
        if (g_ctx != Ctx::None) {
            Log("rec: WARNING the host's %s(%u) on its followed character screen inside %s %u of world %u, where no item records it: our own divergence",
                R::MenuCallName(command.call), command.command, g_ctx == Ctx::Pass ? "pass" : "a sub-pass in gap", g_ctx == Ctx::Pass ? g_w.pass : g_w.pass + 1,
                g_w.number);
            net::DivergedHere("the host's followed character screen moved inside a pass, where no item records it");
            return {};
        }
        Cost cost;
        EnsureWorld();
        ItemPlace const place = AddScreenCommand(command);
        std::string args;
        for (std::string const& a : command.arguments) args += " \"" + a + "\"";
        Log("rec: the host's %s(%u) with%s on its followed character screen (opener %u, panels after 0x%x%s, member %u %s, talent %d, %u lock answers 0x%x): "
            "its ScreenCommand item in gap %u of world %u",
            R::MenuCallName(command.call), command.command, args.empty() ? " no arguments" : args.c_str(), command.opener, command.panels,
            command.ends ? ", the follow ends" : "", command.member, command.memberTag.empty() ? "-" : command.memberTag.c_str(), command.talent, command.locks,
            command.lockBits, g_w.pass + 1, g_w.number);
        return place;
    }
    if (command.screen == R::Screen::PartySelect) {
        if (g_ctx != Ctx::None) {
            Log("rec: WARNING the host's squad screen command %u inside %s %u of world %u, where no item records it: our own divergence", command.command,
                g_ctx == Ctx::Pass ? "pass" : "a sub-pass in gap", g_ctx == Ctx::Pass ? g_w.pass : g_w.pass + 1, g_w.number);
            net::DivergedHere("the host's squad screen moved inside a pass, where no item records it");
            return {};
        }
        Cost cost;
        EnsureWorld();
        ItemPlace const place = AddScreenCommand(command);
        std::string args;
        for (std::string const& a : command.arguments) args += " \"" + a + "\"";
        Log("rec: the host's squad screen command %u with%s: its ScreenCommand item in gap %u of world %u", command.command,
            args.empty() ? " no arguments" : args.c_str(), g_w.pass + 1, g_w.number);
        return place;
    }
    if (g_ctx != Ctx::None) {
        Log("rec: WARNING the host's galaxy map command %u (or level change) inside %s %u of world %u, where no item records it: our own divergence",
            command.command, g_ctx == Ctx::Pass ? "pass" : "a sub-pass in gap", g_ctx == Ctx::Pass ? g_w.pass : g_w.pass + 1, g_w.number);
        net::DivergedHere("the host's galaxy map moved inside a pass, where no item records it");
        return {};
    }
    Cost cost;
    EnsureWorld();
    ItemPlace const place = AddScreenCommand(command);
    if (!command.command)
        Log("rec: the host's galaxy map's level change %u, to level %u: its ScreenCommand item in gap %u of world %u", command.commits, command.level,
            g_w.pass + 1, g_w.number);
    else
        Log("rec: the host's galaxy map command %u at level %u (did 0x%x, selected %s): its ScreenCommand item in gap %u of world %u", command.command,
            command.level, command.effects, command.selected.empty() ? "none" : command.selected.c_str(), g_w.pass + 1, g_w.number);
    return place;
}

bool ConversationEndPending() {
    return g_endBetween.known && g_endBetween.world == g_w.number && g_endBetween.afterPass == g_w.pass;
}

void OnProcessEvent(UObject* self) {
    if (!g_closedValid || self != g_closed.obj || g_closedScripted || g_ctx == Ctx::None) return;
    if (g_closed.slot != R::Slot::Activated && g_closed.slot != R::Slot::DeActivated) return;
    Cost cost;
    ReplayLeave(false, false);
    if (!g_closedValid) return;
    g_closedScripted = true;
    g_script = g_closed;
    g_script.slot = R::Slot::Script;
    g_script.q = 0;
    g_script.watch = false;
    if (!g_script.muted) {
        Touch(*g_script.info);
        g_script.j = ++g_script.info->j[static_cast<int>(R::Slot::Script)];
    }
    g_scriptFrom = g_closed.slot;
    g_scriptOpen = true;
    g_placeItems = 0;
}

void OnBoxClose(R::UiClose close, UObject* op, uint32_t pass) {
    if (!EngineReady() || !g_recording || g_role == 2 || g_w.inLoad) return;
    if (g_ctx != Ctx::None) {
        Log("rec: WARNING the host answered %s of its pass %u inside %s %u of world %u, where no item records it: our own divergence", R::UiCloseName(close.kind),
            pass, g_ctx == Ctx::Pass ? "pass" : "a sub-pass in gap", g_ctx == Ctx::Pass ? g_w.pass : g_w.pass + 1, g_w.number);
        net::DivergedHere("a box the host's pass opened was answered inside a pass, where no item records it");
        return;
    }
    Cost cost;
    EnsureWorld();
    if (op) close.op = InternOp(op, Info(op));
    AddGap(R::UiClose{close});
    Log("rec: the host answered %s of its pass %u with command %u (context %d%s%s): its UiClose item in gap %u of world %u", R::UiCloseName(close.kind),
        pass, close.command, close.context, op ? ", " : "", op ? kismet::PathOf(op).c_str() : "", g_w.pass + 1, g_w.number);
}

void Command(std::string const& arg) {
    if (arg.empty() || arg == "stats") {
        LogSummaries();
        if (g_w.startPoint) Log("rec X5: world %u's start point was seen (its line above)", g_w.number);
        LogStatus();
        LogReceived();
        return;
    }
    if (arg == "send on" || arg == "send off") {
        g_send = arg == "send on";
        return Log("rec: the records %s (on: from the next Kismet world's start; off: at once)",
                   g_send ? "go to the client" : "don't go to the client");
    }
    if (arg.rfind("path", 0) == 0) {
        std::istringstream in(arg.substr(4));
        std::string word;
        proto::PathQuery q;
        q.kismetWorld = g_rxDict.CurrentWorld();
        R::Dictionaries const& d = g_rxDict.Entries();
        while (in >> word) {
            if (word == "op" || word == "actor") {
                unsigned entry = 0;
                in >> entry;
                if (word == "op" && entry && entry <= d.ops.size()) q.hashes.push_back(d.ops[entry - 1].pathHash);
                else if (word == "actor" && entry && entry <= d.actors.size()) q.hashes.push_back(d.actors[entry - 1].pathHash);
                else Log("rec path: no %s entry %u in the host's Kismet world %u here", word.c_str(), entry, q.kismetWorld);
                continue;
            }
            q.hashes.push_back(strtoull(word.c_str(), nullptr, 16));
        }
        if (q.hashes.empty()) return Log("usage: rec path <hash (hex)>... | rec path op|actor <entry>");
        if (!net::SendPathQuery(q)) return Log("rec path: not a client welcomed by a host");
        return Log("rec path: asked the host for %zu paths of its Kismet world %u", q.hashes.size(), q.kismetWorld);
    }
    if (arg == "classes") return LogClasses("now");
    if (arg.rfind("dump", 0) == 0) {
        unsigned n = 16;
        if (arg.size() > 5) n = static_cast<unsigned>(std::max(1, atoi(arg.c_str() + 5)));
        g_dumpPending = n;
        return Log("rec dump: the last %u records at the next frame start", n);
    }
    if (arg == "on" || arg == "off" || arg == "auto") {
        g_mode = arg == "on" ? Mode::On : arg == "off" ? Mode::Off : Mode::Auto;
        return Log("rec: mode %s (takes effect at the next frame start and pass)", arg.c_str());
    }
    Log("usage: rec stats | rec dump <n> | rec on | rec off | rec auto | rec send on|off | rec path <hash>... | rec path op|actor <entry> | "
        "rec classes");
}

void SetSink(Sink* sink) {
    g_sink = sink;
}

bool InMapLoad() {
    return g_w.inLoad;
}

std::string const& OldWorldHeld() {
    return g_w.heldOld;
}

UObject* CurrentRoot() {
    return g_w.root;
}

bool IsGameRoot(UObject* sequence) {
    if (!sequence || !EngineReady()) return false;
    EnsureWorld();
    auto* s = static_cast<USequence*>(sequence);
    ULevel* level = WorldLevel();
    return level && !s->ParentSequence && s->Outer == level && !s->IsA(UUISequence::StaticClass()) && GameWorldInfo();
}

void BeginUnit(UObject* root, float delta, uint32_t pass, Replay* replay) {
    EnsureWorld();
    Cost cost;
    AWorldInfo* wi = GameWorldInfo();
    if (!wi) return;
    if (g_ctx != Ctx::None) Log("rec: WARNING a driven unit inside pass %u of world %u: its record is cut there", g_w.pass, g_w.number);
    g_w.pass = pass - 1;
    g_w.havePrev = false;
    g_replay = replay;
    StartPass(static_cast<USequence*>(root), delta, wi);
}

R::Record const& EndUnit() {
    static R::Record const empty;
    if (g_ctx != Ctx::Pass) {
        g_replay = nullptr;
        return empty;
    }
    Cost cost;
    EndPass();
    g_replay = nullptr;
    return g_ring.empty() ? empty : g_ring.back().record;
}

void NoteHostCall() {
    g_subOrdinal = 0;
}

void BeginTransition(SubPassBinder* binder) {
    g_subOrdinal = 0;
    EnsureWorld();
    if (g_ctx != Ctx::None) Log("rec: WARNING a performed transition inside pass %u of world %u: its sub-passes aren't bound", g_w.pass, g_w.number);
    else g_binder = binder;
}

void EndTransition() {
    g_binder = nullptr;
}

R::Dictionaries const& WorldDictionaries() {
    return g_w.dict;
}

std::string OpPathOf(R::OpRef ref) {
    return ref && ref <= g_w.opPaths.size() ? g_w.opPaths[ref - 1] : std::string();
}

uint64_t PathHashOf(UObject* o) {
    if (!o) return 0;
    EnsureWorld();
    ObjInfo& i = Info(o);
    NameObj(o, i);
    return i.pathHash;
}

uint64_t OpIdentityOf(UObject* o) {
    if (!o) return 0;
    EnsureWorld();
    ObjInfo& i = Info(o);
    NameObj(o, i);
    return IdentityOf(i);
}

bool HostsEnd(UObject* op) {
    return op && (Info(op).flags & kHostsEnd);
}

bool CurrentCall(UObject** op, Slot* slot, uint32_t* j) {
    if (g_ctx == Ctx::None || g_frames.empty() || g_overflow) return false;
    Frame const& f = g_frames.back();
    if (f.muted || f.sequence) return false;
    *op = f.obj, *slot = f.slot, *j = f.j;
    return true;
}

bool PlotWriteByProfile() {
    return ExeCaller().function == kProfilePushRva;
}

void AddCareerProfileRows(UObject* object) {
    auto* profile = static_cast<UBioGamerProfile*>(object);
    if (!g_recording || !profile || g_w.pass) return;
    unsigned bools = 0, ints = 0, floats = 0;
    GapPrologue();
    auto add = [](R::PlotKind kind, int index, uint32_t raw) {
        return PushGap(R::Plot{kind, index, raw, false, R::Writer::Load, 0, static_cast<uint32_t>(kProfilePushRva)});
    };
    for (FProfileBOOL const& v : profile->BoolVariables) bools += add(R::PlotKind::Bool, v.PMIndex, v.Value ? 1u : 0u);
    for (FProfileINT const& v : profile->IntVariables) ints += add(R::PlotKind::Int, v.PMIndex, static_cast<uint32_t>(v.Value));
    for (FProfileFLOAT const& v : profile->FloatVariables) floats += add(R::PlotKind::Float, v.PMIndex, Bits(v.Value));
    Log("rec: world %u, a new career: the account profile's rows as its first gap items (%u bools, %u ints, %u floats)", g_w.number, bools,
        ints, floats);
}

R::Writer PlotWriter() {
    if (g_w.inLoad) return R::Writer::Load;
    if (g_ctx == Ctx::None) return R::Writer::Gap;
    return WriterInContext(ExeCaller());
}

uint64_t ClockUs64() {
    return static_cast<uint64_t>(NowUs());
}

uint32_t ClockUs() {
    return static_cast<uint32_t>(ClockUs64());
}

int64_t g_hostClockOffsetUs = 0;
void SetHostClockOffsetUs(int64_t offset) {
    g_hostClockOffsetUs = offset;
}
uint32_t HostStampHere(uint32_t hostUs) {
    return hostUs - static_cast<uint32_t>(g_hostClockOffsetUs);
}

uint32_t Mxcsr() {
    return g_x1.globalsKnown ? g_x1.mxcsr : _mm_getcsr();
}

bool Sending() {
    return g_send;
}

uint32_t LevelGeneration(UObject* streamingLevel) {
    auto* l = static_cast<ULevelStreaming*>(streamingLevel);
    if (!l) return 0;
    auto it = g_w.attaches.find(l);
    uint32_t n = it == g_w.attaches.end() ? 0 : it->second;
    return n ? n : l->bIsVisible ? 1 : 0;
}

std::vector<ULevelStreaming*> TakeChangedLevels() {
    std::vector<ULevelStreaming*> out;
    out.swap(g_levelsForTable);
    return out;
}

bool InActorFactoryCall() {
    for (Frame const& f : g_frames)
        if (f.obj && !f.muted && f.obj->IsA(USeqAct_ActorFactory::StaticClass())) return true;
    return false;
}

void StampBetweenPasses() {
    bool& inside = g_stampInside;
    if (inside || !g_recording || g_replay || g_ctx != Ctx::None || g_w.inLoad) return;
    inside = true;
    GapPrologue();
    if (g_role != 2) net::HostScanSynced();
    inside = false;
}

bool ShownAfterFlushedCollect(AActor const* a) {
    if (!g_flushing || !a) return false;
    for (PendingCollect::LevelAt const& e : g_flushing->levels)
        if (e.level && e.level->LoadedLevel && static_cast<UObject const*>(e.level->LoadedLevel) == a->Outer)
            return !(e.flags & R::kLevelVisible) || e.generation != rec::LevelGeneration(e.level);
    return false;
}

TouchRequests RequestsBeforeTouch() {
    TouchRequests now;
    if (g_ctx != Ctx::Pass || !g_ctxRecord) return now;
    for (auto const& [l, flags] : g_requested) now.push_back({l, Requested(l)});
    return now;
}

void OnRetouched(UObject* trigger, int32_t state) {
    if (g_ctx == Ctx::None || !g_ctxRecord || g_ctxFull) return;
    AddTrace(R::Retouched{NameOf(trigger, Naming::Paths), state});
    static unsigned lines = 0;
    if (lines++ < 10) Log("rec: a Kismet Retouch of %s (state %d) in pass %u of world %u: its trace item", kismet::PathOf(trigger).c_str(), state, g_w.pass, g_w.number);
}

void TouchMadeRequests(TouchRequests const& before) {
    for (auto const& [l, was] : before) {
        uint16_t const now = Requested(l);
        if (now == was) continue;
        auto it = std::find_if(g_requested.begin(), g_requested.end(), [&, level = l](auto const& r) { return r.first == level; });
        if (it != g_requested.end()) it->second = now;
    }
}

bool StepEndsAtHosts(UObject* op) {
    StepKind const kind = Info(op).step;
    return kind == StepKind::World || kind == StepKind::Matinee;
}

void OnMatineeRestart(UObject* op) {
    if (!g_recording || g_replay || g_role == 2 || !(Info(op).flags & kLevelKismet)) return;
    if (g_ctx != Ctx::None) {
        if (!g_ctxRecord || g_ctxFull || g_overflow) return;
        if (g_frames.empty() || g_frames.back().muted)
            return Log("rec: WARNING matinee %s restarted inside pass %u outside a level step's call: no place for its item", kismet::PathOf(op).c_str(), g_w.pass);
        g_passRestarts.push_back({mecoop::ObjRef<>(op), g_frames.size()});
        return;
    }
    g_restartedMatinees.emplace_back(op);
}

bool Position(uint32_t* kismetWorld, uint32_t* pass, bool* inPass) {
    if (!g_recording || g_role == 2) return false;
    *kismetWorld = g_w.number, *pass = g_w.pass, *inPass = g_ctx == Ctx::Pass;
    return true;
}

bool RecordPlace(uint32_t* kismetWorld, uint32_t* gap, uint32_t* items) {
    if (!g_recording || g_role == 2) return false;
    size_t sent = g_cur.gap.size();
    if (g_pendingGap.event.Kept()) sent = std::min<size_t>(sent, g_pendingGap.index);
    *kismetWorld = g_w.number, *gap = g_ctx == Ctx::Pass ? g_w.pass : g_w.pass + 1, *items = static_cast<uint32_t>(sent);
    return true;
}

uint32_t CurrentUnit() {
    return g_ctx != Ctx::None ? g_serial : 0;
}

void NoteSent(proto::Row const& row, size_t bytes) {
    uint8_t id = static_cast<uint8_t>(row.type);
    ++g_tx.messages[id];
    g_tx.bytes[id] += bytes;
    g_tx.total += bytes;
    if (row.type == proto::MsgType::Pass) ++g_tx.records;
    double now = NowUs();
    if (!g_tx.firstUs) g_tx.firstUs = now;
    g_tx.lastUs = now;
}

proto::PathAnswer AnswerPaths(proto::PathQuery const& query) {
    proto::PathAnswer a;
    a.kismetWorld = query.kismetWorld;
    bool ours = query.kismetWorld == static_cast<uint8_t>(g_w.number);
    for (uint64_t hash : query.hashes) a.entries.push_back({hash, ours ? PathOfHash(hash) : std::string()});
    Log("rec: the client asked for %zu paths of Kismet world %u%s", query.hashes.size(), query.kismetWorld,
        ours ? "" : " (not our current world: none answered)");
    return a;
}

wire::RefDecoder& ReceivedDictionaries() {
    return g_rxDict;
}

proto::DictionaryDecoder const& ReceivedEntries() {
    return g_rxDict;
}

uint32_t KismetWorld() {
    return g_w.number;
}

void ReceiveSessionStart() {
    if (g_rx.streaming) LogRxWorld();
    g_rx.streaming = false, g_rx.broken = false;
    g_rxDict.Reset();
}

void ReceiveFailed(proto::Row const& row, wire::Failure const& why, size_t length) {
    ++g_rx.failures;
    if (g_rx.broken) return;
    g_rx.broken = true;
    Log("rec in: WARNING %s from the host: field %s: %s at byte %zu of %zu: Kismet world %u's stream can't go on (later references may name "
        "entries it never got; the next world starts afresh)",
        row.name, why.field, wire::FailText(why.cause), why.offset, length, g_rxDict.CurrentWorld());
}

void ReceivedGap(proto::Row const& row, uint32_t gap, uint8_t kismetWorld, size_t packetBytes, unsigned items) {
    double now = NowUs();
    RxWorld(kismetWorld, "gap", gap);
    uint8_t id = static_cast<uint8_t>(row.type);
    ++g_rx.messages[id], g_rx.bytes[id] += packetBytes;
    if (gap != g_rx.lastPass + 1 && RxWarn())
        Log("rec in: WARNING the host's Kismet world %u: a %s for gap %u after its pass %u", kismetWorld, row.name, gap, g_rx.lastPass);
    ++g_rx.gapSince, g_rx.gapBytesSince += packetBytes;
    for (RxCounts* c : {&g_rx.window, &g_rx.inWorld, &g_rx.total}) RxCount(*c, now, packetBytes), ++c->gapMessages, c->items += items;
    RxNoteSizes();
}

void Received(proto::Pass const& m, size_t packetBytes) {
    double now = NowUs();
    R::PassHeader const& h = m.header;
    RxWorld(m.kismetWorld, "pass", h.pass);
    ++g_rx.messages[static_cast<uint8_t>(proto::MsgType::Pass)], g_rx.bytes[static_cast<uint8_t>(proto::MsgType::Pass)] += packetBytes;
    if (h.pass != g_rx.lastPass + 1 && RxWarn())
        Log("rec in: WARNING the host's Kismet world %u: pass %u after pass %u (records missing)", m.kismetWorld, h.pass, g_rx.lastPass);
    uint32_t gapCount = (h.flags & R::kHasGapCount) ? h.gapCount : 0;
    if (gapCount != g_rx.gapSince && RxWarn())
        Log("rec in: WARNING the host's Kismet world %u pass %u: %u gap messages came, its record says %u", m.kismetWorld, h.pass, g_rx.gapSince,
            gapCount);
    for (R::Placed const& p : m.inputs) ++g_rx.items[proto::ItemIdOf(p.input)];
    for (R::TraceItem const& t : m.trace) ++g_rx.items[proto::ItemIdOf(t)];
    auto items = static_cast<unsigned>(m.inputs.size() + m.trace.size());
    int64_t lag = static_cast<int32_t>(ClockUs() - HostStampHere(m.sentUs));
    size_t dictionary = RxDictionary();
    auto defined = static_cast<unsigned>(dictionary - std::min(dictionary, g_rx.dictAtPass));
    g_rx.dictAtPass = dictionary;
    bool quiet = !items && !g_rx.gapSince;
    for (RxCounts* c : {&g_rx.window, &g_rx.inWorld, &g_rx.total}) {
        RxCount(*c, now, packetBytes);
        ++c->records, c->items += items, c->defined += defined;
        if (quiet) ++c->quiet;
        c->lagSum += static_cast<double>(lag);
        c->lagMin = std::min(c->lagMin, lag), c->lagMax = std::max(c->lagMax, lag);
        ++c->lagHist[Bucket(static_cast<double>(std::max<int64_t>(lag, 0)), kLagBuckets)];
    }
    if (h.pass <= kRxLoggedPasses)
        Log("rec in: world %u pass %u: %u gap messages, %zu inputs, %zu trace items, %llu B with its gap messages, lag %.2f ms, %u entries defined "
            "(levels %zu ops %zu actors %zu keys %zu members %zu)",
            m.kismetWorld, h.pass, g_rx.gapSince, m.inputs.size(), m.trace.size(), static_cast<unsigned long long>(packetBytes + g_rx.gapBytesSince),
            static_cast<double>(lag) / 1000, defined, g_rxDict.Size(R::Dict::Level), g_rxDict.Size(R::Dict::Op), g_rxDict.Size(R::Dict::Actor),
            g_rxDict.Size(R::Dict::Key), g_rxDict.Size(R::Dict::Member));
    g_rx.lastPass = h.pass, g_rx.gapSince = 0, g_rx.gapBytesSince = 0;
    RxNoteSizes();
}

void ReceivedPaths(proto::PathAnswer const& m) {
    for (proto::PathEntry const& e : m.entries)
        Log("rec in: the host's path of %016llx in Kismet world %u: %s", static_cast<unsigned long long>(e.hash), m.kismetWorld,
            e.path.empty() ? "(not known there)" : e.path.c_str());
}

}
