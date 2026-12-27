// Copyright © 2026 Konstantin Köppe and Dominik König (Mellow Fellows) and contributors (see CONTRIBUTORS)
// SPDX-License-Identifier: LicenseRef-MellowFellows-Noncommercial-1.0
// See LICENSE.md.
#include "physobj.hpp"

#include <windows.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <unordered_map>
#include <vector>

#include "common/engine.hpp"
#include "core/base/log.hpp"
#include "core/base/objref.hpp"
#include "common/protocol.hpp"
#include "core/base/reflect.hpp"
#include "core/base/counters.hpp"
#include "core/lockstep/kismet.hpp"
#include "mako.hpp"
#include "net.hpp"

using namespace mecoop;

namespace physobj {

namespace {

constexpr uintptr_t kGetRbRva = 0x629750, kApplyRbRva = 0x6268e0;
using GetRbFn = uint32_t (*)(AActor* actor, FRigidBodyState* out);
using ApplyRbFn = void (*)(AActor* actor, FRigidBodyState const* state, float* angErrorAccumulator, FVector* outDelta);
constexpr uint8_t kRigidBody = 10, kNewData = 1, kAsleep = 2;

constexpr float kRestUnits = 1.f, kRestDegrees = 1.f;
constexpr float kFlightUnits = 4.f, kFlightDegrees = 3.f;
constexpr double kRestMs = 1000;
constexpr float kPlaceUnits = 2.f, kPlaceDegrees = 2.f;
constexpr unsigned kStuckRuns = 90;
constexpr unsigned kSimulateTries = 3;
constexpr float kCarMargin = 100.f, kCarSeconds = 0.35f, kCarParkedSpeed = 30.f;

struct Object {
    ObjRef<AActor> actor;
    void const* level = nullptr;
    bool told = false, toldStill = false, flying = false;
    bool out = false;
    bool hadBody = false;
    FRigidBodyState toldState{}, anchor{}, lastState{};
    double anchorMs = 0;
    bool haveHome = false, held = false, stuckLogged = false;
    FRigidBodyState home{};
    unsigned run = 0, tries = 0;
    double triedMs = 0, putMs = 0;
};

enum class Kind : uint8_t { None, Flight, Rest, Still };

struct Row {
    Kind kind = Kind::None;
    uint32_t stamp = 0;
    bool fresh = false;
    proto::PhysicsBody body;
};

struct Stats {
    unsigned polls = 0, flightPackets = 0, flightBodies = 0, rests = 0, stills = 0, gone = 0, mostFlying = 0;
    unsigned gotFlights = 0, gotRests = 0, late = 0, flightsApplied = 0, restsApplied = 0, held = 0, simulated = 0;
    double worstMs = 0;
    float worstUnits = 0;
};

std::unordered_map<uint32_t, Object> g_objects;
std::vector<uint32_t> g_gone;
bool g_anyTold = false;
size_t g_flightFrom = 0;
std::unordered_map<uint32_t, Row> g_rows;
uint8_t g_rowsWorld = 0xFF;
double g_nextMs = 0;
bool g_testOff = false;
Stats g_stats;

struct {
    bool on = false;
    FVector at{};
    float radius = 0, speed = 0;
} g_car;

double NowMs() {
    static LARGE_INTEGER const f = [] {
        LARGE_INTEGER v;
        QueryPerformanceFrequency(&v);
        return v;
    }();
    LARGE_INTEGER c;
    QueryPerformanceCounter(&c);
    return static_cast<double>(c.QuadPart) * 1000.0 / static_cast<double>(f.QuadPart);
}

uintptr_t Base() {
    static uintptr_t const base = reinterpret_cast<uintptr_t>(GetModuleHandleW(nullptr));
    return base;
}

std::string PathOf(AActor* a) { return kismet::PathOf(a); }

bool ReadBody(AActor* a, FRigidBodyState* out) {
    return a->Physics == kRigidBody && a->CollisionComponent && reinterpret_cast<GetRbFn>(Base() + kGetRbRva)(a, out) != 0;
}

float Distance(FVector const& a, FVector const& b) {
    float const x = a.X - b.X, y = a.Y - b.Y, z = a.Z - b.Z;
    return std::sqrt(x * x + y * y + z * z);
}

float Length(FVector const& v) { return Distance(v, {0, 0, 0}); }

float TurnDegrees(FQuat const& a, FQuat const& b) {
    float const dot = std::fabs(a.X * b.X + a.Y * b.Y + a.Z * b.Z + a.W * b.W);
    return 2.f * std::acos(std::min(1.f, dot)) * 57.29578f;
}

bool Apart(FRigidBodyState const& a, FRigidBodyState const& b, float units, float degrees) {
    return Distance(a.Position, b.Position) > units || TurnDegrees(a.Quaternion, b.Quaternion) > degrees;
}

proto::PhysicsBody ToWire(uint32_t key, FRigidBodyState const& s) {
    proto::PhysicsBody b;
    b.key = key;
    b.position[0] = s.Position.X, b.position[1] = s.Position.Y, b.position[2] = s.Position.Z;
    b.quaternion[0] = s.Quaternion.X, b.quaternion[1] = s.Quaternion.Y, b.quaternion[2] = s.Quaternion.Z, b.quaternion[3] = s.Quaternion.W;
    b.linVel[0] = s.LinVel.X, b.linVel[1] = s.LinVel.Y, b.linVel[2] = s.LinVel.Z;
    b.angVel[0] = s.AngVel.X, b.angVel[1] = s.AngVel.Y, b.angVel[2] = s.AngVel.Z;
    b.flags = s.bNewData;
    return b;
}

FRigidBodyState FromWire(proto::PhysicsBody const& b) {
    FRigidBodyState s{};
    s.Position = {b.position[0], b.position[1], b.position[2]};
    s.Quaternion.X = b.quaternion[0], s.Quaternion.Y = b.quaternion[1], s.Quaternion.Z = b.quaternion[2], s.Quaternion.W = b.quaternion[3];
    s.LinVel = {b.linVel[0], b.linVel[1], b.linVel[2]};
    s.AngVel = {b.angVel[0], b.angVel[1], b.angVel[2]};
    s.bNewData = b.flags;
    return s;
}

bool Movable(AActor* a) {
    if (!a || a->bDeleteMe || a->bStatic || !kismet::IsLoadedActor(a)) return false;
    if (a->IsA(AKActor::StaticClass())) return true;
    if (!a->IsA(ABioArtPlaceable::StaticClass()) || a->IsA(ABioDoor::StaticClass())) return false;
    UObject* const mesh = static_cast<ABioArtPlaceable*>(a)->PlaceableMesh;
    if (!mesh || !mesh->IsA(UStaticMeshComponent::StaticClass())) return false;
    return !a->Base || !a->Base->IsA(AInterpActor::StaticClass());
}

bool OutOfWorld(FRigidBodyState& s, float killZ) {
    constexpr float kEdge = 200000.f;
    float const low = std::max(-kEdge, killZ + 5000.f);
    FVector const at = s.Position;
    s.Position = {std::clamp(at.X, -kEdge, kEdge), std::clamp(at.Y, -kEdge, kEdge), std::clamp(at.Z, low, kEdge)};
    return Distance(at, s.Position) > 0;
}

void ForgetTold() {
    for (auto& [key, o] : g_objects) o.told = o.toldStill = o.flying = false, o.anchorMs = 0;
    g_gone.clear();
    g_anyTold = false;
}

void HostPoll() {
    if (!net::PartnerTakesPhysics()) {
        if (g_anyTold || !g_gone.empty()) ForgetTold();
        return;
    }
    double const now = NowMs();
    uint32_t stamp = 0;
    if (now < g_nextMs || !net::DriveClockMs(&stamp)) return;
    g_nextMs = now + net::kSnapshotIntervalMs;
    ++g_stats.polls;
    proto::PhysicsRest rest;
    std::vector<proto::PhysicsBody> flying;
    std::vector<Object*> told;
    auto send = [&] {
        rest.hostTimeMs = stamp;
        if (net::SendPhysics(rest)) {
            g_stats.rests += rest.bodies.size(), g_stats.stills += rest.still.size(), g_stats.gone += rest.gone.size();
        } else {
            counters::Add("physobj: host: places at rest not sent");
            for (Object* o : told) o->told = o->toldStill = false;
        }
        rest = {}, told.clear();
    };
    AWorldInfo* const world = LocalPlayerController() ? LocalPlayerController()->WorldInfo : nullptr;
    float const killZ = world ? world->KillZ : -262143.f;
    for (uint32_t key : g_gone) {
        rest.gone.push_back(key);
        if (rest.gone.size() == proto::kObjectsPerRest) send();
    }
    g_gone.clear();
    for (auto& [key, o] : g_objects) {
        AActor* const a = o.actor.Get();
        if (!a || IsPendingKill(a)) continue;
        FRigidBodyState s{};
        if (!ReadBody(a, &s)) {
            o.anchorMs = 0;
            if (!o.hadBody) {
                if (o.toldStill) continue;
                o.toldStill = g_anyTold = true;
                rest.still.push_back(key), told.push_back(&o);
                if (rest.still.size() == proto::kObjectsPerRest) send();
                continue;
            }
            if (o.told && !o.flying && !Apart(o.lastState, o.toldState, kRestUnits, kRestDegrees)) continue;
            o.flying = false, o.told = g_anyTold = true, o.toldState = o.lastState;
            rest.bodies.push_back(ToWire(key, o.lastState)), told.push_back(&o);
            if (rest.bodies.size() == proto::kObjectsPerRest) send();
            continue;
        }
        o.toldStill = false, o.hadBody = true;
        if (OutOfWorld(s, killZ)) {
            o.lastState = s, o.anchorMs = 0, o.flying = false;
            if (o.out && o.told) continue;
            o.out = o.told = g_anyTold = true, o.toldState = s;
            s.LinVel = s.AngVel = {0, 0, 0}, s.bNewData |= kAsleep;
            counters::Add("physobj: host: an object fell out of the world");
            rest.bodies.push_back(ToWire(key, s)), told.push_back(&o);
            if (rest.bodies.size() == proto::kObjectsPerRest) send();
            continue;
        }
        o.out = false, o.lastState = s;
        if (o.anchorMs == 0 || Apart(s, o.anchor, kRestUnits, kRestDegrees)) o.anchor = s, o.anchorMs = now;
        bool const resting = (s.bNewData & kAsleep) || now - o.anchorMs >= kRestMs;
        if (resting) {
            o.flying = false;
            if (o.told && !Apart(s, o.toldState, kRestUnits, kRestDegrees)) continue;
            o.told = g_anyTold = true, o.toldState = s;
            rest.bodies.push_back(ToWire(key, s)), told.push_back(&o);
            if (rest.bodies.size() == proto::kObjectsPerRest) send();
            continue;
        }
        if (!o.flying && o.told && Apart(s, o.toldState, kFlightUnits, kFlightDegrees)) {
            o.flying = true, o.told = false;
            counters::Add("physobj: host: an object set in motion");
        }
        if (o.flying) flying.push_back(ToWire(key, s));
    }
    if (!rest.bodies.empty() || !rest.still.empty() || !rest.gone.empty()) send();
    g_stats.mostFlying = std::max(g_stats.mostFlying, static_cast<unsigned>(flying.size()));
    if (!flying.empty()) {
        proto::PhysicsFlight m;
        m.hostTimeMs = stamp;
        size_t const n = std::min<size_t>(flying.size(), proto::kBodiesPerFlightPacket);
        if (n == flying.size()) g_flightFrom = 0;
        for (size_t i = 0; i < n; ++i) m.bodies.push_back(flying[(g_flightFrom + i) % flying.size()]);
        g_flightFrom = (g_flightFrom + n) % flying.size();
        if (net::SendPhysics(m)) ++g_stats.flightPackets, g_stats.flightBodies += n;
    }
    g_stats.worstMs = std::max(g_stats.worstMs, NowMs() - now);
}

void RowsOf(uint8_t world) {
    if (g_rowsWorld == world) return;
    g_rows.clear(), g_rowsWorld = world;
}

bool Newer(uint32_t stamp, Row const& r, bool orEqual) {
    int32_t const d = static_cast<int32_t>(stamp - r.stamp);
    return r.stamp == 0 || d > 0 || (orEqual && d == 0);
}

void SetRow(uint32_t key, Kind kind, uint32_t stamp, proto::PhysicsBody const* body, bool orEqual) {
    Row& r = g_rows[key];
    if (!Newer(stamp, r, orEqual)) return void(++g_stats.late);
    r.kind = kind, r.stamp = stamp, r.fresh = kind == Kind::Flight;
    if (body) r.body = *body;
}

void ReadCar() {
    g_car.on = false;
    if (mako::OurRole() != mako::Role::Driver) return;
    APawn* const car = mako::OurCar();
    if (!car) return;
    g_car.on = true, g_car.at = car->Location, g_car.speed = Length(car->Velocity);
    g_car.radius = car->CollisionComponent ? car->CollisionComponent->Bounds.SphereRadius : 500.f;
}

bool HeldByCar(AActor* a, FRigidBodyState const& ours, FRigidBodyState const& target, bool flight) {
    if (!g_car.on) return false;
    float const radii = g_car.radius + (a->CollisionComponent ? a->CollisionComponent->Bounds.SphereRadius : 0.f);
    if (!flight && g_car.speed < kCarParkedSpeed && Length(ours.LinVel) < kCarParkedSpeed * 10)
        return Distance(g_car.at, target.Position) < radii;
    float const reach = radii + kCarMargin + kCarSeconds * g_car.speed;
    return Distance(g_car.at, target.Position) < reach || Distance(g_car.at, ours.Position) < reach;
}

bool HeldByPawn(AActor* a, FRigidBodyState const& ours, FRigidBodyState const& target) {
    APlayerController* const pc = LocalPlayerController();
    APawn* const pawn = pc ? pc->Pawn : nullptr;
    if (!pawn || mako::OurRole() != mako::Role::None || !pawn->CollisionComponent || !a->CollisionComponent) return false;
    FBoxSphereBounds const& p = pawn->CollisionComponent->Bounds;
    FBoxSphereBounds const& o = a->CollisionComponent->Bounds;
    auto in = [](float from, float by, float centre, float extents) { return std::fabs(from + by - centre) < extents; };
    return in(o.Origin.X, target.Position.X - ours.Position.X, p.Origin.X, o.BoxExtent.X + p.BoxExtent.X) &&
           in(o.Origin.Y, target.Position.Y - ours.Position.Y, p.Origin.Y, o.BoxExtent.Y + p.BoxExtent.Y) &&
           in(o.Origin.Z, target.Position.Z - ours.Position.Z, p.Origin.Z, o.BoxExtent.Z + p.BoxExtent.Z);
}

void Apply(AActor* a, FRigidBodyState state, uint8_t flags) {
    state.bNewData = static_cast<uint8_t>(flags | kNewData);
    float unused = 0;
    FVector delta{0, 0, 0};
    reinterpret_cast<ApplyRbFn>(Base() + kApplyRbRva)(a, &state, &unused, &delta);
    if (flags & kAsleep) {
        UPrimitiveComponent_execPutRigidBodyToSleep_Parms sleep;
        sleep.BoneName = SFXName("None", 0);
        CallFunction(a->CollisionComponent, L"PutRigidBodyToSleep", &sleep, true);
    }
}

void SimulateHere(AActor* a, Object& o, double now) {
    if (o.tries >= kSimulateTries || now - o.triedMs < 1000) return;
    ++o.tries, o.triedMs = now, ++g_stats.simulated;
    if (a->IsA(ABioArtPlaceable::StaticClass())) {
        ABioArtPlaceable_execInitRagdoll_Parms parms;
        CallFunction(a, L"InitRagdoll", &parms, true);
    }
    if (a->Physics == kRigidBody) return Log("physobj: %s: its body started here, as the host's has one", PathOf(a).c_str());
    if (o.tries == kSimulateTries) {
        counters::Add("physobj: WARNING an object without a body here, with one on the host");
        Log("physobj: WARNING %s: no body here (physics %u), one on the host: its place isn't the host's", PathOf(a).c_str(), static_cast<unsigned>(a->Physics));
    }
}

void ClientFrame() {
    if (!net::ClientInSession()) {
        if (!g_rows.empty()) g_rows.clear();
        g_rowsWorld = 0xFF;
        return;
    }
    if (!net::InHostsWorld() || !net::WorldHereFor(g_rowsWorld)) return;
    double const now = NowMs();
    bool const due = now >= g_nextMs;
    if (due) {
        g_nextMs = now + net::kSnapshotIntervalMs;
        ++g_stats.polls;
        for (auto& [key, o] : g_objects) {
            if (o.haveHome) continue;
            AActor* const a = o.actor.Get();
            if (a && ReadBody(a, &o.home)) o.haveHome = true;
        }
    }
    ReadCar();
    for (auto& [key, r] : g_rows) {
        if (r.kind == Kind::None || (r.kind == Kind::Flight ? !r.fresh : !due)) continue;
        auto const it = g_objects.find(key);
        if (it == g_objects.end()) continue;
        Object& o = it->second;
        AActor* const a = o.actor.Get();
        if (!a || IsPendingKill(a) || g_testOff) continue;
        bool const flight = r.kind == Kind::Flight;
        r.fresh = false;
        FRigidBodyState ours{};
        if (!ReadBody(a, &ours)) {
            if (r.kind != Kind::Still && !o.haveHome) SimulateHere(a, o, now);
            continue;
        }
        o.tries = 0;
        if (r.kind == Kind::Still && !o.haveHome) continue;
        FRigidBodyState target = r.kind == Kind::Still ? o.home : FromWire(r.body);
        if (!flight) {
            target.LinVel = target.AngVel = {0, 0, 0};
            if (!Apart(ours, target, kPlaceUnits, kPlaceDegrees)) {
                if (now - o.putMs > 1000) o.run = 0, o.stuckLogged = false;
                o.held = false;
                continue;
            }
        }
        bool const byPawn = HeldByPawn(a, ours, target);
        if (byPawn && !o.held) counters::Add("physobj: an object's place held: our pawn is in it");
        o.held = byPawn || HeldByCar(a, ours, target, flight);
        if (o.held) {
            o.run = 0, ++g_stats.held;
            continue;
        }
        g_stats.worstUnits = std::max(g_stats.worstUnits, Distance(ours.Position, target.Position));
        Apply(a, target, flight ? r.body.flags : kAsleep);
        if (flight) {
            ++g_stats.flightsApplied;
            continue;
        }
        ++g_stats.restsApplied, o.putMs = now;
        if (++o.run == 1) counters::Add("physobj: an object put where the host's rests");
        if (o.run >= kStuckRuns && !o.stuckLogged) {
            o.stuckLogged = true;
            counters::Add("physobj: WARNING an object doesn't stay where the host's rests");
            Log("physobj: WARNING %s doesn't stay where the host's rests: at (%.1f, %.1f, %.1f) here, (%.1f, %.1f, %.1f) there", PathOf(a).c_str(),
                ours.Position.X, ours.Position.Y, ours.Position.Z, target.Position.X, target.Position.Y, target.Position.Z);
        }
    }
    g_stats.worstMs = std::max(g_stats.worstMs, NowMs() - now);
}

char const* Name(Kind k) {
    switch (k) {
    case Kind::Flight: return "in motion";
    case Kind::Rest: return "at rest";
    case Kind::Still: return "without a body";
    case Kind::None: break;
    }
    return "unknown";
}

void List(std::string const& arg) {
    float radius = 0;
    std::string text;
    if (sscanf(arg.c_str(), "near %f", &radius) != 1) text = arg;
    APlayerController* pc = LocalPlayerController();
    APawn* const pawn = pc ? pc->Pawn : nullptr;
    if (radius > 0 && !pawn) return Log("physobj: no pawn of our player's to look around");
    unsigned shown = 0;
    for (auto& [key, o] : g_objects) {
        AActor* const a = o.actor.Get();
        if (!a) continue;
        std::string const path = PathOf(a);
        if (!text.empty() && path.find(text) == std::string::npos) continue;
        FRigidBodyState s{};
        bool const body = ReadBody(a, &s);
        if (!body) s.Position = a->Location;
        if (radius > 0 && Distance(pawn->Location, s.Position) > radius) continue;
        char host[160] = "nothing";
        if (net::ClientInSession()) {
            auto const it = g_rows.find(key);
            if (it != g_rows.end()) {
                Row const& r = it->second;
                FRigidBodyState const t = r.kind == Kind::Still ? o.home : FromWire(r.body);
                snprintf(host, sizeof host, "%s at (%.1f, %.1f, %.1f), off %.1f units %.1f degrees, held %u", Name(r.kind), t.Position.X, t.Position.Y,
                         t.Position.Z, Distance(s.Position, t.Position), body ? TurnDegrees(s.Quaternion, t.Quaternion) : 0.f, o.held ? 1u : 0u);
            }
        } else if (o.told || o.toldStill || o.flying) {
            snprintf(host, sizeof host, "%s", o.flying ? "in motion" : o.told ? "at rest" : "without a body");
        }
        Log("physobj: object %s key %08x: body %u asleep %u at (%.1f, %.1f, %.1f) speed %.1f; host: %s", path.c_str(), key, body ? 1u : 0u,
            (s.bNewData & kAsleep) ? 1u : 0u, s.Position.X, s.Position.Y, s.Position.Z, Length(s.LinVel) / 10, host);
        ++shown;
    }
    Log("physobj: %u of %zu objects listed", shown, g_objects.size());
}

}

void NewWorld() {
    g_objects.clear(), g_gone.clear();
    g_anyTold = false;
}

void AddLevel(UObject* level, ULevelStreaming* streaming) {
    if (!level || !level->IsA(ULevel::StaticClass())) return;
    double const start = NowMs();
    auto const& actors = static_cast<ULevel*>(level)->Actors;
    unsigned named = 0;
    for (unsigned i = 0; i < actors.Count(); ++i) {
        AActor* const a = actors.GetData()[i];
        if (!Movable(a)) continue;
        uint32_t const key = net::LevelActorKey(a);
        auto const [it, added] = g_objects.try_emplace(key);
        if (key == 0 || (!added && !it->second.actor.Is(a) && it->second.actor.Get())) {
            counters::Add("physobj: WARNING an object's key is taken");
            Log("physobj: WARNING the key %08x of %s is taken or empty: its place isn't synced", key, PathOf(a).c_str());
            if (added) g_objects.erase(it);
            continue;
        }
        it->second = Object{};
        it->second.actor = a, it->second.level = streaming;
        ++named;
    }
    if (named) Log("physobj: %s: %u objects named in %.2f ms (%zu in all)", kismet::PathOf(level).c_str(), named, NowMs() - start, g_objects.size());
}

void RemoveLevel(void const* streaming) {
    for (auto it = g_objects.begin(); it != g_objects.end();) {
        if (it->second.level != streaming) {
            ++it;
            continue;
        }
        if (it->second.told || it->second.toldStill || it->second.flying) g_gone.push_back(it->first);
        it = g_objects.erase(it);
    }
}

void OnFlight(proto::PhysicsFlight const& m, uint8_t world) {
    g_stats.gotFlights += m.bodies.size();
    if (world != g_rowsWorld) return void(g_stats.late += m.bodies.size());
    for (proto::PhysicsBody const& b : m.bodies) SetRow(b.key, Kind::Flight, m.hostTimeMs, &b, false);
}

void OnRest(proto::PhysicsRest const& m, uint8_t world) {
    RowsOf(world);
    g_stats.gotRests += m.bodies.size() + m.still.size();
    for (uint32_t key : m.gone) SetRow(key, Kind::None, m.hostTimeMs, nullptr, true);
    for (uint32_t key : m.still) SetRow(key, Kind::Still, m.hostTimeMs, nullptr, true);
    for (proto::PhysicsBody const& b : m.bodies) SetRow(b.key, Kind::Rest, m.hostTimeMs, &b, true);
}

void FrameStart() {
    HostPoll();
    ClientFrame();
}

void Command(std::string const& arg) {
    if (arg.rfind("list", 0) == 0) return List(arg.size() > 5 ? arg.substr(5) : std::string());
    if (arg == "test off" || arg == "test on") {
        g_testOff = arg == "test off";
        return Log("physobj: test: the host's places %s", g_testOff ? "not applied here (the red half)" : "applied as usual");
    }
    if (arg == "stats reset") g_stats = {};
    if (arg.rfind("stats", 0) == 0)
        return Log("physobj: stats: %zu objects, %zu of the host's; %u reads, the longest %.2f ms; sent %u rests, %u without a body, %u gone, %u flight "
                   "packets with %u bodies, at most %u in motion; got %u rests, %u flights, %u late; applied %u flights, %u rests, %u held by our car or pawn, "
                   "%u bodies started, the largest correction %.0f units",
                   g_objects.size(), g_rows.size(), g_stats.polls, g_stats.worstMs, g_stats.rests, g_stats.stills, g_stats.gone, g_stats.flightPackets,
                   g_stats.flightBodies, g_stats.mostFlying, g_stats.gotRests, g_stats.gotFlights, g_stats.late, g_stats.flightsApplied,
                   g_stats.restsApplied, g_stats.held, g_stats.simulated, g_stats.worstUnits);
    Log("usage: physobj list [near <units>|<text>] | stats [reset] | test off|on");
}

}
