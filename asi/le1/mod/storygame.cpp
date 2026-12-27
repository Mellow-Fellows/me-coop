// Copyright © 2026 Konstantin Köppe and Dominik König (Mellow Fellows) and contributors (see CONTRIBUTORS)
// SPDX-License-Identifier: LicenseRef-MellowFellows-Noncommercial-1.0
// See LICENSE.md.
#include "core/lockstep/game.hpp"

#include <type_traits>

#include "conversation.hpp"
#include "galaxy.hpp"
#include "kismetbox.hpp"
#include "mako.hpp"
#include "net.hpp"
#include "partyselect.hpp"
#include "placeable.hpp"
#include "recorder_items.hpp"
#include "screens.hpp"
#include "travel.hpp"
#include "uilock.hpp"

using namespace mecoop;
namespace R = mecoop::record;

namespace storygame {

void OurSession(uint8_t* role, uint8_t* world) {
    MECoopModStatus status{};
    status.size = sizeof status;
    net::Status(status);
    *role = status.role;
    *world = static_cast<uint8_t>(status.world);
}

bool NeedsLevel(net::Effect const& effect, LevelNeed* need) {
    if (auto const* move = std::get_if<proto::ForcedMove>(&effect.message); move && move->baseKey && !move->moverPath.empty()) {
        *need = {move->moverPath, "the host's forced move names a mover whose level can't come here",
                 "the host's forced move onto " + move->moverPath + ": its level isn't asked here (a divergence)",
                 "the host's forced move onto " + move->moverPath + ": its level isn't here yet"};
        return true;
    }
    if (auto const* spawn = std::get_if<proto::ActorSpawned>(&effect.message)) {
        *need = {spawn->level, "a power's spawn's level can't come here",
                 "the host's native spawn " + std::to_string(spawn->n) + ": its level " + spawn->level + " isn't asked here (a divergence)",
                 "the host's native spawn " + std::to_string(spawn->n) + " isn't here yet (its level " + spawn->level + ")"};
        return true;
    }
    if (auto const* m = std::get_if<proto::PlaceableState>(&effect.message)) {
        *need = {m->path, "a placeable's level the host's change names can't come here",
                 "the host's placeable " + m->path + ": its level isn't asked here (a divergence)", "the host's placeable " + m->path + " isn't here yet (its level)"};
        return true;
    }
    return false;
}

bool CountsLevels(net::Effect const& effect) { return std::holds_alternative<proto::StateCheck>(effect.message); }
bool IsCastImpact(net::Effect const& effect) { return std::holds_alternative<proto::CastImpact>(effect.message); }
std::string EffectName(net::Effect const& effect) {
    return std::visit([](auto const& m) { return std::string(proto::RowOf<std::decay_t<decltype(m)>>().name); }, effect.message);
}

bool CopyUp() { return kismetbox::Marked(); }
bool MenuCopyUp() { return screens::Marked(); }

bool IsAnswer(R::GapItem const& g) {
    auto const* u = R::GetIf<R::UiClose>(&g);
    return u && (u->kind == R::UiCloseKind::MessageStep || u->kind == R::UiCloseKind::Tutorial || u->kind == R::UiCloseKind::PartyConfirm);
}

bool IsMenuCall(R::GapItem const& g) {
    auto const* m = R::GetIf<R::ScreenCommand>(&g);
    return m && m->screen == R::Screen::CharacterRecord && !R::PersonalCall(m->call);
}

R::OpRef const* AnsweredStep(R::GapItem const& g) {
    auto const* u = R::GetIf<R::UiClose>(&g);
    return u && u->kind == R::UiCloseKind::MessageStep ? &u->op : nullptr;
}

bool IsScreenItem(R::GapItem const& g) { return R::Holds<R::UiClose>(g) || R::Holds<R::ScreenCommand>(g); }

std::string HoldFor(R::GapItem const& g, bool first) {
    auto const* m = R::GetIf<R::ScreenCommand>(&g);
    if (!m) return {};
    return m->screen == R::Screen::PartySelect       ? partyselect::HoldFor(*m)
           : m->screen == R::Screen::CharacterRecord ? screens::HoldFor(*m)
                                                     : galaxy::HoldFor(*m, first);
}

bool MayEndHold(R::GapItem const& g) {
    auto const* m = R::GetIf<R::ScreenCommand>(&g);
    return !m || !R::PersonalCall(m->call);
}

void PrepareMenuCall(R::GapItem const& g, uint32_t gap) { screens::Prepare(*R::GetIf<R::ScreenCommand>(&g), gap); }

Applied ApplyScreenItem(R::GapItem const& g, UObject* step, Place const& at) {
    if (auto const* m = R::GetIf<R::ScreenCommand>(&g)) {
        if (m->screen == R::Screen::PartySelect) partyselect::OnHostCommand(*m, at.world, at.gap, at.item);
        else if (m->screen == R::Screen::CharacterRecord) screens::OnHostCommand(*m, at.world, at.gap, at.item);
        else galaxy::OnHostCommand(*m, at.world, at.gap, at.item);
        return Applied::Done;
    }
    auto const* u = R::GetIf<R::UiClose>(&g);
    if (!u) return Applied::Done;
    switch (u->kind) {
        case R::UiCloseKind::GalaxyMap: galaxy::OnHostClose(at.gap); return Applied::Done;
        case R::UiCloseKind::MapConfirm: galaxy::OnHostConfirm(*u, at.gap); return Applied::Done;
        case R::UiCloseKind::MessageStep:
        case R::UiCloseKind::Tutorial: {
            kismetbox::Answer const done = kismetbox::ApplyHostAnswer(*u, step, at.gap, at.item);
            return done == kismetbox::Answer::Diverged ? Applied::Diverged : done == kismetbox::Answer::Closed ? Applied::Closed : Applied::Done;
        }
        case R::UiCloseKind::PartyConfirm: return partyselect::OnHostAnswer(*u, at.gap) ? Applied::Closed : Applied::Done;
    }
    return Applied::Done;
}

bool RunsWithCopyUp(R::UnitRuns const& runs, uint32_t gap) { return kismetbox::ApplyUnitRuns(runs, gap); }

WaitingMenu MenuWaiting() {
    if (screens::ShopWaiting()) return {"the host's record went on with no opener for the shop our replay of its pass opened", "shop"};
    if (screens::SpecializationWaiting())
        return {"the host's record went on with no opener for the specialization screen our replay of its pass opened", "screen"};
    if (screens::LockerWaiting())
        return {"the host's record went on with no opener for the crew locker our replay of its pass opened", "locker"};
    if (screens::LootWaiting())
        return {"the host's record went on with no opener for the loot screen our replay of its pass opened", "screen"};
    return {};
}

void OnReplayPaused(uint32_t pass) { kismetbox::OnReplayPaused(pass); }
bool OwnPauseInPass() { return net::OurMissionHackOpened(); }

bool HostRunsWithUnitUp(bool playersOnly, R::UnitRuns* runs) {
    return kismetbox::HostPassStarts(playersOnly, &runs->unit, &runs->pass) || screens::HostPassStarts(runs);
}
void HostPassEnded(uint32_t world, uint32_t pass, bool playersOnly) { kismetbox::HostPassEnded(world, pass, playersOnly); }

bool PerformTransition(R::Transition const& t, Place const& at, std::string* why) { return conversation::PerformHost(t, at.world, at.gap, at.item, why); }
char const* TransitionName(R::TransitionKind kind) { return conversation::TransitionName(kind); }

void ApplySeatChange(uint32_t kind, uint32_t value, UObject* vehicle, std::vector<float> const& places, uint32_t gap) {
    mako::OnHostSeat(kind, value, vehicle, places, gap);
}

bool TravelComing() { return travel::Coming(); }
bool TravelReplayed() { return travel::ReplayCalled(); }
void FollowTravel(std::string const& area, std::string const& startPoint, bool skipCall) { travel::FollowHost(area, startPoint, skipCall); }

void OnSessionEnd(char const* why) {
    screens::Release(why);
    uilock::ReleaseAll(why);
}
void OnDrivenEnd() { placeable::OnDrivenEnd(); }

float StoryTime(AWorldInfo* world) { return world->GameTimeSeconds; }

bool PawnIsDead(APawn* pawn) {
    if (!pawn->IsA(ABioPawn::StaticClass())) return false;
    auto* behavior = static_cast<ABioPawn*>(pawn)->m_oBehavior;
    return behavior && behavior->m_bIsDead;
}

UObject* MakeMember(UObject* holder, std::string const& field) {
    return field == "m_pHackedSquad" && holder->IsA(ABioBaseSquad::StaticClass()) ? net::MakeHackedSquad(holder) : nullptr;
}

bool PlotWriteByProfile() { return rec::PlotWriteByProfile(); }

}
