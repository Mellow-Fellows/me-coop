// Copyright © 2026 Konstantin Köppe and Dominik König (Mellow Fellows) and contributors (see CONTRIBUTORS)
// SPDX-License-Identifier: LicenseRef-MellowFellows-Noncommercial-1.0
// See LICENSE.md.
#include "core/ui/notice.hpp"

#include <windows.h>

#include <cstdio>
#include <cstring>
#include <cstdlib>
#include <string>
#include <utility>
#include <vector>

#include "LESDK/Headers.hpp"
#include "core/base/log.hpp"
#include "core/session/game_build.hpp"
#include "core/session/names.hpp"
#include "core/ui/biosf.hpp"
#include "core/ui/overlay/movies.hpp"
#include "core/ui/padicon.hpp"
#include "core/ui/text.hpp"

using namespace mecoop;

namespace notice {

namespace {

Game g_game;

constexpr char const* kTag = "MECoopNotice";
constexpr double kBudgetPx = 520;
constexpr double kHideAfterMs = 400;

enum Kind : size_t { kLeft, kEnded, kConnection, kAnswer, kInfo, kCoreKinds };
constexpr size_t kNone = static_cast<size_t>(-1);
constexpr char const* kNames[] = {"LEFT", "ENDED", "CONNECTION", "ANSWER", "INFO"};
static_assert(sizeof kNames / sizeof *kNames == kCoreKinds);

char const* NameOf(size_t kind) {
    if (kind < kCoreKinds) return kNames[kind];
    return kind - kCoreKinds < g_game.kinds.size() ? g_game.kinds[kind - kCoreKinds] : "none";
}

double NowMs() {
    return static_cast<double>(GetTickCount64());
}

struct Notice : Words {
    size_t kind = kNone;
    bool low = false;
};

Timed g_left;
proto::LeaveReason g_leftWhy = proto::LeaveReason::Left;
bool g_leftJoined = false;
std::wstring g_leftWho;
int g_leftPlayersAt = -1;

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
        waits = waiting, ms = forMs, firstShownMs = 0, world = waiting ? g_game.world() : nullptr;
    }
    bool Due(double now) {
        if (!untilMs) return false;
        if (waits) {
            if (world != g_game.world()) return untilMs = 0, false;
            if (!firstShownMs) return untilMs = now + ms, true;
            untilMs = firstShownMs + ms;
        }
        if (now < untilMs) return true;
        return untilMs = 0, false;
    }
} g_ended, g_answer, g_info;

UBioSFPanel* g_panel = nullptr;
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

struct Entry {
    Notice notice;
    bool active = false;
};
std::vector<Entry> g_entries;

void Put(size_t kind, Words words) {
    if (kind >= g_entries.size()) return;
    Notice& n = g_entries[kind].notice;
    static_cast<Words&>(n) = std::move(words);
    n.heading = names::CapsMarked(n.heading), n.kind = kind;
    g_entries[kind].active = true;
}

void PutGame(size_t kind, Words words) {
    Put(kCoreKinds + kind, std::move(words));
}

void PutNote(Kind kind, ShortNote& note) {
    Put(kind, {.heading = note.heading, .icon = note.icon, .line = note.line, .hint = note.hint, .centre = note.centre,
               .firstShownMs = note.waits ? &note.firstShownMs : nullptr});
}

void Gather(double now) {
    g_entries.resize(kCoreKinds + g_game.kinds.size());
    for (Entry& e : g_entries) e.active = false;
    if (g_left.armed && g_leftPlayersAt < 0) g_leftPlayersAt = g_game.players();
    if (g_left.armed && g_game.players() > g_leftPlayersAt) g_left.Disarm(), g_leftJoined = true;
    if (g_left.Active(now, kEndedMs)) {
        using proto::LeaveReason;
        bool const onLoad = g_game.rejoinWaitsForLoad();
        Put(kLeft, {.heading = text::W(g_leftWhy == LeaveReason::LostConnection ? text::Id::PlayerLostConnection
                                       : g_leftWhy == LeaveReason::Crashed      ? text::Id::PlayerGameCrashed
                                                                                : text::Id::PlayerLeft,
                                       {g_leftWho}),
                    .icon = g_leftWhy == LeaveReason::LostConnection ? "signaloff" : "left",
                    .line = onLoad ? text::W(text::Id::RejoinOnLoad, {g_leftWho}) : text::W(text::Id::RejoinMainMenu),
                    .hint = onLoad ? text::W(text::Id::NoSaveHint) : std::wstring(),
                    .centre = true,
                    .firstShownMs = &g_left.firstShownMs});
    } else {
        g_left.Disarm();
    }
    if (g_ended.Due(now)) PutNote(kEnded, g_ended);
    if (Words words; g_game.connection(&words)) Put(kConnection, std::move(words));
    if (g_answer.Due(now)) PutNote(kAnswer, g_answer);
    if (g_info.Due(now)) PutNote(kInfo, g_info);
    g_game.gather(now, PutGame);
}

bool Active(size_t kind) {
    return kind < g_entries.size() && g_entries[kind].active;
}

std::string ActiveList() {
    std::string list;
    for (size_t i = 0; i < g_entries.size(); ++i)
        if (g_entries[i].active) list += (list.empty() ? "" : " ") + std::string(NameOf(i));
    return list.empty() ? "none" : list;
}

void ClosePanel() {
    if (flash::Held(g_panel, kTag)) flash::ClosePanel(g_panel);
    g_panel = nullptr, g_drawnKey.clear(), g_hideAtMs = 0;
}

flash::Movie Panel() {
    if (g_panel && !flash::Held(g_panel, kTag)) {
        if (flash::IsOpen(g_panel)) Log("notice: our panel is gone and another panel has its address: not ours");
        g_panel = nullptr, g_drawnKey.clear(), g_hideAtMs = 0;
    }
    if (!g_panel) {
        g_builds = 0;
        if (!flash::RegisterPanel(kTag, "Notice", ui::kOverlay, ui::kOverlaySize, g_game.z)) {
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
        Log("notice: our panel opened (z %d)%s", g_game.z, real ? "" : "; WARNING its movie not on real time");
        g_drawnKey.clear();
    }
    flash::Movie movie = flash::Movie::Of(g_panel);
    return movie && movie.Defined("notice") ? movie : flash::Movie();
}

void Draw(Notice const& n, double now) {
    if (!flash::Held(g_panel, kTag) && flash::FindPanel("MessageBox")) return;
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
    constexpr double kCornerTop = 44, kUnderCard = 24;
    double const below = n.low && !n.centre && g_game.cornerBelow ? g_game.cornerBelow() : 0;
    double const top = below > 0 ? below + kUnderCard - kCornerTop : view[1];
    char rect[96];
    snprintf(rect, sizeof rect, "\n%.0f %.0f %.0f %.0f", view[0], top, view[2], view[3]);
    char clock[64];
    snprintf(clock, sizeof clock, "\n%.0f\n%.0f", n.clockSinceMs, n.countdownUntilMs);
    std::string const key = std::string(NameOf(n.kind)) + "\n" + n.icon + "\n" + heading + "\n" + line + "\n" + hint + (n.centre ? "\n1" : "\n0") +
                            (n.low ? "\n1" : "\n0") + rect + clock;
    if (key != g_drawnKey) {
        flash::Value args[13];
        args[0] = flash::Value(n.icon), args[1] = flash::Value(heading.c_str()), args[2] = flash::Value(line.c_str());
        args[3] = flash::Value(hint.c_str()), args[4] = flash::Value(n.centre);
        for (int i = 0; i < 4; ++i) args[5 + i] = flash::Value(view[i]);
        args[6] = flash::Value(top);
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
            if (below > 0) Log("notice: placed under the lobby's card, which ends at %.0f", below);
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
    if (!flash::Held(g_panel, kTag)) return;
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
    if (flash::Held(g_churnPanel, kChurnTag)) flash::ClosePanel(g_churnPanel);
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
        n.kind = kInfo, n.heading = L"CHURN", n.icon = "link", n.centre = true;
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
        n.kind = kInfo, n.heading = L"CHURN", n.icon = "info", n.line = L"Frame " + std::to_wstring(frame);
        Draw(n, now);
        ++g_churnDraws;
    } else {
        Undraw(now);
    }
    if (frame % kChurnPanelFrames == 0) {
        if (flash::Held(g_churnPanel, kChurnTag)) {
            flash::ClosePanel(g_churnPanel);
            g_churnPanel = nullptr;
        } else if (flash::RegisterPanel(kChurnTag, "Churn", ui::kOverlay, ui::kOverlaySize, g_game.z - 1)) {
            g_churnPanel = flash::OpenBarePanel(kChurnTag, true);
            if (g_churnPanel) ++g_churnOpens;
        }
    }
    return true;
}

}

void SetGame(Game const& game) {
    g_game = game;
}

bool Ready() {
    Game const& g = g_game;
    if (g.z && g.where && g.gather && g.connection && g.players && g.inSession && g.rejoinWaitsForLoad && g.world) return true;
    Log("notice: ERROR a part of the game's side isn't set (notice::SetGame)");
    return false;
}

void Answer(std::wstring heading, std::wstring line, double ms, std::wstring hint, char const* icon) {
    g_answer.Set(std::move(heading), std::move(line), ms, std::move(hint), icon, false, false);
}

unsigned LastAnswer() { return g_answer.sequence; }
bool AnswerStands(unsigned note) { return note && g_answer.sequence == note && g_answer.Due(NowMs()); }

void DropAnswer(unsigned note, char const* why) {
    if (!AnswerStands(note)) return;
    Log("notice: the ANSWER \"%s\" ends before its time: %s", names::Plain(g_answer.heading).c_str(), why);
    g_answer.untilMs = 0;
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

void PartnerLeft(proto::LeaveReason why, std::wstring const& who) {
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

void JoinRefused(handshake::RefusedJoin const& r, bool host, std::wstring const& playingWith) {
    using K = handshake::RefusedJoin::Kind;
    std::wstring const other = names::Player(!host, r.name);
    std::wstring const theirs = FromUtf8(r.theirs), ours = FromUtf8(r.ours);
    using text::Id;
    std::wstring const release = r.theirs.empty() ? text::W(r.theirsOlder ? Id::AnOlderRelease : Id::AnotherRelease) : theirs;
    std::wstring line, hint;
    if (r.kind == K::Release) {
        line = host ? text::W(Id::TheyRunYouRun, {release, ours}) : text::W(Id::PlayerRunsYouRun, {other, release, ours});
        hint = text::W(Id::SameVersionNeeded);
    } else if (r.kind == K::GameVersion) {
        line = host ? text::W(Id::TheyRunGameVersion, {theirs, ours}) : text::W(Id::PlayerRunsGameVersion, {other, theirs, ours});
        hint = text::W(Id::SameVersionNeeded);
    } else if (r.kind == K::GameFile) {
        line = text::W(host ? Id::TheirGameFileDiffers : Id::HostRefusesGameFile);
        hint = text::W(Id::SameModVersionNeeded);
    } else if (r.kind == K::GameFileUnread) {
        line = text::W(Id::TheirGameFileUnread);
        hint = text::W(Id::TheyShouldRestart);
    } else if (r.kind == K::OtherGame) {
        line = host ? text::W(Id::TheyPlayOtherGame, {theirs, ours}) : text::W(Id::PlayerPlaysOtherGame, {other, theirs, ours});
        hint = text::W(Id::SameGameNeeded);
    } else if (r.kind == K::SessionFull) {
        line = host ? text::W(Id::AlreadyPlayingWith, {playingWith}) : text::W(Id::PlayerSessionFull, {other});
        hint = text::W(host ? Id::SessionIsFull : Id::JoinOnceSessionEnds);
    } else {
        return;
    }
    Ended(host ? text::W(Id::PlayerCouldntJoin, {other}) : text::W(Id::CouldntJoin), line, kEndedMs, hint, "warn", !host);
}

void GameBuildRefused() {
    using M = game_build::Mismatch;
    using text::Id;
    M const why = game_build::Current().mismatch;
    Ended(text::W(Id::CoopCouldntStart), text::W(why == M::Version ? Id::GameVersionUnsupported : why == M::Unread ? Id::GameFileUnread : Id::GameFileDiffers), kEndedMs,
          text::W(why == M::Version ? Id::SameVersionNeeded : why == M::Unread ? Id::TryRestarting : Id::VerifyGameFiles), "warn");
}

void BuildsDisagree() {
    Ended(text::W(text::Id::SessionEnded), text::W(text::Id::BuildsDontMatch), kEndedMs, text::W(text::Id::SameVersionNeeded), "warn");
}

void FrameStart() {
    double const now = NowMs();
    if (ChurnStep(now)) return;
    Gather(now);
    Where const at = g_hidden ? Where{Place::Nowhere, "ui hidden"} : g_game.where();
    bool const mainMenu = at.place == Place::MainMenu, scene = at.place == Place::Scene;
    bool const nowhere = at.place == Place::Nowhere || mainMenu;
    bool const screen = at.place == Place::Covered;
    g_where = mainMenu ? "the main menu (ENDED, ANSWER and the lobby's JOINED only)" : nowhere || screen ? at.why : scene ? "a scene (LEFT, ENDED, CONNECTION and ANSWER only)" : "";
    if (!nowhere && !flash::Held(g_panel, kTag) &&
        (g_game.inSession() || Active(kEnded)) && !flash::FindPanel("MessageBox")) {
        Panel();
        if (g_panel) g_panel->IsVisible = 0;
    }
    size_t pick = kNone;
    if (!nowhere && !screen) {
        for (size_t i = 0; i < g_entries.size() && pick == kNone; ++i)
            if (g_entries[i].active && (!scene || i == kLeft || i == kEnded || i == kConnection || i == kAnswer)) pick = i;
    }
    else if (mainMenu && Active(kEnded))
        pick = kEnded;
    else if (mainMenu && Active(kAnswer))
        pick = kAnswer;
    else if (mainMenu && Active(kInfo) && g_info.lobbySlot)
        pick = kInfo;
    ShortNote* const note = pick == kEnded ? &g_ended : pick == kAnswer ? &g_answer : pick == kInfo ? &g_info : nullptr;
    bool const newer = note && g_shown.kind == pick && note->shown != note->sequence;
    if (newer) Log("notice: ended %s \"%s\" (%s)", NameOf(g_shown.kind), names::Plain(g_shown.heading).c_str(), pick == kAnswer ? "a newer answer" : "a newer one");
    g_ended.shown = pick == kEnded ? g_ended.sequence : 0;
    g_answer.shown = pick == kAnswer ? g_answer.sequence : 0;
    g_info.shown = pick == kInfo ? g_info.sequence : 0;
    if (newer) g_shown.kind = kNone;
    if (pick != g_shown.kind) {
        if (g_shown.kind != kNone) {
            bool const keptHere = mainMenu && (g_shown.kind == kAnswer || g_shown.kind == kEnded || (g_shown.kind == kInfo && g_info.lobbySlot));
            char const* why = (nowhere && !keptHere) || screen        ? at.why
                              : pick != kNone && pick < g_shown.kind  ? "a higher one shows"
                              : Active(g_shown.kind)                  ? "hidden in a scene"
                              : g_shown.kind == kLeft && g_leftJoined ? "a partner joined"
                                                                      : "its source ended";
            Log("notice: ended %s \"%s\" (%s)", NameOf(g_shown.kind), names::Plain(g_shown.heading).c_str(), why);
        }
        if (pick != kNone) {
            Notice const& n = g_entries[pick].notice;
            Log("notice: shown %s \"%s\": \"%s\"", NameOf(pick), names::Plain(n.heading).c_str(), names::Plain(LineNow(n, now)).c_str());
            if (names::Plain(n.line).empty())
                Log("notice: WARNING the %s notice \"%s\" has no line: a heading alone explains nothing (its source's fault)", NameOf(pick),
                    names::Plain(n.heading).c_str());
        }
        g_shown = pick != kNone ? g_entries[pick].notice : Notice{};
    } else if (pick != kNone) {
        g_shown = g_entries[pick].notice;
    }
    if (pick != kNone && g_shown.firstShownMs && !*g_shown.firstShownMs) *g_shown.firstShownMs = now;
    g_shown.low = mainMenu;
    if (pick != kNone) Draw(g_shown, now);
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
    flash::Movie const movie = flash::Held(g_panel, kTag) ? flash::Movie::Of(g_panel) : flash::Movie();
    double const width = movie ? movie.Number("noticeWidth", 0) : 0;
    UBioSFPanel* focus = flash::FocusPanel();
    char const* focusTag = focus ? focus->nmTag.GetName() : nullptr;
    double const builds = movie ? movie.Number("noticeBuilds", 0) : 0;
    Log("notice: now %s \"%s\" line \"%s\" hint \"%s\" icon %s %s width %.0f px; active %s; here %s; panel %s z %d; focus %s; ui %s; clips made %.0f",
        NameOf(g_shown.kind), names::Plain(g_shown.heading).c_str(), ShownLine().c_str(), names::Plain(g_shown.hint).c_str(),
        *g_shown.icon ? g_shown.icon : "none", g_shown.centre ? "centre" : "corner", width, ActiveList().c_str(), *g_where ? g_where : "shown",
        flash::Held(g_panel, kTag) ? (g_panel->IsVisible ? "open" : "open hidden") : "closed", g_game.z, focusTag ? focusTag : "none",
        g_hidden ? "hidden" : "shown", builds);
    Log("notice: device %s; icons put %.0f; the hint's field: %s", OnPad() ? "pad" : "keyboard",
        movie ? movie.Number("iconsPuts", 0) : 0, movie ? movie.Text("_root.noticeMC.s30.tf.htmlText").c_str() : "");
    if (g_shown.kind != kNone && width > kBudgetPx)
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

bool OnPad() {
    return padicon::Pad(flash::Held(g_panel, kTag));
}

void Uninstall() {
    if (flash::Held(g_churnPanel, kChurnTag)) flash::ClosePanel(g_churnPanel);
    g_churnPanel = nullptr;
    ClosePanel();
}

}
