// Copyright © 2026 Konstantin Köppe and Dominik König (Mellow Fellows) and contributors (see CONTRIBUTORS)
// SPDX-License-Identifier: LicenseRef-MellowFellows-Noncommercial-1.0
// See LICENSE.md.
#include "recorder_items.hpp"

#include <algorithm>
#include <cstring>
#include <map>
#include <iterator>
#include <string_view>

#include "core/base/counters.hpp"
#include "core/base/log.hpp"
#include "core/lockstep/game.hpp"
#include "core/lockstep/kismet.hpp"
#include "core/lockstep/lockstep.hpp"
#include "lockstep_items.hpp"
#include "net.hpp"
#include "core/lockstep/recorder_inner.hpp"

using namespace mecoop;
namespace R = mecoop::record;

namespace rec {

namespace {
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
} g_hitPlace, g_knockPlace;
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

constexpr uintptr_t kProfilePushRva = 0xa08d10;
constexpr uintptr_t kShowTutorialRva = 0xabfdf0;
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

uint32_t NextAt(decltype(g_hitPlace)& at, Frame const& f) {
    if (at.obj != f.obj || at.slot != f.slot || at.j != f.j) at = {f.obj, f.slot, f.j, 0};
    return at.n++;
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
        if (auto* hit = R::GetIf<R::Hit>(&inputs[static_cast<size_t>(p.index)].input)) {
            hit->killed = net::HitKilled(p.target.Held(), p.destroyed);
            hit->deathAnim = hit->killed && net::HitPlaysDeathAnim(p.target.Held());
        }
    }
    g_hits.erase(std::remove_if(g_hits.begin(), g_hits.end(), [&](PendingHit const& p) { return p.sub == sub; }), g_hits.end());
}

}

bool RecordHit(AActor* target, R::Hit hit, HitInput* at) {
    if (!Recording() || !target) return false;
    Frame const* f = CallPlaceFrame();
    if (!f || f->muted) return false;
    hit.target = NameOf(target), hit.n = NextAt(g_hitPlace, *f), hit.killed = false;
    float const health = hit.health;
    int const index = AddInput(PlaceOf(*f), std::move(hit), f->obj);
    if (index < 0) return false;
    *at = {g_ctx == Ctx::SubPass, index};
    g_hits.push_back({index, target, health, at->sub, target->bDeleteMe != 0});
    return true;
}

bool SayOfHit(AActor* target, HitInput const& at, HitSays what) {
    for (PendingHit const& p : g_hits) {
        if (p.sub != at.sub || p.index != at.index || !p.target.Is(target)) continue;
        auto& inputs = at.sub ? g_sub.inputs : g_cur.inputs;
        if (at.index < 0 || static_cast<size_t>(at.index) >= inputs.size()) return false;
        auto* const hit = R::GetIf<R::Hit>(&inputs[static_cast<size_t>(at.index)].input);
        if (hit) (what == HitSays::KnockedDown ? hit->knockedDown : hit->cleared) = true;
        return hit != nullptr;
    }
    return false;
}

bool RecordKnockdown(AActor* pawn, float const (&momentum)[3], float const (&place)[3], bool fell, bool cleared) {
    if (!Recording() || !pawn) return false;
    Frame const* f = CallPlaceFrame();
    if (!f || f->muted) return false;
    R::Knockdown k{};
    k.pawn = NameOf(pawn), k.n = NextAt(g_knockPlace, *f), k.fell = fell, k.cleared = cleared;
    for (int i = 0; i < 3; ++i) k.momentum[i] = momentum[i], k.place[i] = place[i];
    return AddInput(PlaceOf(*f), std::move(k), f->obj) >= 0;
}

bool TakeHostKnockdown(AActor* pawn, R::Knockdown* out) {
    if (!Replaying() || g_ctx == Ctx::None || !pawn) return false;
    Frame const* f = CallPlaceFrame();
    if (!f || f->muted) return false;
    R::Knockdown const* k = lockstep::TakeKnockdown(*g_replay, f->obj, f->slot, f->j, pawn);
    if (!k) return false;
    *out = *k;
    return true;
}

bool TakeHostHit(AActor* target, R::Hit* out) {
    if (!Replaying() || g_ctx == Ctx::None || !target) return false;
    Frame const* f = CallPlaceFrame();
    if (!f || f->muted) return false;
    R::Hit const* hit = lockstep::TakeHit(*g_replay, f->obj, f->slot, f->j, target);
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
    R::PlaceableSet const* set = lockstep::TakePlaceableSet(*g_replay, f->obj, f->slot, f->j, placeable, g_inPassEnd);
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

namespace {
uint32_t g_convCallN = 0;
}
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
            Frame const* f = TestFrame();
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
        Frame const* f = TestFrame();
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
    if (!f || f->muted || !f->obj) return false;
    if (f->obj->IsA(UBioSeqAct_MiniGame::StaticClass())) return f->slot == rec::Slot::Activated || f->slot == rec::Slot::Script;
    return f->obj->IsA(UBioSeqAct_SkillGame::StaticClass()) && f->slot == rec::Slot::Activated;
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
    return Replaying() && op && value && g_replay->DrawPending(op, R::DrawSource::Seat, kind, value);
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
    if (g_cur.gap.size() > before && R::Holds<R::ScreenCommand>(g_cur.gap.back()))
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

}

namespace storygame {
using namespace rec;

namespace {
std::string SquadItemText(uint32_t world, R::Squad const& q) {
    static char const* const kForms[] = {"None", "placed", "the player's", "hacked from", "made at run time", "owned by its pawn"};
    static_assert(std::size(kForms) == static_cast<size_t>(R::SquadForm::Owned) + 1);
    std::string t = Fmt("Squad %s: %s", ObjText(world, q.pawn).c_str(), static_cast<size_t>(q.form) < std::size(kForms) ? kForms[static_cast<size_t>(q.form)] : "an unknown form");
    if (q.form != R::SquadForm::None && q.form != R::SquadForm::Player) t += " " + ObjText(world, q.squad);
    if (q.form != R::SquadForm::None && !q.member) t += ", not in its member list";
    return t;
}

std::string CollisionItemText(uint32_t world, R::Collision const& c) {
    return Fmt("Collision %s: %d/%d/%d/%d", ObjText(world, c.pawn).c_str(), (c.bits & 1) ? 1 : 0, (c.bits & 2) ? 1 : 0, (c.bits & 4) ? 1 : 0,
               (c.bits & 8) ? 1 : 0);
}

}

char const* DrawName(R::DrawSource source) {
    static char const* const kNames[] = {"conversation test", "player clear", "start check", "seat", "hack owner", "timer clock", "factory try", "loot owner", "tutorial gate"};
    constexpr size_t kFirst = static_cast<size_t>(R::DrawSource::ConvTest);
    static_assert(std::size(kNames) + kFirst == R::kDrawSources, "a draw without a name");
    size_t const i = static_cast<size_t>(source);
    return i >= kFirst && i < R::kDrawSources ? kNames[i - kFirst] : "draw";
}

char const* InputName(size_t index) {
    static char const* const kNames[] = {"squad", "collision", "hit", "placeable change", "knockdown"};
    static_assert(std::size(kNames) == std::variant_size_v<R::GameInput>, "an item without a name");
    return index < std::size(kNames) ? kNames[index] : "item";
}

uint32_t InputBytes(R::GameInput const& in) {
    return std::visit(Overload{[](R::Squad const& q) -> uint32_t { return 4 + ObjectBytes(q.pawn) + ObjectBytes(q.squad); },
                               [](R::Collision const& c) -> uint32_t { return 3 + ObjectBytes(c.pawn); },
                               [](R::Hit const& h) -> uint32_t {
                                   return 40 + ObjectBytes(h.target) + static_cast<uint32_t>(h.damageType.size() + h.bone.size() + h.causer.path.size() +
                                                                                            h.damageObject.path.size() + h.physMaterial.path.size());
                               },
                               [](R::PlaceableSet const& c) -> uint32_t { return 3 + ObjectBytes(c.placeable); },
                               [](R::Knockdown const& k) -> uint32_t { return 28 + ObjectBytes(k.pawn); }},
                      in);
}

uint32_t GapBytes(R::GameGapItem const& g) {
    return std::visit(Overload{[](R::Squad const& q) -> uint32_t { return 4 + ObjectBytes(q.pawn) + ObjectBytes(q.squad); },
                               [](R::Collision const& c) -> uint32_t { return 3 + ObjectBytes(c.pawn); },
                               [](R::UiClose const& u) -> uint32_t { return u.kind == R::UiCloseKind::GalaxyMap ? 1 : u.kind == R::UiCloseKind::MessageStep ? 9 : 6; },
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

std::string DrawText(uint32_t world, R::Draw const& d) {
    static char const* const kSources[] = {"ConvTest", "PlayerClear", "StartCheck", "Seat", "HackOwner", "TimerClock", "FactoryTry", "LootOwner", "TutorialGate"};
    constexpr size_t kFirst = static_cast<size_t>(R::DrawSource::ConvTest);
    static_assert(std::size(kSources) + kFirst == R::kDrawSources);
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
    size_t const own = static_cast<size_t>(d.source) - kFirst;
    return Fmt("Draw %s site 0x%x %s n %u value 0x%x", own < std::size(kSources) ? kSources[own] : "of an unknown source", d.siteRva,
               d.variable ? OpText(world, d.variable).c_str() : "-", d.n, d.value);
}

std::string InputText(uint32_t world, R::GameInput const& in) {
    return std::visit(Overload{[&](R::Squad const& q) { return SquadItemText(world, q) + ExactText(q.exact); },
                               [&](R::Collision const& c) { return CollisionItemText(world, c) + ExactText(c.exact); },
                               [&](R::Hit const& h) {
                                   return Fmt("Hit %s n %u: %.1f (health %.0f shield %.0f before%s%s%s)", ObjText(world, h.target).c_str(), h.n,
                                              h.amount, h.health, h.shield, h.killed ? h.deathAnim ? ", killed, death animation" : ", killed" : "", h.knockedDown ? ", knocked down" : "",
                                              h.cleared ? ", the player's input reset" : "");
                               },
                               [&](R::PlaceableSet const& c) {
                                   return Fmt("PlaceableSet %s %s%s", ObjText(world, c.placeable).c_str(), c.taken ? "taken" : "refused",
                                              c.completed ? ", completed in its call" : "");
                               },
                               [&](R::Knockdown const& k) {
                                   return Fmt("Knockdown %s n %u: %smomentum %.0f %.0f %.0f%s", ObjText(world, k.pawn).c_str(), k.n, k.fell ? "" : "refused, ", k.momentum[0],
                                              k.momentum[1], k.momentum[2], k.cleared ? ", the player's input reset" : "");
                               }},
                      in);
}

std::string GapText(uint32_t w, R::GameGapItem const& g) {
    return std::visit(Overload{[&](R::Squad const& q) { return SquadItemText(w, q); },
                               [&](R::Collision const& c) { return CollisionItemText(w, c); },
                     [&](R::UiClose const& u) { return Fmt("UiClose %s command %u context %d op %u", R::UiCloseName(u.kind), u.command, u.context, u.op); },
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
                      g);
}

bool RecordTalkCut(UBioConversation*) { return false; }

void LogItems() {
    if (g_clear.recorded || g_clear.outside || g_clear.answered || g_clear.own || g_clear.picture || g_clear.atReturn || g_clear.notReplaying ||
        g_clear.resets)
        Log("rec X3: the player's clears: recorded %u, outside a recorded frame %u; the host's answers taken %u (at a matinee update's return %u), "
            "ours without one %u, a picture's %u, ours outside a replayed unit %u; the host's input resets between passes recorded %u",
            g_clear.recorded, g_clear.outside, g_clear.answered, g_clear.atReturn, g_clear.own, g_clear.picture, g_clear.notReplaying, g_clear.resets);
    if (g_startCheck.recorded || g_startCheck.outside || g_startCheck.answered || g_startCheck.own)
        Log("rec X3: the conversation starts' player checks: recorded %u (refused %u), outside a recorded frame %u; the host's answers taken %u, "
            "ours without one %u", g_startCheck.recorded, g_startCheck.refused, g_startCheck.outside, g_startCheck.answered, g_startCheck.own);
}

void ItemsForget() { g_hits.clear(), g_hitPlace = {}, g_knockPlace = {}; }
void ItemsUnitStarts() { g_hitPlace = {}, g_knockPlace = {}; }
void ItemsUnitEnds(bool sub) { FinalizeHits(sub); }
void ItemsHostCallStarts() { g_convCallN = 0; }
void GapDiffs(bool) {}
bool IsCallDraw(R::DrawSource source) { return source == R::DrawSource::ConvTest; }

bool IsProfilePush(uintptr_t function) { return function == kProfilePushRva; }
bool OnlyHostCalls(UObject*, R::Slot) { return false; }
bool OnlyHostWrites(uintptr_t function, UObject* step) {
    return function == kShowTutorialRva && !step->IsA(UBioSeqAct_ShowTutorial::StaticClass()) && !step->IsA(UBioSeqAct_ShowLatentTutorial::StaticClass());
}

}
