// Copyright © 2026 Konstantin Köppe and Dominik König (Mellow Fellows) and contributors (see CONTRIBUTORS)
// SPDX-License-Identifier: LicenseRef-MellowFellows-Noncommercial-1.0
// See LICENSE.md.
#include "lockstep_items.hpp"

#include <cstring>
#include <iterator>
#include <variant>
#include <vector>

#include "common/engine.hpp"
#include "core/base/log.hpp"
#include "core/base/reflect.hpp"
#include "core/lockstep/game.hpp"
#include "core/lockstep/levelstate.hpp"
#include "core/lockstep/kismet.hpp"
#include "core/lockstep/lockstep_inner.hpp"
#include "knockrecord.hpp"
#include "mako.hpp"
#include "recorder_items.hpp"

using namespace mecoop;
namespace R = mecoop::record;

namespace lockstep {
namespace {
enum : size_t { kHitsTaken, kHitsUnnamed, kPlaceableSetsTaken, kSquads, kCollisions, kKnockdownsTaken };

bool Names(Stream const& s, R::ObjectName const& name, UObject* ours) {
    UObject* host = nullptr;
    return ResolveObject(s, name, &host, Life::Named) == Res::Ok && host == ours;
}

void ApplyCollision(R::Collision const& c, char const* where) {
    if (c.pawn.kind != R::ObjectKind::Synced)
        return Divergence("the host's collision change not applied", std::string(where) + ": its pawn isn't a synced one");
    net::ApplyHostCollision(c.pawn.ref, c.bits);
    ++ItemCount(kCollisions);
}

void ApplySquad(Stream const& s, R::Squad const& q, char const* where) {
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
    ++ItemCount(kSquads);
}

std::string ItemComing(Stream const& s, R::Collision const& c) {
    return Coming(s, c.pawn, "a collision change's pawn");
}

std::string ItemComing(Stream const& s, R::Hit const& h) {
    return Coming(s, h.target, "a hit's target");
}

std::string ItemComing(Stream const& s, R::PlaceableSet const& c) {
    return Coming(s, c.placeable, "a placeable change's placeable");
}

std::string ItemComing(Stream const& s, R::Knockdown const& k) {
    return Coming(s, k.pawn, "a knockdown's pawn");
}

std::string ItemComing(Stream const& s, R::Squad const& q) {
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

void SeatInGap(Stream const& s, R::Draw const& d, uint32_t gap) {
    UObject* car = nullptr;
    if (!d.answer.objects.empty() && ResolveObject(s, d.answer.objects.front(), &car) != Res::Ok) car = nullptr;
    std::vector<float> places;
    if (d.answer.kind == R::ValueKind::VectorList && d.answer.vecs.size() % 3)
        return Divergence("the host's seat placements in the gap aren't whole centres", std::to_string(d.answer.vecs.size()) + " words", 0);
    if (d.answer.kind == R::ValueKind::VectorList)
        for (uint32_t b : d.answer.vecs) places.push_back(FloatOf(b));
    storygame::ApplySeatChange(d.siteRva, d.value, car, places, gap);
}

}

R::Hit const* TakeHit(rec::Replay& replay, UObject* op, rec::Slot slot, uint32_t j, AActor* target) {
    R::GameInput const* item = replay.TakeItem(op, slot, j, false, [](Stream const& s, R::GameInput const& g, UObject* ours) {
        auto const* h = std::get_if<R::Hit>(&g);
        return h && Names(s, h->target, ours);
    }, target);
    if (!item) return nullptr;
    ++ItemCount(kHitsTaken);
    return std::get_if<R::Hit>(item);
}

R::Knockdown const* TakeKnockdown(rec::Replay& replay, UObject* op, rec::Slot slot, uint32_t j, AActor* pawn) {
    R::GameInput const* item = replay.TakeItem(op, slot, j, false, [](Stream const& s, R::GameInput const& g, UObject* ours) {
        auto const* k = std::get_if<R::Knockdown>(&g);
        return k && Names(s, k->pawn, ours);
    }, pawn);
    if (!item) return nullptr;
    ++ItemCount(kKnockdownsTaken);
    return std::get_if<R::Knockdown>(item);
}

R::PlaceableSet const* TakePlaceableSet(rec::Replay& replay, UObject* op, rec::Slot slot, uint32_t j, AActor* placeable, bool anyPlace) {
    R::GameInput const* item = replay.TakeItem(op, slot, j, anyPlace, [](Stream const& s, R::GameInput const& g, UObject* ours) {
        auto const* c = std::get_if<R::PlaceableSet>(&g);
        return c && Names(s, c->placeable, ours);
    }, placeable);
    if (!item) return nullptr;
    ++ItemCount(kPlaceableSetsTaken);
    return std::get_if<R::PlaceableSet>(item);
}

}

namespace storygame {
using namespace lockstep;

char const* DrawWords(R::DrawSource source) {
    switch (source) {
        case R::DrawSource::ConvTest: return "a conversation test";
        case R::DrawSource::PlayerClear: return "a player clear";
        case R::DrawSource::StartCheck: return "a conversation start's player check";
        case R::DrawSource::Seat: return "a seat slot's call";
        case R::DrawSource::HackOwner: return "a mission hack's owner";
        case R::DrawSource::TimerClock: return "a designer timer's clock";
        case R::DrawSource::FactoryTry: return "an actor factory's try";
        case R::DrawSource::LootOwner: return "a loot screen's owner";
        case R::DrawSource::TutorialGate: return "a tutorial step's gate";
        default: return "a draw";
    }
}

R::Exact const* ExactOf(R::GameInput const& in) {
    if (auto const* q = std::get_if<R::Squad>(&in)) return &q->exact;
    if (auto const* c = std::get_if<R::Collision>(&in)) return &c->exact;
    return nullptr;
}

char const* InputWords(R::GameInput const& in) {
    return std::holds_alternative<R::Squad>(in) ? "a squad change in " : std::holds_alternative<R::Collision>(in) ? "a collision change in "
           : std::holds_alternative<R::Hit>(in) ? "a hit in "
           : std::holds_alternative<R::Knockdown>(in) ? "a knockdown in " : "a placeable change in ";
}

std::string InputWhat(R::GameInput const& in) {
    if (auto const* q = std::get_if<R::Squad>(&in)) return "squad of synced id " + std::to_string(q->pawn.ref);
    if (auto const* c = std::get_if<R::Collision>(&in)) return "collision of synced id " + std::to_string(c->pawn.ref);
    if (auto const* h = std::get_if<R::Hit>(&in)) return "hit " + std::to_string(h->n) + " in its place";
    if (auto const* k = std::get_if<R::Knockdown>(&in)) return "knockdown " + std::to_string(k->n) + " in its place";
    auto const& x = std::get<R::PlaceableSet>(in);
    return std::string("placeable change, ") + (x.taken ? "taken" : "refused") + (x.completed ? ", completed in its call" : "");
}

std::string Coming(Stream const& s, R::GameInput const& in) {
    return std::visit([&](auto const& x) { return ItemComing(s, x); }, in);
}

std::string Coming(Stream const& s, R::GameGapItem const& g) {
    if (auto const* q = std::get_if<R::Squad>(&g)) return ItemComing(s, *q);
    if (auto const* c = std::get_if<R::Collision>(&g)) return ItemComing(s, *c);
    return {};
}

std::string DrawComing(Stream const& s, R::Draw const& d) {
    if (d.source != R::DrawSource::Seat) return {};
    for (R::ObjectName const& n : d.answer.objects)
        if (std::string why = lockstep::Coming(s, n, "the host's seat's car"); !why.empty()) return why;
    return SeatHold(s, d);
}

bool ApplyInput(Stream const& s, R::GameInput const& in) {
    if (auto const* q = std::get_if<R::Squad>(&in)) return ApplySquad(s, *q, "in the pass"), true;
    if (auto const* c = std::get_if<R::Collision>(&in)) return ApplyCollision(*c, "in the pass"), true;
    return false;
}

bool ApplyGapItem(Stream const& s, R::GameGapItem const& g) {
    if (auto const* q = std::get_if<R::Squad>(&g)) return ApplySquad(s, *q, "in the gap"), true;
    if (auto const* c = std::get_if<R::Collision>(&g)) return ApplyCollision(*c, "in the gap"), true;
    return false;
}

bool NamesTrigger(R::GameInput const&) { return false; }
bool NamesTrigger(R::GameGapItem const&) { return false; }

bool ApplyGapDraw(Stream const& s, R::Draw const& d, uint32_t gap) {
    if (d.source == R::DrawSource::PlayerClear) {
        if (d.value) net::FollowHostClear("at its place between the host's passes");
        return true;
    }
    if (d.source == R::DrawSource::Seat) return SeatInGap(s, d, gap), true;
    return false;
}

bool IsPictureDraw(R::DrawSource source) { return source == R::DrawSource::PlayerClear; }
void TakePictureDraw(UObject* place, R::Draw const& d) {
    rec::OnClearAtReturn(place, d.n);
    if (d.value) net::FollowHostClear("at its matinee update's return");
}

char const* UntakenHow(R::GameInput const& in) {
    return std::holds_alternative<R::Hit>(in) || std::holds_alternative<R::Knockdown>(in) ? "at the pass's end"
           : std::holds_alternative<R::PlaceableSet>(in) ? "not made here" : nullptr;
}

void TakeUntaken(Stream const& s, R::GameInput const& in, uint32_t pass, uint64_t op) {
    if (auto const* h = std::get_if<R::Hit>(&in)) {
        UObject* target = nullptr;
        Res const r = ResolveObject(s, h->target, &target);
        if (r == Res::Ok && target && target->IsA(AActor::StaticClass())) {
            net::ApplyHostHit(static_cast<AActor*>(target), *h, "our step didn't make it");
        } else {
            if (ItemCount(kHitsUnnamed)++ < 20)
                Log("lockstep: WARNING the host's hit at pass %u (%s n %u) on an actor %s: dropped", pass, Hex(op).c_str(), h->n,
                    ReferentText(h->target, r).c_str());
            net::Diverged("the host's hit in its pass on an actor not here alive");
        }
        return;
    }
    if (auto const* k = std::get_if<R::Knockdown>(&in)) return knockrecord::Untaken(k->pawn.kind == R::ObjectKind::Synced ? k->pawn.ref : 0, *k, pass);
    if (auto const* c = std::get_if<R::PlaceableSet>(&in)) {
        UObject* placeable = nullptr;
        bool const named = ResolveObject(s, c->placeable, &placeable) == Res::Ok && placeable;
        Log("lockstep: WARNING the host's placeable change at pass %u (%s, %s%s) not made here: %s", pass, Hex(op).c_str(),
            c->taken ? "taken" : "refused", c->completed ? ", completed in its call" : "",
            named ? kismet::PathOf(placeable).c_str() : "its placeable not found here");
        net::Diverged("the host's placeable change in its pass not made here");
        return;
    }
}

void UnitDone() { net::AfterUnitHits(); }

std::string ItemCountsText() {
    return "host hits taken " + std::to_string(ItemCount(kHitsTaken)) + " (not found " + std::to_string(ItemCount(kHitsUnnamed)) +
           "), host placeable changes taken " + std::to_string(ItemCount(kPlaceableSetsTaken)) +
           ", host knockdowns taken " + std::to_string(ItemCount(kKnockdownsTaken)) + ", ";
}

void BeforeHostEvent(UObject* event) {
    if (event->IsA(UBioSeqEvt_PlayerInput::StaticClass())) CallFunction(event, L"PublishLinkedVariableValues", nullptr, true);
}

}
