// Copyright © 2026 Konstantin Köppe and Dominik König (Mellow Fellows) and contributors (see CONTRIBUTORS)
// SPDX-License-Identifier: LicenseRef-MellowFellows-Noncommercial-1.0
// See LICENSE.md.
#include "notice.hpp"

#include <windows.h>

#include <cstdio>
#include <cstring>
#include <cstdlib>
#include <string>
#include <utility>

#include "LESDK/Headers.hpp"
#include "agree.hpp"
#include "common/engine.hpp"
#include "common/log.hpp"
#include "flash.hpp"
#include "hackwatch.hpp"
#include "loadscreen.hpp"
#include "mako.hpp"
#include "menusound.hpp"
#include "mirror.hpp"
#include "names.hpp"
#include "padicon.hpp"
#include "net.hpp"
#include "screens.hpp"
#include "text.hpp"
#include "ui/movies.hpp"

using namespace mecoop;

namespace notice {

namespace {

constexpr char const* kTag = "MECoopNotice";
constexpr int kZ = 360;
constexpr double kBudgetPx = 520;
constexpr double kHideAfterMs = 400;

constexpr char const* kNames[] = {"LEFT", "ENDED", "CONNECTION", "ANSWER", "INFO", "CHOICE", "PAUSED", "AWAY", "CATCHUP", "MAKO", "SPECTATING", "WATCHING"};
static_assert(sizeof kNames / sizeof *kNames == static_cast<size_t>(Kind::Count));

char const* NameOf(Kind k) {
    return k < Kind::Count ? kNames[static_cast<size_t>(k)] : "none";
}

double NowMs() {
    return static_cast<double>(GetTickCount64());
}

struct Notice {
    Kind kind = Kind::Count;
    std::wstring heading;
    char const* icon = "";
    std::wstring line, hint;
    bool centre = false;
    bool low = false;
    double clockSinceMs = 0;
    double countdownUntilMs = 0;
};

struct Timed {
    bool armed = false;
    double firstShownMs = 0;
    void Arm() { armed = true, firstShownMs = 0; }
    void Disarm() { armed = false, firstShownMs = 0; }
    bool Active(double now, double ms) const { return armed && (!firstShownMs || now - firstShownMs < ms); }
};

Timed g_left, g_mako;
mecoop::proto::LeaveReason g_leftWhy = mecoop::proto::LeaveReason::Left;
bool g_leftJoined = false;
std::wstring g_leftWho;
int g_leftPlayersAt = -1;
mako::Role g_role = mako::Role::None;
double g_awaySinceMs = 0;

struct ShortNote {
    double untilMs = 0;
    unsigned sequence = 0, shown = 0;
    std::wstring heading, line, hint;
    char const* icon = "";
    bool centre = false;
    bool waits = false;
    double ms = 0;
    double firstShownMs = 0;
    void* world = nullptr;
    int lobbySlot = 0;
    void Set(std::wstring h, std::wstring l, double forMs, std::wstring hi, char const* i, bool c, bool waiting) {
        double const now = NowMs();
        if (untilMs && now < untilMs && heading == h && line == l && hint == hi) {
            if (waiting && firstShownMs) firstShownMs = now;
            return void(untilMs = now + forMs);
        }
        untilMs = now + forMs, ++sequence;
        if (!sequence) ++sequence;
        heading = std::move(h), line = std::move(l), hint = std::move(hi), icon = i, centre = c;
        waits = waiting, ms = forMs, firstShownMs = 0, world = waiting ? LocalPlayerController() : nullptr;
    }
    bool Due(double now) {
        if (!untilMs) return false;
        if (waits) {
            if (world != LocalPlayerController()) return untilMs = 0, false;
            if (!firstShownMs) return untilMs = now + ms, true;
            untilMs = firstShownMs + ms;
        }
        if (now < untilMs) return true;
        return untilMs = 0, false;
    }
} g_ended, g_answer, g_info;

UBioSFPanel* g_panel = nullptr;

UBioSFPanel* Ours(UBioSFPanel* held, char const* tag) {
    return held && held == flash::FindPanel(tag) ? held : nullptr;
}
bool g_openFailed = false;
double g_hideAtMs = 0;
Notice g_shown;
std::string g_drawnKey;
std::string g_drawnRect;
std::string g_warned;
double g_builds = 0;
bool g_hidden = false;
char const* g_where = "";

std::string Utf8(std::wstring const& s) {
    return ToUtf8(s);
}

constexpr char const* kMainMenu = "the main menu";
char const* NoNoticeHere() {
    if (g_hidden) return "ui hidden";
    if (mirror::Following()) return "the host's character creation followed";
    if (flash::FindPanel("MainMenu")) return kMainMenu;
    if (!net::WorldIsLive() || net::ClientLoading()) return "a load";
    return nullptr;
}

std::wstring Clock(double ms) {
    unsigned const s = static_cast<unsigned>(ms / 1000);
    wchar_t buf[32];
    swprintf(buf, sizeof buf / sizeof *buf, L"%u:%02u", s / 60, s % 60);
    return buf;
}

std::wstring LineNow(Notice const& n, double now) {
    if (n.countdownUntilMs) {
        unsigned const s = n.countdownUntilMs > now ? (static_cast<unsigned>(n.countdownUntilMs - now) + 999) / 1000 : 0;
        std::wstring line = n.line;
        size_t const at = line.find(L"{n}");
        std::wstring const count = text::W(s == 1 ? text::Id::NoticeSecond : text::Id::NoticeSeconds, {std::to_wstring(s)});
        return at == std::wstring::npos ? line + count : line.replace(at, 3, count);
    }
    return n.clockSinceMs ? n.line + Clock(now - n.clockSinceMs) : n.line;
}

void Gather(Notice (&out)[static_cast<size_t>(Kind::Count)], bool (&active)[static_cast<size_t>(Kind::Count)], double now) {
    for (bool& a : active) a = false;
    auto put = [&](Kind k, std::wstring const& heading, char const* icon, std::wstring line, std::wstring hint, bool centre = false) {
        Notice& n = out[static_cast<size_t>(k)];
        n.kind = k, n.heading = names::CapsMarked(heading), n.icon = icon, n.line = std::move(line), n.hint = std::move(hint);
        n.centre = centre, n.clockSinceMs = 0, n.countdownUntilMs = 0;
        active[static_cast<size_t>(k)] = true;
    };
    if (g_left.armed && g_leftPlayersAt < 0) g_leftPlayersAt = net::SessionPlayers();
    if (g_left.armed && net::SessionPlayers() > g_leftPlayersAt) g_left.Disarm(), g_leftJoined = true;
    if (g_left.Active(now, kEndedMs))
        put(Kind::Left,
            text::W(g_leftWhy == mecoop::proto::LeaveReason::LostConnection ? text::Id::PlayerLostConnection
                    : g_leftWhy == mecoop::proto::LeaveReason::Crashed      ? text::Id::PlayerGameCrashed
                                                                             : text::Id::PlayerLeft,
                    {g_leftWho}),
            g_leftWhy == mecoop::proto::LeaveReason::LostConnection ? "signaloff" : "left",
            net::DesignerNoSave() && net::IsHost() ? text::W(text::Id::RejoinOnLoad, {g_leftWho}) : text::W(text::Id::RejoinMainMenu),
            net::DesignerNoSave() && net::IsHost() ? text::W(text::Id::NoSaveHint) : std::wstring(), true);
    else g_left.Disarm();
    if (g_ended.Due(now)) put(Kind::Ended, g_ended.heading, g_ended.icon, g_ended.line, g_ended.hint, g_ended.centre);
    if (net::ConnectionWords words; net::ConnectionNotice(&words)) {
        put(Kind::Connection, words.heading, words.icon, std::move(words.line), std::move(words.hint), words.important);
        out[static_cast<size_t>(Kind::Connection)].countdownUntilMs = words.countdownUntilMs;
    }
    if (g_answer.Due(now)) put(Kind::Answer, g_answer.heading, g_answer.icon, g_answer.line, g_answer.hint);
    if (g_info.Due(now)) put(Kind::Info, g_info.heading, g_info.icon, g_info.line, g_info.hint, g_info.centre);
    std::wstring boxHeading, boxLine;
    if (char const* icon = "info"; agree::BoxNotice(&boxHeading, &boxLine, &icon)) put(Kind::Choice, boxHeading, icon, std::move(boxLine), L"");
    std::wstring pausedHeading, pausedLine;
    bool away = false;
    std::wstring const pausedHint = screens::WheelOffersOptions() ? text::W(text::Id::OwnOptionsMeanwhile) : std::wstring();
    bool const pausing = net::RemotePaused() || net::PartnerMenuOpen();
    if (pausing && net::PartnerPauseNotice(&pausedHeading, &pausedLine, &away)) {
        if (away) {
            if (!g_awaySinceMs) g_awaySinceMs = now;
            put(Kind::Away, text::W(text::Id::AwayHeading, {pausedHeading}), "away", text::W(text::Id::AwayLine), text::W(text::Id::AwayHint));
            out[static_cast<size_t>(Kind::Away)].clockSinceMs = g_awaySinceMs;
        } else {
            put(Kind::Paused, pausedHeading, "pause", std::move(pausedLine), pausedHint);
            out[static_cast<size_t>(Kind::Paused)].countdownUntilMs = net::RelayedCountdownUntilMs();
        }
    } else if (int whose = 0; char const* page = screens::PartnerPageWaited(&whose)) {
        if (std::wstring heading = net::PartnerPageNotice(page, whose); !heading.empty())
            put(Kind::Paused, heading, "pause", text::W(text::Id::PausedUntilDone), pausedHint);
    }
    if (!away) g_awaySinceMs = 0;
    if (std::wstring heading, line, hint; net::CatchUpNotice(&heading, &line, &hint))
        put(Kind::CatchingUp, heading, "resync", std::move(line), std::move(hint));
    mako::Role const role = mako::OurRole();
    bool const passenger = role == mako::Role::Gunner || role == mako::Role::Rider;
    if (passenger && g_role != role) g_mako.Arm();
    if (!passenger) g_mako.Disarm();
    g_role = role;
    if (g_mako.Active(now, kShortMs)) put(Kind::Mako, text::W(text::Id::DrivingHeading, {mako::DriverName()}), "mako",
                                         text::W(role == mako::Role::Rider ? text::Id::RidingAlong : text::Id::OnTheGuns), L"");
    if (net::Spectating())
        put(Kind::Spectating, text::W(text::Id::SpectatingHeading), "eye", text::W(text::Id::SpectatingLine),
            padicon::Pad(Ours(g_panel, kTag)) ? text::W(text::Id::SpectatingHintPad, {padicon::Marker(padicon::Button::RS)}) : text::W(text::Id::SpectatingHint));
    if (std::wstring watching; net::HostPlayersWatching(&watching)) put(Kind::Watching, watching, "eye", text::W(text::Id::WatchingLine), L"");
    if (hackwatch::OwnHackWatched())
        put(Kind::Watching, net::HackWatchersHeading(), "eye", text::W(text::Id::WatchingHackLine), L"");
}

std::string ActiveList(bool const (&active)[static_cast<size_t>(Kind::Count)]) {
    std::string list;
    for (size_t i = 0; i < static_cast<size_t>(Kind::Count); ++i)
        if (active[i]) list += (list.empty() ? "" : " ") + std::string(kNames[i]);
    return list.empty() ? "none" : list;
}

Notice g_active[static_cast<size_t>(Kind::Count)];
bool g_isActive[static_cast<size_t>(Kind::Count)] = {};

void ClosePanel() {
    if (Ours(g_panel, kTag)) flash::ClosePanel(g_panel);
    g_panel = nullptr, g_drawnKey.clear(), g_hideAtMs = 0;
}

flash::Movie Panel() {
    if (g_panel && !Ours(g_panel, kTag)) {
        if (flash::IsOpen(g_panel)) Log("notice: our panel is gone and another panel has its address: not ours");
        g_panel = nullptr, g_drawnKey.clear(), g_hideAtMs = 0;
    }
    if (!g_panel) {
        g_builds = 0;
        if (!flash::RegisterPanel(kTag, "Notice", ui::kOverlay, ui::kOverlaySize, kZ)) {
            if (!std::exchange(g_openFailed, true)) Log("notice: WARNING our panel type couldn't be registered");
            return flash::Movie();
        }
        g_panel = flash::OpenBarePanel(kTag, true);
        if (!g_panel) {
            if (!std::exchange(g_openFailed, true)) Log("notice: WARNING our panel didn't open");
            return flash::Movie();
        }
        g_openFailed = false;
        bool const real = flash::SetRealTime(g_panel);
        Log("notice: our panel opened (z %d)%s", kZ, real ? "" : "; WARNING its movie not on real time");
        g_drawnKey.clear();
    }
    flash::Movie movie = flash::Movie::Of(g_panel);
    return movie && movie.Defined("notice") ? movie : flash::Movie();
}

void Draw(Notice const& n, double now) {
    if (!Ours(g_panel, kTag) && flash::FindPanel("MessageBox")) return;
    flash::Movie movie = Panel();
    if (!movie) return;
    g_hideAtMs = 0;
    g_panel->IsVisible = 1;
    std::string const heading = Utf8(n.heading), line = Utf8(n.line), hint = Utf8(n.hint);
    double view[4] = {0, 0, 1280, 720};
    flash::StageTransform const t = movie.Transform();
    flash::MovieViewport const vp = movie.Viewport();
    if (t.Valid() && vp.Valid()) {
        view[0] = t.StageX(0), view[1] = t.StageY(0), view[2] = t.StageX(static_cast<float>(vp.width)), view[3] = t.StageY(static_cast<float>(vp.height));
        if (!(view[2] > view[0] && view[3] > view[1])) view[0] = 0, view[1] = 0, view[2] = 1280, view[3] = 720;
    }
    char rect[96];
    snprintf(rect, sizeof rect, "\n%.0f %.0f %.0f %.0f", view[0], view[1], view[2], view[3]);
    char clock[64];
    snprintf(clock, sizeof clock, "\n%.0f\n%.0f", n.clockSinceMs, n.countdownUntilMs);
    std::string const key = std::string(NameOf(n.kind)) + "\n" + n.icon + "\n" + heading + "\n" + line + "\n" + hint + (n.centre ? "\n1" : "\n0") +
                            (n.low ? "\n1" : "\n0") + rect + clock;
    if (key != g_drawnKey) {
        flash::Value args[13];
        args[0] = flash::Value(n.icon), args[1] = flash::Value(heading.c_str()), args[2] = flash::Value(line.c_str());
        args[3] = flash::Value(hint.c_str()), args[4] = flash::Value(n.centre);
        for (int i = 0; i < 4; ++i) args[5 + i] = flash::Value(view[i]);
        args[9] = flash::Value(n.clockSinceMs ? now - n.clockSinceMs : -1.0);
        args[10] = flash::Value(n.countdownUntilMs ? (n.countdownUntilMs > now ? n.countdownUntilMs - now : 0.0) : -1.0);
        args[11] = flash::Value(n.low);
        static std::string const units = text::U(text::Id::NoticeSecond, {"#"}) + "\n" + text::U(text::Id::NoticeSeconds, {"#"});
        args[12] = flash::Value(units.c_str());
        movie.Invoke("notice", nullptr, args, 13);
        if (double const builds = movie.Number("noticeBuilds", 0); builds != g_builds) {
            g_builds = builds;
            if (builds > 1) Log("notice: WARNING the movie made its clips again (%.0f times in this panel): they should be made once", builds);
            else Log("notice: the movie made its clips (once per panel)");
        }
        if (rect != g_drawnRect) {
            g_drawnRect = rect;
            Log("notice: placed in the screen's visible part, stage %.0f %.0f to %.0f %.0f (its viewport %d x %d)", view[0], view[1], view[2], view[3],
                vp.width, vp.height);
        }
        g_drawnKey = key;
        return;
    }
    double const width = movie.Number("noticeWidth", 0);
    if (width > kBudgetPx && g_warned != line) {
        g_warned = line;
        Log("notice: WARNING the %s line \"%s\" is %.0f px wide, over the budget of %.0f px: reword it", NameOf(n.kind), names::Plain(n.line).c_str(),
            width, kBudgetPx);
    }
}

void Undraw(double now) {
    if (!Ours(g_panel, kTag)) return;
    if (!g_drawnKey.empty()) {
        if (flash::Movie movie = flash::Movie::Of(g_panel); movie && movie.Defined("unnotice")) movie.Invoke("unnotice", nullptr);
        g_drawnKey.clear();
        g_hideAtMs = now + kHideAfterMs;
    }
    if (g_hideAtMs && now >= g_hideAtMs) g_panel->IsVisible = 0, g_hideAtMs = 0;
}

constexpr char const* kChurnTag = "MECoopChurn";
constexpr int kChurnPanelFrames = 6;
enum class Churn { Full, Text, Clock };
Churn g_churnMode = Churn::Full;
double g_churnUntilMs = 0, g_churnStartMs = 0, g_churnEveryMs = 0, g_churnNextMs = 0;
unsigned g_churnFrames = 0, g_churnDraws = 0, g_churnOpens = 0;
UBioSFPanel* g_churnPanel = nullptr;

void ChurnEnd(char const* why) {
    if (Ours(g_churnPanel, kChurnTag)) flash::ClosePanel(g_churnPanel);
    g_churnPanel = nullptr, g_churnUntilMs = 0;
    Undraw(NowMs());
    Log("notice: churn ended (%s): %u frames, %u notice draws, %u panel opens", why, g_churnFrames, g_churnDraws, g_churnOpens);
}

bool ChurnStep(double now) {
    if (!g_churnUntilMs) return false;
    if (now >= g_churnUntilMs) {
        ChurnEnd("its time is up");
        return false;
    }
    unsigned const frame = g_churnFrames++;
    if (g_churnMode != Churn::Full) {
        Notice n;
        n.kind = Kind::Info, n.heading = L"CHURN", n.icon = "link", n.centre = true;
        n.hint = L"A test of the notice's text changes";
        if (g_churnMode == Churn::Clock) {
            n.line = L"The movie's own clock · ", n.clockSinceMs = g_churnStartMs;
        } else {
            if (now >= g_churnNextMs) ++g_churnDraws, g_churnNextMs = now + g_churnEveryMs;
            n.line = L"Line " + std::to_wstring(g_churnDraws);
        }
        Draw(n, now);
        return true;
    }
    if (frame % 2 == 0) {
        Notice n;
        n.kind = Kind::Info, n.heading = L"CHURN", n.icon = "info", n.line = L"Frame " + std::to_wstring(frame);
        Draw(n, now);
        ++g_churnDraws;
    } else {
        Undraw(now);
    }
    if (frame % kChurnPanelFrames == 0) {
        if (Ours(g_churnPanel, kChurnTag)) {
            flash::ClosePanel(g_churnPanel);
            g_churnPanel = nullptr;
        } else if (flash::RegisterPanel(kChurnTag, "Churn", ui::kOverlay, ui::kOverlaySize, kZ - 1)) {
            g_churnPanel = flash::OpenBarePanel(kChurnTag, true);
            if (g_churnPanel) ++g_churnOpens;
        }
    }
    return true;
}

}

void Answer(std::wstring heading, std::wstring line, double ms, std::wstring hint, char const* icon) {
    g_answer.Set(std::move(heading), std::move(line), ms, std::move(hint), icon, false, false);
}

namespace {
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

void PlayOwedSounds() {
    for (size_t i = 0; i < g_owedCount; ++i)
        if (!menusound::PlayHere(g_owedSounds[i])) Log("notice: the game's own refusal sound %s not played: no GUI manager", g_owedSounds[i]);
    g_owedCount = 0;
}

void Refusal(char const* sound, char const* what, char const* kind) {
    bool const queued = sound && g_owedCount < kMaxOwedSounds;
    if (queued) g_owedSounds[g_owedCount++] = sound;
    if (g_refusalLines++ < 200)
        Log("notice: the game's own refusal (%s)%s: %s%s, no note", what ? what : "?", kind, sound ? sound : "silence, as the game alone",
            sound && !queued ? " (over this frame's cap, not played)" : "");
}
}

void GameRefusal(GameNo feedback, char const* what) {
    Refusal(SoundOf(feedback), what, "");
}

void HeardRefusal(GameNo own, char const* what) {
    char const* const sound = SoundOf(own);
    Refusal(sound ? sound : "GuiError", what, ", heard");
}

void Interrupted(Personal what) {
    if (what == Personal::Loot) Info(text::W(text::Id::LootInterrupted), text::W(text::Id::LootInterruptedLine), kShortMs, text::W(text::Id::LootInterruptedHint));
    else Info(text::W(text::Id::HackInterrupted), text::W(text::Id::HackInterruptedLine), kShortMs, text::W(text::Id::HackInterruptedHint));
}

void Info(std::wstring heading, std::wstring line, double ms, std::wstring hint, char const* icon, bool centre) {
    g_info.Set(std::move(heading), std::move(line), ms, std::move(hint), icon, centre, true);
    g_info.lobbySlot = 0;
}

bool g_endedDropped = false;

void Ended(std::wstring heading, std::wstring line, double ms, std::wstring hint, char const* icon, bool centre) {
    g_ended.Set(std::move(heading), std::move(line), ms, std::move(hint), icon, centre, false);
    g_endedDropped = false;
}

void EndedAgain(double ms, char const* why) {
    if (!g_ended.sequence || g_endedDropped) return;
    g_ended.Set(std::wstring(g_ended.heading), std::wstring(g_ended.line), ms, std::wstring(g_ended.hint), g_ended.icon, g_ended.centre, false);
    Log("notice: the ENDED note \"%s\" shown for %.0f s from now: %s", names::Plain(g_ended.line).c_str(), ms / 1000, why);
}

void DropEnded(char const* why) {
    g_endedDropped = true;
    if (!g_ended.untilMs || NowMs() >= g_ended.untilMs) return;
    Log("notice: the ENDED note \"%s\" ends before its time: %s", names::Plain(g_ended.line).c_str(), why);
    g_ended.untilMs = 0;
}

char const* ShownKind() {
    return NameOf(g_shown.kind);
}

std::string ShownLine() {
    return names::Plain(LineNow(g_shown, NowMs()));
}

void PartnerLeft(mecoop::proto::LeaveReason why, std::wstring const& who) {
    g_left.Arm(), g_leftWhy = why, g_leftJoined = false, g_leftWho = who, g_leftPlayersAt = -1;
}

void PlayerJoined(std::wstring const& who) {
    Info(text::W(text::Id::PlayerJoined, {who}), text::W(text::Id::PlayerJoinedLine), kAfterLoadMs, {}, "info");
}

void PlayerInLobby(int slot, std::wstring const& who, int players, int admitted) {
    Info(text::W(text::Id::PlayerJoined, {who}), text::W(text::Id::PlayerJoinedLobbyLine, {std::to_wstring(players), std::to_wstring(admitted)}), kAfterLoadMs, {}, "info");
    g_info.lobbySlot = slot;
}

void DropInLobby(int slot, char const* why) {
    if (!g_info.untilMs || !g_info.lobbySlot || (slot && slot != g_info.lobbySlot)) return;
    Log("notice: the lobby's note of player %d's join ends before its time: %s", g_info.lobbySlot + 1, why);
    g_info.untilMs = 0;
}

void FrameStart() {
    PlayOwedSounds();
    double const now = NowMs();
    if (ChurnStep(now)) return;
    Gather(g_active, g_isActive, now);
    char const* const nowhere = NoNoticeHere();
    char const* const screen = !nowhere && loadscreen::MapLoadScreenUp() ? "the loading screen" : nullptr;
    bool const scene = !nowhere && !screen && net::InTalkOrCutscene();
    g_where = nowhere == kMainMenu ? "the main menu (ENDED, ANSWER and the lobby's JOINED only)" : nowhere ? nowhere : screen ? screen : scene ? "a scene (LEFT, ENDED, CONNECTION and ANSWER only)" : "";
    if (!nowhere && !Ours(g_panel, kTag) &&
        (net::HostWithPartner() || net::ClientInSession() || g_isActive[static_cast<size_t>(Kind::Ended)]) && !flash::FindPanel("MessageBox")) {
        Panel();
        if (g_panel) g_panel->IsVisible = 0;
    }
    Kind pick = Kind::Count;
    if (!nowhere && !screen)
        for (size_t i = 0; i < static_cast<size_t>(Kind::Count); ++i) {
            Kind const k = static_cast<Kind>(i);
            if (g_isActive[i] && (!scene || k == Kind::Left || k == Kind::Ended || k == Kind::Connection || k == Kind::Answer)) {
                pick = k;
                break;
            }
        }
    else if (nowhere == kMainMenu && g_isActive[static_cast<size_t>(Kind::Ended)])
        pick = Kind::Ended;
    else if (nowhere == kMainMenu && g_isActive[static_cast<size_t>(Kind::Answer)])
        pick = Kind::Answer;
    else if (nowhere == kMainMenu && g_isActive[static_cast<size_t>(Kind::Info)] && g_info.lobbySlot)
        pick = Kind::Info;
    ShortNote* const note = pick == Kind::Ended ? &g_ended : pick == Kind::Answer ? &g_answer : pick == Kind::Info ? &g_info : nullptr;
    bool const newer = note && g_shown.kind == pick && note->shown != note->sequence;
    if (newer) Log("notice: ended %s \"%s\" (%s)", NameOf(g_shown.kind), names::Plain(g_shown.heading).c_str(), pick == Kind::Answer ? "a newer answer" : "a newer one");
    g_ended.shown = pick == Kind::Ended ? g_ended.sequence : 0;
    g_answer.shown = pick == Kind::Answer ? g_answer.sequence : 0;
    g_info.shown = pick == Kind::Info ? g_info.sequence : 0;
    if (newer) g_shown.kind = Kind::Count;
    if (pick != g_shown.kind) {
        if (g_shown.kind != Kind::Count) {
            bool const keptHere = nowhere == kMainMenu && (g_shown.kind == Kind::Answer || g_shown.kind == Kind::Ended || (g_shown.kind == Kind::Info && g_info.lobbySlot));
            char const* why = nowhere && !keptHere                         ? nowhere
                              : screen                                     ? screen
                              : pick != Kind::Count && pick < g_shown.kind ? "a higher one shows"
                              : g_isActive[static_cast<size_t>(g_shown.kind)] ? "hidden in a scene"
                              : g_shown.kind == Kind::Left && g_leftJoined   ? "a partner joined"
                                                                             : "its source ended";
            Log("notice: ended %s \"%s\" (%s)", NameOf(g_shown.kind), names::Plain(g_shown.heading).c_str(), why);
        }
        if (pick != Kind::Count) {
            Notice const& n = g_active[static_cast<size_t>(pick)];
            Log("notice: shown %s \"%s\": \"%s\"", NameOf(pick), names::Plain(n.heading).c_str(), names::Plain(LineNow(n, now)).c_str());
            if (names::Plain(n.line).empty())
                Log("notice: WARNING the %s notice \"%s\" has no line: a heading alone explains nothing (its source's fault)", NameOf(pick),
                    names::Plain(n.heading).c_str());
        }
        g_shown = pick != Kind::Count ? g_active[static_cast<size_t>(pick)] : Notice{};
    } else if (pick != Kind::Count) {
        g_shown = g_active[static_cast<size_t>(pick)];
    }
    Timed* timed = pick == Kind::Left ? &g_left : pick == Kind::Mako ? &g_mako : nullptr;
    if (timed && !timed->firstShownMs) timed->firstShownMs = now;
    if (pick == Kind::Info && !g_info.firstShownMs) g_info.firstShownMs = now;
    g_shown.low = nowhere == kMainMenu;
    if (pick != Kind::Count) Draw(g_shown, now);
    else Undraw(now);
}

void Command(std::string const& arg) {
    if (arg == "churn" || arg.rfind("churn ", 0) == 0) {
        std::string const value = arg.size() > 6 ? arg.substr(6) : std::string{};
        if (value == "off") return g_churnUntilMs ? ChurnEnd("off") : Log("notice: no churn runs");
        char form[16] = "";
        int seconds = 0, every = 0;
        int const parts = sscanf(value.c_str(), "%d %15s %d", &seconds, form, &every);
        bool const text = parts == 3 && strcmp(form, "text") == 0 && every >= 10 && every <= 60000;
        bool const clock = parts == 2 && strcmp(form, "clock") == 0;
        if (seconds <= 0 || seconds > 3600 || !(parts == 1 || text || clock))
            return Log("usage: notice churn <seconds 1-3600> [text <ms 10-60000>|clock]|off");
        if (g_churnUntilMs) ChurnEnd("a new churn");
        double const now = NowMs();
        g_churnUntilMs = now + seconds * 1000.0, g_churnStartMs = now, g_churnFrames = 0, g_churnDraws = 0, g_churnOpens = 0;
        g_churnMode = text ? Churn::Text : clock ? Churn::Clock : Churn::Full, g_churnEveryMs = every, g_churnNextMs = now;
        if (text) return Log("notice: churn for %d s: one centred notice, a new line every %d ms", seconds, every);
        if (clock) return Log("notice: churn for %d s: one centred notice with the movie's own clock", seconds);
        return Log("notice: churn for %d s: a notice drawn and undrawn each frame, a bare panel opened and closed every %d frames", seconds,
                   kChurnPanelFrames);
    }
    if (!arg.empty() && arg != "status") return Log("usage: notice [status|churn <seconds> [text <ms>|clock]|off]");
    flash::Movie const movie = Ours(g_panel, kTag) ? flash::Movie::Of(g_panel) : flash::Movie();
    double const width = movie ? movie.Number("noticeWidth", 0) : 0;
    UBioSFPanel* focus = flash::FocusPanel();
    char const* focusTag = focus ? focus->nmTag.GetName() : nullptr;
    double const builds = movie ? movie.Number("noticeBuilds", 0) : 0;
    Log("notice: now %s \"%s\" line \"%s\" hint \"%s\" icon %s %s width %.0f px; active %s; here %s; panel %s z %d; focus %s; ui %s; clips made %.0f",
        NameOf(g_shown.kind), names::Plain(g_shown.heading).c_str(), ShownLine().c_str(), names::Plain(g_shown.hint).c_str(),
        *g_shown.icon ? g_shown.icon : "none", g_shown.centre ? "centre" : "corner", width, ActiveList(g_isActive).c_str(), *g_where ? g_where : "shown",
        Ours(g_panel, kTag) ? (g_panel->IsVisible ? "open" : "open hidden") : "closed", kZ, focusTag ? focusTag : "none",
        g_hidden ? "hidden" : "shown", builds);
    Log("notice: device %s; icons put %.0f; the hint's field: %s", padicon::Pad(Ours(g_panel, kTag)) ? "pad" : "keyboard",
        movie ? movie.Number("iconsPuts", 0) : 0, movie ? movie.Text("_root.noticeMC.s30.tf.htmlText").c_str() : "");
    if (g_shown.kind != Kind::Count && width > kBudgetPx)
        Log("notice: WARNING the %s line \"%s\" is %.0f px wide, over the budget of %.0f px: reword it", NameOf(g_shown.kind),
            ShownLine().c_str(), width, kBudgetPx);
}

void UiCommand(std::string const& arg) {
    if (arg != "hide" && arg != "show") return Log("usage: ui hide|show");
    g_hidden = arg == "hide";
    Log("ui: our drawing %s", g_hidden ? "hidden (the notice, the overlay's cards and lines, the canvas)" : "shown");
}

bool UiHidden() {
    return g_hidden;
}

void Uninstall() {
    if (Ours(g_churnPanel, kChurnTag)) flash::ClosePanel(g_churnPanel);
    g_churnPanel = nullptr;
    ClosePanel();
}

}
