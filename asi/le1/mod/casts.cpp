// Copyright © 2026 Konstantin Köppe and Dominik König (Mellow Fellows) and contributors (see CONTRIBUTORS)
// SPDX-License-Identifier: LicenseRef-MellowFellows-Noncommercial-1.0
// See LICENSE.md.
#include "casts.hpp"

#include <windows.h>

#include <algorithm>
#include <cfloat>
#include <cstdarg>
#include <cstdio>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <deque>
#include <map>
#include <sstream>
#include <string>
#include <utility>
#include <variant>
#include <vector>

#include "LESDK/Headers.hpp"
#include "animbranch.hpp"
#include "common/construct.hpp"
#include "common/engine.hpp"
#include "core/base/loader_guard.hpp"
#include "core/base/log.hpp"
#include "core/base/makename.hpp"
#include "core/base/objref.hpp"
#include "core/base/reflect.hpp"
#include "core/base/wire.hpp"
#include "core/base/counters.hpp"
#include "statuses.hpp"
#include "grenades.hpp"
#include "core/lockstep/kismet.hpp"
#include "core/lockstep/lockstep.hpp"
#include "medigel.hpp"
#include "notice.hpp"
#include "net.hpp"
#include "core/lockstep/recorder.hpp"
#include "core/base/wrap.hpp"

using namespace mecoop;

namespace casts {
namespace {

constexpr uintptr_t kActivePowerVtable = 0x12d7f58;
constexpr uintptr_t kPowerVtable = 0x125b770;
constexpr uintptr_t kActiveGrenadeVtable = 0x12d7940;

constexpr uint8_t kRelease = 2, kFinished = 4;

using SlotFn = uintptr_t (*)(void*, uintptr_t, uintptr_t, uintptr_t);

uintptr_t EndHook(void* self, uintptr_t rdx, uintptr_t r8, uintptr_t r9);
uintptr_t CancelHook(void* self, uintptr_t rdx, uintptr_t r8, uintptr_t r9);
uintptr_t ReleaseHook(void* self, uintptr_t rdx, uintptr_t r8, uintptr_t r9);
using ImpactVfxFn = uintptr_t (*)(void*, uintptr_t, uintptr_t, uintptr_t, uintptr_t, uintptr_t);
uintptr_t ImpactVfxHook(void* self, uintptr_t actor, uintptr_t location, uintptr_t normal, uintptr_t instance, uintptr_t bone);
uintptr_t GrenadeStartHook(void* self, uintptr_t rdx, uintptr_t r8, uintptr_t r9);
uintptr_t GrenadeEndHook(void* self, uintptr_t rdx, uintptr_t r8, uintptr_t r9);
uintptr_t StasisExitHook(void* self, uintptr_t rdx, uintptr_t r8, uintptr_t r9);

struct Slot {
    char const* name;
    uintptr_t vtable;
    size_t offset;
    uintptr_t rva;
    void* hook;
    void* original = nullptr;
};
Slot g_slots[] = {
    {"BioActivePower's end (+0x2e8, 0xbc7c70)", kActivePowerVtable, 0x2e8, 0xbc7c70, reinterpret_cast<void*>(&EndHook)},
    {"BioActivePower's CancelPower (+0x310, 0xbc6720)", kActivePowerVtable, 0x310, 0xbc6720, reinterpret_cast<void*>(&CancelHook)},
    {"BioActivePower's EndReleasePhase (+0x340, 0xbc81d0)", kActivePowerVtable, 0x340, 0xbc81d0, reinterpret_cast<void*>(&ReleaseHook)},
    {"BioPower's DoImpactVFX (+0x3e0, 0xac2e40)", kPowerVtable, 0x3e0, 0xac2e40, reinterpret_cast<void*>(&ImpactVfxHook)},
    {"BioActiveGrenade's start (+0x2d8, 0xbe39d0)", kActiveGrenadeVtable, 0x2d8, 0xbe39d0, reinterpret_cast<void*>(&GrenadeStartHook)},
    {"BioActiveGrenade's end (+0x2e8, 0xbc7b60)", kActiveGrenadeVtable, 0x2e8, 0xbc7b60, reinterpret_cast<void*>(&GrenadeEndHook)},
    {"BioActorBehavior's ExitCombatStasis (+0x2d0, 0xbf5840)", 0x1251e50, 0x2d0, 0xbf5840, reinterpret_cast<void*>(&StasisExitHook)},
    {"BioEpicPawnBehavior's ExitCombatStasis (+0x2d0, 0xbf5840)", 0x1252420, 0x2d0, 0xbf5840, reinterpret_cast<void*>(&StasisExitHook)},
    {"BioPawnBehavior's ExitCombatStasis (+0x2d0, 0xbf5840)", 0x1252b90, 0x2d0, 0xbf5840, reinterpret_cast<void*>(&StasisExitHook)},
    {"BioVehicleBehaviorBase's ExitCombatStasis (+0x2d0, 0xbf5840)", 0x1290cf8, 0x2d0, 0xbf5840, reinterpret_cast<void*>(&StasisExitHook)},
    {"BioVehicleBehaviorWheeled's ExitCombatStasis (+0x2d0, 0xbf5840)", 0x1291588, 0x2d0, 0xbf5840, reinterpret_cast<void*>(&StasisExitHook)},
    {"BioArtPlaceableBehavior's ExitCombatStasis (+0x2d0, 0xbf5840)", 0x12e33f0, 0x2d0, 0xbf5840, reinterpret_cast<void*>(&StasisExitHook)},
    {"BioArtPlaceableShieldBehavior's ExitCombatStasis (+0x2d0, 0xbf5840)", 0x130e578, 0x2d0, 0xbf5840, reinterpret_cast<void*>(&StasisExitHook)},
};
enum { kEnd, kCancel, kReleaseSlot, kImpactVfx, kGrenadeStart, kGrenadeEnd, kStasisExit };
bool g_installed = false;

uintptr_t Base() {
    return reinterpret_cast<uintptr_t>(GetModuleHandleW(nullptr));
}

void** SlotAddress(Slot const& s) {
    return reinterpret_cast<void**>(Base() + s.vtable + s.offset);
}

bool PatchSlot(void** slot, void* value) {
    DWORD old = 0;
    if (!VirtualProtect(slot, sizeof(void*), PAGE_READWRITE, &old)) return false;
    *slot = value;
    VirtualProtect(slot, sizeof(void*), old, &old);
    return true;
}

constexpr uintptr_t kStasisTickReturns[] = {0x40b9bd, 0x40c2b0, 0x40cba0, 0x40d490, 0x40dcd1};
bool g_exitInImpact = false;
bool g_stasisEndOurs = false;
struct StasisHold {
    ObjRef<APawn> pawn;
    ULONGLONG since = 0;
};
unsigned g_stasisLines = 0;
std::map<APawn const*, StasisHold> g_stasisHolds;

enum Piece : unsigned { kHold = 1, kImpacts = 2, kProjectile = 4, kCooldown = 8, kWait = 16, kOrder = 32, kPicture = 64, kHits = 128, kTail = 256, kCover = 512,
                        kReplay = 1024, kPawnRule = 2048, kHuman = 4096 };
unsigned g_without = 0;
bool g_testSwitchHold = false;
bool Without(Piece p) {
    return (g_without & p) != 0;
}

bool g_watch = false;
unsigned g_ends = 0, g_cancels = 0, g_lines = 0;
constexpr unsigned kLines = 2000;

char const* PowerName(UBioActivePower const* a) {
    return a->m_oPower && a->m_oPower->m_nmPower.GetName() ? a->m_oPower->m_nmPower.GetName() : "?";
}

void WatchLine(char const* what, UBioActivePower* a, char const* how) {
    if (g_lines >= kLines) return;
    ++g_lines;
    unsigned const bits = *reinterpret_cast<unsigned const*>(reinterpret_cast<BYTE const*>(a) + 0x11c);
    Log("casts: %s %s (active %p) of %s: state %u, bits 0x%x (release ready %d)%s", PowerName(a), what, static_cast<void*>(a),
        a->m_oCaster ? FullName(a->m_oCaster).c_str() : "None", static_cast<unsigned>(a->m_ePowerState), bits, (bits & 0x4000) ? 1 : 0, how);
}

UClass* g_powerScript = nullptr;
UClass* g_linePowerProjectile = nullptr;
UClass* g_activePower = nullptr;
UClass* g_bioPawn = nullptr;

std::map<std::string, unsigned> g_casterLines;
constexpr unsigned kCasterLines = 30;
bool CasterLine(std::string const& caster) {
    return g_casterLines[caster]++ < kCasterLines;
}

constexpr unsigned kHeld = 64;
constexpr unsigned kHeldText = 400;
struct Held {
    char text[kHeld][kHeldText];
    unsigned long long n = 0;
};
Held* g_held = nullptr;

[[gnu::format(printf, 2, 3)]] void CasterLog(std::string const& caster, char const* fmt, ...) {
    char text[kHeldText];
    va_list args;
    va_start(args, fmt);
    vsnprintf(text, sizeof text, fmt, args);
    va_end(args);
    if (CasterLine(caster)) return Log("%s", text);
    if (!g_held) g_held = new Held{};
    std::memcpy(g_held->text[g_held->n++ % kHeld], text, sizeof text);
}

std::string NameOf(UObject const* o) {
    if (!o) return "None";
    std::string const full = FullName(o);
    size_t const dot = full.find_last_of(". ");
    return dot == std::string::npos ? full : full.substr(dot + 1);
}

UBioActivePower* ActiveOf(AActor* caster, UObject* script) {
    if (!caster || !caster->IsA(g_bioPawn)) return nullptr;
    UBioPawnBehavior* b = static_cast<ABioPawn*>(caster)->m_oBehavior;
    if (!b) return nullptr;
    auto match = [&](UBioActive* a) -> UBioActivePower* {
        if (!a || !a->IsA(g_activePower)) return nullptr;
        auto* p = static_cast<UBioActivePower*>(a);
        return p->m_oPowerScript == script ? p : nullptr;
    };
    if (UBioActivePower* p = match(b->m_oCurrentModalActive)) return p;
    for (unsigned i = 0; i < b->m_aRegisteredActive.Count(); ++i)
        if (UBioActivePower* p = match(b->m_aRegisteredActive.GetData()[i])) return p;
    return nullptr;
}

ABioLinePowerProjectile* ProjectileOf(UObject* script) {
    APlayerController* const pc = script ? LocalPlayerController() : nullptr;
    AWorldInfo* const w = pc ? pc->WorldInfo : nullptr;
    for (AProjectile* p = w ? w->ProjectileList : nullptr; p; p = p->NextProjectile)
        if (!p->bDeleteMe && p->IsA(g_linePowerProjectile) && static_cast<ABioLinePowerProjectile*>(p)->m_oPowerScript == script)
            return static_cast<ABioLinePowerProjectile*>(p);
    return nullptr;
}

void Copy3(float out[3], FVector const& v) {
    out[0] = v.X, out[1] = v.Y, out[2] = v.Z;
}
FVector Vec(float const v[3]) {
    FVector r;
    r.X = v[0], r.Y = v[1], r.Z = v[2];
    return r;
}

APawn* OurPawn();

using Edge = std::variant<proto::CastStart, proto::CastRelease, proto::CastEnd, proto::ProjectileEnd, proto::CastImpact, proto::CastHit>;

char const* EdgeName(Edge const& e) {
    static char const* const names[] = {"CastStart", "CastRelease", "CastEnd", "ProjectileEnd", "CastImpact", "CastHit"};
    return names[e.index()];
}
uint32_t EdgeKey(Edge const& e) {
    return std::visit([](auto const& m) { return m.key; }, e);
}
uint8_t EdgeWorld(Edge const& e) {
    return std::visit(
        [](auto const& m) -> uint8_t {
            if constexpr (std::is_same_v<std::decay_t<decltype(m)>, proto::CastImpact>) return m.at.kismetWorld;
            else if constexpr (std::is_same_v<std::decay_t<decltype(m)>, proto::CastHit>) return 0;
            else return m.kismetWorld;
        },
        e);
}
uint32_t EdgePass(Edge const& e) {
    return std::visit(
        [](auto const& m) -> uint32_t {
            if constexpr (std::is_same_v<std::decay_t<decltype(m)>, proto::CastImpact>) return m.at.gap ? m.at.gap - 1 : 0;
            else if constexpr (std::is_same_v<std::decay_t<decltype(m)>, proto::CastHit>) return 0;
            else return m.pass;
        },
        e);
}

struct HostCast {
    uint32_t key = 0;
    ObjRef<UBioPowerScript> script;
    ObjRef<AActor> caster;
    std::string casterName, power;
    bool released = false, ended = false;
    bool endOwed = false;
    unsigned projectilesOwed = 0;
    uint32_t impactsSent = 0;
    bool own = false;
    bool heal = false;
    uint32_t hitsSent = 0;
    bool hostEnded = false, hostProjectileFollows = false, hostProjectileEnded = false;
    uint32_t impactsOwed = 0, impactsApplied = 0;
    bool endPlaced = false;
    uint8_t endWorld = 0;
    uint32_t endPass = 0;
    bool rooted = false;
    uint32_t impactsAtEnd = 0;
    bool endInsideImpact = false;
};
std::vector<HostCast> g_host;
std::vector<Edge> g_hostOwed;
struct OwedProjectileEnd {
    uint32_t key = 0;
    float location[3] = {}, normal[3] = {};
};
std::vector<OwedProjectileEnd> g_projectileOwed;
constexpr size_t kHostCasts = 256;

HostCast* HostCastOf(UObject* script) {
    for (HostCast& h : g_host)
        if (h.script.Is(script)) return &h;
    return nullptr;
}

template <class R>
void Unroot(R& r) {
    if constexpr (requires { r.kept; }) {
        if (r.keptRooted) {
            r.keptRooted = false;
            if (UBioPowerScript* const s = r.kept.Held()) SetRooted(s, false);
        }
    }
    if (!r.rooted) return;
    r.rooted = false;
    if (UBioPowerScript* const s = r.script.Held()) SetRooted(s, false);
}

void Stamp(uint8_t& world, uint32_t& pass) {
    uint32_t w = 0, p = 0;
    bool in = false;
    if (rec::Position(&w, &p, &in)) world = static_cast<uint8_t>(w), pass = p;
}

void EndHostCast(HostCast& h, bool forgotten = false);
bool InsideImpactOf(UObject* script);

void HostStart(UBioPowerScript* script, UBioPowerScript_eventStartPhase_Parms const* p) {
    if (HostCastOf(script)) return;
    AActor* const caster = p->oCaster;
    std::string const casterName = NameOf(caster);
    if (!caster || !caster->IsA(g_bioPawn)) return counters::Add("casts host: a cast of no BioPawn not shown", casterName);
    UBioActivePower* const a = ActiveOf(caster, script);
    if (net::HostWithPartner()) {
        if (net::PartnerDrives(static_cast<APawn*>(caster))) return counters::Add("casts host: player 2's companion's cast not sent", casterName);
    } else {
        if (caster != OurPawn() || !net::PlayingOurCompanion()) return;
    }
    if (!a || !a->m_oPower) return counters::Add("casts host: a cast with no active of its script not shown", casterName);
    proto::CastStart m{};
    net::DescribeActorRef(caster, m.caster);
    if (m.caster.kind == proto::RefKind::None) {
        counters::Add("casts host: a caster player 2 can't name", casterName);
        CasterLog(casterName, "casts host: WARNING %s's %s not shown: player 2 can't name its caster", FullName(caster).c_str(), PowerName(a));
        return;
    }
    for (HostCast& h : g_host)
        if (h.endOwed && h.caster.Is(caster)) EndHostCast(h);
    if (g_host.size() >= kHostCasts) {
        counters::Add("casts host: a cast's key dropped for room");
        EndHostCast(g_host.front(), true);
        Unroot(g_host.front());
        g_host.erase(g_host.begin());
    }
    bool const own = !net::HostWithPartner();
    uint32_t const k = NewHostKey();
    m.key = own ? proto::PlayerCastKey(k, net::OwnSlot()) : k;
    m.power = PowerName(a);
    if (a->m_oTargetToAimAt) net::DescribeActorRef(a->m_oTargetToAimAt, m.target);
    Copy3(m.location, a->m_vLocationToAimAt);
    m.phase = p->ePhase;
    Stamp(m.kismetWorld, m.pass);
    HostCast h;
    h.key = m.key, h.script = script, h.caster = caster, h.casterName = casterName, h.power = m.power, h.own = own;
    h.heal = own && medigel::LookBorrows(a->m_oPower);
    g_host.push_back(std::move(h));
    if (own) {
        SetRooted(script, true), g_host.back().rooted = true;
        counters::Add("casts: our cast keyed", m.power, "key %u", m.key & proto::kCastKeyCounter);
        static unsigned lines = 0;
        if (lines++ < 200)
            Log("casts: our cast %u of %s (%s): its active's target %s (sent as kind %u id %u), its point %.0f %.0f %.0f, pass %u", m.key & proto::kCastKeyCounter,
                casterName.c_str(), m.power.c_str(), a->m_oTargetToAimAt ? NameOf(a->m_oTargetToAimAt).c_str() : "None (the location form)",
                static_cast<unsigned>(m.target.kind), m.target.id, m.location[0], m.location[1], m.location[2], m.pass);
    }
    g_hostOwed.emplace_back(std::move(m));
}

void HostRelease(UBioPowerScript* script, UBioPowerScript_eventEndPhase_Parms const* p) {
    HostCast* const h = HostCastOf(script);
    if (!h || h->released) return;
    h->released = true;
    proto::CastRelease m{};
    m.key = h->key;
    UBioActivePower* const a = ActiveOf(p->oCaster, script);
    if (a) {
        if (a->m_oTargetToAimAt) net::DescribeActorRef(a->m_oTargetToAimAt, m.target);
        Copy3(m.location, a->m_vLocationToAimAt);
    }
    Copy3(m.impact, script->m_vWorldImpactLocation);
    Copy3(m.impactNormal, script->m_vWorldImpactNormal);
    if (UBioPower* const power = a && a->m_oPower ? a->m_oPower : script->m_oPower)
        m.cooldownRemaining = power->m_fCooldownRemaining, m.cooldownTotal = power->m_fTotalCooldownTime;
    Stamp(m.kismetWorld, m.pass);
    g_hostOwed.emplace_back(std::move(m));
}

void HostProjectileDestroyed(ABioLinePowerProjectile* proj) {
    HostCast* const h = HostCastOf(proj->m_oPowerScript);
    if (!h) return;
    OwedProjectileEnd e;
    e.key = h->key;
    FVector const& point = proj->m_vWorldImpactPoint;
    if (point.X != 0 || point.Y != 0 || point.Z != 0) {
        Copy3(e.location, point);
        Copy3(e.normal, proj->m_vWorldImpactNormal);
    } else {
        Copy3(e.location, proj->Location);
        FVector const& v = proj->Velocity;
        float const len = std::sqrt(v.X * v.X + v.Y * v.Y + v.Z * v.Z);
        if (len > 0) e.normal[0] = -v.X / len, e.normal[1] = -v.Y / len, e.normal[2] = -v.Z / len;
    }
    ++h->projectilesOwed;
    g_projectileOwed.push_back(e);
}

void EndHostCast(HostCast& h, bool forgotten) {
    if (h.ended) return;
    h.ended = true, h.endOwed = false;
    proto::CastEnd m{};
    m.key = h.key, m.released = h.released;
    m.projectileFollows = !forgotten && (h.projectilesOwed > 0 || ProjectileOf(h.script.Held()) != nullptr);
    m.impacts = h.own ? h.hitsSent : h.impactsSent;
    if (m.impacts > h.impactsAtEnd)
        counters::Add("casts host: a CastEnd counting impacts stamped after its END", h.power, "key %u of %s: %u at its END, %u at its CastEnd", h.key & proto::kCastKeyCounter,
                      h.casterName.c_str(), h.impactsAtEnd, m.impacts);
    Stamp(m.kismetWorld, m.pass);
    g_hostOwed.emplace_back(std::move(m));
}

void HostEnd(UBioActivePower* a) {
    HostCast* const h = a->m_oPowerScript ? HostCastOf(a->m_oPowerScript) : nullptr;
    if (!h || h->ended || h->endOwed) return;
    h->endOwed = true;
    h->impactsAtEnd = h->own ? h->hitsSent : h->impactsSent, h->endInsideImpact = InsideImpactOf(h->script.Raw());
}

void HostLine(Edge const& e, std::string const& caster);

void SendOwed(Edge const& e) {
    uint32_t const key = EdgeKey(e);
    HostCast const* h = nullptr;
    for (HostCast const& c : g_host)
        if (c.key == key) h = &c;
    std::string const caster = h ? h->casterName : std::string("?");
    bool const sent = std::visit(
        [](auto const& m) {
            if constexpr (std::is_same_v<std::decay_t<decltype(m)>, proto::CastImpact>) return false;
            else return net::SendCast(m);
        },
        e);
    if (h && h->own) {
        counters::Add(sent ? "casts: our edge sent" : "casts: our edge not sent (no session)", EdgeName(e), "%s key %u", h->power.c_str(),
                      key & proto::kCastKeyCounter);
        if (sent) CasterLog(caster, "casts: our %s %u of %s (%s) sent", EdgeName(e), key & proto::kCastKeyCounter, caster.c_str(), h->power.c_str());
        return;
    }
    char const* const counted = sent ? "casts host: sent" : "casts host: not sent (no partner in our world)";
    counters::Add(counted, EdgeName(e), "%s key %u of %s", h ? h->power.c_str() : "?", key, caster.c_str());
    if (auto const* c = std::get_if<proto::CastEnd>(&e); sent && c && c->projectileFollows)
        counters::Add("casts host: a CastEnd with its projectile flying on", h ? h->power : std::string("?"), "key %u of %s", key, caster.c_str());
    if (sent) HostLine(e, caster);
}

struct ImpactEntry {
    FFrame* frame = nullptr;
    UBioPowerScript* script = nullptr;
    AActor* impacted = nullptr;
    int32_t previously = 0;
    bool returned = false;
    bool recorded = false, partner = false;
    void* result = nullptr;
    FFrame* callFrame = nullptr;
    void* callResult = nullptr;
    std::vector<proto::EffectCall> calls;
};
std::vector<ImpactEntry> g_impacts;

void ImpactAfterEnd(HostCast const& h) {
    if (!h.ended && !h.endOwed) return;
    counters::Add(h.ended ? "casts host: an impact stamped after its CastEnd" : "casts host: an impact stamped after its END, counted in its CastEnd", h.power,
                  "key %u of %s", h.key & proto::kCastKeyCounter, h.casterName.c_str());
    CasterLog(h.casterName, "casts host: impact %u of %s %u of %s stamped after its END (the END saw %u, inside its OnImpact: %s)%s", h.impactsSent, h.power.c_str(),
            h.key & proto::kCastKeyCounter,
            h.casterName.c_str(), h.impactsAtEnd, h.endInsideImpact ? "yes" : "no", h.ended ? ", after its CastEnd" : ", counted in its CastEnd");
}

bool InsideImpactOf(UObject* script) {
    for (ImpactEntry const& e : g_impacts)
        if (e.script == script && !e.returned) return true;
    return false;
}
unsigned g_stampCount = 0;
double g_stampMs = 0, g_stampMaxMs = 0;

constexpr uint64_t kParm = 0x80, kReturnParm = 0x400;
struct Recorded {
    bool known = false, result = false;
    std::vector<proto::EffectCall> calls;
};
Recorded g_partnerRecorded;

bool EffectLayer(char const* fn, bool* none) {
    *none = !strcmp(fn, "SpawnBeacon") || !strcmp(fn, "SpawnBarrier");
    return *none || !strncmp(fn, "Effect", 6) || !strcmp(fn, "AdjustInventoryResource") || !strcmp(fn, "IncreaseAllPowerCooldowns") ||
           !strcmp(fn, "ClearAllPowerCooldowns") || !strcmp(fn, "InstantRegenerateShield");
}

bool AnsweredElsewhere(char const* fn) {
    static char const* const names[] = {"EffectTakeDamage", "EffectHealInstant", "InstantRegenerateShield", "SpawnBeacon", "SpawnBarrier",
                                        "AdjustInventoryResource",
                                        "EffectSingularity", "EffectRagdoll", "EffectEntrenchShield", "EffectRegenerateShield",
                                        "EffectDamageVulnerability", "EffectRegen", "EffectHeal", "EffectCombatBoost", "EffectImmunity",
                                        "EffectCorrosion", "EffectSuppressingFire", "EffectZeroGLift", "EffectAIHacking", "EffectDisablePowers",
                                        "EffectOverheatWeapons", "EffectDisableWeapons", "EffectDisableActions", "EffectAdjustStability",
                                        "EffectDamageOverTime"};
    for (char const* n : names)
        if (!strcmp(fn, n)) return true;
    return false;
}

bool WritesCasterWeapon(std::string const& fn) {
    return fn == "EffectCarnageSetup" || fn == "EffectSniperCritical" || fn == "EffectOverkill" || fn == "EffectMarksman";
}

APawn* CasterOf(UStruct* function, uint8_t const* locals);
AActor* CasterWeaponOf(UStruct* function, uint8_t const* locals);

std::vector<UProperty*> ParamsOf(UStruct* function) {
    std::vector<UProperty*> out;
    UClass* const propertyClass = UProperty::StaticClass();
    for (UField* f = function ? function->Children : nullptr; f; f = f->Next) {
        if (!f->IsA(propertyClass)) continue;
        auto* const p = static_cast<UProperty*>(f);
        if ((p->PropertyFlags & kParm) && !(p->PropertyFlags & kReturnParm)) out.push_back(p);
    }
    std::sort(out.begin(), out.end(), [](UProperty const* a, UProperty const* b) { return a->Offset < b->Offset; });
    return out;
}

APawn* CasterOf(UStruct* function, uint8_t const* locals) {
    std::vector<UProperty*> const params = function ? ParamsOf(function) : std::vector<UProperty*>{};
    if (params.empty() || !params[0]->IsA(UObjectProperty::StaticClass())) return nullptr;
    UObject* const caster = *reinterpret_cast<UObject* const*>(locals + params[0]->Offset);
    return caster && caster->IsA(APawn::StaticClass()) ? static_cast<APawn*>(caster) : nullptr;
}

AActor* CasterWeaponOf(UStruct* function, uint8_t const* locals) {
    APawn* const caster = CasterOf(function, locals);
    return caster ? caster->Weapon : nullptr;
}

bool ArgOf(UBioPowerScript* script, UProperty* p, BYTE const* at, proto::EffectArg& out) {
    std::string const kind = PropertyKind(p);
    if (kind == "FloatProperty") return out.kind = proto::EffectArgKind::Float, out.v[0] = *reinterpret_cast<float const*>(at), true;
    if (kind == "IntProperty") return out.kind = proto::EffectArgKind::Int, out.number = *reinterpret_cast<int32_t const*>(at), true;
    if (kind == "StringRefProperty") return out.kind = proto::EffectArgKind::StringRef, out.number = *reinterpret_cast<int32_t const*>(at), true;
    if (kind == "ByteProperty") return out.kind = proto::EffectArgKind::Byte, out.number = *at, true;
    if (kind == "BoolProperty") {
        out.kind = proto::EffectArgKind::Bool;
        out.number = (*reinterpret_cast<DWORD const*>(at) & static_cast<UBoolProperty*>(p)->BitMask) ? 1 : 0;
        return true;
    }
    if (kind == "NameProperty") {
        SFXName const& n = *reinterpret_cast<SFXName const*>(at);
        out.kind = proto::EffectArgKind::Name, out.text = n.GetName() ? n.GetName() : "None", out.number = n.Number;
        return true;
    }
    if (kind == "StructProperty") {
        UStruct* const st = static_cast<UStructProperty*>(p)->Struct;
        if (!st || !st->Name.GetName() || strcmp(st->Name.GetName(), "Vector") != 0) return false;
        out.kind = proto::EffectArgKind::Vector;
        std::memcpy(out.v, at, sizeof out.v);
        return true;
    }
    if (kind != "ObjectProperty") return false;
    UObject* const o = *reinterpret_cast<UObject* const*>(at);
    if (!o) return out.kind = proto::EffectArgKind::None, true;
    if (o->IsA(AActor::StaticClass())) {
        out.kind = proto::EffectArgKind::Actor;
        net::DescribeActorRef(static_cast<AActor*>(o), out.actor);
        return out.actor.kind != proto::RefKind::None;
    }
    UClass* const propertyClass = UProperty::StaticClass();
    for (UStruct* cls = script->Class; cls; cls = static_cast<UStruct*>(cls->SuperField))
        for (UField* f = cls->Children; f; f = f->Next) {
            if (!f->IsA(propertyClass) || PropertyKind(static_cast<UProperty*>(f)) != "ObjectProperty") continue;
            if (*reinterpret_cast<UObject* const*>(reinterpret_cast<BYTE const*>(script) + static_cast<UProperty*>(f)->Offset) != o) continue;
            out.kind = proto::EffectArgKind::DamageType, out.text = f->Name.GetName() ? f->Name.GetName() : "";
            return !out.text.empty();
        }
    return false;
}

uint64_t SitePlace(char const* site, std::string const& what) {
    return mecoop::wire::PathHash(std::string("casts ") + site + " " + what);
}

void RecordLoud(ImpactEntry const& r, char const* fn, char const* why) {
    char const* const power = r.script && r.script->m_oPower && r.script->m_oPower->m_nmPower.GetName() ? r.script->m_oPower->m_nmPower.GetName() : "?";
    counters::Add("casts host: WARNING an effect call not recorded", fn, "%s: %s", power, why);
    static unsigned lines = 0;
    if (lines++ < 20) Log("casts host: WARNING %s's %s not recorded: %s (player 2 won't make it)", power, fn, why);
    net::Diverged("an effect call the record can't carry (casts)");
}

void RecordScriptCall(ImpactEntry& r, FFrame* stack, char const* fn) {
    if (AnsweredElsewhere(fn)) return counters::Add("casts host: an effect call not recorded (another mechanism brings it)", fn);
    if (r.calls.size() >= proto::kMaxEffectCalls) return RecordLoud(r, fn, "past the impact's calls");
    proto::EffectCall c;
    c.function = fn;
    std::vector<UProperty*> const params = ParamsOf(stack->Node);
    if (params.size() > proto::kMaxEffectArgs) return RecordLoud(r, fn, "past the call's arguments");
    for (UProperty* p : params) {
        proto::EffectArg a;
        if (!ArgOf(r.script, p, stack->Locals + p->Offset, a)) return RecordLoud(r, fn, "an argument of a form the record can't carry");
        c.args.push_back(std::move(a));
    }
    r.calls.push_back(std::move(c));
    r.callFrame = stack, r.callResult = nullptr;
    counters::Add("casts host: an effect call recorded", fn);
}

constexpr float kStasisTimeScale = 0.5f;

void RecordStasis(ImpactEntry& r, UObject* self, bool enter, bool took = false) {
    char const* const fn = enter ? "EnterCombatStasis" : "ExitCombatStasis";
    if (r.calls.size() >= proto::kMaxEffectCalls) return RecordLoud(r, fn, "past the impact's calls");
    auto* const b = static_cast<UBioActorBehavior*>(self);
    AActor* const actor = b ? b->Owner : nullptr;
    proto::EffectCall c;
    c.on = proto::EffectOn::Behavior, c.function = fn;
    if (actor) net::DescribeActorRef(actor, c.target);
    if (c.target.kind == proto::RefKind::None) return RecordLoud(r, fn, "its actor player 2 can't name");
    if (enter) {
        c.args.resize(3);
        c.args[0].kind = proto::EffectArgKind::Bool, c.args[0].number = took ? 1 : 0;
        c.args[1].kind = proto::EffectArgKind::Float, c.args[1].v[0] = took ? actor->m_fCombatStasisTime / kStasisTimeScale : 0;
        c.args[2].kind = proto::EffectArgKind::Bool, c.args[2].number = b->m_bAllowDamageInCombatStasis ? 1 : 0;
    }
    r.calls.push_back(std::move(c));
    counters::Add("casts host: an effect call recorded", fn);
}

void RecordCooldown(ImpactEntry& r, UObject* self) {
    if (!r.script || self != r.script->m_oPower) return RecordLoud(r, "SetCooldownRemaining", "on a power not the cast's own");
    if (r.calls.size() >= proto::kMaxEffectCalls) return RecordLoud(r, "SetCooldownRemaining", "past the impact's calls");
    proto::EffectCall c;
    c.on = proto::EffectOn::Power, c.function = "SetCooldownRemaining";
    c.args.resize(1);
    c.args[0].kind = proto::EffectArgKind::Float, c.args[0].v[0] = static_cast<UBioPower*>(self)->m_fCooldownRemaining;
    r.calls.push_back(std::move(c));
    counters::Add("casts host: an effect call recorded", "SetCooldownRemaining");
}

wrap::Wrapped g_enterStasis{L"Function SFXGame.BioActorBehavior.EnterCombatStasis"};
wrap::Wrapped g_exitStasis{L"Function SFXGame.BioActorBehavior.ExitCombatStasis"};
wrap::Wrapped g_setCooldown{L"Function SFXGame.BioPower.SetCooldownRemaining"};

ImpactEntry* RecordingAt(FFrame const* frame) {
    for (auto it = g_impacts.rbegin(); it != g_impacts.rend(); ++it)
        if (it->frame == frame) return it->recorded || it->partner ? &*it : nullptr;
    return nullptr;
}

void EnterStasisWrapper(UObject* self, FFrame* stack, void* result) {
    loaderguard::Frame guard;
    g_enterStasis.original(self, stack, result);
    if (ImpactEntry* const r = g_impacts.empty() ? nullptr : RecordingAt(stack))
        RecordStasis(*r, self, true, result && *static_cast<uint32_t const*>(result) != 0);
}
void ExitStasisWrapper(UObject* self, FFrame* stack, void* result) {
    loaderguard::Frame guard;
    ImpactEntry* const r = g_impacts.empty() ? nullptr : RecordingAt(stack);
    bool const outer = g_exitInImpact;
    g_exitInImpact = r != nullptr;
    g_exitStasis.original(self, stack, result);
    g_exitInImpact = outer;
    if (r) RecordStasis(*r, self, false);
}
void SetCooldownWrapper(UObject* self, FFrame* stack, void* result) {
    loaderguard::Frame guard;
    g_setCooldown.original(self, stack, result);
    if (ImpactEntry* const r = g_impacts.empty() ? nullptr : RecordingAt(stack)) RecordCooldown(*r, self);
}

bool SessionPlayer(APawn* pawn, bool* session) {
    *session = net::HostWithPartner() || net::ClientInSession();
    if (!*session || !pawn) return false;
    auto* const squad = static_cast<ABioPlayerSquad*>(net::OurPlayerSquad());
    if (squad && pawn == squad->m_playerPawn) return true;
    if (net::HostWithPartner()) return net::PartnerDrives(pawn);
    return (pawn == OurPawn() && net::PlayingOurCompanion()) || pawn == net::OtherPlayersCompanion();
}

wrap::Wrapped g_isHuman{L"Function Engine.Pawn.IsHumanControlled"};
std::map<std::string, bool> g_humanCallers;

void HumanWrapper(UObject* self, FFrame* stack, void* result) {
    loaderguard::Frame guard;
    g_isHuman.original(self, stack, result);
    if (!stack || !stack->Object || !g_powerScript || !stack->Object->IsA(g_powerScript) || !self->IsA(APawn::StaticClass())) return;
    char const* const fn = stack->Node && stack->Node->Name.GetName() ? stack->Node->Name.GetName() : "?";
    std::string const caller = (stack->Node && stack->Node->Outer ? NameOf(stack->Node->Outer) + "." : std::string()) + fn;
    if (g_humanCallers.emplace(caller, true).second) {
        bool const read = !strcmp(fn, "EffectRagdoll") || !strcmp(fn, "ShouldIncrementPowerUsage") || caller == "BioMarksmanScript.OnImpact";
        Log("casts: IsHumanControlled from a power script's %s: %s", caller.c_str(), read ? "a caller read" : "WARNING a caller not read");
    }
    bool session = false;
    bool const player = SessionPlayer(static_cast<APawn*>(self), &session);
    if (!session) return;
    auto* const answer = static_cast<uint32_t*>(result);
    bool const game = *answer != 0;
    if (Without(kHuman)) {
        if (game != player) counters::Add("casts: test: IsHumanControlled left as the game's (the human piece off)", caller.c_str(), "%s", NameOf(self).c_str());
        return;
    }
    *answer = player ? 1 : 0;
    counters::Add(game == player ? "casts: IsHumanControlled from a power script, the game's own answer" : "casts: IsHumanControlled from a power script answered for the session",
                  caller.c_str(), "%s: %d", NameOf(self).c_str(), player ? 1 : 0);
}

void StampWithoutPicture(ImpactEntry& e, bool result, char const* why) {
    HostCast* const h = HostCastOf(e.script);
    if (!h || h->own) return;
    proto::CastImpact m{};
    m.key = h->key;
    if (e.impacted) net::DescribeActorRef(e.impacted, m.impacted);
    m.previouslyImpacted = static_cast<uint32_t>(e.previously), m.result = result, m.pictured = false, m.calls = std::move(e.calls);
    bool const sent = net::StampCastImpact(m);
    if (sent) ++h->impactsSent;
    if (sent) ImpactAfterEnd(*h);
    counters::Add(sent ? "casts host: CastImpact stamped without a picture" : "casts host: CastImpact not stamped (no stream to the partner)", h->power, "key %u of %s on %s (%s)",
                  h->key, h->casterName.c_str(), NameOf(e.impacted).c_str(), why);
    if (sent) CasterLog(h->casterName, "casts host: CastImpact %u of %s: %s on %s, %s, %zu effect calls", h->key, h->casterName.c_str(), h->power.c_str(), NameOf(e.impacted).c_str(), why,
            m.calls.size());
}

void FlushUnpaired(ImpactEntry& e) {
    if (!e.recorded || !e.returned) return;
    counters::Add("casts host: a true impact with no picture after it (stamped without one)", NameOf(e.impacted));
    StampWithoutPicture(e, true, "true, no picture came");
}

void DroppedUnreturned(ImpactEntry const& e, char const* where) {
    if (e.calls.empty()) return;
    counters::Add("casts host: WARNING an OnImpact's effect calls dropped (no return seen)", NameOf(e.impacted), "%zu calls at %s", e.calls.size(), where);
    Log("casts host: WARNING an OnImpact on %s with %zu effect calls had no return by %s: not sent", NameOf(e.impacted).c_str(), e.calls.size(), where);
    net::Diverged("an OnImpact's effect calls dropped (casts)");
}

void FlushReturned() {
    while (!g_impacts.empty() && g_impacts.back().returned) {
        FlushUnpaired(g_impacts.back());
        g_impacts.pop_back();
    }
}

void HostImpact(AActor* actor, FVector const* location, FVector const* normal, uintptr_t instance, uintptr_t bone) {
    if (g_impacts.empty() || !g_impacts.back().returned || g_impacts.back().impacted != actor) {
        if (!g_impacts.empty() && g_impacts.back().returned) FlushUnpaired(g_impacts.back()), g_impacts.pop_back();
        return counters::Add("casts host: an impact picture with no OnImpact to pair with", NameOf(actor));
    }
    ImpactEntry e = std::move(g_impacts.back());
    g_impacts.pop_back();
    HostCast* const h = HostCastOf(e.script);
    if (!h) return;
    if (h->own) {
        proto::ObjectRef here{};
        net::DescribeActorRef(actor, here);
        for (auto it = g_hostOwed.rbegin(); it != g_hostOwed.rend(); ++it)
            if (auto* hit = std::get_if<proto::CastHit>(&*it); hit && hit->key == h->key && !hit->hasPlace && hit->impacted.kind == here.kind &&
                                                                hit->impacted.id == here.id && hit->impacted.path == here.path) {
                if (location) Copy3(hit->location, *location);
                if (normal) Copy3(hit->normal, *normal);
                SFXName name{};
                std::memcpy(&name, &bone, sizeof name);
                char const* const text = name.GetName();
                if (text && _stricmp(text, "None") != 0) hit->bone = text, hit->boneNumber = name.Number;
                hit->hasPlace = true;
                break;
            }
        return;
    }
    proto::CastImpact m{};
    m.key = h->key;
    net::DescribeActorRef(actor, m.impacted);
    m.previouslyImpacted = static_cast<uint32_t>(e.previously);
    if (location) Copy3(m.location, *location);
    if (normal) Copy3(m.normal, *normal);
    SFXName name{};
    std::memcpy(&name, &bone, sizeof name);
    char const* const text = name.GetName();
    if (text && _stricmp(text, "None") != 0) m.bone = text, m.boneNumber = name.Number;
    m.projectile = instance == 0;
    m.result = true, m.pictured = true, m.calls = std::move(e.calls);
    for (Edge const& e : g_hostOwed)
        if (auto const* st = std::get_if<proto::CastStart>(&e); st && st->key == h->key) {
            counters::Add("casts host: an impact before its CastStart went out", h->power, "key %u of %s", h->key, h->casterName.c_str());
            break;
        }
    LARGE_INTEGER t0, t1, f;
    QueryPerformanceCounter(&t0);
    bool const sent = net::StampCastImpact(m);
    QueryPerformanceCounter(&t1);
    QueryPerformanceFrequency(&f);
    double const ms = static_cast<double>(t1.QuadPart - t0.QuadPart) * 1000.0 / static_cast<double>(f.QuadPart);
    ++g_stampCount, g_stampMs += ms, g_stampMaxMs = ms > g_stampMaxMs ? ms : g_stampMaxMs;
    if (sent) ++h->impactsSent;
    if (sent) ImpactAfterEnd(*h);
    counters::Add(sent ? "casts host: CastImpact stamped" : "casts host: CastImpact not stamped (no stream to the partner)", h->power, "key %u of %s on %s", h->key,
                  h->casterName.c_str(), NameOf(actor).c_str());
    if (sent) CasterLog(h->casterName, "casts host: CastImpact %u of %s: %s on %s (%s, previously %u) at %.0f %.0f %.0f%s%s, %zu effect calls", h->key, h->casterName.c_str(), h->power.c_str(),
            NameOf(actor).c_str(), m.impacted.kind == proto::RefKind::None ? "the place alone" : "named", m.previouslyImpacted, m.location[0], m.location[1],
            m.location[2], m.bone.empty() ? "" : ", bone ", m.bone.c_str(), m.calls.size());
}

void HostLine(Edge const& e, std::string const& caster) {
    if (auto const* s = std::get_if<proto::CastStart>(&e))
        CasterLog(caster, "casts host: CastStart %u: %s of %s (phase %u, target ref %u) at pass %u sent", s->key, s->power.c_str(), caster.c_str(), s->phase,
            static_cast<unsigned>(s->target.kind), s->pass);
    else if (auto const* r = std::get_if<proto::CastRelease>(&e))
        CasterLog(caster, "casts host: CastRelease %u of %s: cooldown %.2f of %.2f, at pass %u sent", r->key, caster.c_str(), r->cooldownRemaining, r->cooldownTotal, r->pass);
    else if (auto const* c = std::get_if<proto::CastEnd>(&e))
        CasterLog(caster, "casts host: CastEnd %u of %s (%s%s, %u impacts) at pass %u sent", c->key, caster.c_str(), c->released ? "released" : "not released",
            c->projectileFollows ? ", its projectile flies on" : "", c->impacts, c->pass);
    else if (auto const* p = std::get_if<proto::ProjectileEnd>(&e))
        CasterLog(caster, "casts host: ProjectileEnd %u of %s at %.0f %.0f %.0f (%u impacts), pass %u sent", p->key, caster.c_str(), p->location[0], p->location[1], p->location[2],
            p->impacts, p->pass);
}

void HostFrameStart() {
    FlushReturned();
    for (ImpactEntry const& e : g_impacts) DroppedUnreturned(e, "the frame start");
    g_impacts.clear();
    if (!net::HostWithPartner() && !net::ClientInSession()) {
        for (HostCast& h : g_host) Unroot(h);
        g_host.clear(), g_hostOwed.clear(), g_projectileOwed.clear();
        return;
    }
    for (HostCast& h : g_host)
        if (h.endOwed) EndHostCast(h);
    for (OwedProjectileEnd const& o : g_projectileOwed) {
        proto::ProjectileEnd m{};
        m.key = o.key;
        std::memcpy(m.location, o.location, sizeof m.location);
        std::memcpy(m.normal, o.normal, sizeof m.normal);
        for (HostCast const& h : g_host)
            if (h.key == o.key) m.impacts = h.own ? h.hitsSent : h.impactsSent;
        Stamp(m.kismetWorld, m.pass);
        g_hostOwed.emplace_back(std::move(m));
        for (HostCast& h : g_host)
            if (h.key == o.key && h.projectilesOwed) --h.projectilesOwed;
    }
    g_projectileOwed.clear();
    for (HostCast& h : g_host)
        if (!h.ended && (!h.caster.Get() || !h.script.Held())) {
            counters::Add("casts: a cast ended by its caster's removal (no END seen)", h.power, "key %u of %s", h.key & proto::kCastKeyCounter, h.casterName.c_str());
            EndHostCast(h);
        }
    for (Edge const& e : g_hostOwed) SendOwed(e);
    g_hostOwed.clear();
    uint8_t world = 0;
    uint32_t pass = 0;
    bool const driven = lockstep::ReplayedPass(&world, &pass);
    auto impactsDone = [&](HostCast const& h) {
        if (h.impactsApplied >= h.impactsOwed) return true;
        if (driven && h.endPlaced && world == h.endWorld && pass <= h.endPass) return false;
        counters::Add("casts: our cast let go short of the host's impacts", h.power, "key %u: %u of %u applied", h.key & proto::kCastKeyCounter, h.impactsApplied,
                      h.impactsOwed);
        return true;
    };
    std::erase_if(g_host, [&](HostCast& h) {
        bool const go = [&] {
            UBioPowerScript* const s = h.script.Held();
            if (!s) return true;
            bool const ownDone = h.ended && !h.projectilesOwed && !ProjectileOf(s);
            if (h.own) return ownDone && h.hostEnded && (!h.hostProjectileFollows || h.hostProjectileEnded) && impactsDone(h);
            return h.ended && !h.projectilesOwed && !ProjectileOf(s);
        }();
        if (go) Unroot(h);
        return go;
    });
}

struct Mark {
    ObjRef<UBioActivePower> active;
    UObject* script = nullptr;
    bool skip = false;
    float maxWait = 5.0f;
};
std::vector<Mark> g_marks;

Mark* MarkOf(UBioActivePower* a) {
    for (Mark& m : g_marks)
        if (m.active.Is(a)) return &m;
    return nullptr;
}

}

void MarkActive(UBioActivePower* a, bool skipCooldown, bool endlessWait) {
    if (!a) return;
    Mark* m = MarkOf(a);
    if (!m) {
        g_marks.push_back({});
        m = &g_marks.back();
        m->active = a, m->skip = a->m_bSkipPowerCooldown != 0, m->maxWait = a->m_fMaxWaitTimeForAnimation;
    }
    m->script = a->m_oPowerScript;
    if (skipCooldown) a->m_bSkipPowerCooldown = 1;
    if (endlessWait) a->m_fMaxWaitTimeForAnimation = FLT_MAX;
}

void PutBackMarks(UBioActivePower* a, UObject* script) {
    for (size_t i = 0; i < g_marks.size(); ++i) {
        Mark& m = g_marks[i];
        if (!m.active.Is(a) || (script && m.script != script)) continue;
        a->m_bSkipPowerCooldown = m.skip ? 1 : 0;
        a->m_fMaxWaitTimeForAnimation = m.maxWait;
        g_marks.erase(g_marks.begin() + static_cast<ptrdiff_t>(i));
        return;
    }
}

namespace {

struct Shown {
    uint32_t key = 0;
    ObjRef<ABioPawn> caster;
    ObjRef<UBioPower> power;
    int index = -1;
    std::string casterName, powerName;
    ObjRef<AActor> target;
    float location[3] = {};
    bool started = false;
    bool waitLogged = false;
    bool stopWaitLogged = false;
    ObjRef<UBioActivePower> active;
    ObjRef<UBioPowerScript> script;
    bool releaseOwed = false;
    proto::CastRelease release{};
    bool releaseApplied = false;
    bool releasedHere = false;
    float releasedAt = 0;
    bool cooldownOwed = false, cooldownWaitLogged = false;
    bool endArrived = false, projectileFollows = false;
    bool cancelAfterRelease = false;
    bool activeDone = false;
    ObjRef<ABioLinePowerProjectile> projectile;
    bool projectileFound = false;
    bool projectileEndApplied = false;
    bool projectileDestroyedByUs = false, projectileOwnEndNoted = false;
    bool finished = false;
    uint32_t impactsOwed = 0, impactsApplied = 0;
    bool endPlaced = false;
    uint8_t endWorld = 0;
    uint32_t endPass = 0;
    bool hostSide = false;
    std::vector<proto::CastHit> hits;
    uint32_t hitsApplied = 0;
    bool partnerProjectileEnd = false;
    bool hostEndSent = false, hostProjectileEndSent = false;
    uint32_t impactsStamped = 0;
    bool rooted = false;
    ObjRef<UBioPowerScript> kept;
    bool keptRooted = false;
    bool heal = false;
    proto::CastRefusal refusal = proto::CastRefusal::None;
    int slot = 0;
    bool relayed = false;
    float projectileAt[3] = {}, projectileNormal[3] = {};
};
std::vector<Shown> g_shown;
std::deque<Edge> g_fifo;
constexpr size_t kHeldEdges = 256;
unsigned g_overCap = 0;
UBioPower* g_startingPower = nullptr;
bool g_ownImpactVfx = false;
bool g_p2Session = false;
bool g_loadPending = false;
bool g_holdLogged = false;

Shown* ShownOf(uint32_t key) {
    for (Shown& r : g_shown)
        if (r.key == key && !r.finished) return &r;
    return nullptr;
}
Shown* ShownByKey(uint32_t key) {
    for (Shown& r : g_shown)
        if (r.key == key) return &r;
    return nullptr;
}

Shown* RecordOfScript(UObject* script) {
    if (!script) return nullptr;
    for (Shown& r : g_shown)
        if (r.started && r.script.Is(script)) return &r;
    return nullptr;
}
bool IsShownScript(UObject* script) {
    return RecordOfScript(script) != nullptr;
}

APawn* OurPawn() {
    APlayerController* pc = LocalPlayerController();
    return pc ? pc->Pawn : nullptr;
}

float WorldTime(AActor* a) {
    return a && a->WorldInfo ? a->WorldInfo->TimeSeconds : 0;
}

int PowerIndex(ABioPawn* caster, std::string const& name, UBioPower** out) {
    UBioPawnBehavior* const b = caster ? caster->m_oBehavior : nullptr;
    if (!b) return -1;
    for (unsigned i = 0; i < b->m_powers.Count(); ++i) {
        UBioPower* const p = b->m_powers.GetData()[i];
        char const* const n = p ? p->m_nmPower.GetName() : nullptr;
        if (n && name == n) return *out = p, static_cast<int>(i);
    }
    return -1;
}

UBioActivePower* OurActive(Shown const& r) {
    ABioPawn* const c = r.caster.Get();
    UBioActivePower* const a = r.active.Get();
    if (!c || !a || !c->m_oBehavior || c->m_oBehavior->m_oCurrentModalActive != a) return nullptr;
    if (a->m_oPowerScript != r.script.Raw() || a->m_ePowerState == kFinished) return nullptr;
    return a;
}

void CancelActive(ABioPawn* caster) {
    UBioPawnBehavior_execCancelActive_Parms cancel;
    CallFunction(caster->m_oBehavior, L"CancelActive", &cancel, true);
}

void DestroyProjectile(Shown& r, char const* why) {
    ABioLinePowerProjectile* const p = r.projectile.Get();
    if (!p) return;
    alignas(16) unsigned char parms[16] = {};
    CallFunction(p, L"Destroy", parms, true);
    r.projectileDestroyedByUs = true;
    counters::Add("casts: shown projectile destroyed", r.powerName, "key %u of %s: %s", r.key, r.casterName.c_str(), why);
    r.projectile = nullptr;
}

void FindProjectile(Shown& r) {
    if (!r.releasedHere || r.projectileFound) return;
    ABioLinePowerProjectile* const p = ProjectileOf(r.script.Raw());
    if (!p) return;
    if (!Without(kProjectile)) p->m_oCaster = nullptr;
    r.projectile = p, r.projectileFound = true;
    counters::Add("casts: shown projectile flies", r.powerName, "key %u of %s", r.key, r.casterName.c_str());
}

void NoteOwnProjectileEnd(Shown& r) {
    if (!r.projectileFound || r.projectileEndApplied || r.projectileDestroyedByUs || r.projectileOwnEndNoted || r.projectile.Get()) return;
    r.projectileOwnEndNoted = true;
    counters::Add("casts: shown projectile gone before the host's end by its own", r.powerName, "key %u of %s", r.key, r.casterName.c_str());
}

bool WriteCooldown(Shown& r) {
    if (r.heal) r.cooldownOwed = false;
    if (!r.cooldownOwed || !r.releasedHere || Without(kCooldown)) return true;
    UBioPower* const p = r.power.Get();
    if (p && medigel::LookBorrows(p)) {
        if (!r.cooldownWaitLogged) r.cooldownWaitLogged = true, counters::Add("casts: shown cooldown waits for our look-cast's undo", r.powerName);
        return false;
    }
    r.cooldownOwed = false;
    if (!p) return true;
    float const passed = WorldTime(r.caster.Get()) - r.releasedAt;
    float const left = r.release.cooldownRemaining - (passed > 0 ? passed : 0);
    UBioPower_execSetCooldownRemaining_Parms sr;
    sr.fCooldownRemaining = left > 0 ? left : 0, sr.bFireCompletionEventIfZero = 1;
    CallFunction(p, L"SetCooldownRemaining", &sr, true);
    UBioPower_execSetTotalCooldownTime_Parms st;
    st.fTotalCooldown = r.release.cooldownTotal;
    CallFunction(p, L"SetTotalCooldownTime", &st, true);
    counters::Add("casts: shown cooldown written", r.powerName, "key %u of %s: %.2f of %.2f", r.key, r.casterName.c_str(), p->m_fCooldownRemaining,
                  p->m_fTotalCooldownTime);
    return true;
}

bool HitsMayGo(Shown& r) {
    return r.releasedHere && WriteCooldown(r);
}

bool ProjectileMayFollow(Shown const& r) {
    if (r.projectileEndApplied) return false;
    return r.endArrived ? r.projectileFollows : !r.hostSide;
}

void GiveBackActive(Shown& r) {
    if (UBioActivePower* const a = r.started ? r.active.Get() : nullptr) PutBackMarks(a, r.script.Raw());
}

void End(Shown& r, char const* why) {
    if (r.finished) return;
    bool const keepProjectile = ProjectileMayFollow(r);
    FindProjectile(r);
    bool cancelled = false;
    if (r.started) {
        ABioPawn* const c = r.caster.Get();
        UBioActivePower* const a = r.active.Get();
        bool const inSlot = c && a && c->m_oBehavior && c->m_oBehavior->m_oCurrentModalActive == a && a->m_oPowerScript == r.script.Raw();
        if (inSlot) casts::EndModalActive(c, "a shown cast's end"), cancelled = true;
        r.activeDone = true;
    }
    if (!keepProjectile) DestroyProjectile(r, why);
    if (!WriteCooldown(r)) counters::Add("casts: shown cooldown dropped at its end (our look-cast's borrow)", r.powerName);
    GiveBackActive(r);
    r.finished = true, r.cooldownOwed = false;
    counters::Add("casts: shown end", r.powerName, "key %u of %s: %s%s", r.key, r.casterName.c_str(), why, cancelled ? " (cancelled in its slot)" : "");
    CasterLog(r.casterName, "casts: shown %s %u of %s ends: %s%s%s", r.powerName.c_str(), r.key, r.casterName.c_str(), why, cancelled ? " (cancelled in its slot)" : " (its active over already)",
            keepProjectile && r.projectile.Get() ? "; its projectile flies on to the host's ProjectileEnd" : "");
}

void Drop(Shown& r, char const* why) {
    r.finished = true;
    counters::Add("casts: shown start dropped", r.powerName, "key %u of %s: %s", r.key, r.casterName.c_str(), why);
    CasterLog(r.casterName, "casts: shown %s %u of %s dropped before its start: %s", r.powerName.c_str(), r.key, r.casterName.c_str(), why);
}

void GiveRelease(Shown& r, UBioActivePower* a) {
    proto::CastRelease const& m = r.release;
    AActor* target = nullptr;
    if (m.target.kind != proto::RefKind::None) {
        UObject* const o = net::ResolveRef(m.target);
        target = o && o->IsA(AActor::StaticClass()) ? static_cast<AActor*>(o) : nullptr;
        if (!target) counters::Add("casts: a release's target not here (the location form)", r.powerName);
    }
    bool const noAim = !target && m.location[0] == 0 && m.location[1] == 0 && m.location[2] == 0;
    UBioActivePower_execSetTargetActor_Parms st;
    st.oTarget = target;
    CallFunction(a, L"SetTargetActor", &st, true);
    UBioActivePower_execSetTargetLocation_Parms sl;
    sl.vLocation = Vec(noAim ? m.impact : m.location);
    CallFunction(a, L"SetTargetLocation", &sl, true);
    a->m_bPlayerOrderedPowerUse = 1;
    UBioActivePower_execAnimationReadyForPowerRelease_Parms ar;
    CallFunction(a, L"AnimationReadyForPowerRelease", &ar, true);
    r.releaseApplied = true, r.releaseOwed = false;
    counters::Add("casts: shown release given", r.powerName, "key %u of %s", r.key, r.casterName.c_str());
}

bool TryStart(Shown& r) {
    ABioPawn* const c = r.caster.Get();
    if (!c || !c->m_oBehavior) return Drop(r, "its caster is gone"), true;
    UBioPawnBehavior* const b = c->m_oBehavior;
    if (b->m_bIsDead) return Drop(r, "its caster is dead"), true;
    if (c == OurPawn()) return Drop(r, "its caster is the pawn we play"), true;
    UBioActive* const modal = b->m_oCurrentModalActive;
    if (g_testSwitchHold || modal) {
        if (g_testSwitchHold || modal->IsA(UBioActiveSelectWeapon::StaticClass())) {
            if (g_testSwitchHold && !r.waitLogged) counters::Add("casts: test: a shown start held as if its slot held a weapon switch", r.powerName);
            if (!r.waitLogged) {
                r.waitLogged = true;
                counters::Add("casts: shown start waits for a weapon switch", r.powerName);
                CasterLog(r.casterName, "casts: shown %s %u of %s waits: its slot holds a weapon switch", r.powerName.c_str(), r.key, r.casterName.c_str());
            }
            return false;
        }
        if (grenades::ShownThrowEnding(c)) {
            if (!r.stopWaitLogged) {
                r.stopWaitLogged = true;
                counters::Add("casts: shown start waits for a shown throw's stop", r.powerName);
                CasterLog(r.casterName, "casts: shown %s %u of %s waits: its slot holds a shown throw on to its stop", r.powerName.c_str(), r.key, r.casterName.c_str());
            }
            return false;
        }
        std::string const was = FullName(modal);
        casts::EndModalActive(c, "a shown start's occupant");
        if (b->m_oCurrentModalActive) {
            Log("casts: WARNING shown %s %u of %s: its modal slot still holds %s after CancelActive: not started", r.powerName.c_str(), r.key,
                r.casterName.c_str(), FullName(b->m_oCurrentModalActive).c_str());
            net::Diverged("a shown cast's slot held (casts)", SitePlace("slot held", r.powerName + " " + net::PlaceKeyOf(c, r.casterName)));
            return Drop(r, "its slot held after CancelActive"), true;
        }
        counters::Add("casts: shown start cancelled the slot's occupant", r.powerName, "%s", was.c_str());
    }
    if (r.hostSide && r.heal) {
        UBioPower* borrowed = nullptr;
        int index = -1;
        proto::CastRefusal why = proto::CastRefusal::None;
        switch (medigel::HostBeforeStart(c, r.slot, r.key & proto::kCastKeyCounter, &borrowed, &index, &why)) {
            case medigel::HealStart::Wait: return false;
            case medigel::HealStart::Refuse:
                r.refusal = why, r.power = borrowed;
                return Drop(r, "the host refused the heal"), true;
            case medigel::HealStart::Go: r.power = borrowed, r.index = index; break;
        }
    }
    if (!r.hostSide && r.heal) {
        UBioPower* borrowed = nullptr;
        int index = -1;
        switch (medigel::ShownBeforeStart(c, r.key, &borrowed, &index)) {
            case medigel::HealStart::Wait:
                if (!r.waitLogged) r.waitLogged = true, counters::Add("casts: the other player's heal waits for our borrow's end", r.powerName);
                return false;
            case medigel::HealStart::Refuse: return Drop(r, "no heal power of our puppet of Shepard's to borrow"), true;
            case medigel::HealStart::Go: r.power = borrowed, r.index = index; break;
        }
    }
    UBioPower* const power = r.power.Get();
    if (!power) return Drop(r, "its power is gone"), true;
    c->bInPortArms = 0;
    unsigned& bits = *reinterpret_cast<unsigned*>(reinterpret_cast<BYTE*>(power) + 0x714);
    unsigned const need = bits & 0x3u;
    bits &= ~0x3u;
    g_startingPower = r.hostSide ? nullptr : power;
    UBioActivePower* const a = AnsweredStart(c, power, r.index);
    g_startingPower = nullptr;
    bits |= need;
    if (r.hostSide && r.heal) {
        if (a) medigel::HostStarted(r.key & proto::kCastKeyCounter, net::PartnersCompanionId(r.slot), a);
        else medigel::HostStartRefused(r.key & proto::kCastKeyCounter);
    } else if (r.heal) {
        if (a) medigel::ShownStarted(r.key, a);
        else medigel::ShownStartRefused(r.key);
    }
    if (!a) {
        Log("casts: WARNING shown %s %u of %s: AcquireActive refused it (the slot %s)", r.powerName.c_str(), r.key, r.casterName.c_str(),
            FullName(b->m_oCurrentModalActive).c_str());
        net::Diverged("a shown cast's start refused (casts)", SitePlace("start refused", r.powerName + " " + net::PlaceKeyOf(c, r.casterName)));
        return Drop(r, "AcquireActive refused it"), true;
    }
    r.started = true, r.active = a, r.script = a->m_oPowerScript;
    if (UBioPowerScript* const s = r.hostSide ? r.script.Get() : nullptr) SetRooted(s, true), r.rooted = true;
    AActor* const target = r.target.Get();
    UBioActivePower_execSetTargetActor_Parms st;
    st.oTarget = target;
    CallFunction(a, L"SetTargetActor", &st, true);
    UBioActivePower_execSetTargetLocation_Parms sl;
    sl.vLocation = Vec(r.location);
    CallFunction(a, L"SetTargetLocation", &sl, true);
    MarkActive(a, !(r.hostSide && r.heal), !Without(kHold));
    if (r.hostSide) counters::Add("casts host: player 2's cast started on our copy", r.powerName, "key %u", r.key & proto::kCastKeyCounter);
    else counters::Add("casts: shown start", r.powerName, "key %u of %s, state %u", r.key, r.casterName.c_str(), static_cast<unsigned>(a->m_ePowerState));
    CasterLog(r.casterName, "casts: shown %s %u of %s started: active %s, script %s, state %u, target %s", r.powerName.c_str(), r.key, r.casterName.c_str(), FullName(a).c_str(),
            FullName(a->m_oPowerScript).c_str(), static_cast<unsigned>(a->m_ePowerState), target ? FullName(target).c_str() : "None (the location form)");
    return true;
}

AActor* ActorHere(proto::ObjectRef const& ref) {
    if (ref.kind == proto::RefKind::None) return nullptr;
    UObject* const o = net::ResolveRef(ref);
    return o && o->IsA(AActor::StaticClass()) ? static_cast<AActor*>(o) : nullptr;
}

UBioPower* RelayedHealPower(uint32_t key, std::string const& name) {
    int const slot = proto::CastKeySlot(key);
    if (!slot || slot == net::OwnSlot()) return nullptr;
    UBioPower* const p = medigel::ShepardHealPowerNow();
    char const* const n = p ? p->m_nmPower.GetName() : nullptr;
    return n && name == n ? p : nullptr;
}

bool Resolves(Edge const& e) {
    if (auto const* s = std::get_if<proto::CastStart>(&e)) {
        AActor* const c = ActorHere(s->caster);
        UBioPower* p = nullptr;
        if (!c || !c->IsA(g_bioPawn)) return false;
        if (PowerIndex(static_cast<ABioPawn*>(c), s->power, &p) < 0 && !RelayedHealPower(s->key, s->power)) return false;
        return s->target.kind == proto::RefKind::None || ActorHere(s->target);
    }
    if (auto const* r = std::get_if<proto::CastRelease>(&e)) return r->target.kind == proto::RefKind::None || ActorHere(r->target);
    return true;
}

bool Waits(Edge const& e, bool driven, uint8_t world, uint32_t pass) {
    if (std::holds_alternative<proto::CastImpact>(e)) return false;
    if (Without(kWait)) return false;
    if (!driven || world != EdgeWorld(e)) return false;
    uint32_t const p = EdgePass(e);
    if (pass < p) return true;
    return pass == p && !Resolves(e);
}

constexpr uintptr_t kStaticFindObjectRva = 0x16fed0;

void MakeKept(Shown& r, UBioPower* power) {
    UBioPower_execGetPowerScript_Parms g;
    CallFunction(power, L"GetPowerScript", &g, true);
    char const* const name = g.ReturnValue ? g.nmPowerScript.GetName() : nullptr;
    UObject* cls = nullptr;
    if (!name || !*name)
        return counters::Add("casts: a shown cast's power has no script (no kept script)", r.powerName);
    {
        using FindObjectFn = UObject* (*)(UClass*, UObject*, wchar_t const*, int, int);
        std::string const text = name;
        std::wstring const wide(text.begin(), text.end());
        auto const base = reinterpret_cast<uintptr_t>(GetModuleHandleW(nullptr));
        cls = reinterpret_cast<FindObjectFn>(base + kStaticFindObjectRva)(UClass::StaticClass(), reinterpret_cast<UObject*>(-1),
                                                                          wide.c_str(), 0, 0);
    }
    if (!cls || !cls->IsA(UClass::StaticClass())) {
        counters::Add("casts: WARNING a shown cast's kept script not made (no script class)", r.powerName, "%s", name);
        Log("casts: WARNING shown %s %u of %s: its kept script not made: the power's script class %s not found", r.powerName.c_str(), r.key, r.casterName.c_str(),
            name);
        return;
    }
    UObject* const made = ConstructObject(static_cast<UClass*>(cls), power, "None");
    if (!made || !made->IsA(g_powerScript)) {
        counters::Add("casts: WARNING a shown cast's kept script not made (not constructed)", r.powerName, "%s", name);
        Log("casts: WARNING shown %s %u of %s: its kept script of %s not constructed", r.powerName.c_str(), r.key, r.casterName.c_str(), name);
        return;
    }
    auto* const script = static_cast<UBioPowerScript*>(made);
    SetRooted(script, true);
    r.kept = script, r.keptRooted = true;
    UBioPowerScript_eventInitializePowerScript_Parms init;
    init.pPower = power;
    CallFunction(script, L"InitializePowerScript", &init, true);
    Log("casts: shown %s %u of %s: its kept script %s made", r.powerName.c_str(), r.key, r.casterName.c_str(), FullName(script).c_str());
    counters::Add("casts: a shown cast's kept script made", r.powerName, "%s", name);
}

void ApplyStart(proto::CastStart const& m, bool replayed) {
    std::string const casterText = m.caster.kind == proto::RefKind::Actor ? "id " + std::to_string(m.caster.id) : m.caster.path;
    AActor* const ca = ActorHere(m.caster);
    ABioPawn* const caster = ca && ca->IsA(g_bioPawn) ? static_cast<ABioPawn*>(ca) : nullptr;
    UBioPower* power = nullptr;
    int const index = caster ? PowerIndex(caster, m.power, &power) : -1;
    UBioPower* const heal = caster && index < 0 ? RelayedHealPower(m.key, m.power) : nullptr;
    if (!caster || (index < 0 && !heal)) {
        char const* const what = !caster ? "its caster" : "its power";
        if (replayed) {
            Log("casts: WARNING the host's %s %u: %s (%s) not here after our replay ran its pass", m.power.c_str(), m.key, what, casterText.c_str());
            net::Diverged(!caster ? "a shown cast's caster missing (casts)" : "a shown cast's power missing (casts)", SitePlace(what, m.power + " " + casterText));
        } else {
            static unsigned lines = 0;
            if (lines++ < 20)
                Log("casts: WARNING the host's %s %u: %s (%s) not here, with no replay of its world running: not shown", m.power.c_str(), m.key, what,
                    casterText.c_str());
        }
        return counters::Add("casts: a CastStart not shown", what, "%s key %u of %s", m.power.c_str(), m.key, casterText.c_str());
    }
    for (Shown& old : g_shown)
        if (!old.finished && old.caster.Is(caster)) {
            if (!old.started) Drop(old, "a new cast of its caster");
            else End(old, "a new cast of its caster");
        }
    Shown r;
    r.key = m.key, r.caster = caster, r.power = power, r.index = index, r.powerName = m.power, r.casterName = NameOf(caster);
    if (AActor* const t = ActorHere(m.target)) r.target = t;
    else if (m.target.kind != proto::RefKind::None) counters::Add("casts: a start's target not here (the location form)", m.power);
    std::memcpy(r.location, m.location, sizeof r.location);
    if (heal) {
        r.heal = true, r.power = heal, r.index = -1;
        counters::Add("casts: the other player's heal shown on our puppet", m.power, "key %u", m.key & proto::kCastKeyCounter);
    }
    g_shown.push_back(std::move(r));
    MakeKept(g_shown.back(), heal ? heal : power);
    TryStart(g_shown.back());
}

void ApplyRelease(proto::CastRelease const& m) {
    Shown* const r = ShownOf(m.key);
    if (Shown const* h = r ? nullptr : ShownByKey(m.key); h && h->heal && !h->hostSide)
        return counters::Add("casts: the other player's heal's release (its start dropped here)", h->powerName);
    if (!r) return counters::Add("casts: an edge of a cast not shown here", "CastRelease");
    r->release = m, r->cooldownOwed = true;
    UBioActivePower* const a = r->started ? OurActive(*r) : nullptr;
    if (a && a->m_ePowerState == kRelease && !Without(kHold)) GiveRelease(*r, a);
    else r->releaseOwed = true;
}

void NoteEndCount(Shown& r, uint32_t impacts, uint8_t world, uint32_t pass) {
    r.impactsOwed = impacts > r.impactsOwed ? impacts : r.impactsOwed;
    r.endPlaced = true, r.endWorld = world, r.endPass = pass;
}

void ApplyEnd(proto::CastEnd const& m) {
    Shown* const r = ShownByKey(m.key);
    if (!r || (r->finished && r->hostSide)) return counters::Add("casts: an edge of a cast not shown here", "CastEnd");
    r->endArrived = true, r->projectileFollows = m.projectileFollows;
    NoteEndCount(*r, m.impacts, m.kismetWorld, m.pass);
    if (r->finished) {
        if (r->started) counters::Add("casts: the host's CastEnd of a cast its caster ended here", r->powerName, "key %u of %s", r->key, r->casterName.c_str());
        if (!ProjectileMayFollow(*r)) DestroyProjectile(*r, "the host's CastEnd");
        return;
    }
    if (!r->started) return r->finished ? void() : Drop(*r, "its CastEnd came while its start waited");
    if (!m.released || r->releasedHere || r->activeDone || Without(kOrder)) return End(*r, "the host's CastEnd");
    r->cancelAfterRelease = true;
}

void ApplyProjectileEnd(proto::ProjectileEnd const& m) {
    Shown* const r = ShownByKey(m.key);
    if (!r) return counters::Add("casts: an edge of a cast not shown here", "ProjectileEnd");
    NoteEndCount(*r, m.impacts, m.kismetWorld, m.pass);
    NoteOwnProjectileEnd(*r);
    r->projectileEndApplied = true;
    if (Without(kProjectile)) return counters::Add("casts: test: the shown projectile left to its own end", r->powerName);
    ABioLinePowerProjectile* const p = r->projectile.Get();
    UBioPower* const power = r->power.Get();
    if (power) {
        UBioPower_execDoImpactVFX_Parms v;
        v.oActor = nullptr, v.vLocation = Vec(m.location), v.vHitNormal = Vec(m.normal), v.pPowerInstance = nullptr;
        g_ownImpactVfx = true;
        CallFunction(power, L"DoImpactVFX", &v, true);
        g_ownImpactVfx = false;
    }
    counters::Add(p ? "casts: shown projectile ended at the host's ProjectileEnd" : "casts: the host's ProjectileEnd's picture alone (no projectile here)",
                  r->powerName, "key %u of %s at %.0f %.0f %.0f", r->key, r->casterName.c_str(), m.location[0], m.location[1], m.location[2]);
    CasterLog(r->casterName, "casts: shown %s %u of %s: the host's ProjectileEnd at %.0f %.0f %.0f%s", r->powerName.c_str(), r->key, r->casterName.c_str(), m.location[0],
            m.location[1], m.location[2], p ? ", our projectile destroyed there" : ", no projectile here: its picture alone");
    DestroyProjectile(*r, "the host's ProjectileEnd");
}

bool g_context3 = false;
unsigned g_replayLines = 0;

uint64_t ReplayPlace(char const* power, char const* fn) {
    return mecoop::wire::PathHash(std::string("casts replay ") + power + " " + fn);
}

void ReplayLoud(char const* power, char const* fn, char const* why) {
    counters::Add("casts: WARNING a host's effect call not made here", fn, "%s: %s", power, why);
    if (g_replayLines++ < 30) Log("casts: WARNING the host's %s of %s not made here: %s", fn, power, why);
    net::Diverged("a host's effect call not made on player 2 (casts)", ReplayPlace(power, fn));
}

AActor* AppliedTo(std::vector<UProperty*> const& params, std::vector<AActor*> const& actors) {
    AActor* self = nullptr;
    for (size_t i = 0; i < params.size(); ++i) {
        char const* const name = params[i]->Name.GetName();
        if (!name || !actors[i]) continue;
        if (!strcmp(name, "oImpacted") || !strcmp(name, "oTarget")) return actors[i];
        if (!self && (!strcmp(name, "oCaster") || !strcmp(name, "oActor"))) self = actors[i];
    }
    return self;
}

bool NotOnPawn(AActor const* actor, char const* fn, char const* power) {
    if (!actor || actor->IsA(APawn::StaticClass())) return false;
    if (Without(kPawnRule)) return counters::Add("casts: test: the host's effect call on a non-pawn made (the rule off)", fn, "%s on %s", power, NameOf(actor).c_str()), false;
    counters::Add("casts: the host's effect call on a non-pawn not made (its outcome the host's)", fn, "%s on %s", power, NameOf(actor).c_str());
    return true;
}

void EndStasisHere(AActor* actor, UBioBaseComponent* b, char const* by) {
    g_stasisEndOurs = true;
    UBioActorBehavior_execExitCombatStasis_Parms ex;
    CallFunction(b, L"ExitCombatStasis", &ex, true);
    g_stasisEndOurs = false;
    auto it = g_stasisHolds.find(static_cast<APawn const*>(actor));
    if (it == g_stasisHolds.end()) return;
    if (it->second.pawn.Held() == actor) {
        counters::Add("casts: a stasis held at its end here, ended by the host's", by);
        if (g_stasisLines++ < 30) Log("casts: the host's stasis on %s: held at 0 s for %llu ms since it ran out here, ended by the host's %s", NameOf(actor).c_str(),
            static_cast<unsigned long long>(GetTickCount64() - it->second.since), by);
    }
    g_stasisHolds.erase(it);
}

void MakeCall(UBioPowerScript* script, proto::EffectCall const& c, bool own, char const* power) {
    char const* const fn = c.function.c_str();
    if (c.on == proto::EffectOn::Power) {
        if (own) return counters::Add("casts: the host's cooldown of our own cast's power not made (ours)", power);
        UBioPower* const p = script->m_oPower;
        if (!p || c.function != "SetCooldownRemaining" || c.args.size() != 1) return ReplayLoud(power, fn, "not a cooldown of the cast's power");
        UBioPower_execSetCooldownRemaining_Parms sr;
        sr.fCooldownRemaining = c.args[0].v[0], sr.bFireCompletionEventIfZero = 0;
        CallFunction(p, L"SetCooldownRemaining", &sr, true);
        return counters::Add("casts: an effect call made (the host's result)", fn, "%s", power);
    }
    if (c.on == proto::EffectOn::Behavior) {
        AActor* const actor = ActorHere(c.target);
        UBioBaseComponent* const b = actor ? actor->oBioComponent : nullptr;
        if (!b || !b->IsA(UBioActorBehavior::StaticClass())) return ReplayLoud(power, fn, "its actor (or its behaviour) not here");
        if (NotOnPawn(actor, fn, power)) return;
        if (c.function == "ExitCombatStasis") {
            EndStasisHere(actor, b, "an impact's call");
        } else if (c.function == "EnterCombatStasis" && c.args.size() == 3) {
            if (!c.args[0].number) return counters::Add("casts: the host's stasis didn't take: not made", power);
            if (actor->m_bCombatStasis) return ReplayLoud(power, fn, "our stasis still on where the host's had ended (its end not here)");
            UBioActorBehavior_execEnterCombatStasis_Parms en;
            en.fDuration = c.args[1].v[0], en.bAllowDamage = c.args[2].number ? 1 : 0;
            UBioPower_execGetImpactText_Parms text;
            if (script->m_oPower) CallFunction(script->m_oPower, L"GetImpactText", &text, true);
            en.srStasisPowerText = text.ReturnValue ? text.srImpactText : 0;
            CallFunction(b, L"EnterCombatStasis", &en, true);
            if (!en.ReturnValue) return ReplayLoud(power, fn, "our EnterCombatStasis refused what the host's took");
        } else {
            return ReplayLoud(power, fn, "a native of a form not made here");
        }
        return counters::Add("casts: an effect call made (the host's result)", fn, "%s on %s", power, NameOf(actor).c_str());
    }
    if (c.returned == proto::EffectReturn::False)
        return counters::Add("casts: the host's effect call answered false: not made (the host's answer)", fn, "%s", power);
    std::wstring const wide(c.function.begin(), c.function.end());
    UFunction* const f = FindFunction(script, wide.c_str());
    if (!f) return ReplayLoud(power, fn, "no such function on our script");
    std::vector<UProperty*> const params = ParamsOf(f);
    if (params.size() != c.args.size()) return ReplayLoud(power, fn, "its arguments don't match the function's");
    std::vector<uint64_t> buffer((f->ParmsSize + 7) / 8 + 1, 0);
    BYTE* const parms = reinterpret_cast<BYTE*>(buffer.data());
    std::vector<AActor*> actors(params.size(), nullptr);
    AActor* goneCaster = nullptr;
    for (size_t i = 0; i < params.size(); ++i) {
        UProperty* const p = params[i];
        proto::EffectArg const& a = c.args[i];
        BYTE* const at = parms + p->Offset;
        switch (a.kind) {
            case proto::EffectArgKind::None: break;
            case proto::EffectArgKind::Actor: {
                AActor* actor = ActorHere(a.actor);
                if (!actor && a.actor.kind == proto::RefKind::Level && p->Name.GetName() && !strcmp(p->Name.GetName(), "oCaster"))
                    if ((goneCaster = actor = kismet::ResolveNamedActorRef(a.actor.path))) counters::Add("casts: an effect call made with its caster destroyed", fn, "%s", power);
                if (!actor) return ReplayLoud(power, fn, "an actor of its not here");
                *reinterpret_cast<AActor**>(at) = actor;
                actors[i] = actor;
                break;
            }
            case proto::EffectArgKind::DamageType: {
                UProperty* const held = FindProperty(script, a.text);
                if (!held || PropertyKind(held) != "ObjectProperty") return ReplayLoud(power, fn, "its damage type's property not on our script");
                *reinterpret_cast<UObject**>(at) = *reinterpret_cast<UObject**>(reinterpret_cast<BYTE*>(script) + held->Offset);
                break;
            }
            case proto::EffectArgKind::Float: *reinterpret_cast<float*>(at) = a.v[0]; break;
            case proto::EffectArgKind::Int:
            case proto::EffectArgKind::StringRef: *reinterpret_cast<int32_t*>(at) = a.number; break;
            case proto::EffectArgKind::Byte: *at = static_cast<BYTE>(a.number); break;
            case proto::EffectArgKind::Bool:
                if (a.number) *reinterpret_cast<DWORD*>(at) |= static_cast<UBoolProperty*>(p)->BitMask;
                break;
            case proto::EffectArgKind::Name: *reinterpret_cast<SFXName*>(at) = MakeName(a.text, a.number); break;
            case proto::EffectArgKind::Vector: std::memcpy(at, a.v, sizeof a.v); break;
        }
    }
    AActor* const on = AppliedTo(params, actors);
    if (goneCaster && on == goneCaster) return ReplayLoud(power, fn, "its actor not here");
    if (NotOnPawn(on, fn, power)) return;
    UBioPower* const mine = own && c.function == "ClearAllPowerCooldowns" ? script->m_oPower : nullptr;
    float const before = mine ? mine->m_fCooldownRemaining : 0;
    ProcessEventAny(script, f, parms);
    APawn* const caster = CasterOf(f, parms);
    APlayerController* const pc = LocalPlayerController();
    bool const playing = caster && pc && pc->Pawn == caster && net::PlayingOurCompanion();
    if (c.casterWeapon.known && !own && !playing) {
        AActor* const weapon = caster ? caster->Weapon : nullptr;
        net::WriteWeaponHeat(weapon, c.casterWeapon);
        counters::Add(weapon ? "casts: the host's caster weapon state written after its body" : "casts: the host's caster weapon state: no weapon here", fn, "%s", power);
    }
    if (mine) {
        UBioPower_execSetCooldownRemaining_Parms sr;
        sr.fCooldownRemaining = before, sr.bFireCompletionEventIfZero = 0;
        CallFunction(mine, L"SetCooldownRemaining", &sr, true);
        counters::Add("casts: our own power's cooldown put back after the host's ClearAllPowerCooldowns", power);
    }
    counters::Add("casts: an effect call made (the host's result)", fn, "%s on %s", power, NameOf(on).c_str());
}

void ReplayCalls(UBioPowerScript* script, proto::CastImpact const& m, bool own, char const* power) {
    if (m.calls.empty()) return;
    if (Without(kReplay)) return counters::Add("casts: test: the host's effect calls not made", power, "%zu", m.calls.size());
    if (!script) {
        counters::Add("casts: WARNING an impact's effect calls with its kept script gone", power, "key %u: %zu calls", m.key & proto::kCastKeyCounter, m.calls.size());
        if (g_replayLines++ < 30) Log("casts: WARNING the host's impact %u of %s: its kept script is gone, %zu effect calls not made", m.key & proto::kCastKeyCounter, power, m.calls.size());
        net::Diverged("an impact's kept script gone (casts)", ReplayPlace(power, "its kept script gone"));
        return;
    }
    g_context3 = true;
    for (proto::EffectCall const& c : m.calls) MakeCall(script, c, own, power);
    g_context3 = false;
}

void ShowImpact(proto::CastImpact const& m) {
    Shown* const r = ShownByKey(m.key);
    if (!r) {
        counters::Add("casts: an impact of a cast not shown here", "", "key %u", m.key);
        if (!m.calls.empty()) ReplayCalls(nullptr, m, false, "?");
        return;
    }
    ++r->impactsApplied;
    ReplayCalls(r->kept.Get(), m, false, r->powerName.c_str());
    if (!r->started && r->kept.Get() && !m.calls.empty())
        counters::Add("casts: a host's impact's effect calls made on the kept script of a start that didn't run", r->powerName, "key %u", r->key);
    if (!m.pictured) return;
    UBioPower* const power = r->power.Get();
    if (!power) return counters::Add("casts: an impact's picture not played: its power is gone", r->powerName);
    if (Without(kPicture)) return counters::Add("casts: test: an impact's picture not played", r->powerName);
    AActor* const impacted = ActorHere(m.impacted);
    if (!impacted && m.impacted.kind != proto::RefKind::None) counters::Add("casts: an impact's actor not here (the place alone)", r->powerName);
    UBioPower_execDoImpactVFX_Parms v;
    v.oActor = impacted, v.vLocation = Vec(m.location), v.vHitNormal = Vec(m.normal), v.pPowerInstance = nullptr;
    v.BoneName = MakeName(m.bone, m.boneNumber);
    g_ownImpactVfx = true;
    CallFunction(power, L"DoImpactVFX", &v, true);
    g_ownImpactVfx = false;
    std::string const on = impacted ? NameOf(impacted) : std::string("the place alone");
    counters::Add("casts: shown impact picture", r->powerName, "key %u of %s on %s", r->key, r->casterName.c_str(), on.c_str());
    CasterLog(r->casterName, "casts: shown %s %u of %s: the host's impact on %s at %.0f %.0f %.0f (%s, previously %u)", r->powerName.c_str(), r->key, r->casterName.c_str(), on.c_str(),
            m.location[0], m.location[1], m.location[2], m.projectile ? "its projectile's" : "its active's", m.previouslyImpacted);
}

void Apply(Edge const& e, bool replayed) {
    counters::Add("casts: applied", EdgeName(e));
    if (auto const* s = std::get_if<proto::CastStart>(&e)) return ApplyStart(*s, replayed);
    if (auto const* r = std::get_if<proto::CastRelease>(&e)) return ApplyRelease(*r);
    if (auto const* c = std::get_if<proto::CastEnd>(&e)) return ApplyEnd(*c);
    if (auto const* p = std::get_if<proto::ProjectileEnd>(&e)) return ApplyProjectileEnd(*p);
    if (auto const* i = std::get_if<proto::CastImpact>(&e)) return ShowImpact(*i);
}

void Release() {
    uint8_t world = 0;
    uint32_t pass = 0;
    bool const driven = lockstep::ReplayedPass(&world, &pass);
    while (!g_fifo.empty()) {
        Edge const e = g_fifo.front();
        bool const force = g_overCap > 0;
        if (!force && Waits(e, driven, world, pass)) break;
        if (force) --g_overCap;
        g_fifo.pop_front();
        Apply(e, driven && world == EdgeWorld(e) && pass >= EdgePass(e));
    }
}

void TickOne(Shown& r) {
    NoteOwnProjectileEnd(r);
    if (r.finished) return;
    if (!r.started && (!TryStart(r) || !r.started)) return;
    ABioPawn* const c = r.caster.Get();
    if (!c) return End(r, "its caster is gone");
    if (c->m_oBehavior && c->m_oBehavior->m_bIsDead) return End(r, "its caster died");
    if (c == OurPawn()) return End(r, "its caster became the pawn we play");
    UBioActivePower* const a = r.activeDone ? nullptr : OurActive(r);
    if (!a && !r.activeDone) {
        r.activeDone = true;
        counters::Add("casts: shown active ended by the game here", r.powerName);
    }
    if (a && a->m_ePowerState == kRelease && !r.releaseApplied && !Without(kHold)) {
        if (r.releaseOwed) GiveRelease(r, a);
        else a->m_bAnimationReadyForPowerRelease = 0;
    }
    FindProjectile(r);
    if (r.cancelAfterRelease && (r.releasedHere || r.activeDone)) return End(r, "the host's CastEnd, after our release");
    WriteCooldown(r);
}

void Tick() {
    for (size_t i = 0; i < g_shown.size(); ++i) TickOne(g_shown[i]);
    uint8_t world = 0;
    uint32_t pass = 0;
    bool const driven = lockstep::ReplayedPass(&world, &pass);
    std::erase_if(g_shown, [&](Shown& r) {
        bool const go = [&] {
        if (!r.finished) return false;
        if ((r.started || r.kept.Raw()) && !r.endArrived) return false;
        if (r.endArrived && r.projectileFollows && !r.projectileEndApplied) return false;
        if (r.impactsApplied >= r.impactsOwed) return true;
        if (driven && r.endPlaced && world == r.endWorld && pass <= r.endPass) return false;
        counters::Add("casts: a shown cast let go short of its impacts", r.powerName, "key %u of %s: %u of %u applied", r.key, r.casterName.c_str(), r.impactsApplied,
                      r.impactsOwed);
        return true;
        }();
        if (go) Unroot(r);
        return go;
    });
}

void EndAll(char const* why) {
    for (Shown& r : g_shown) {
        if (!r.started) r.finished = true;
        else End(r, why);
        DestroyProjectile(r, why);
        Unroot(r);
    }
    g_shown.clear();
    g_fifo.clear(), g_overCap = 0;
}

void ClientFrameStart() {
    if (net::HostWithPartner()) return;
    if (!net::ClientInSession()) {
        if (!g_shown.empty() || !g_fifo.empty()) {
            counters::Add("casts: shown casts ended at the session's end", "", "%zu shown, %zu edges held", g_shown.size(), g_fifo.size());
            EndAll("the session's end");
        }
        return;
    }
    Release();
    Tick();
}

using PartnerEdge = std::variant<proto::CastStart, proto::CastRelease, proto::CastEnd, proto::ProjectileEnd, proto::CastHit>;
std::deque<PartnerEdge> g_partner;
bool g_refuseAll = false;
unsigned g_refuseDelayMs = 0;
struct LateRefusal {
    uint32_t key = 0;
    std::string power;
    uint64_t dueMs = 0;
};
std::vector<LateRefusal> g_lateRefusals;
bool g_applyingPartnerHit = false;

char const* RefusalName(proto::CastRefusal r) {
    static char const* const names[] = {"none", "our copy is gone", "our copy is dead", "our copy is given back", "the power is missing on our copy",
                                        "our copy's start refused it", "Shepard's heal power cools", "no medi-gel", "nobody hurt", "the heal can't be cast",
                                        "our save for player 2 being taken", "the game over"};
    static_assert(std::size(names) == static_cast<size_t>(proto::CastRefusal::GameOver) + 1, "a name for each refusal");
    return names[static_cast<unsigned>(r) < std::size(names) ? static_cast<unsigned>(r) : 0];
}

void SendRefusal(uint32_t key, proto::CastRefusal why, ABioPawn* copy, UBioPower* power, std::string const& powerName, bool relayed) {
    proto::CastEnd m{};
    m.key = key, m.refused = why;
    Stamp(m.kismetWorld, m.pass);
    if (power) m.cooldownRemaining = power->m_fCooldownRemaining, m.cooldownTotal = power->m_fTotalCooldownTime;
    net::SendCastToOwner(m);
    if (relayed) net::RelayCast(m);
    counters::Add("casts host: player 2's cast refused", powerName, "key %u: %s", key & proto::kCastKeyCounter, RefusalName(why));
    static unsigned lines = 0;
    if (lines++ < 30) {
        UBioPawnBehavior* const b = copy ? copy->m_oBehavior : nullptr;
        Log("casts host: player 2's %s %u refused: %s (our copy %s: slot %s, port arms %d, abilities ALL %d Queue %d Powers %d; its power enabled %d, "
            "suppressed %d, cooldown %.2f)",
            powerName.c_str(), key & proto::kCastKeyCounter, RefusalName(why), copy ? NameOf(copy).c_str() : "None",
            b ? FullName(b->m_oCurrentModalActive).c_str() : "-", copy ? static_cast<int>(copy->bInPortArms) : -1, b ? b->m_nALLEnabled : -1,
            b ? b->m_nQueueEnabled : -1, b ? b->m_nPowersEnabled : -1, power ? power->m_nEnabled : -1, power ? power->m_nSuppressedCount : -1,
            power ? power->m_fCooldownRemaining : 0.0f);
    }
}

void HostApplyStart(proto::CastStart const& m) {
    AActor* const ca = ActorHere(m.caster);
    ABioPawn* const copy = ca && ca->IsA(g_bioPawn) ? static_cast<ABioPawn*>(ca) : nullptr;
    UBioPower* power = nullptr;
    int const index = copy ? PowerIndex(copy, m.power, &power) : -1;
    bool const heal = copy && medigel::IsHostHeal(m.power);
    int const slot = proto::CastKeySlot(m.key);
    proto::CastRefusal why = proto::CastRefusal::None;
    if (!copy) why = proto::CastRefusal::CopyGone;
    else if (net::PartnerDrivenPawn(slot) != copy) why = proto::CastRefusal::CopyGivenBack;
    else if (copy->m_oBehavior && copy->m_oBehavior->m_bIsDead) why = proto::CastRefusal::CopyDead;
    else if (index < 0 && !heal) why = proto::CastRefusal::PowerMissing;
    else if (g_refuseAll) why = proto::CastRefusal::StartRefused;
    if (why == proto::CastRefusal::StartRefused && g_refuseDelayMs)
        return g_lateRefusals.push_back({m.key, m.power, GetTickCount64() + g_refuseDelayMs});
    if (why != proto::CastRefusal::None) return SendRefusal(m.key, why, copy, power, m.power, false);
    for (Shown& old : g_shown)
        if (!old.finished && old.caster.Is(copy)) {
            if (!old.started) Drop(old, "a new cast of player 2's");
            else End(old, "a new cast of player 2's");
        }
    Shown r;
    r.hostSide = true, r.heal = heal, r.key = m.key, r.caster = copy, r.power = power, r.index = index, r.powerName = m.power, r.casterName = NameOf(copy);
    r.slot = slot;
    if (AActor* const t = ActorHere(m.target)) r.target = t;
    else if (m.target.kind != proto::RefKind::None) counters::Add("casts host: player 2's target not here (the location form)", m.power);
    std::memcpy(r.location, m.location, sizeof r.location);
    {
        proto::CastStart relay = m;
        Stamp(relay.kismetWorld, relay.pass);
        r.relayed = net::RelayCast(relay);
        if (r.relayed) counters::Add("casts host: a player's cast relayed to the other player", m.power, "key %u of slot %d", m.key & proto::kCastKeyCounter, slot);
    }
    g_shown.push_back(std::move(r));
    Shown& n = g_shown.back();
    TryStart(n);
    if (n.finished && !n.started) {
        n.hostEndSent = true;
        SendRefusal(n.key, n.refusal != proto::CastRefusal::None ? n.refusal : proto::CastRefusal::StartRefused, copy, n.power.Get(), m.power, n.relayed);
    } else if (!n.started) {
        counters::Add(n.heal ? "casts host: player 2's heal waits (medigel.cpp's hold)" : "casts host: player 2's cast waits for our copy's slot (a weapon switch)",
                      m.power);
    }
}

void ApplyHit(Shown& r, proto::CastHit const& m) {
    ++r.hitsApplied;
    if (Without(kHits)) return counters::Add("casts host: test: player 2's hit not applied", r.powerName);
    ABioPawn* const copy = r.caster.Get();
    UBioPowerScript* const script = r.script.Get();
    UBioPower* const power = r.power.Get();
    AActor* const impacted = ActorHere(m.impacted);
    if (!copy || !script || !power) return counters::Add("casts host: player 2's hit dropped: its cast is gone here", r.powerName);
    if (!impacted) return counters::Add("casts host: player 2's hit on an actor not here", r.powerName);
    UBioActivePower* const a = r.active.Get();
    UBioPowerScript_eventOnImpact_Parms p;
    p.oCaster = copy, p.fCasterStability = a ? a->m_fCasterStability : 1.0f, p.oImpacted = impacted, p.nPreviouslyImpacted = static_cast<int>(m.previouslyImpacted);
    g_applyingPartnerHit = true;
    g_partnerRecorded = {};
    CallFunction(script, L"OnImpact", &p, true);
    g_applyingPartnerHit = false;
    bool const took = p.ReturnValue != 0;
    {
        proto::CastImpact ci{};
        ci.key = r.key;
        net::DescribeActorRef(impacted, ci.impacted);
        ci.previouslyImpacted = m.previouslyImpacted, ci.result = took, ci.projectile = m.projectile;
        ci.pictured = took && m.hasPlace;
        if (ci.pictured) {
            std::memcpy(ci.location, m.location, sizeof ci.location), std::memcpy(ci.normal, m.normal, sizeof ci.normal);
            ci.bone = m.bone, ci.boneNumber = m.boneNumber;
        }
        if (!g_partnerRecorded.known) counters::Add("casts host: WARNING our OnImpact of player 2's hit not recorded", r.powerName);
        ci.calls = std::move(g_partnerRecorded.calls);
        g_partnerRecorded = {};
        bool const sent = net::StampCastImpact(ci);
        if (sent) ++r.impactsStamped;
        counters::Add(sent ? "casts host: player 2's impact stamped" : "casts host: player 2's impact not stamped (no stream)", r.powerName, "key %u on %s: %s, %zu calls",
                      r.key & proto::kCastKeyCounter, NameOf(impacted).c_str(), took ? "true" : "false", ci.calls.size());
    }
    FVector const location = m.hasPlace ? Vec(m.location) : impacted->Location;
    if (Without(kTail)) {
        counters::Add("casts host: test: player 2's hit's tail not played", r.powerName);
    } else if (took) {
        UBioPower_execGetImpactNoise_Parms gn;
        CallFunction(power, L"GetImpactNoise", &gn, true);
        AActor_execMakeNoiseAt_Parms mn;
        mn.Loudness = gn.ReturnValue, mn.vLoc = location, mn.NoiseType = SFXName("PowerImpact", 0), mn.bDampenNoise = 0;
        CallFunction(copy, L"MakeNoiseAt", &mn, true);
        UBioPower_execDoImpactVFX_Parms v;
        v.oActor = impacted, v.vLocation = location, v.vHitNormal = Vec(m.normal), v.pPowerInstance = nullptr;
        v.BoneName = MakeName(m.bone, m.boneNumber);
        g_ownImpactVfx = true;
        CallFunction(power, L"DoImpactVFX", &v, true);
        g_ownImpactVfx = false;
        counters::Add("casts host: player 2's hit's tail played (noise, picture)", r.powerName);
    }
    if (!Without(kTail) && (took || m.projectile) && impacted->oBioComponent && impacted->oBioComponent->IsA(UBioActorBehavior::StaticClass())) {
        UBioActorBehavior_execGenerateOnCastAt_Parms ca;
        ca.oAttacker = copy->m_oBehavior, ca.nPower = power->m_nmPower;
        CallFunction(impacted->oBioComponent, L"GenerateOnCastAt", &ca, true);
    }
    counters::Add(took ? "casts host: player 2's hit applied (true)" : "casts host: player 2's hit applied (false)", r.powerName, "key %u on %s",
                  r.key & proto::kCastKeyCounter, NameOf(impacted).c_str());
    CasterLog(r.casterName, "casts host: player 2's %s %u hit %s: its OnImpact here returned %d%s", r.powerName.c_str(), r.key & proto::kCastKeyCounter, NameOf(impacted).c_str(),
            took ? 1 : 0, m.projectile ? " (its projectile's)" : "");
}

void HostApplyPartner(PartnerEdge const& e) {
    if (auto const* s = std::get_if<proto::CastStart>(&e)) return HostApplyStart(*s);
    uint32_t const key = std::visit([](auto const& m) { return m.key; }, e);
    Shown* const r = ShownByKey(key);
    if (!r || !r->hostSide) return counters::Add("casts host: an edge of player 2's not held here", std::visit([](auto const& m) {
                                                    using M = std::decay_t<decltype(m)>;
                                                    return std::is_same_v<M, proto::CastRelease> ? "CastRelease" : std::is_same_v<M, proto::CastEnd> ? "CastEnd"
                                                         : std::is_same_v<M, proto::ProjectileEnd> ? "ProjectileEnd" : "CastHit";
                                                }, e));
    if (auto const* rel = std::get_if<proto::CastRelease>(&e)) {
        if (r->relayed) {
            proto::CastRelease m = *rel;
            Stamp(m.kismetWorld, m.pass);
            net::RelayCast(m);
        }
        return ApplyRelease(*rel);
    }
    if (auto const* end = std::get_if<proto::CastEnd>(&e)) return ApplyEnd(*end);
    if (auto const* pe = std::get_if<proto::ProjectileEnd>(&e)) {
        std::memcpy(r->projectileAt, pe->location, sizeof r->projectileAt), std::memcpy(r->projectileNormal, pe->normal, sizeof r->projectileNormal);
        ApplyProjectileEnd(*pe);
        r->partnerProjectileEnd = true;
        return;
    }
    if (auto const* hit = std::get_if<proto::CastHit>(&e)) {
        if (r->hits.empty() && HitsMayGo(*r)) return ApplyHit(*r, *hit);
        r->hits.push_back(*hit);
        counters::Add("casts host: player 2's hit held for our copy's release", r->powerName);
    }
}

void ApplyHeldHits(Shown& r) {
    if (r.hits.empty() || !HitsMayGo(r)) return;
    std::vector<proto::CastHit> const held = std::move(r.hits);
    r.hits.clear();
    for (proto::CastHit const& h : held) ApplyHit(r, h);
}

void HostPartnerFrameStart() {
    if (!net::HostWithPartner()) {
        g_partner.clear();
        return;
    }
    for (Shown& r : g_shown)
        if (r.hostSide && !r.finished) ApplyHeldHits(r);
    std::erase_if(g_lateRefusals, [](LateRefusal const& l) {
        if (GetTickCount64() < l.dueMs) return false;
        SendRefusal(l.key, proto::CastRefusal::StartRefused, nullptr, nullptr, l.power, false);
        return true;
    });
    while (!g_partner.empty()) {
        PartnerEdge const e = g_partner.front();
        g_partner.pop_front();
        HostApplyPartner(e);
    }
    for (size_t i = 0; i < g_shown.size(); ++i) {
        Shown& r = g_shown[i];
        if (!r.hostSide) continue;
        if (!r.finished) {
            ABioPawn* const c = r.caster.Get();
            if (c && net::PartnerDrivenPawn(r.slot) != c) {
                if (r.started) End(r, "our copy given back (a scene, spectating, a squad change, a disconnect)");
                else {
                    Drop(r, "our copy given back before its start");
                    r.hostEndSent = true;
                    SendRefusal(r.key, proto::CastRefusal::CopyGivenBack, c, r.power.Get(), r.powerName, r.relayed);
                }
            }
        }
        if (r.releasedHere) WriteCooldown(r);
        ApplyHeldHits(r);
        TickOne(r);
        if (r.finished && !r.hits.empty()) {
            counters::Add("casts host: player 2's hits dropped: its cast ended before our release", r.powerName, "%zu", r.hits.size());
            r.hits.clear();
        }
        if (r.finished && !r.hostEndSent && !r.started) {
            r.hostEndSent = true;
            SendRefusal(r.key, r.refusal != proto::CastRefusal::None ? r.refusal : proto::CastRefusal::StartRefused, r.caster.Get(), r.power.Get(), r.powerName,
                        r.relayed);
        }
        if (r.finished && !r.hostEndSent) {
            r.hostEndSent = true;
            proto::CastEnd m{};
            m.key = r.key, m.released = r.releasedHere, m.projectileFollows = r.endArrived && r.projectileFollows && !r.partnerProjectileEnd;
            m.impacts = r.impactsStamped;
            Stamp(m.kismetWorld, m.pass);
            net::SendCastToOwner(m);
            if (r.relayed) {
                proto::CastEnd relay = m;
                relay.projectileFollows = r.endArrived && r.projectileFollows;
                net::RelayCast(relay);
            }
            counters::Add("casts host: sent our end of player 2's cast", r.powerName, "key %u", r.key & proto::kCastKeyCounter);
        }
        if (r.hostEndSent && r.partnerProjectileEnd && !r.hostProjectileEndSent) {
            r.hostProjectileEndSent = true;
            proto::ProjectileEnd m{};
            m.key = r.key, m.impacts = r.impactsStamped;
            std::memcpy(m.location, r.projectileAt, sizeof m.location), std::memcpy(m.normal, r.projectileNormal, sizeof m.normal);
            Stamp(m.kismetWorld, m.pass);
            net::SendCastToOwner(m);
            if (r.relayed) net::RelayCast(m);
        }
    }
    std::erase_if(g_shown, [](Shown& r) {
        bool const go = r.hostSide && r.hostEndSent && (!r.endArrived || !r.projectileFollows || r.hostProjectileEndSent);
        if (go) Unroot(r);
        return go;
    });
}

std::vector<std::variant<proto::CastEnd, proto::ProjectileEnd>> g_answers;

void ApplyAnswer(proto::CastEnd const& m) {
    HostCast* h = nullptr;
    for (HostCast& c : g_host)
        if (c.own && c.key == m.key) h = &c;
    if (!h) return counters::Add("casts: the host's end of a cast of ours not kept here");
    h->hostEnded = true, h->hostProjectileFollows = m.projectileFollows;
    h->impactsOwed = m.impacts > h->impactsOwed ? m.impacts : h->impactsOwed;
    h->endPlaced = true, h->endWorld = m.kismetWorld, h->endPass = m.pass;
    if (m.refused == proto::CastRefusal::None) return;
    UBioPowerScript* const s = h->script.Held();
    bool const ownCancel = h->ended && !h->released;
    ABioPawn* const me = OurPawn() && OurPawn()->IsA(g_bioPawn) ? static_cast<ABioPawn*>(OurPawn()) : nullptr;
    UBioActive* const modal = me && me->m_oBehavior ? me->m_oBehavior->m_oCurrentModalActive : nullptr;
    if (!h->released && s && modal && modal->IsA(g_activePower) && static_cast<UBioActivePower*>(modal)->m_oPowerScript == s)
        casts::EndModalActive(me, "our cast's refusal");
    if (UBioPower* const power = s && !h->heal ? s->m_oPower : nullptr) {
        UBioPower_execSetCooldownRemaining_Parms sr;
        sr.fCooldownRemaining = m.cooldownRemaining, sr.bFireCompletionEventIfZero = 1;
        CallFunction(power, L"SetCooldownRemaining", &sr, true);
        UBioPower_execSetTotalCooldownTime_Parms st;
        st.fTotalCooldown = m.cooldownTotal;
        CallFunction(power, L"SetTotalCooldownTime", &st, true);
    }
    if (h->heal && ownCancel) Log("casts: our heal %u refused after our own cancel: no note", m.key & proto::kCastKeyCounter);
    else if (h->heal) medigel::OurHealRefused(m.refused, m.cooldownRemaining);
    else notice::HeardRefusal(notice::GameNo::Silent, "our power: the host refused its cast");
    counters::Add("casts: our cast refused by the host", h->power, "key %u: %s", m.key & proto::kCastKeyCounter, RefusalName(m.refused));
    Log("casts: our %s %u refused by the host: %s (its cooldown %.2f of %.2f)", h->power.c_str(), m.key & proto::kCastKeyCounter, RefusalName(m.refused),
        m.cooldownRemaining, m.cooldownTotal);
}

void ClientAnswersFrameStart() {
    for (auto const& a : g_answers) {
        if (auto const* e = std::get_if<proto::CastEnd>(&a)) ApplyAnswer(*e);
        else if (auto const* p = std::get_if<proto::ProjectileEnd>(&a))
            for (HostCast& c : g_host)
                if (c.own && c.key == p->key) {
                    c.hostProjectileEnded = true;
                    c.impactsOwed = p->impacts > c.impactsOwed ? p->impacts : c.impactsOwed;
                    c.endPlaced = true, c.endWorld = p->kismetWorld, c.endPass = p->pass;
                }
    }
    g_answers.clear();
}

uintptr_t EndHook(void* self, uintptr_t rdx, uintptr_t r8, uintptr_t r9) {
    loaderguard::Frame guard;
    auto* const a = static_cast<UBioActivePower*>(self);
    if (g_watch && a) ++g_ends, WatchLine("END", a, "");
    if (a && !g_host.empty()) HostEnd(a);
    for (Shown& r : g_shown)
        if (a && r.started && !r.activeDone && r.active.Is(a) && a->m_oPowerScript == r.script.Raw()) r.activeDone = true;
    uintptr_t const result = reinterpret_cast<SlotFn>(g_slots[kEnd].original)(self, rdx, r8, r9);
    if (a && !g_marks.empty()) PutBackMarks(a, nullptr);
    return result;
}

uintptr_t CancelHook(void* self, uintptr_t only, uintptr_t r8, uintptr_t r9) {
    loaderguard::Frame guard;
    auto* const a = static_cast<UBioActivePower*>(self);
    if (g_watch && a) ++g_cancels, WatchLine("CANCEL", a, (only & 0xffffffffu) ? ", only if casting" : ", any state");
    uintptr_t const result = reinterpret_cast<SlotFn>(g_slots[kCancel].original)(self, only, r8, r9);
    if (a && !g_host.empty() && a->m_ePowerState == kFinished && a->m_oPowerScript)
        if (HostCast const* const h = HostCastOf(a->m_oPowerScript); h && h->own && !h->released && !h->ended && !h->endOwed) HostEnd(a);
    return result;
}

uintptr_t ReleaseHook(void* self, uintptr_t rdx, uintptr_t r8, uintptr_t r9) {
    loaderguard::Frame guard;
    auto* const a = static_cast<UBioActivePower*>(self);
    bool const heal = medigel::NotedRelease(a);
    UBioPower* const power = heal ? a->m_oPower : nullptr;
    size_t shown = g_shown.size();
    for (size_t i = 0; a && i < g_shown.size(); ++i)
        if (g_shown[i].started && !g_shown[i].finished && g_shown[i].active.Is(a) && a->m_oPowerScript == g_shown[i].script.Raw()) shown = i;
    uintptr_t const result = reinterpret_cast<SlotFn>(g_slots[kReleaseSlot].original)(self, rdx, r8, r9);
    if (heal) medigel::Released(a, power);
    if (shown < g_shown.size() && !g_shown[shown].releasedHere) {
        Shown& r = g_shown[shown];
        r.releasedHere = true, r.releasedAt = WorldTime(a->m_oCaster);
        counters::Add("casts: shown release", r.powerName, "key %u of %s", r.key, r.casterName.c_str());
        if (!r.releaseApplied) counters::Add("casts: shown release by its own notify", r.powerName, "key %u of %s", r.key, r.casterName.c_str());
        if (r.hostSide)
            CasterLog(r.casterName, "casts host: player 2's %s %u on our copy %s released (%s)", r.powerName.c_str(), r.key & proto::kCastKeyCounter, r.casterName.c_str(),
                r.releaseApplied ? "at player 2's CastRelease" : "by its own notify");
        else CasterLog(r.casterName, "casts: shown %s %u of %s released (%s)", r.powerName.c_str(), r.key, r.casterName.c_str(),
                r.releaseApplied ? "at the host's CastRelease" : "by its own notify");
    }
    return result;
}

uintptr_t ImpactVfxHook(void* self, uintptr_t actor, uintptr_t location, uintptr_t normal, uintptr_t instance, uintptr_t bone) {
    loaderguard::Frame guard;
    if (!g_ownImpactVfx && actor && (net::HostWithPartner() || (net::ClientInSession() && !g_host.empty())))
        HostImpact(reinterpret_cast<AActor*>(actor), reinterpret_cast<FVector const*>(location), reinterpret_cast<FVector const*>(normal), instance, bone);
    return reinterpret_cast<ImpactVfxFn>(g_slots[kImpactVfx].original)(self, actor, location, normal, instance, bone);
}

uintptr_t GrenadeStartHook(void* self, uintptr_t rdx, uintptr_t r8, uintptr_t r9) {
    loaderguard::Frame guard;
    auto* const a = static_cast<UBioActiveGrenade*>(self);
    grenades::BeforeStart(a);
    uintptr_t const result = reinterpret_cast<SlotFn>(g_slots[kGrenadeStart].original)(self, rdx, r8, r9);
    grenades::AfterStart(a, (result & 0xffffffffu) != 0);
    return result;
}
uintptr_t GrenadeEndHook(void* self, uintptr_t rdx, uintptr_t r8, uintptr_t r9) {
    loaderguard::Frame guard;
    uintptr_t const result = reinterpret_cast<SlotFn>(g_slots[kGrenadeEnd].original)(self, rdx, r8, r9);
    grenades::AfterEnd(static_cast<UBioActiveGrenade*>(self), (result & 0xffffffffu) != 0);
    return result;
}

void RecordStasisEnd(APawn* pawn, bool count) {
    proto::StatusPut m{};
    net::DescribeActorRef(pawn, m.target);
    if (m.target.kind == proto::RefKind::None) return counters::Add("casts host: a stasis's end on a pawn player 2 can't name (gone), not sent");
    m.removed = true, m.stasis = true;
    if (!net::StampStatus(m)) return counters::Add("casts host: a stasis's end between worlds (no pass stream position), not sent");
    counters::Add("casts host: a stasis's end sent", count ? "its count ran out" : "a call outside an impact's record");
    if (g_stasisLines++ < 30) Log("casts host: the stasis on %s ended here (%s): sent", NameOf(pawn).c_str(), count ? "its count ran out" : "a call outside an impact's record");
}

uintptr_t StasisExitHook(void* self, uintptr_t rdx, uintptr_t r8, uintptr_t r9) {
    loaderguard::Frame guard;
    auto* const b = static_cast<UBioBaseComponent*>(self);
    AActor* const actor = b ? b->Owner : nullptr;
    APawn* const pawn = actor && actor->IsA(APawn::StaticClass()) ? static_cast<APawn*>(actor) : nullptr;
    bool const was = pawn && pawn->m_bCombatStasis;
    uintptr_t const at = reinterpret_cast<uintptr_t>(_ReturnAddress()) - Base();
    bool const count = std::find(std::begin(kStasisTickReturns), std::end(kStasisTickReturns), at) != std::end(kStasisTickReturns);
    if (was && !g_stasisEndOurs && net::ClientInSession()) {
        if (count) {
            pawn->m_fCombatStasisTime = 0;
            auto it = g_stasisHolds.find(pawn);
            if (it == g_stasisHolds.end() || it->second.pawn.Held() != pawn) {
                g_stasisHolds[pawn] = {pawn, GetTickCount64()};
                counters::Add("casts: a stasis's count ran out here, held (its end is the host's)");
                if (g_stasisLines++ < 30) Log("casts: the host's stasis on %s ran out here: held at 0 s until the host's end", NameOf(pawn).c_str());
            }
        } else {
            counters::Add("casts: our own end of a stasis not made (the host's record brings it)", "", "rva 0x%llx on %s", static_cast<unsigned long long>(at),
                          NameOf(pawn).c_str());
        }
        return 0;
    }
    uintptr_t const result = reinterpret_cast<SlotFn>(g_slots[kStasisExit].original)(self, rdx, r8, r9);
    if (was && !pawn->m_bCombatStasis && !net::ClientInSession() && !g_exitInImpact && net::HostPartnerInOurWorld()) RecordStasisEnd(pawn, count);
    return result;
}

bool g_answering = false;
UBioPower* g_answeringPower = nullptr;

template <class M>
void Hold(M const& m) {
    if (g_fifo.size() >= kHeldEdges) {
        ++g_overCap;
        static unsigned logged = 0;
        if (logged++ < 20) Log("casts: WARNING %zu of the host's cast edges waiting for our replay: the oldest applied at our next frame start", g_fifo.size());
    }
    g_fifo.emplace_back(m);
}

}

void EndModalActive(ABioPawn* caster, char const* why) {
    UBioPawnBehavior* const b = caster ? caster->m_oBehavior : nullptr;
    UBioActive* const modal = b ? b->m_oCurrentModalActive : nullptr;
    if (!modal) return;
    bool const power = modal->IsA(UBioActivePower::StaticClass());
    CancelActive(caster);
    if (!power) return;
    int const reset = animbranch::ResetPowerNodes(caster);
    counters::Add("casts: our end of a power", why, "%s: %d power nodes reset", FullName(caster).c_str(), reset);
    if (!b->m_bIsDead) animbranch::WatchPowerAfter(why, caster, true);
}

uint32_t OwnCastKey(UObject* script) {
    HostCast const* const h = script ? HostCastOf(script) : nullptr;
    return h && h->own ? h->key & proto::kCastKeyCounter : 0;
}

uint32_t NewHostKey() {
    static uint32_t last = 0;
    last = (last + 1) & proto::kCastKeyCounter;
    if (!last) last = 1;
    return last;
}

bool Install() {
    if (g_installed) return true;
    for (Slot const& s : g_slots)
        if (reinterpret_cast<uintptr_t>(*SlotAddress(s)) != Base() + s.rva)
            return Log("casts: WARNING %s isn't this build's function (another module's wrap?): no slot wrapped", s.name), false;
    if (!loaderguard::Available()) return Log("casts: no loader guard: no slot wrapped"), false;
    g_powerScript = UBioPowerScript::StaticClass();
    g_linePowerProjectile = ABioLinePowerProjectile::StaticClass();
    g_activePower = UBioActivePower::StaticClass();
    g_bioPawn = ABioPawn::StaticClass();
    if (!g_powerScript || !g_linePowerProjectile || !g_activePower || !g_bioPawn) return Log("casts: WARNING a power class not found: no slot wrapped"), false;
    for (size_t i = 0; i < std::size(g_slots); ++i) {
        Slot& s = g_slots[i];
        s.original = reinterpret_cast<void*>(Base() + s.rva);
        if (!PatchSlot(SlotAddress(s), s.hook)) {
            Log("casts: WARNING %s couldn't be written: the slots wrapped so far given back", s.name);
            for (size_t j = 0; j < i; ++j) PatchSlot(SlotAddress(g_slots[j]), g_slots[j].original);
            return false;
        }
    }
    struct {
        wrap::Wrapped* w;
        wrap::NativeFn fn;
    } const natives[] = {{&g_enterStasis, &EnterStasisWrapper}, {&g_exitStasis, &ExitStasisWrapper}, {&g_setCooldown, &SetCooldownWrapper},
                         {&g_isHuman, &HumanWrapper}};
    for (auto const& n : natives)
        if (!wrap::Wrap(*n.w, n.fn) || wrap::IndexMissed(*n.w)) {
            Log("casts: WARNING %s not wrapped: the natives part B needs (the effect calls' record, B5's IsHumanControlled) unwrapped; no slot wrapped", ToUtf8(n.w->name).c_str());
            for (auto const& u : natives) wrap::Unwrap(*u.w);
            for (Slot const& sl : g_slots) PatchSlot(SlotAddress(sl), sl.original);
            return false;
        }
    g_installed = true;
    Log("casts: the powers' slots wrapped: BioActivePower's end (+0x2e8), CancelPower (+0x310), EndReleasePhase (+0x340); BioPower's DoImpactVFX (+0x3e0); "
        "BioActiveGrenade's start (+0x2d8) and end (+0x2e8); the natives EnterCombatStasis, ExitCombatStasis, SetCooldownRemaining and IsHumanControlled");
    return true;
}

void Uninstall() {
    if (!g_shown.empty() || !g_fifo.empty()) EndAll("the module's unload");
    for (Shown& r : g_shown) Unroot(r);
    for (HostCast& h : g_host) Unroot(h);
    g_host.clear(), g_hostOwed.clear(), g_projectileOwed.clear();
    g_impacts.clear();
    g_partner.clear(), g_answers.clear();
    for (Mark const& m : g_marks)
        if (UBioActivePower* const a = m.active.Get()) a->m_bSkipPowerCooldown = m.skip ? 1 : 0, a->m_fMaxWaitTimeForAnimation = m.maxWait;
    g_marks.clear();
    if (g_installed) {
        wrap::Unwrap(g_enterStasis), wrap::Unwrap(g_exitStasis), wrap::Unwrap(g_setCooldown), wrap::Unwrap(g_isHuman);
        for (Slot const& s : g_slots) {
            if (*SlotAddress(s) == s.hook) PatchSlot(SlotAddress(s), s.original);
            else Log("casts: WARNING %s isn't our wrap any more: left as it is", s.name);
        }
        g_installed = false;
    }
    g_watch = false;
}

CoverStartAnswer::CoverStartAnswer(ABioPawn* caster) {
    if (!caster || Without(kCover)) return;
    bool const player = caster->Controller && caster->Controller->IsA(APlayerController::StaticClass());
    if (player || !caster->bInCover || caster->eCoverState != 1) return;
    pawn_ = caster, was_ = caster->eCoverState;
    caster->eCoverState = 4;
    counters::Add("casts: the cover answer written around a start", NameOf(caster));
}
CoverStartAnswer::~CoverStartAnswer() {
    if (pawn_) pawn_->eCoverState = was_;
}

void RefusePartnerStart(proto::CastStart const& m) {
    SendRefusal(m.key, proto::CastRefusal::CopyGivenBack, nullptr, nullptr, m.power, false);
}

void OrdersApplied(ABioPawn* companion, SFXName power) {
    char const* const name = power.GetName();
    if (!companion || !name || !strcmp(name, "None") || !net::ClientInSession()) return;
    UBioPawnBehavior* const b = companion->m_oBehavior;
    UBioActive* const modal = b ? b->m_oCurrentModalActive : nullptr;
    if (modal && modal->IsA(g_activePower)) {
        UBioPower* const p = static_cast<UBioActivePower*>(modal)->m_oPower;
        if (p && p->m_nmPower.GetName() && !strcmp(p->m_nmPower.GetName(), name)) return;
    }
    UBioPower* p = nullptr;
    if (PowerIndex(companion, name, &p) < 0) return;
    bool const portArms = companion->bInPortArms != 0;
    counters::Add("casts: our order started no cast", name, "port arms %d (enabled %d), cover %u, abilities ALL %d Queue %d Powers %d, power enabled %d "
                  "suppressed %d cooldown %.2f, slot %s", portArms ? 1 : 0, companion->bPortArmsEnabled ? 1 : 0, static_cast<unsigned>(companion->eCoverState),
                  b ? b->m_nALLEnabled : -1, b ? b->m_nQueueEnabled : -1, b ? b->m_nPowersEnabled : -1, p ? p->m_nEnabled : -1,
                  p ? p->m_nSuppressedCount : -1, p ? p->m_fCooldownRemaining : 0.0f, modal ? NameOf(modal).c_str() : "None");
    static unsigned lines = 0;
    if (lines++ < 30)
        Log("casts: our order of %s started no cast: port arms %d (enabled %d), cover state %u, abilities ALL %d Queue %d Powers %d; the power enabled %d, "
            "suppressed %d, cooldown %.2f; the slot %s",
            name, portArms ? 1 : 0, companion->bPortArmsEnabled ? 1 : 0, static_cast<unsigned>(companion->eCoverState), b ? b->m_nALLEnabled : -1,
            b ? b->m_nQueueEnabled : -1, b ? b->m_nPowersEnabled : -1, p ? p->m_nEnabled : -1, p ? p->m_nSuppressedCount : -1,
            p ? p->m_fCooldownRemaining : 0.0f, modal ? FullName(modal).c_str() : "None");
    if (portArms) notice::GameRefusal(notice::GameNo::Silent, "our power: the game's start refused it in port arms");
}

namespace {
FMemberData const* SlotOf(ABioPawn const* companion) {
    if (!companion || !companion->m_oBehavior || !net::ClientInSession()) return nullptr;
    UObject* const held = companion->m_oBehavior->Squad;
    auto* const squad = held && held->IsA(ABioBaseSquad::StaticClass()) ? static_cast<ABioBaseSquad*>(held) : nullptr;
    for (int i = 0; squad && i < static_cast<int>(squad->Members.Count()); ++i)
        if (squad->Members.GetData()[i].SquadMember == companion) return &squad->Members.GetData()[i];
    return nullptr;
}
}

PowerOrder OrderNow(ABioPawn* companion) {
    FMemberData const* const m = SlotOf(companion);
    if (!m) return {};
    PowerOrder o{true, 0, {m->vTarget.X, m->vTarget.Y, m->vTarget.Z}};
    static_assert(sizeof m->nmPower == sizeof o.power);
    memcpy(&o.power, &m->nmPower, sizeof o.power);
    return o;
}

void OrderTaken(ABioPawn* companion, PowerOrder const& before) {
    static unsigned lines = 0;
    FMemberData const* const slot = SlotOf(companion);
    if (!slot || !before.slot || lines >= 200) return;
    FMemberData const& m = *slot;
    PowerOrder const now = OrderNow(companion);
    if (now.power == before.power && !memcmp(now.point, before.point, sizeof now.point)) return;
    APlayerController* const pc = LocalPlayerController();
    if (!pc || !pc->PlayerCamera) return;
    FTPOV const& view = pc->PlayerCamera->CameraCache.POV;
    ++lines;
    AActor* const target = companion->m_oBehavior->m_oCurrentTarget;
    UBioActive* const modal = companion->m_oBehavior->m_oCurrentModalActive;
    Log("casts: our order taken: %s, its target %s, its point %.0f %.0f %.0f; our view from %.0f %.0f %.0f at pitch %d yaw %d; the modal slot %s",
        m.nmPower.GetName(), target ? NameOf(target).c_str() : "None", m.vTarget.X, m.vTarget.Y, m.vTarget.Z, view.Location.X, view.Location.Y,
        view.Location.Z, view.Rotation.Pitch, view.Rotation.Yaw, modal ? NameOf(modal).c_str() : "None");
}

UBioActivePower* AnsweredStart(ABioPawn* caster, UBioPower* power, int index) {
    UBioPawnBehavior* const b = caster->m_oBehavior;
    b->m_nCurrentPowerIndex = index;
    ABioPlayerSquad* const squad = b->Squad && b->Squad->IsA(ABioPlayerSquad::StaticClass()) ? static_cast<ABioPlayerSquad*>(b->Squad) : nullptr;
    bool const combatWas = squad && squad->m_bCombatEnabled;
    int const powersEnabled = b->m_nPowersEnabled, queueEnabled = b->m_nQueueEnabled, allEnabled = b->m_nALLEnabled;
    int const enabled = power->m_nEnabled, suppressed = power->m_nSuppressedCount;
    unsigned char const resourceType = power->m_eRequiredResourceType;
    if (squad && !combatWas) squad->m_bCombatEnabled = 1;
    if (b->m_nPowersEnabled <= 0) b->m_nPowersEnabled = 1;
    if (b->m_nQueueEnabled <= 0) b->m_nQueueEnabled = 1;
    if (b->m_nALLEnabled <= 0) b->m_nALLEnabled = 1;
    if (power->m_nEnabled <= 0) power->m_nEnabled = 1;
    power->m_nSuppressedCount = 0;
    power->m_eRequiredResourceType = 9;
    g_answering = true, g_answeringPower = power;
    UBioPawnBehavior_execAcquireActive_Parms aa;
    aa.clsActive = UBioActivePower::StaticClass();
    aa.bAutoStartActive = 1;
    {
        CoverStartAnswer const cover(caster);
        CallFunction(b, L"AcquireActive", &aa, true);
    }
    g_answering = false, g_answeringPower = nullptr;
    b->m_nPowersEnabled = powersEnabled, b->m_nQueueEnabled = queueEnabled, b->m_nALLEnabled = allEnabled;
    power->m_nEnabled = enabled, power->m_nSuppressedCount = suppressed, power->m_eRequiredResourceType = resourceType;
    if (squad && !combatWas) squad->m_bCombatEnabled = 0;
    return aa.ReturnValue && aa.ReturnValue->IsA(UBioActivePower::StaticClass()) ? static_cast<UBioActivePower*>(aa.ReturnValue) : nullptr;
}

bool ScriptOverride(UObject* self, FFrame* stack, void* result) {
    if (g_context3) return false;
    if (!g_answering && !g_startingPower && g_shown.empty() && !g_p2Session) return false;
    if (!g_powerScript || !stack->Node) return false;
    bool const powerScript = self->IsA(g_powerScript);
    if (!powerScript && !g_answering && !g_startingPower && g_shown.empty()) return false;
    char const* const fn = stack->Node->Name.GetName();
    if (!fn) return false;
    if (powerScript) {
        auto* const script = static_cast<UBioPowerScript*>(self);
        bool const can = !strcmp(fn, "CanStartPower");
        if (g_answering && can && script->m_oPower == g_answeringPower) {
            if (result) *static_cast<uint32_t*>(result) = 1;
            return true;
        }
        Shown* const record = RecordOfScript(script);
        if (record && record->hostSide) {
            if (strcmp(fn, "OnImpact") != 0 || g_applyingPartnerHit) return false;
            counters::Add("casts host: our copy's own OnImpact of player 2's cast answered false", record->powerName);
            if (result) *static_cast<uint32_t*>(result) = 0;
            return true;
        }
        if (g_p2Session) {
            HostCast const* const own = HostCastOf(script);
            bool none = false;
            if (own && own->own) {
                if (EffectLayer(fn, &none)) {
                    if (result) none ? void(*static_cast<UObject**>(result) = nullptr) : void(*static_cast<uint32_t*>(result) = 1);
                    counters::Add("casts: our cast's effect answered (the host's result)", fn);
                    return true;
                }
                if (!strcmp(fn, "OnImpact") && script->Class && script->Class->Name.GetName() && !strcmp(script->Class->Name.GetName(), "BioStasisScript")) {
                    if (result) *static_cast<uint32_t*>(result) = 1;
                    counters::Add("casts: our stasis's OnImpact answered (the host's result)");
                    return true;
                }
                if (own->heal && !strcmp(fn, "OnImpact")) {
                    if (result) *static_cast<uint32_t*>(result) = 0;
                    counters::Add("casts: our heal's OnImpact answered (the host's result)");
                    return true;
                }
                return false;
            }
            if (!record && EffectLayer(fn, &none)) {
                if (result) none ? void(*static_cast<UObject**>(result) = nullptr) : void(*static_cast<uint32_t*>(result) = 1);
                char const* const power = script->m_oPower && script->m_oPower->m_nmPower.GetName() ? script->m_oPower->m_nmPower.GetName() : "?";
                counters::Add("casts: a power body in no context answered", power, "%s", fn);
                static unsigned lines = 0;
                if (lines++ < 20) Log("casts: WARNING %s's %s called on %s in no context (not our keyed cast, not a shown one): answered", power, fn, FullName(script).c_str());
                net::Diverged("a power body in no context on player 2 (casts)", SitePlace("no context", std::string(power) + " " + fn));
                return true;
            }
        }
        bool const shown = (g_startingPower && script->m_oPower == g_startingPower) || record != nullptr;
        if (!shown) return false;
        bool const phase = !strcmp(fn, "StartPhase") || !strcmp(fn, "EndPhase");
        bool const impact = !strcmp(fn, "OnImpact");
        if (impact && Without(kImpacts)) {
            counters::Add("casts: a shown cast's own OnImpact ran its body", script->m_oPower ? script->m_oPower->m_nmPower.GetName() : "?");
            return false;
        }
        if (impact) counters::Add("casts: a shown cast's own OnImpact answered false", script->m_oPower ? script->m_oPower->m_nmPower.GetName() : "?");
        if (can || phase) {
            if (result) *static_cast<uint32_t*>(result) = 1;
            return true;
        }
        if (impact || !strcmp(fn, "AdjustCooldown")) {
            if (result) *static_cast<uint32_t*>(result) = 0;
            return true;
        }
        return false;
    }
    if (g_shown.empty()) return false;
    if (!strcmp(fn, "ReleasePower") && !Without(kHold) && self->IsA(g_bioPawn)) {
        UBioPawnBehavior* const b = static_cast<ABioPawn*>(self)->m_oBehavior;
        UBioActive* const modal = b ? b->m_oCurrentModalActive : nullptr;
        if (modal && modal->IsA(g_activePower) && IsShownScript(static_cast<UBioActivePower*>(modal)->m_oPowerScript)) {
            counters::Add("casts: a shown cast's release notify answered");
            return true;
        }
        return false;
    }
    if (!strcmp(fn, "ProcessTouch") && self->IsA(g_linePowerProjectile)) {
        auto* const p = static_cast<ABioLinePowerProjectile*>(self);
        if (!IsShownScript(p->m_oPowerScript)) return false;
        char const* const power = p->m_oPower && p->m_oPower->m_nmPower.GetName() ? p->m_oPower->m_nmPower.GetName() : "?";
        if (Without(kProjectile)) return counters::Add("casts: a shown projectile's own touch ran its body", power), false;
        counters::Add("casts: a shown projectile's own touch answered", power);
        return true;
    }
    return false;
}

void OnScriptCall(UObject* self, FFrame* stack) {
    if (!g_powerScript || !stack || !stack->Node || (!net::HostWithPartner() && !net::ClientInSession())) return;
    char const* const fn = stack->Node->Name.GetName();
    if (!fn) return;
    if (!g_impacts.empty())
        if (ImpactEntry* const r = RecordingAt(stack->PreviousFrame); r && self == r->script) {
            bool none = false;
            if (EffectLayer(fn, &none)) return RecordScriptCall(*r, stack, fn);
        }
    bool const start = !strcmp(fn, "StartPhase"), end = !strcmp(fn, "EndPhase"), destroyed = !strcmp(fn, "Destroyed"), impact = !strcmp(fn, "OnImpact");
    if (!start && !end && !destroyed && !impact) return;
    if (destroyed) {
        if (!g_host.empty() && self->IsA(g_linePowerProjectile)) HostProjectileDestroyed(static_cast<ABioLinePowerProjectile*>(self));
        return;
    }
    if (!self->IsA(g_powerScript) || !stack->Locals) return;
    auto* const script = static_cast<UBioPowerScript*>(self);
    if (impact) {
        auto const* p = reinterpret_cast<UBioPowerScript_eventOnImpact_Parms const*>(stack->Locals);
        FlushReturned();
        ImpactEntry e;
        e.frame = stack, e.script = script, e.impacted = p->oImpacted, e.previously = p->nPreviouslyImpacted;
        if (net::HostWithPartner()) {
            HostCast const* const hc = HostCastOf(script);
            Shown const* const held = g_applyingPartnerHit ? RecordOfScript(script) : nullptr;
            e.partner = held && held->hostSide;
            e.recorded = hc && !hc->own && !e.partner;
        }
        g_impacts.push_back(std::move(e));
        if (HostCast* const h = HostCastOf(script); h && h->own) {
            proto::CastHit hit{};
            hit.key = h->key;
            net::DescribeActorRef(p->oImpacted, hit.impacted);
            hit.previouslyImpacted = static_cast<uint32_t>(p->nPreviouslyImpacted);
            hit.projectile = h->released && ProjectileOf(script) != nullptr;
            if (hit.impacted.kind == proto::RefKind::None) return counters::Add("casts: our hit on an actor the host can't name not sent", h->power);
            ++h->hitsSent;
            g_hostOwed.emplace_back(std::move(hit));
        }
        return;
    }
    if (start) {
        auto const* sp = reinterpret_cast<UBioPowerScript_eventStartPhase_Parms const*>(stack->Locals);
        return HostStart(script, sp);
    }
    auto const* p = reinterpret_cast<UBioPowerScript_eventEndPhase_Parms const*>(stack->Locals);
    if (p->ePhase == kRelease) HostRelease(script, p);
}

void NoteResult(FFrame* stack, void* result) {
    if (g_impacts.empty() || !stack) return;
    for (auto it = g_impacts.rbegin(); it != g_impacts.rend(); ++it) {
        if (it->returned) continue;
        if (it->frame == stack) return void(it->result = result);
        if (it->callFrame == stack) return void(it->callResult = result);
    }
}

void ImpactReturned(size_t index) {
    while (g_impacts.size() > index + 1) {
        if (g_impacts.back().returned) FlushUnpaired(g_impacts.back());
        else DroppedUnreturned(g_impacts.back(), "an outer OnImpact's return");
        g_impacts.pop_back();
    }
    ImpactEntry& e = g_impacts.back();
    bool result = !e.recorded && !e.partner;
    if (e.result) {
        result = *static_cast<uint32_t const*>(e.result) != 0;
    } else if (e.recorded || e.partner) {
        counters::Add("casts host: WARNING a recorded OnImpact's result slot unseen", NameOf(e.impacted));
        Log("casts host: WARNING an OnImpact on %s returned with no result slot seen: stamped false, %zu effect calls", NameOf(e.impacted).c_str(), e.calls.size());
        net::Diverged("an OnImpact's result unread (casts)");
    }
    if (e.partner) {
        g_partnerRecorded.known = true, g_partnerRecorded.result = result, g_partnerRecorded.calls = std::move(e.calls);
        g_impacts.pop_back();
    } else if (result) {
        e.returned = true;
    } else {
        if (e.recorded) StampWithoutPicture(e, false, "false");
        g_impacts.pop_back();
    }
}

void OnScriptReturn(UObject*  , FFrame* stack) {
    if (g_impacts.empty() || !stack) return;
    for (size_t i = g_impacts.size(); i-- > 0;) {
        ImpactEntry& e = g_impacts[i];
        if (e.returned) continue;
        if (e.frame == stack) return ImpactReturned(i);
        if (e.callFrame == stack) {
            if (e.callResult && !e.calls.empty())
                e.calls.back().returned = *static_cast<uint32_t const*>(e.callResult) != 0 ? proto::EffectReturn::True : proto::EffectReturn::False;
            if (!e.calls.empty() && WritesCasterWeapon(e.calls.back().function))
                net::ReadWeaponHeat(CasterWeaponOf(stack->Node, stack->Locals), e.calls.back().casterWeapon);
            e.callFrame = nullptr, e.callResult = nullptr;
            return;
        }
    }
}

namespace {
bool OwnKey(uint32_t key) {
    int const slot = proto::CastKeySlot(key);
    return slot && slot == net::OwnSlot();
}
}
void OnEdge(proto::CastStart const& m) { Hold(m); }
void OnEdge(proto::CastRelease const& m) { Hold(m); }
void OnEdge(proto::CastEnd const& m) {
    if (OwnKey(m.key)) return g_answers.emplace_back(m), void();
    Hold(m);
}
void OnEdge(proto::ProjectileEnd const& m) {
    if (OwnKey(m.key)) return g_answers.emplace_back(m), void();
    Hold(m);
}
void OnPartnerEdge(proto::CastStart const& m) { g_partner.emplace_back(m); }
void OnPartnerEdge(proto::CastRelease const& m) { g_partner.emplace_back(m); }
void OnPartnerEdge(proto::CastEnd const& m) { g_partner.emplace_back(m); }
void OnPartnerEdge(proto::ProjectileEnd const& m) { g_partner.emplace_back(m); }
void OnPartnerEdge(proto::CastHit const& m) { g_partner.emplace_back(m); }

void ApplyImpact(proto::CastImpact const& m) {
    if (!net::ClientInSession()) return;
    if (OwnKey(m.key)) {
        HostCast* h = nullptr;
        for (HostCast& c : g_host)
            if (c.own && c.key == m.key) h = &c;
        if (!h) {
            counters::Add("casts: the host's impact of a cast of ours not kept here", "", "key %u", m.key & proto::kCastKeyCounter);
            return ReplayCalls(nullptr, m, true, "?");
        }
        ++h->impactsApplied;
        counters::Add("casts: the host's impact of our cast applied", h->power, "key %u: %s, %zu calls", m.key & proto::kCastKeyCounter, m.result ? "true" : "false",
                      m.calls.size());
        return ReplayCalls(h->script.Held(), m, true, h->power.c_str());
    }
    for (auto it = g_fifo.begin(); it != g_fifo.end(); ++it)
        if (auto const* s = std::get_if<proto::CastStart>(&*it); s && s->key == m.key) {
            counters::Add("casts: an impact held behind its CastStart", s->power);
            auto at = it + 1;
            while (at != g_fifo.end() && std::holds_alternative<proto::CastImpact>(*at) && EdgeKey(*at) == m.key) ++at;
            g_fifo.insert(at, Edge{m});
            return;
        }
    ShowImpact(m);
}

bool InReplay() {
    return g_context3;
}

void BeforeCollection() {
    auto gone = [](AActor const* c) { return !c || IsPendingKill(c) || c->bDeleteMe; };
    for (Shown& r : g_shown)
        if ((r.rooted || r.keptRooted) && gone(r.caster.Held())) Unroot(r), counters::Add("casts: a kept script let go before a collection (its caster pending kill or gone)", r.powerName);
    for (HostCast& h : g_host)
        if (h.rooted && gone(h.caster.Held())) Unroot(h), counters::Add("casts: a kept script let go before a collection (its caster pending kill or gone)", h.power);
}

void OnLevelDetached(UObject* streamingLevel) {
    if (!streamingLevel || !streamingLevel->IsA(ULevelStreaming::StaticClass())) return;
    ULevel* const level = static_cast<ULevelStreaming*>(streamingLevel)->LoadedLevel;
    if (!level) return;
    for (Shown& r : g_shown)
        if (AActor* const c = r.caster.Held(); (r.rooted || r.keptRooted) && c && c->Outer == level) Unroot(r), counters::Add("casts: a kept script let go at its level's detach", r.powerName);
    for (HostCast& h : g_host)
        if (AActor* const c = h.caster.Held(); h.rooted && c && c->Outer == level) Unroot(h), counters::Add("casts: a kept script let go at its level's detach", h.power);
}

void FrameStart(bool loading) {
    if (loading || g_loadPending) {
        if (!g_holdLogged && (!g_shown.empty() || !g_fifo.empty()))
            g_holdLogged = true, counters::Add("casts: shown casts held for a load"), Log("casts: %zu shown casts and %zu edges held untouched: a load under way", g_shown.size(), g_fifo.size());
        return;
    }
    if (std::exchange(g_holdLogged, false)) Log("casts: the load didn't go ahead (no map load): the shown casts back in play");
    g_p2Session = !net::HostWithPartner() && net::ClientSettled();
    HostPartnerFrameStart();
    HostFrameStart();
    if (net::ClientInSession()) ClientAnswersFrameStart();
    ClientFrameStart();
}

void OnLoadGame() {
    g_loadPending = true;
}

void OnLoadGameReturn(int result) {
    if (result != 1) g_loadPending = false;
}

void OnMapLoadEntry() {
    g_loadPending = false, g_holdLogged = false;
    if (!g_shown.empty() || !g_fifo.empty())
        counters::Add("casts: shown casts dropped unread at a map load", "", "%zu shown, %zu edges held", g_shown.size(), g_fifo.size());
    if (!g_shown.empty() || !g_fifo.empty() || !g_host.empty())
        Log("casts: a load's start (the engine's map load): dropped unread: %zu shown casts, %zu edges held, %zu casts of ours keyed", g_shown.size(), g_fifo.size(),
            g_host.size());
    for (Shown& r : g_shown) Unroot(r);
    for (HostCast& h : g_host) Unroot(h);
    g_impacts.clear();
    g_stasisHolds.clear();
    g_stasisLines = 0;
    g_shown.clear(), g_fifo.clear(), g_overCap = 0;
    g_host.clear(), g_hostOwed.clear(), g_projectileOwed.clear();
    g_partner.clear(), g_answers.clear();
}

void Statuses(std::string const& path) {
    UObject* const o = path == "ours" ? static_cast<UObject*>(OurPawn()) : EngineFindObject(path);
    proto::PawnStatuses s;
    if (!o || !o->IsA(APawn::StaticClass()) || !ReadStatuses(static_cast<APawn*>(o), s))
        return Log("casts statuses: no BioPawn with a behaviour '%s'", path.c_str());
    Log("casts statuses: %s: %zu statuses; stasis %d (%.2f s left), allow damage %d", NameOf(o).c_str(), s.statuses.size(), (s.stasis & proto::kStasisOn) ? 1 : 0,
        s.stasisLeft, (s.stasis & proto::kStasisAllowDamage) ? 1 : 0);
    for (proto::StatusValue const& v : s.statuses) Log("casts statuses:   %s group %d left %.2f", v.name.c_str(), v.group, v.left);
}

bool ReadStatuses(APawn* p, proto::PawnStatuses& out) {
    if (!p || !p->IsA(ABioPawn::StaticClass())) return false;
    auto* const pawn = static_cast<ABioPawn*>(p);
    UBioPawnBehavior* const b = pawn->m_oBehavior;
    if (!b) return false;
    out.statuses.clear();
    out.stasis = pawn->m_bCombatStasis ? proto::kStasisOn | (b->m_bAllowDamageInCombatStasis ? proto::kStasisAllowDamage : 0) : 0;
    out.stasisLeft = pawn->m_bCombatStasis ? pawn->m_fCombatStasisTime : 0;
    UBioGamePropertyManager* const m = b->m_oAppliedGameProperties;
    UBioGamePropertyTimer* const t = m ? m->m_oRegisteredGPs : nullptr;
    float left = 0;
    for (int i = t ? static_cast<int>(t->m_aTimedGPs.Count()) - 1 : -1; i >= 0; --i) {
        FBioGPTimingData const& e = t->m_aTimedGPs.GetData()[i];
        left += e.fTime;
        if (e.eTimingType != 1 || !e.oGP) continue;
        char const* const n = e.oGP->m_nmGamePropertyName.GetName();
        if (!n || !strcmp(n, "None") || !strcmp(n, "PowerBuildUp_INTERNAL")) continue;
        out.statuses.push_back({n, e.oGP->m_nGamePropertyGroup, left});
    }
    std::sort(out.statuses.begin(), out.statuses.end(), [](proto::StatusValue const& a, proto::StatusValue const& b) {
        return a.name != b.name ? a.name < b.name : a.group != b.group ? a.group < b.group : a.left > b.left;
    });
    if (out.statuses.size() > proto::kMaxPawnStatuses) {
        static unsigned lines = 0;
        if (lines++ < 5) Log("casts: WARNING %s has %zu statuses: the check compares the first %zu", NameOf(pawn).c_str(), out.statuses.size(), proto::kMaxPawnStatuses);
        out.statuses.resize(proto::kMaxPawnStatuses);
    }
    return true;
}

unsigned TakeStatusTimes(APawn* p, proto::PawnStatuses const& host) {
    if (!p || !p->IsA(ABioPawn::StaticClass())) return 0;
    auto* const pawn = static_cast<ABioPawn*>(p);
    UBioPawnBehavior* const b = pawn->m_oBehavior;
    UBioGamePropertyManager* const m = b ? b->m_oAppliedGameProperties : nullptr;
    UBioGamePropertyTimer* const t = m ? m->m_oRegisteredGPs : nullptr;
    static_assert(sizeof(FBioGPTimingData) == 0x14, "the timer's entries are 0x14 bytes");
    static unsigned lines = 0;
    unsigned moved = 0;
    auto line = [&](char const* what, float ours, float hosts) {
        counters::Add("casts: a status's time left taken from the host's check", what);
        if (std::fabs(ours - hosts) >= 0.1f && lines++ < 200)
            Log("casts: %s on %s: %.2f s left here, the host's %.2f taken at its check", what, NameOf(pawn).c_str(), ours, hosts);
    };
    if ((host.stasis & proto::kStasisOn) && pawn->m_bCombatStasis && host.stasisLeft > 0 && pawn->m_fCombatStasisTime != host.stasisLeft) {
        line("stasis", pawn->m_fCombatStasisTime, host.stasisLeft);
        pawn->m_fCombatStasisTime = host.stasisLeft, ++moved;
        if (auto it = g_stasisHolds.find(pawn); it != g_stasisHolds.end()) {
            if (it->second.pawn.Held() == pawn) {
                counters::Add("casts: a stasis held at its end here, ended by the host's", "time left at a check");
                if (g_stasisLines++ < 30) Log("casts: the host's stasis on %s: held at 0 s for %llu ms since it ran out here, ended by the host's time left at a check",
                    NameOf(pawn).c_str(), static_cast<unsigned long long>(GetTickCount64() - it->second.since));
            }
            g_stasisHolds.erase(it);
        }
    }
    if (!t || t->m_bMutex) return moved;
    int const n = static_cast<int>(t->m_aTimedGPs.Count());
    FBioGPTimingData* const data = t->m_aTimedGPs.GetData();
    int from = 0;
    for (int i = 0; i < n; ++i)
        if (data[i].eTimingType == 0) from = i + 1;
    if (from >= n) return moved;
    std::vector<float> left(static_cast<size_t>(n), 0.0f);
    float sum = 0;
    for (int i = n - 1; i >= from; --i) left[static_cast<size_t>(i)] = sum += data[i].fTime;
    std::map<std::pair<std::string, int32_t>, std::pair<std::vector<int>, std::vector<float>>> keys;
    for (int i = from; i < n; ++i) {
        FBioGPTimingData const& e = data[i];
        if (e.eTimingType != 1 || !e.oGP) continue;
        char const* const name = e.oGP->m_nmGamePropertyName.GetName();
        if (!name || !strcmp(name, "None") || !strcmp(name, "PowerBuildUp_INTERNAL")) continue;
        keys[{name, e.oGP->m_nGamePropertyGroup}].first.push_back(i);
    }
    for (proto::StatusValue const& v : host.statuses)
        if (auto it = keys.find({v.name, v.group}); it != keys.end()) it->second.second.push_back(v.left);
    for (auto& [key, lists] : keys) {
        auto& [ours, hosts] = lists;
        std::stable_sort(ours.begin(), ours.end(), [&](int a, int c) { return left[static_cast<size_t>(a)] > left[static_cast<size_t>(c)]; });
        std::sort(hosts.begin(), hosts.end(), std::greater<float>());
        for (size_t k = 0; k < std::min(ours.size(), hosts.size()); ++k) {
            float& l = left[static_cast<size_t>(ours[k])];
            if (l == hosts[k]) continue;
            line(key.first.c_str(), l, hosts[k]);
            l = std::max(hosts[k], 0.0f), ++moved;
            statuses::TimeTaken(m, data[ours[k]].oGP, hosts[k]);
        }
    }
    if (!moved) return 0;
    std::vector<int> order;
    for (int i = from; i < n; ++i) order.push_back(i);
    std::stable_sort(order.begin(), order.end(), [&](int a, int c) { return left[static_cast<size_t>(a)] > left[static_cast<size_t>(c)]; });
    std::vector<FBioGPTimingData> entries;
    std::vector<float> times;
    for (int i : order) entries.push_back(data[i]), times.push_back(left[static_cast<size_t>(i)]);
    for (size_t k = 0; k < entries.size(); ++k) {
        entries[k].fTime = k + 1 < entries.size() ? times[k] - times[k + 1] : times[k];
        data[from + static_cast<int>(k)] = entries[k];
    }
    return moved;
}

void ApplyStasisEnd(proto::StatusPut const& m) {
    AActor* const actor = ActorHere(m.target);
    if (!actor || actor->bDeleteMe || !actor->IsA(APawn::StaticClass())) return counters::Add("casts: a host's stasis end on a pawn not here (gone)");
    UBioBaseComponent* const b = actor->oBioComponent;
    if (!actor->m_bCombatStasis || !b) {
        counters::Add("casts: WARNING a host's stasis end on a pawn not in stasis here");
        Log("casts: WARNING the host's stasis on %s ended, ours wasn't on", NameOf(actor).c_str());
        return net::Diverged("the host's stasis ended where ours wasn't on (casts)", mecoop::wire::PathHash("casts stasis end without ours"));
    }
    EndStasisHere(actor, b, "end");
    if (actor->m_bCombatStasis) {
        counters::Add("casts: WARNING a host's stasis end didn't end ours");
        Log("casts: WARNING the host's stasis end on %s didn't end ours", NameOf(actor).c_str());
        return net::Diverged("the host's stasis end didn't end ours (casts)", mecoop::wire::PathHash("casts stasis end not made"));
    }
    counters::Add("casts: a host's stasis end made", "", "on %s", NameOf(actor).c_str());
}

std::string StatusesCompareOne(proto::PawnStatuses const& host, proto::PawnStatuses const& ours, float tolerance, std::vector<std::string>* keys) {
    std::string out;
    char line[256];
    auto add = [&](char const* text) { out += (out.empty() ? "" : "; ") + std::string(text); };
    auto keyOf = [&](std::string k) {
        if (keys) keys->push_back(std::move(k));
    };
    std::map<std::pair<std::string, int32_t>, std::pair<std::vector<float>, std::vector<float>>> times;
    for (proto::StatusValue const& v : host.statuses) times[{v.name, v.group}].first.push_back(v.left);
    for (proto::StatusValue const& v : ours.statuses) times[{v.name, v.group}].second.push_back(v.left);
    for (auto& [key, lists] : times) {
        auto& [h, o] = lists;
        std::sort(h.begin(), h.end(), std::greater<float>()), std::sort(o.begin(), o.end(), std::greater<float>());
        for (size_t i = 0; i < std::max(h.size(), o.size()); ++i) {
            if (i < h.size() && i < o.size()) {
                if (std::fabs(h[i] - o[i]) <= kStatusTakenSeconds) continue;
                snprintf(line, sizeof line, "%s group %d: ours %.2f s left, the host's %.2f", key.first.c_str(), key.second, o[i], h[i]);
            } else if (i < h.size()) {
                if (h[i] <= tolerance) continue;
                snprintf(line, sizeof line, "%s group %d: only the host's (%.2f s left)", key.first.c_str(), key.second, h[i]);
            } else {
                if (o[i] <= kStatusTakenSeconds)
                    snprintf(line, sizeof line, "%s group %d: only ours (held at its end, the host's take-off not here)", key.first.c_str(), key.second);
                else if (o[i] <= tolerance) continue;
                else snprintf(line, sizeof line, "%s group %d: only ours (%.2f s left)", key.first.c_str(), key.second, o[i]);
            }
            add(line);
            keyOf(key.first + " group " + std::to_string(key.second));
        }
    }
    bool const hOn = host.stasis & proto::kStasisOn, oOn = ours.stasis & proto::kStasisOn;
    if (hOn && oOn) {
        if (std::fabs(host.stasisLeft - ours.stasisLeft) > kStatusTakenSeconds)
            snprintf(line, sizeof line, "stasis: ours %.2f s left, the host's %.2f", ours.stasisLeft, host.stasisLeft), add(line), keyOf("stasis");
        if ((host.stasis ^ ours.stasis) & proto::kStasisAllowDamage)
            snprintf(line, sizeof line, "stasis: allow damage ours %d, the host's %d", (ours.stasis & proto::kStasisAllowDamage) ? 1 : 0,
                     (host.stasis & proto::kStasisAllowDamage) ? 1 : 0),
                add(line), keyOf("stasis");
    } else if (hOn) {
        snprintf(line, sizeof line, "stasis: only the host's (%.2f s left)", host.stasisLeft), add(line), keyOf("stasis");
    } else if (oOn) {
        if (ours.stasisLeft <= kStatusTakenSeconds) snprintf(line, sizeof line, "stasis: only ours (held at its end, the host's end not here)");
        else snprintf(line, sizeof line, "stasis: only ours (%.2f s left)", ours.stasisLeft);
        add(line), keyOf("stasis");
    }
    return out;
}

void Stat(std::string const& name) {
    APlayerController* const pc = LocalPlayerController();
    AWorldInfo* const w = pc ? pc->WorldInfo : nullptr;
    if (!w || !w->IsA(ABioWorldInfo::StaticClass())) return Log("casts stat: no world");
    ABioWorldInfo_execGetBioGamerProfile_Parms g;
    CallFunction(w, L"GetBioGamerProfile", &g, true);
    if (!g.ReturnValue) return Log("casts stat: no profile");
    for (unsigned i = 0; i < g.ReturnValue->RewardStats.Count(); ++i) {
        FProfileRewardStat const& r = g.ReturnValue->RewardStats.GetData()[i];
        if (r.sName.Length() && ToUtf8(std::wstring_view(*r.sName, r.sName.Length())) == name) return Log("casts stat: %s %d", name.c_str(), r.Value);
    }
    Log("casts stat: %s none", name.c_str());
}

void Command(std::string const& arg) {
    std::istringstream in(arg);
    std::string verb, a1, a2;
    in >> verb >> a1 >> a2;
    if (verb == "test") {
        static struct {
            char const* name;
            Piece piece;
        } const pieces[] = {{"hold", kHold},   {"impacts", kImpacts}, {"projectile", kProjectile}, {"cooldown", kCooldown},
                            {"wait", kWait},   {"order", kOrder},     {"picture", kPicture},       {"hits", kHits},
                            {"tail", kTail},   {"cover", kCover},     {"replay", kReplay},         {"pawnrule", kPawnRule},
                            {"human", kHuman}};
        if (a1 == "off") return g_without = 0, g_refuseAll = false, g_refuseDelayMs = 0, g_testSwitchHold = false, Log("casts: test off: every piece on");
        if (a1 == "switchhold" && (a2 == "on" || a2 == "off"))
            return g_testSwitchHold = a2 == "on", Log("casts: test switchhold %s: every shown start %s", a2.c_str(),
                                                       g_testSwitchHold ? "waits as if for a weapon switch" : "by the slot's own state");
        if (a1 == "refuse" && (a2 == "on" || a2 == "off")) {
            std::string ms;
            in >> ms;
            g_refuseAll = a2 == "on", g_refuseDelayMs = g_refuseAll && !ms.empty() ? static_cast<unsigned>(strtoul(ms.c_str(), nullptr, 10)) : 0;
            return Log("casts: test refuse %s: every cast of player 2's %s here (the refusal sent %u ms after its start came)", a2.c_str(),
                       g_refuseAll ? "refused" : "taken", g_refuseDelayMs);
        }
        if (a1 == "without")
            for (auto const& p : pieces)
                if (a2 == p.name) return g_without |= p.piece, Log("casts: test without %s", p.name);
        return Log("usage: casts test without hold|impacts|projectile|cooldown|wait|order|picture|hits|tail|cover|replay|pawnrule|human | casts test refuse on [<ms>]|off | casts test switchhold on|off | casts test off");
    }
    if (verb == "statuses") return Statuses(a1);
    if (verb == "stat") return Stat(a1);
    if (verb == "status") {
        Log("casts: status: %zu shown casts, %zu edges held, %zu casts of ours keyed, test pieces off 0x%x", g_shown.size(), g_fifo.size(), g_host.size(), g_without);
        Log("casts: status: the host's impact stamps %u, %.3f ms in all (mean %.3f ms, max %.3f ms)", g_stampCount, g_stampMs,
            g_stampCount ? g_stampMs / g_stampCount : 0.0, g_stampMaxMs);
        for (Shown const& r : g_shown) {
            UBioActivePower* const a = r.started ? OurActive(r) : nullptr;
            Log("casts: status: shown %s %u of %s: %s, state %d, release %s%s%s, end %s, projectile %s, impacts %u of %u", r.powerName.c_str(), r.key,
                r.casterName.c_str(), r.finished ? "finished" : r.started ? "started" : "waiting", a ? static_cast<int>(a->m_ePowerState) : -1,
                r.releasedHere ? "ran" : r.releaseOwed ? "owed" : "not yet", r.cancelAfterRelease ? ", cancel after it" : "", r.cooldownOwed ? ", cooldown owed" : "",
                r.endArrived ? "came" : "not yet", r.projectile.Get() ? "flying" : r.projectileFound ? "gone" : "none", r.impactsApplied, r.impactsOwed);
        }
        return;
    }
    if (verb != "watch" || (a1 != "on" && a1 != "off"))
        return Log("usage: casts watch on|off | casts status | casts statuses <pawn path>|ours | casts stat <name> | casts test without <piece> | casts test off");
    if (!g_installed) return Log("casts: the powers' slots aren't wrapped (the mod's hooks not in yet, or refused): no watch");
    if (a1 == "off") {
        if (g_watch) Log("casts: watch off: %u ends and %u cancels seen (%u lines)", g_ends, g_cancels, g_lines);
        g_watch = false;
        return;
    }
    g_watch = true, g_ends = g_cancels = g_lines = 0;
    Log("casts: watch on");
}

void FlushHeld() {
    if (!g_held || !g_held->n) return;
    unsigned long long const first = g_held->n > kHeld ? g_held->n - kHeld + 1 : 1;
    Log("casts: the last %llu of %llu lines past their caster's cap, at a divergence:", g_held->n - first + 1, g_held->n);
    for (unsigned long long k = first; k <= g_held->n; ++k) {
        std::string line = g_held->text[(k - 1) % kHeld];
        for (size_t at = line.find("WARNING"); at != std::string::npos; at = line.find("WARNING", at)) line.replace(at, 7, "warning");
        Log("casts held: %s", line.c_str());
    }
    g_held->n = 0;
}

}
