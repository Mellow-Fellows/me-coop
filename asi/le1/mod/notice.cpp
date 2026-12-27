// Copyright © 2026 Konstantin Köppe and Dominik König (Mellow Fellows) and contributors (see CONTRIBUTORS)
// SPDX-License-Identifier: LicenseRef-MellowFellows-Noncommercial-1.0
// See LICENSE.md.
#include "notice.hpp"

#include <string>
#include <utility>

#include "LESDK/Headers.hpp"
#include "agree.hpp"
#include "common/engine.hpp"
#include "core/base/log.hpp"
#include "core/ui/biosf.hpp"
#include "core/ui/padicon.hpp"
#include "hackwatch.hpp"
#include "heldleave.hpp"
#include "loadscreen.hpp"
#include "mako.hpp"
#include "menusound.hpp"
#include "mirror.hpp"
#include "net.hpp"
#include "screens.hpp"
#include "text.hpp"

using namespace mecoop;

namespace notice {

namespace {

enum Own : size_t {
    kChoice,
    kPaused,
    kAway,
    kCatchingUp,
    kMako,
    kSpectating,
    kWatching,
    kOwnKinds,
};
constexpr char const* kNames[] = {"CHOICE", "PAUSED", "AWAY", "CATCHUP", "MAKO", "SPECTATING", "WATCHING"};
static_assert(sizeof kNames / sizeof *kNames == kOwnKinds);

constexpr int kZ = 360;

Timed g_mako;
mako::Role g_role = mako::Role::None;
double g_awaySinceMs = 0;

Where WhereNow() {
    if (mirror::Following()) return {Place::Nowhere, "the host's character creation followed"};
    if (flash::FindPanel("MainMenu")) return {Place::MainMenu, "the main menu"};
    if (!net::WorldIsLive() || net::ClientLoading()) return {Place::Nowhere, "a load"};
    if (loadscreen::MapLoadScreenUp()) return {Place::Covered, "the loading screen"};
    return {net::InTalkOrCutscene() ? Place::Scene : Place::Open};
}

void Gather(double now, Game::Put put) {
    std::wstring boxHeading, boxLine;
    if (char const* icon = "info"; agree::BoxNotice(&boxHeading, &boxLine, &icon)) put(kChoice, {.heading = boxHeading, .icon = icon, .line = boxLine});
    std::wstring pausedHeading, pausedLine;
    bool away = false;
    std::wstring const leaveHint = heldleave::Hint();
    std::wstring const pausedHint = screens::WheelOffersOptions() ? text::W(text::GameId::OwnOptionsMeanwhile) : leaveHint;
    bool const pausing = net::RemotePaused() || net::PartnerMenuOpen();
    if (pausing && net::PartnerPauseNotice(&pausedHeading, &pausedLine, &away)) {
        if (away) {
            if (!g_awaySinceMs) g_awaySinceMs = now;
            put(kAway, {.heading = text::W(text::GameId::AwayHeading, {pausedHeading}), .icon = "away", .line = text::W(text::GameId::AwayLine),
                        .hint = leaveHint.empty() ? text::W(text::GameId::AwayHint) : leaveHint, .clockSinceMs = g_awaySinceMs});
        } else {
            put(kPaused, {.heading = pausedHeading, .icon = "pause", .line = pausedLine, .hint = pausedHint, .countdownUntilMs = net::RelayedCountdownUntilMs()});
        }
    } else if (int whose = 0; char const* page = screens::PartnerPageWaited(&whose)) {
        if (std::wstring heading = net::PartnerPageNotice(page, whose); !heading.empty())
            put(kPaused, {.heading = heading, .icon = "pause", .line = text::W(text::GameId::PausedUntilDone), .hint = pausedHint});
    }
    if (!away) g_awaySinceMs = 0;
    if (std::wstring heading, line, hint; net::CatchUpNotice(&heading, &line, &hint))
        put(kCatchingUp, {.heading = heading, .icon = "resync", .line = line, .hint = hint});
    mako::Role const role = mako::OurRole();
    bool const passenger = role == mako::Role::Gunner || role == mako::Role::Rider;
    if (passenger && g_role != role) g_mako.Arm();
    if (!passenger) g_mako.Disarm();
    g_role = role;
    if (g_mako.Active(now, kShortMs))
        put(kMako, {.heading = text::W(text::GameId::DrivingHeading, {mako::DriverName()}), .icon = "mako",
                    .line = text::W(role == mako::Role::Rider ? text::GameId::RidingAlong : text::GameId::OnTheGuns), .firstShownMs = &g_mako.firstShownMs});
    if (net::Spectating())
        put(kSpectating, {.heading = text::W(text::Id::SpectatingHeading), .icon = "eye", .line = text::W(text::Id::SpectatingLine),
                          .hint = OnPad() ? text::W(text::Id::SpectatingHintPad, {padicon::Marker(padicon::Button::RS)}) : text::W(text::Id::SpectatingHint)});
    if (std::wstring watching; net::HostPlayersWatching(&watching)) put(kWatching, {.heading = watching, .icon = "eye", .line = text::W(text::Id::WatchingLine)});
    if (hackwatch::OwnHackWatched())
        put(kWatching, {.heading = net::HackWatchersHeading(), .icon = "eye", .line = text::W(text::GameId::WatchingHackLine)});
}

[[maybe_unused]] bool const g_gameSet = (SetGame({
    .kinds = kNames,
    .z = kZ,
    .where = WhereNow,
    .gather = Gather,
    .connection = net::ConnectionNotice,
    .players = net::SessionPlayers,
    .inSession = [] { return net::HostWithPartner() || net::ClientInSession(); },
    .rejoinWaitsForLoad = [] { return net::DesignerNoSave() && net::IsHost(); },
    .world = []() -> void* { return LocalPlayerController(); },
}), true);

constexpr size_t kMaxOwedSounds = 4;
char const* g_owedSounds[kMaxOwedSounds] = {};
size_t g_owedCount = 0;
unsigned g_refusalLines = 0;

char const* SoundOf(GameNo feedback) {
    switch (feedback) {
        case GameNo::UnableToStartPower: return "UnableToStartPower";
        case GameNo::VehicleExitError: return "VehicleExitError";
        default: return nullptr;
    }
}

void Refusal(char const* sound, char const* what, char const* kind) {
    bool const queued = sound && g_owedCount < kMaxOwedSounds;
    if (queued) g_owedSounds[g_owedCount++] = sound;
    if (g_refusalLines++ < 200)
        Log("notice: the game's own refusal (%s)%s: %s%s, no note", what ? what : "?", kind, sound ? sound : "silence, as the game alone",
            sound && !queued ? " (over this frame's cap, not played)" : "");
}

}

void PlayOwedSounds() {
    for (size_t i = 0; i < g_owedCount; ++i)
        if (!menusound::PlayHere(g_owedSounds[i])) Log("notice: the game's own refusal sound %s not played: no GUI manager", g_owedSounds[i]);
    g_owedCount = 0;
}

void GameRefusal(GameNo feedback, char const* what) {
    Refusal(SoundOf(feedback), what, "");
}

void HeardRefusal(GameNo own, char const* what) {
    char const* const sound = SoundOf(own);
    Refusal(sound ? sound : "GuiError", what, ", heard");
}

void Interrupted(Personal what) {
    if (what == Personal::Loot) Info(text::W(text::GameId::LootInterrupted), text::W(text::GameId::LootInterruptedLine), kShortMs, text::W(text::GameId::LootInterruptedHint));
    else Info(text::W(text::GameId::HackInterrupted), text::W(text::GameId::HackInterruptedLine), kShortMs, text::W(text::GameId::HackInterruptedHint));
}

}
