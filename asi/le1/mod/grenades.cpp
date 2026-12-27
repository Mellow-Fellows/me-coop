// Copyright © 2026 Konstantin Köppe and Dominik König (Mellow Fellows) and contributors (see CONTRIBUTORS)
// SPDX-License-Identifier: LicenseRef-MellowFellows-Noncommercial-1.0
// See LICENSE.md.
#include "grenades.hpp"

#include <windows.h>

#include <algorithm>
#include <array>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <map>
#include <sstream>
#include <string>
#include <utility>
#include <variant>
#include <vector>

#include "LESDK/Headers.hpp"
#include "casts.hpp"
#include "common/engine.hpp"
#include "core/base/log.hpp"
#include "core/base/objref.hpp"
#include "core/base/wire.hpp"
#include "core/base/counters.hpp"
#include "core/lockstep/lockstep.hpp"
#include "notice.hpp"
#include "net.hpp"
#include "core/lockstep/recorder.hpp"

using namespace mecoop;

namespace grenades {
namespace {

constexpr uint8_t kStepLaunch = 2, kStepStop = 3;
constexpr uint8_t kCombatActionState = 1;
constexpr uint8_t kDetonator = 1;

enum Piece : unsigned { kHold = 1, kLaunchWait = 2, kLaunch = 4, kStick = 8, kBlast = 16, kLauncher = 32, kAnswer = 64, kNone = 128, kSelfHit = 256, kFrisbeeHits = 512,
                        kEndStop = 1024 };
unsigned g_without = 0;
unsigned g_answerDelayMs = 0;
bool Without(Piece p) {
    return (g_without & p) != 0;
}

bool g_watch = false;
unsigned g_watchLines = 0;
constexpr unsigned kWatchLines = 2000;

UFunction* g_fnThrowGrenade = nullptr;
UFunction* g_fnStopThrowGrenade = nullptr;
UFunction* g_fnLaunchAtPoint = nullptr;
UFunction* g_fnStick = nullptr;
UFunction* g_fnFrisbeeExplode = nullptr;
UFunction* g_fnProjectileExplode = nullptr;
UFunction* g_fnHasGrenades = nullptr;
bool g_installed = false;

constexpr uint32_t kSide = proto::kCastKeyPlayerTwo;
bool g_orderNoted = false;

std::map<std::string, unsigned> g_throwerLines;
bool ThrowerLine(std::string const& who) {
    return g_throwerLines[who]++ < 30;
}

std::string NameOf(UObject const* o) {
    if (!o) return "None";
    std::string const full = FullName(o);
    size_t const dot = full.find_last_of(". ");
    return dot == std::string::npos ? full : full.substr(dot + 1);
}

void Copy3(float out[3], FVector const& v) {
    out[0] = v.X, out[1] = v.Y, out[2] = v.Z;
}
FVector Vec(float const v[3]) {
    FVector r;
    r.X = v[0], r.Y = v[1], r.Z = v[2];
    return r;
}

APawn* OurPawn() {
    APlayerController* pc = LocalPlayerController();
    return pc ? pc->Pawn : nullptr;
}

ABioPawn* ThrowerOf(UBioActiveGrenade const* a) {
    AActor* const o = a ? a->Owner : nullptr;
    return o && o->IsA(ABioPawn::StaticClass()) ? static_cast<ABioPawn*>(o) : nullptr;
}

UBioActiveGrenade* GrenadeActiveOf(ABioPawn* p) {
    UBioPawnBehavior* const b = p ? p->m_oBehavior : nullptr;
    if (!b) return nullptr;
    if (UBioActive* m = b->m_oCurrentModalActive; m && m->IsA(UBioActiveGrenade::StaticClass())) return static_cast<UBioActiveGrenade*>(m);
    for (unsigned i = 0; i < b->m_aRegisteredActive.Count(); ++i)
        if (UBioActive* a = b->m_aRegisteredActive.GetData()[i]; a && a->IsA(UBioActiveGrenade::StaticClass())) return static_cast<UBioActiveGrenade*>(a);
    return nullptr;
}

bool Live(AActor const* a) {
    return a && !a->bDeleteMe;
}

void Stamp(uint8_t& world, uint32_t& pass) {
    uint32_t w = 0, p = 0;
    bool in = false;
    if (rec::Position(&w, &p, &in)) world = static_cast<uint8_t>(w), pass = p;
}

using Edge = std::variant<proto::GrenadeStart, proto::GrenadeLaunch, proto::GrenadeStick, proto::GrenadeExplode, proto::GrenadeEnd>;
char const* EdgeName(Edge const& e) {
    static char const* const names[] = {"GrenadeStart", "GrenadeLaunch", "GrenadeStick", "GrenadeExplode", "GrenadeEnd"};
    return names[e.index()];
}
uint32_t EdgeKey(Edge const& e) {
    return std::visit([](auto const& m) { return m.key; }, e);
}
uint8_t EdgeWorld(Edge const& e) {
    return std::visit([](auto const& m) { return m.kismetWorld; }, e);
}
uint32_t EdgePass(Edge const& e) {
    return std::visit([](auto const& m) { return m.pass; }, e);
}

enum class Answer : uint8_t { Pending, Started, Refused };

struct HostThrow {
    uint32_t key = 0;
    ObjRef<ABioPawn> thrower;
    ObjRef<UBioActiveGrenade> active;
    std::string name;
    bool launchSent = false, launched = false, stuck = false, exploded = false, ended = false;
    ObjRef<ABioGrenadeProjectileFrisbee> frisbee;
    bool own = false;
    Answer answer = Answer::Pending;
    bool throwHeld = false, stopHeld = false, letGo = false, writeOwed = false;
};

struct NoLaunch {
    ObjRef<ABioPawn> thrower;
    ObjRef<UBioActiveGrenade> active;
    std::string name;
};
std::vector<NoLaunch> g_noLaunch;
constexpr size_t kNoLaunches = 16;

void AddNoLaunch(ABioPawn* thrower, UBioActiveGrenade* active, std::string const& name) {
    if (!thrower) return;
    for (NoLaunch const& n : g_noLaunch)
        if (n.thrower.Raw() == thrower && n.active.Raw() == active) return;
    if (g_noLaunch.size() >= kNoLaunches) g_noLaunch.erase(g_noLaunch.begin()), counters::Add("grenades: a let-go's no-launch dropped for room");
    NoLaunch n;
    n.thrower = thrower, n.active = active, n.name = name;
    g_noLaunch.push_back(std::move(n));
}
std::vector<HostThrow> g_host;
std::vector<Edge> g_hostOwed;
constexpr size_t kHostThrows = 64;
UBioActiveGrenade* g_asking = nullptr;

template <class F>
HostThrow* HostThrowOf(AActor const* thrower, F const& take) {
    for (auto it = g_host.rbegin(); it != g_host.rend(); ++it)
        if (it->thrower.Raw() == thrower && take(*it)) return &*it;
    return nullptr;
}

void HostStarted(UBioActiveGrenade* a) {
    ABioPawn* const thrower = ThrowerOf(a);
    std::string const name = NameOf(thrower);
    if (!thrower) return counters::Add("grenades host: a throw of no BioPawn not shown");
    if (a->m_state == kDetonator) return;
    if (net::PartnerDrives(thrower)) return counters::Add("grenades host: player 2's companion's throw not sent", name);
    proto::GrenadeStart m{};
    net::DescribeActorRef(thrower, m.thrower);
    if (m.thrower.kind == proto::RefKind::None) {
        counters::Add("grenades host: a thrower player 2 can't name", name);
        if (ThrowerLine(name)) Log("grenades host: WARNING %s's throw not shown: player 2 can't name its thrower", FullName(thrower).c_str());
        return;
    }
    if (g_host.size() >= kHostThrows) counters::Add("grenades host: a throw's key dropped for room"), g_host.erase(g_host.begin());
    m.key = casts::NewHostKey();
    Stamp(m.kismetWorld, m.pass);
    HostThrow h;
    h.key = m.key, h.thrower = thrower, h.active = a, h.name = name;
    g_host.push_back(std::move(h));
    g_hostOwed.emplace_back(std::move(m));
}

void OwnStarted(UBioActiveGrenade* a) {
    ABioPawn* const thrower = ThrowerOf(a);
    if (!thrower || thrower != OurPawn() || !net::PlayingOurCompanion()) return;
    std::string const name = NameOf(thrower);
    if (a->m_state == kDetonator) return counters::Add("grenades: our detonator (its blast our throw's GrenadeExplode)", name);
    proto::GrenadeStart m{};
    net::DescribeActorRef(thrower, m.thrower);
    if (m.thrower.kind == proto::RefKind::None) {
        Log("grenades: WARNING our throw by %s not sent: the host can't name its thrower; no launch", FullName(thrower).c_str());
        counters::Add("grenades: our throw not sent (its thrower unnamed)", name);
        AddNoLaunch(thrower, a, name);
        return;
    }
    if (g_host.size() >= kHostThrows) counters::Add("grenades: a throw's key dropped for room"), g_host.erase(g_host.begin());
    m.key = proto::PlayerCastKey(casts::NewHostKey(), net::OwnSlot());
    Stamp(m.kismetWorld, m.pass);
    HostThrow h;
    h.key = m.key, h.thrower = thrower, h.active = a, h.name = name, h.own = true;
    if (Without(kAnswer)) h.answer = Answer::Started, counters::Add("grenades: test: our throw doesn't wait for the host's answer", name);
    g_host.push_back(std::move(h));
    g_hostOwed.emplace_back(std::move(m));
    counters::Add("grenades: our throw keyed", name, "key %u", m.key & proto::kCastKeyCounter);
}

uint32_t g_launching = 0;

void HostLaunch(ABioGrenade* launcher, ABioGrenade_eventLaunchGrenadeAtPoint_Parms const* p) {
    AActor* const thrower = launcher->Owner;
    HostThrow* const h = HostThrowOf(thrower, [](HostThrow const& t) { return !t.launchSent && !t.ended; });
    if (!h) return;
    if (h->own && (h->answer != Answer::Started || h->letGo)) return;
    h->launchSent = h->launched = true;
    g_launching = h->key;
    proto::GrenadeLaunch m{};
    m.key = h->key, m.launched = true;
    Copy3(m.point, p->vTarget);
    Stamp(m.kismetWorld, m.pass);
    g_hostOwed.emplace_back(std::move(m));
}

struct StickEntry {
    ABioGrenadeProjectileFrisbee* frisbee = nullptr;
    AActor* onto = nullptr;
    FVector location{}, normal{};
} g_stickEntry;

ABioGrenadeProjectileFrisbee* LaunchedFrisbee(FFrame const* stack) {
    if (!stack || !stack->Locals) return nullptr;
    UObject* o = nullptr;
    std::memcpy(&o, stack->Locals + 0x14, sizeof o);
    return o && o->IsA(ABioGrenadeProjectileFrisbee::StaticClass()) ? static_cast<ABioGrenadeProjectileFrisbee*>(o) : nullptr;
}

void HostLaunched(FFrame const* stack) {
    uint32_t const key = std::exchange(g_launching, 0u);
    for (HostThrow& h : g_host)
        if (h.key == key) {
            if (ABioGrenadeProjectileFrisbee* const f = LaunchedFrisbee(stack)) {
                h.frisbee = f;
                if (h.own) counters::Add("grenades: our frisbee flies", h.name, "key %u", h.key & proto::kCastKeyCounter);
            } else {
                h.exploded = true, counters::Add("grenades host: a launch that made no frisbee", h.name);
            }
        }
}

HostThrow* HostThrowOfFrisbee(AActor const* f) {
    for (HostThrow& t : g_host)
        if (t.frisbee.Is(f)) return &t;
    return nullptr;
}

void HostStuck(ABioGrenadeProjectileFrisbee* f) {
    StickEntry const e = std::exchange(g_stickEntry, StickEntry{});
    if (e.frisbee != f || !f->m_bIsStuck) return;
    HostThrow* const h = HostThrowOfFrisbee(f);
    if (!h || h->stuck || h->exploded) return;
    h->stuck = true;
    proto::GrenadeStick m{};
    m.key = h->key;
    Copy3(m.location, e.location);
    Copy3(m.normal, e.normal);
    if (e.onto) net::DescribeActorRef(e.onto, m.onto);
    Stamp(m.kismetWorld, m.pass);
    g_hostOwed.emplace_back(std::move(m));
}

void HostExplode(ABioGrenadeProjectileFrisbee* f, ABioGrenadeProjectileFrisbee_execExplode_Parms const* p) {
    HostThrow* const h = HostThrowOfFrisbee(f);
    if (!h || h->exploded) return;
    h->exploded = true;
    proto::GrenadeExplode m{};
    m.key = h->key, m.blast = true;
    Copy3(m.location, p->HitLocation);
    Copy3(m.normal, p->HitNormal);
    Stamp(m.kismetWorld, m.pass);
    g_hostOwed.emplace_back(std::move(m));
}

void HostEnded(UBioActiveGrenade* a) {
    HostThrow* h = nullptr;
    for (HostThrow& t : g_host)
        if (!t.ended && t.active.Is(a)) h = &t;
    if (!h) return;
    h->ended = true;
    if (!h->launchSent) {
        h->launchSent = true;
        proto::GrenadeLaunch l{};
        l.key = h->key, l.launched = false;
        Stamp(l.kismetWorld, l.pass);
        g_hostOwed.emplace_back(std::move(l));
    }
    proto::GrenadeEnd m{};
    m.key = h->key, m.launched = h->launched;
    Stamp(m.kismetWorld, m.pass);
    g_hostOwed.emplace_back(std::move(m));
}

void HostFrisbeeEnds() {
    for (HostThrow& h : g_host) {
        if (!h.frisbee.Kept() || h.exploded || h.frisbee.Get()) continue;
        h.exploded = true;
        proto::GrenadeExplode m{};
        m.key = h.key, m.blast = false;
        if (ABioGrenadeProjectileFrisbee* const f = h.frisbee.Held()) Copy3(m.location, f->Location);
        Stamp(m.kismetWorld, m.pass);
        g_hostOwed.emplace_back(std::move(m));
        counters::Add("grenades host: a frisbee gone without its blast", h.name, "key %u", h.key);
    }
}

void HostLine(Edge const& e, std::string const& name) {
    if (auto const* s = std::get_if<proto::GrenadeStart>(&e)) Log("grenades host: GrenadeStart %u of %s at pass %u sent", s->key, name.c_str(), s->pass);
    else if (auto const* l = std::get_if<proto::GrenadeLaunch>(&e))
        Log("grenades host: GrenadeLaunch %u of %s (%s) at %.0f %.0f %.0f, pass %u sent", l->key, name.c_str(), l->launched ? "launched" : "no launch",
            l->point[0], l->point[1], l->point[2], l->pass);
    else if (auto const* k = std::get_if<proto::GrenadeStick>(&e))
        Log("grenades host: GrenadeStick %u of %s at %.0f %.0f %.0f (onto ref %u), pass %u sent", k->key, name.c_str(), k->location[0], k->location[1],
            k->location[2], static_cast<unsigned>(k->onto.kind), k->pass);
    else if (auto const* x = std::get_if<proto::GrenadeExplode>(&e))
        Log("grenades host: GrenadeExplode %u of %s (%s) at %.0f %.0f %.0f, pass %u sent", x->key, name.c_str(), x->blast ? "its blast" : "gone without a blast",
            x->location[0], x->location[1], x->location[2], x->pass);
    else if (auto const* d = std::get_if<proto::GrenadeEnd>(&e))
        Log("grenades host: GrenadeEnd %u of %s (%s), pass %u sent", d->key, name.c_str(), d->launched ? "launched" : "not launched", d->pass);
}

void OwnWrite(HostThrow& h) {
    if (!h.writeOwed) return;
    ABioPawn* const p = h.thrower.Get();
    UBioActiveGrenade* const a = h.active.Get();
    UBioPawnBehavior* const b = p ? p->m_oBehavior : nullptr;
    if (!p || !a || !b || b->m_oCurrentModalActive != a) {
        h.writeOwed = h.throwHeld = h.stopHeld = false;
        return counters::Add("grenades: our held throw gone before its write", h.name);
    }
    if (!a->m_bStartedThrow && !h.letGo) return;
    p->m_eGrenadeThrowAnimationState = h.stopHeld ? kStepStop : kStepLaunch;
    counters::Add(h.letGo ? "grenades: our held throw let go (no launch)" : "grenades: our held throw goes on (Started)", h.name, "key %u", h.key & proto::kCastKeyCounter);
    h.writeOwed = h.throwHeld = h.stopHeld = false;
}

void OwnLetGo(HostThrow& h, char const* why) {
    if (!h.own || h.letGo || h.launchSent || h.ended) return;
    h.letGo = true;
    AddNoLaunch(h.thrower.Get(), h.active.Get(), h.name);
    if (h.throwHeld) h.writeOwed = true, OwnWrite(h);
    counters::Add("grenades: our throw let go", h.name, "key %u: %s", h.key & proto::kCastKeyCounter, why);
    if (ThrowerLine(h.name)) Log("grenades: our throw %u by %s let go with no launch: %s", h.key & proto::kCastKeyCounter, h.name.c_str(), why);
}

char const* ResultName(proto::GrenadeResult r) {
    static char const* const names[] = {"started", "no grenades left", "no copy of our companion there", "its copy is dead", "its copy is the AI's there",
                                        "its copy's start refused it"};
    return names[static_cast<unsigned>(r) < 6 ? static_cast<unsigned>(r) : 5];
}

std::vector<proto::GrenadeAnswer> g_answers;

void ApplyAnswer(proto::GrenadeAnswer const& m) {
    HostThrow* h = nullptr;
    for (HostThrow& t : g_host)
        if (t.own && t.key == m.key) h = &t;
    if (!h) return counters::Add("grenades: the host's answer to a throw of ours not kept here", "", "key %u", m.key & proto::kCastKeyCounter);
    if (h->answer != Answer::Pending) return counters::Add("grenades: the host's answer to a throw of ours answered already", h->name);
    bool const started = m.result == proto::GrenadeResult::Started;
    h->answer = started ? Answer::Started : Answer::Refused;
    counters::Add(started ? "grenades: our throw started by the host" : "grenades: our throw refused by the host", h->name, "key %u: %s", m.key & proto::kCastKeyCounter,
                  ResultName(m.result));
    if (ThrowerLine(h->name))
        Log("grenades: our throw %u by %s: the host's answer %s (held %d)", m.key & proto::kCastKeyCounter, h->name.c_str(), ResultName(m.result), h->throwHeld ? 1 : 0);
    if (started) {
        if (h->throwHeld && !h->letGo) h->writeOwed = true, OwnWrite(*h);
        return;
    }
    OwnLetGo(*h, ResultName(m.result));
    if (m.result == proto::GrenadeResult::NoGrenades) notice::HeardRefusal(notice::GameNo::Silent, "our grenade: no grenades left on the host");
    else notice::HeardRefusal(notice::GameNo::Silent, "our grenade: co-op's refusal on the host");
}

void OwnFrameStart() {
    bool const session = net::ClientInSession();
    if (!session || !net::PlayingOurCompanion()) g_orderNoted = false;
    for (proto::GrenadeAnswer const& m : g_answers) ApplyAnswer(m);
    g_answers.clear();
    APawn* const ours = OurPawn();
    for (HostThrow& h : g_host) {
        if (!h.own) continue;
        ABioPawn* const p = h.thrower.Get();
        if (!session) OwnLetGo(h, "the session's end");
        else if (!p) OwnLetGo(h, "our companion is gone");
        else if (p != ours || !net::PlayingOurCompanion()) OwnLetGo(h, "our companion's release");
        else if (p->m_oBehavior && p->m_oBehavior->m_bIsDead) OwnLetGo(h, "our companion died");
        OwnWrite(h);
    }
}

void HostFrameStart() {
    g_stickEntry = {}, g_launching = 0;
    bool const host = net::HostWithPartner();
    if (!host) OwnFrameStart();
    if (!host && !net::ClientInSession()) {
        g_host.clear(), g_hostOwed.clear();
        return;
    }
    HostFrisbeeEnds();
    for (Edge const& e : g_hostOwed) {
        uint32_t const key = EdgeKey(e);
        std::string name = "?";
        for (HostThrow const& h : g_host)
            if (h.key == key) name = h.name;
        bool const sent = std::visit([](auto const& m) { return net::SendGrenade(m); }, e);
        if (key & kSide) {
            counters::Add(sent ? "grenades: our edge sent" : "grenades: our edge not sent (no session)", EdgeName(e), "key %u of %s", key & proto::kCastKeyCounter, name.c_str());
            if (sent && ThrowerLine(name)) Log("grenades: our %s %u of %s sent", EdgeName(e), key & proto::kCastKeyCounter, name.c_str());
            continue;
        }
        counters::Add(sent ? "grenades host: sent" : "grenades host: not sent (no partner in our world)", EdgeName(e), "key %u of %s", key, name.c_str());
        if (sent && ThrowerLine(name)) HostLine(e, name);
    }
    g_hostOwed.clear();
    std::erase_if(g_host, [](HostThrow const& h) { return h.ended && (h.exploded || !h.launched) && !h.writeOwed; });
}

int PendingThrows(ABioPlayerSquad* squad) {
    int n = 0;
    for (unsigned i = 0; i < squad->Members.Count(); ++i) {
        APawn* const p = squad->Members.GetData()[i].SquadMember;
        if (!p || !p->IsA(ABioPawn::StaticClass())) continue;
        UBioPawnBehavior* const b = static_cast<ABioPawn*>(p)->m_oBehavior;
        UBioActive* const m = b ? b->m_oCurrentModalActive : nullptr;
        if (!m || !m->IsA(UBioActiveGrenade::StaticClass()) || m == g_asking) continue;
        auto* const a = static_cast<UBioActiveGrenade*>(m);
        if (!a->m_bStartedThrow && a->m_state != kDetonator) ++n;
    }
    return n;
}

struct Shown {
    uint32_t key = 0;
    ObjRef<ABioPawn> thrower;
    std::string name;
    bool started = false, waitLogged = false, stopWaitLogged = false;
    ObjRef<UBioActiveGrenade> active;
    bool holding = false;
    bool stopHeld = false, stopWritten = false;
    bool launchArrived = false, launchPoint = false;
    bool hostLaunched = false;
    bool ownTouched = false;
    float point[3] = {};
    bool launchWritten = false, launchWaitLogged = false;
    float writtenAt = 0;
    bool asked = false, askedLaunch = false, unaskedLogged = false;
    ObjRef<ABioGrenadeProjectileFrisbee> frisbee;
    bool frisbeeFound = false, frisbeeLost = false;
    bool stickOwed = false, stickApplied = false;
    proto::GrenadeStick stick{};
    bool explodeOwed = false, explodeApplied = false;
    proto::GrenadeExplode blast{};
    bool destroyOwed = false;
    bool endArrived = false, letGo = false, givenBack = false, finished = false;
    bool hostSide = false, answered = false;
    proto::GrenadeResult refusal = proto::GrenadeResult::StartRefused;
    int slot = 0;
};
std::vector<Shown> g_shown;
std::deque<Edge> g_fifo;
constexpr size_t kHeldEdges = 256;
unsigned g_overCap = 0;
bool g_answeringThrow = false;
bool g_ownStick = false;
bool g_ownDetonate = false;
bool g_loadPending = false, g_holdLogged = false;

Shown* ShownByKey(uint32_t key) {
    for (Shown& r : g_shown)
        if (r.key == key) return &r;
    return nullptr;
}

Shown* ShownOfFrisbee(AActor const* f) {
    for (Shown& r : g_shown)
        if (r.frisbee.Is(f)) return &r;
    return nullptr;
}

bool Watch() {
    return g_watch && g_watchLines++ < kWatchLines;
}

void CancelActive(ABioPawn* p) {
    UBioPawnBehavior_execCancelActive_Parms cancel;
    CallFunction(p->m_oBehavior, L"CancelActive", &cancel, true);
}

UBioActiveGrenade* AnsweredThrow(ABioPawn* thrower, bool count) {
    UBioPawnBehavior* const b = thrower->m_oBehavior;
    ABioPlayerSquad* const squad = b->Squad && b->Squad->IsA(ABioPlayerSquad::StaticClass()) ? static_cast<ABioPlayerSquad*>(b->Squad) : nullptr;
    bool const combatWas = squad && squad->m_bCombatEnabled;
    int const grenadesEnabled = b->m_nGrenadesEnabled, queueEnabled = b->m_nQueueEnabled, allEnabled = b->m_nALLEnabled;
    if (squad && !combatWas) squad->m_bCombatEnabled = 1;
    if (b->m_nGrenadesEnabled <= 0) b->m_nGrenadesEnabled = 1;
    if (b->m_nQueueEnabled <= 0) b->m_nQueueEnabled = 1;
    if (b->m_nALLEnabled <= 0) b->m_nALLEnabled = 1;
    thrower->bInPortArms = 0;
    g_answeringThrow = count;
    UBioPawnBehavior_execAcquireActive_Parms aa;
    aa.clsActive = UBioActiveGrenade::StaticClass();
    aa.bAutoStartActive = 1;
    {
        casts::CoverStartAnswer const cover(thrower);
        CallFunction(b, L"AcquireActive", &aa, true);
    }
    g_answeringThrow = false;
    b->m_nGrenadesEnabled = grenadesEnabled, b->m_nQueueEnabled = queueEnabled, b->m_nALLEnabled = allEnabled;
    if (squad && !combatWas) squad->m_bCombatEnabled = 0;
    return aa.ReturnValue && aa.ReturnValue->IsA(UBioActiveGrenade::StaticClass()) ? static_cast<UBioActiveGrenade*>(aa.ReturnValue) : nullptr;
}

struct DelayedAnswer {
    proto::GrenadeAnswer m;
    uint64_t dueMs = 0;
};
std::vector<DelayedAnswer> g_delayedAnswers;

void SendAnswerNow(proto::GrenadeAnswer const& m, std::string const& name) {
    bool const sent = net::SendGrenade(m);
    counters::Add(sent ? "grenades host: our answer to player 2's throw sent" : "grenades host: our answer to player 2's throw not sent", name, "key %u: %s",
                  m.key & proto::kCastKeyCounter, ResultName(m.result));
    if (ThrowerLine(name)) Log("grenades host: player 2's throw %u by our copy %s: %s", m.key & proto::kCastKeyCounter, name.c_str(), ResultName(m.result));
}

void AnswerPartner(Shown& r, proto::GrenadeResult result) {
    if (!r.hostSide || r.answered) return;
    r.answered = true;
    proto::GrenadeAnswer m{};
    m.key = r.key, m.result = result;
    if (result == proto::GrenadeResult::Started && g_answerDelayMs) {
        g_delayedAnswers.push_back({m, GetTickCount64() + g_answerDelayMs});
        return counters::Add("grenades host: test: our Started held", r.name, "%u ms", g_answerDelayMs);
    }
    SendAnswerNow(m, r.name);
}

void Drop(Shown& r, char const* why) {
    r.finished = true;
    AnswerPartner(r, r.refusal);
    counters::Add("grenades: shown start dropped", r.name, "key %u: %s", r.key, why);
    if (ThrowerLine(r.name)) Log("grenades: shown throw %u of %s dropped before its start: %s", r.key, r.name.c_str(), why);
}

void DestroyFrisbee(Shown& r, char const* why) {
    ABioGrenadeProjectileFrisbee* const f = r.frisbee.Get();
    if (!f) return;
    if (UBioActiveGrenade* a = r.active.Get(); a && a->m_stuckGrenade == f) a->m_stuckGrenade = nullptr;
    alignas(16) unsigned char parms[16] = {};
    CallFunction(f, L"Destroy", parms, true);
    r.frisbee = nullptr;
    counters::Add("grenades: shown frisbee destroyed", r.name, "key %u: %s", r.key, why);
}

void WriteStop(Shown& r) {
    if (r.stopWritten || !r.launchWritten || r.letGo || !(r.asked || r.unaskedLogged)) return;
    if (!r.stopHeld && !(r.endArrived && !Without(kEndStop))) return;
    ABioPawn* const c = r.thrower.Get();
    UBioActiveGrenade* const a = r.active.Get();
    if (!c || !a || !c->m_oBehavior || c->m_oBehavior->m_oCurrentModalActive != a) return;
    c->m_eGrenadeThrowAnimationState = kStepStop, r.stopWritten = true;
    if (!r.stopHeld) counters::Add("grenades: shown stop written at the thrower's end", r.name, "key %u", r.key & proto::kCastKeyCounter);
}

void LetGo(Shown& r, char const* why) {
    if (!r.started || r.launchWritten || r.letGo) return;
    r.letGo = true, r.holding = false, r.launchArrived = true, r.launchPoint = false;
    if (ABioPawn* const p = r.thrower.Get()) p->m_eGrenadeThrowAnimationState = kStepStop, AddNoLaunch(p, r.active.Get(), r.name);
    r.launchWritten = r.stopWritten = true;
    counters::Add("grenades: shown throw let go", r.name, "key %u: %s", r.key, why);
    if (ThrowerLine(r.name)) Log("grenades: shown throw %u of %s let go with no launch: %s", r.key, r.name.c_str(), why);
}

void End(Shown& r, char const* why, bool keepFrisbee) {
    if (r.finished || r.givenBack) return;
    LetGo(r, why);
    WriteStop(r);
    if (!keepFrisbee) DestroyFrisbee(r, why);
    r.givenBack = keepFrisbee;
    r.finished = !keepFrisbee || !r.frisbee.Get();
    counters::Add("grenades: shown end", r.name, "key %u: %s", r.key, why);
}

bool HasGrenadesHere(ABioPawn* c) {
    UBioPawnBehavior* const b = c ? c->m_oBehavior : nullptr;
    ABioPlayerSquad* const squad = b && b->Squad && b->Squad->IsA(ABioPlayerSquad::StaticClass()) ? static_cast<ABioPlayerSquad*>(b->Squad) : nullptr;
    if (!squad) return false;
    ABioPlayerSquad_execHasGrenades_Parms h;
    h.pPawn = c;
    CallFunction(squad, L"HasGrenades", &h, true);
    return h.ReturnValue != 0;
}

uint64_t Place(char const* site, std::string const& thrower) {
    return mecoop::wire::PathHash(std::string("grenades ") + site + " " + thrower);
}

bool TryStart(Shown& r) {
    ABioPawn* const c = r.thrower.Get();
    if (!c || !c->m_oBehavior) return r.refusal = proto::GrenadeResult::CopyGone, Drop(r, "its thrower is gone"), true;
    UBioPawnBehavior* const b = c->m_oBehavior;
    if (b->m_bIsDead) return r.refusal = proto::GrenadeResult::CopyDead, Drop(r, "its thrower is dead"), true;
    if (c == OurPawn()) return Drop(r, "its thrower is the pawn we play"), true;
    if (r.hostSide && net::PartnerDrivenPawn(r.slot) != c) return r.refusal = proto::GrenadeResult::CopyGivenBack, Drop(r, "our copy is the AI's (given back)"), true;
    if (UBioActiveGrenade* const old = GrenadeActiveOf(c); old && Live(old->m_stuckGrenade)) {
        Log("grenades: WARNING shown throw %u of %s: its copy still holds a live stuck grenade %s: its start would detonate", r.key, r.name.c_str(),
            FullName(old->m_stuckGrenade).c_str());
        net::Diverged("a showing copy's throw would detonate (grenades)", Place("would detonate", net::PlaceKeyOf(c, r.name)));
        return Drop(r, "a live stuck grenade on the copy"), true;
    }
    if (UBioActive* const modal = b->m_oCurrentModalActive) {
        if (modal->IsA(UBioActiveSelectWeapon::StaticClass())) {
            if (!r.waitLogged) r.waitLogged = true, counters::Add("grenades: shown start waits for a weapon switch", r.name);
            return false;
        }
        if (grenades::ShownThrowEnding(c)) {
            if (!r.stopWaitLogged) r.stopWaitLogged = true, counters::Add("grenades: shown start waits for the previous shown throw's stop", r.name);
            return false;
        }
        std::string const was = FullName(modal);
        casts::EndModalActive(c, "a shown throw's occupant");
        if (b->m_oCurrentModalActive) {
            Log("grenades: WARNING shown throw %u of %s: its modal slot still holds %s after CancelActive: not started", r.key, r.name.c_str(),
                FullName(b->m_oCurrentModalActive).c_str());
            net::Diverged("a shown throw's slot held (grenades)", Place("slot held", net::PlaceKeyOf(c, r.name)));
            return Drop(r, "its slot held after CancelActive"), true;
        }
        counters::Add("grenades: shown start cancelled the slot's occupant", r.name, "%s", was.c_str());
    }
    UBioActiveGrenade* const a = AnsweredThrow(c, !r.hostSide);
    if (!a) {
        if (r.hostSide && !HasGrenadesHere(c)) {
            r.refusal = proto::GrenadeResult::NoGrenades;
            counters::Add("grenades host: player 2's throw refused: no grenades left here", r.name);
            return Drop(r, "no grenades left here"), true;
        }
        Log("grenades: WARNING shown throw %u of %s: AcquireActive refused it (launcher %s, combat state %u, port arms %d, modal %s)", r.key & proto::kCastKeyCounter,
            r.name.c_str(), FullName(b->SecondaryWeapon).c_str(), static_cast<unsigned>(b->m_eCombatState), c->bInPortArms ? 1 : 0,
            FullName(b->m_oCurrentModalActive).c_str());
        net::Diverged("a shown throw's start refused (grenades)", Place("start refused", net::PlaceKeyOf(c, r.name)));
        return Drop(r, "AcquireActive refused it"), true;
    }
    if (a->m_state == kDetonator) {
        Log("grenades: WARNING shown throw %u of %s: its start took the detonator branch", r.key, r.name.c_str());
        net::Diverged("a showing copy's start detonated (grenades)", Place("start detonated", net::PlaceKeyOf(c, r.name)));
        CancelActive(c);
        return Drop(r, "its start took the detonator branch"), true;
    }
    r.started = true, r.active = a, r.holding = !Without(kHold);
    AnswerPartner(r, proto::GrenadeResult::Started);
    counters::Add(r.hostSide ? "grenades host: player 2's throw started on our copy" : "grenades: shown start", r.name, "key %u", r.key & proto::kCastKeyCounter);
    if (ThrowerLine(r.name)) Log("grenades: shown throw %u of %s started: active %s, holding %d", r.key, r.name.c_str(), FullName(a).c_str(), r.holding ? 1 : 0);
    return true;
}

AActor* ActorHere(proto::ObjectRef const& ref) {
    if (ref.kind == proto::RefKind::None) return nullptr;
    UObject* const o = net::ResolveRef(ref);
    return o && o->IsA(AActor::StaticClass()) ? static_cast<AActor*>(o) : nullptr;
}

bool Resolves(Edge const& e) {
    if (auto const* s = std::get_if<proto::GrenadeStart>(&e)) {
        AActor* const t = ActorHere(s->thrower);
        return t && t->IsA(ABioPawn::StaticClass());
    }
    if (auto const* k = std::get_if<proto::GrenadeStick>(&e)) return k->onto.kind == proto::RefKind::None || ActorHere(k->onto);
    return true;
}

bool Waits(Edge const& e, bool driven, uint8_t world, uint32_t pass) {
    if (!driven || world != EdgeWorld(e)) return false;
    uint32_t const p = EdgePass(e);
    if (pass < p) return true;
    return pass == p && !Resolves(e);
}

void ApplyStart(proto::GrenadeStart const& m, bool replayed, bool hostSide) {
    AActor* const t = ActorHere(m.thrower);
    ABioPawn* const thrower = t && t->IsA(ABioPawn::StaticClass()) ? static_cast<ABioPawn*>(t) : nullptr;
    int const slot = hostSide ? proto::CastKeySlot(m.key) : 0;
    if (hostSide && (!thrower || net::PartnerDrivenPawn(slot) != thrower)) {
        Shown r;
        r.hostSide = true, r.key = m.key, r.name = thrower ? NameOf(thrower) : "?", r.slot = slot;
        r.refusal = thrower ? proto::GrenadeResult::CopyGivenBack : proto::GrenadeResult::CopyGone;
        Drop(r, thrower ? "its thrower isn't the copy player 2 commands here" : "its thrower isn't here");
        return;
    }
    if (!thrower) {
        if (replayed) {
            Log("grenades: WARNING the host's throw %u: its thrower not here after our replay ran its pass", m.key);
            net::Diverged("a shown throw's thrower missing (grenades)", Place("thrower missing", m.thrower.kind == proto::RefKind::Actor ? "id " + std::to_string(m.thrower.id) : m.thrower.path));
        }
        return counters::Add("grenades: a GrenadeStart not shown", "its thrower", "key %u", m.key);
    }
    for (Shown& old : g_shown)
        if (!old.finished && old.thrower.Is(thrower)) {
            if (!old.started) Drop(old, "a new throw of its thrower");
            else End(old, "a new throw of its thrower", true);
        }
    Shown r;
    r.key = m.key, r.thrower = thrower, r.name = NameOf(thrower), r.hostSide = hostSide, r.slot = slot;
    g_shown.push_back(std::move(r));
    TryStart(g_shown.back());
}

void ApplyLaunch(proto::GrenadeLaunch const& m) {
    Shown* const r = ShownByKey(m.key);
    if (!r || r->finished) return counters::Add("grenades: an edge of a throw not shown here", "GrenadeLaunch");
    if (!m.launched) return LetGo(*r, "the host's step 2 launched nothing");
    r->launchArrived = true, r->launchPoint = true, r->hostLaunched = true;
    std::memcpy(r->point, m.point, sizeof r->point);
}

void StickNow(Shown& r) {
    ABioGrenadeProjectileFrisbee* const f = r.frisbee.Get();
    if (!f) return;
    r.stickOwed = false, r.stickApplied = true;
    if (Without(kStick)) return counters::Add("grenades: test: the host's stick not applied", r.name);
    if (!r.ownTouched) counters::Add("grenades: the host's stick came before the shown frisbee's own touch", r.name);
    AActor* onto = ActorHere(r.stick.onto);
    if (!onto) {
        if (r.stick.onto.kind != proto::RefKind::None) counters::Add("grenades: a stick's actor not here (the world)", r.name);
        onto = f->WorldInfo;
    }
    AActor_execSetLocation_Parms sl;
    sl.NewLocation = Vec(r.stick.location);
    CallFunction(f, L"SetLocation", &sl, true);
    ABioGrenadeProjectileFrisbee_eventStick_Parms st;
    st.HitActor = onto, st.HitLocation = Vec(r.stick.location), st.HitNormal = Vec(r.stick.normal);
    g_ownStick = true;
    CallFunction(f, L"Stick", &st, true);
    g_ownStick = false;
    counters::Add("grenades: shown stick", r.name, "key %u on %s", r.key, NameOf(onto).c_str());
    if (ThrowerLine(r.name))
        Log("grenades: shown throw %u of %s stuck at the host's %.0f %.0f %.0f on %s (stuck %d)", r.key, r.name.c_str(), r.stick.location[0], r.stick.location[1],
            r.stick.location[2], NameOf(onto).c_str(), f->m_bIsStuck ? 1 : 0);
}

void ExplodeNow(Shown& r) {
    ABioGrenadeProjectileFrisbee* const f = r.frisbee.Get();
    r.explodeOwed = false, r.explodeApplied = true;
    if (!f) {
        counters::Add("grenades: the host's blast with no frisbee here (no picture)", r.name);
        if (ThrowerLine(r.name)) Log("grenades: shown throw %u of %s: the host's blast at %.0f %.0f %.0f, no frisbee here", r.key, r.name.c_str(), r.blast.location[0],
                                     r.blast.location[1], r.blast.location[2]);
        return;
    }
    if (Without(kBlast)) return counters::Add("grenades: test: the host's blast not applied", r.name);
    if (!r.blast.blast) {
        counters::Add("grenades: shown frisbee ended without a blast (the host's)", r.name, "key %u", r.key);
        return DestroyFrisbee(r, "the host's frisbee gone without a blast");
    }
    if (!f->m_bIsStuck) {
        AActor_execSetLocation_Parms sl;
        sl.NewLocation = Vec(r.blast.location);
        CallFunction(f, L"SetLocation", &sl, true);
    }
    ABioGrenadeProjectileFrisbee_eventDetonate_Parms d;
    g_ownDetonate = true;
    CallFunction(f, L"Detonate", &d, true);
    g_ownDetonate = false;
    counters::Add("grenades: shown blast", r.name, "key %u", r.key);
    if (ThrowerLine(r.name))
        Log("grenades: shown throw %u of %s blew at the host's %.0f %.0f %.0f", r.key, r.name.c_str(), r.blast.location[0], r.blast.location[1], r.blast.location[2]);
    DestroyFrisbee(r, "the host's blast");
}

void ApplyStick(proto::GrenadeStick const& m) {
    Shown* const r = ShownByKey(m.key);
    if (!r) return counters::Add("grenades: an edge of a throw not shown here", "GrenadeStick");
    r->stick = m, r->stickOwed = true;
    if (r->frisbee.Get()) StickNow(*r);
}

void ApplyExplode(proto::GrenadeExplode const& m) {
    Shown* const r = ShownByKey(m.key);
    if (!r) return counters::Add("grenades: an edge of a throw not shown here", "GrenadeExplode");
    r->blast = m, r->explodeOwed = true;
    if (r->frisbee.Get() || !r->askedLaunch || r->frisbeeFound) ExplodeNow(*r);
}

void ApplyEnd(proto::GrenadeEnd const& m) {
    Shown* const r = ShownByKey(m.key);
    if (!r) return counters::Add("grenades: an edge of a throw not shown here", "GrenadeEnd");
    r->endArrived = true;
    if (!r->started && !r->finished) return Drop(*r, "its GrenadeEnd came while its start waited");
    WriteStop(*r);
    if (!r->launchArrived) LetGo(*r, "the host's GrenadeEnd with no launch edge");
    if (r->launchArrived && m.launched != r->hostLaunched) {
        Log("grenades: WARNING shown throw %u of %s: the host's GrenadeEnd says %s, its GrenadeLaunch said %s", r->key, r->name.c_str(),
            m.launched ? "launched" : "not launched", r->hostLaunched ? "a point" : "none");
        net::Diverged("a throw's end and launch edges disagree (grenades)", Place("edges disagree", net::PlaceKeyOf(r->thrower.Get(), r->name)));
    }
}

void Apply(Edge const& e, bool replayed, bool hostSide = false) {
    counters::Add(hostSide ? "grenades host: player 2's edge applied" : "grenades: applied", EdgeName(e));
    if (auto const* s = std::get_if<proto::GrenadeStart>(&e)) return ApplyStart(*s, replayed, hostSide);
    if (auto const* l = std::get_if<proto::GrenadeLaunch>(&e)) return ApplyLaunch(*l);
    if (auto const* k = std::get_if<proto::GrenadeStick>(&e)) return ApplyStick(*k);
    if (auto const* x = std::get_if<proto::GrenadeExplode>(&e)) return ApplyExplode(*x);
    if (auto const* d = std::get_if<proto::GrenadeEnd>(&e)) return ApplyEnd(*d);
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
    if (r.destroyOwed) r.destroyOwed = false, DestroyFrisbee(r, "its own blast (the piece off)");
    if (r.finished) return;
    if (r.givenBack) {
        if (r.stickOwed && r.frisbee.Get()) StickNow(r);
        if (r.explodeOwed) ExplodeNow(r);
        if (!r.frisbee.Get()) r.finished = true;
        return;
    }
    if (!r.started && (!TryStart(r) || !r.started)) return;
    ABioPawn* const c = r.thrower.Get();
    if (!c) return End(r, "its thrower is gone", false);
    if (c->m_oBehavior && c->m_oBehavior->m_bIsDead) return End(r, "its thrower died", false);
    if (r.hostSide && net::PartnerDrivenPawn(r.slot) != c) return End(r, "our copy given back (a scene, spectating, a squad change, a disconnect)", true);
    if (c == OurPawn()) return End(r, "its thrower became the pawn we play", true);
    UBioActiveGrenade* const a = r.active.Get();
    if (r.launchArrived && r.launchPoint && !r.launchWritten) {
        UBioPawnBehavior* const b = c->m_oBehavior;
        bool const ready = b && b->m_eCurrentActionState == kCombatActionState && a && a->m_bStartedThrow;
        if (ready || Without(kLaunchWait)) {
            c->m_eGrenadeThrowAnimationState = kStepLaunch;
            r.launchWritten = true, r.holding = false, r.writtenAt = c->WorldInfo ? c->WorldInfo->TimeSeconds : 0;
            counters::Add("grenades: shown launch written", r.name, "key %u", r.key);
        } else if (!r.launchWaitLogged) {
            r.launchWaitLogged = true;
            counters::Add("grenades: shown launch waits for the copy's combat state", r.name);
            if (ThrowerLine(r.name))
                Log("grenades: shown throw %u of %s: the launch waits (action state %u, started %d, playback %d)", r.key, r.name.c_str(),
                    b ? static_cast<unsigned>(b->m_eCurrentActionState) : 255u, a ? static_cast<int>(a->m_bStartedThrow) : -1,
                    a ? static_cast<int>(a->m_animationPlaybackState) : -1);
        }
    } else if (r.launchWritten && !r.letGo) {
        bool const ticked = c->WorldInfo && c->WorldInfo->TimeSeconds > r.writtenAt;
        if (!r.asked && ticked && !r.unaskedLogged) {
            r.unaskedLogged = true;
            UBioPawnBehavior* const b = c->m_oBehavior;
            counters::Add("grenades: shown launch written but step 2 didn't ask the interface", r.name);
            Log("grenades: WARNING shown throw %u of %s: its step 2 didn't ask for the launch point by the frame start after the write (action state %u, "
                "playback %d, step %d)",
                r.key, r.name.c_str(), b ? static_cast<unsigned>(b->m_eCurrentActionState) : 255u, a ? static_cast<int>(a->m_animationPlaybackState) : -1,
                a ? static_cast<int>(a->m_eGrenadeThrowAnimationState) : -1);
        }
        WriteStop(r);
    }
    if (r.askedLaunch && !r.frisbeeFound && !r.frisbeeLost) {
        r.frisbeeLost = true;
        counters::Add("grenades: a shown launch answered with no launch's return", r.name);
        Log("grenades: WARNING shown throw %u of %s: its launch was answered but no LaunchGrenadeAtPoint returned a frisbee", r.key, r.name.c_str());
    }
    if (r.stickOwed && r.frisbee.Get()) StickNow(r);
    if (r.explodeOwed && (r.frisbee.Get() || r.frisbeeFound || r.frisbeeLost)) ExplodeNow(r);
}

void Tick() {
    for (size_t i = 0; i < g_shown.size(); ++i) TickOne(g_shown[i]);
    std::erase_if(g_shown, [](Shown const& r) {
        if (r.finished && !r.frisbee.Get() && !r.destroyOwed) return true;
        ABioPawn* const c = r.thrower.Get();
        UBioActiveGrenade* const a = r.active.Get();
        Shown const* newest = nullptr;
        for (Shown const& o : g_shown)
            if (o.thrower.Raw() == r.thrower.Raw()) newest = &o;
        bool const running = newest == &r && c && a && c->m_oBehavior && c->m_oBehavior->m_oCurrentModalActive == a;
        return r.endArrived && !running && (r.explodeApplied || !r.askedLaunch || (r.frisbeeFound && !r.frisbee.Get())) && !r.destroyOwed && !r.explodeOwed;
    });
}

std::deque<Edge> g_partner;

struct RelayedThrow {
    uint32_t key = 0;
    bool launch = false, launched = false, end = false, explode = false;
};
std::vector<RelayedThrow> g_relayed;

void EndAll(char const* why) {
    for (Shown& r : g_shown) {
        if (!r.started) r.finished = true;
        else End(r, why, false);
        DestroyFrisbee(r, why);
    }
    g_shown.clear();
    g_fifo.clear(), g_overCap = 0;
    g_partner.clear(), g_delayedAnswers.clear(), g_relayed.clear();
}

void RelayPartnerEdge(Edge const& e) {
    uint32_t const key = EdgeKey(e);
    Edge relay = e;
    std::visit([](auto& m) { Stamp(m.kismetWorld, m.pass); }, relay);
    auto open = std::find_if(g_relayed.begin(), g_relayed.end(), [&](RelayedThrow const& t) { return t.key == key; });
    bool const start = std::holds_alternative<proto::GrenadeStart>(e);
    if (!start && open == g_relayed.end()) return;
    if (!std::visit([](auto const& m) { return net::RelayGrenade(m); }, relay)) return;
    counters::Add("grenades host: a player's edge relayed to the other player", EdgeName(e), "key %u of slot %d", key & proto::kCastKeyCounter,
                  proto::CastKeySlot(key));
    if (start) {
        if (open == g_relayed.end()) g_relayed.push_back({key});
        return;
    }
    if (auto const* l = std::get_if<proto::GrenadeLaunch>(&e)) open->launch = true, open->launched = l->launched;
    if (std::holds_alternative<proto::GrenadeExplode>(e)) open->explode = true;
    if (std::holds_alternative<proto::GrenadeEnd>(e)) open->end = true;
    if (open->end && (!open->launched || open->explode)) g_relayed.erase(open);
}

void RelayOwedEnds() {
    std::erase_if(g_relayed, [](RelayedThrow const& t) {
        if (net::KeyOwnerSends(t.key)) return false;
        if (!t.launch) {
            proto::GrenadeLaunch m{};
            m.key = t.key, m.launched = false;
            Stamp(m.kismetWorld, m.pass);
            net::RelayGrenade(m);
        }
        if (!t.end) {
            proto::GrenadeEnd m{};
            m.key = t.key, m.launched = t.launch && t.launched;
            Stamp(m.kismetWorld, m.pass);
            net::RelayGrenade(m);
        }
        if (t.launch && t.launched && !t.explode) {
            proto::GrenadeExplode m{};
            m.key = t.key, m.blast = false;
            Stamp(m.kismetWorld, m.pass);
            net::RelayGrenade(m);
        }
        counters::Add("grenades host: a relayed throw ended for the other player (its player's edges can't come)", "", "key %u of slot %d",
                      t.key & proto::kCastKeyCounter, proto::CastKeySlot(t.key));
        Log("grenades host: throw %u of slot %d: its player's edges can't come any more: its ends sent to the other player (launch %s, end %s, frisbee %s)",
            t.key & proto::kCastKeyCounter, proto::CastKeySlot(t.key), t.launch ? "came" : "none sent", t.end ? "came" : "sent",
            t.launch && t.launched && !t.explode ? "gone without a blast" : "not launched or ended");
        return true;
    });
}

void HostSideFrameStart() {
    std::erase_if(g_delayedAnswers, [](DelayedAnswer const& d) {
        if (GetTickCount64() < d.dueMs) return false;
        std::string name = "?";
        for (Shown const& r : g_shown)
            if (r.key == d.m.key) name = r.name;
        SendAnswerNow(d.m, name);
        return true;
    });
    while (!g_partner.empty()) {
        Edge const e = g_partner.front();
        g_partner.pop_front();
        RelayPartnerEdge(e);
        Apply(e, false, true);
    }
    RelayOwedEnds();
    Tick();
}

void ClientFrameStart() {
    if (!net::ClientInSession()) {
        if (!g_shown.empty() || !g_fifo.empty() || !g_partner.empty()) {
            counters::Add("grenades: shown throws ended at the session's end", "", "%zu shown, %zu edges held", g_shown.size(), g_fifo.size() + g_partner.size());
            EndAll("the session's end");
        }
        return;
    }
    Release();
    Tick();
}

template <class M>
void Hold(M const& m) {
    if (g_fifo.size() >= kHeldEdges) {
        ++g_overCap;
        static unsigned logged = 0;
        if (logged++ < 20) Log("grenades: WARNING %zu of the host's grenade edges waiting for our replay: the oldest applied at our next frame start", g_fifo.size());
    }
    g_fifo.emplace_back(m);
}

uint32_t g_shownLaunching = 0;
void ShownLaunched(FFrame const* stack) {
    uint32_t const key = std::exchange(g_shownLaunching, 0u);
    Shown* const r = key ? ShownByKey(key) : nullptr;
    if (!r) return;
    ABioGrenadeProjectileFrisbee* const found = LaunchedFrisbee(stack);
    if (!found) {
        r->frisbeeLost = true;
        return counters::Add("grenades: a shown launch that made no frisbee", r->name);
    }
    r->frisbee = found, r->frisbeeFound = true;
    if (!Without(kBlast)) found->LifeSpan = 0;
    counters::Add("grenades: shown frisbee flies", r->name, "key %u", r->key);
    if (ThrowerLine(r->name)) Log("grenades: shown throw %u of %s launched at its launch's return: %s", r->key, r->name.c_str(), FullName(found).c_str());
}

UFunction* Fn(wchar_t const* path) {
    return UObject::FindObject<UFunction>(path);
}

struct Launcher {
    ObjRef<ABioPawn> pawn;
    ObjRef<ABioGrenade> launcher;
    std::string name;
    bool waitLogged = false;
};
std::array<Launcher, net::kPlayerSlots> g_launchers;
struct AnimRead {
    ObjRef<ABioPawn> pawn;
    bool canThrow = true;
};
std::array<AnimRead, net::kPlayerSlots> g_anim;
std::array<std::string, net::kPlayerSlots> g_noItemFor;

ABioPawn* LauncherWanted(size_t i) {
    if (Without(kLauncher)) return nullptr;
    APawn* c = nullptr;
    if (net::HostWithPartner()) {
        c = net::PartnersCompanion(static_cast<int>(i) + 1);
        if (c && !net::PartnerDrives(c)) c = nullptr;
    } else if (net::ClientInSession()) {
        c = i == 0 ? (net::PlayingOurCompanion() ? OurPawn() : nullptr) : net::OtherPlayersCompanion();
        if (i != 0 && c == OurPawn()) c = nullptr;
    }
    return c && c->IsA(ABioPawn::StaticClass()) ? static_cast<ABioPawn*>(c) : nullptr;
}

ABioGrenade* LauncherOf(ABioPawn* p) {
    AWeapon* const w = p && p->m_oBehavior ? p->m_oBehavior->SecondaryWeapon : nullptr;
    return w && w->IsA(ABioGrenade::StaticClass()) ? static_cast<ABioGrenade*>(w) : nullptr;
}

UBioItemGrenade* ShepardsItem() {
    APlayerController* const pc = LocalPlayerController();
    auto* const w = pc && pc->WorldInfo && pc->WorldInfo->IsA(ABioWorldInfo::StaticClass()) ? static_cast<ABioWorldInfo*>(pc->WorldInfo) : nullptr;
    ABioPlayerSquad* const squad = w ? w->m_playerSquad : nullptr;
    APawn* const s = squad ? squad->m_playerPawn : nullptr;
    ABioGrenade* const l = s && s->IsA(ABioPawn::StaticClass()) ? LauncherOf(static_cast<ABioPawn*>(s)) : nullptr;
    return l ? l->m_pItem : nullptr;
}

bool CanThrow(size_t i, ABioPawn* p) {
    AnimRead& anim = g_anim[i];
    if (anim.pawn.Is(p) && anim.pawn.Get()) return anim.canThrow;
    bool can = false;
    if (p && p->Mesh) {
        USkeletalMeshComponent_execFindAnimSequence_Parms find;
        find.AnimSeqName = SFXName("CB_Grenade1", 0);
        CallFunction(p->Mesh, L"FindAnimSequence", &find, true);
        can = find.ReturnValue != nullptr;
    }
    anim.pawn = p, anim.canThrow = can;
    Log("grenades: %s (tag %s, class %s) %s the throw's animation (CB_Grenade1)", FullName(p).c_str(), p && p->Tag.GetName() ? p->Tag.GetName() : "?",
        p && p->Class ? NameOf(p->Class).c_str() : "?", can ? "has" : "lacks");
    return can;
}

void TakeLauncher(size_t i, char const* why) {
    Launcher& e = g_launchers[i];
    ABioPawn* const p = e.pawn.Get();
    ABioGrenade* const l = e.launcher.Get();
    if (p && l) {
        UBioPawnBehavior* const b = p->m_oBehavior;
        if (b && b->m_oCurrentModalActive && b->m_oCurrentModalActive->IsA(UBioActiveGrenade::StaticClass())) {
            if (!e.waitLogged) e.waitLogged = true, counters::Add("grenades: the launcher's take-away waits for its throw's end", e.name);
            return;
        }
        ABioGrenade_execDetachWeaponFromMesh_Parms detach;
        detach.MeshCpnt = p->Mesh;
        CallFunction(l, L"DetachWeaponFromMesh", &detach, true);
        if (b && b->SecondaryWeapon == l) b->SecondaryWeapon = nullptr;
    }
    if (l) {
        alignas(16) unsigned char parms[16] = {};
        CallFunction(l, L"Destroy", parms, true);
        counters::Add("grenades: the launcher taken from our companion", e.name);
        Log("grenades: the launcher taken from %s: %s", e.name.c_str(), why);
    }
    e.pawn = nullptr, e.launcher = nullptr, e.name.clear(), e.waitLogged = false;
}

void MakeLauncher(size_t i, ABioPawn* p, UBioItemGrenade* item) {
    Launcher& e = g_launchers[i];
    UBioPawnBehavior* const b = p->m_oBehavior;
    if (!b) return;
    std::string const name = NameOf(p);
    if (ABioGrenade* const had = LauncherOf(p)) {
        if (had->Owner == p) {
            e.pawn = p, e.launcher = had, e.name = name;
            return Log("grenades: %s holds a launcher already (%s): taken as ours", name.c_str(), FullName(had).c_str());
        }
        static unsigned lines = 0;
        if (lines++ < 5) Log("grenades: WARNING %s holds a launcher %s owned by %s: none made", name.c_str(), FullName(had).c_str(), FullName(had->Owner).c_str());
        return;
    }
    AActor_execSpawn_Parms spawn;
    spawn.SpawnClass = ABioGrenade::StaticClass();
    spawn.SpawnOwner = p;
    spawn.SpawnLocation = p->Location;
    spawn.SpawnRotation = p->Rotation;
    spawn.bNoCollisionFail = 1;
    CallFunction(p, L"Spawn", &spawn, true);
    if (!spawn.ReturnValue || !spawn.ReturnValue->IsA(ABioGrenade::StaticClass())) {
        static unsigned lines = 0;
        if (lines++ < 5) Log("grenades: WARNING Spawn(BioGrenade) on %s gave %s: no launcher", name.c_str(), FullName(spawn.ReturnValue).c_str());
        return;
    }
    auto* const l = static_cast<ABioGrenade*>(spawn.ReturnValue);
    b->SecondaryWeapon = l;
    AActor_execSetOwner_Parms owner;
    owner.NewOwner = p;
    CallFunction(l, L"SetOwner", &owner, true);
    UBioActorType* const t = b->m_oActorType;
    ABioGrenade_execAttachWeaponTo_Parms attach;
    attach.MeshCpnt = p->Mesh;
    attach.BoneName = t && t->IsA(UBioPawnType::StaticClass()) ? static_cast<UBioPawnType*>(t)->m_nmGrenadeSocket : SFXName("Prop01", 0);
    CallFunction(l, L"AttachWeaponTo", &attach, true);
    if (l->m_pDamage) {
        alignas(16) unsigned char parms[16] = {};
        CallFunction(l->m_pDamage, L"InitializeDamageType", parms, true);
    }
    ABioGrenade_execSetItem_Parms set;
    set.pItem = item;
    CallFunction(l, L"SetItem", &set, true);
    e.pawn = p, e.launcher = l, e.name = name, e.waitLogged = false;
    counters::Add("grenades: a launcher made on our companion", name);
    Log("grenades: a launcher made on %s while its player commands it: %s, item %s, damage %s, at %s", name.c_str(), FullName(l).c_str(), FullName(item).c_str(),
        FullName(l->m_pDamage).c_str(), attach.BoneName.GetName() ? attach.BoneName.GetName() : "?");
}

void LauncherFrameStart(size_t i) {
    Launcher& e = g_launchers[i];
    ABioPawn* const want = LauncherWanted(i);
    UBioItemGrenade* const item = want ? ShepardsItem() : nullptr;
    if (e.launcher.Kept() && (!e.launcher.Get() || !e.pawn.Get())) {
        e.pawn = nullptr, e.launcher = nullptr, e.name.clear();
    }
    if (e.launcher.Get() && (!e.pawn.Is(want) || !item)) TakeLauncher(i, !want ? "its player doesn't command it now" : "Shepard has no launcher item");
    if (!want || e.launcher.Get()) {
        if (ABioGrenade* const l = e.launcher.Get(); l && item && l->m_pItem != item) {
            ABioGrenade_execSetItem_Parms set;
            set.pItem = item;
            CallFunction(l, L"SetItem", &set, true);
            Log("grenades: the launcher on %s follows Shepard's item: %s", e.name.c_str(), FullName(item).c_str());
        }
        return;
    }
    if (!CanThrow(i, want)) return;
    if (!item) {
        if (g_noItemFor[i] != NameOf(want)) g_noItemFor[i] = NameOf(want), Log("grenades: no launcher on %s: Shepard has no grenade item here", g_noItemFor[i].c_str());
        return;
    }
    MakeLauncher(i, want, item);
}

void LauncherFrameStart() {
    for (size_t i = 0; i < g_launchers.size(); ++i) LauncherFrameStart(i);
}

}

bool Install() {
    if (g_installed) return true;
    g_fnThrowGrenade = Fn(L"Function SFXGame.BioPawn.ThrowGrenade");
    g_fnStopThrowGrenade = Fn(L"Function SFXGame.BioPawn.StopThrowGrenade");
    g_fnLaunchAtPoint = Fn(L"Function SFXGame.BioGrenade.LaunchGrenadeAtPoint");
    g_fnStick = Fn(L"Function SFXGame.BioGrenadeProjectileFrisbee.Stick");
    g_fnFrisbeeExplode = Fn(L"Function SFXGame.BioGrenadeProjectileFrisbee.Explode");
    g_fnProjectileExplode = Fn(L"Function SFXGame.BioProjectile.Explode");
    g_fnHasGrenades = Fn(L"Function SFXGame.BioPlayerSquad.HasGrenades");
    if (!g_fnThrowGrenade || !g_fnStopThrowGrenade || !g_fnLaunchAtPoint || !g_fnStick || !g_fnFrisbeeExplode || !g_fnProjectileExplode || !g_fnHasGrenades)
        return Log("grenades: WARNING a grenade function not found: no shown throws"), false;
    g_installed = true;
    Log("grenades: the throw's notifies, launch, stick, blast and HasGrenades found");
    return true;
}

void Uninstall() {
    if (!g_shown.empty() || !g_fifo.empty() || !g_partner.empty()) EndAll("the module's unload");
    for (HostThrow& h : g_host)
        if (h.own && h.throwHeld && !h.launchSent) {
            h.letGo = true, h.writeOwed = true, OwnWrite(h);
            Log("grenades: our held throw %u by %s let go at the module's unload: its frisbee may fly here (no module to answer its launch)", h.key & proto::kCastKeyCounter,
                h.name.c_str());
        }
    g_host.clear(), g_hostOwed.clear(), g_answers.clear(), g_noLaunch.clear();
    for (size_t i = 0; i < g_launchers.size(); ++i) {
        TakeLauncher(i, "the module's unload");
        if (g_launchers[i].launcher.Get())
            Log("grenades: the launcher on %s left in place at the unload (its throw runs): the next module takes it as its own", g_launchers[i].name.c_str());
    }
    g_watch = false;
}

bool ShownThrowEnding(ABioPawn* thrower) {
    UBioPawnBehavior* const b = thrower ? thrower->m_oBehavior : nullptr;
    UBioActive* const modal = b ? b->m_oCurrentModalActive : nullptr;
    if (!modal || !modal->IsA(UBioActiveGrenade::StaticClass()) || Without(kEndStop)) return false;
    auto* const a = static_cast<UBioActiveGrenade*>(modal);
    if (a->m_animationPlaybackState <= 1 || a->m_eGrenadeThrowAnimationState == kStepStop) return false;
    for (Shown const& r : g_shown)
        if (r.started && r.thrower.Raw() == thrower && r.active.Raw() == a) return true;
    return false;
}

void BeforeStart(UBioActiveGrenade* active) {
    g_asking = active;
}

void AfterStart(UBioActiveGrenade* active, bool started) {
    g_asking = nullptr;
    if (g_watch && active && Watch())
        Log("grenades: watch: start of %s: %s (state %u)", FullName(ThrowerOf(active)).c_str(), started ? "started" : "refused", static_cast<unsigned>(active->m_state));
    if (!started || !active) return;
    if (net::HostWithPartner()) HostStarted(active);
    else if (net::ClientInSession()) OwnStarted(active);
}

void AfterEnd(UBioActiveGrenade* active, bool ended) {
    if (g_watch && active && Watch()) Log("grenades: watch: end of %s: %s", FullName(ThrowerOf(active)).c_str(), ended ? "ended" : "refused (mid-throw)");
    if (!ended || !active) return;
    std::erase_if(g_noLaunch, [active](NoLaunch const& n) { return n.active.Raw() == active; });
    if (!g_host.empty()) HostEnded(active);
}

void BeforeRelease(APawn* companion) {
    g_orderNoted = false;
    if (!companion || !companion->IsA(ABioPawn::StaticClass())) return;
    auto* const p = static_cast<ABioPawn*>(companion);
    for (HostThrow& h : g_host)
        if (h.own && h.thrower.Raw() == p) OwnLetGo(h, "our companion's release");
    UBioPawnBehavior* const b = p->m_oBehavior;
    UBioActive* const modal = b ? b->m_oCurrentModalActive : nullptr;
    if (!modal || !modal->IsA(UBioActiveGrenade::StaticClass())) return;
    auto* const a = static_cast<UBioActiveGrenade*>(modal);
    if (a->m_bRequestedCoverLean) {
        a->m_bRequestedCoverLean = 0;
        counters::Add("grenades: our throw's cover lean request cleared at the release", NameOf(p));
        Log("grenades: our companion %s's throw from cover at its release: its lean request cleared (its end under the AI makes no lean change; lean "
            "requests %d)",
            NameOf(p).c_str(), p->nCoverLeanRequests);
    }
}

bool OurEntry(char const* entry) {
    if (!net::ClientInSession() || !net::PlayingOurCompanion()) return true;
    APawn* const p = OurPawn();
    if (!p || !p->IsA(ABioPawn::StaticClass()) || CanThrow(0, static_cast<ABioPawn*>(p))) return true;
    Log("grenades: WARNING our grenade (%s): our companion lacks the throw's animation, which every squadmate was read to have: refused", entry);
    notice::HeardRefusal(notice::GameNo::Silent, "our grenade: our companion lacks the throw's animation");
    return false;
}

void OurThrow(char const* entry) {
    if (!OurEntry(entry)) return;
    APlayerController* const pc = LocalPlayerController();
    APawn* const p = OurPawn();
    if (!pc || !p || !p->IsA(ABioPawn::StaticClass()) || !net::PlayingOurCompanion()) return;
    auto* const c = static_cast<ABioPawn*>(p);
    if (!c->m_oBehavior) return;
    alignas(16) unsigned char parms[32] = {};
    CallFunction(c, L"IsInCombatActionState", parms, true);
    if (!*reinterpret_cast<uint32_t*>(parms)) {
        std::memset(parms, 0, sizeof parms);
        CallFunction(c, L"DrawPrimaryWeapon", parms, true);
        return Log("grenades: our grenade (%s): out of combat, the draw", entry);
    }
    std::memset(parms, 0, sizeof parms);
    CallFunction(pc, L"IsAbleToInstigate", parms, true);
    if (!*reinterpret_cast<uint32_t*>(parms)) return Log("grenades: our grenade (%s): not able to instigate", entry);
    UBioPawnBehavior_execAcquireActive_Parms aa;
    aa.clsActive = UBioActiveGrenade::StaticClass();
    aa.bAutoStartActive = 1;
    CallFunction(c->m_oBehavior, L"AcquireActive", &aa, true);
    if (aa.ReturnValue) return Log("grenades: our grenade (%s) for %s: %s", entry, NameOf(c).c_str(), FullName(aa.ReturnValue).c_str());
    UBioPawnBehavior* const b = c->m_oBehavior;
    Log("grenades: our grenade (%s) for %s: refused by the game's start: port arms %d (enabled %d), abilities ALL %d Queue %d Grenades %d, launcher %s, "
        "has grenades %d, combat state %u, cover state %u, the slot %s",
        entry, NameOf(c).c_str(), c->bInPortArms ? 1 : 0, c->bPortArmsEnabled ? 1 : 0, b->m_nALLEnabled, b->m_nQueueEnabled, b->m_nGrenadesEnabled,
        FullName(b->SecondaryWeapon).c_str(), HasGrenadesHere(c) ? 1 : 0, static_cast<unsigned>(b->m_eCombatState),
        static_cast<unsigned>(c->eCoverState), FullName(b->m_oCurrentModalActive).c_str());
    notice::GameRefusal(notice::GameNo::Silent, c->bInPortArms ? "our grenade: the game's start refused it in port arms" : "our grenade: the game's start refused it");
}

void OurOrder() {
    if (!OurEntry("the grenade order: a power bar slot or a menu pick")) return;
    g_orderNoted = true;
}
void AfterOurOrder(APawn* companion) {
    if (!g_orderNoted || !companion) return;
    APlayerController* const pc = LocalPlayerController();
    auto* const w = pc && pc->WorldInfo && pc->WorldInfo->IsA(ABioWorldInfo::StaticClass()) ? static_cast<ABioWorldInfo*>(pc->WorldInfo) : nullptr;
    ABioPlayerSquad* const squad = w ? w->m_playerSquad : nullptr;
    for (int i = 0; squad && i < static_cast<int>(squad->Members.Count()); ++i)
        if (squad->Members.GetData()[i].SquadMember == companion) {
            ABioBaseSquad_execClearTacticalOrders_Parms parms;
            parms.nIndex = i;
            CallFunction(squad, L"ClearTacticalOrders", &parms, true);
        }
}
void OtherOrder() {
    g_orderNoted = false;
}
void OrdersApplied() {
    if (!std::exchange(g_orderNoted, false)) return;
    OurThrow("the grenade order: a power bar slot or a menu pick");
}

bool OurLauncherDamage(APawn* companion, UObject* damage) {
    UObject* const outer = damage ? damage->Outer : nullptr;
    return companion && outer && outer->IsA(ABioGrenade::StaticClass()) && static_cast<ABioGrenade*>(outer)->Owner == companion;
}

bool SelfHitsSent() {
    return !Without(kSelfHit);
}

bool IsShownFrisbee(AActor const* actor) {
    return actor && ShownOfFrisbee(actor) != nullptr;
}

bool ShownFrisbeeHitsOff() {
    return Without(kFrisbeeHits);
}

bool Target(UObject* active, float* point, float) {
    for (auto it = g_shown.rbegin(); it != g_shown.rend(); ++it) {
        Shown& r = *it;
        if (!r.started || r.finished || r.givenBack || r.asked || r.active.Raw() != active) continue;
        r.asked = true;
        if (r.launchArrived && r.launchPoint && !r.letGo && !Without(kLaunch)) {
            point[0] = r.point[0], point[1] = r.point[1], point[2] = r.point[2];
            r.askedLaunch = true;
            g_shownLaunching = r.key;
            counters::Add("grenades: shown launch answered", r.name);
            return true;
        }
        counters::Add(r.letGo ? "grenades: a let-go's step 2: no launch" : "grenades: a shown step 2 with no point yet: no launch", r.name);
        return false;
    }
    static unsigned lines = 0;
    counters::Add("grenades: a throw by a pawn under our controllers not shown by us: no launch");
    if (lines++ < 20) Log("grenades: a throw (active %p) by a pawn under neither a player's nor a Bio AI's controller, not one we show: no launch", static_cast<void*>(active));
    return false;
}

void OnScriptCall(UObject* self, FFrame* stack) {
    if (!g_installed || !stack || !stack->Node) return;
    UFunction* const fn = static_cast<UFunction*>(stack->Node);
    if (fn != g_fnLaunchAtPoint && fn != g_fnStick && fn != g_fnFrisbeeExplode && fn != g_fnThrowGrenade && fn != g_fnStopThrowGrenade) return;
    if (g_watch && Watch()) Log("grenades: watch: %s on %s", fn->Name.GetName(), FullName(self).c_str());
    if ((!net::HostWithPartner() && !net::ClientInSession()) || !stack->Locals) return;
    if (fn == g_fnLaunchAtPoint) return HostLaunch(static_cast<ABioGrenade*>(self), reinterpret_cast<ABioGrenade_eventLaunchGrenadeAtPoint_Parms const*>(stack->Locals));
    if (fn == g_fnStick) {
        auto const* p = reinterpret_cast<ABioGrenadeProjectileFrisbee_eventStick_Parms const*>(stack->Locals);
        g_stickEntry = {static_cast<ABioGrenadeProjectileFrisbee*>(self), p->HitActor, p->HitLocation, p->HitNormal};
        return;
    }
    if (fn == g_fnFrisbeeExplode)
        return HostExplode(static_cast<ABioGrenadeProjectileFrisbee*>(self), reinterpret_cast<ABioGrenadeProjectileFrisbee_execExplode_Parms const*>(stack->Locals));
}

void OnScriptReturn(UObject* self, FFrame* stack) {
    if (!stack) return;
    if (g_stickEntry.frisbee && self == g_stickEntry.frisbee && stack->Node == g_fnStick) return HostStuck(static_cast<ABioGrenadeProjectileFrisbee*>(self));
    if (stack->Node != g_fnLaunchAtPoint) return;
    bool const keyed = g_launching || g_shownLaunching;
    if (g_launching) HostLaunched(stack);
    if (g_shownLaunching) ShownLaunched(stack);
    if (!keyed && self && self->IsA(ABioGrenade::StaticClass()))
        if (ABioGrenadeProjectileFrisbee* const f = LaunchedFrisbee(stack))
            counters::Add("grenades: a frisbee launched by no throw of ours", NameOf(static_cast<ABioGrenade*>(self)->Owner), "%s", FullName(f).c_str());
}

char const* NoLaunchFor(ABioGrenade* launcher) {
    AActor* const thrower = launcher ? launcher->Owner : nullptr;
    if (!thrower) return nullptr;
    for (NoLaunch const& n : g_noLaunch)
        if (n.thrower.Raw() == thrower) return "a let-go";
    if (HostThrow* const h = HostThrowOf(thrower, [](HostThrow const& t) { return t.own && !t.launchSent && !t.ended; }); h && h->answer != Answer::Started) {
        if (!h->letGo) {
            Log("grenades: WARNING our throw %u by %s launches before the host's answer (its hold missed): answered None", h->key & proto::kCastKeyCounter, h->name.c_str());
            OwnLetGo(*h, "its launch came before the host's answer");
        }
        return "our throw not started by the host";
    }
    return nullptr;
}

bool ScriptOverride(UObject* self, FFrame* stack, void* result) {
    if (!g_installed || !stack) return false;
    UFunction* const fn = static_cast<UFunction*>(stack->Node);
    if (fn == g_fnLaunchAtPoint && self && self->IsA(ABioGrenade::StaticClass())) {
        char const* const why = NoLaunchFor(static_cast<ABioGrenade*>(self));
        if (!why) return false;
        std::string const name = NameOf(static_cast<ABioGrenade*>(self)->Owner);
        if (Without(kNone)) return counters::Add("grenades: test: a let-go's launch not answered (a frisbee flies)", name), false;
        std::erase_if(g_noLaunch, [self](NoLaunch const& n) { return n.thrower.Raw() == static_cast<ABioGrenade*>(self)->Owner; });
        if (result) *static_cast<UObject**>(result) = nullptr;
        counters::Add("grenades: a let-go's launch answered None", name, "%s", why);
        if (ThrowerLine(name)) Log("grenades: %s's launch answered None (no frisbee): %s", name.c_str(), why);
        return true;
    }
    if ((fn == g_fnThrowGrenade || fn == g_fnStopThrowGrenade) && !g_host.empty()) {
        HostThrow* const h = HostThrowOf(static_cast<AActor*>(self), [](HostThrow const& t) { return t.own && !t.ended; });
        if (h && h->answer == Answer::Pending && !h->letGo && (fn == g_fnThrowGrenade || h->throwHeld)) {
            (fn == g_fnThrowGrenade ? h->throwHeld : h->stopHeld) = true;
            counters::Add(fn == g_fnThrowGrenade ? "grenades: our ThrowGrenade held for the host's answer" : "grenades: our StopThrowGrenade held for the host's answer",
                          h->name);
            return true;
        }
    }
    if (fn == g_fnHasGrenades) {
        if (g_answeringThrow) {
            if (result) *static_cast<uint32_t*>(result) = 1;
            return true;
        }
        if (!net::HostWithPartner() || !stack->Locals || !self->IsA(ABioPlayerSquad::StaticClass())) return false;
        int const pending = PendingThrows(static_cast<ABioPlayerSquad*>(self));
        if (pending == 0) return false;
        auto const* p = reinterpret_cast<ABioPlayerSquad_execHasGrenades_Parms const*>(stack->Locals);
        UBioPawnBehavior* const b = p->pPawn ? p->pPawn->m_oBehavior : nullptr;
        if (!b) return false;
        UBioPawnBehavior_execGetInventory_Parms gi;
        CallFunction(b, L"GetInventory", &gi, true);
        if (!gi.ReturnValue) return false;
        UBioInventory_execGetInventoryResourceInt_Parms gr;
        gr.eInvResType = 3;
        CallFunction(gi.ReturnValue, L"GetInventoryResourceInt", &gr, true);
        bool const has = gr.ReturnValue - pending > 0;
        counters::Add("grenades host: HasGrenades answered less the pending throws", NameOf(p->pPawn), "%d of %d, %d pending", gr.ReturnValue - pending,
                      gr.ReturnValue, pending);
        if (result) *static_cast<uint32_t*>(result) = has ? 1 : 0;
        return true;
    }
    if (g_shown.empty()) return false;
    if (fn == g_fnThrowGrenade || fn == g_fnStopThrowGrenade) {
        for (Shown& r : g_shown)
            if (r.holding && r.thrower.Raw() == self) {
                if (fn == g_fnStopThrowGrenade) r.stopHeld = true;
                counters::Add(fn == g_fnThrowGrenade ? "grenades: a shown throw's ThrowGrenade held" : "grenades: a shown throw's StopThrowGrenade held", r.name);
                return true;
            }
        return false;
    }
    if (fn == g_fnStick && !g_ownStick && self->IsA(ABioGrenadeProjectileFrisbee::StaticClass())) {
        Shown* const r = ShownOfFrisbee(static_cast<AActor*>(self));
        if (!r) return false;
        if (Without(kStick)) return counters::Add("grenades: a shown frisbee's own stick ran", r->name), false;
        r->ownTouched = true;
        counters::Add("grenades: a shown frisbee's own stick answered", r->name);
        return true;
    }
    if (fn == g_fnProjectileExplode && self->IsA(ABioGrenadeProjectileFrisbee::StaticClass())) {
        Shown* const r = ShownOfFrisbee(static_cast<AActor*>(self));
        if (!r) return false;
        if (!g_ownDetonate) r->destroyOwed = true, counters::Add("grenades: a shown frisbee blew by itself (its picture only)", r->name);
        else counters::Add("grenades: a shown frisbee's blast body answered in our Detonate", r->name);
        return true;
    }
    return false;
}

void OnEdge(proto::GrenadeStart const& m) { Hold(m); }
void OnEdge(proto::GrenadeLaunch const& m) { Hold(m); }
void OnEdge(proto::GrenadeStick const& m) { Hold(m); }
void OnEdge(proto::GrenadeExplode const& m) { Hold(m); }
void OnEdge(proto::GrenadeEnd const& m) { Hold(m); }
void OnPartnerEdge(proto::GrenadeStart const& m) { g_partner.emplace_back(m); }
void OnPartnerEdge(proto::GrenadeLaunch const& m) { g_partner.emplace_back(m); }
void OnPartnerEdge(proto::GrenadeStick const& m) { g_partner.emplace_back(m); }
void OnPartnerEdge(proto::GrenadeExplode const& m) { g_partner.emplace_back(m); }
void OnPartnerEdge(proto::GrenadeEnd const& m) { g_partner.emplace_back(m); }
void OnAnswer(proto::GrenadeAnswer const& m) { g_answers.push_back(m); }

void FrameStart(bool loading) {
    if (loading || g_loadPending) {
        if (!g_holdLogged && (!g_shown.empty() || !g_fifo.empty()))
            g_holdLogged = true, Log("grenades: %zu shown throws and %zu edges held untouched: a load under way", g_shown.size(), g_fifo.size());
        return;
    }
    if (std::exchange(g_holdLogged, false)) Log("grenades: the load didn't go ahead (no map load): the shown throws back in play");
    g_shownLaunching = 0;
    HostFrameStart();
    if (net::HostWithPartner()) HostSideFrameStart();
    else ClientFrameStart();
    LauncherFrameStart();
}

void OnLoadGame() {
    g_loadPending = true;
}

void OnLoadGameReturn(int result) {
    if (result != 1) g_loadPending = false;
}

void OnMapLoadEntry() {
    g_loadPending = false, g_holdLogged = false;
    if (!g_shown.empty() || !g_fifo.empty() || !g_host.empty())
        Log("grenades: a load's start (the engine's map load): dropped unread: %zu shown throws, %zu edges held, %zu throws of ours keyed", g_shown.size(),
            g_fifo.size(), g_host.size());
    g_shown.clear(), g_fifo.clear(), g_overCap = 0;
    g_host.clear(), g_hostOwed.clear();
    g_partner.clear(), g_delayedAnswers.clear(), g_answers.clear(), g_noLaunch.clear(), g_relayed.clear();
    g_launchers = {}, g_anim = {}, g_noItemFor = {};
    g_orderNoted = false;
    g_stickEntry = {};
    g_asking = nullptr;
}

void Command(std::string const& arg) {
    std::istringstream in(arg);
    std::string verb, a1, a2;
    in >> verb >> a1 >> a2;
    if (verb == "test") {
        static struct {
            char const* name;
            Piece piece;
        } const pieces[] = {{"hold", kHold},         {"launch-wait", kLaunchWait}, {"launch", kLaunch}, {"stick", kStick}, {"blast", kBlast},
                            {"launcher", kLauncher}, {"answer", kAnswer},          {"none", kNone},     {"selfhit", kSelfHit},
                            {"frisbeehits", kFrisbeeHits}, {"endstop", kEndStop}};
        if (a1 == "off") return g_without = 0, g_answerDelayMs = 0, Log("grenades: test off: every piece on");
        if (a1 == "without")
            for (auto const& p : pieces)
                if (a2 == p.name) return g_without |= p.piece, Log("grenades: test without %s", p.name);
        if (a1 == "answer-delay") {
            char* end = nullptr;
            unsigned long const ms = std::strtoul(a2.c_str(), &end, 10);
            if (!a2.empty() && end && !*end && ms <= 10000) return g_answerDelayMs = static_cast<unsigned>(ms), Log("grenades: test answer-delay %lu ms", ms);
        }
        return Log("usage: grenades test without hold|launch-wait|launch|stick|blast|launcher|answer|none|selfhit|frisbeehits|endstop | grenades test answer-delay <ms> | "
                   "grenades test off");
    }
    if (verb == "status") {
        Log("grenades: status: %zu shown throws, %zu edges held, %zu throws of ours keyed, test pieces off 0x%x, answer delay %u ms", g_shown.size(),
            g_fifo.size() + g_partner.size(), g_host.size(), g_without, g_answerDelayMs);
        for (Launcher const& e : g_launchers)
            Log("grenades: status: launcher %s on %s; %zu let-gos' launches owed None", FullName(e.launcher.Get()).c_str(), e.name.empty() ? "nobody" : e.name.c_str(),
                g_noLaunch.size());
        for (HostThrow const& h : g_host)
            if (h.own)
                Log("grenades: status: our throw %u by %s: answer %s, held %d/%d, let go %d, launch %s, ended %d", h.key & proto::kCastKeyCounter, h.name.c_str(),
                    h.answer == Answer::Pending ? "pending" : h.answer == Answer::Started ? "started" : "refused", h.throwHeld ? 1 : 0, h.stopHeld ? 1 : 0,
                    h.letGo ? 1 : 0, h.launched ? "sent" : h.launchSent ? "none" : "not yet", h.ended ? 1 : 0);
        for (Shown const& r : g_shown)
            Log("grenades: status: shown %u of %s%s: %s, holding %d, launch %s, asked %d, frisbee %s, stick %s, blast %s, end %s", r.key & proto::kCastKeyCounter, r.name.c_str(),
                r.hostSide ? " (player 2's, on our copy)" : "",
                r.finished ? "finished" : r.started ? "started" : "waiting", r.holding ? 1 : 0,
                r.launchWritten ? "written" : r.launchArrived ? "owed" : "not yet", r.asked ? 1 : 0, r.frisbee.Get() ? "flying" : r.frisbeeFound ? "gone" : "none",
                r.stickApplied ? "applied" : r.stickOwed ? "owed" : "none", r.explodeApplied ? "applied" : r.explodeOwed ? "owed" : "none",
                r.endArrived ? "came" : "not yet");
        return;
    }
    if (verb != "watch" || (a1 != "on" && a1 != "off"))
        return Log("usage: grenades watch on|off | grenades status | grenades test without <piece> | grenades test answer-delay <ms> | grenades test off");
    g_watch = a1 == "on", g_watchLines = 0;
    Log("grenades: watch %s", a1.c_str());
}

}
