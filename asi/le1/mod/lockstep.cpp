// Copyright © 2026 Konstantin Köppe and Dominik König (Mellow Fellows) and contributors (see CONTRIBUTORS)
// SPDX-License-Identifier: LicenseRef-MellowFellows-Noncommercial-1.0
// See LICENSE.md.
#include "lockstep.hpp"
#include "collect.hpp"

#include <windows.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <deque>
#include <map>
#include <set>
#include <sstream>
#include <string>
#include <type_traits>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <variant>
#include <vector>

#include "LESDK/Headers.hpp"
#include "common/makename.hpp"
#include "common/engine.hpp"
#include "common/log.hpp"
#include "common/objref.hpp"
#include "common/reflect.hpp"
#include "common/wire.hpp"
#include "conversation.hpp"
#include "galaxy.hpp"
#include "mako.hpp"
#include "counters.hpp"
#include "kismet.hpp"
#include "kismetbox.hpp"
#include "partyselect.hpp"
#include "levelstate.hpp"
#include "matinee.hpp"
#include "net.hpp"
#include "travel.hpp"
#include "placeable.hpp"
#include "recorder.hpp"
#include "screens.hpp"
#include "uilock.hpp"

using namespace mecoop;
namespace R = mecoop::record;

namespace lockstep {
namespace {

double NowMs() {
    static LARGE_INTEGER freq = [] {
        LARGE_INTEGER f;
        QueryPerformanceFrequency(&f);
        return f;
    }();
    LARGE_INTEGER t;
    QueryPerformanceCounter(&t);
    return static_cast<double>(t.QuadPart) * 1000.0 / static_cast<double>(freq.QuadPart);
}

float FloatOf(uint32_t bits) {
    float f;
    memcpy(&f, &bits, sizeof f);
    return f;
}

uint32_t Bits(float f) {
    uint32_t b;
    memcpy(&b, &f, sizeof b);
    return b;
}

std::string Hex(uint64_t v) {
    char text[24];
    snprintf(text, sizeof text, "%016llx", static_cast<unsigned long long>(v));
    return text;
}

std::string PackageOf(std::string const& path) {
    return path.substr(0, path.find('.'));
}

constexpr double kLineMs = 60000;
constexpr unsigned kLogged = 20;

enum Wait { kWaitNone, kWaitHeld, kWaitStall, kWaitHitch, kWaits };
constexpr int32_t kHitchUs = 100000;

MECoopLoaderSetKismetClockFn* g_setClock = nullptr;
bool g_clockLooked = false;

bool ClockAvailable() {
    if (!g_clockLooked) {
        g_clockLooked = true;
        if (HMODULE loader = GetModuleHandleW(MECOOP_LOADER_FILE))
            g_setClock = reinterpret_cast<MECoopLoaderSetKismetClockFn*>(GetProcAddress(loader, MECOOP_LOADER_SETKISMETCLOCK));
        if (!g_setClock) Log("lockstep: WARNING the loader has no Kismet clock (an older loader): Kismet's natives read our own clock in driven units");
    }
    return g_setClock != nullptr;
}

void SetClock(bool on, float timeSeconds) {
    if (ClockAvailable()) g_setClock(on, timeSeconds);
}

struct Entry {
    mecoop::ObjRef<> object;
};

struct Package {
    std::vector<UObject*> tops;
    bool kismetBuilt = false, actorsBuilt = false;
    uint32_t builtFor = 0;
    ULevel* level = nullptr;
    std::unordered_map<uint64_t, Entry> kismet, actors;
    unsigned collisions = 0;
};
std::unordered_map<std::string, Package> g_packages;
unsigned g_indexBuilds = 0;

mecoop::ObjRef<USequence> g_root;
USequence* GameRoot() {
    if (USequence* root = g_root.Held()) return root;
    APlayerController* pc = LocalPlayerController();
    AWorldInfo* world = pc ? pc->WorldInfo : nullptr;
    if (!world) return nullptr;
    AWorldInfo_execGetGameSequence_Parms root;
    CallFunction(world, L"GetGameSequence", &root, true);
    g_root = root.ReturnValue;
    return root.ReturnValue;
}

std::unordered_map<UObject*, std::pair<mecoop::ObjRef<>, std::string>> g_packageNames;
std::string const& PackageNameOf(UObject* o) {
    auto& entry = g_packageNames[o];
    if (!entry.first.Is(o) || entry.second.empty()) entry = {o, PackageOf(kismet::PathOf(o))};
    return entry.second;
}

ULevel* LevelOfPackage(std::string const& package, ULevelStreaming** streaming = nullptr) {
    APlayerController* pc = LocalPlayerController();
    AWorldInfo* world = pc ? pc->WorldInfo : nullptr;
    if (streaming) *streaming = nullptr;
    if (!world) return nullptr;
    if (world->Outer && PackageNameOf(world->Outer) == package) return static_cast<ULevel*>(world->Outer);
    for (unsigned k = 0; k < world->StreamingLevels.Count(); ++k) {
        ULevelStreaming* l = world->StreamingLevels.GetData()[k];
        char const* name = l ? l->PackageName.GetName() : nullptr;
        if (!name || package != name) continue;
        if (streaming) *streaming = l;
        return l->LoadedLevel;
    }
    return nullptr;
}

std::vector<UObject*> TopsOf(std::string const& package) {
    std::vector<UObject*> tops;
    USequence* root = GameRoot();
    if (!root) return tops;
    if (root->Outer && PackageNameOf(root->Outer) == package) {
        tops.push_back(root);
        return tops;
    }
    for (unsigned k = 0; k < root->NestedSequences.Count(); ++k)
        if (USequence* s = root->NestedSequences.GetData()[k]; s && PackageNameOf(s) == package) tops.push_back(s);
    return tops;
}

bool ShowWaitsBehindCollect(std::string const& package);
void NoteShowWait(std::string const& package);

bool LevelComing(std::string const& package, bool kismet) {
    if (ShowWaitsBehindCollect(package)) return NoteShowWait(package), true;
    ULevelStreaming* streaming = nullptr;
    LevelOfPackage(package, &streaming);
    if (!streaming) return false;
    levelstate::Stage const stage = levelstate::StageOf(streaming);
    return kismet ? levelstate::AskedShown(stage) && TopsOf(package).empty() : levelstate::Coming(stage);
}

bool HostShows(uint16_t flags) {
    return levelstate::Shows(levelstate::StageOfFlags(flags));
}

bool HostHolds(uint16_t flags) {
    return HostShows(flags) || levelstate::EngineHolds(flags);
}

bool HostJoined(uint16_t flags) {
    return levelstate::Visible(levelstate::StageOfFlags(flags));
}

void AddEntry(std::unordered_map<uint64_t, Entry>& map, uint64_t hash, UObject* o, unsigned& collisions) {
    auto [it, fresh] = map.try_emplace(hash, Entry{o});
    if (!fresh && !it->second.object.Is(o)) it->second.object = nullptr, ++collisions;
}

uint32_t NextPass();
int PairedIndex();

void BuildKismet(Package& p, std::string const& package) {
    double t0 = NowMs();
    p.kismet.clear();
    p.kismetBuilt = true;
    p.builtFor = NextPass();
    p.tops = TopsOf(package);
    std::vector<USequence*> todo;
    std::unordered_set<UObject*> seen;
    for (UObject* top : p.tops) todo.push_back(static_cast<USequence*>(top));
    unsigned objects = 0;
    while (!todo.empty()) {
        USequence* s = todo.back();
        todo.pop_back();
        if (!s || !seen.insert(s).second) continue;
        AddEntry(p.kismet, rec::PathHashOf(s), s, p.collisions), ++objects;
        for (unsigned k = 0; k < s->SequenceObjects.Count(); ++k) {
            USequenceObject* o = s->SequenceObjects.GetData()[k];
            if (!o) continue;
            if (o->IsA(USequenceReference::StaticClass())) {
                AddEntry(p.kismet, rec::PathHashOf(o), o, p.collisions), ++objects;
                if (USequence* target = static_cast<USequenceReference*>(o)->oSequenceReference) todo.push_back(target);
                continue;
            }
            if (o->IsA(USequence::StaticClass())) {
                todo.push_back(static_cast<USequence*>(o));
                continue;
            }
            AddEntry(p.kismet, rec::PathHashOf(o), o, p.collisions), ++objects;
        }
        if (s->Outer && s->Outer->IsA(ULevel::StaticClass()) && !s->ParentSequence) continue;
        for (unsigned k = 0; k < s->NestedSequences.Count(); ++k) todo.push_back(s->NestedSequences.GetData()[k]);
    }
    if (g_indexBuilds++ < 40)
        Log("lockstep: %s's Kismet indexed: %u objects from %zu top sequences in %.2f ms", package.c_str(), objects, p.tops.size(), NowMs() - t0);
}

Package& KismetOf(std::string const& package) {
    Package& p = g_packages[package];
    if (!p.kismetBuilt || TopsOf(package) != p.tops) BuildKismet(p, package);
    return p;
}

Package& ActorsOf(std::string const& package) {
    Package& p = g_packages[package];
    ULevel* level = LevelOfPackage(package);
    if (p.actorsBuilt && level == p.level) return p;
    std::unordered_map<uint64_t, Entry> before;
    if (level && level == p.level) before.swap(p.actors);
    p.actors.clear();
    p.actorsBuilt = true, p.level = level;
    if (level) {
        for (unsigned k = 0; k < level->Actors.Count(); ++k)
            if (AActor* a = level->Actors.GetData()[k]) AddEntry(p.actors, rec::PathHashOf(a), a, p.collisions);
        for (auto const& [hash, e] : before)
            if (UObject* const o = e.object.Held(); o && !p.actors.count(hash)) p.actors.emplace(hash, Entry{o});
    }
    return p;
}

enum class Res : uint8_t { Ok, Coming, Missing, NotMade, Unresolvable, Destroyed };
char const* ResText(Res r) {
    switch (r) {
        case Res::Ok: return "found";
        case Res::Coming: return "not here yet";
        case Res::Missing: return "not here (its level is)";
        case Res::NotMade: return "not made here under the host's key (our replay's maker made none there, or it is gone)";
        case Res::Destroyed: return "destroyed here (pending kill, not collected)";
        default: return "not resolvable (a spawn named by a class and tag several of ours share, or a copy without its key)";
    }
}

bool DestroyedHere(UObject* o) {
    return o && o->IsA(AActor::StaticClass()) && static_cast<AActor*>(o)->bDeleteMe;
}

Res Lookup(std::unordered_map<uint64_t, Entry> const& map, uint64_t hash, UObject** out) {
    auto it = map.find(hash);
    if (it == map.end()) return Res::Missing;
    if (!it->second.object.Kept()) return Res::Unresolvable;
    UObject* const object = it->second.object.Held();
    if (!object) return Res::Coming;
    *out = object;
    return Res::Ok;
}

using Effects = std::vector<std::pair<size_t, net::Effect>>;

struct HostRecord {
    proto::Pass pass;
    std::vector<R::GapItem> gap;
    Effects effects;
    double receivedMs = 0;
    uint32_t receivedUs = 0;
    uint32_t enetUs = 0;
    uint32_t sentUs = 0;
    size_t requested = 0;
    bool requestedOnce = false;
    bool gapApplied = false;
    size_t gapFrom = 0, effectsFrom = 0;
    std::vector<bool> subPassesTaken;
};

bool HasWorldItems(HostRecord const& r) {
    for (R::GapItem const& g : r.gap)
        if (std::holds_alternative<R::Trigger>(g) || std::holds_alternative<R::Transition>(g) || std::holds_alternative<R::UiClose>(g) ||
            std::holds_alternative<R::ScreenCommand>(g) || std::holds_alternative<R::Collect>(g))
            return true;
    return false;
}

bool HasWorldEffects(HostRecord const& r) {
    return !r.effects.empty() || HasWorldItems(r);
}

bool HasCollect(HostRecord const& r) {
    for (R::GapItem const& g : r.gap)
        if (std::holds_alternative<R::Collect>(g)) return true;
    return false;
}

struct Stream {
    uint8_t number = 0;
    bool begun = false;
    proto::WorldCause cause = proto::WorldCause::Unshared;
    uint32_t resync = 0;
    uint8_t fromWorld = 0;
    std::string map, area, startPoint;
    uint32_t arrival = 0;
    R::Dictionaries entries;
    std::deque<HostRecord> records;
    HostRecord open;
    uint32_t gapNumber = 0;
    uint32_t lastPass = 0;
    bool broken = false;
    double beganMs = 0;
    bool ended = false;
    uint32_t endPass = 0, endResync = 0;
    std::unordered_map<uint64_t, std::string> paths;
};
std::deque<Stream> g_streams;
std::unordered_set<uint8_t> g_retired;
uint32_t g_arrivals = 0;
bool g_prefetch = true;
uint32_t g_careerMark = 0;

Stream* StreamOf(uint8_t number) {
    for (Stream& s : g_streams)
        if (s.number == number) return &s;
    return nullptr;
}

void CopyEntries(Stream& s) {
    proto::DictionaryDecoder const& d = rec::ReceivedEntries();
    if (!d.WorldKnown() || d.CurrentWorld() != s.number) return;
    R::Dictionaries const& e = d.Entries();
    auto copy = [](auto const& from, auto& to) {
        while (to.size() < from.size()) to.push_back(from[to.size()]);
    };
    copy(e.levels, s.entries.levels);
    copy(e.ops, s.entries.ops);
    copy(e.actors, s.entries.actors);
    copy(e.keys, s.entries.keys);
    copy(e.members, s.entries.members);
}

Stream* StreamFor(uint8_t number) {
    if (Stream* s = StreamOf(number)) return s;
    if (g_retired.count(number)) return nullptr;
    g_streams.emplace_back();
    Stream& s = g_streams.back();
    s.number = number, s.beganMs = NowMs();
    while (g_streams.size() > 4) {
        size_t k = PairedIndex() == 0 ? 1 : 0;
        Log("lockstep: the host's Kismet world %u dropped unpaired (%zu records)", g_streams[k].number, g_streams[k].records.size());
        g_retired.insert(g_streams[k].number);
        g_streams.erase(g_streams.begin() + static_cast<std::ptrdiff_t>(k));
    }
    return &g_streams.back();
}

struct Ours {
    bool driven = false;
    unsigned collectLines = 0, collectStops = 0;
    bool collectWaitLogged = false;
    bool stallOnLoad = false;
    bool stallLoad = false;
    std::string nestedWaited, aheadLevel;
    uint32_t aheadLoggedPass = 0;
    std::string aheadLogged;
    proto::WorldCause cause = proto::WorldCause::Unshared;
    uint32_t resync = 0;
    std::string map;
    bool leftKnown = false;
    uint8_t leftStream = 0;
    std::string divergeDue;
    std::string releaseDue;
    bool noTravelDiverged = false;
    bool hostTravelTried = false;
    bool travelAreaDiffered = false;
    std::unordered_set<std::string> prefetched;
    struct Loss {
        uint32_t pass = 0;
        size_t hideAt = SIZE_MAX, dropAt = SIZE_MAX;
    };
    std::unordered_map<std::string, Loss> lossAt;
    struct ShowAt {
        uint32_t pass = 0;
        size_t at = 0;
    };
    std::unordered_map<std::string, ShowAt> showAt;
    std::string showWaited;
    bool dropWaitsOnLoad = false;
    std::unordered_set<ULevelStreaming*> ownDrops;
    bool prefetchWarned = false;
    bool hostTriggerNamed = false;
    bool passTriggerNamed = false;
    mecoop::ObjRef<APawn> heldPawn;
    uint8_t heldPhysics = 0;
    uint32_t kismetWorld = 0;
    int stream = -1;
    uint8_t streamNumber = 0;
    uint32_t nextPass = 1;
    double clock = 0;
    float lastTime = 0;
    float lastDelta = 0;
    float gameTime = 0;
    bool gameTimeKnown = false;
    std::vector<R::OpRef> nested;
    std::unordered_map<std::string, uint16_t> hostLevels;
    std::unordered_map<std::string, uint16_t> hostLevelsHere;
    std::unordered_set<uint32_t> comingAsked;
    std::unordered_map<std::string, uint32_t> hostGenerations;
    std::unordered_set<std::string> requestsDiffer, generationsAhead;
    std::unordered_set<std::string> regenerating;
    double beganMs = 0;
    bool stalled = false, stallPrecondition = false;
    std::string stallWhy;
    double stallSinceMs = 0;
    uint32_t stallPass = 0;
    unsigned passes = 0, maxPerFrame = 0, framesWithout = 0, stalls = 0, mismatches = 0, injected = 0, injectedAtPlaceEnd = 0,
             injectedAtEnd = 0, injectedAtFrame = 0, hitsTaken = 0, hitsUnnamed = 0, placeableSetsTaken = 0, answered = 0, ours = 0, dropped = 0, runningUntaken = 0, held = 0, forced = 0, native = 0, divergences = 0,
             preloads = 0, matinees = 0, squads = 0, collisions = 0;
    unsigned destroyedReferents = 0;
    unsigned hostPathLines = 0;
    double longestStallMs = 0, lagS = 0, stallLoggedMs = 0;
    unsigned playersOnly = 0, checks = 0;
    bool startStallEnded = false;
    bool windowOpen = false, windowReached = false;
    uint32_t windowUs = 0;
    unsigned startPasses = 0;
    uint32_t hitchEndUs = 0;
    bool hitchSeen = false;
    std::vector<float> secondMs;
    unsigned secondWaits[kWaits] = {};
    double nextSecondMs = 0;
    std::vector<float> lagMs[kWaits], arrivalMs, enetMs;
    double stallEndMs = 0;
    double heldMs = 0;
    unsigned hitches = 0;
    bool playersOnlyByReplay = false;
    bool boxDiverged = false;
    float hostDilation = 1;
    bool hostDilationKnown = false;
    uint32_t playersOnlyPass = 0;
    unsigned lines = 0;
    unsigned effectGaps = 0, effects = 0, triggers = 0, transitions = 0;
    unsigned castImpacts = 0, impactOnlyGaps = 0;
    unsigned subPasses = 0;
    unsigned callWritesOurs = 0, callWritesHost = 0, callItemsAfter = 0;
    std::unordered_set<std::string> undecided;
    std::unordered_set<UObject*> unwritten;
    std::unordered_set<uint64_t> leftOut, unresolvedEnds;
    bool overflowLogged = false, endLogged = false;
    std::unordered_map<std::string, unsigned> endsLogged;
    bool flipArmed = false;
    std::string flipOp;
    bool flipOwnArmed = false;
    std::string flipOwnOp;
    bool spoilArmed = false;
    std::string spoilOp;
    mecoop::ObjRef<> fireEvent;
    std::vector<std::string> heldHidden;
    std::unordered_set<std::string> holdSeen;
    uint32_t dropId = 0;
    bool refuseStart = false;
    bool dropEnd = false;
    bool plotCallArmed = false;
    bool endDropped = false;
    bool noFollowArmed = false;
} g_o;

double g_nextLineMs = 0;
uint32_t g_lastFrameUs = 0;
constexpr int32_t kHitchRecentUs = 600 * 1000000;
bool g_inUnit = false, g_inPass = false, g_applying = false;
bool g_inSub = false;
struct DelayStart {
    mecoop::ObjRef<> self;
    float hostStart = 0;
};
std::unordered_map<UObject*, DelayStart> g_delays;

uint32_t NextPass() {
    return g_o.nextPass;
}

int PairedIndex() {
    return g_o.stream;
}

Stream* Paired() {
    return g_o.stream >= 0 && static_cast<size_t>(g_o.stream) < g_streams.size() ? &g_streams[static_cast<size_t>(g_o.stream)] : nullptr;
}

std::string LevelName(Stream const& s, R::LevelRef ref) {
    return ref && ref <= s.entries.levels.size() ? s.entries.levels[ref - 1].package : std::string("?");
}

R::OpDef const* OpDefOf(Stream const& s, R::OpRef ref) {
    return ref && ref <= s.entries.ops.size() ? &s.entries.ops[ref - 1] : nullptr;
}

uint64_t OpHash(Stream const& s, R::OpRef ref);
Res ResolveKey(Stream const& s, R::KeyRef ref, UObject** out) {
    *out = nullptr;
    if (!ref || ref > s.entries.keys.size()) return Res::Missing;
    R::KeyDef const& k = s.entries.keys[ref - 1];
    UObject* made = rec::FindMade(OpHash(s, k.op), k.pass, k.n);
    if (!made) return Res::NotMade;
    *out = made;
    return Res::Ok;
}

void Divergence(char const* what, std::string const& detail, uint64_t place = 0);

Res ResolveOp(Stream const& s, R::OpRef ref, UObject** out) {
    *out = nullptr;
    R::OpDef const* op = OpDefOf(s, ref);
    if (!op) return Res::Missing;
    std::string package = LevelName(s, op->level);
    if (op->form == R::OpForm::Copy) {
        if (op->key) return ResolveKey(s, op->key, out);
        char detail[96];
        snprintf(detail, sizeof detail, "in level %s, identity %016llx", package.c_str(), static_cast<unsigned long long>(op->pathHash));
        Divergence("a copy of the host's without its key", detail);
        return Res::Unresolvable;
    }
    Package& p = KismetOf(package);
    if (p.tops.empty()) return Res::Coming;
    Res r = Lookup(p.kismet, op->pathHash, out);
    if ((r == Res::Missing || r == Res::Coming) && p.builtFor != g_o.nextPass) BuildKismet(p, package), r = Lookup(p.kismet, op->pathHash, out);
    return r == Res::Coming ? Res::Missing : r;
}

Res ResolveObjectHash(uint64_t hash, UObject** out) {
    *out = nullptr;
    for (auto& [name, p] : g_packages) {
        if (p.kismetBuilt && Lookup(p.kismet, hash, out) == Res::Ok) return Res::Ok;
        if (p.actorsBuilt && Lookup(p.actors, hash, out) == Res::Ok) return Res::Ok;
    }
    return Res::Unresolvable;
}

enum class Life : uint8_t { Living, Named };

Res ResolveObject(Stream const& s, R::ObjectName const& o, UObject** out, Life life = Life::Living) {
    *out = nullptr;
    auto found = [&](UObject* object) {
        if (life == Life::Living && DestroyedHere(object)) return Res::Destroyed;
        *out = object;
        return Res::Ok;
    };
    switch (o.kind) {
        case R::ObjectKind::None: return Res::Ok;
        case R::ObjectKind::Synced: {
            AActor* a = life == Life::Named ? net::ClientSyncedNamed(o.ref) : net::ClientSyncedActor(o.ref);
            if (!a) return Res::Coming;
            *out = a;
            return Res::Ok;
        }
        case R::ObjectKind::Actor: {
            if (!o.ref || o.ref > s.entries.actors.size()) return Res::Missing;
            R::ActorDef const& d = s.entries.actors[o.ref - 1];
            if (d.form == R::ActorForm::Keyed) {
                UObject* made = nullptr;
                Res const r = ResolveKey(s, d.key, &made);
                return r == Res::Ok ? found(made) : r;
            }
            std::string package = LevelName(s, d.level);
            if (!LevelOfPackage(package)) return Res::Coming;
            UObject* object = nullptr;
            Res r = Lookup(ActorsOf(package).actors, d.pathHash, &object);
            if (r == Res::Coming || r == Res::Missing) {
                g_packages[package].actorsBuilt = false;
                r = Lookup(ActorsOf(package).actors, d.pathHash, &object);
            }
            if (r == Res::Ok) return found(object);
            if (auto path = s.paths.find(d.pathHash); path != s.paths.end())
                if (AActor* const named = kismet::FindNamedActor(path->second); named && rec::PathHashOf(named) == d.pathHash) {
                    AddEntry(g_packages[package].actors, d.pathHash, named, g_packages[package].collisions);
                    return found(named);
                }
            return r == Res::Coming ? Res::Missing : r;
        }
        case R::ObjectKind::Unnamed: {
            kismet::Spawned const found = kismet::FindSpawned(o.pathHash);
            if (found.lives > 1 || (!found.lives && found.corpses > 1)) return Res::Unresolvable;
            *out = found.lives ? found.living : found.corpse;
            return *out ? Res::Ok : Res::Missing;
        }
        case R::ObjectKind::Object: {
            Res const r = ResolveObjectHash(o.pathHash, out);
            if (r != Res::Unresolvable || !o.ref || o.ref > s.entries.members.size()) return r;
            std::string const& path = s.entries.members[o.ref - 1].chain;
            UObject* const object = EngineFindObject(path);
            if (!object || kismet::PathOf(object) != path) return Res::Missing;
            *out = object;
            return Res::Ok;
        }
        case R::ObjectKind::Member: {
            if (!o.ref || o.ref > s.entries.members.size()) return Res::Missing;
            R::MemberDef const& d = s.entries.members[o.ref - 1];
            UObject* holder = nullptr;
            if (Res const r = ResolveObject(s, d.holder, &holder, Life::Named); r != Res::Ok) return r;
            if (!holder) return Res::Missing;
            UObject* const member = kismet::MemberAt(holder, d.chain, true);
            return member ? found(member) : Res::Missing;
        }
        case R::ObjectKind::Player: {
            APlayerController* const pc = LocalPlayerController();
            return pc ? found(pc) : Res::Missing;
        }
        default: return Res::Unresolvable;
    }
}

uint64_t OpHash(Stream const& s, R::OpRef ref) {
    R::OpDef const* op = OpDefOf(s, ref);
    return op ? op->pathHash : 0;
}

std::string ReferentText(R::ObjectName const& o, Res r) {
    switch (o.kind) {
        case R::ObjectKind::Synced:
            if (r == Res::Coming) return "(synced id " + std::to_string(o.ref) + ") not here (not announced, not resolved yet, or destroyed here)";
            break;
        case R::ObjectKind::Unnamed:
            if (r == Res::Missing) return "no living or dead spawn of its class and tag (" + Hex(o.pathHash) + ") here";
            if (r == Res::Unresolvable)
                return "not resolvable: several spawns of its class and tag (" + Hex(o.pathHash) + ") here, living, or with none living dead";
            break;
        case R::ObjectKind::Object:
            if (r == Res::Unresolvable) return "outside the indexed Kismet and actors (" + Hex(o.pathHash) + ")";
            break;
        case R::ObjectKind::Member:
            if (r == Res::Missing) return "not at its holder's field chain here (" + Hex(o.pathHash) + ")";
            break;
        default: break;
    }
    return ResText(r);
}

std::string NameText(Stream const& s, R::ObjectName const& o) {
    if (o.kind == R::ObjectKind::Synced) return "synced id " + std::to_string(o.ref);
    if (o.kind == R::ObjectKind::Actor && o.ref && o.ref <= s.entries.actors.size()) {
        R::ActorDef const& d = s.entries.actors[o.ref - 1];
        if (d.form != R::ActorForm::Keyed) return "placed path " + Hex(d.pathHash);
        if (d.key && d.key <= s.entries.keys.size()) {
            R::KeyDef const& k = s.entries.keys[d.key - 1];
            return "key " + Hex(OpHash(s, k.op)) + ":" + std::to_string(k.pass) + ":" + std::to_string(k.n);
        }
    }
    if (o.kind == R::ObjectKind::Member && o.ref && o.ref <= s.entries.members.size())
        return "member " + s.entries.members[o.ref - 1].chain + " of " + NameText(s, s.entries.members[o.ref - 1].holder);
    if (o.kind == R::ObjectKind::Player) return "the player's controller";
    return Hex(o.pathHash);
}

Res ResolveReferent(Stream const& s, R::ObjectName const& o, UObject** out) {
    Res const r = ResolveObject(s, o, out, Life::Named);
    if (r == Res::Ok && DestroyedHere(*out) && g_o.destroyedReferents++ < 20)
        Log("lockstep: the host's item names %s, destroyed here: our copy %s (pending kill)", NameText(s, o).c_str(), kismet::PathOf(*out).c_str());
    return r;
}

std::string g_skipWhy;

bool IsWorldComputedVariable(UObject* var) {
    return var->IsA(USeqVar_Group::StaticClass()) || var->IsA(USeqVar_ObjectVolume::StaticClass()) || var->IsA(USeqVar_Character::StaticClass());
}

void WriteValue(UObject* var, R::Value const& v, Stream const& s, unsigned& skipped) {
    if (!var) return;
    auto object = [&](R::ObjectName const& o, UObject** found) {
        Res r = ResolveReferent(s, o, found);
        if (r == Res::Ok) return true;
        if (!skipped++) g_skipWhy = "an object " + ReferentText(o, r);
        return false;
    };
    switch (v.kind) {
        case R::ValueKind::Bool:
            if (var->IsA(USeqVar_Bool::StaticClass())) return void(static_cast<USeqVar_Bool*>(var)->bValue = v.bits & 1);
            break;
        case R::ValueKind::Int:
            if (var->IsA(USeqVar_Int::StaticClass())) return void(static_cast<USeqVar_Int*>(var)->IntValue = static_cast<int>(v.bits));
            break;
        case R::ValueKind::Float:
            if (var->IsA(USeqVar_Float::StaticClass())) return void(static_cast<USeqVar_Float*>(var)->FloatValue = FloatOf(v.bits));
            break;
        case R::ValueKind::String:
            if (var->IsA(USeqVar_String::StaticClass())) {
                std::wstring wide = FromUtf8(v.text);
                static_cast<USeqVar_String*>(var)->StrValue = wide.c_str();
                return;
            }
            break;
        case R::ValueKind::Name:
            if (var->IsA(USeqVar_Name::StaticClass())) return void(static_cast<USeqVar_Name*>(var)->NameValue = MakeName(v.text, v.number));
            break;
        case R::ValueKind::Object:
            if (IsWorldComputedVariable(var)) break;
            if (var->IsA(USeqVar_Player::StaticClass()) || var->IsA(UInterpData::StaticClass())) return;
            if (var->IsA(USeqVar_Object::StaticClass())) {
                UObject* found = nullptr;
                if (v.objects.empty() || object(v.objects.front(), &found)) static_cast<USeqVar_Object*>(var)->ObjValue = found;
                return;
            }
            break;
        case R::ValueKind::ObjectList:
            if (var->IsA(USeqVar_ObjectList::StaticClass())) {
                std::vector<UObject*> found(v.objects.size());
                for (size_t k = 0; k < v.objects.size(); ++k)
                    if (!object(v.objects[k], &found[k])) return;
                auto& list = static_cast<USeqVar_ObjectList*>(var)->ObjList;
                list.Resize(static_cast<unsigned>(found.size()));
                for (size_t k = 0; k < found.size(); ++k) list.GetData()[k] = found[k];
                return;
            }
            if (IsWorldComputedVariable(var)) break;
            if (var->IsA(USeqVar_Player::StaticClass())) return;
            break;
        case R::ValueKind::Vector:
            if (var->IsA(USeqVar_Vector::StaticClass())) {
                FVector& vec = static_cast<USeqVar_Vector*>(var)->VectValue;
                vec.X = FloatOf(v.vec[0]), vec.Y = FloatOf(v.vec[1]), vec.Z = FloatOf(v.vec[2]);
                return;
            }
            break;
        case R::ValueKind::StrRef:
            if (var->IsA(UBioSeqVar_StrRef::StaticClass())) return void(static_cast<UBioSeqVar_StrRef*>(var)->m_srValue = static_cast<int>(v.bits));
            break;
        default:
            break;
    }
    if (!skipped++) g_skipWhy = "value kind " + std::to_string(static_cast<int>(v.kind)) + " into a " + kismet::ClassShortName(var);
}

void WriteValues(USequenceOp* op, std::vector<R::VarValue> const& vars, Stream const& s) {
    unsigned skipped = 0;
    std::string first;
    for (R::VarValue const& v : vars) {
        UObject* var = nullptr;
        if (ResolveOp(s, v.variable, &var) != Res::Ok || !var) {
            if (!skipped++) first = "variable " + Hex(OpHash(s, v.variable)) + ": not here";
            continue;
        }
        unsigned before = skipped;
        WriteValue(var, v.value, s, skipped);
        if (!before && skipped) first = kismet::PathOf(var) + ": " + g_skipWhy;
    }
    if (skipped && g_o.unwritten.insert(op).second) {
        if (g_o.divergences++ < kLogged)
            Log("lockstep: WARNING %u of the host's variable values of %s not written here (first: %s)", skipped, kismet::PathOf(op).c_str(),
                first.c_str());
        net::Diverged("the host's variable values not written here");
    }
}

std::unordered_set<UObject*> g_hostPreloads;

void Diverged(char const* what, std::string const& detail) {
    counters::Add("lockstep: divergence:", what, "%s", detail.c_str());
    if (g_o.divergences++ < kLogged)
        Log("lockstep: WARNING %s at pass %u of world %u: %s", what, g_o.nextPass, g_o.kismetWorld, detail.c_str());
}

void Divergence(char const* what, std::string const& detail, uint64_t place) {
    Diverged(what, detail);
    net::Diverged(what, place);
}

unsigned g_foundLines = 0;

bool FoundQuiet(Stream const& s, UObject* variable, R::Value const& answer) {
    bool hostNone = !answer.objects.empty();
    for (R::ObjectName const& n : answer.objects) {
        if (n.kind == R::ObjectKind::None) continue;
        std::string package;
        if (n.kind == R::ObjectKind::Actor && n.ref && n.ref <= s.entries.actors.size() && s.entries.actors[n.ref - 1].form != R::ActorForm::Keyed)
            package = LevelName(s, s.entries.actors[n.ref - 1].level);
        else if (n.kind == R::ObjectKind::Synced)
            if (std::string path = net::ClientLevelActorPath(n.ref); !path.empty()) package = PackageOf(path);
        bool known = false;
        bool const shown = !package.empty() && HostAsksShow(package, &known);
        if (package.empty() || !known || shown) hostNone = false;
    }
    if (!hostNone) return false;
    auto hostAsk = [](ULevelStreaming* l) {
        bool known = false;
        char const* name = l->PackageName.GetName();
        bool const shown = name && HostAsksShow(name, &known);
        return known ? shown : levelstate::AskedShown(levelstate::StageOf(l));
    };
    if (variable->IsA(USeqVar_ObjectList::StaticClass())) {
        auto const& list = static_cast<USeqVar_ObjectList*>(variable)->ObjList;
        for (unsigned k = 0; k < list.Count(); ++k)
            if (UObject* o = list.GetData()[k]; o && levelstate::LiveHere(o, hostAsk)) return false;
        return true;
    }
    UObject* o = static_cast<USeqVar_Object*>(variable)->ObjValue;
    return !o || !levelstate::LiveHere(o, hostAsk);
}

std::vector<UObject*> FoundHeld(UObject* variable) {
    if (variable->IsA(USeqVar_ObjectList::StaticClass())) {
        auto const& list = static_cast<USeqVar_ObjectList*>(variable)->ObjList;
        return std::vector<UObject*>(list.GetData(), list.GetData() + list.Count());
    }
    return {static_cast<USeqVar_Object*>(variable)->ObjValue};
}

void WriteFound(UObject* variable, R::Draw const& d, Stream const& s, char const* where) {
    unsigned skipped = 0;
    WriteValue(variable, d.answer, s, skipped);
    if (!skipped) {
        ++rec::Found().written, ++rec::FoundOf(variable).written;
        if (!d.answer.objects.empty() && g_foundLines++ < 30)
            Log("lockstep: the host's find-by-tag answer %s: %s, %zu object(s)", where, kismet::PathOf(variable).c_str(), d.answer.objects.size());
        return;
    }
    if (FoundQuiet(s, variable, d.answer)) {
        ++rec::Found().quiet, ++rec::FoundOf(variable).quiet;
        if (g_foundLines++ < 30)
            Log("lockstep: the host's find-by-tag answer %s isn't here, and the check reads None on both: ours kept: %s: %s", where, kismet::PathOf(variable).c_str(),
                g_skipWhy.c_str());
        return;
    }
    ++rec::Found().unresolved, ++rec::FoundOf(variable).unresolved;
    Divergence("the host's find-by-tag answer isn't here", kismet::PathOf(variable) + " (" + where + "): " + g_skipWhy);
}

struct ConvQueue {
    bool open = false, performed = true;
    std::vector<R::Draw const*> tests;
    size_t next = 0;
} g_convQueue;

struct GapEventAnswers {
    Stream const* s = nullptr;
    std::vector<std::pair<R::Draw const*, bool>> answers;
} g_gapEventAnswers;

uint64_t OpIdentityIn(R::Dictionaries const& d, R::OpRef ref);

bool GapEventAnswerHere(UObject* variable) {
    if (!g_gapEventAnswers.s) return false;
    uint64_t const id = rec::OpIdentityOf(variable);
    for (auto& [d, taken] : g_gapEventAnswers.answers) {
        if (taken || OpIdentityIn(g_gapEventAnswers.s->entries, d->variable) != id) continue;
        taken = true;
        WriteFound(variable, *d, *g_gapEventAnswers.s, "inside its gap event's activation");
        return true;
    }
    return false;
}

void SeatInGap(Stream const& s, R::Draw const& d, uint32_t gap) {
    UObject* car = nullptr;
    if (!d.answer.objects.empty() && ResolveObject(s, d.answer.objects.front(), &car) != Res::Ok) car = nullptr;
    std::vector<float> places;
    if (d.answer.kind == R::ValueKind::VectorList && d.answer.vecs.size() % 3)
        return Divergence("the host's seat placements in the gap aren't whole centres", std::to_string(d.answer.vecs.size()) + " words", 0);
    if (d.answer.kind == R::ValueKind::VectorList)
        for (uint32_t b : d.answer.vecs) places.push_back(FloatOf(b));
    mako::OnHostSeat(d.siteRva, d.value, car, places, gap);
}

void FoundInGap(Stream const& s, R::Draw const& d) {
    if (d.source != R::DrawSource::FindByTag) return;
    UObject* variable = nullptr;
    if (ResolveOp(s, d.variable, &variable) != Res::Ok || !variable)
        return Divergence("the host's find-by-tag variable isn't here", Hex(OpHash(s, d.variable)) + ": its answer in the gap not written", OpHash(s, d.variable));
    WriteFound(variable, d, s, "in the gap");
}

void StallStart(std::string const& why, bool precondition = false, bool load = false) {
    ++g_o.checks;
    g_o.stallPrecondition = precondition;
    g_o.stallLoad = load;
    if (g_o.stalled && why == g_o.stallWhy) {
        double now = NowMs();
        if (now - g_o.stallLoggedMs < 10000) return;
        g_o.stallLoggedMs = now;
        if (load) {
            Log("lockstep: still stalled at pass %u of world %u after %.0f s on our own load (our disk; the brake holds the host): %s", g_o.nextPass,
                g_o.kismetWorld, (now - g_o.stallSinceMs) / 1000, why.c_str());
            return;
        }
        Log("lockstep: WARNING still stalled at pass %u of world %u after %.0f s (%u checks, %u frames players-only): %s", g_o.nextPass,
            g_o.kismetWorld, (now - g_o.stallSinceMs) / 1000, g_o.checks, g_o.playersOnly, why.c_str());
        net::LevelStatesOwed();
        return;
    }
    g_o.stallLoggedMs = NowMs();
    if (!g_o.stalled) g_o.stallSinceMs = NowMs(), ++g_o.stalls;
    g_o.stalled = true, g_o.stallPass = g_o.nextPass;
    g_o.stallWhy = why;
    Log("lockstep: stall at pass %u of world %u: %s", g_o.nextPass, g_o.kismetWorld, why.c_str());
}

void StallEnd(char const* how) {
    if (!g_o.stalled) return;
    double ms = NowMs() - g_o.stallSinceMs;
    g_o.longestStallMs = std::max(g_o.longestStallMs, ms);
    g_o.stalled = false;
    g_o.stallEndMs = NowMs();
    if (!g_o.windowOpen && g_o.stallPrecondition) g_o.startStallEnded = true;
    Log("lockstep: stall at pass %u of world %u ended after %.0f ms (%s)", g_o.stallPass, g_o.kismetWorld, ms, how);
    if (g_o.stallPass <= 3)
        if (APlayerController* pc = LocalPlayerController(); pc && pc->Pawn)
            Log("lockstep: our player %s at (%.1f, %.1f, %.1f), physics %u, as pass %u of world %u runs here", kismet::PathOf(pc->Pawn).c_str(),
                pc->Pawn->Location.X, pc->Pawn->Location.Y, pc->Pawn->Location.Z, pc->Pawn->Physics, g_o.stallPass, g_o.kismetWorld);
}

float Percentile(std::vector<float> v, double q) {
    if (v.empty()) return 0;
    size_t k = static_cast<size_t>(std::ceil(q * static_cast<double>(v.size()))) - 1;
    k = std::min(k, v.size() - 1);
    std::nth_element(v.begin(), v.begin() + static_cast<std::ptrdiff_t>(k), v.end());
    return v[k];
}

float MaxOf(std::vector<float> const& v) {
    return v.empty() ? 0 : *std::max_element(v.begin(), v.end());
}

void LogLag(char const* when) {
    std::vector<float> all;
    for (int w : {kWaitNone, kWaitHeld, kWaitStall}) all.insert(all.end(), g_o.lagMs[w].begin(), g_o.lagMs[w].end());
    std::vector<float> const& stall = g_o.lagMs[kWaitStall];
    std::vector<float> const& held = g_o.lagMs[kWaitHeld];
    std::vector<float> const& hitch = g_o.lagMs[kWaitHitch];
    Log("lockstep: world %u's replay lag (%s): %zu passes from the host's pass end to our replay, p50 %.1f ms, p99 %.1f, max %.1f (at our ENet "
        "p50 %.1f, p99 %.1f; handled at our frame start p50 %.1f, p99 %.1f); of them %zu waited at a stall or a pause of ours (p99 %.1f), %zu at a frame start for a gap's world effects (p99 "
        "%.1f); left out: %zu passes that waited for one of our %u hitches over %d ms (p99 %.1f, max %.1f), and the world start's %u",
        g_o.kismetWorld, when, all.size(), Percentile(all, 0.5), Percentile(all, 0.99), MaxOf(all), Percentile(g_o.enetMs, 0.5),
        Percentile(g_o.enetMs, 0.99), Percentile(g_o.arrivalMs, 0.5), Percentile(g_o.arrivalMs, 0.99), stall.size(), Percentile(stall, 0.99), held.size(), Percentile(held, 0.99), hitch.size(), g_o.hitches,
        kHitchUs / 1000, Percentile(hitch, 0.99), MaxOf(hitch), g_o.startPasses);
    constexpr int kBuckets = 41;
    unsigned counts[kBuckets] = {}, n = 0;
    for (int w : {kWaitNone, kWaitHeld})
        for (float ms : g_o.lagMs[w]) ++counts[std::clamp(static_cast<int>(ms / 10), 0, kBuckets - 1)], ++n;
    if (!n) return;
    std::string text;
    for (unsigned c : counts) text += (text.empty() ? "" : " ") + std::to_string(c);
    Log("lockstep: world %u's replay lag in 10 ms buckets from 0 (%s; passes that waited for none of our stalls, pauses or hitches; the "
        "last 400 ms and over): %s",
        g_o.kismetWorld, when, text.c_str());
}

void NoteLag(HostRecord const& r) {
    uint32_t now = rec::ClockUs();
    if (!g_o.windowOpen && !g_o.startStallEnded && !g_o.stalled && r.pass.header.pass >= 3) g_o.windowOpen = true, g_o.windowUs = now;
    if (!g_o.windowOpen || (!g_o.windowReached && static_cast<int32_t>(r.sentUs - g_o.windowUs) < 0)) return void(++g_o.startPasses);
    g_o.windowReached = true;
    float lag = static_cast<float>(static_cast<int32_t>(now - r.sentUs)) / 1000;
    bool hitchRecent = g_o.hitchSeen && static_cast<int32_t>(now - g_o.hitchEndUs) < kHitchRecentUs;
    Wait wait = hitchRecent && static_cast<int32_t>(g_o.hitchEndUs - r.sentUs) > 0 ? kWaitHitch
                : r.receivedMs < g_o.stallEndMs                                         ? kWaitStall
                : r.receivedMs < g_o.heldMs                                             ? kWaitHeld
                                                                                         : kWaitNone;
    g_o.lagMs[wait].push_back(lag);
    g_o.secondMs.push_back(lag), ++g_o.secondWaits[wait];
    if (wait == kWaitHitch) return;
    g_o.arrivalMs.push_back(static_cast<float>(static_cast<int32_t>(r.receivedUs - r.sentUs)) / 1000);
    g_o.enetMs.push_back(static_cast<float>(static_cast<int32_t>(r.enetUs - r.sentUs)) / 1000);
}

void LogLine(char const* when) {
    Stream* s = Paired();
    Log("lockstep: world %u (the host's Kismet world %u, %s): %u passes replayed (max %u per frame, %u frames without one), lag %.3f s, stalls %u "
        "(longest %.0f ms), trace mismatches %u, inputs injected %u (at their place's end %u, at their call's return %u, at the pass's end %u), "
        "draws answered %u (ours %u, dropped %u), host hits taken %u (not found %u), host placeable changes taken %u, running updates not taken %u, timed ends held %u forced %u native %u, matinee preloads %u, matinee states %u, world effects %u, "
        "triggers %u and transitions %u (the host's sub-passes in them %u; their plot writes ours %u, the host's after them %u; their other items after "
        "them %u) in %u gaps at the frame start, divergences %u, cast impacts %u (gaps with nothing else %u)",
        g_o.kismetWorld, s ? s->number : 0, when, g_o.passes, g_o.maxPerFrame, g_o.framesWithout, g_o.lagS, g_o.stalls, g_o.longestStallMs,
        g_o.mismatches, g_o.injected, g_o.injectedAtPlaceEnd, g_o.injectedAtFrame, g_o.injectedAtEnd, g_o.answered, g_o.ours, g_o.dropped, g_o.hitsTaken, g_o.hitsUnnamed, g_o.placeableSetsTaken, g_o.runningUntaken, g_o.held,
        g_o.forced, g_o.native, g_o.preloads, g_o.matinees, g_o.effects, g_o.triggers, g_o.transitions, g_o.subPasses, g_o.callWritesOurs,
        g_o.callWritesHost, g_o.callItemsAfter, g_o.effectGaps, g_o.divergences, g_o.castImpacts, g_o.impactOnlyGaps);
    matinee::Stats m = matinee::Totals();
    Log("lockstep: world %u's matinee pictures since its start (%s): %llu control steps, %llu picture steps (%llu corrections up to the control, %llu frames held "
        "at the end, %llu jumps to the control, %llu moved outside), %llu native steps, %llu ends from the picture",
        g_o.kismetWorld, when, static_cast<unsigned long long>(m.controlSteps), static_cast<unsigned long long>(m.pictureSteps),
        static_cast<unsigned long long>(m.corrections), static_cast<unsigned long long>(m.holds), static_cast<unsigned long long>(m.jumps),
        static_cast<unsigned long long>(m.foreign), static_cast<unsigned long long>(m.natives), static_cast<unsigned long long>(m.ends));
    LogLag(when);
}

uint64_t OpHashIn(R::Dictionaries const& d, R::OpRef ref) {
    return ref && ref <= d.ops.size() ? d.ops[ref - 1].pathHash : 0;
}
uint64_t KeyIdentityIn(R::Dictionaries const& d, R::KeyRef ref) {
    if (!ref || ref > d.keys.size()) return 0;
    R::KeyDef const& k = d.keys[ref - 1];
    return R::KeyIdentity(OpHashIn(d, k.op), k.pass, k.n);
}
uint64_t OpIdentityIn(R::Dictionaries const& d, R::OpRef ref) {
    if (!ref || ref > d.ops.size()) return 0;
    R::OpDef const& op = d.ops[ref - 1];
    return op.form == R::OpForm::Copy && op.key ? R::CopyIdentity(op.pathHash, KeyIdentityIn(d, op.key)) : op.pathHash;
}

struct Canon {
    R::ObjectKind kind = R::ObjectKind::None;
    uint64_t key = 0;
    bool operator==(Canon const&) const = default;
};
Canon CanonOf(R::ObjectName const& o, R::Dictionaries const& d) {
    Canon c{o.kind, 0};
    switch (o.kind) {
        case R::ObjectKind::Synced: c.key = o.ref; break;
        case R::ObjectKind::Actor:
            if (!o.ref || o.ref > d.actors.size()) c.key = o.pathHash;
            else if (R::ActorDef const& a = d.actors[o.ref - 1]; a.form == R::ActorForm::Keyed) c.key = KeyIdentityIn(d, a.key);
            else c.key = a.pathHash;
            break;
        case R::ObjectKind::Object:
        case R::ObjectKind::Unnamed:
        case R::ObjectKind::Member: c.key = o.pathHash; break;
        default: break;
    }
    return c;
}
std::string CanonText(Canon const& c) {
    switch (c.kind) {
        case R::ObjectKind::None: return "None";
        case R::ObjectKind::Synced: return "id " + std::to_string(c.key);
        case R::ObjectKind::Player: return "the player's controller";
        default: return Hex(c.key);
    }
}

std::string LevelIn(R::Dictionaries const& d, R::OpRef ref) {
    for (int hops = 0; hops < 4 && ref && ref <= d.ops.size(); ++hops) {
        R::OpDef const& op = d.ops[ref - 1];
        if (op.form == R::OpForm::Placed) return op.level && op.level <= d.levels.size() ? d.levels[op.level - 1].package : std::string("?");
        ref = op.key && op.key <= d.keys.size() ? d.keys[op.key - 1].op : 0;
    }
    return "?";
}

struct Described {
    std::string what, level, text;
};
Described Describe(R::TraceItem const& t, R::Dictionaries const& d) {
    char buf[256];
    return std::visit(
        [&](auto const& x) -> Described {
            using T = std::decay_t<decltype(x)>;
            if constexpr (std::is_same_v<T, R::Activation>) {
                snprintf(buf, sizeof buf, "inputs 0x%x vars %08x outputs %s", x.inputs, x.varHash, R::HexOf(x.outputs).c_str());
                return {"activation of " + Hex(OpIdentityIn(d, x.op)), LevelIn(d, x.op), buf};
            } else if constexpr (std::is_same_v<T, R::UpdateInput>) {
                snprintf(buf, sizeof buf, "inputs 0x%x", x.inputs);
                return {"update with an input of " + Hex(OpIdentityIn(d, x.op)), LevelIn(d, x.op), buf};
            } else if constexpr (std::is_same_v<T, R::End>) {
                snprintf(buf, sizeof buf, "outputs %s vars %08x", R::HexOf(x.outputs).c_str(), x.varHash);
                return {"end of " + Hex(OpIdentityIn(d, x.op)), LevelIn(d, x.op), buf};
            } else if constexpr (std::is_same_v<T, R::Fired>) {
                std::string outputs = x.allOutputs ? "all" : std::to_string(x.outputs.size());
                snprintf(buf, sizeof buf, "outputs %s instigator %s originator %s queued %d kind %d queues %d", outputs.c_str(),
                         CanonText(CanonOf(x.instigator, d)).c_str(), CanonText(CanonOf(x.originator, d)).c_str(), x.fromQueued ? 1 : 0,
                         static_cast<int>(x.kind), x.queues ? 1 : 0);
                return {"event " + Hex(OpIdentityIn(d, x.event)), LevelIn(d, x.event), buf};
            } else if constexpr (std::is_same_v<T, R::PlotWritten>) {
                snprintf(buf, sizeof buf, "%d = 0x%x", x.index, x.raw);
                return {std::string("plot ") + (x.kind == R::PlotKind::Bool ? "bool" : x.kind == R::PlotKind::Int ? "int" : "float"), "-", buf};
            } else if constexpr (std::is_same_v<T, R::Request>) {
                snprintf(buf, sizeof buf, "0x%x", x.requested);
                std::string level = x.level && x.level <= d.levels.size() ? d.levels[x.level - 1].package : std::string("?");
                return {"level request", level, buf};
            } else if constexpr (std::is_same_v<T, R::Retouched>) {
                snprintf(buf, sizeof buf, "state %d", x.state);
                return {"retouch of " + CanonText(CanonOf(x.trigger, d)), "-", buf};
            } else if constexpr (std::is_same_v<T, R::Conversation>) {
                snprintf(buf, sizeof buf, "%s node %s activated %d", CanonText(CanonOf(x.conversation, d)).c_str(), Hex(OpIdentityIn(d, x.node)).c_str(),
                         x.activated ? 1 : 0);
                return {"conversation", LevelIn(d, x.node), buf};
            } else {
                return {"made by key " + Hex(KeyIdentityIn(d, x.key)), "-", x.hostName + " (" + CanonText(CanonOf(x.made, d)) + ")"};
            }
        },
        t);
}

bool Same(R::TraceItem const& a, R::Dictionaries const& da, R::TraceItem const& b, R::Dictionaries const& db) {
    if (a.index() != b.index()) return false;
    return std::visit(
        [&](auto const& x) -> bool {
            using T = std::decay_t<decltype(x)>;
            T const& y = std::get<T>(b);
            if constexpr (std::is_same_v<T, R::Activation>)
                return OpIdentityIn(da, x.op) == OpIdentityIn(db, y.op) && x.inputs == y.inputs && x.varHash == y.varHash && x.outputs == y.outputs;
            else if constexpr (std::is_same_v<T, R::UpdateInput>)
                return OpIdentityIn(da, x.op) == OpIdentityIn(db, y.op) && x.inputs == y.inputs;
            else if constexpr (std::is_same_v<T, R::End>)
                return OpIdentityIn(da, x.op) == OpIdentityIn(db, y.op) && x.outputs == y.outputs && x.varHash == y.varHash;
            else if constexpr (std::is_same_v<T, R::Fired>)
                return OpIdentityIn(da, x.event) == OpIdentityIn(db, y.event) && x.allOutputs == y.allOutputs && x.outputs == y.outputs &&
                       CanonOf(x.instigator, da) == CanonOf(y.instigator, db) && CanonOf(x.originator, da) == CanonOf(y.originator, db) &&
                       x.fromQueued == y.fromQueued && x.kind == y.kind && x.queues == y.queues;
            else if constexpr (std::is_same_v<T, R::PlotWritten>)
                return x.kind == y.kind && x.index == y.index && x.raw == y.raw;
            else if constexpr (std::is_same_v<T, R::Request>) {
                std::string la = x.level && x.level <= da.levels.size() ? da.levels[x.level - 1].package : "";
                std::string lb = y.level && y.level <= db.levels.size() ? db.levels[y.level - 1].package : "";
                return la == lb && x.requested == y.requested;
            } else if constexpr (std::is_same_v<T, R::Retouched>)
                return CanonOf(x.trigger, da) == CanonOf(y.trigger, db) && x.state == y.state;
            else if constexpr (std::is_same_v<T, R::Conversation>)
                return CanonOf(x.conversation, da) == CanonOf(y.conversation, db) && CanonOf(x.owner, da) == CanonOf(y.owner, db) &&
                       CanonOf(x.target, da) == CanonOf(y.target, db) && OpIdentityIn(da, x.node) == OpIdentityIn(db, y.node) && x.activated == y.activated;
            else
                return KeyIdentityIn(da, x.key) == KeyIdentityIn(db, y.key) && CanonOf(x.made, da) == CanonOf(y.made, db);
        },
        a);
}

R::OpRef OpOf(R::TraceItem const& t) {
    return std::visit(
        [](auto const& x) -> R::OpRef {
            using T = std::decay_t<decltype(x)>;
            if constexpr (std::is_same_v<T, R::Activation> || std::is_same_v<T, R::UpdateInput> || std::is_same_v<T, R::End>) return x.op;
            else if constexpr (std::is_same_v<T, R::Fired>) return x.event;
            else if constexpr (std::is_same_v<T, R::Conversation>) return x.node;
            else return 0;
        },
        t);
}

std::string OurPath(R::TraceItem const& t) {
    std::string path = rec::OpPathOf(OpOf(t));
    return path.empty() ? std::string() : " (" + path + ")";
}

std::string HostPath(Stream const& s, R::TraceItem const& t) {
    R::OpRef ref = OpOf(t);
    UObject* op = nullptr;
    if (!ref) return {};
    Res r = ResolveOp(s, ref, &op);
    return r == Res::Ok ? " (" + kismet::PathOf(op) + ")" : std::string(" (") + ResText(r) + " here)";
}

bool Compare(Stream const& s, uint32_t pass, std::string const& sub, std::vector<R::TraceItem> const& a, std::vector<R::TraceItem> const& b) {
    R::Dictionaries const& dh = s.entries;
    R::Dictionaries const& db = rec::WorldDictionaries();
    size_t n = std::max(a.size(), b.size()), shown = 0;
    std::string unit = sub.empty() ? std::string() : ", its gap's sub-pass of " + sub;
    for (size_t k = 0; k < n && shown < 5; ++k) {
        bool have = k < a.size(), mine = k < b.size();
        if (have && mine && Same(a[k], dh, b[k], db)) continue;
        Described h = have ? Describe(a[k], dh) : Described{"nothing", "-", "-"};
        Described o = mine ? Describe(b[k], db) : Described{"nothing", "-", "-"};
        if (mine) o.text += OurPath(b[k]);
        std::string what = have ? h.what : o.what;
        if (!shown++) {
            ++g_o.mismatches;
            net::TraceMismatch(pass, have ? OpHash(s, OpOf(a[k])) : OpHashIn(db, OpOf(b[k])));
            if (g_o.mismatches > kLogged) return false;
            if (have) h.text += HostPath(s, a[k]);
            APlayerController* pc = LocalPlayerController();
            float story = pc && pc->WorldInfo ? pc->WorldInfo->GameTimeSeconds : -1;
            Log("OUT OF SYNC pass %u (world %u, story %.2f%s): first difference %s (level %s) at item %zu of %zu/%zu: host %s %s, here %s %s", pass,
                g_o.kismetWorld, story, unit.c_str(), what.c_str(), (have ? h.level : o.level).c_str(), k, a.size(), b.size(), h.what.c_str(),
                h.text.c_str(), o.what.c_str(), o.text.c_str());
        } else {
            if (have) h.text += HostPath(s, a[k]);
            Log("  also %s: host %s %s, here %s %s", what.c_str(), h.what.c_str(), h.text.c_str(), o.what.c_str(), o.text.c_str());
        }
    }
    return shown > 0;
}

struct Pending {
    R::Placed const* placed = nullptr;
    uint64_t op = 0;
    uint64_t variable = 0;
    R::Exact const* exact = nullptr;
    bool done = false;
    char const* how = nullptr;
};

void TestFire() {
    UObject* event = std::exchange(g_o.fireEvent, nullptr).Held();
    if (!event) return Log("lockstep: test: the armed event is gone: not fired");
    APlayerController* pc = LocalPlayerController();
    std::vector<int> const first{0};
    g_applying = true;
    bool fired = kismet::FireEventObject(event, static_cast<USequenceEvent*>(event)->Originator, pc ? pc->Pawn : nullptr, &first, false);
    g_applying = false;
    Log("lockstep: test: event %s fired here in pass %u of world %u, not the host's (%s)", kismet::PathOf(event).c_str(), g_o.nextPass,
        g_o.kismetWorld, fired ? "fired" : "no parent sequence: not fired");
}

void ApplyTrigger(Stream const& s, R::Trigger const& t);

class Driver final : public rec::Replay {
public:
    void Begin(Stream const& s, std::vector<R::Placed> const& inputs, uint32_t pass, bool sub) {
        stream_ = &s, pass_ = pass, sub_ = sub;
        pending_.clear();
        owed_.clear();
        for (R::Placed const& p : inputs) {
            Pending q;
            q.placed = &p;
            q.op = OpIdentityIn(s.entries, p.place.op);
            if (auto const* d = std::get_if<R::Draw>(&p.input))
                q.variable = d->source == R::DrawSource::FindByTag ? OpIdentityIn(s.entries, d->variable) : OpHash(s, d->variable);
            if (auto const* e = std::get_if<R::Event>(&p.input)) q.exact = &e->exact;
            else if (auto const* w = std::get_if<R::Plot>(&p.input)) q.exact = &w->exact;
            else if (auto const* l = std::get_if<R::Preload>(&p.input)) q.exact = &l->exact;
            else if (auto const* sq = std::get_if<R::Squad>(&p.input)) q.exact = &sq->exact;
            else if (auto const* c = std::get_if<R::Collision>(&p.input)) q.exact = &c->exact;
            else if (auto const* m = std::get_if<R::Matinee>(&p.input)) q.exact = &m->exact;
            else if (auto const* t = std::get_if<R::Trigger>(&p.input)) q.exact = &t->exact;
            pending_.push_back(q);
        }
    }
    void End() { stream_ = nullptr; }

    void Observe() override {
        if (owed_.empty()) return;
        std::vector<std::pair<USequenceOp*, std::vector<R::VarValue>>> owed;
        owed.swap(owed_);
        for (auto const& [op, vars] : owed) WriteValues(op, vars, *stream_);
    }

    bool Due(rec::Here const& h, bool ends) override {
        if (!stream_) return false;
        if (!ends && g_o.fireEvent.Kept()) return TestFire(), true;
        for (Pending& p : pending_) {
            if (p.done || !p.exact || p.op != h.identity || p.placed->place.slot != h.slot || p.placed->place.call != h.j || p.exact->after != h.after ||
                p.placed->place.queueCalls != h.q)
                continue;
            if (!ends && p.exact->items != h.t) return false;
            p.done = true;
            if (ends) {
                p.how = "at its place's end", ++g_o.injectedAtPlaceEnd;
                Divergence("the host's input came after more of its place than ours had", InputOf(p) + ": its item count " + std::to_string(p.exact->items) +
                                                                                             ", ours " + std::to_string(h.t) + ": injected at its place's end");
            } else {
                p.how = "at its place";
            }
            Inject(p);
            return true;
        }
        return false;
    }

    bool FrameEnds(rec::Here const& f) override {
        if (!stream_) return false;
        for (Pending& p : pending_) {
            if (p.done || p.op != f.identity || p.placed->place.slot != f.slot || p.placed->place.call != f.j) continue;
            if (auto const* d = std::get_if<R::Draw>(&p.placed->input); d && d->source == R::DrawSource::FindByTag) {
                UObject* place = nullptr;
                if (ResolveOp(*stream_, p.placed->place.op, &place) == Res::Ok && place && place->IsA(USequence::StaticClass())) continue;
                p.done = true;
                p.how = "at its call's return";
                LateFound(p, *d, "at its call's return, not asked for here");
                return true;
            }
            if (auto const* d = std::get_if<R::Draw>(&p.placed->input); d && d->source == R::DrawSource::PlayerClear && f.slot == rec::Slot::Update) {
                UObject* place = nullptr;
                if (ResolveOp(*stream_, p.placed->place.op, &place) != Res::Ok || !matinee::Split(place)) continue;
                p.done = true;
                p.how = "at its matinee update's return";
                rec::OnClearAtReturn(place, d->n);
                if (d->value) net::FollowHostClear("at its matinee update's return");
                return true;
            }
            if (!p.exact || p.exact->after) continue;
            p.done = true;
            p.how = "at its call's return", ++g_o.injectedAtFrame;
            Divergence("the host's input whose place didn't come in its call here", InputOf(p) + ": its q " + std::to_string(p.placed->place.queueCalls) +
                                                                                       ": injected at the call's return");
            Inject(p);
            return true;
        }
        return false;
    }

    bool Answer(UObject* op, rec::Slot slot, uint32_t j, R::DrawSource source, uint32_t site, UObject* variable, uint32_t n,
                uint32_t* value, R::Value* answer) override {
        if (!stream_) return false;
        uint64_t hash = rec::OpIdentityOf(op), var = variable ? rec::PathHashOf(variable) : 0;
        for (Pending& p : pending_) {
            auto const* d = std::get_if<R::Draw>(&p.placed->input);
            if (p.done || !d || d->source != source || p.op != hash || p.placed->place.slot != slot || p.placed->place.call != j) continue;
            if (d->n != n ||
                ((source == R::DrawSource::NativeRand || source == R::DrawSource::ConvTest || source == R::DrawSource::Seat) && d->siteRva != site) ||
                ((source == R::DrawSource::RandomInt || source == R::DrawSource::RandomFloat) && p.variable != var))
                continue;
            p.done = true;
            *value = d->value;
            if (answer) *answer = d->answer;
            ++g_o.answered;
            return true;
        }
        if (source == R::DrawSource::Seed) return false;
        if (++g_o.ours <= kLogged)
            Log("lockstep: WARNING a draw at pass %u of world %u without the host's value: %s of %s (call %u, slot %u, %s 0x%x, n %u): ours",
                pass_, g_o.kismetWorld,
                source == R::DrawSource::NativeRand ? "native rand" : source == R::DrawSource::Seed ? "the seed"
                : source == R::DrawSource::ConvTest                                                 ? "a conversation test"
                : source == R::DrawSource::PlayerClear                                              ? "a player clear"
                : source == R::DrawSource::StartCheck                                               ? "a conversation start's player check"
                : source == R::DrawSource::Seat                                                     ? "a seat slot's call"
                : source == R::DrawSource::HackOwner                                                ? "a mission hack's owner"
                : source == R::DrawSource::TimerClock                                               ? "a designer timer's clock"
                : source == R::DrawSource::FactoryTry                                               ? "an actor factory's try"
                : source == R::DrawSource::LootOwner                                                ? "a loot screen's owner"
                : source == R::DrawSource::TutorialGate                                             ? "a tutorial step's gate"
                                                                                                    : "random variable",
                kismet::PathOf(op).c_str(), j, static_cast<unsigned>(slot), variable ? kismet::PathOf(variable).c_str() : "site", site, n);
        net::Diverged("our draw without the host's value");
        return false;
    }

    bool SeatPending(UObject* op, uint32_t kind, uint32_t* value) override {
        if (!stream_) return false;
        uint64_t const hash = rec::OpIdentityOf(op);
        for (Pending const& p : pending_) {
            auto const* d = std::get_if<R::Draw>(&p.placed->input);
            if (p.done || !d || d->source != R::DrawSource::Seat || p.op != hash || d->siteRva != kind) continue;
            *value = d->value;
            return true;
        }
        return false;
    }

    Pending* TakeRead(R::DrawSource source, uint64_t subject, uint32_t n) {
        if (!stream_) return nullptr;
        for (Pending& p : pending_) {
            auto const* d = std::get_if<R::Draw>(&p.placed->input);
            if (p.done || !d || d->source != source || p.variable != subject || d->n != n) continue;
            p.done = true;
            return &p;
        }
        return nullptr;
    }
    void LateFound(Pending const& p, R::Draw const& d, char const* where) {
        UObject* variable = nullptr;
        if (ResolveOp(*stream_, d.variable, &variable) != Res::Ok || !variable)
            return Divergence("the host's find-by-tag variable isn't here", Hex(p.variable) + ": its answer " + where + " not written");
        ++rec::Found().late, ++rec::FoundOf(variable).late;
        std::vector<UObject*> const before = FoundHeld(variable);
        WriteFound(variable, d, *stream_, where);
        if (FoundHeld(variable) != before && p.how == std::string_view("at the pass's end"))
            Divergence("the host's find-by-tag answer our unit never asked for, written at the pass's end",
                       kismet::PathOf(variable) + " (n " + std::to_string(d.n) + ")");
    }

    bool FindByTag(UObject* variable, uint32_t n) override {
        Pending* p = TakeRead(R::DrawSource::FindByTag, rec::OpIdentityOf(variable), n);
        if (!p) return false;
        p->how = "at its read";
        ++rec::Found().taken, ++rec::FoundOf(variable).taken;
        WriteFound(variable, std::get<R::Draw>(p->placed->input), *stream_, "at its read");
        return true;
    }

    void PassEnd() override {
        if (!stream_) return;
        for (Pending& p : pending_) {
            if (p.done) continue;
            if (p.exact) {
                p.done = true;
                p.how = "at the pass's end";
                ++g_o.injectedAtEnd;
                Divergence("an input whose call didn't come here", InputOf(p) + ": injected at the pass's end");
                Inject(p);
                continue;
            }
            if (auto const* d = std::get_if<R::Draw>(&p.placed->input); d && d->source == R::DrawSource::FindByTag) {
                p.done = true;
                p.how = "at the pass's end";
                LateFound(p, *d, "at the pass's end, not asked for here");
                continue;
            }
            if (std::holds_alternative<R::Draw>(p.placed->input)) {
                if (g_o.dropped++ < 20) {
                    R::Draw const& d = std::get<R::Draw>(p.placed->input);
                    UObject* op = nullptr;
                    Res r = ResolveOp(*stream_, p.placed->place.op, &op);
                    Log("lockstep: the host's draw (source %d, site 0x%x, n %u, call %u) at pass %u not asked for here: %s",
                        static_cast<int>(d.source), d.siteRva, d.n, p.placed->place.call, pass_,
                        r == Res::Ok ? kismet::PathOf(op).c_str() : ResText(r));
                }
                net::Diverged("the host's draw not asked for here");
                continue;
            }
            if (auto const* h = std::get_if<R::Hit>(&p.placed->input)) {
                p.done = true;
                p.how = "at the pass's end";
                UObject* target = nullptr;
                Res const r = ResolveObject(*stream_, h->target, &target);
                if (r == Res::Ok && target && target->IsA(AActor::StaticClass())) {
                    net::ApplyHostHit(static_cast<AActor*>(target), *h, "our step didn't make it");
                } else {
                    if (g_o.hitsUnnamed++ < 20)
                        Log("lockstep: WARNING the host's hit at pass %u (%s n %u) on an actor %s: dropped", pass_, Hex(p.op).c_str(), h->n,
                            ReferentText(h->target, r).c_str());
                    net::Diverged("the host's hit in its pass on an actor not here alive");
                }
                continue;
            }
            if (auto const* c = std::get_if<R::PlaceableSet>(&p.placed->input)) {
                p.done = true;
                p.how = "not made here";
                UObject* placeable = nullptr;
                bool const named = ResolveObject(*stream_, c->placeable, &placeable) == Res::Ok && placeable;
                Log("lockstep: WARNING the host's placeable change at pass %u (%s, %s%s) not made here: %s", pass_, Hex(p.op).c_str(),
                    c->taken ? "taken" : "refused", c->completed ? ", completed in its call" : "",
                    named ? kismet::PathOf(placeable).c_str() : "its placeable not found here");
                net::Diverged("the host's placeable change in its pass not made here");
                continue;
            }
            if (std::holds_alternative<R::TimedEnd>(p.placed->input))
                Divergence(p.placed->place.slot == R::Slot::DeActivated ? "the host's answer to a step that asks the world whose end didn't come here"
                                                                         : "the host's timed end whose update didn't come here",
                           Hex(p.op) + " (its outputs not applied)");
            else if (std::holds_alternative<R::Running>(p.placed->input)) {
                ++g_o.runningUntaken;
                Divergence("the host's running step's update not taken here", Hex(p.op));
            }
        }
        Observe();
        net::AfterUnitHits();
        if (!sub_) g_hostPreloads.clear();
    }

    R::Hit const* TakeHit(UObject* op, rec::Slot slot, uint32_t j, uint32_t, AActor* target) override {
        if (!stream_) return nullptr;
        uint64_t const hash = rec::OpIdentityOf(op);
        for (Pending& p : pending_) {
            auto const* h = std::get_if<R::Hit>(&p.placed->input);
            if (p.done || !h || p.op != hash || p.placed->place.slot != slot || p.placed->place.call != j) continue;
            UObject* host = nullptr;
            if (ResolveObject(*stream_, h->target, &host, Life::Named) != Res::Ok || host != target) continue;
            p.done = true;
            p.how = "at its call";
            ++g_o.hitsTaken;
            return h;
        }
        return nullptr;
    }

    R::PlaceableSet const* TakePlaceableSet(UObject* op, rec::Slot slot, uint32_t j, AActor* placeable, bool anyPlace) override {
        if (!stream_) return nullptr;
        uint64_t const hash = op ? rec::OpIdentityOf(op) : 0;
        for (Pending& p : pending_) {
            auto const* c = std::get_if<R::PlaceableSet>(&p.placed->input);
            if (p.done || !c) continue;
            if (!anyPlace && (p.op != hash || p.placed->place.slot != slot || p.placed->place.call != j)) continue;
            UObject* host = nullptr;
            if (ResolveObject(*stream_, c->placeable, &host, Life::Named) != Res::Ok || host != placeable) continue;
            p.done = true;
            p.how = anyPlace ? "at the pass's end" : "at its call";
            ++g_o.placeableSetsTaken;
            return c;
        }
        return nullptr;
    }

    R::TimedEnd const* TakeEnd(UObject* op, R::Slot slot, uint32_t j) {
        Pending* p = Find<R::TimedEnd>(op, slot, j);
        return p ? &std::get<R::TimedEnd>(p->placed->input) : nullptr;
    }
    R::Running const* TakeRunning(UObject* op, uint32_t j) {
        Pending* p = Find<R::Running>(op, R::Slot::Update, j);
        return p ? &std::get<R::Running>(p->placed->input) : nullptr;
    }
    void Owe(USequenceOp* op, std::vector<R::VarValue> const& vars) { owed_.push_back({op, vars}); }
    Stream const* stream() const { return stream_; }
    std::vector<Pending> const& pending() const { return pending_; }

private:
    template <class T> Pending* Find(UObject* op, R::Slot slot, uint32_t j) {
        if (!stream_) return nullptr;
        uint64_t hash = rec::OpIdentityOf(op);
        for (Pending& p : pending_)
            if (!p.done && p.op == hash && p.placed->place.slot == slot && p.placed->place.call == j &&
                std::holds_alternative<T>(p.placed->input))
                return p.done = true, &p;
        return nullptr;
    }

    static std::string InputOf(Pending const& p) {
        return (std::holds_alternative<R::Event>(p.placed->input)  ? "an event of "
                : std::holds_alternative<R::Plot>(p.placed->input) ? "a plot write in "
                : std::holds_alternative<R::Squad>(p.placed->input) ? "a squad change in "
                : std::holds_alternative<R::Collision>(p.placed->input) ? "a collision change in "
                : std::holds_alternative<R::Matinee>(p.placed->input)   ? "a matinee restart in "
                : std::holds_alternative<R::Trigger>(p.placed->input)   ? "a streaming trigger change in "
                                                                    : "a matinee preload in ") +
               Hex(p.op);
    }

    void Inject(Pending const& p) {
        ++g_o.injected;
        g_applying = true;
        if (auto const* e = std::get_if<R::Event>(&p.placed->input)) Fire(*stream_, *e, "in the pass");
        else if (auto const* w = std::get_if<R::Plot>(&p.placed->input)) Plot(*w);
        else if (auto const* q = std::get_if<R::Preload>(&p.placed->input)) Preload(*stream_, *q);
        else if (auto const* sq = std::get_if<R::Squad>(&p.placed->input)) Squad(*stream_, *sq, "in the pass");
        else if (auto const* c = std::get_if<R::Collision>(&p.placed->input)) Collision(*c, "in the pass");
        else if (auto const* m = std::get_if<R::Matinee>(&p.placed->input)) Matinee(*stream_, *m, pass_, true);
        else if (auto const* t = std::get_if<R::Trigger>(&p.placed->input)) {
            ApplyTrigger(*stream_, *t);
            g_o.passTriggerNamed = g_o.passTriggerNamed || t->trigger.kind != R::ObjectKind::None;
        }
        g_applying = false;
    }

public:
    static void Fire(Stream const& s, R::Event const& e, char const* where) {
        UObject* event = nullptr;
        Res r = ResolveOp(s, e.event, &event);
        if (r != Res::Ok || !event->IsA(USequenceEvent::StaticClass()))
            return Divergence("an event not fired", std::string(where) + ": " + Hex(OpHash(s, e.event)) + " " + ResText(r), OpHash(s, e.event));
        UObject *originator = nullptr, *instigator = nullptr;
        Res ro = ResolveReferent(s, e.originator, &originator), ri = ResolveReferent(s, e.instigator, &instigator);
        if (ro != Res::Ok || ri != Res::Ok) {
            if (g_o.divergences++ < kLogged)
                Log("lockstep: WARNING event %s %s: its originator %s, its instigator %s: fired without what isn't here", kismet::PathOf(event).c_str(),
                    where, ReferentText(e.originator, ro).c_str(), ReferentText(e.instigator, ri).c_str());
            net::Diverged("the host's event fired without its originator or instigator", OpHash(s, e.event));
        }
        if (event->IsA(UBioSeqEvt_PlayerInput::StaticClass())) CallFunction(event, L"PublishLinkedVariableValues", nullptr, true);
        std::vector<int> outputs(e.outputs.begin(), e.outputs.end());
        if (!kismet::FireEventObject(event, originator, instigator, e.allOutputs ? nullptr : &outputs, e.pushTop))
            return Divergence("an event not fired", std::string(where) + ": " + kismet::PathOf(event) + " (no parent sequence)");
        WriteValues(static_cast<USequenceOp*>(event), e.vars, s);
    }
    static void Plot(R::Plot const& w) {
        net::ApplyHostPlot(static_cast<int>(w.kind), w.index, w.raw, w.evaluateAchievement);
    }
    static void Preload(Stream const& s, R::Preload const& q) {
        UObject *sequence = nullptr, *op = nullptr;
        Res rs = ResolveOp(s, q.sequence, &sequence), ro = ResolveOp(s, q.op, &op);
        if (rs != Res::Ok || ro != Res::Ok || !op->IsA(USequenceOp::StaticClass()))
            return Divergence("the host's matinee preload not queued", Hex(OpHash(s, q.op)) + " " + ResText(ro) + " into " + ResText(rs), OpHash(s, q.op));
        auto& links = static_cast<USequenceOp*>(op)->InputLinks;
        if (links.Count() > 1) links.GetData()[1].bHasImpulse = 1;
        g_hostPreloads.insert(op);
        if (!rec::QueueOp(sequence, op, false)) return Divergence("the host's matinee preload not queued", kismet::PathOf(op) + " (not into a sequence)");
        ++g_o.preloads;
    }

    static void Collision(R::Collision const& c, char const* where) {
        if (c.pawn.kind != R::ObjectKind::Synced)
            return Divergence("the host's collision change not applied", std::string(where) + ": its pawn isn't a synced one");
        net::ApplyHostCollision(c.pawn.ref, c.bits);
        ++g_o.collisions;
    }

    static void Squad(Stream const& s, R::Squad const& q, char const* where) {
        if (q.pawn.kind != R::ObjectKind::Synced) return Divergence("the host's squad change not applied", std::string(where) + ": its pawn isn't a synced one");
        UObject* squad = nullptr;
        switch (q.form) {
            case R::SquadForm::None:
                if (net::ClientPawnHasSquad(q.pawn.ref))
                    return Divergence("the host's squad None has no writer here", std::string(where) + ": synced id " + std::to_string(q.pawn.ref));
                break;
            case R::SquadForm::Player:
                if (!(squad = net::OurPlayerSquad())) return Divergence("the host's squad change not applied", std::string(where) + ": no player squad here");
                break;
            case R::SquadForm::Placed:
                if (Res r = ResolveObject(s, q.squad, &squad); r != Res::Ok)
                    return Divergence("the host's squad change not applied", std::string(where) + ": its squad " + ReferentText(q.squad, r));
                break;
            case R::SquadForm::Hacked: {
                UObject* source = nullptr;
                if (Res r = ResolveObject(s, q.squad, &source); r != Res::Ok)
                    return Divergence("the host's squad change not applied", std::string(where) + ": its hacked squad's source " + ReferentText(q.squad, r));
                if (!(squad = net::MakeHackedSquad(source)))
                    return Divergence("the host's squad change not applied", std::string(where) + ": " + kismet::PathOf(source) + " made no hacked squad here");
                break;
            }
            case R::SquadForm::Owned:
                if (!(squad = net::MakeOwnedSquad(q.pawn.ref, q.squad.pathHash)))
                    return Divergence("the host's squad change not applied", std::string(where) + ": the squad synced id " + std::to_string(q.pawn.ref) +
                                                                                 " owns made no squad here");
                break;
            case R::SquadForm::Other:
                return Divergence("the host's squad made at run time can't be made here", std::string(where) + ": synced id " + std::to_string(q.pawn.ref));
        }
        net::ApplyHostSquad(q.pawn.ref, squad, q.member);
        ++g_o.squads;
    }

    static void Matinee(Stream const& s, R::Matinee const& m, uint32_t pass, bool inPass) {
        UObject* op = nullptr;
        Res r = ResolveOp(s, m.op, &op);
        if (r != Res::Ok || !op->IsA(USeqAct_Interp::StaticClass()))
            return Divergence("the host's matinee state not applied", Hex(OpHash(s, m.op)) + " " + ResText(r), OpHash(s, m.op));
        net::BeginDrivenUnit();
        matinee::ApplyHost(op, FloatOf(m.positionBits), m.flags, pass, inPass);
        net::EndDrivenUnit();
        ++g_o.matinees;
    }

private:
    Stream const* stream_ = nullptr;
    uint32_t pass_ = 0;
    bool sub_ = false;
    std::vector<Pending> pending_;
    std::vector<std::pair<USequenceOp*, std::vector<R::VarValue>>> owed_;
};
Driver g_driver;

char const* SlotName(R::Slot slot) {
    switch (slot) {
        case R::Slot::Activated: return "Activated";
        case R::Slot::Update: return "Update";
        case R::Slot::DeActivated: return "DeActivated";
        default: return "Script";
    }
}

std::string ExactOf(R::Input const& input) {
    R::Exact const* e = nullptr;
    if (auto const* v = std::get_if<R::Event>(&input)) e = &v->exact;
    else if (auto const* w = std::get_if<R::Plot>(&input)) e = &w->exact;
    else if (auto const* l = std::get_if<R::Preload>(&input)) e = &l->exact;
    else if (auto const* q = std::get_if<R::Squad>(&input)) e = &q->exact;
    else if (auto const* c = std::get_if<R::Collision>(&input)) e = &c->exact;
    else if (auto const* m = std::get_if<R::Matinee>(&input)) e = &m->exact;
    else if (auto const* t = std::get_if<R::Trigger>(&input)) e = &t->exact;
    return e ? std::string(e->after ? " after" : "") + " t" + std::to_string(e->items) : std::string();
}

template <class OpText> std::string InputWhat(R::Input const& input, OpText const& op) {
    char buf[96];
    return std::visit(
        [&](auto const& x) -> std::string {
            using T = std::decay_t<decltype(x)>;
            if constexpr (std::is_same_v<T, R::Event>) {
                return "event " + op(x.event) + (x.queues ? " (queues)" : "");
            } else if constexpr (std::is_same_v<T, R::Plot>) {
                snprintf(buf, sizeof buf, "plot %s %d = 0x%x", x.kind == R::PlotKind::Bool ? "bool" : x.kind == R::PlotKind::Int ? "int" : "float", x.index, x.raw);
                return buf;
            } else if constexpr (std::is_same_v<T, R::Preload>) {
                return "matinee preload " + op(x.op);
            } else if constexpr (std::is_same_v<T, R::TimedEnd>) {
                return "timed end " + op(x.op);
            } else if constexpr (std::is_same_v<T, R::Running>) {
                return "running " + op(x.op);
            } else if constexpr (std::is_same_v<T, R::Squad>) {
                return "squad of synced id " + std::to_string(x.pawn.ref);
            } else if constexpr (std::is_same_v<T, R::Collision>) {
                return "collision of synced id " + std::to_string(x.pawn.ref);
            } else if constexpr (std::is_same_v<T, R::Hit>) {
                return "hit " + std::to_string(x.n) + " in its place";
            } else if constexpr (std::is_same_v<T, R::PlaceableSet>) {
                return std::string("placeable change, ") + (x.taken ? "taken" : "refused") + (x.completed ? ", completed in its call" : "");
            } else if constexpr (std::is_same_v<T, R::Matinee>) {
                return "matinee restart " + op(x.op);
            } else if constexpr (std::is_same_v<T, R::Trigger>) {
                snprintf(buf, sizeof buf, "streaming trigger %016llx state %d", static_cast<unsigned long long>(x.trigger.pathHash), x.state);
                return buf;
            } else {
                return "draw";
            }
        },
        input);
}

void LogUnitInputs(Stream const& s, std::vector<R::Placed> const* host, std::vector<Pending> const* fired, std::vector<R::Placed> const& ours) {
    constexpr unsigned kEach = 20;
    auto hostOp = [&](R::OpRef ref) {
        UObject* o = nullptr;
        Res r = ResolveOp(s, ref, &o);
        return r == Res::Ok ? kismet::PathOf(o) : Hex(OpHash(s, ref)) + " (" + ResText(r) + " here)";
    };
    auto ourOp = [](R::OpRef ref) { return rec::OpPathOf(ref); };
    unsigned shown = 0;
    for (size_t i = 0; host && i < host->size(); ++i) {
        R::Placed const& p = (*host)[i];
        if (std::holds_alternative<R::Draw>(p.input) || shown++ >= kEach) continue;
        Pending const* f = fired && i < fired->size() ? &(*fired)[i] : nullptr;
        Log("  the host's input %zu: %s at [%s %s j%u q%u%s]: %s here", i, InputWhat(p.input, hostOp).c_str(), hostOp(p.place.op).c_str(), SlotName(p.place.slot),
            p.place.call, p.place.queueCalls, ExactOf(p.input).c_str(), f && f->how ? f->how : f && f->done ? "taken" : "not at all");
    }
    shown = 0;
    for (size_t i = 0; i < ours.size(); ++i) {
        R::Placed const& p = ours[i];
        if (std::holds_alternative<R::Draw>(p.input) || shown++ >= kEach) continue;
        Log("  our input %zu: %s at [%s %s j%u q%u%s]", i, InputWhat(p.input, ourOp).c_str(), ourOp(p.place.op).c_str(), SlotName(p.place.slot), p.place.call,
            p.place.queueCalls, ExactOf(p.input).c_str());
    }
}

bool NestedHere(Stream const& s, std::vector<USequence*>& list, std::string& why) {
    list.clear();
    USequence* root = GameRoot();
    auto notInOurWorld = [&](std::string const& level, ULevelStreaming* streaming) {
        auto host = g_o.hostLevels.find(level);
        if (streaming && !levelstate::AskedShown(levelstate::StageOf(streaming)) && g_o.regenerating.count(level) && host != g_o.hostLevels.end() && HostShows(host->second)) {
            g_o.regenerating.erase(level);
            streaming->bShouldBeLoaded = true;
            streaming->bShouldBeVisible = true;
            if (g_o.lines++ < 200) Log("lockstep: level %s: shown again (the host's generation)", level.c_str());
        }
        bool requested = streaming && (levelstate::AskedShown(levelstate::StageOf(streaming)) || ShowWaitsBehindCollect(level));
        if (!requested) net::Diverged("a level of the host's pass can't come here");
        else g_o.nestedWaited = level;
        return "level " + level + " isn't in our world yet (" + (requested ? "streaming" : "not requested here: a divergence") + ")";
    };
    for (size_t k = 0; k < g_o.nested.size(); ++k) {
        R::OpRef ref = g_o.nested[k];
        R::OpDef const* def = OpDefOf(s, ref);
        std::string level = def ? LevelName(s, def->level) : "?";
        ULevelStreaming* streaming = nullptr;
        LevelOfPackage(level, &streaming);
        if (streaming && TopsOf(level).empty()) return why = notInOurWorld(level, streaming), false;
        UObject* o = nullptr;
        Res r = ResolveOp(s, ref, &o);
        if (r == Res::Coming) {
            if (g_o.leftOut.insert(def ? def->pathHash : 0).second)
                Diverged("a nested sequence of the host's that nothing here brings", level + ": its conversation didn't start here");
            net::Diverged("a nested sequence of the host's that nothing here brings");
            return why = "the host's nested sequence of " + level + " can't come here (a divergence)", false;
        }
        if (r != Res::Ok || !o->IsA(USequence::StaticClass())) {
            if (g_o.leftOut.insert(def ? def->pathHash : 0).second)
                Divergence("a nested sequence of the host's not here", level + ": " + ResText(r) + " (left out of the pass)");
            continue;
        }
        if (o->Outer && o->Outer->IsA(ULevel::StaticClass()) && root) {
            bool attached = false;
            for (unsigned i = 0; i < root->NestedSequences.Count() && !attached; ++i) attached = root->NestedSequences.GetData()[i] == o;
            auto hostGeneration = g_o.hostGenerations.find(level);
            uint32_t ours = streaming ? rec::LevelGeneration(streaming) : 0;
            if (attached && streaming && hostGeneration != g_o.hostGenerations.end() && ours != hostGeneration->second) {
                if (ours > hostGeneration->second) {
                    if (g_o.generationsAhead.insert(level).second)
                        Diverged("a level shown here more often than on the host", level + ": generation " + std::to_string(ours) + ", the host's " +
                                                                                  std::to_string(hostGeneration->second));
                } else {
                    if (!levelstate::Visible(levelstate::StageOf(streaming))) return why = "level " + level + " shows here first, to be hidden for the host's newer generation", false;
                    if (levelstate::AskedShown(levelstate::StageOf(streaming)) && g_o.lines++ < 200)
                        Log("lockstep: level %s: generation %u here, the host's %u: hidden first, then shown again", level.c_str(), ours,
                            hostGeneration->second);
                    streaming->bShouldBeVisible = false;
                    g_o.regenerating.insert(level);
                    return why = "level " + level + " is hidden here first (the host showed it again: its generation " +
                                 std::to_string(hostGeneration->second) + ", ours " + std::to_string(ours) + ")",
                           false;
                }
            }
            if (!attached) return why = notInOurWorld(level, streaming), false;
        }
        list.push_back(static_cast<USequence*>(o));
    }
    return true;
}

std::string Coming(Stream const& s, R::ObjectName const& n, char const* what) {
    UObject* o = nullptr;
    if (n.kind == R::ObjectKind::Synced) {
        if (ResolveObject(s, n, &o) == Res::Ok) return {};
        std::string path = net::ClientLevelActorPath(n.ref);
        if (path.empty() || !LevelComing(PackageOf(path), false)) return {};
        ULevelStreaming* streaming = nullptr;
        bool const loaded = LevelOfPackage(PackageOf(path), &streaming) != nullptr;
        if (loaded && g_o.comingAsked.insert(n.ref).second)
            Log("lockstep: synced id %u: its level %s is loaded and not shown: in the world's pawn list now: %d", n.ref, PackageOf(path).c_str(),
                net::PawnInListNow(path) ? 1 : 0);
        return std::string(what) + " (synced id " + std::to_string(n.ref) + ", its level " + PackageOf(path) + ": " + levelstate::StageName(levelstate::StageOf(streaming)) +
               (loaded ? ", loaded" : "") + ") isn't here yet";
    }
    if (n.kind == R::ObjectKind::Member)
        return n.ref && n.ref <= s.entries.members.size() ? Coming(s, s.entries.members[n.ref - 1].holder, what) : std::string();
    Res const r = ResolveObject(s, n, &o);
    bool const placed = n.kind == R::ObjectKind::Actor && n.ref && n.ref <= s.entries.actors.size() &&
                        s.entries.actors[n.ref - 1].form != R::ActorForm::Keyed;
    if (r != Res::Coming && !(r == Res::Missing && placed)) return {};
    if (placed && !LevelComing(LevelName(s, s.entries.actors[n.ref - 1].level), false)) return {};
    return std::string(what) + " isn't here yet";
}

std::string Coming(Stream const& s, std::vector<R::VarValue> const& vars, char const* what) {
    for (R::VarValue const& v : vars)
        for (R::ObjectName const& n : v.value.objects)
            if (std::string why = Coming(s, n, what); !why.empty()) return why;
    return {};
}

std::string Coming(Stream const& s, R::Event const& e) {
    UObject* o = nullptr;
    if (ResolveOp(s, e.event, &o) == Res::Coming) {
        R::OpDef const* def = OpDefOf(s, e.event);
        std::string level = def ? LevelName(s, def->level) : "?";
        if (LevelComing(level, true)) return "the host's event " + Hex(OpHash(s, e.event)) + " of " + level + " isn't here yet";
    }
    for (std::string why : {Coming(s, e.originator, "an event's originator"), Coming(s, e.instigator, "an event's instigator"),
                            Coming(s, e.vars, "an object in an event's variables")})
        if (!why.empty()) return why;
    return {};
}

std::string Coming(Stream const& s, R::Collision const& c) {
    return Coming(s, c.pawn, "a collision change's pawn");
}

std::string Coming(Stream const& s, R::Hit const& h) {
    return Coming(s, h.target, "a hit's target");
}

std::string Coming(Stream const& s, R::PlaceableSet const& c) {
    return Coming(s, c.placeable, "a placeable change's placeable");
}

std::string Coming(Stream const& s, R::Squad const& q) {
    if (std::string why = Coming(s, q.pawn, "a squad change's pawn"); !why.empty()) return why;
    if (q.form == R::SquadForm::Placed || q.form == R::SquadForm::Hacked) return Coming(s, q.squad, "a squad change's squad");
    return {};
}

std::string SeatHold(Stream const& s, R::Draw const& d) {
    if (d.source != R::DrawSource::Seat || d.siteRva != 1 || !(d.value & 1u) || d.answer.objects.empty()) return {};
    UObject* car = nullptr;
    if (ResolveObject(s, d.answer.objects.front(), &car) != Res::Ok || !car) return {};
    std::string const path = kismet::PathOf(car);
    ULevelStreaming* streaming = nullptr;
    LevelOfPackage(PackageOf(path), &streaming);
    if (!streaming) return {};
    levelstate::Stage const stage = levelstate::StageOf(streaming);
    if (levelstate::Visible(stage)) return {};
    if (levelstate::Coming(stage)) return "the host's seat in " + path + ": its level isn't shown here yet (" + levelstate::StageName(stage) + ")";
    net::Diverged("the host's seat names a car whose level isn't coming here");
    return "the host's seat in " + path + ": its level isn't asked shown here (" + levelstate::StageName(stage) + ", a divergence)";
}

std::string Coming(Stream const& s, R::Draw const& d) {
    if (d.source == R::DrawSource::Seat) {
        for (R::ObjectName const& n : d.answer.objects)
            if (std::string why = Coming(s, n, "the host's seat's car"); !why.empty()) return why;
        return SeatHold(s, d);
    }
    if (d.source != R::DrawSource::FindByTag) return {};
    UObject* o = nullptr;
    if (ResolveOp(s, d.variable, &o) == Res::Coming) {
        R::OpDef const* def = OpDefOf(s, d.variable);
        std::string const level = def ? LevelName(s, def->level) : "?";
        if (LevelComing(level, true)) return "the host's find-by-tag variable " + Hex(OpHash(s, d.variable)) + " of " + level + " isn't here yet";
    }
    for (R::ObjectName const& n : d.answer.objects)
        if (std::string why = Coming(s, n, "a find-by-tag answer's actor"); !why.empty()) return why;
    return {};
}

std::string DropBeforeOurLoadStarts(Stream const& s, HostRecord const& r, size_t upTo) {
    std::unordered_map<std::string, uint16_t> at = g_o.hostLevelsHere;
    bool runIn = collect::RunWaiting();
    for (size_t k = r.gapFrom; k < upTo && k < r.gap.size(); ++k) {
        if (auto const* c = std::get_if<R::Collect>(&r.gap[k])) {
            if (c->purged.empty()) continue;
            if (!std::exchange(runIn, false)) break;
            continue;
        }
        auto const* x = std::get_if<R::Levels>(&r.gap[k]);
        if (!x) continue;
        std::string dropped;
        std::vector<std::string> heldBefore;
        for (R::LevelState const& l : x->changed) {
            std::string const package = LevelName(s, l.level);
            auto it = at.find(package);
            bool const held = it != at.end() && levelstate::EngineHolds(it->second);
            at[package] = l.flags;
            if (!held) continue;
            heldBefore.push_back(package);
            if (!levelstate::EngineHolds(l.flags) && dropped.empty()) dropped = package;
        }
        if (dropped.empty()) continue;
        bool busy = false;
        std::string waiting;
        auto started = [&](std::string const& package, bool holds) {
            ULevelStreaming* streaming = nullptr;
            LevelOfPackage(package, &streaming);
            if (!streaming) return;
            busy = busy || (levelstate::LoadInFlight(streaming) && !levelstate::NothingBrings(streaming));
            if (!holds || streaming->LoadedLevel || levelstate::LoadInFlight(streaming) || !streaming->bShouldBeLoaded) return;
            if (waiting.empty()) waiting = package;
        };
        for (auto const& [package, flags] : at) started(package, levelstate::EngineHolds(flags));
        for (std::string const& package : heldBefore) started(package, true);
        if (waiting.empty()) continue;
        if (collect::EngineUnloads() > 0) {
            Divergence("our load gate is closed where the host's engine had started a load",
                       "the host's drop of " + dropped + " at item " + std::to_string(k + 1) + " of gap " + std::to_string(r.pass.header.pass) +
                           " with its load of " + waiting + " started; ours not started, our pending-unload list holding " +
                           std::to_string(collect::EngineUnloads()) + " levels");
            return "a divergence";
        }
        g_o.dropWaitsOnLoad = busy;
        return "the host's drop of " + dropped + " at item " + std::to_string(k + 1) + " of gap " + std::to_string(r.pass.header.pass) +
               " waits for our engine to start its load of " + waiting + " (the host's had started it)";
    }
    return {};
}

bool GapReady(Stream const& s, HostRecord const& r, std::string& why, size_t items = SIZE_MAX, bool trailing = false) {
    g_o.dropWaitsOnLoad = false;
    bool const whole = items == SIZE_MAX;
    size_t const upTo = whole ? r.gap.size() : std::min(items, r.gap.size());
    auto checked = [&](size_t index, size_t place) { return index >= r.effectsFrom && (whole || place < upTo || (trailing && place == upTo)); };
    for (size_t i = 0; i < r.effects.size(); ++i) {
        auto const& [place, effect] = r.effects[i];
        if (r.gapApplied) break;
        if (!checked(i, place) || !std::holds_alternative<proto::StateCheck>(effect.message)) continue;
        std::unordered_map<std::string, uint16_t> at = g_o.hostLevelsHere;
        for (size_t k = 0; k < place && k < r.gap.size(); ++k)
            if (auto const* x = std::get_if<R::Levels>(&r.gap[k]))
                for (R::LevelState const& l : x->changed) at[LevelName(s, l.level)] = l.flags;
        for (auto const& [package, flags] : at) {
            if (levelstate::StageOfFlags(flags) != levelstate::Stage::Shown) continue;
            ULevelStreaming* streaming = nullptr;
            LevelOfPackage(package, &streaming);
            if (!streaming || streaming->bIsVisible) continue;
            if (levelstate::Coming(levelstate::StageOf(streaming)) || ShowWaitsBehindCollect(package)) {
                if (ShowWaitsBehindCollect(package)) NoteShowWait(package);
                why = "the host's check counts level " + package + ", not set up here yet";
                return false;
            }
            net::Diverged("a level the host's check counts isn't coming here");
            why = "the host's check counts level " + package + ", which isn't coming here (a divergence)";
            return false;
        }
    }
    for (size_t i = 0; i < r.effects.size(); ++i) {
        auto const& [place, effect] = r.effects[i];
        if (!checked(i, place)) continue;
        auto const* m = std::get_if<proto::PlaceableState>(&effect.message);
        auto const* spawn = std::get_if<proto::ActorSpawned>(&effect.message);
        if (auto const* move = std::get_if<proto::ForcedMove>(&effect.message); move && move->baseKey && !move->moverPath.empty()) {
            ULevelStreaming* streaming = nullptr;
            LevelOfPackage(PackageOf(move->moverPath), &streaming);
            if (!streaming) continue;
            levelstate::Stage const stage = levelstate::StageOf(streaming);
            if (stage == levelstate::Stage::Absent) {
                net::Diverged("the host's forced move names a mover whose level can't come here");
                why = "the host's forced move onto " + move->moverPath + ": its level isn't asked here (a divergence)";
                return false;
            }
            if (levelstate::Coming(stage)) {
                why = "the host's forced move onto " + move->moverPath + ": its level isn't here yet";
                return false;
            }
            continue;
        }
        if (spawn) {
            ULevelStreaming* streaming = nullptr;
            LevelOfPackage(spawn->level, &streaming);
            if (!streaming) continue;
            levelstate::Stage const stage = levelstate::StageOf(streaming);
            if (stage == levelstate::Stage::Absent) {
                net::Diverged("a power's spawn's level can't come here");
                why = "the host's native spawn " + std::to_string(spawn->n) + ": its level " + spawn->level + " isn't asked here (a divergence)";
                return false;
            }
            if (levelstate::Coming(stage)) {
                why = "the host's native spawn " + std::to_string(spawn->n) + " isn't here yet (its level " + spawn->level + ")";
                return false;
            }
            continue;
        }
        if (!m) continue;
        std::string package = PackageOf(m->path);
        ULevelStreaming* streaming = nullptr;
        LevelOfPackage(package, &streaming);
        if (!streaming) continue;
        levelstate::Stage const stage = levelstate::StageOf(streaming);
        if (stage == levelstate::Stage::Absent) {
            net::Diverged("a placeable's level the host's change names can't come here");
            why = "the host's placeable " + m->path + ": its level isn't asked here (a divergence)";
            return false;
        }
        if (levelstate::Coming(stage)) {
            why = "the host's placeable " + m->path + " isn't here yet (its level)";
            return false;
        }
    }
    if (!r.gapApplied && !(why = DropBeforeOurLoadStarts(s, r, upTo)).empty()) return false;
    for (size_t k = r.gapFrom; k < upTo; ++k) {
        R::GapItem const& g = r.gap[k];
        if (auto const* e = std::get_if<R::Event>(&g); e && !(why = Coming(s, *e)).empty()) return false;
        if (auto const* t = std::get_if<R::Trigger>(&g); t && !(why = Coming(s, t->trigger, "the host's streaming trigger")).empty()) return false;
        if (auto const* d = std::get_if<R::Draw>(&g); d && !(why = Coming(s, *d)).empty()) return false;
        if (auto const* q = std::get_if<R::Squad>(&g); q && !(why = Coming(s, *q)).empty()) return false;
        if (auto const* c = std::get_if<R::Collision>(&g); c && !(why = Coming(s, *c)).empty()) return false;
        if (auto const* m = std::get_if<R::ScreenCommand>(&g); m && !r.gapApplied &&
                                                                !(why = m->screen == R::Screen::PartySelect       ? partyselect::HoldFor(*m)
                                                                        : m->screen == R::Screen::CharacterRecord ? screens::HoldFor(*m)
                                                                                                                  : galaxy::HoldFor(*m))
                                                                     .empty())
            return false;
        if (auto const* sub = std::get_if<R::SubPass>(&g))
            for (R::Placed const& p : sub->inputs) {
                if (auto const* d = std::get_if<R::Draw>(&p.input); d && !(why = Coming(s, *d)).empty()) return false;
                if (auto const* q = std::get_if<R::Squad>(&p.input); q && !(why = Coming(s, *q)).empty()) return false;
                if (auto const* c = std::get_if<R::Collision>(&p.input); c && !(why = Coming(s, *c)).empty()) return false;
                if (auto const* h = std::get_if<R::Hit>(&p.input); h && !(why = Coming(s, *h)).empty()) return false;
                if (auto const* c = std::get_if<R::PlaceableSet>(&p.input); c && !(why = Coming(s, *c)).empty()) return false;
                if (auto const* t = std::get_if<R::Trigger>(&p.input); t && !(why = Coming(s, t->trigger, "the host's streaming trigger")).empty()) return false;
                if (auto const* t = std::get_if<R::TimedEnd>(&p.input); t && !(why = Coming(s, t->vars, "an object in a step's end")).empty()) return false;
                if (auto const* u = std::get_if<R::Running>(&p.input); u && !(why = Coming(s, u->vars, "an object in a running step's variables")).empty())
                    return false;
            }
    }
    if (!whole) return true;
    for (R::Placed const& p : r.pass.inputs) {
        if (auto const* e = std::get_if<R::Event>(&p.input)) why = Coming(s, *e);
        else if (auto const* t = std::get_if<R::TimedEnd>(&p.input)) why = Coming(s, t->vars, "an object in a timed end's variables");
        else if (auto const* u = std::get_if<R::Running>(&p.input)) why = Coming(s, u->vars, "an object in a running step's variables");
        else if (auto const* d = std::get_if<R::Draw>(&p.input)) why = Coming(s, *d);
        else if (auto const* q = std::get_if<R::Squad>(&p.input)) why = Coming(s, *q);
        else if (auto const* c = std::get_if<R::Collision>(&p.input)) why = Coming(s, *c);
        else if (auto const* h = std::get_if<R::Hit>(&p.input)) why = Coming(s, *h);
        else if (auto const* c = std::get_if<R::PlaceableSet>(&p.input)) why = Coming(s, *c);
        else if (auto const* t = std::get_if<R::Trigger>(&p.input)) why = Coming(s, t->trigger, "the host's streaming trigger");
        if (!why.empty()) return false;
    }
    return true;
}

constexpr uintptr_t kTextureStreamingRva = 0x17933c8;
bool TextureStreamingInFlight() {
    auto base = reinterpret_cast<uintptr_t>(GetModuleHandleW(nullptr));
    void* streaming = *reinterpret_cast<void**>(base + kTextureStreamingRva);
    if (!streaming) return false;
    using InFlightFn = int (*)(void*);
    return reinterpret_cast<InFlightFn>((*reinterpret_cast<void***>(streaming))[0x28 / 8])(streaming) != 0;
}

bool LocallyReady(Stream const& s, HostRecord const& r, std::string& why) {
    for (R::Placed const& p : r.pass.inputs) {
        auto const* end = std::get_if<R::TimedEnd>(&p.input);
        if (!end) continue;
        UObject* op = nullptr;
        Res res = ResolveOp(s, end->op, &op);
        if (res == Res::Coming) continue;
        if (res != Res::Ok) {
            if (g_o.unresolvedEnds.insert(OpHash(s, end->op)).second && g_o.divergences++ < kLogged)
                Log("lockstep: WARNING pass %u: the host's timed end of %s isn't resolved here (%s)", r.pass.header.pass,
                    Hex(OpHash(s, end->op)).c_str(), ResText(res));
            continue;
        }
        if (!op->IsA(UBioSeqAct_BlockForTextureStreaming::StaticClass()) && !op->IsA(USeqAct_StreamInTextures::StaticClass())) continue;
        if (net::StepHeld(op)) continue;
        if (TextureStreamingInFlight())
            return why = "our texture streaming for " + kismet::PathOf(op) + " (the host's ended; ours " +
                         (static_cast<USequenceOp*>(op)->bActive ? "runs)" : "starts in the pass)"),
                   false;
    }
    return true;
}

void WriteNested(TArray<USequence*>& list, std::vector<USequence*> const& items) {
    list.Resize(static_cast<unsigned>(items.size()));
    for (size_t k = 0; k < items.size(); ++k) list.GetData()[k] = items[k];
}

bool CollectBefore(HostRecord const& r, size_t from, size_t to) {
    for (size_t k = from; k < to && k < r.gap.size(); ++k)
        if (std::holds_alternative<R::Collect>(r.gap[k])) return true;
    return false;
}

bool ShowWaitsBehindCollect(std::string const& package) {
    return g_o.showAt.count(package) != 0;
}

void NoteShowWait(std::string const& package) {
    if (g_o.showWaited.empty()) g_o.showWaited = package;
}

void AskPendingShows(HostRecord const& r, size_t applied) {
    for (auto it = g_o.showAt.begin(); it != g_o.showAt.end();) {
        bool const earlier = it->second.pass != r.pass.header.pass;
        if (!earlier && CollectBefore(r, applied, it->second.at)) {
            ++it;
            continue;
        }
        ULevelStreaming* streaming = nullptr;
        LevelOfPackage(it->first, &streaming);
        if (streaming) streaming->bShouldBeLoaded = true, streaming->bShouldBeVisible = true;
        if (g_o.lines++ < 200)
            Log("lockstep: level %s shown after the host's collection before its show (gap %u, item %zu)%s", it->first.c_str(), it->second.pass,
                it->second.at + 1, earlier ? " (its gap was applied without reaching it)" : "");
        it = g_o.showAt.erase(it);
    }
}

void ApplyRequests(Stream const& s, HostRecord const& r, size_t from, size_t to) {
    unsigned changed = 0;
    std::string text;
    struct Last {
        size_t at = 0;
        uint16_t flags = 0;
        uint32_t generation = 0;
        size_t hideFrom = SIZE_MAX, dropFrom = SIZE_MAX, joinedAt = SIZE_MAX;
        bool heldInGap = false;
    };
    std::unordered_map<std::string, Last> last;
    std::unordered_map<std::string, size_t> kismetAt;
    {
        std::unordered_set<uint64_t> hostList;
        for (R::OpRef const& ref : g_o.nested) hostList.insert(OpHash(s, ref));
        for (size_t k = from; k < to && k < r.gap.size(); ++k) {
            auto const* n = std::get_if<R::Nested>(&r.gap[k]);
            if (!n) continue;
            std::unordered_set<uint64_t> now;
            for (R::OpRef const& ref : n->sequences) {
                uint64_t const hash = OpHash(s, ref);
                now.insert(hash);
                if (hostList.count(hash)) continue;
                if (R::OpDef const* def = OpDefOf(s, ref)) kismetAt[LevelName(s, def->level)] = k;
            }
            hostList = std::move(now);
        }
    }
    for (size_t k = from; k < to && k < r.gap.size(); ++k) {
        auto const* x = std::get_if<R::Levels>(&r.gap[k]);
        if (!x) continue;
        for (R::LevelState const& l : x->changed) {
            std::string package = LevelName(s, l.level);
            auto [it, fresh] = last.try_emplace(package);
            Last& e = it->second;
            if (fresh) {
                auto flags = g_o.hostLevels.find(package);
                auto generation = g_o.hostGenerations.find(package);
                e.flags = flags == g_o.hostLevels.end() ? 0 : flags->second;
                e.generation = generation == g_o.hostGenerations.end() ? 0 : generation->second;
            }
            g_o.hostLevels[package] = l.flags;
            g_o.hostGenerations[package] = l.generation;
            if ((HostJoined(l.flags) && !HostJoined(e.flags)) || l.generation > e.generation) e.joinedAt = k;
            e.at = k, e.flags = l.flags, e.generation = l.generation;
            if (HostShows(l.flags)) e.hideFrom = SIZE_MAX;
            else if (e.hideFrom == SIZE_MAX) e.hideFrom = k, e.joinedAt = SIZE_MAX;
            if (HostHolds(l.flags)) e.dropFrom = SIZE_MAX, e.heldInGap = true;
            else if (e.dropFrom == SIZE_MAX) e.dropFrom = k;
        }
    }
    for (auto const& [package, at] : last) {
        {
            uint16_t const flags = at.flags;
            ULevelStreaming* streaming = nullptr;
            LevelOfPackage(package, &streaming);
            if (!streaming) continue;
            bool show = HostShows(flags), load = HostHolds(flags);
            if (load || at.heldInGap) g_o.ownDrops.erase(streaming);
            g_o.showAt.erase(package);
            if (show && !streaming->bShouldBeVisible) {
                size_t place = at.joinedAt;
                bool const byKismet = [&] {
                    auto kis = kismetAt.find(package);
                    if (kis == kismetAt.end() || kis->second >= place) return false;
                    place = kis->second;
                    return true;
                }();
                if (!HostJoined(flags) && place == SIZE_MAX) show = false;
                else if (place != SIZE_MAX && CollectBefore(r, r.gapFrom, place)) {
                    g_o.showAt[package] = {r.pass.header.pass, place};
                    show = false;
                    if (g_o.lines++ < 200)
                        Log("lockstep: level %s: its show waits behind the host's collection in gap %u (the host's show %s at item %zu, after it)",
                            package.c_str(), r.pass.header.pass, byKismet ? "attached its Kismet" : "completed", place + 1);
                }
            }
            if (g_o.prefetched.count(package)) {
                if (!load && !at.heldInGap) continue;
                g_o.prefetched.erase(package);
            }
            bool const hide = streaming->bShouldBeVisible && !show, drop = (streaming->bShouldBeLoaded || at.heldInGap) && !load;
            if (hide || drop) {
                g_o.lossAt[package] = {r.pass.header.pass, hide ? at.hideFrom : SIZE_MAX, drop ? at.dropFrom : SIZE_MAX};
                show = show || streaming->bShouldBeVisible, load = load || show || drop || streaming->bShouldBeLoaded;
            }
            if (static_cast<bool>(streaming->bShouldBeLoaded) == load && static_cast<bool>(streaming->bShouldBeVisible) == show) continue;
            streaming->bShouldBeLoaded = load;
            streaming->bShouldBeVisible = show;
            if (changed++ < 8) text += (text.empty() ? "" : ", ") + package + (show ? " shown" : load ? " loaded" : " unloaded");
        }
    }
    bool named = std::exchange(g_o.passTriggerNamed, false);
    for (size_t k = from; k < to && k < r.gap.size(); ++k)
        if (auto const* t = std::get_if<R::Trigger>(&r.gap[k])) named = named || t->trigger.kind != R::ObjectKind::None;
    g_o.hostTriggerNamed = g_o.hostTriggerNamed || named;
    if (named && !g_o.prefetched.empty()) {
        for (std::string const& package : g_o.prefetched) {
            ULevelStreaming* streaming = nullptr;
            LevelOfPackage(package, &streaming);
            if (!streaming) continue;
            auto host = g_o.hostLevels.find(package);
            uint16_t flags = host == g_o.hostLevels.end() ? 0 : host->second;
            bool show = HostShows(flags) && (HostJoined(flags) || streaming->bShouldBeVisible), load = HostHolds(flags);
            if (static_cast<bool>(streaming->bShouldBeLoaded) == load && static_cast<bool>(streaming->bShouldBeVisible) == show) continue;
            if (streaming->bShouldBeLoaded && !load) g_o.ownDrops.insert(streaming);
            streaming->bShouldBeLoaded = load;
            streaming->bShouldBeVisible = show;
            if (changed++ < 8) text += (text.empty() ? "" : ", ") + package + (show ? " shown" : load ? " loaded" : " unloaded") + " (prefetched)";
        }
        g_o.prefetched.clear();
    }
    if (changed && g_o.lines++ < 200)
        Log("lockstep: gap %u's level requests: %u changed here (%s%s)", r.pass.header.pass, changed, text.c_str(), changed > 8 ? ", ..." : "");
}

void LowerAtPlace(Stream const& s, HostRecord const& r, size_t index, R::Levels const& x) {
    for (R::LevelState const& l : x.changed) {
        std::string package = LevelName(s, l.level);
        auto it = g_o.lossAt.find(package);
        if (it == g_o.lossAt.end() || it->second.pass != r.pass.header.pass || (it->second.hideAt != index && it->second.dropAt != index)) continue;
        bool const drop = it->second.dropAt == index;
        if (it->second.hideAt == index) it->second.hideAt = SIZE_MAX;
        if (drop) it->second.dropAt = SIZE_MAX;
        if (it->second.hideAt == SIZE_MAX && it->second.dropAt == SIZE_MAX) g_o.lossAt.erase(it);
        ULevelStreaming* streaming = nullptr;
        LevelOfPackage(package, &streaming);
        if (!streaming || std::find(g_o.heldHidden.begin(), g_o.heldHidden.end(), package) != g_o.heldHidden.end()) continue;
        bool const show = false, load = drop ? false : static_cast<bool>(streaming->bShouldBeLoaded);
        if (static_cast<bool>(streaming->bShouldBeLoaded) == load && static_cast<bool>(streaming->bShouldBeVisible) == show) continue;
        if (drop && streaming->bShouldBeLoaded) net::HeldLevelUnloadAsked(package);
        streaming->bShouldBeLoaded = load;
        streaming->bShouldBeVisible = show;
        if (g_o.lines++ < 200) Log("lockstep: level %s %s at its place in the gap", package.c_str(), load ? "kept loaded, hidden" : "unloaded");
    }
}

void HostWantsHere(char const* name, bool* known, bool* show, bool* load) {
    auto end = g_o.hostLevels.find(name);
    auto here = g_o.hostLevelsHere.find(name);
    *known = end != g_o.hostLevels.end();
    if (!*known) return;
    uint16_t const at = here != g_o.hostLevelsHere.end() ? here->second : end->second;
    *show = HostShows(at) || HostShows(end->second);
    ULevelStreaming* streaming = nullptr;
    LevelOfPackage(name, &streaming);
    if (*show && !(streaming && streaming->bShouldBeVisible) && (!HostJoined(end->second) || ShowWaitsBehindCollect(name))) *show = false;
    auto loss = g_o.lossAt.find(name);
    *load = *show || HostHolds(at) || HostHolds(end->second) || (loss != g_o.lossAt.end() && loss->second.pass == g_o.nextPass && loss->second.dropAt != SIZE_MAX);
}

bool RequestsDiffer() {
    bool differ = false;
    APlayerController* pc = LocalPlayerController();
    AWorldInfo* world = pc ? pc->WorldInfo : nullptr;
    for (unsigned k = 0; world && k < world->StreamingLevels.Count(); ++k) {
        ULevelStreaming* l = world->StreamingLevels.GetData()[k];
        char const* name = l ? l->PackageName.GetName() : nullptr;
        bool known = false, show = false, load = false;
        if (name) HostWantsHere(name, &known, &show, &load);
        if (!known || g_o.prefetched.count(name)) continue;
        if (static_cast<bool>(l->bShouldBeLoaded) == load && static_cast<bool>(l->bShouldBeVisible) == show) continue;
        auto generation = g_o.hostGenerations.find(name);
        if (show && !levelstate::AskedShown(levelstate::StageOf(l)) && generation != g_o.hostGenerations.end() && rec::LevelGeneration(l) < generation->second) continue;
        differ = differ || std::find(g_o.heldHidden.begin(), g_o.heldHidden.end(), name) == g_o.heldHidden.end();
        if (g_o.requestsDiffer.insert(name).second)
            Diverged("a level requested here otherwise than on the host (our own code asked it)",
                     std::string(name) + ": ours load " + std::to_string(l->bShouldBeLoaded ? 1 : 0) + " show " + std::to_string(l->bShouldBeVisible ? 1 : 0) +
                         ", the host's load " + std::to_string(load) + " show " + std::to_string(show));
    }
    return differ;
}

void CompareRequests(HostRecord const& r) {
    bool levelItems = false;
    for (R::GapItem const& g : r.gap) levelItems |= std::holds_alternative<R::Levels>(g);
    if (levelItems || r.pass.header.pass % 64 == 0) RequestsDiffer();
}

void RequestUpTo(Stream const& s, HostRecord& r, size_t upTo = SIZE_MAX) {
    size_t const to = std::min(upTo, r.gap.size());
    if (r.requestedOnce && r.requested >= to) return;
    ApplyRequests(s, r, r.requested, to), CompareRequests(r);
    r.requested = to, r.requestedOnce = true;
}

void ApplyTrigger(Stream const& s, R::Trigger const& t) {
    ++g_o.triggers;
    UObject* o = nullptr;
    Res r = ResolveObject(s, t.trigger, &o);
    if (t.trigger.kind != R::ObjectKind::None && (r != Res::Ok || !o->IsA(ABioTriggerStream::StaticClass())))
        return Diverged("the host's streaming trigger not applied", ReferentText(t.trigger, r) + " (state " + std::to_string(t.state) + ")");
    net::ApplyHostTrigger(static_cast<ABioTriggerStream*>(o), t.state);
}

class TransitionBinder final : public rec::SubPassBinder {
public:
    void Begin(Stream const& s, HostRecord const& r, std::vector<bool>& taken, std::vector<size_t> const& window) {
        stream_ = &s, record_ = &r, taken_ = &taken, window_ = &window, ordinal_ = 0;
    }
    void End() { stream_ = nullptr, record_ = nullptr, taken_ = nullptr, window_ = nullptr; }

    rec::Replay* SubPassStart(UObject* sequence) override {
        host_ = nullptr;
        path_ = kismet::PathOf(sequence);
        if (!stream_) return nullptr;
        uint64_t hash = rec::PathHashOf(sequence);
        uint16_t const ordinal = ordinal_++;
        for (size_t k : *window_) {
            auto const* sub = k < record_->gap.size() ? std::get_if<R::SubPass>(&record_->gap[k]) : nullptr;
            if (!sub || (*taken_)[k] || sub->ordinal != ordinal || OpHash(*stream_, sub->sequence) != hash) continue;
            (*taken_)[k] = true;
            host_ = sub;
            ++g_o.subPasses;
            matinee::BetweenPasses();
            g_driver.Begin(*stream_, sub->inputs, record_->pass.header.pass, true);
            g_inSub = true;
            return &g_driver;
        }
        return nullptr;
    }

    void SubPassEnd(R::SubPass const& ours) override {
        if (host_) g_inSub = false, g_driver.End();
        static std::vector<R::TraceItem> const none;
        if (stream_ && Compare(*stream_, record_->pass.header.pass, path_, host_ ? host_->trace : none, ours.trace))
            LogUnitInputs(*stream_, host_ ? &host_->inputs : nullptr, host_ ? &g_driver.pending() : nullptr, ours.inputs);
        host_ = nullptr;
    }

private:
    Stream const* stream_ = nullptr;
    HostRecord const* record_ = nullptr;
    std::vector<bool>* taken_ = nullptr;
    std::vector<size_t> const* window_ = nullptr;
    uint16_t ordinal_ = 0;
    R::SubPass const* host_ = nullptr;
    std::string path_;
};
TransitionBinder g_binder;

struct CallWrite {
    R::Plot plot;
    size_t at = 0;
    enum class Pair : uint8_t { None, Ours, HostsAfter, Differed } pair = Pair::None;
};
std::vector<CallWrite> g_callWrites;
bool g_inCall = false;

void ApplyTransition(Stream const& s, HostRecord const& r, R::Transition const& t, size_t item, std::vector<bool>& taken, std::vector<size_t> const& window) {
    ++g_o.transitions;
    net::BeginDrivenUnit();
    SetClock(true, static_cast<float>(g_o.clock));
    g_inUnit = true;
    g_binder.Begin(s, r, taken, window);
    rec::BeginTransition(&g_binder);
    std::string why;
    g_inCall = true;
    bool ok = conversation::PerformHost(t, static_cast<uint8_t>(s.number), r.pass.header.pass, static_cast<uint32_t>(item), &why);
    g_inCall = false;
    g_convQueue.performed = ok;
    rec::EndTransition();
    g_binder.End();
    g_inUnit = false;
    SetClock(false, 0);
    net::EndDrivenUnit();
    if (!ok) Diverged("the host's conversation transition went otherwise here", why), net::Diverged("the host's conversation transition went otherwise here");
}

constexpr uint32_t kEndCleanupRva = 0xc7d3bd;

void ApplyBoxAnswer(Stream const& s, R::UiClose const& answer, uint32_t gap, uint32_t item) {
    UObject* op = nullptr;
    if (answer.kind == R::UiCloseKind::MessageStep) {
        if (Res const res = ResolveOp(s, answer.op, &op); res != Res::Ok) {
            g_o.boxDiverged = true;
            return Divergence("the step whose box the host answered isn't here", Hex(OpHash(s, answer.op)) + " (" + ResText(res) + ") at gap " + std::to_string(gap),
                              OpHash(s, answer.op));
        }
    }
    kismetbox::Answer const done = kismetbox::ApplyHostAnswer(answer, op, gap, item);
    if (done == kismetbox::Answer::Diverged) g_o.boxDiverged = true;
    APlayerController* pc = LocalPlayerController();
    if (done != kismetbox::Answer::Closed || !g_o.playersOnlyByReplay || (pc && pc->WorldInfo && pc->WorldInfo->bPlayersOnly)) return;
    g_o.playersOnlyByReplay = false;
    Log("lockstep X11: players-only from pass %u ended by the host's close at gap %u of world %u", g_o.playersOnlyPass, gap, g_o.kismetWorld);
}

void ApplyScreenAnswer(R::UiClose const& answer, uint32_t gap) {
    if (!partyselect::OnHostAnswer(answer, gap)) return;
    APlayerController* pc = LocalPlayerController();
    if (!g_o.playersOnlyByReplay || (pc && pc->WorldInfo && pc->WorldInfo->bPlayersOnly)) return;
    g_o.playersOnlyByReplay = false;
    Log("lockstep X11: players-only from pass %u ended by the host's close at gap %u of world %u", g_o.playersOnlyPass, gap, g_o.kismetWorld);
}

std::string PurgedText(Stream const& s, R::Collect const& c) {
    std::vector<std::string> names;
    for (R::PurgedLevel const& p : c.purged) names.push_back(LevelName(s, p.level));
    std::sort(names.begin(), names.end());
    std::string text;
    for (std::string const& n : names) text += " " + n;
    return text;
}
void PurgedHere(Stream const& s, R::Collect const& c, std::vector<ULevelStreaming*>* out, std::string* missing) {
    out->clear(), missing->clear();
    for (R::PurgedLevel const& p : c.purged) {
        std::string const name = LevelName(s, p.level);
        ULevelStreaming* streaming = nullptr;
        LevelOfPackage(name, &streaming);
        if (!streaming) {
            *missing += " " + name;
            continue;
        }
        out->push_back(streaming);
    }
    std::vector<ULevelStreaming*> ours;
    collect::PendingUnloads(&ours);
    for (auto it = g_o.ownDrops.begin(); it != g_o.ownDrops.end();)
        if (!(*it)->LoadedLevel && std::find(ours.begin(), ours.end(), *it) == ours.end()) it = g_o.ownDrops.erase(it);
        else ++it;
    for (ULevelStreaming* l : ours)
        if (g_o.ownDrops.count(l) && std::find(out->begin(), out->end(), l) == out->end()) {
            out->push_back(l);
            counters::Add("lockstep: a level our prefetch's end dropped, purged with the host's collection", l->PackageName.GetName() ? l->PackageName.GetName() : "?");
        }
}
std::string LevelsText(std::vector<ULevelStreaming*> const& levels) {
    std::vector<std::string> names;
    for (ULevelStreaming* l : levels) names.push_back(l && l->PackageName.GetName() ? l->PackageName.GetName() : "?");
    std::sort(names.begin(), names.end());
    std::string text;
    for (std::string const& n : names) text += " " + n;
    return text.empty() ? " none" : text;
}
uint64_t PurgePlace(Stream const& s, R::Collect const& c, char const* site) {
    return mecoop::wire::PathHash(std::string("purge ") + site + ":" + PurgedText(s, c));
}

void HostLevelHere(std::string const& package, uint16_t flags) {
    auto [it, fresh] = g_o.hostLevelsHere.try_emplace(package, flags);
    if (!fresh && levelstate::EngineHolds(it->second) && !levelstate::EngineHolds(flags)) net::LevelDeathsEnd(package);
    it->second = flags;
}

void ApplyGap(Stream const& s, HostRecord& r, size_t items = SIZE_MAX, bool trailing = false) {
    uilock::Owned owned("the host's gap items");
    bool const whole = items == SIZE_MAX;
    size_t const upTo = whole ? r.gap.size() : std::min(items, r.gap.size());
    size_t next = r.effectsFrom;
    r.subPassesTaken.resize(r.gap.size());
    std::vector<bool>& taken = r.subPassesTaken;
    std::vector<int> owner(r.gap.size(), -1);
    for (size_t k = 0; k < r.gap.size(); ++k)
        if (auto const* t = std::get_if<R::Transition>(&r.gap[k]))
            for (size_t i = k - std::min<size_t>(t->inner, k); i < k; ++i) owner[i] = static_cast<int>(k);
    auto effectsBefore = [&](size_t k) {
        for (; next < r.effects.size() && r.effects[next].first <= k; ++next) ++g_o.effects, net::ApplyEffect(r.effects[next].second);
    };
    auto apply = [&](R::GapItem const& g) {
        std::visit(
            [&](auto const& x) {
                using T = std::decay_t<decltype(x)>;
                if constexpr (std::is_same_v<T, R::Event>) {
                    SetClock(true, static_cast<float>(g_o.clock));
                    g_applying = true;
                    Driver::Fire(s, x, "in the gap");
                    g_applying = false;
                    SetClock(false, 0);
                } else if constexpr (std::is_same_v<T, R::Plot>) {
                    Driver::Plot(x);
                } else if constexpr (std::is_same_v<T, R::Squad>) {
                    Driver::Squad(s, x, "in the gap");
                } else if constexpr (std::is_same_v<T, R::Collision>) {
                    Driver::Collision(x, "in the gap");
                } else if constexpr (std::is_same_v<T, R::Nested>) {
                    g_o.nested.assign(x.sequences.begin(), x.sequences.end());
                } else if constexpr (std::is_same_v<T, R::Clock>) {
                    if (x.has & R::kClockTimeSeconds) g_o.clock = FloatOf(x.timeSecondsBits);
                    if (x.has & R::kClockTimeDilation) {
                        APlayerController* pc = LocalPlayerController();
                        float dilation = FloatOf(x.timeDilationBits);
                        g_o.hostDilation = dilation, g_o.hostDilationKnown = true;
                        if (pc && pc->WorldInfo && Bits(pc->WorldInfo->TimeDilation) != x.timeDilationBits) {
                            if (g_o.lines++ < 200)
                                Log("lockstep: the host's time dilation %.3f at gap %u (ours was %.3f)", dilation, r.pass.header.pass, pc->WorldInfo->TimeDilation);
                            pc->WorldInfo->TimeDilation = dilation;
                            if (pc->WorldInfo->Game) pc->WorldInfo->Game->GameSpeed = dilation;
                        }
                    }
                } else if constexpr (std::is_same_v<T, R::Preload>) {
                    Driver::Preload(s, x);
                } else if constexpr (std::is_same_v<T, R::Matinee>) {
                    Driver::Matinee(s, x, r.pass.header.pass, false);
                } else if constexpr (std::is_same_v<T, R::Draw>) {
                    if (x.source == R::DrawSource::PlayerClear) {
                        if (x.value) net::FollowHostClear("at its place between the host's passes");
                        return;
                    }
                    if (x.source == R::DrawSource::Seat) return SeatInGap(s, x, r.pass.header.pass);
                    FoundInGap(s, x);
                } else if constexpr (std::is_same_v<T, R::Trigger>) {
                    ApplyTrigger(s, x);
                } else if constexpr (std::is_same_v<T, R::UiClose>) {
                    if (x.kind == R::UiCloseKind::GalaxyMap) galaxy::OnHostClose(r.pass.header.pass);
                    else if (x.kind == R::UiCloseKind::MapConfirm) galaxy::OnHostConfirm(x, r.pass.header.pass);
                    else if (x.kind == R::UiCloseKind::MessageStep || x.kind == R::UiCloseKind::Tutorial) ApplyBoxAnswer(s, x, r.pass.header.pass, static_cast<uint32_t>(&g - r.gap.data()));
                    else if (x.kind == R::UiCloseKind::PartyConfirm) ApplyScreenAnswer(x, r.pass.header.pass);
                } else if constexpr (std::is_same_v<T, R::UnitRuns>) {
                    if (!kismetbox::ApplyUnitRuns(x, r.pass.header.pass)) g_o.boxDiverged = true;
                } else if constexpr (std::is_same_v<T, R::ScreenCommand>) {
                    if (x.screen == R::Screen::PartySelect) {
                        partyselect::OnHostCommand(x, static_cast<uint8_t>(s.number), r.pass.header.pass, static_cast<uint32_t>(&g - r.gap.data()));
                        return;
                    }
                    if (x.screen == R::Screen::CharacterRecord) {
                        screens::OnHostCommand(x, static_cast<uint8_t>(s.number), r.pass.header.pass, static_cast<uint32_t>(&g - r.gap.data()));
                        return;
                    }
                    galaxy::OnHostCommand(x, static_cast<uint8_t>(s.number), r.pass.header.pass, static_cast<uint32_t>(&g - r.gap.data()));
                } else if constexpr (std::is_same_v<T, R::Collect>) {
                    g_o.collectWaitLogged = false;
                    std::string const names = PurgedText(s, x);
                    collect::OwnRun run;
                    if (!x.purged.empty() && collect::TakeRun(&run)) {
                        if (g_o.collectLines++ < 200)
                            Log("lockstep: the host's collection after its pass %u (world %u, full purge %d, caller rva 0x%x, %u collections, %zu levels "
                                "pending unload): ours ran at our own ask with our list holding exactly its levels (full purge %d, caller rva 0x%x, "
                                "%u levels), before its pass %u:%s",
                                r.pass.header.pass - 1, s.number, x.fullPurge ? 1 : 0, x.callerRva, x.collections, x.purged.size(), run.fullPurge ? 1 : 0,
                                run.callerRva, run.levels, r.pass.header.pass, names.c_str());
                        return;
                    }
                    if (collect::RunWaiting()) {
                        collect::OwnRun stray;
                        collect::TakeRun(&stray);
                        collect::Disarm();
                        Divergence("we purged levels where the host's collection purged none",
                                   "the host's: none; our run at our own ask: " + std::to_string(stray.levels) + " levels", PurgePlace(s, x, "none on the host"));
                    }
                    collect::Disarm();
                    std::vector<ULevelStreaming*> want, ours;
                    std::string missing;
                    PurgedHere(s, x, &want, &missing);
                    collect::PendingUnloads(&ours);
                    if (!missing.empty() || !collect::PendingIs(want))
                        Divergence("our collection at the host's item would purge other levels than the host's",
                                   "the host's:" + (names.empty() ? std::string(" none") : names) + "; ours:" + LevelsText(ours), PurgePlace(s, x, "other levels"));
                    collect::AtHostItem(x.fullPurge);
                    if (g_o.collectLines++ < 200)
                        Log("lockstep: the host's collection after its pass %u (world %u, full purge %d): ours here at the frame start, before its pass %u "
                            "(caller rva 0x%x, %u collections, %zu levels pending unload, ours %zu)",
                            r.pass.header.pass - 1, s.number, x.fullPurge ? 1 : 0, r.pass.header.pass, x.callerRva, x.collections, x.purged.size(),
                            ours.size());
                } else if constexpr (std::is_same_v<T, R::Skip>) {
                    APlayerController* pc = LocalPlayerController();
                    if (pc && pc->WorldInfo && pc->WorldInfo->IsA(ABioWorldInfo::StaticClass())) {
                        auto* w = static_cast<ABioWorldInfo*>(pc->WorldInfo);
                        if (x.on && !w->m_bCinematicSkip) Log("lockstep: the host's cinematic skip at gap %u (world %u)", r.pass.header.pass, g_o.kismetWorld);
                        w->m_bCinematicSkip = x.on ? 1 : 0;
                    }
                }
                else if constexpr (std::is_same_v<T, R::Levels>) {
                    for (R::LevelState const& l : x.changed) HostLevelHere(LevelName(s, l.level), l.flags);
                    LowerAtPlace(s, r, static_cast<size_t>(&g - r.gap.data()), x);
                }
            },
            g);
    };
    auto applyCall = [&](size_t k, R::Transition const& x) {
        std::vector<size_t> window, after;
        g_callWrites.clear();
        for (size_t i = 0; i < r.gap.size(); ++i) {
            if (owner[i] != static_cast<int>(k)) continue;
            R::GapItem const& g = r.gap[i];
            if (std::holds_alternative<R::SubPass>(g)) {
                window.push_back(i);
                continue;
            }
            if (auto const* levels = std::get_if<R::Levels>(&g)) {
                for (R::LevelState const& l : levels->changed) HostLevelHere(LevelName(s, l.level), l.flags);
                LowerAtPlace(s, r, i, *levels);
                continue;
            }
            if (std::holds_alternative<R::Expect>(g)) continue;
            if (auto const* d = std::get_if<R::Draw>(&g); d && d->source == R::DrawSource::ConvTest) {
                g_convQueue.tests.push_back(d);
                continue;
            }
            if (auto const* p = std::get_if<R::Plot>(&g)) g_callWrites.push_back({*p, i});
            else after.push_back(i);
        }
        g_convQueue.open = true, g_convQueue.next = 0;
        ApplyTransition(s, r, x, k, taken, window);
        if (g_convQueue.next < g_convQueue.tests.size() && g_convQueue.performed)
            Divergence("the host's conversation tests our call didn't make", std::to_string(g_convQueue.tests.size() - g_convQueue.next) + " of " +
                                                                               std::to_string(g_convQueue.tests.size()));
        g_convQueue = {};
        for (CallWrite const& w : g_callWrites) {
            if (w.pair == CallWrite::Pair::HostsAfter) after.push_back(w.at);
            if (w.pair != CallWrite::Pair::None) continue;
            char detail[160];
            snprintf(detail, sizeof detail, "%s %d = 0x%x in its %s call at gap %u",
                     w.plot.kind == R::PlotKind::Bool ? "bool" : w.plot.kind == R::PlotKind::Int ? "int" : "float", w.plot.index, w.plot.raw,
                     conversation::TransitionName(x.kind), r.pass.header.pass);
            Divergence("the host's plot write our performed call didn't make", detail);
        }
        std::sort(after.begin(), after.end());
        for (size_t i : after) {
            R::GapItem const& g = r.gap[i];
            if (auto const* p = std::get_if<R::Plot>(&g)) {
                ++g_o.callWritesHost;
                if (g_o.lines++ < 200)
                    Log("lockstep: the host's plot write %s %d = 0x%x in its %s call at gap %u: ours was the account profile's, blocked, the "
                        "host's after our call",
                        p->kind == R::PlotKind::Bool ? "bool" : p->kind == R::PlotKind::Int ? "int" : "float", p->index, p->raw,
                        conversation::TransitionName(x.kind), r.pass.header.pass);
                Driver::Plot(*p);
                continue;
            }
            ++g_o.callItemsAfter;
            if (g_o.lines++ < 200)
                Log("lockstep: the host's %s item from inside its %s call at gap %u: applied after ours", R::GapItemName(g),
                    conversation::TransitionName(x.kind), r.pass.header.pass);
            apply(g);
        }
        g_callWrites.clear();
    };
    for (size_t k = r.gapFrom; k < upTo; ++k) {
        effectsBefore(k);
        if (owner[k] >= 0) continue;
        if (auto const* x = std::get_if<R::Transition>(&r.gap[k])) {
            applyCall(k, *x);
            if (!g_o.showAt.empty()) AskPendingShows(r, k + 1);
            continue;
        }
        if (std::holds_alternative<R::Event>(r.gap[k])) {
            g_gapEventAnswers = {&s, {}};
            for (size_t i = k + 1; i < r.gap.size(); ++i) {
                auto const* d = std::get_if<R::Draw>(&r.gap[i]);
                if (!d || d->source != R::DrawSource::FindByTag) break;
                g_gapEventAnswers.answers.push_back({d, false});
            }
        }
        apply(r.gap[k]);
        g_gapEventAnswers = {};
        if (!g_o.showAt.empty()) AskPendingShows(r, k + 1);
    }
    if (!whole) {
        if (trailing) effectsBefore(upTo);
        r.gapFrom = upTo, r.effectsFrom = next;
        return;
    }
    effectsBefore(r.gap.size());
    for (size_t k = 0; k < r.gap.size(); ++k)
        if (auto const* sub = std::get_if<R::SubPass>(&r.gap[k]); sub && !taken[k]) {
            Divergence("the host's sub-pass ran nowhere here", Hex(OpHash(s, sub->sequence)) + " (its inputs " + std::to_string(sub->inputs.size()) +
                                                                 ", its trace " + std::to_string(sub->trace.size()) + ")",
                       OpHash(s, sub->sequence));
            static std::vector<R::TraceItem> const none;
            static std::vector<R::Placed> const noInputs;
            if (Compare(s, r.pass.header.pass, Hex(OpHash(s, sub->sequence)), sub->trace, none)) LogUnitInputs(s, &sub->inputs, nullptr, noInputs);
            if (sub->callerRva == kEndCleanupRva && !std::exchange(g_o.endDropped, false)) net::Diverged("the host's conversation ended with no end item");
        }
}

bool PlayersOnly() {
    APlayerController* pc = LocalPlayerController();
    AWorldInfo* w = pc ? pc->WorldInfo : nullptr;
    return !w || w->bPlayersOnly || w->Pauser;
}

struct RemovedLevel {
    UObject* level;
    std::string name;
};
std::vector<RemovedLevel> g_removedInUnit;

void RunPass(USequence* root, Stream const& s, HostRecord const& r, std::vector<USequence*> const& nested, MECoopSequenceUpdateFn* original) {
    R::PassHeader const& h = r.pass.header;
    {
        std::vector<R::TraceItem> host;
        for (R::GapItem const& g : r.gap)
            if (auto const* e = std::get_if<R::Expect>(&g)) host.push_back(e->item);
        std::vector<R::TraceItem> const ours = rec::TakeGapTrace();
        if (!host.empty() || !ours.empty()) Compare(s, h.pass, "gap", host, ours);
    }
    float delta = FloatOf(h.deltaBits);
    float time = (h.flags & R::kHasTimeSeconds) ? FloatOf(h.timeSecondsBits) : g_o.lastTime + delta;
    g_o.lastTime = time;
    if (h.flags & R::kHasGameTime) g_o.gameTime = FloatOf(h.gameTimeBits), g_o.gameTimeKnown = true;
    else if (g_o.gameTimeKnown) g_o.gameTime += delta;
    g_o.clock = time;
    TArray<USequence*>& list = root->NestedSequences;
    std::vector<USequence*> before(list.GetData(), list.GetData() + list.Count());
    WriteNested(list, nested);
    g_removedInUnit.clear();
    matinee::BeginUnit(g_o.lastDelta > 0 ? g_o.lastDelta : delta);
    g_o.lastDelta = delta;
    net::BeginDrivenUnit();
    SetClock(true, time);
    g_driver.Begin(s, r.pass.inputs, h.pass, false);
    g_inUnit = g_inPass = true;
    unsigned activeBefore = root->ActiveSequenceOps.Count();
    APlayerController* pc = LocalPlayerController();
    bool playersOnlyBefore = pc && pc->WorldInfo && pc->WorldInfo->bPlayersOnly;
    rec::BeginUnit(root, delta, h.pass, &g_driver);
    {
        uilock::Owned owned("our replay of a host pass");
        original(root, delta);
    }
    R::Record const& ours = rec::EndUnit();
    if (!playersOnlyBefore && pc && pc->WorldInfo && pc->WorldInfo->bPlayersOnly && net::OurMissionHackOpened()) {
        Log("lockstep X11: pass %u of world %u set players-only for our own mission hack's panel: our player's pause, not the replay's", h.pass,
            g_o.kismetWorld);
    } else if (!playersOnlyBefore && pc && pc->WorldInfo && pc->WorldInfo->bPlayersOnly) {
        g_o.playersOnlyByReplay = true, g_o.playersOnlyPass = h.pass;
        kismetbox::OnReplayPaused(h.pass);
        std::string classes;
        for (R::TraceItem const& t : ours.trace)
            if (auto const* a = std::get_if<R::Activation>(&t))
                if (std::string path = rec::OpPathOf(a->op); !path.empty() && classes.size() < 400) classes += " " + path.substr(path.rfind('.') + 1);
        Log("lockstep X11: pass %u of world %u set players-only here (activated:%s)", h.pass, g_o.kismetWorld, classes.empty() ? " -" : classes.c_str());
    }
    if (ours.trace.empty() && !r.pass.trace.empty() && g_o.lines++ < 200)
        Log("lockstep: WARNING pass %u ran nothing here (the host's has %zu trace items): root %s enabled %d, active ops %u -> %u, nested %zu, "
            "unregistered events %u",
            h.pass, r.pass.trace.size(), kismet::PathOf(root).c_str(), root->bEnabled ? 1 : 0, activeBefore, root->ActiveSequenceOps.Count(),
            nested.size(), root->UnregisteredEvents.Count());
    g_inUnit = g_inPass = false;
    g_driver.End();
    SetClock(false, 0);
    net::AfterReplayedPass(h.pass);
    net::EndDrivenUnit();
    std::vector<USequence*> after(list.GetData(), list.GetData() + list.Count()), result;
    auto left = [](USequence* q) -> RemovedLevel const* {
        auto it = std::find_if(g_removedInUnit.begin(), g_removedInUnit.end(), [q](RemovedLevel const& l) { return l.level == q->Outer; });
        return it != g_removedInUnit.end() ? &*it : nullptr;
    };
    for (USequence* q : before) {
        bool stays = std::find(after.begin(), after.end(), q) != after.end();
        bool named = std::find(nested.begin(), nested.end(), q) != nested.end();
        RemovedLevel const* gone = stays || named ? nullptr : left(q);
        if (stays || (!named && !gone)) result.push_back(q);
        if (gone) Log("lockstep: pass %u of world %u: level %s left our world in the unit: its Kismet stays out of our list", h.pass, g_o.kismetWorld, gone->name.c_str());
    }
    for (USequence* q : after)
        if (std::find(nested.begin(), nested.end(), q) == nested.end() && std::find(result.begin(), result.end(), q) == result.end())
            result.push_back(q);
    WriteNested(list, result);
    if (Compare(s, h.pass, {}, r.pass.trace, ours.trace)) LogUnitInputs(s, &r.pass.inputs, &g_driver.pending(), ours.inputs);
}

bool Runnable(Stream& s, HostRecord& r, std::vector<USequence*>& nested, std::string& why) {
    g_o.dropWaitsOnLoad = false;
    RequestUpTo(s, r);
    std::vector<R::OpRef> nestedBefore = g_o.nested;
    for (R::GapItem const& g : r.gap)
        if (auto const* n = std::get_if<R::Nested>(&g)) g_o.nested.assign(n->sequences.begin(), n->sequences.end());
    bool ready = NestedHere(s, nested, why) && GapReady(s, r, why) && LocallyReady(s, r, why);
    g_o.nested = nestedBefore;
    return ready;
}

bool g_pairingInMapLoad = false;

void PairDiverged(char const* why) {
    if (!g_pairingInMapLoad) return net::Diverged(why);
    if (g_o.divergeDue.empty()) g_o.divergeDue = why;
}

void Pair(int index) {
    Stream& s = g_streams[static_cast<size_t>(index)];
    g_o.stream = index, g_o.streamNumber = s.number;
    for (int k = 0; k < index; ++k) g_retired.insert(g_streams.front().number), g_streams.pop_front();
    g_o.stream = 0;
    Log("lockstep: world %u (%s, resync %u) runs the host's Kismet world %u from pass 1 (%zu of its records here)", g_o.kismetWorld,
        net::CauseText(g_o.cause), g_o.resync, s.number, s.records.size());
    if (_stricmp(s.map.c_str(), g_o.map.c_str()) != 0) {
        Log("lockstep: WARNING the host's Kismet world %u is of map %s, ours %s", s.number, s.map.c_str(), g_o.map.c_str());
        PairDiverged("paired with the host's stream of another map");
    }
    StallEnd("the host's stream came");
    net::OnPaired(s.number);
    if (s.broken) PairDiverged("the host's stream can't be replayed");
}

bool PairsWith(Stream const& s) {
    using C = proto::WorldCause;
    if (!s.begun || s.cause != g_o.cause) return false;
    switch (g_o.cause) {
        case C::Resync: return s.resync == g_o.resync;
        case C::MapChange: return g_o.leftKnown && s.fromWorld == g_o.leftStream;
        case C::NewCareer: return s.arrival > g_careerMark;
        default: return false;
    }
}

void TryPair() {
    if (!g_o.driven || g_o.stream >= 0 || g_o.cause == proto::WorldCause::Unshared) return;
    for (size_t k = 0; k < g_streams.size(); ++k)
        if (PairsWith(g_streams[k])) return Pair(static_cast<int>(k));
}

std::string CollectionsAtTheirPlaces(Stream& s, HostRecord& r, size_t end, bool& diverged) {
    diverged = false;
    g_o.stallOnLoad = false;
    uint32_t const pass = r.pass.header.pass;
    for (size_t k = r.gapFrom; k < end && k < r.gap.size(); ++k) {
        auto const* c = std::get_if<R::Collect>(&r.gap[k]);
        if (!c) continue;
        if (k > r.gapFrom) ApplyGap(s, r, k);
        std::string showing;
        for (auto const& [package, flags] : g_o.hostLevelsHere) {
            if (!HostJoined(flags)) continue;
            ULevelStreaming* streaming = nullptr;
            LevelOfPackage(package, &streaming);
            if (!streaming || streaming->bIsVisible || !streaming->bShouldBeVisible) continue;
            if (streaming->LoadedLevel || (levelstate::LoadInFlight(streaming) && !levelstate::NothingBrings(streaming))) showing += " " + package;
        }
        if (!showing.empty()) {
            g_o.stallOnLoad = true;
            return "the host's collection at gap " + std::to_string(pass) + " waits for our show of" + showing + " (the host's completed before it)";
        }
        if (c->purged.empty() || collect::RunWaiting()) continue;
        ApplyGap(s, r, k, true);
        std::vector<ULevelStreaming*> want, ours;
        std::string missing, loading, dropping, absent, extra;
        PurgedHere(s, *c, &want, &missing);
        collect::PendingUnloads(&ours);
        for (ULevelStreaming* l : want) {
            if (collect::OnPendingList(l)) continue;
            std::string const name = std::string(" ") + (l->PackageName.GetName() ? l->PackageName.GetName() : "?");
            if (levelstate::LoadInFlight(l) && !levelstate::NothingBrings(l)) loading += name;
            else if (l->LoadedLevel && !l->bShouldBeLoaded) dropping += name;
            else absent += name;
        }
        for (ULevelStreaming* l : ours)
            if (std::find(want.begin(), want.end(), l) == want.end()) extra += std::string(" ") + (l->PackageName.GetName() ? l->PackageName.GetName() : "?");
        if (!missing.empty() || !absent.empty() || !extra.empty()) {
            collect::Disarm();
            diverged = true;
            Divergence("our pending-unload list can't hold the levels the host's collection purged",
                       "the host's:" + PurgedText(s, *c) + (absent.empty() && missing.empty() ? "" : "; neither on our list nor on its way:" + absent + missing) +
                           (extra.empty() ? "" : "; on our list, not the host's:" + extra),
                       PurgePlace(s, *c, "other levels"));
            return "a divergence";
        }
        collect::ArmPurge(want);
        if (!g_o.collectWaitLogged) {
            g_o.collectWaitLogged = true;
            Log("lockstep: the host's collection at gap %u (item %zu, %zu levels pending unload:%s) runs at our own ask once our pending-unload list "
                "holds them: on it%s; being dropped%s; still loading%s",
                pass, k + 1, c->purged.size(), PurgedText(s, *c).c_str(), LevelsText(ours).c_str(), dropping.empty() ? " none" : dropping.c_str(),
                loading.empty() ? " none" : loading.c_str());
        }
        g_o.stallOnLoad = !loading.empty();
        if (!loading.empty()) return "the host's collection at gap " + std::to_string(pass) + " waits for our load of" + loading + " to land (our disk)";
        if (std::string const held = levelstate::CollectionHeldBy(); !held.empty()) {
            g_o.stallOnLoad = true;
            return "the host's collection at gap " + std::to_string(pass) + " waits for our purge of" + PurgedText(s, *c) +
                   ", which our engine holds back for" + held;
        }
        return "the host's collection at gap " + std::to_string(pass) + " waits for our purge of" + PurgedText(s, *c);
    }
    return {};
}

std::string AheadRefusal(Stream const& s, HostRecord const& r, size_t k, std::string const& level, bool& permanent) {
    permanent = true;
    for (size_t j = k + 1; j < r.gap.size(); ++j)
        if (auto const* t = std::get_if<R::Transition>(&r.gap[j]); t && j - std::min<size_t>(t->inner, j) <= k)
            return "a conversation's call around it (its Transition item " + std::to_string(j + 1) + "'s content reaches back over it)";
    std::unordered_set<UObject*> ours;
    if (USequence* root = GameRoot())
        for (unsigned i = 0; i < root->NestedSequences.Count(); ++i) ours.insert(root->NestedSequences.GetData()[i]);
    std::string joined;
    std::string joinedAt = "the host's list at the gap's start";
    auto join = [&](std::vector<R::OpRef> const& list, size_t item) {
        for (R::OpRef const& ref : list) {
            UObject* o = nullptr;
            if (!joined.empty() || (ResolveOp(s, ref, &o) == Res::Ok && ours.count(o))) continue;
            R::OpDef const* def = OpDefOf(s, ref);
            joined = def ? LevelName(s, def->level) : "?";
            if (item != SIZE_MAX) joinedAt = "its Nested item " + std::to_string(item + 1);
        }
    };
    join(g_o.nested, SIZE_MAX);
    std::unordered_map<std::string, uint16_t> at = g_o.hostLevelsHere;
    for (size_t i = r.gapFrom; i < k; ++i) {
        R::GapItem const& g = r.gap[i];
        if (auto const* n = std::get_if<R::Nested>(&g)) {
            joined.clear();
            join(n->sequences, i);
            continue;
        }
        if (auto const* x = std::get_if<R::Levels>(&g)) {
            for (R::LevelState const& l : x->changed) at[LevelName(s, l.level)] = l.flags;
            continue;
        }
        if (std::holds_alternative<R::Clock>(g) || std::holds_alternative<R::Trigger>(g) || std::holds_alternative<R::Skip>(g) ||
            std::holds_alternative<R::Expect>(g))
            continue;
        if (!joined.empty()) {
            permanent = _stricmp(joined.c_str(), level.c_str()) == 0;
            return std::string("its ") + R::GapItemName(g) + " item " + std::to_string(i + 1) + " ran on the host with level " + joined +
                   "'s Kismet in its world (" + joinedAt + "), not here yet";
        }
        if (!std::holds_alternative<R::Transition>(g) && !std::holds_alternative<R::SubPass>(g)) continue;
        for (auto const& [package, flags] : at) {
            if (!HostJoined(flags)) continue;
            ULevelStreaming* streaming = nullptr;
            LevelOfPackage(package, &streaming);
            if (!streaming || streaming->bIsVisible) continue;
            permanent = _stricmp(package.c_str(), level.c_str()) == 0 || !streaming->bShouldBeVisible;
            return std::string("its conversation's ") + R::GapItemName(g) + " item " + std::to_string(i + 1) + " ran on the host with level " +
                   package + " shown, not here yet";
        }
    }
    permanent = false;
    auto coming = [&](R::OpRef const& ref) {
        UObject* o = nullptr;
        return ResolveOp(s, ref, &o) == Res::Coming;
    };
    for (size_t i = r.gapFrom; i < k; ++i) {
        R::GapItem const& g = r.gap[i];
        if (auto const* m = std::get_if<R::Matinee>(&g); m && coming(m->op)) return "its Matinee item " + std::to_string(i + 1) + " names an op still coming here";
        if (auto const* p = std::get_if<R::Preload>(&g); p && (coming(p->op) || coming(p->sequence)))
            return "its Preload item " + std::to_string(i + 1) + " names an op still coming here";
        if (auto const* u = std::get_if<R::UiClose>(&g); u && u->kind == R::UiCloseKind::MessageStep && coming(u->op))
            return "its box answer, item " + std::to_string(i + 1) + ", names an op still coming here";
    }
    return {};
}

void CollectAheadOfLevel(Stream& s, HostRecord& r, std::string const& level) {
    size_t k = r.gapFrom;
    while (k < r.gap.size() && !std::holds_alternative<R::Collect>(r.gap[k])) ++k;
    if (k == r.gap.size()) return;
    bool const fresh = g_o.aheadLoggedPass != r.pass.header.pass;
    auto once = [&](std::string const& state) {
        if (!fresh && g_o.aheadLogged == state) return false;
        g_o.aheadLoggedPass = r.pass.header.pass, g_o.aheadLogged = state;
        return true;
    };
    bool permanent = false;
    std::string why = AheadRefusal(s, r, k, level, permanent);
    if (!why.empty() && permanent) {
        bool const fresh = once(why);
        if (fresh)
            Log("lockstep: stall at pass %u on level %s: the host's collection in its gap (item %zu of %zu) can't go ahead of it: %s; "
                "the level's rule reads the engine's calls",
                r.pass.header.pass, level.c_str(), k + 1, r.gap.size(), why.c_str());
        if (ShowWaitsBehindCollect(level)) {
            if (fresh) {
                std::string items;
                for (size_t i = r.gapFrom; i <= k && i < r.gap.size(); ++i) items += std::string(" ") + std::to_string(i + 1) + ":" + R::GapItemName(r.gap[i]);
                Log("lockstep: the gap's items up to its collection (gap %u):%s", r.pass.header.pass, items.c_str());
            }
            net::Diverged("a level's show waits behind the host's collection, which can't go ahead of it");
        }
        return;
    }
    if (why.empty()) GapReady(s, r, why, k + 1);
    if (!why.empty()) {
        if (once(why))
            Log("lockstep: stall at pass %u on level %s: the host's collection in its gap (item %zu of %zu) waits before it goes ahead: %s; the "
                "level's rule reads the engine's calls meanwhile",
                r.pass.header.pass, level.c_str(), k + 1, r.gap.size(), why.c_str());
        return;
    }
    bool diverged = false;
    why = CollectionsAtTheirPlaces(s, r, k + 1, diverged);
    if (diverged) return;
    if (!why.empty()) {
        g_o.aheadLevel = level;
        if (once(why))
            Log("lockstep: stall at pass %u on level %s: the host's collection in its gap (item %zu of %zu) goes ahead of it once this ends: %s",
                r.pass.header.pass, level.c_str(), k + 1, r.gap.size(), why.c_str());
        return;
    }
    ApplyGap(s, r, k + 1);
    Log("lockstep: stall at pass %u on level %s: the host's collection in its gap (item %zu of %zu) applied ahead of it, after the gap's "
        "items before it in the host's order; the level is read at this frame's level tick, after our streaming update",
        r.pass.header.pass, level.c_str(), k + 1, r.gap.size());
}

bool NestedLoadInFlight() {
    if (g_o.dropWaitsOnLoad) return true;
    if (g_o.nestedWaited.empty()) return false;
    ULevelStreaming* streaming = nullptr;
    LevelOfPackage(g_o.nestedWaited, &streaming);
    return streaming && levelstate::LoadInFlight(streaming) && !levelstate::NothingBrings(streaming);
}

void ApplyEffectsGap() {
    Stream* s = Paired();
    if (!s || s->records.empty()) return;
    HostRecord& r = s->records.front();
    if (r.pass.header.pass != g_o.nextPass || r.gapApplied || !HasWorldEffects(r) || PlayersOnly()) return;
    std::vector<USequence*> nested;
    std::string why;
    g_o.nestedWaited.clear(), g_o.showWaited.clear();
    if (!Runnable(*s, r, nested, why)) {
        std::string const level = !g_o.nestedWaited.empty() ? g_o.nestedWaited : g_o.showWaited;
        StallStart(why, true, NestedLoadInFlight());
        if (!level.empty()) CollectAheadOfLevel(*s, r, level);
        return;
    }
    bool diverged = false;
    if (std::string const wait = CollectionsAtTheirPlaces(*s, r, r.gap.size(), diverged); !wait.empty()) {
        if (!diverged) StallStart(wait, true, g_o.stallOnLoad);
        return;
    }
    StallEnd("its preconditions hold");
    unsigned impacts = 0;
    for (auto const& [place, effect] : r.effects) impacts += std::holds_alternative<proto::CastImpact>(effect.message);
    g_o.castImpacts += impacts;
    if (impacts && impacts == r.effects.size() && !HasWorldItems(r)) ++g_o.impactOnlyGaps;
    ApplyGap(*s, r);
    r.gapApplied = true;
    if (g_o.effectGaps++ < kLogged || g_o.effectGaps % 100 == 0) {
        unsigned triggers = 0, transitions = 0;
        for (R::GapItem const& g : r.gap) triggers += std::holds_alternative<R::Trigger>(g), transitions += std::holds_alternative<R::Transition>(g);
        std::string first = r.effects.empty() ? "-" : std::visit([](auto const& m) { return std::string(proto::RowOf<std::decay_t<decltype(m)>>().name); },
                                                                 r.effects.front().second.message);
        Log("lockstep: world effects of gap %u (world %u) applied at the frame start: %zu of the host's (%s first), %u triggers, %u transitions",
            r.pass.header.pass, g_o.kismetWorld, r.effects.size(), first.c_str(), triggers, transitions);
    }
}

bool IsBoxAnswer(R::GapItem const& g) {
    auto const* u = std::get_if<R::UiClose>(&g);
    return u && (u->kind == R::UiCloseKind::MessageStep || u->kind == R::UiCloseKind::Tutorial || u->kind == R::UiCloseKind::PartyConfirm);
}

bool IsMenuItem(R::GapItem const& g) {
    auto const* m = std::get_if<R::ScreenCommand>(&g);
    return m && m->screen == R::Screen::CharacterRecord && !R::PersonalCall(m->call);
}

char const* Unsplittable(HostRecord const& r, size_t k) {
    for (size_t i = r.gapFrom; i <= k; ++i)
        if (std::holds_alternative<R::Transition>(r.gap[i]) || std::holds_alternative<R::SubPass>(r.gap[i])) return R::GapItemName(r.gap[i]);
    for (size_t j = k + 1; j < r.gap.size(); ++j)
        if (auto const* t = std::get_if<R::Transition>(&r.gap[j]); t && j - std::min<size_t>(t->inner, j) <= k) return "Transition";
    return nullptr;
}

size_t OpenEnd(HostRecord const& r) {
    size_t i = r.gap.size();
    for (; i > r.gapFrom; --i)
        if (auto const* d = std::get_if<R::Draw>(&r.gap[i - 1]); !d || d->source != R::DrawSource::FindByTag) break;
    return i > r.gapFrom && std::holds_alternative<R::Event>(r.gap[i - 1]) ? i - 1 : r.gap.size();
}

void ApplyBoxAnswers() {
    if (g_o.boxDiverged) return;
    Stream* s = Paired();
    if (!s) return;
    bool const open = s->records.empty();
    HostRecord& r = open ? s->open : s->records.front();
    bool const here = (open ? s->lastPass + 1 : r.pass.header.pass) == g_o.nextPass && !r.gapApplied;
    auto menuAhead = [&] {
        for (size_t k = r.gapFrom; here && k < r.gap.size(); ++k)
            if (IsMenuItem(r.gap[k])) return true;
        return false;
    };
    if (!kismetbox::Marked() && !menuAhead()) return;
    if (!PlayersOnly() && kismetbox::Marked() && !menuAhead()) {
        if (s->records.empty() || s->records.front().pass.header.pass != g_o.nextPass) return;
        HostRecord const& next = s->records.front();
        for (R::GapItem const& g : next.gap)
            if (IsBoxAnswer(g) || std::holds_alternative<R::UnitRuns>(g)) return;
        g_o.boxDiverged = true;
        if (screens::Marked())
            return Divergence("the host's followed menu went without its call while its world ran",
                              "our copy of its followed menu up, the host's gap " + std::to_string(next.pass.header.pass) + " complete with " +
                                  std::to_string(next.gap.size()) + " items, neither a call of its menu nor a UnitRuns");
        return Divergence("the host's paused unit went without its answer while its world ran",
                          "our copy from pass " + std::to_string(g_o.playersOnlyPass) + ", the host's gap " + std::to_string(next.pass.header.pass) +
                              " complete with " + std::to_string(next.gap.size()) + " items, neither an answer nor a UnitRuns");
    }
    if (open) r.pass.header.pass = s->lastPass + 1;
    if (!here) return;
    while (!g_o.boxDiverged) {
        size_t k = r.gapFrom;
        while (k < r.gap.size() && !IsBoxAnswer(r.gap[k]) && !std::holds_alternative<R::UnitRuns>(r.gap[k]) && !IsMenuItem(r.gap[k])) ++k;
        bool const found = k < r.gap.size();
        bool const runs = found && std::holds_alternative<R::UnitRuns>(r.gap[k]);
        bool const menu = found && IsMenuItem(r.gap[k]);
        if (!kismetbox::Marked() && !menu) return;
        if (!found && !open) {
            g_o.boxDiverged = true;
            if (screens::ShopWaiting())
                return Divergence("the host's record went on with no opener for the shop our replay of its pass opened",
                                  "our shop from pass " + std::to_string(g_o.playersOnlyPass) + ", the host's gap " + std::to_string(r.pass.header.pass) +
                                      " complete with " + std::to_string(r.gap.size()) + " items, none of a followed menu's or a UnitRuns from item " +
                                      std::to_string(r.gapFrom + 1));
            if (screens::SpecializationWaiting())
                return Divergence("the host's record went on with no opener for the specialization screen our replay of its pass opened",
                                  "our screen from pass " + std::to_string(g_o.playersOnlyPass) + ", the host's gap " + std::to_string(r.pass.header.pass) +
                                      " complete with " + std::to_string(r.gap.size()) + " items, none of a followed menu's or a UnitRuns from item " +
                                      std::to_string(r.gapFrom + 1));
            if (screens::LockerWaiting())
                return Divergence("the host's record went on with no opener for the crew locker our replay of its pass opened",
                                  "our locker from pass " + std::to_string(g_o.playersOnlyPass) + ", the host's gap " + std::to_string(r.pass.header.pass) +
                                      " complete with " + std::to_string(r.gap.size()) + " items, none of a followed menu's or a UnitRuns from item " +
                                      std::to_string(r.gapFrom + 1));
            if (screens::LootWaiting())
                return Divergence("the host's record went on with no opener for the loot screen our replay of its pass opened",
                                  "our screen from pass " + std::to_string(g_o.playersOnlyPass) + ", the host's gap " + std::to_string(r.pass.header.pass) +
                                      " complete with " + std::to_string(r.gap.size()) + " items, none of a followed menu's or a UnitRuns from item " +
                                      std::to_string(r.gapFrom + 1));
            if (screens::Marked())
                return Divergence("the host's world ran its next pass with its followed screen up and no UnitRuns",
                                  "our copy of its followed menu up, the host's gap " + std::to_string(r.pass.header.pass) + " complete with " +
                                      std::to_string(r.gap.size()) + " items, none of its menu's calls or a UnitRuns from item " + std::to_string(r.gapFrom + 1));
            return Divergence("the host went on with no answer to the box its pass opened",
                              "our box from pass " + std::to_string(g_o.playersOnlyPass) + ", the host's gap " + std::to_string(r.pass.header.pass) + " complete with " +
                                  std::to_string(r.gap.size()) + " items, none an answer or a UnitRuns from item " + std::to_string(r.gapFrom + 1));
        }
        bool const answered = found && !runs && !menu;
        size_t const upTo = found ? k + 1 : OpenEnd(r);
        if (!found && upTo == r.gapFrom && (r.effectsFrom == r.effects.size() || r.effects[r.effectsFrom].first > upTo)) return;
        if (char const* item = upTo > r.gapFrom ? Unsplittable(r, upTo - 1) : nullptr) {
            g_o.boxDiverged = true;
            return Divergence("the host's answer to its box (or its UnitRuns) came with a conversation's item it can't be split from",
                              std::string("a ") + item + " item at or around the answer, item " + std::to_string(upTo) + " of gap " + std::to_string(r.pass.header.pass));
        }
        std::string why;
        bool const effectsBefore = r.effectsFrom < r.effects.size() && r.effects[r.effectsFrom].first <= k;
        if (menu && (k > r.gapFrom || effectsBefore)) {
            RequestUpTo(*s, r, open ? k : SIZE_MAX);
            if (!GapReady(*s, r, why, k, true)) return StallStart(why, true, g_o.dropWaitsOnLoad);
            bool diverged = false;
            if (std::string const wait = CollectionsAtTheirPlaces(*s, r, k, diverged); !wait.empty()) {
                if (!diverged) StallStart(wait, true, g_o.stallOnLoad);
                return;
            }
            ApplyGap(*s, r, k, true);
            continue;
        }
        if (menu) screens::Prepare(std::get<R::ScreenCommand>(r.gap[k]), r.pass.header.pass);
        RequestUpTo(*s, r, open ? upTo : SIZE_MAX);
        if (!GapReady(*s, r, why, upTo, !found)) return StallStart(why, true, g_o.dropWaitsOnLoad);
        bool diverged = false;
        if (std::string const wait = CollectionsAtTheirPlaces(*s, r, upTo, diverged); !wait.empty()) {
            if (!diverged) StallStart(wait, true, g_o.stallOnLoad);
            return;
        }
        StallEnd(answered ? "the items before the host's answer are here"
                 : runs   ? "the items before the host's UnitRuns are here"
                 : menu   ? "the host's call on its followed menu can run here"
                          : "the host's items so far are here");
        ApplyGap(*s, r, upTo, !found);
        if (!answered && !menu) return;
    }
}

void TestFrameStart() {
    for (std::string const& level : g_o.heldHidden) {
        ULevelStreaming* streaming = nullptr;
        LevelOfPackage(level, &streaming);
        if (!streaming || !levelstate::Shows(levelstate::StageOf(streaming))) continue;
        if (g_o.holdSeen.insert(level).second)
            Log("lockstep: test: level %s held hidden here (it was %s), not the host's request", level.c_str(),
                levelstate::Visible(levelstate::StageOf(streaming)) ? "shown" : "asked to show");
        streaming->bShouldBeVisible = false;
    }
    if (uint32_t id = std::exchange(g_o.dropId, 0)) {
        AActor* actor = net::ClientSyncedActor(id);
        if (!actor) return Log("lockstep: test: the host's id %u has no actor here: nothing dropped", id);
        std::string path = kismet::PathOf(actor);
        alignas(16) unsigned char parms[16] = {};
        net::OwnRemovalScope const onPurpose(actor);
        CallFunction(actor, L"Destroy", parms, true);
        Log("lockstep: test: the host's id %u (%s) destroyed here%s", id, path.c_str(), actor->bDeleteMe ? "" : " (refused)");
    }
}

void Reset() {
    ReleaseHeldPlayer("a new session");
    g_streams.clear();
    g_retired.clear();
    g_packages.clear();
    g_packageNames.clear();
    g_delays.clear();
    g_hostPreloads.clear();
    g_root = nullptr;
    g_nextLineMs = 0;
    g_o = {};
    collect::Disarm();
}

}

void SessionStart() {
    if (g_o.driven) LogLine("a new session");
    Reset();
}

void SessionEnd(char const* why) {
    screens::Release(why);
    uilock::ReleaseAll(why);
    if (!g_o.driven && g_streams.empty()) return;
    if (g_o.driven) {
        LogLine(why);
        Log("lockstep: world %u: our level Kismet runs on its own frames again (%s), from the replayed state", g_o.kismetWorld, why);
        g_o.driven = false;
        ReleaseHeldPlayer("our world runs on its own again");
        placeable::OnDrivenEnd();
        matinee::Reset(why);
    }
    Reset();
}

void Received(proto::Pass const& m, double enetMs) {
    Stream* stream = StreamFor(m.kismetWorld);
    if (!stream) return;
    Stream& s = *stream;
    CopyEntries(s);
    if (s.broken) return;
    uint32_t count = (m.header.flags & R::kHasGapCount) ? m.header.gapCount : 0;
    if (m.header.pass != s.lastPass + 1 || count != s.open.gap.size() + s.open.effects.size()) {
        s.broken = true;
        Log("lockstep: WARNING the host's Kismet world %u: pass %u after pass %u with %zu of its %u gap items: its stream can't be replayed", s.number,
            m.header.pass, s.lastPass, s.open.gap.size() + s.open.effects.size(), count);
        if (g_o.driven && Paired() == &s) net::Diverged("the host's stream can't be replayed");
        return;
    }
    s.lastPass = m.header.pass;
    if (s.records.size() > 36000 && !g_o.overflowLogged)
        g_o.overflowLogged = true, Log("lockstep: WARNING the host's Kismet world %u: %zu records waiting here (our world stalled or far behind)",
                                       s.number, s.records.size());
    HostRecord r = std::move(s.open);
    s.open = {};
    r.pass = m;
    r.receivedMs = NowMs();
    r.receivedUs = rec::ClockUs();
    r.enetUs = r.receivedUs - static_cast<uint32_t>(std::max(0.0, r.receivedMs - enetMs) * 1000);
    r.sentUs = rec::HostStampHere(m.sentUs);
    s.records.push_back(std::move(r));
}

void ReceivedGap(uint8_t kismetWorld, uint32_t gap, R::GapItem const& item) {
    Stream* stream = StreamFor(kismetWorld);
    if (!stream) return;
    Stream& s = *stream;
    CopyEntries(s);
    if (s.broken) return;
    if (gap != s.lastPass + 1) {
        s.broken = true;
        Log("lockstep: WARNING the host's Kismet world %u: a gap item of gap %u after pass %u: its stream can't be replayed", s.number, gap,
            s.lastPass);
        if (g_o.driven && Paired() == &s) net::Diverged("the host's stream can't be replayed");
        return;
    }
    s.open.gap.push_back(item);
    if (auto const* t = std::get_if<R::Transition>(&s.open.gap.back()); t && g_o.driven && Paired() == &s) {
        size_t const at = s.open.gap.size() - 1;
        if (at - std::min<size_t>(t->inner, at) < s.open.gapFrom) {
            g_o.boxDiverged = true;
            Divergence("the host's conversation item reaches back over the gap we applied ahead of its next pass",
                       "a Transition at item " + std::to_string(at + 1) + " of gap " + std::to_string(gap) + " with " + std::to_string(t->inner) +
                           " items of content, " + std::to_string(s.open.gapFrom) + " applied ahead");
        }
    }
}

void ReceivedEffect(uint8_t kismetWorld, uint32_t gap, net::Effect const& effect) {
    Stream* stream = StreamFor(kismetWorld);
    if (!stream) return;
    Stream& s = *stream;
    if (s.broken) return;
    if (gap != s.lastPass + 1) {
        s.broken = true;
        Log("lockstep: WARNING the host's Kismet world %u: a world effect of gap %u after pass %u: its stream can't be replayed", s.number, gap,
            s.lastPass);
        if (g_o.driven && Paired() == &s) net::Diverged("the host's stream can't be replayed");
        return;
    }
    s.open.effects.push_back({s.open.gap.size(), effect});
}

void NoteHostPath(uint8_t kismetWorld, uint64_t hash, std::string const& path) {
    Stream* s = StreamOf(kismetWorld);
    if (!s) return;
    bool const fresh = s->paths.insert_or_assign(hash, path).second;
    if (fresh && g_o.hostPathLines++ < 20)
        Log("lockstep: the host named %s destroyed (its Kismet world %u): our copy found by its path from here on", path.c_str(), kismetWorld);
}

void ReceivedWorldBegin(proto::WorldBegin const& m) {
    g_retired.erase(m.kismetWorld);
    Stream* stream = StreamFor(m.kismetWorld);
    if (!stream) return;
    Stream& s = *stream;
    CopyEntries(s);
    s.begun = true, s.cause = m.cause, s.resync = m.resync, s.fromWorld = m.fromWorld, s.arrival = ++g_arrivals;
    s.map = m.map, s.area = m.area, s.startPoint = m.startPoint;
    Log("lockstep: the host's Kismet world %u begins (%s; map %s, resync %u, from world %u, area %s, start point %s)", m.kismetWorld,
        net::CauseText(m.cause), m.map.c_str(), m.resync, m.fromWorld, m.area.empty() ? "-" : m.area.c_str(),
        m.startPoint.empty() ? "-" : m.startPoint.c_str());
    TryPair();
}

void ReceivedWorldEnd(proto::WorldEnd const& m) {
    Stream* s = StreamOf(m.kismetWorld);
    if (!s) return;
    s->ended = true, s->endPass = m.lastPass, s->endResync = m.resync;
    Log("lockstep: the host's Kismet world %u ends after pass %u (%s %u; %zu of its records here)", m.kismetWorld, m.lastPass,
        m.resync ? "the save of resync" : "its map load, resync", m.resync, s->records.size());
}

void OnCareerStart() {
    g_careerMark = g_arrivals;
}

void OnMapLoad(bool after, proto::WorldCause cause, uint32_t resync, std::string const& map) {
    if (after) {
        if (g_o.driven) g_o.kismetWorld = rec::KismetWorld();
        return;
    }
    bool session = net::ClientInSession();
    if (g_o.driven) LogLine("its map load"), matinee::Reset("our map load");
    g_o.heldPawn = nullptr;
    Stream const* paired = Paired();
    bool leftKnown = paired != nullptr;
    uint8_t leftStream = paired ? paired->number : 0;
    if (Paired())
        for (int k = 0; k <= g_o.stream; ++k) g_retired.insert(g_streams.front().number), g_streams.pop_front();
    g_packages.clear();
    g_packageNames.clear();
    g_delays.clear();
    g_hostPreloads.clear();
    g_root = nullptr;
    g_o = {};
    collect::Disarm();
    if (!session || _stricmp(map.c_str(), "EntryMenu") == 0) return;
    g_o.driven = true;
    g_o.cause = cause, g_o.resync = resync, g_o.map = map;
    g_o.leftKnown = leftKnown, g_o.leftStream = leftStream;
    g_o.kismetWorld = rec::KismetWorld();
    g_o.beganMs = NowMs();
    Log("lockstep: our map load in a session (%s, map %s, resync %u%s): its world runs only the host's passes from pass 1", net::CauseText(cause),
        map.c_str(), resync, cause == proto::WorldCause::MapChange ? (leftKnown ? (", leaving the host's world " + std::to_string(leftStream)).c_str() : ", from no host world") : "");
    if (cause == proto::WorldCause::Unshared) g_o.divergeDue = "our load in a session isn't one the host shares";
    else if (cause == proto::WorldCause::MapChange && !leftKnown) g_o.divergeDue = "our map change left no host world we replayed";
    if (!g_o.divergeDue.empty()) Log("lockstep: WARNING %s: no host stream will run its Kismet", g_o.divergeDue.c_str()), StallStart(g_o.divergeDue);
    g_pairingInMapLoad = true;
    TryPair();
    g_pairingInMapLoad = false;
}

void FrameMark() {
    uint32_t us = rec::ClockUs();
    if (g_o.driven && PlayersOnly()) g_o.stallEndMs = NowMs();
    bool longFrame = g_lastFrameUs && static_cast<int32_t>(us - g_lastFrameUs) > kHitchUs;
    g_lastFrameUs = us;
    if (!longFrame || !g_o.driven || !g_o.windowOpen || (g_o.stalled && g_o.stallPrecondition)) return;
    g_o.hitchEndUs = us, g_o.hitchSeen = true;
    ++g_o.hitches;
}

void FrameStart(bool loading) {
    double now = NowMs();
    g_o.aheadLevel.clear();
    if (!g_o.driven) return;
    if (now >= g_o.nextSecondMs) {
        g_o.nextSecondMs = now + 1000;
        if (!g_o.secondMs.empty())
            Log("lockstep: the last second's replay lag: %zu passes, p50 %.0f ms, max %.0f (waited: hitch %u, stall %u, held %u)", g_o.secondMs.size(),
                Percentile(g_o.secondMs, 0.5), MaxOf(g_o.secondMs), g_o.secondWaits[kWaitHitch], g_o.secondWaits[kWaitStall],
                g_o.secondWaits[kWaitHeld]);
        g_o.secondMs.clear();
        for (unsigned& n : g_o.secondWaits) n = 0;
    }
    if (!g_o.releaseDue.empty()) {
        std::string const why = std::exchange(g_o.releaseDue, {});
        ReleaseHeldPlayer(why.c_str());
    }
    if (!g_o.divergeDue.empty()) {
        std::string why = std::exchange(g_o.divergeDue, {});
        net::Diverged(why.c_str());
    }
    if (Stream* s = Paired(); !loading && s && s->ended && !s->endResync && g_o.nextPass > s->endPass && s->records.empty() &&
                              !g_o.noTravelDiverged && !g_o.travelAreaDiffered && !travel::Coming()) {
        for (Stream const& next : g_streams)
            if (next.begun && next.cause == proto::WorldCause::MapChange && next.fromWorld == s->number) {
                if (!g_o.hostTravelTried && !next.area.empty() && !travel::ReplayCalled()) {
                    g_o.hostTravelTried = true;
                    bool const skip = std::exchange(g_o.noFollowArmed, false);
                    Log("lockstep: the host's world %u ended in a map change to %s (%s) outside its passes: we go there too%s", s->number,
                        next.area.c_str(), next.startPoint.c_str(), skip ? " (test: without our MoveToArea)" : "");
                    travel::FollowHost(next.area, next.startPoint, skip);
                    break;
                }
                g_o.noTravelDiverged = true;
                Log("lockstep: WARNING the host's world %u ended in a map change to %s (%s) that our travel didn't reach (%s)", s->number,
                    next.area.c_str(), next.startPoint.c_str(), g_o.hostTravelTried ? "our follow of it" : travel::ReplayCalled() ? "our replay's" : "no area to follow");
                net::Diverged("the host changed map, and our travel there didn't happen");
                break;
            }
    }
    if (!loading) ApplyBoxAnswers(), TestFrameStart(), ApplyEffectsGap();
    if (g_o.stream < 0 && !g_o.stalled && now - g_o.beganMs > 2000)
        StallStart(std::string("waiting for the host's stream of ") + net::CauseText(g_o.cause) + (g_o.resync ? " " + std::to_string(g_o.resync) : ""));
    if (!g_nextLineMs) g_nextLineMs = now + kLineMs;
    if (now >= g_nextLineMs) g_nextLineMs = now + kLineMs, LogLine("the last minute");
}

static void StepPictures(USequence* root, float deltaSeconds) {
    net::BeginDrivenUnit();
    matinee::StepPictures(deltaSeconds, root);
    net::EndDrivenUnit();
}

bool HostShownLevelsHere();

bool Drives(UObject* sequence, uint32_t depth) {
    return depth == 0 && g_o.driven && !g_inUnit && rec::IsGameRoot(sequence);
}

void OnWorldKismet(UObject* rootObject, float deltaSeconds, MECoopSequenceUpdateFn* original, uint32_t* done) {
    *done = 0;
    auto* root = static_cast<USequence*>(rootObject);
    g_root = root;
    Stream* s = Paired();
    if (!s) {
        ++g_o.framesWithout;
        StepPictures(root, deltaSeconds);
        return;
    }
    unsigned ran = 0;
    if (s->ended && g_o.nextPass > s->endPass && s->records.empty() && !g_o.endLogged) {
        g_o.endLogged = true;
        Log("lockstep: world %u replayed the host's Kismet world %u to its end (pass %u, %s): waiting for our load", g_o.kismetWorld, s->number,
            s->endPass, s->endResync ? ("the save of resync " + std::to_string(s->endResync)).c_str() : "the host's map load");
    }
    if (s->broken && s->records.empty()) net::Diverged("the host's stream can't be replayed");
    while (!s->records.empty()) {
        HostRecord& r = s->records.front();
        if (r.pass.header.pass != g_o.nextPass) {
            StallStart("the host's records skip from pass " + std::to_string(g_o.nextPass) + " to " + std::to_string(r.pass.header.pass));
            net::Diverged("the host's records skip a pass");
            break;
        }
        if (PlayersOnly()) {
            ++g_o.playersOnly;
            g_o.stallEndMs = NowMs();
            break;
        }
        if (g_o.playersOnlyByReplay) {
            g_o.playersOnlyByReplay = false;
            Log("lockstep X11: players-only from pass %u ended before pass %u of world %u", g_o.playersOnlyPass, r.pass.header.pass, g_o.kismetWorld);
        }
        if (!r.gapApplied && HasWorldEffects(r)) {
            g_o.heldMs = NowMs();
            if (ran && g_o.collectStops++ < 50 && HasCollect(r))
                Log("lockstep: the replay stops in front of the host's collection before its pass %u, after %u passes this frame: ours at the next frame start",
                    r.pass.header.pass, ran);
            break;
        }
        std::vector<USequence*> nested;
        std::string why;
        g_o.nestedWaited.clear();
        if (!Runnable(*s, r, nested, why)) {
            StallStart(why, true, NestedLoadInFlight());
            break;
        }
        StallEnd("its preconditions hold");
        if (g_o.heldPawn.Kept() && HostShownLevelsHere() && g_o.releaseDue.empty()) g_o.releaseDue = "the host's levels are shown here";
        if (!r.gapApplied) ApplyGap(*s, r);
        RunPass(root, *s, r, nested, original);
        NoteLag(r);
        ++ran, ++g_o.passes, ++g_o.nextPass;
        s->records.pop_front();
    }
    if (!ran) ++g_o.framesWithout;
    g_o.maxPerFrame = std::max(g_o.maxPerFrame, ran);
    if (!g_o.windowOpen && g_o.startStallEnded && s->records.empty()) g_o.windowOpen = true, g_o.windowUs = rec::ClockUs();
    StepPictures(root, deltaSeconds);
    double lag = 0;
    for (HostRecord const& r : s->records) lag += FloatOf(r.pass.header.deltaBits);
    g_o.lagS = lag;
    net::AfterReplay();
}

bool HostCollectionAhead(std::string const& package) {
    return !g_o.aheadLevel.empty() && _stricmp(g_o.aheadLevel.c_str(), package.c_str()) == 0;
}

bool Driven() {
    return g_o.driven;
}

bool HostPreloaded(UObject* op) {
    return g_hostPreloads.count(op) != 0;
}

bool Replayed(uint32_t pass) {
    return g_o.driven && pass < g_o.nextPass;
}

void LevelRemoved(UObject* level, std::string const& name) {
    if (g_inUnit) g_removedInUnit.push_back({level, name});
}

bool InUnit() {
    return g_inUnit;
}

uint16_t HostRequested(ULevelStreaming* l, bool* known) {
    char const* name = l->PackageName.GetName();
    auto host = g_o.driven && name ? g_o.hostLevels.find(name) : g_o.hostLevels.end();
    *known = host != g_o.hostLevels.end();
    if (!*known) return 0;
    return static_cast<uint16_t>(((host->second & R::kLevelShouldBeLoaded) ? R::kRequestLoaded : 0) | ((host->second & R::kLevelShouldBeVisible) ? R::kRequestVisible : 0));
}

bool RequestsDifferHere() {
    return g_o.driven && RequestsDiffer();
}

bool HostShowsSetUp(std::string const& package, bool* known) {
    auto here = g_o.driven ? g_o.hostLevelsHere.find(package) : g_o.hostLevelsHere.end();
    if (here != g_o.hostLevelsHere.end()) return *known = true, levelstate::StageOfFlags(here->second) == levelstate::Stage::Shown;
    auto host = g_o.driven ? g_o.hostLevels.find(package) : g_o.hostLevels.end();
    *known = host != g_o.hostLevels.end();
    return *known && levelstate::StageOfFlags(host->second) == levelstate::Stage::Shown;
}

bool OurShowComing(std::string const& package) {
    ULevelStreaming* streaming = nullptr;
    LevelOfPackage(package, &streaming);
    return (streaming && levelstate::AskedShown(levelstate::StageOf(streaming))) || ShowWaitsBehindCollect(package);
}

bool HostAsksShow(std::string const& package, bool* known) {
    auto here = g_o.driven ? g_o.hostLevelsHere.find(package) : g_o.hostLevelsHere.end();
    if (here != g_o.hostLevelsHere.end()) return *known = true, levelstate::AskedShown(levelstate::StageOfFlags(here->second));
    auto host = g_o.driven ? g_o.hostLevels.find(package) : g_o.hostLevels.end();
    *known = host != g_o.hostLevels.end();
    return *known && levelstate::AskedShown(levelstate::StageOfFlags(host->second));
}

void LogForCrash() {
    Log("CRASH: the replay: driven %d, our Kismet world %u, stream %d, the next pass %u, the last stall's pass %u (stalled %d), in a unit %d, in a pass %d, in a sub-pass %d, in a call %d, applying a gap %d",
        g_o.driven ? 1 : 0, g_o.kismetWorld, g_o.stream, g_o.nextPass, g_o.stallPass, g_o.stalled ? 1 : 0, g_inUnit ? 1 : 0, g_inPass ? 1 : 0, g_inSub ? 1 : 0, g_inCall ? 1 : 0, g_applying ? 1 : 0);
}

bool InPass() {
    return g_inPass;
}

void ApplyOldWorldTail() {
    Stream* s = Paired();
    if (!g_o.driven || !s || !s->ended || s->endResync || (s->open.gap.size() <= s->open.gapFrom && s->open.effects.size() <= s->open.effectsFrom)) return;
    unsigned plots = 0;
    for (size_t k = s->open.gapFrom; k < s->open.gap.size(); ++k)
        if (auto const* p = std::get_if<R::Plot>(&s->open.gap[k])) Driver::Plot(*p), ++plots;
    Log("lockstep: the host's Kismet world %u's tail after its pass %u: %zu gap items (%u plot writes applied here, the rest dies with the old "
        "world; %zu applied ahead before), %zu world effects not applied", s->number, s->endPass, s->open.gap.size() - s->open.gapFrom, plots,
        s->open.gapFrom, s->open.effects.size() - s->open.effectsFrom);
    s->open = {};
}

bool HostShownLevelsHere() {
    if (!g_o.hostTriggerNamed) return false;
    for (auto const& [package, flags] : g_o.hostLevels) {
        if (!HostShows(flags)) continue;
        ULevelStreaming* streaming = nullptr;
        LevelOfPackage(package, &streaming);
        if (streaming && !levelstate::Visible(levelstate::StageOf(streaming))) return false;
    }
    return true;
}

void ReleaseHeldPlayer(char const* why) {
    APawn* pawn = std::exchange(g_o.heldPawn, nullptr).Get();
    if (!pawn) return;
    if (APlayerController* pc = LocalPlayerController(); !pc || pc->Pawn != pawn)
        return Log("lockstep: %s isn't our player any more: its physics stay as they are (%s)", kismet::PathOf(pawn).c_str(), why);
    if (pawn->Physics != 0)
        return Log("lockstep: our player %s left with physics %u (set meanwhile), not given back %u (%s)", kismet::PathOf(pawn).c_str(), pawn->Physics,
                   g_o.heldPhysics, why);
    alignas(16) unsigned char parms[16] = {};
    parms[0] = g_o.heldPhysics;
    CallFunction(pawn, L"SetPhysics", parms, true);
    Log("lockstep: our player %s released at (%.1f, %.1f, %.1f), physics %u again (%s)", kismet::PathOf(pawn).c_str(), pawn->Location.X,
        pawn->Location.Y, pawn->Location.Z, g_o.heldPhysics, why);
}

void HoldPlayerForLevels(APawn* pawn) {
    if (!g_o.driven || !pawn || g_o.heldPawn.Kept()) return;
    g_o.heldPawn = pawn, g_o.heldPhysics = pawn->Physics;
    pawn->Physics = 0;
    pawn->Velocity = FVector{0, 0, 0}, pawn->Acceleration = FVector{0, 0, 0};
    Log("lockstep: our player %s held where it spawned (physics %u) until the host's levels are in here", kismet::PathOf(pawn).c_str(),
        g_o.heldPhysics);
}

TravelGate OldWorldGate(std::string const& area) {
    if (!g_o.driven) return TravelGate::Drop;
    Stream* s = Paired();
    if (!s || s->broken || (s->ended && s->endResync)) return TravelGate::Drop;
    if (!s->ended || g_o.nextPass <= s->endPass) return TravelGate::Hold;
    for (Stream const& next : g_streams) {
        if (!next.begun || next.arrival <= s->arrival) continue;
        if (next.cause == proto::WorldCause::MapChange && _stricmp(next.area.c_str(), area.c_str()) == 0) return TravelGate::Release;
        if (next.cause == proto::WorldCause::MapChange && !g_o.travelAreaDiffered) {
            g_o.travelAreaDiffered = true;
            Log("lockstep: WARNING the host's map change went to %s, our replay's travel to %s", next.area.c_str(), area.c_str());
            net::Diverged("the host's map change went elsewhere than our replay's travel");
        }
        return TravelGate::Drop;
    }
    return TravelGate::Hold;
}

bool Stalled() {
    Stream* s = Paired();
    return g_o.driven && (g_o.stalled || g_o.stream < 0 || (s && s->ended && g_o.nextPass > s->endPass));
}

bool HostTimeDilation(float* value) {
    if (!g_o.driven || !g_o.hostDilationKnown) return false;
    *value = g_o.hostDilation;
    return true;
}

bool PlayersOnlyByReplay() {
    if (!g_o.driven || !g_o.playersOnlyByReplay) return false;
    APlayerController* pc = LocalPlayerController();
    return pc && pc->WorldInfo && pc->WorldInfo->bPlayersOnly;
}

bool ReplayedPass(uint8_t* hostKismetWorld, uint32_t* pass) {
    Stream* s = Paired();
    if (!g_o.driven || !s) return false;
    *hostKismetWorld = s->number, *pass = g_o.nextPass - 1;
    return true;
}

bool ReplayPlace(uint8_t* hostKismetWorld, uint32_t* gap, uint32_t* items) {
    Stream* s = Paired();
    if (!g_o.driven || !s) return false;
    *hostKismetWorld = s->number, *gap = g_o.nextPass, *items = 0;
    HostRecord const* r = !s->records.empty() ? &s->records.front() : s->lastPass + 1 == g_o.nextPass ? &s->open : nullptr;
    if (r && (r == &s->open || r->pass.header.pass == g_o.nextPass)) *items = static_cast<uint32_t>(r->gapApplied ? r->gap.size() : r->gapFrom);
    return true;
}

bool StallOnLoad() {
    return g_o.stalled && g_o.stallLoad;
}

bool StallOnPrecondition() {
    return g_o.driven && g_o.stalled && g_o.stallPrecondition && Paired();
}

double StallSeconds() {
    return g_o.driven && g_o.stalled ? (NowMs() - g_o.stallSinceMs) / 1000 : 0;
}

std::string StallText() {
    if (!g_o.driven) return {};
    Stream* s = Paired();
    if (!s) return "no stream of the host's yet";
    if (s->ended && g_o.nextPass > s->endPass) return "the host's world ended (a load comes)";
    return g_o.stalled ? g_o.stallWhy : std::string();
}

bool ReplayedGameTime(float* gameTime) {
    if (!g_o.driven || !g_o.gameTimeKnown) return false;
    *gameTime = g_o.gameTime;
    return true;
}

bool Applying() {
    return g_applying;
}

CallWriteAnswer InCallWrite(int kind, int index, uint32_t raw, bool profile) {
    if (!g_inCall || g_inSub) return CallWriteAnswer::NotInCall;
    if (std::exchange(g_o.plotCallArmed, false)) {
        uint32_t flipped = kind == static_cast<int>(R::PlotKind::Bool) ? (raw ? 0u : 1u) : raw ^ 1u;
        Log("lockstep: test: our plot write %d of kind %d in the host's call: 0x%x flipped to 0x%x", index, kind, raw, flipped);
        raw = flipped;
    }
    char const* what = kind == static_cast<int>(R::PlotKind::Bool) ? "bool" : kind == static_cast<int>(R::PlotKind::Int) ? "int" : "float";
    for (CallWrite& w : g_callWrites) {
        R::Plot const& p = w.plot;
        if (w.pair != CallWrite::Pair::None || static_cast<int>(p.kind) != kind || p.index != index) continue;
        if (profile) {
            w.pair = CallWrite::Pair::HostsAfter;
            return CallWriteAnswer::Blocked;
        }
        if (p.kind == R::PlotKind::Bool ? (p.raw != 0) != (raw != 0) : p.raw != raw) {
            w.pair = CallWrite::Pair::Differed;
            char detail[96];
            snprintf(detail, sizeof detail, "%s %d: ours 0x%x, the host's 0x%x", what, index, raw, p.raw);
            Divergence("our plot write in the host's performed call with another value", detail);
            return CallWriteAnswer::Blocked;
        }
        w.pair = CallWrite::Pair::Ours;
        ++g_o.callWritesOurs;
        return CallWriteAnswer::GoesAhead;
    }
    if (profile) return CallWriteAnswer::Blocked;
    char detail[64];
    snprintf(detail, sizeof detail, "%s %d = 0x%x", what, index, raw);
    Divergence("our plot write the host's performed call didn't make", detail);
    return CallWriteAnswer::Blocked;
}

bool HostBound() {
    return g_inPass || g_inSub;
}

bool HostWorldOver() {
    Stream* s = Paired();
    return g_o.driven && s && s->ended && g_o.nextPass > s->endPass;
}

R::TimedEnd const* TakeHostEnd(UObject* op, R::Slot slot, uint32_t j) {
    return HostBound() ? g_driver.TakeEnd(op, slot, j) : nullptr;
}

R::Running const* TakeHostRunning(UObject* op, uint32_t j) {
    return HostBound() ? g_driver.TakeRunning(op, j) : nullptr;
}

void WriteVars(UObject* op, std::vector<R::VarValue> const& vars, bool afterPublish) {
    if (!HostBound() || !g_driver.stream() || vars.empty()) return;
    if (afterPublish) g_driver.Owe(static_cast<USequenceOp*>(op), vars);
    else WriteValues(static_cast<USequenceOp*>(op), vars, *g_driver.stream());
}

void Undecided(UObject* op, char const* how) {
    std::string cls = kismet::ClassShortName(op);
    if (g_o.undecided.insert(cls).second)
        Log("lockstep: WARNING timed step class %s has no decision for a forced end: %s (%s, pass %u of world %u)", cls.c_str(), how,
            kismet::PathOf(op).c_str(), g_o.nextPass, g_o.kismetWorld);
}

void DelayStarted(UObject* op) {
    if (!g_inPass) return;
    g_delays[op] = {op, g_o.lastTime};
}

void DelayBeforeUpdate(UObject* op, bool* restarts) {
    *restarts = false;
    if (!g_inPass) return;
    auto* d = static_cast<USeqAct_Delay*>(op);
    *restarts = d->InputLinks.Count() > 0 && d->InputLinks.GetData()[0].bHasImpulse && d->bStartWillRestart;
    auto it = g_delays.find(op);
    if (it == g_delays.end() || !it->second.self.Is(op)) return;
    APlayerController* pc = LocalPlayerController();
    float ours = pc && pc->WorldInfo ? pc->WorldInfo->TimeSeconds : 0;
    d->LastUpdateTime = Bits(g_o.lastTime) == Bits(it->second.hostStart) ? ours : -1.0f;
}

void DelayAfterUpdate(UObject* op, bool restarts) {
    if (g_inPass && restarts) g_delays[op] = {op, g_o.lastTime};
}

void NoteEnd(UObject* op, EndKind kind, R::OutputBits const& ours, R::OutputBits const& hosts) {
    (kind == EndKind::Held ? g_o.held : kind == EndKind::Forced ? g_o.forced : g_o.native) += 1;
    std::string cls = kismet::ClassShortName(op) + (kind == EndKind::Native ? "" : kind == EndKind::Held ? "/held" : "/forced");
    if (g_o.endsLogged[cls]++ >= kLogged) return;
    Log("lockstep: timed step %s ended at the host's pass %u: %s (ours %s, the host's %s)", kismet::PathOf(op).c_str(), g_o.nextPass,
        kind == EndKind::Held ? "held, released" : kind == EndKind::Forced ? "forced" : "native", R::HexOf(ours).c_str(), R::HexOf(hosts).c_str());
}

bool TestFlipsOwn(UObject* op) {
    if (!g_inPass || !g_o.flipOwnArmed) return false;
    std::string path = kismet::PathOf(op);
    if (!g_o.flipOwnOp.empty() && path != g_o.flipOwnOp) return false;
    g_o.flipOwnArmed = false;
    Log("lockstep: test: %s asked here in pass %u of world %u: its own outputs flipped before the host's answer", path.c_str(), g_o.nextPass,
        g_o.kismetWorld);
    return true;
}

bool GapEventAnswer(UObject* variable) {
    return GapEventAnswerHere(variable);
}

int TakeConvTest(uint32_t key, uint32_t* value) {
    if (!g_convQueue.open) return 0;
    if (g_convQueue.next >= g_convQueue.tests.size() || g_convQueue.tests[g_convQueue.next]->siteRva != key) {
        Divergence("a conversation test the host's call didn't make there", "key 0x" + Hex(key) + " at its " + std::to_string(g_convQueue.next) +
                                                                              (g_convQueue.next < g_convQueue.tests.size() ? "th, the host's 0x" + Hex(g_convQueue.tests[g_convQueue.next]->siteRva) : "th, past the host's"));
        return 2;
    }
    *value = g_convQueue.tests[g_convQueue.next++]->value;
    return 1;
}

bool TestSpoils(UObject* op) {
    if (!g_inPass || !g_o.spoilArmed) return false;
    std::string path = kismet::PathOf(op);
    if (!g_o.spoilOp.empty() && path != g_o.spoilOp) return false;
    bool bound = false;
    for (unsigned l = 0; l < static_cast<USequenceOp*>(op)->VariableLinks.Count() && !bound; ++l) {
        auto const& link = static_cast<USequenceOp*>(op)->VariableLinks.GetData()[l];
        char const* name = link.PropertyName.GetName();
        bound = name && link.LinkedVariables.Count() && std::string_view(name) != "None" && FindProperty(op, name);
    }
    if (!bound) return false;
    g_o.spoilArmed = false;
    return true;
}

bool TestFlipsEnd(UObject* op) {
    if (!g_inPass || !g_o.flipArmed || !static_cast<USequenceOp*>(op)->OutputLinks.Count()) return false;
    std::string path = kismet::PathOf(op);
    if (!g_o.flipOp.empty() && path != g_o.flipOp) return false;
    g_o.flipArmed = false;
    Log("lockstep: test: %s ends here in pass %u of world %u with its outputs flipped, not the host's", path.c_str(), g_o.nextPass, g_o.kismetWorld);
    return true;
}

namespace {

void TestCommand(std::string const& arg) {
    std::istringstream in(arg);
    std::string what, name;
    in >> what >> name;
    if (what == "off") {
        bool any = g_o.flipArmed || g_o.flipOwnArmed || g_o.spoilArmed || g_o.fireEvent.Kept() || !g_o.heldHidden.empty() || g_o.dropId || g_o.refuseStart || g_o.dropEnd ||
                   g_o.plotCallArmed || g_o.noFollowArmed;
        g_o.flipArmed = false, g_o.flipOp.clear(), g_o.flipOwnArmed = false, g_o.flipOwnOp.clear(), g_o.spoilArmed = false, g_o.spoilOp.clear(), g_o.fireEvent = nullptr, g_o.heldHidden.clear(),
        g_o.holdSeen.clear(), g_o.dropId = 0;
        g_o.refuseStart = g_o.dropEnd = g_o.plotCallArmed = g_o.noFollowArmed = false;
        return Log("lockstep: test: %s", any ? "nothing armed or held any more" : "nothing was armed or held");
    }
    if (!g_o.driven) return Log("lockstep: test: our world isn't driven: nothing armed");
    if (what == "flip") {
        g_o.flipArmed = true, g_o.flipOp = name;
        return Log("lockstep: test: %s%s ends with its outputs flipped", name.empty() ? "the next step to end in a replayed pass" : "", name.c_str());
    }
    if (what == "flipown") {
        g_o.flipOwnArmed = true, g_o.flipOwnOp = name;
        return Log("lockstep: test: %s%s answers with its own outputs flipped before the host's answer", name.empty() ? "the next step that asks the world" : "",
                   name.c_str());
    }
    if (what == "spoil") {
        g_o.spoilArmed = true, g_o.spoilOp = name;
        return Log("lockstep: test: %s%s's bound results spoiled before the publish", name.empty() ? "the next step that asks the world with one" : "", name.c_str());
    }
    if (what == "fire" && !name.empty()) {
        UObject* event = EngineFindObject(name);
        if (!event || !event->IsA(USequenceEvent::StaticClass())) return Log("lockstep: test: no event %s here", name.c_str());
        g_o.fireEvent = event;
        return Log("lockstep: test: event %s fires here in the next replayed pass", name.c_str());
    }
    if (what == "hide" && !name.empty()) {
        ULevelStreaming* streaming = nullptr;
        LevelOfPackage(name, &streaming);
        if (!streaming) return Log("lockstep: test: no streaming level %s here", name.c_str());
        if (std::find(g_o.heldHidden.begin(), g_o.heldHidden.end(), name) == g_o.heldHidden.end()) g_o.heldHidden.push_back(name);
        return Log("lockstep: test: level %s held hidden here for good (this world)", name.c_str());
    }
    if (what == "drop" && !name.empty()) {
        g_o.dropId = static_cast<uint32_t>(strtoul(name.c_str(), nullptr, 10));
        return Log("lockstep: test: the host's id %u is destroyed here at the next frame start", g_o.dropId);
    }
    if (what == "nostart") {
        g_o.refuseStart = true;
        return Log("lockstep: test: our next conversation start in a replayed pass is refused here");
    }
    if (what == "noend") {
        g_o.dropEnd = true;
        return Log("lockstep: test: the host's next conversation end isn't performed here");
    }
    if (what == "plotcall") {
        g_o.plotCallArmed = true;
        return Log("lockstep: test: our next plot write in a performed conversation call has another value");
    }
    if (what == "nofollow") {
        g_o.noFollowArmed = true;
        return Log("lockstep: test: our follow of the host's next travel outside its passes arms its hold without our MoveToArea");
    }
    Log("usage: lockstep test flip [op] | flipown [op] | spoil [op] | fire <event> | hide <level> | drop <id> | nostart | noend | plotcall | nofollow | off");
}

}

bool TestRefusesStart(UObject* conversation) {
    if (!g_inPass || !std::exchange(g_o.refuseStart, false)) return false;
    Log("lockstep: test: our start of %s refused in pass %u of world %u, not the host's", kismet::PathOf(conversation).c_str(), g_o.nextPass, g_o.kismetWorld);
    return true;
}

bool TestDropsEnd(uint32_t gap) {
    if (!std::exchange(g_o.dropEnd, false)) return false;
    g_o.endDropped = true;
    Log("lockstep: test: the host's conversation end at gap %u of world %u not performed here", gap, g_o.kismetWorld);
    return true;
}

void NotePositionedCheck() {
    if (g_o.heldPawn.Kept() && !g_o.hostTriggerNamed && g_o.releaseDue.empty())
        g_o.releaseDue = "the world's first check, and the host's gaps name no trigger";
    if (g_o.prefetched.empty() || g_o.prefetchWarned) return;
    g_o.prefetchWarned = true;
    Log("lockstep: WARNING the world's first check at pass %u, the host's gaps name no trigger yet: %zu levels stay prefetched", g_o.nextPass, g_o.prefetched.size());
}

bool PrefetchActive() {
    return g_prefetch && g_o.driven && !net::ClientAtStartPoint();
}

void NotePrefetched(std::string const& package) {
    g_o.prefetched.insert(package);
}

UObject* KismetObject(uint64_t hash) {
    UObject* o = nullptr;
    return ResolveObjectHash(hash, &o) == Res::Ok ? o : nullptr;
}

void Command(std::string const& arg) {
    if (arg.rfind("test", 0) == 0 && (arg.size() == 4 || arg[4] == ' ')) return TestCommand(arg.size() > 5 ? arg.substr(5) : std::string());
    if (arg == "prefetch on" || arg == "prefetch off")
        return g_prefetch = arg == "prefetch on", Log("lockstep: the prefetch %s", g_prefetch ? "on" : "off");
    if (arg.empty() || arg == "status") {
        if (!g_o.driven) return Log("lockstep: our world isn't driven (%zu host streams here)", g_streams.size());
        Stream* s = Paired();
        Log("lockstep: world %u, resync %u, %s; next pass %u, %zu records waiting%s", g_o.kismetWorld, g_o.resync,
            s ? ("the host's Kismet world " + std::to_string(s->number)).c_str() : "not paired", g_o.nextPass, s ? s->records.size() : size_t{0},
            g_o.stalled ? (", stalled: " + g_o.stallWhy).c_str() : "");
        return LogLine("now");
    }
    Log("usage: lockstep [status] | test flip|fire|hide|drop|nostart|noend|nofollow|off");
}

}
