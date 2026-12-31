// Copyright © 2026 Konstantin Köppe and Dominik König (Mellow Fellows) and contributors (see CONTRIBUTORS)
// SPDX-License-Identifier: LicenseRef-MellowFellows-Noncommercial-1.0
// See LICENSE.md.
#include "knockrecord.hpp"

#include <cmath>
#include <cstdarg>
#include <cstdio>
#include <map>
#include <memory>
#include <set>
#include <utility>
#include <vector>

#include "LESDK/Headers.hpp"
#include "common/engine.hpp"
#include "common/protocol.hpp"
#include "core/base/loader_guard.hpp"
#include "core/base/log.hpp"
#include "core/base/wrap.hpp"
#include "core/lockstep/lockstep.hpp"
#include "core/lockstep/recorder.hpp"
#include "knockwatch.hpp"
#include "net.hpp"
#include "recorder_items.hpp"
#include "statuses.hpp"

using namespace mecoop;

namespace knockrecord {

namespace R = mecoop::record;

namespace {

constexpr uint8_t kLying = 10;

std::string Fmt(char const* fmt, ...) {
    char text[700];
    va_list args;
    va_start(args, fmt);
    vsnprintf(text, sizeof(text), fmt, args);
    va_end(args);
    return text;
}

struct Counts {
    unsigned byHit = 0, hitsLate = 0, inPass = 0, inGap = 0, lying = 0, deadTold = 0, unsynced = 0, notSent = 0, lostCause = 0, openCalls = 0;
    unsigned words = 0, fell = 0, lay = 0, cant = 0, again = 0, notHere = 0, dead = 0, untaken = 0, madeUp = 0, putOff = 0, ended = 0, refused = 0, steered = 0;
    unsigned clears = 0, clearsLost = 0;
    unsigned checks = 0, knocksDiffer = 0, stranded = 0, pastDoor = 0;
};
struct Session {
    Counts n;
    unsigned lines = 0;
};
Session g_s;
constexpr unsigned kLines = 200;
bool Line() { return g_s.lines < kLines && ++g_s.lines; }

struct HitCall {
    uint64_t key;
    FFrame* stack;
    AActor* target;
    HitAt at;
    float momentum[3] = {};
    bool knocked = false;
    float where[3] = {};
    uint64_t word = 0;
};
std::vector<HitCall> g_hits;
struct ScriptCall {
    FFrame* stack;
    ABioPawn* pawn;
    uint64_t hit;
    uint64_t word = 0;
};
std::vector<ScriptCall> g_scripts;
uint64_t g_key = 0;

std::map<uint32_t, uint16_t> g_knocks;
std::set<uint32_t> g_pastDoor;
struct Word {
    uint64_t key;
    uint32_t id;
    std::string how;
    bool putOff = false;
    uint16_t before = 0;
};
std::vector<Word> g_words;
int g_performing = 0;
unsigned g_testMiss = 0, g_testBusy = 0, g_testNoObject = 0, g_testUncounted = 0;
struct Partner {
    uint32_t id = 0;
    uint16_t knocks = 0;
};
std::map<int, Partner> g_partners;

UFunction* g_addImpulse = nullptr;
UFunction* g_proxyTakeDamage = nullptr;
wrap::Wrapped g_impacted{L"Function SFXGame.BioPawnBehavior.GetCanBePhysicsImpacted"};

HitCall* HitOf(uint64_t key) {
    for (HitCall& h : g_hits)
        if (key && h.key == key) return &h;
    return nullptr;
}

UBioPawnType* TypeOf(UBioPawnBehavior* b) {
    return b && b->m_oActorType && b->m_oActorType->IsA(UBioPawnType::StaticClass()) ? static_cast<UBioPawnType*>(b->m_oActorType) : nullptr;
}

std::string MayText(ABioPawn* pawn, std::string* no = nullptr) {
    UBioPawnBehavior* const b = pawn->m_oBehavior;
    UBioPawnType* const type = TypeOf(b);
    bool const enabled = pawn->m_bRagDollEnabled;
    bool const impacted = b && (b->m_bCanBePhysicsImpactedOverride ? b->m_bCanBePhysicsImpacted : type ? type->m_bCanBePhysicsImpacted : b->m_bCanBePhysicsImpacted);
    bool const plot = b && (b->m_bPlotProtectedOverride ? b->m_bPlotProtected : type && type->m_bPlotProtected);
    ABioBaseSquad* const squad = b ? b->Squad : nullptr;
    UObject* const faction = squad && squad->SquadFaction ? squad->SquadFaction->ClassDefaultObject : nullptr;
    bool const known = faction && faction->IsA(UBioFaction::StaticClass());
    bool const immune = known && static_cast<UBioFaction*>(faction)->m_bIsImmuneToPhysics;
    if (no) {
        auto add = [no](bool is, char const* text) {
            if (is) *no += (no->empty() ? "" : ", ") + std::string(text);
        };
        add(pawn->m_bCombatStasis, "m_bCombatStasis");
        add(!enabled, "m_bRagDollEnabled");
        add(!b, "no behaviour");
        add(b && !impacted, "m_bCanBePhysicsImpacted");
        add(plot, "m_bPlotProtected");
        add(b && !squad, "no squad");
        add(squad && !known, "its squad's faction");
        add(immune, "m_bIsImmuneToPhysics of its squad's faction");
    }
    return Fmt("ragdoll enabled %d, behaviour %d, physics impacted %d (override %d), plot protected %d (override %d), squad %s, faction %s, immune %d, stasis %d", enabled,
               b != nullptr, impacted, b && b->m_bCanBePhysicsImpactedOverride, plot, b && b->m_bPlotProtectedOverride, squad ? squad->Name.GetName() : "none",
               faction ? faction->Class->Name.GetName() : "none", immune, pawn->m_bCombatStasis ? 1 : 0);
}

std::string StateText(ABioPawn* pawn) {
    UBioPawnBehavior* const b = pawn->m_oBehavior;
    UBioPawnType* const type = TypeOf(b);
    return Fmt("physics %u, recover state %u, asks again %d, force incurred %.1f of %.1f", pawn->Physics, pawn->m_eRagdollRecoverState, pawn->m_bRetryInitRagdoll ? 1 : 0,
               b ? b->m_fPhysicsForceIncurred : -1.0f, type ? type->m_fPhysicsThreshold : -1.0f);
}

ABioPawn* BioPawnOf(AActor* actor) { return actor && actor->IsA(ABioPawn::StaticClass()) ? static_cast<ABioPawn*>(actor) : nullptr; }

void HostTold(ABioPawn* pawn, uint32_t id, bool lay, char const* how) {
    uint16_t const n = ++g_knocks[id];
    g_s.n.lying += lay;
    if (Line()) Log("knockrecord: our knockdown of %s%s told %s; its number %u; %s", knockwatch::Who(pawn).c_str(), lay ? ", down already," : "", how, n, knockwatch::Where().c_str());
}

void HostDown(ABioPawn* pawn, HitCall* hit, bool lay, bool* cleared) {
    Counts& n = g_s.n;
    bool const dead = net::PawnIsDead(pawn);
    uint32_t const id = net::QuietActorId(pawn);
    if (hit) {
        if (std::exchange(hit->knocked, true)) return;
        if (hit->at.inPass ? rec::SayOfHit(pawn, {hit->at.sub, hit->at.index}, rec::HitSays::KnockedDown) : hit->at.serial && net::HitKnockedDown(hit->at.serial)) {
            ++n.byHit;
            if (!id) return void(++n.unsynced);
            n.deadTold += dead;
            return HostTold(pawn, id, lay, hit->at.inPass ? "with its hit in the pass" : "with its hit");
        }
        n.hitsLate += hit->at.inPass || hit->at.serial;
    }
    if (dead) return void(++n.deadTold);
    if (!id) return void(++n.unsynced);
    float const none[3] = {};
    float const(&momentum)[3] = hit ? hit->momentum : none;
    float const place[3] = {pawn->Location.X, pawn->Location.Y, pawn->Location.Z};
    if (rec::Recording() && !statuses::Adding() && rec::RecordKnockdown(pawn, momentum, place, true, cleared && *cleared)) {
        if (cleared && std::exchange(*cleared, false)) ++n.clears;
        ++n.inPass;
        return HostTold(pawn, id, lay, "alone in the pass");
    }
    proto::Knockdown m;
    m.id = id;
    for (int i = 0; i < 3; ++i) m.momentum[i] = momentum[i], m.place[i] = place[i];
    std::vector<uint64_t> running;
    for (HitCall const& h : g_hits)
        if (h.at.serial) running.push_back(h.at.serial);
    if (!net::StampKnockdown(m, running)) return void(++n.notSent);
    ++n.inGap;
    HostTold(pawn, id, lay, "alone in the gap");
}

ABioPawn* PawnOf(uint32_t want) {
    ABioPawn* pawn = nullptr;
    net::ForEachSyncedPawn([&](uint32_t id, APawn* p) {
        if (id == want) pawn = BioPawnOf(p);
    });
    return pawn;
}

Word* WordOf(uint32_t id) {
    for (Word& w : g_words)
        if (w.id == id) return &w;
    return nullptr;
}
Word* WordAt(uint64_t key) {
    for (Word& w : g_words)
        if (key && w.key == key) return &w;
    return nullptr;
}
Word EndWord(uint64_t key) {
    for (size_t i = 0; i < g_words.size(); ++i) {
        if (g_words[i].key != key) continue;
        Word w = std::move(g_words[i]);
        g_words.erase(g_words.begin() + static_cast<ptrdiff_t>(i));
        return w;
    }
    return {};
}

uint64_t Open(uint32_t id, ABioPawn* pawn, char const* how) {
    Counts& n = g_s.n;
    ++n.words;
    bool const counted = !(g_testUncounted && g_testUncounted--);
    if (counted) ++g_knocks[id];
    else Log("net test: the host's knockdown of id %u left out of our count", id);
    if (!pawn) {
        ++n.notHere;
        if (Line()) Log("knockrecord: the host's knockdown of id %u %s: its pawn isn't here; %s", id, how, knockwatch::Where().c_str());
        return 0;
    }
    if (net::PawnIsDead(pawn)) return ++n.dead, 0;
    if (pawn->Physics == kLying) {
        ++n.lay;
        if (Line()) Log("knockrecord: the host's knockdown of %s %s: ours lies already; %s", knockwatch::Who(pawn).c_str(), how, knockwatch::Where().c_str());
        return 0;
    }
    if (WordOf(id)) {
        ++n.again;
        if (Line()) Log("knockrecord: the host's knockdown of %s %s: the one before is still put off here; %s", knockwatch::Who(pawn).c_str(), how, knockwatch::Where().c_str());
        return 0;
    }
    g_words.push_back({++g_key, id, how, false, static_cast<uint16_t>(Knocks(id) - (counted ? 1 : 0))});
    return g_key;
}

void Refused(ABioPawn* pawn, uint64_t key) {
    Word const w = EndWord(key);
    ++g_s.n.cant;
    std::string no;
    std::string const all = MayText(pawn, &no);
    Log("knockrecord: WARNING the host's knockdown of %s %s: it can't fall here (%s): %s; %s; %s", knockwatch::Who(pawn).c_str(), w.how.c_str(),
        no.empty() ? "none of the fields we read" : no.c_str(), all.c_str(), StateText(pawn).c_str(), knockwatch::Where().c_str());
    net::Diverged("the host's knockdown of a pawn that can't fall here");
}

void Perform(ABioPawn* pawn, float const (&momentum)[3], FVector const& at) {
    if (!pawn->m_oBehavior) return;
    ++g_performing;
    alignas(16) unsigned char parms[64] = {};
    if (momentum[0] || momentum[1] || momentum[2]) {
        auto* const p = reinterpret_cast<UBioPawnBehavior_execAddImpulse_Parms*>(parms);
        p->vMomentum = {momentum[0], momentum[1], momentum[2]};
        p->vHitLocation = at;
        CallFunction(pawn->m_oBehavior, L"AddImpulse", parms, true);
    } else {
        CallFunction(pawn->m_oBehavior, L"InitRagdoll", parms, true);
    }
    --g_performing;
}
void Settle(ABioPawn* pawn, uint64_t key) {
    Word* const w = WordAt(key);
    if (!w || w->putOff) return;
    if (net::PawnIsDead(pawn)) return void((++g_s.n.dead, EndWord(key)));
    Refused(pawn, key);
}
void OpenAndPerform(uint32_t id, ABioPawn* pawn, float const (&momentum)[3], char const* how) {
    uint64_t const key = Open(id, pawn, how);
    bool const push = pawn && !net::PawnIsDead(pawn) && pawn->Physics == kLying;
    if (!key && !push) return;
    Perform(pawn, momentum, pawn->Location);
    if (key) Settle(pawn, key);
}

uint64_t OpenStep(uint32_t id, ABioPawn* pawn) {
    if (g_performing || !lockstep::InUnit() || WordOf(id)) return 0;
    R::Knockdown k;
    if (!rec::TakeHostKnockdown(pawn, &k)) return 0;
    if (k.cleared) net::FollowHostClear("with the host's knockdown of Shepard");
    return k.fell ? Open(id, pawn, "in its pass") : 0;
}

void Fell(ABioPawn* pawn, bool lay, bool* cleared) {
    uint64_t key = 0;
    for (size_t i = g_scripts.size(); i-- > 0;)
        if (g_scripts[i].pawn == pawn) {
            key = g_scripts[i].hit;
            break;
        }
    HostDown(pawn, HitOf(key), lay, cleared);
}

uint64_t CauseOf(ABioPawn* pawn, FFrame* stack) {
    FFrame const* f = stack->PreviousFrame;
    if (!f || !g_addImpulse || f->Node != g_addImpulse) return 0;
    f = f->PreviousFrame;
    if (!f || f->Node != g_proxyTakeDamage) return 0;
    for (; f; f = f->PreviousFrame)
        for (size_t i = g_hits.size(); i-- > 0;)
            if (g_hits[i].stack == f && g_hits[i].target == pawn) return g_hits[i].key;
    ++g_s.n.lostCause;
    if (Line()) Log("knockrecord: a hit's knockdown of %s: its TakeDamage isn't one we noted; %s", knockwatch::Who(pawn).c_str(), knockwatch::Where().c_str());
    return 0;
}

void ClientHitDone(HitCall const& h) {
    Word* const w = WordAt(h.word);
    ABioPawn* const pawn = BioPawnOf(h.target);
    if (!w || w->putOff || !pawn) return;
    if (!net::PawnIsDead(pawn)) {
        ++g_s.n.madeUp;
        if (Line()) Log("knockrecord: the host's knockdown of %s with its hit: ours didn't make it, made now; %s", knockwatch::Who(pawn).c_str(), knockwatch::Where().c_str());
        Perform(pawn, h.momentum, {h.where[0], h.where[1], h.where[2]});
    }
    Settle(pawn, h.word);
}

void Impacted(UObject* self, FFrame* stack, void* result) {
    loaderguard::Frame guard;
    g_impacted.original(self, stack, result);
    if (!result || g_hits.empty() || net::IsHost() || !stack || stack->Node != g_proxyTakeDamage) return;
    AActor* const owner = static_cast<UBioPawnBehavior*>(self)->Owner;
    for (FFrame const* f = stack->PreviousFrame; f; f = f->PreviousFrame)
        for (HitCall const& h : g_hits) {
            if (h.stack != f || h.target != owner) continue;
            uint32_t& answer = *static_cast<uint32_t*>(result);
            g_s.n.steered += (answer != 0) != h.knocked;
            answer = h.knocked ? 1 : 0;
            return;
        }
}

}

bool Install() {
    UObject* const behavior = UBioPawnBehavior::StaticClass() ? UBioPawnBehavior::StaticClass()->ClassDefaultObject : nullptr;
    g_addImpulse = behavior ? FindFunction(behavior, L"AddImpulse") : nullptr;
    g_proxyTakeDamage = behavior ? FindFunction(behavior, L"ProxyTakeDamage") : nullptr;
    if (!g_addImpulse || !g_proxyTakeDamage) return Log("knockrecord: WARNING BioPawnBehavior's AddImpulse or ProxyTakeDamage not found"), false;
    if (wrap::Wrap(g_impacted, &Impacted) && !wrap::IndexMissed(g_impacted)) return true;
    wrap::Unwrap(g_impacted);
    return Log("knockrecord: WARNING BioPawnBehavior.GetCanBePhysicsImpacted not found or can't be wrapped"), false;
}

void Uninstall() { wrap::Unwrap(g_impacted); }

void FrameStart() {
    if (!g_hits.empty() || !g_scripts.empty()) {
        ++g_s.n.openCalls;
        g_hits.clear(), g_scripts.clear();
    }
    for (Word const& w : std::vector<Word>(g_words)) {
        ABioPawn* const pawn = PawnOf(w.id);
        if (!pawn || net::PawnIsDead(pawn)) ++g_s.n.dead, EndWord(w.key);
        else if (!w.putOff) Refused(pawn, w.key);
    }
}

void NewWorld() {
    g_knocks.clear(), g_pastDoor.clear(), g_words.clear(), g_partners.clear();
    g_hits.clear(), g_scripts.clear();
}

void NewSession() {
    NewWorld();
    g_s = {};
}

void ScriptStarts(ABioPawn* pawn, FFrame* stack) {
    ScriptCall call{stack, pawn, CauseOf(pawn, stack)};
    if (net::IsHost()) {
        g_scripts.push_back(call);
        if (pawn->Physics == kLying && !pawn->m_bCombatStasis) Fell(pawn, true, nullptr);
        return;
    }
    uint32_t const id = net::QuietActorId(pawn);
    if (id && !call.hit) call.word = OpenStep(id, pawn);
    g_scripts.push_back(call);
}

void ScriptReturns(FFrame* stack) {
    for (size_t i = g_scripts.size(); i-- > 0;) {
        if (g_scripts[i].stack != stack) continue;
        ScriptCall const c = g_scripts[i];
        g_scripts.resize(i);
        if (c.word) Settle(c.pawn, c.word);
        return;
    }
    for (size_t i = g_hits.size(); i-- > 0;) {
        if (g_hits[i].stack != stack) continue;
        HitCall const h = g_hits[i];
        g_hits.resize(i);
        if (!net::IsHost()) ClientHitDone(h);
        return;
    }
}

bool MayFall(ABioPawn* pawn, bool scripted) {
    uint32_t const id = net::QuietActorId(pawn);
    if (!id) return true;
    if (!scripted) OpenStep(id, pawn);
    if (WordOf(id) || net::PawnIsDead(pawn)) return true;
    if (g_s.n.refused++ < 40)
        Log("knockrecord: %s asked to fall with no knockdown of the host's: it stands; %s; script: %s", knockwatch::Who(pawn).c_str(), knockwatch::Where().c_str(),
            knockwatch::Calls().c_str());
    return false;
}

void Answered(ABioPawn* pawn, bool yes, bool putOff) {
    uint32_t const id = net::QuietActorId(pawn);
    Word* const w = id ? WordOf(id) : nullptr;
    if (!w) return;
    if (net::PawnIsDead(pawn)) return void((++g_s.n.dead, EndWord(w->key)));
    if (yes) {
        Word const done = EndWord(w->key);
        ++g_s.n.fell;
        if (Line())
            Log("knockrecord: the host's knockdown of %s %s: ours fell%s; %s", knockwatch::Who(pawn).c_str(), done.how.c_str(), done.putOff ? ", put off until now" : "",
                knockwatch::Where().c_str());
    } else if (!putOff) {
        Refused(pawn, w->key);
    } else if (!std::exchange(w->putOff, true)) {
        ++g_s.n.putOff;
        if (Line()) Log("knockrecord: the host's knockdown of %s %s: put off, the game's physics is busy; %s", knockwatch::Who(pawn).c_str(), w->how.c_str(), knockwatch::Where().c_str());
    }
}

void Down(ABioPawn* pawn, bool* cleared) { Fell(pawn, false, cleared); }

void ClearLeft(ABioPawn* pawn) {
    ++g_s.n.clears;
    for (size_t i = g_hits.size(); i-- > 0;)
        if (g_hits[i].target == pawn && g_hits[i].at.inPass && rec::SayOfHit(pawn, {g_hits[i].at.sub, g_hits[i].at.index}, rec::HitSays::Cleared)) return;
    float const none[3] = {};
    if (rec::RecordKnockdown(pawn, none, none, false, true)) return;
    ++g_s.n.clearsLost;
    Log("knockrecord: WARNING the player's input reset by %s's knockdown isn't told: the pass takes no input here; %s", knockwatch::Who(pawn).c_str(), knockwatch::Where().c_str());
}

void MatineeTook(uint32_t id) {
    Word* const w = WordOf(id);
    if (!w) return;
    Word const done = EndWord(w->key);
    ++g_s.n.ended;
    if (Line()) Log("knockrecord: the host's knockdown of id %u %s: put off here, and a matinee took the pawn: over; %s", id, done.how.c_str(), knockwatch::Where().c_str());
}

bool Performing() { return g_performing > 0; }

void PastDoor(uint32_t id) { g_pastDoor.insert(id); }

void HostHit(AActor* target, FFrame* stack, HitAt const& at, float const (&momentum)[3]) {
    if (!knockwatch::Watching()) return;
    HitCall h{++g_key, stack, target, at};
    for (int i = 0; i < 3; ++i) h.momentum[i] = momentum[i];
    g_hits.push_back(h);
}

void ClientHit(AActor* target, FFrame* stack, bool knockedDown, FVector const& momentum, FVector const& at) {
    ABioPawn* const pawn = BioPawnOf(target);
    if (!knockwatch::Watching() || !pawn) return;
    HitCall h{++g_key, stack, target, {}, {momentum.X, momentum.Y, momentum.Z}, knockedDown, {at.X, at.Y, at.Z}};
    if (knockedDown) {
        if (uint32_t const id = net::QuietActorId(pawn)) h.word = Open(id, pawn, "with its hit");
        UBioPawnBehavior* const b = pawn->m_oBehavior;
        if (UBioPawnType* const type = TypeOf(b); type && b->m_fPhysicsForceIncurred < type->m_fPhysicsThreshold) b->m_fPhysicsForceIncurred = type->m_fPhysicsThreshold;
    }
    g_hits.push_back(h);
}

void ClientHitNotRun(uint32_t id, APawn* pawn, bool knockedDown) {
    if (!knockwatch::Watching() || !knockedDown || !id) return;
    if (uint64_t const key = Open(id, BioPawnOf(pawn), "with a hit not replayed here")) EndWord(key);
}

void Apply(proto::Knockdown const& m) {
    if (!knockwatch::Watching()) return;
    ABioPawn* const pawn = PawnOf(m.id);
    if (pawn && Line())
        Log("knockrecord: the host's knockdown of %s in the gap comes, ours %.0f from its place", knockwatch::Who(pawn).c_str(),
            std::hypot(pawn->Location.X - m.place[0], pawn->Location.Y - m.place[1], pawn->Location.Z - m.place[2]));
    OpenAndPerform(m.id, pawn, m.momentum, "in the gap");
}

void Untaken(uint32_t id, R::Knockdown const& k, uint32_t pass) {
    if (!knockwatch::Watching()) return;
    ++g_s.n.untaken;
    if (k.cleared) net::FollowHostClear("with the host's knockdown of Shepard, at the pass's end");
    if (!k.fell) return;
    if (Line()) Log("knockrecord: the host's knockdown of id %u in its pass %u (n %u): asked for by none of our calls, made at the pass's end", id, pass, k.n);
    OpenAndPerform(id, id ? PawnOf(id) : nullptr, k.momentum, "in its pass, at its end");
}

void SetTestMiss(unsigned n) {
    if (n != g_testMiss) g_testMiss = n, Log("net test: the next %u hits of the host's on Shepard in a pass not made by our step", n);
}
void SetTestBusy(unsigned n) {
    if (n != g_testBusy) g_testBusy = n, Log("net test: the next %u knockdowns of the host's put off here", n);
}
void SetTestNoObject(unsigned n) {
    if (n != g_testNoObject) g_testNoObject = n, Log("net test: the next %u hits that knock down replayed without their damage object", n);
}
void SetTestUncounted(unsigned n) {
    if (n != g_testUncounted) g_testUncounted = n, Log("net test: the next %u knockdowns of the host's left out of our counts", n);
}
bool TestMiss() { return g_testMiss && g_testMiss--; }
bool TestBusy() { return g_testBusy && g_testBusy--; }
bool TestNoObject() { return g_testNoObject && g_testNoObject--; }

uint16_t Knocks(uint32_t id) {
    auto const it = g_knocks.find(id);
    return it == g_knocks.end() ? 0 : it->second;
}

uint16_t Handled(uint32_t id) {
    Word const* const w = WordOf(id);
    return w ? w->before : Knocks(id);
}

bool PartnerHadAll(int slot, uint32_t id) {
    auto const it = g_partners.find(slot);
    uint16_t const had = it != g_partners.end() && it->second.id == id ? it->second.knocks : 0;
    return static_cast<int16_t>(had - Knocks(id)) >= 0;
}

void FillAnim(uint32_t id, APawn* p, proto::PawnAnim* out) {
    ABioPawn* const pawn = BioPawnOf(p);
    out->knocks = Knocks(id);
    if (pawn && !pawn->bTickIsDisabled && knockwatch::Stranded(pawn)) out->flags |= proto::kAnimStranded;
    if (g_pastDoor.contains(id)) out->flags |= proto::kAnimPastDoor;
}

uint8_t AtCheck(proto::PawnAnim const& host, proto::PawnAnim const& ours, std::string* text) {
    Counts& n = g_s.n;
    ++n.checks;
    bool const knocks = host.knocks != ours.knocks, stranded = (host.flags | ours.flags) & proto::kAnimStranded, pastDoor = (host.flags | ours.flags) & proto::kAnimPastDoor;
    if (!knocks && !stranded && !pastDoor) return 0;
    n.knocksDiffer += knocks, n.stranded += stranded, n.pastDoor += pastDoor;
    auto add = [text](bool is, char const* mark, unsigned theirs, unsigned mine) {
        if (is) *text += (text->empty() ? "" : ", ") + std::string(mark) + " " + std::to_string(theirs) + " there, " + std::to_string(mine) + " here";
    };
    text->clear();
    add(knocks, "knockdowns", host.knocks, ours.knocks);
    add(stranded, "stranded", (host.flags & proto::kAnimStranded) != 0, (ours.flags & proto::kAnimStranded) != 0);
    add(pastDoor, "past the door", (host.flags & proto::kAnimPastDoor) != 0, (ours.flags & proto::kAnimPastDoor) != 0);
    return static_cast<uint8_t>((knocks ? kKnocks : 0) | (stranded ? kStranded : 0) | (pastDoor ? kPastDoor : 0));
}

void PartnerKnocks(int slot, uint32_t id, uint16_t knocks) {
    Partner& p = g_partners[slot];
    if (p.id == id && p.knocks == knocks) return;
    p = {id, knocks};
    if (knocks && Line()) Log("knockrecord: player %d had %u of our %u knockdowns of its companion, id %u", slot + 1, knocks, Knocks(id), id);
}

void LogMay() {
    unsigned n = 0;
    net::ForEachSyncedPawn([&n](uint32_t id, APawn* p) {
        ABioPawn* const pawn = BioPawnOf(p);
        if (!pawn || net::PawnIsDead(pawn)) return;
        ++n;
        Log("knockrecord: may id %u: %s: %s; %s", id, knockwatch::May(pawn) ? "yes" : "no", MayText(pawn).c_str(), knockwatch::Who(pawn).c_str());
    });
    Log("knockrecord: may: %u synced living pawns", n);
}

void LogStats() {
    Counts const& n = g_s.n;
    Log("knockrecord: told: with a hit %u, alone in a pass %u, alone in a gap %u (after a hit that was out already %u); of them down already %u; not told: dead %u, not synced "
        "%u, no partner to tell %u; a hit not found %u, a call's end not seen %u",
        n.byHit, n.inPass, n.inGap, n.hitsLate, n.lying, n.deadTold, n.unsynced, n.notSent, n.lostCause, n.openCalls);
    Log("knockrecord: resets of the player's input told with a knockdown %u, not told %u", n.clears, n.clearsLost);
    Log("knockrecord: the host's words %u: ours fell %u (put off first %u, made up for after its hit %u, at the pass's end %u), lay already %u, the one before still put off %u, dead %u, "
        "not here %u, over with a matinee %u, can't fall here %u; hits steered %u; asked for without a word and refused %u",
        n.words, n.fell, n.putOff, n.madeUp, n.untaken, n.lay, n.again, n.dead, n.notHere, n.ended, n.cant, n.steered, n.refused);
    Log("knockrecord: pawns compared at checks %u: knockdowns differ %u, stranded on either game %u, past the door on either %u", n.checks, n.knocksDiffer, n.stranded, n.pastDoor);
}

}
