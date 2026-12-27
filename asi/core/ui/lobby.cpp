// Copyright © 2026 Konstantin Köppe and Dominik König (Mellow Fellows) and contributors (see CONTRIBUTORS)
// SPDX-License-Identifier: LicenseRef-MellowFellows-Noncommercial-1.0
// See LICENSE.md.
#include "core/ui/lobby.hpp"

#include <windows.h>

#include <optional>
#include <string>
#include <utility>

#include "LESDK/Headers.hpp"
#include "core/base/log.hpp"
#include "core/net/address.hpp"
#include "core/net/reach.hpp"
#include "core/session/last_session.hpp"
#include "core/session/names.hpp"
#include "core/session/protocol.hpp"
#include "core/session/version.hpp"
#include "core/ui/biosf.hpp"
#include "core/ui/cards.hpp"
#include "core/ui/clipboard.hpp"
#include "core/ui/notice.hpp"
#include "core/ui/overlay/movies.hpp"
#include "core/ui/text.hpp"

using namespace mecoop;

namespace lobby {
namespace {

using flash::Value;
using cards::CodeLinkStyle, cards::CodeLinkText, cards::Connected, cards::Listed, cards::Named, cards::NameHint, cards::NoPath, cards::OwnRow,
    cards::PlayerCount, cards::PlayerLabel, cards::PlayerRows, cards::RefusedRow, cards::UnknownRelease, cards::WordsOf;
using cards::kAddress, cards::kDim, cards::kErrorLine, cards::kFieldError, cards::kPending, cards::kPlain, cards::kWarnValue;
using cards::kDot, cards::kEllipsis, cards::kNone;

Game g_game;

using text::Id;
std::string Tx(Id id, std::initializer_list<std::string_view> args = {}) {
    return text::U(id, args);
}

constexpr int kNewCareer = 0, kLoadCareer = 1, kInviteEntry = 2, kHostName = 3, kCloseLobby = 4, kHostEntries = 5;
constexpr int kCopyCode = 0, kPasteReply = 1;
bool SlotFree(session::LobbyInfo const& lobby) {
    return lobby.players < lobby.admitted;
}
constexpr int kHubHost = 0, kHubJoinNet = 1, kHubJoinLan = 2;
constexpr int kNetPaste = 0, kNetCopy = 1;
constexpr int kLanAddress = 0, kLanConnect = 1;
constexpr int kPartnerName = 0, kPartnerLeave = 1;
constexpr int kHostNameRow = 1, kLanAddressRow = 0, kPartnerNameRow = 2;
constexpr char const* kOverlayTag = "MECoopOverlay";

enum class Choice { None, Host, JoinNet, JoinLan, Rejoin, Forget, CloseLobby, ToHub, EditAddress, EditName, Connect, LeaveLobby, Retry,
                    BackToJoin, CopyCode, PasteCode, Invite, ToLobby };

struct LobbyState {
    Choice choice = Choice::None;

    UBioSFPanel* overlay = nullptr;
    bool overlayHidden = false;
    unsigned overlayOpens = 0;
    cards::Builds overlayBuilds;
    std::string overlayKind;
    std::string overlayShown;
    bool editing = false;
    bool editingName = false;

    std::string address;
    bool lastHostLoaded = false;
    session::StartError joinError = session::StartError::None;
    session::StartError hostError = session::StartError::None;
    ULONGLONG connectSinceMs = 0;
    bool byCode = false;
    std::string codeRefusal;
    bool sessionIn = false;

    std::string pageRefused;

    std::string namesLogged;
    std::string codeCardLogged[2];

    void Reset() { *this = {}; }
};
LobbyState g_state;

void LoadLastHost() {
    if (g_state.lastHostLoaded) return;
    g_state.lastHostLoaded = true;
    if (g_state.address.empty()) g_state.address = last_session::Host();
}

void ForgetLastSession() {
    last_session::Forget();
    g_state.address.clear(), g_state.lastHostLoaded = true;
}

void RecordSession(session::LobbyInfo const& lobby) {
    if (std::optional<std::string> const address = last_session::Record(lobby)) g_state.address = *address, g_state.lastHostLoaded = true;
}

bool JoinFailed(session::LobbyInfo const& lobby) {
    return !lobby.joining || lobby.link == session::LobbyInfo::Link::Refused || lobby.link == session::LobbyInfo::Link::NoAnswer ||
           lobby.link == session::LobbyInfo::Link::Lost;
}

void Entry(Movie const& movie, int index, std::string const& label, Command command = Command::None, bool dim = false) {
    g_game.menu.entry(movie, index, label, command, dim);
}

void CareerEntries(Movie const& movie, bool partner) {
    Entry(movie, kNewCareer, Tx(Id::MenuStartNewCareer), partner ? Command::NewCareer : Command::None, !partner);
    Entry(movie, kLoadCareer, Tx(Id::MenuLoadCareer), partner ? Command::LoadCareer : Command::None, !partner);
    movie.Set("mecoop_partner", Value(partner));
}
void InviteEntry(Movie const& movie, bool full) {
    Entry(movie, kInviteEntry, Tx(Id::MenuInvitePlayer), Command::None, full);
    movie.Set("mecoop_inviteFull", Value(full));
}

void ApplyHostLobby(Movie const& movie, session::LobbyInfo const& lobby) {
    g_game.menu.title(movie, Tx(Id::MenuHostCoop));
    bool const fixed = !names::OwnChangeable();
    CareerEntries(movie, lobby.partner);
    InviteEntry(movie, !SlotFree(lobby));
    Entry(movie, kHostName, Tx(Id::MenuYourName), Command::None, fixed);
    Entry(movie, kCloseLobby, Tx(Id::MenuCloseLobby));
    movie.Set("mecoop_nameFixed", Value(fixed));
    g_game.menu.length(movie, kHostEntries, lobby.partner ? kLoadCareer : kInviteEntry);
}

constexpr int kCodeDotsMs = 400, kCodeDots = 3;
void CodeEntry(Movie const& movie, int index, Id label) {
    reach::CodeView::Own const own = reach::Codes().own;
    bool const ready = own == reach::CodeView::Own::Ready;
    int const dots = own == reach::CodeView::Own::Making ? 1 + static_cast<int>(GetTickCount64() / kCodeDotsMs % kCodeDots) : 0;
    int const shown = ready ? -1 : dots;
    if (g_game.menu.mark(movie) == shown) return;
    g_game.menu.dotsEntry(movie, index, Tx(dots ? Id::CodeMaking : label), dots, kCodeDots, !ready);
    movie.Set("mecoop_codeReady", Value(ready));
    g_game.menu.setMark(movie, shown);
}

void ApplyInvite(Movie const& movie) {
    g_game.menu.title(movie, Tx(Id::MenuInvitePlayer));
    CodeEntry(movie, kCopyCode, Id::MenuCopyCode);
    Entry(movie, kPasteReply, Tx(Id::MenuPasteReply));
    g_game.menu.length(movie, 2, movie.Bool("mecoop_codeReady") ? kCopyCode : kPasteReply);
}

void ApplyJoinNet(Movie const& movie) {
    g_game.menu.title(movie, Tx(Id::MenuJoinInternet));
    Entry(movie, kNetPaste, Tx(Id::MenuPasteHostCode));
    CodeEntry(movie, kNetCopy, Id::MenuCopyReply);
    g_game.menu.length(movie, 2, movie.Bool("mecoop_codeReady") ? kNetCopy : kNetPaste);
}

void ApplyJoinLan(Movie const& movie) {
    LoadLastHost();
    g_game.menu.title(movie, Tx(Id::MenuJoinLan));
    Entry(movie, kLanAddress, Tx(Id::MenuHostAddress));
    Entry(movie, kLanConnect, Tx(Id::MenuConnect), Command::None, g_state.address.empty());
    g_game.menu.length(movie, 2, g_state.address.empty() ? kLanAddress : kLanConnect);
}

std::string PartnerEntry(session::LobbyInfo const& lobby) {
    return Tx(lobby.link == session::LobbyInfo::Link::Accepted ? Id::MenuLeaveLobby : Id::MenuCancel);
}

void ApplyPartnerLobby(Movie const& movie, bool failed) {
    g_game.menu.title(movie, Tx(Id::MenuCoopLobby));
    movie.Set("mecoop_failed", Value(failed));
    if (failed) {
        Entry(movie, 0, Tx(Id::MenuRetry));
        Entry(movie, 1, Tx(Id::MenuBack));
        g_game.menu.length(movie, 2, 0);
    } else {
        bool const fixed = !names::OwnChangeable();
        Entry(movie, kPartnerName, Tx(Id::MenuYourName), Command::None, fixed);
        Entry(movie, kPartnerLeave, PartnerEntry(g_game.session.now()));
        movie.Set("mecoop_nameFixed", Value(fixed));
        g_game.menu.length(movie, 2, kPartnerLeave);
    }
}

void ApplyHub(Movie const& movie) {
    g_game.menu.title(movie, Tx(Id::MenuCoop));
    Entry(movie, kHubHost, Tx(Id::MenuHostCoop));
    Entry(movie, kHubJoinNet, Tx(Id::MenuJoinInternet));
    Entry(movie, kHubJoinLan, Tx(Id::MenuJoinLan));
    int length = 3;
    int const rejoin = last_session::CanRejoin() ? length++ : -1;
    int const forget = last_session::CanForget() ? length++ : -1;
    if (rejoin >= 0) Entry(movie, rejoin, Tx(Id::MenuRejoin));
    if (forget >= 0) Entry(movie, forget, Tx(Id::MenuForget));
    movie.Set("mecoop_hubRejoin", Value(rejoin));
    movie.Set("mecoop_hubForget", Value(forget));
    g_game.menu.length(movie, length, 0);
}

Choice PartnerBack() {
    return g_game.session.now().link == session::LobbyInfo::Link::Accepted ? Choice::LeaveLobby : Choice::BackToJoin;
}

std::string PageKey(Movie const& movie, char const* page) {
    return std::string(page) + "/" + movie.Text("mecoop_screen") + "/" + std::to_string(g_game.menu.inPages(movie));
}
void Enter(Movie const& movie, char const* page) {
    g_state.pageRefused = g_game.menu.enter(movie, page) ? std::string() : PageKey(movie, page);
}

char const* JoinPage() {
    return g_state.byCode ? kJoinNet : kJoinLan;
}

void Keep(Movie const& movie) {
    if (!g_game.menu.started(movie)) return;
    bool extras = g_game.menu.inPages(movie);
    if (!g_game.menu.listBuilt(movie)) return;
    std::string screen = movie.Text("mecoop_screen");
    bool lobbyShown = extras && (screen == kHostLobby || screen == kInvite);
    bool hosting = g_game.session.now().hosting;
    if (!g_state.pageRefused.empty() && g_state.pageRefused == PageKey(movie, hosting ? kHostLobby : g_game.session.now().joining ? kPartnerLobby : JoinPage())) return;
    if (lobbyShown && !hosting) {
        Log("menu: the lobby on screen: hosting again");
        if (!g_game.session.hostAgain()) {
            g_state.hostError = g_game.session.lastError(), g_state.overlayShown.clear();
            Enter(movie, kHub);
        }
    } else if (!lobbyShown && hosting) {
        Log("menu: back in the main menu while hosting: the lobby again");
        notice::DropEnded("the lobby's screen again");
        Enter(movie, kHostLobby);
    } else if (extras && screen == kPartnerLobby && !g_game.session.now().joining) {
        Enter(movie, JoinPage());
    } else if (!(extras && screen == kPartnerLobby) && g_game.session.now().joining) {
        Log("menu: back in the main menu while joined: the partner's lobby again");
        notice::DropEnded("the partner's lobby's screen again");
        Enter(movie, kPartnerLobby);
    } else if (!extras) {
        g_game.menu.keepMainEntry(movie);
    }
}

std::string OthersKey(session::LobbyInfo const& lobby) {
    std::string key;
    for (session::LobbyInfo::Player const& p : lobby.others)
        key += std::to_string(p.slot) + ":" + ToUtf8(p.name) + ":" + std::to_string(p.pingMs < 0 ? -1 : p.pingMs / 10) + ";";
    return key;
}

void ShowHub(Movie const& overlay, int selected, int rejoin, int forget) {
    if (g_state.hostError != session::StartError::None) {
        cards::StartErrorWords const w = WordsOf(g_state.hostError, true);
        cards::Card(overlay, Tx(Id::CardCantHost), "", false, true);
        cards::Row(overlay, "", w.line, kErrorLine);
        cards::Hint(overlay, w.hint);
        Log("menu: card \"Can't host co-op\": %s", w.line.c_str());
        return cards::Show(overlay);
    }
    cards::Card(overlay, "");
    std::string hint;
    if (selected == kHubHost) {
        hint = Tx(Id::HintHubHost);
    } else if (selected == kHubJoinNet) {
        hint = Tx(Id::HintHubJoinNet);
    } else if (selected == kHubJoinLan) {
        hint = Tx(Id::HintHubJoinLan);
    } else if (selected >= 0 && selected == rejoin) {
        std::string const last = last_session::Role();
        reach::Remembered const r = reach::RememberedPartner();
        hint = last == "code" ? (r.any && !r.host ? Tx(Id::HintRejoinCodeNamed, {r.name}) : Tx(Id::HintRejoinCode))
                              : (last_session::Host().empty() ? Tx(Id::HintRejoinLan) : Tx(Id::HintRejoinLanAddress, {last_session::Host()}));
    } else if (selected >= 0 && selected == forget) {
        hint = Tx(Id::HintForget);
    } else {
        hint = Tx(Id::HintHub);
    }
    cards::Hint(overlay, hint);
    cards::Show(overlay);
}

std::string Bare(std::string const& release) {
    static constexpr char kPrefix[] = "ME-Coop ";
    return release.rfind(kPrefix, 0) == 0 ? release.substr(sizeof kPrefix - 1) : release;
}

std::string NoAnswer(std::string const& name) {
    return Tx(Id::HintNoAnswer, {name});
}
void LogCodeCard(char const* card, reach::CodeView const& c) {
    std::string& last = g_state.codeCardLogged[card[0] == 'j' ? 1 : 0];
    std::string const key = c.Key() + "/" + g_state.codeRefusal;
    if (key == last) return;
    last = key;
    Log("menu: the %s card's code rows: own %s, link %s%s%s", card, c.own == reach::CodeView::Own::Ready ? "ready" : c.own == reach::CodeView::Own::Making ? "making" : "none",
        CodeLinkText(c, "idle").c_str(), g_state.codeRefusal.empty() ? "" : "; refused: ", g_state.codeRefusal.c_str());
}

void ShowHostLobby(Movie const& overlay, session::LobbyInfo const& lobby, int selected, bool typing = false) {
    std::string address = netaddr::Local();
    std::string port = std::to_string(lobby.port);
    int const players = lobby.players, admitted = lobby.admitted;
    cards::Card(overlay, Tx(players >= admitted ? Id::CardLobbyFull : Id::CardLobbyOpen), PlayerCount(1 + players, admitted));
    cards::Row(overlay, Tx(Id::RowLanAddress), (address.empty() ? std::string("?") : address) + " : " + port, kAddress);
    reach::CodeView const code = reach::Codes();
    std::string const row = typing ? std::string() : RefusedRow(lobby);
    PlayerRows(overlay, lobby, code, row);
    if (!row.empty()) {
        using K = handshake::RefusedJoin::Kind;
        handshake::RefusedJoin const& r = lobby.refused;
        std::string hint;
        if (r.kind == K::Release)
            hint = Tx(Id::HintPartnerTriedRelease, {r.theirs.empty() ? UnknownRelease(r) : r.theirs, Bare(r.ours)}) + " " +
                   Tx(r.order < 0 ? Id::HintPartnerNeedsCurrent : r.order > 0 ? Id::HintUpdateToCurrent : Id::HintBothSameRelease) + " " +
                   Tx(Id::HintLobbyStaysOpen);
        else if (r.kind == K::GameVersion)
            hint = Tx(Id::HintPartnerTriedGameVersion, {r.theirs, r.ours}) + " " + Tx(Id::HintLobbyStaysOpen);
        else if (r.kind == K::OtherGame)
            hint = Tx(Id::HintPartnerTriedOtherGame, {r.theirs, r.ours}) + " " + Tx(Id::HintLobbyStaysOpen);
        else
            hint = Tx(Id::HintPartnerBuildUnsupported, {r.theirs}) + " " + Tx(Id::HintLobbyStaysOpen);
        cards::Hint(overlay, hint);
        Log("menu: card \"Lobby open\": the partner's row \"%s\": %s", row.c_str(), hint.c_str());
        return cards::Show(overlay);
    }
    cards::Hint(overlay, typing                    ? Tx(Id::HintTypeName)
                         : selected == kHostName   ? (!names::OwnChangeable() ? Tx(Id::NameFixed)
                                                                             : NameHint(Id::RoleHost) + " " + Tx(Id::NameChangeUntilCareer))
                         : selected == kCloseLobby ? Tx(Id::HintCloseLobby)
                         : selected == kInviteEntry && !SlotFree(lobby) ? Tx(Id::SessionFull)
                         : !lobby.partner && !code.waiting.empty() && !code.pasted
                             ? Tx(Id::HintRememberedCanJoin, {Listed(code.waiting)}) + " " + Tx(Id::HintAnyoneElseInvite)
                         : selected == kInviteEntry ? Tx(Id::HintInvite)
                         : !lobby.partner          ? Tx(Id::HintCareerAfterJoin)
                         : selected == kNewCareer  ? (g_game.newCareerHint ? g_game.newCareerHint() : Tx(Id::HintNewCareer))
                                                   : Tx(Id::HintLoadCareer));
    cards::Show(overlay);
}

void ShowInvite(Movie const& overlay, session::LobbyInfo const& lobby, int selected) {
    reach::CodeView const code = reach::Codes();
    bool const refused = !g_state.codeRefusal.empty();
    cards::Card(overlay, Tx(Id::CardInvite), PlayerCount(1 + lobby.players, lobby.admitted));
    using Own = reach::CodeView::Own;
    cards::Row(overlay, Tx(Id::RowYourCode),
               code.own == Own::Ready ? Tx(Id::CodeReadySend) : code.own == Own::Making ? Tx(Id::CodeMaking) + kEllipsis : Tx(Id::CodeNotMade),
               code.own == Own::Ready ? kPlain : code.own == Own::Making ? kPending : kErrorLine);
    cards::Row(overlay, Tx(Id::RowTheirReply), refused ? Tx(Id::CodeNotTaken) : CodeLinkText(code, Tx(Id::CodePasteReplyHere)),
               refused ? kFieldError : code.link == reach::CodeView::Link::Idle ? kPlain : CodeLinkStyle(code));
    PlayerRows(overlay, lobby, code, RefusedRow(lobby));
    LogCodeCard("invite", code);
    cards::Hint(overlay, refused                                         ? g_state.codeRefusal
                         : code.own == Own::Off                          ? Tx(Id::ErrNoConnectionHint)
                         : code.link == reach::CodeView::Link::Failed    ? NoPath()
                         : selected == kCopyCode || selected == kPasteReply || code.waiting.empty()
                             ? Tx(Id::HintInviteCodes)
                             : Tx(Id::HintRememberedCanJoin, {Listed(code.waiting)}));
    cards::Show(overlay);
}

void ShowJoinNet(Movie const& overlay, int selected) {
    cards::StartErrorWords const w = WordsOf(g_state.joinError, false);
    bool const failed = g_state.joinError != session::StartError::None;
    cards::Card(overlay, Tx(Id::CardJoinInternet));
    reach::CodeView const code = reach::Codes();
    bool const refused = !g_state.codeRefusal.empty();
    cards::Row(overlay, Tx(Id::RowHostsCode),
               refused           ? Tx(Id::CodeNotTaken)
               : code.remembered ? Tx(Id::CodeNoneNeededRejoining, {code.friendName})
               : code.pasted     ? Tx(Id::CodePasted)
                                 : Tx(Id::CodePasteHostHere),
               refused ? kFieldError : kPlain);
    cards::Row(overlay, Tx(Id::RowYourReply),
               code.own == reach::CodeView::Own::Ready    ? Tx(Id::CodeSendBack)
               : code.own == reach::CodeView::Own::Making ? Tx(Id::CodeMakingIt) + kEllipsis
                                                          : std::string(kNone),
               code.own == reach::CodeView::Own::Ready ? kPlain : code.own == reach::CodeView::Own::Making ? kPending : kDim);
    cards::Row(overlay, Tx(Id::RowStatus), CodeLinkText(code, kNone), CodeLinkStyle(code));
    LogCodeCard("join", code);
    if (failed) cards::Row(overlay, "", w.line, kErrorLine);
    cards::Hint(overlay, failed    ? w.line + ". " + w.hint
                         : refused ? g_state.codeRefusal
                         : code.link == reach::CodeView::Link::Failed && code.remembered ? NoAnswer(code.friendName)
                         : code.link == reach::CodeView::Link::Failed ? NoPath()
                         : code.remembered ? Tx(Id::HintLookingFor, {code.friendName})
                         : code.own == reach::CodeView::Own::Ready ? Tx(Id::HintSendReply)
                         : selected == kNetCopy ? Tx(Id::HintReplyAfterPaste)
                             : Tx(Id::HintJoinNetSteps));
    if (failed) Log("menu: card \"Join over the internet\": %s", w.line.c_str());
    cards::Show(overlay);
}

void ShowJoinLan(Movie const& overlay, bool typing, int selected = -1) {
    bool const failed = g_state.joinError != session::StartError::None && !typing;
    bool const unknown = failed && g_state.joinError == session::StartError::BadAddress;
    cards::StartErrorWords const w = WordsOf(g_state.joinError, false);
    cards::Card(overlay, Tx(Id::CardJoinLan));
    cards::Row(overlay, Tx(Id::RowHostAddress), g_state.address.empty() ? Tx(Id::NotSet) : g_state.address,
               unknown ? kFieldError : g_state.address.empty() ? kDim : kAddress);
    std::string typedHost;
    uint16_t typedPort = 0;
    netaddr::Split(g_state.address, &typedHost, &typedPort);
    cards::Row(overlay, Tx(Id::RowPort), std::to_string(typedPort) + " (UDP)");
    if (failed) cards::Row(overlay, "", w.line, kErrorLine);
    cards::Hint(overlay, typing   ? Tx(Id::HintTypeAddress, {std::to_string(mecoop::proto::kDefaultPort)})
                         : failed ? w.line + ". " + w.hint
                         : selected == kLanConnect ? Tx(Id::HintLanConnect)
                             : Tx(Id::HintJoinLan));
    if (failed) Log("menu: card \"Join on your network\": %s", w.line.c_str());
    cards::Show(overlay);
}

void ShowRefused(Movie const& overlay, session::LobbyInfo const& lobby, std::string const& host) {
    using K = handshake::RefusedJoin::Kind;
    handshake::RefusedJoin const& r = lobby.refused;
    std::string title, hint;
    if (r.kind == K::GameVersion) {
        title = Tx(Id::CardWrongGameVersion);
        cards::Card(overlay, title, "", false, true);
        cards::Row(overlay, Tx(Id::RowHost), host, kAddress);
        cards::Row(overlay, Tx(Id::RowHostRuns), Tx(Id::GameVersionN, {r.theirs}));
        cards::Row(overlay, Tx(Id::RowYouRun), Tx(Id::GameVersionN, {r.ours}), kWarnValue);
        hint = Tx(Id::HintSameGameVersion);
    } else if (r.kind == K::UnsupportedBuild) {
        title = Tx(Id::CardBuildUnsupported);
        cards::Card(overlay, title, "", false, true);
        cards::Row(overlay, Tx(Id::RowHost), host, kAddress);
        cards::Row(overlay, Tx(Id::RowYourGame), Tx(Id::VersionN, {r.ours}), kWarnValue);
        hint = Tx(Id::HintBuildUnsupported);
    } else if (r.kind == K::OtherGame) {
        title = Tx(Id::CardOtherGame);
        cards::Card(overlay, title, "", false, true);
        cards::Row(overlay, Tx(Id::RowHost), host, kAddress);
        cards::Row(overlay, Tx(Id::RowHostRuns), r.theirs);
        cards::Row(overlay, Tx(Id::RowYouRun), r.ours, kWarnValue);
        hint = Tx(Id::HintSameGame, {r.ours, r.theirs});
    } else if (r.kind == K::SessionFull) {
        title = Tx(Id::CardHostInSession);
        cards::Card(overlay, title, "", false, true);
        cards::Row(overlay, Tx(Id::RowHost), host, kAddress);
        hint = Tx(Id::HintHostInSession);
    } else {
        title = Tx(Id::CardWrongRelease);
        cards::Card(overlay, title, "", false, true);
        cards::Row(overlay, Tx(Id::RowHost), host, kAddress);
        std::string const theirs = r.theirs.empty() ? UnknownRelease(r) : r.theirs;
        cards::Row(overlay, Tx(Id::RowHostRuns), r.theirs.empty() ? Tx(r.theirsOlder ? Id::AnOlderReleaseRow : Id::AnotherReleaseRow) : theirs);
        cards::Row(overlay, Tx(Id::RowYouRun), r.ours, kWarnValue);
        hint = Tx(Id::HintBothSameRelease) + " " +
               (r.order < 0              ? Tx(Id::HintHostNeedsUpdate)
                : r.theirVersion.empty() ? Tx(Id::HintGetHostsRelease)
                                         : Tx(Id::HintGetRelease, {r.theirVersion}));
    }
    cards::Hint(overlay, hint);
    Log("menu: card \"%s\": host runs \"%s\", we run \"%s\"", title.c_str(), r.theirs.c_str(), r.ours.c_str());
    cards::Show(overlay);
}

void ShowPartnerLobby(Movie const& overlay, session::LobbyInfo const& lobby, int waitedS, int selected, bool typing = false) {
    using Link = session::LobbyInfo::Link;
    Link link = lobby.joining ? lobby.link : Link::Lost;
    bool in = link == Link::Accepted;
    std::string host = g_state.byCode ? Tx(Id::JoinedWithCode) : (lobby.address.empty() ? g_state.address : lobby.address) + " : " + std::to_string(lobby.port);
    if (link == Link::Refused) return ShowRefused(overlay, lobby, host);
    bool const fixed = !names::OwnChangeable();
    std::string const nameHint = typing  ? Tx(Id::HintTypeName)
                                 : fixed ? Tx(Id::NameFixed)
                                         : NameHint(g_game.session.ownSlot() == 2 ? Id::RolePlayer3 : Id::RolePartner) + " " + Tx(Id::NameChangeUntilJoinLoad);
    if (link == Link::Connecting || link == Link::Connected) {
        cards::Card(overlay, Tx(Id::CardConnecting) + kEllipsis, "", true);
        cards::Row(overlay, Tx(Id::RowHost), host, kAddress);
        cards::Row(overlay, Tx(Id::RowHostShepard), kNone, kDim);
        cards::Row(overlay, Tx(Id::RowYouSquadmate), OwnRow());
        cards::Row(overlay, Tx(Id::RowStatus), Tx(Id::WaitingForAnswer) + kDot + Tx(Id::SecondsShort, {std::to_string(waitedS)}), kPending);
        cards::Row(overlay, Tx(Id::RowCareer), kNone, kDim);
        cards::Hint(overlay, typing || selected == kPartnerName ? nameHint : Tx(Id::HintReachingHost));
        return cards::Show(overlay);
    }
    cards::Card(overlay, Tx(in                       ? Id::CardConnected
                            : link == Link::NoAnswer ? Id::CardCouldNotConnect
                                                     : Id::CardConnectionLost),
                in ? PlayerCount(2 + static_cast<int>(lobby.others.size()), lobby.admitted) : "");
    cards::Row(overlay, Tx(Id::RowHost), host, kAddress);
    cards::Row(overlay, Tx(Id::RowHostShepard), in ? Named(names::PartnerName(), Connected(lobby.pingMs)) : std::string(kNone), in ? kPlain : kDim);
    cards::Row(overlay, Tx(Id::RowYouSquadmate), OwnRow());
    for (session::LobbyInfo::Player const& p : lobby.others)
        if (in) cards::Row(overlay, PlayerLabel(p.slot, lobby.admitted), Named(p.name, Tx(Id::CardConnected)));
    if (in && lobby.waitingForSave) cards::Row(overlay, Tx(Id::RowCareer), Tx(Id::CareerHostsSave) + kEllipsis, kPending);
    else if (in) cards::Row(overlay, Tx(Id::RowCareer), Tx(Id::CareerHostChoosing) + kEllipsis, kPending);
    else cards::Row(overlay, Tx(Id::RowCareer), kNone, kDim);
    cards::Hint(overlay, in && (typing || selected == kPartnerName) ? nameHint
                         : in && lobby.waitingForSave
                             ? Tx(Id::HintInHostPlaying)
                         : in ? Tx(Id::HintInHostChoosing)
                         : link == Link::NoAnswer && g_state.byCode ? Tx(Id::HintNoAnswerCode)
                         : link == Link::NoAnswer ? Tx(Id::HintNoAnswerAddress, {g_state.address})
                                                  : Tx(Id::HintConnectionLost));
    cards::Show(overlay);
}

bool EndTyping() {
    g_state.editing = false;
    return std::exchange(g_state.editingName, false);
}

void EditTick(Movie const& menu, Movie const& overlay) {
    std::string state = overlay.Text("editState");
    if (state == "editing" && overlay.Bool("editPaste")) overlay.Set("editPaste", Value(false)), cards::PasteIntoField(overlay);
    if (state == "editing") return;
    bool const name = EndTyping();
    flash::SetPanelInput(g_state.overlay, false);
    if (state == "done" && name) {
        if (names::OwnChangeable()) names::SetOwn(FromUtf8(overlay.Text("editText")));
        else Log("menu: our name not changed: our load into the session began while we typed");
    } else if (state == "done") {
        std::string text = overlay.Text("editText");
        size_t a = text.find_first_not_of(" \t"), b = text.find_last_not_of(" \t");
        g_state.address = a == std::string::npos ? "" : text.substr(a, b - a + 1);
        g_state.joinError = session::StartError::None;
        Log("menu: host address set");
    }
    g_state.overlayShown.clear();
    if (menu.Text("mecoop_screen") == kJoinLan) ApplyJoinLan(menu);
}

bool ShowNotice(Movie const& menu, Movie const& overlay) {
    MenuAdapter::Place place;
    if (!g_game.menu.noticePlace(menu, overlay, &place)) return false;
    std::string const brandTitle = Tx(Id::BrandTitle), brandLine = text::BrandLine(), brandBy = Tx(Id::ByMellowFellows) + "  \xc2\xb7  mellow-fellows.eu",
                      brandDisclaimer = Tx(Id::BrandDisclaimer);
    Value args[8];
    args[0] = Value(place.left), args[1] = Value(place.top), args[2] = Value(place.width);
    args[3] = Value(brandTitle.c_str());
    args[4] = Value(kModVersion);
    args[5] = Value(brandLine.c_str());
    args[6] = Value(brandBy.c_str());
    args[7] = Value(brandDisclaimer.c_str());
    overlay.Invoke("brand", nullptr, args, 8);
    return true;
}

void DrawOverlay(Movie const& menu) {
    std::string screen = menu && g_game.menu.inPages(menu) ? menu.Text("mecoop_screen") : std::string();
    bool notice = menu && !g_game.menu.inPages(menu) && g_game.menu.started(menu) && flash::FocusPanel() == flash::FindPanel(g_game.menu.panel);
    char const* const own = g_game.overlay.kind();
    bool wanted = !::notice::UiHidden() && (notice || own || OurPage(screen));
    if (g_state.overlay && g_state.overlay != flash::FindPanel(kOverlayTag)) g_state.overlay = nullptr, EndTyping();
    if (!wanted) {
        if (g_state.overlay && !g_state.overlayHidden) {
            if (Movie overlay = Movie::Of(g_state.overlay); overlay && overlay.Defined("clear")) overlay.Invoke("clear", nullptr);
            if (g_state.editing) flash::SetPanelInput(g_state.overlay, false);
            g_state.overlayHidden = true;
            Log("menu: overlay hidden (its panel kept)");
        }
        if (g_state.overlay) g_state.overlay->IsVisible = 0;
        g_state.overlayKind.clear(), g_state.overlayShown.clear();
        EndTyping();
        return;
    }
    if (!g_state.overlay) {
        g_state.overlay = flash::FindPanel(kOverlayTag);
        if (!g_state.overlay) {
            if (!flash::RegisterPanel(kOverlayTag, "Overlay", ui::kOverlay, ui::kOverlaySize, g_game.overlay.z))
                return Log("menu: WARNING the overlay's panel type couldn't be registered");
            g_state.overlay = flash::OpenPanel(kOverlayTag);
            if (!g_state.overlay) return Log("menu: WARNING the overlay panel didn't open");
            ++g_state.overlayOpens;
            g_state.overlayBuilds.NewPanel();
            Log("menu: overlay opened");
            g_state.overlayHidden = false;
        } else {
            Log("menu: overlay panel found open: taken");
            g_state.overlayHidden = true;
            if (Movie const kept = Movie::Of(g_state.overlay)) g_state.overlayBuilds.Take(kept);
        }
        if (g_game.overlay.everyCharacter) flash::AllowEveryCharacter(g_state.overlay);
        g_state.overlayKind.clear(), g_state.overlayShown.clear();
    }
    if (g_state.overlayHidden) {
        g_state.overlay->IsVisible = 1;
        g_state.overlayHidden = false;
        Log("menu: overlay shown (its panel kept)");
    }
    Movie overlay = Movie::Of(g_state.overlay);
    if (!overlay || !overlay.Defined("show")) return;
    char const* kind = notice ? "notice" : own ? own : "screens";
    if (g_state.overlayKind != kind) overlay.Invoke("clear", nullptr), g_state.overlayKind = kind, g_state.overlayShown.clear();
    if (notice) {
        if (g_state.overlayShown.empty() && ShowNotice(menu, overlay)) g_state.overlayShown = kind;
        return;
    }
    if (own) return g_game.overlay.draw(overlay, own, &g_state.overlayShown);
    session::LobbyInfo lobby = g_game.session.now();
    int pingStep = lobby.pingMs < 0 ? -1 : lobby.pingMs / 10;
    if (g_state.editing) return EditTick(menu, overlay);
    if (screen == kInvite) CodeEntry(menu, kCopyCode, Id::MenuCopyCode);
    if (screen == kJoinNet) CodeEntry(menu, kNetCopy, Id::MenuCopyReply);
    bool failed = JoinFailed(lobby);
    int selected = g_game.menu.selected(menu);
    int waitedS = static_cast<int>((GetTickCount64() - g_state.connectSinceMs) / 1000);
    bool const waiting = screen == kPartnerLobby && (lobby.link == session::LobbyInfo::Link::Connecting || lobby.link == session::LobbyInfo::Link::Connected);
    std::string state = screen + "/" + std::to_string(lobby.partner) + "/" + std::to_string(lobby.players) + "/" + std::to_string(pingStep) + "/" +
                        std::to_string(static_cast<int>(lobby.link)) + "/" + g_state.address + "/" + std::to_string(static_cast<int>(g_state.joinError)) + "/" +
                        std::to_string(static_cast<int>(g_state.hostError)) + "/" + std::to_string(static_cast<int>(lobby.refused.kind)) + "/" +
                        lobby.refused.theirs + "/" + lobby.refused.ours + "/" + lobby.refused.theirVersion + "/" + std::to_string(lobby.refused.order) + "/" +
                        (lobby.refused.theirsOlder ? "o" : "") + "/" + (waiting ? std::to_string(waitedS) : "") + "/" +
                        ToUtf8(names::Own()) + "/" + ToUtf8(names::PartnerName()) + "/" + OthersKey(lobby) + "/" + reach::Current().Key() + "/" + reach::Codes().Key() + "/" + g_state.codeRefusal + "/" +
                        std::to_string(selected) + "/" + (names::OwnChangeable() ? "c" : "f");
    if (state == g_state.overlayShown) return;
    double left, top, right, bottom;
    if (!g_game.menu.freeArea(menu, overlay, &left, &top, &right, &bottom)) return;
    cards::Area(overlay, left, top, right, bottom);
    cards::Footer(overlay);
    std::string const ownName = ToUtf8(names::Own()), partnerName = lobby.partner ? ToUtf8(names::PartnerName()) : std::string();
    if (std::string const shown = ownName + "\n" + partnerName; screen != kHub && shown != g_state.namesLogged)
        g_state.namesLogged = shown, Log("menu: the card's names: ours \"%s\", the partner's \"%s\"", ownName.c_str(), partnerName.c_str());
    bool const fixed = !names::OwnChangeable();
    if (screen == kHub) {
        ShowHub(overlay, selected, static_cast<int>(menu.Number("mecoop_hubRejoin", -1)), static_cast<int>(menu.Number("mecoop_hubForget", -1)));
    } else if (screen == kHostLobby) {
        ShowHostLobby(overlay, lobby, selected);
        if (menu.Bool("mecoop_partner") != lobby.partner) CareerEntries(menu, lobby.partner);
        if (menu.Bool("mecoop_inviteFull") != !SlotFree(lobby)) InviteEntry(menu, !SlotFree(lobby));
        if (menu.Bool("mecoop_nameFixed") != fixed) Entry(menu, kHostName, Tx(Id::MenuYourName), Command::None, fixed), menu.Set("mecoop_nameFixed", Value(fixed));
    } else if (screen == kInvite) {
        if (!SlotFree(lobby)) {
            Log("menu: Invite Player: the lobby is full: back to the lobby");
            g_state.codeRefusal.clear();
            Enter(menu, kHostLobby);
        } else {
            ShowInvite(overlay, lobby, selected);
        }
    } else if (screen == kJoinNet) {
        ShowJoinNet(overlay, selected);
    } else if (screen == kJoinLan) {
        ShowJoinLan(overlay, false, selected);
    } else {
        ShowPartnerLobby(overlay, lobby, waitedS, selected);
        if (menu.Bool("mecoop_failed") != failed) Enter(menu, kPartnerLobby);
        else if (!failed && g_game.menu.label(menu, kPartnerLeave) != PartnerEntry(lobby))
            Entry(menu, kPartnerLeave, PartnerEntry(lobby));
        if (!failed && menu.Bool("mecoop_nameFixed") != fixed)
            Entry(menu, kPartnerName, Tx(Id::MenuYourName), Command::None, fixed), menu.Set("mecoop_nameFixed", Value(fixed));
    }
    g_state.overlayShown = state;
}

void Connect(Movie const& movie, std::string const& address) {
    reach::JoinCancel();
    g_state.byCode = false;
    g_state.address = address;
    g_state.joinError = session::StartError::None;
    g_state.connectSinceMs = GetTickCount64();
    Log("menu: connecting to the host");
    std::string host;
    uint16_t port = 0;
    netaddr::Split(address, &host, &port);
    if (!g_game.session.join(host, port, nullptr)) {
        g_state.joinError = g_game.session.lastError();
        return Enter(movie, kJoinLan);
    }
    notice::DropEnded("the partner's lobby opened");
    Enter(movie, kPartnerLobby);
}

void ConnectByCode(Movie const& movie, ENetHost* via, std::string const& address, uint16_t port) {
    g_state.byCode = true;
    g_state.joinError = session::StartError::None;
    g_state.connectSinceMs = GetTickCount64();
    Log("menu: connecting to the host through the codes");
    if (!g_game.session.join(address, port, via)) {
        g_state.joinError = g_game.session.lastError();
        if (movie) Enter(movie, kJoinNet);
        return;
    }
    notice::DropEnded("the partner's lobby opened");
    if (movie) Enter(movie, kPartnerLobby);
}

}

void SetGame(Game const& game) {
    g_game = game;
}

bool Ready() {
    MenuAdapter const& m = g_game.menu;
    OverlayGame const& o = g_game.overlay;
    Session const& s = g_game.session;
    bool const menu = m.panel && m.shown && m.noticePlace && m.install && m.started && m.inPages && m.listBuilt && m.keepMainEntry && m.enter &&
                      m.title && m.entry && m.dotsEntry && m.label && m.length && m.selected && m.mark && m.setMark && m.freeArea;
    if (menu && o.z && o.kind && o.draw && s.now && s.host && s.hostAgain && s.join && s.lastError && s.stop && s.ownSlot) return true;
    Log("menu: ERROR a part of the game's side isn't set (lobby::SetGame)");
    return false;
}

Movie Menu() {
    UBioSFPanel* const panel = flash::FindPanel(g_game.menu.panel);
    return panel && g_game.menu.shown(panel) ? Movie::Of(panel) : Movie();
}

void FrameStart(Movie const& movie) {
    if (movie && g_game.menu.install(movie)) Keep(movie);
    Choice choice = g_state.choice;
    g_state.choice = Choice::None;
    if (choice == Choice::Host) {
        Log("menu: Host Co-Op: opening the lobby");
        g_state.hostError = session::StartError::None;
        if (g_game.session.host()) notice::DropEnded("the lobby opened"), Enter(movie, kHostLobby);
        else g_state.hostError = g_game.session.lastError(), g_state.overlayShown.clear();
    } else if (choice == Choice::Invite) {
        Log("menu: Invite Player");
        g_state.codeRefusal.clear();
        Enter(movie, kInvite);
    } else if (choice == Choice::ToLobby) {
        Log("menu: Invite Player: back to the lobby");
        g_state.codeRefusal.clear();
        Enter(movie, kHostLobby);
    } else if (choice == Choice::CloseLobby) {
        Log("menu: lobby closed");
        g_state.codeRefusal.clear();
        g_game.session.stop();
        Enter(movie, kHub);
    } else if (choice == Choice::JoinNet || choice == Choice::JoinLan || choice == Choice::BackToJoin) {
        g_state.hostError = g_state.joinError = session::StartError::None;
        if (choice == Choice::BackToJoin) g_game.session.stop();
        if (choice != Choice::BackToJoin) g_state.byCode = choice == Choice::JoinNet;
        Enter(movie, choice == Choice::JoinNet ? kJoinNet : choice == Choice::JoinLan ? kJoinLan : JoinPage());
    } else if (choice == Choice::ToHub) {
        reach::JoinCancel();
        g_state.codeRefusal.clear();
        Enter(movie, kHub);
    } else if (choice == Choice::CopyCode) {
        CopyCode();
    } else if (choice == Choice::Rejoin) {
        g_state.hostError = g_state.joinError = session::StartError::None;
        if (last_session::Role() == "code") {
            g_state.byCode = true;
            g_state.codeRefusal = reach::Words(reach::JoinRemembered());
            Log("menu: Rejoin last session by code: %s", g_state.codeRefusal.empty() ? "punching" : "refused");
            Enter(movie, kJoinNet);
        } else if (std::string const address = last_session::Host(); !address.empty()) {
            Log("menu: Rejoin last session on the LAN");
            g_state.byCode = false;
            Connect(movie, address);
        } else {
            Log("menu: Rejoin last session: no address remembered");
            g_state.byCode = false;
            Enter(movie, kJoinLan);
        }
    } else if (choice == Choice::Forget) {
        ForgetLastSession();
        Enter(movie, kHub);
    } else if (choice == Choice::PasteCode) {
        TakeCode(clipboard::Text());
    } else if (choice == Choice::LeaveLobby) {
        Log("menu: left the lobby");
        g_game.session.stop();
        Enter(movie, kHub);
    } else if (choice == Choice::EditAddress && g_state.overlay) {
        ShowJoinLan(Movie::Of(g_state.overlay), true);
        Value args[2];
        args[0] = Value(kLanAddressRow);
        args[1] = Value(g_state.address.c_str());
        Movie::Of(g_state.overlay).Invoke("edit", nullptr, args, 2);
        flash::SetPanelInput(g_state.overlay, true);
        g_state.editing = true;
    } else if (choice == Choice::EditName && g_state.overlay && names::OwnChangeable()) {
        bool const host = movie.Text("mecoop_screen") == kHostLobby;
        if (host) ShowHostLobby(Movie::Of(g_state.overlay), g_game.session.now(), kHostName, true);
        else ShowPartnerLobby(Movie::Of(g_state.overlay), g_game.session.now(), static_cast<int>((GetTickCount64() - g_state.connectSinceMs) / 1000), kPartnerName, true);
        std::string const own = ToUtf8(names::Own());
        Value args[3];
        args[0] = Value(host ? kHostNameRow : kPartnerNameRow);
        args[1] = Value(own.c_str());
        args[2] = Value(static_cast<int>(names::kMaxChars));
        Movie::Of(g_state.overlay).Invoke("edit", nullptr, args, 3);
        flash::SetPanelInput(g_state.overlay, true);
        g_state.editing = true, g_state.editingName = true;
    } else if (choice == Choice::Connect && !g_state.address.empty()) {
        Connect(movie, g_state.address);
    } else if (choice == Choice::Retry && g_state.byCode) {
        g_game.session.stop();
        Enter(movie, kJoinNet);
    } else if (choice == Choice::Retry) {
        Connect(movie, g_state.address);
    }
    ENetHost* via = nullptr;
    std::string viaAddress;
    uint16_t viaPort = 0;
    if (reach::TakeJoinPath(&via, &viaAddress, &viaPort)) ConnectByCode(movie, via, viaAddress, viaPort);
    session::LobbyInfo const lobby = g_game.session.now();
    if (lobby.joining) g_state.byCode = lobby.byCode;
    if (lobby.partner && !g_state.sessionIn) RecordSession(lobby);
    g_state.sessionIn = lobby.partner;
}

void OverlayTick(Movie const& movie) {
    std::string const shown = g_state.overlayShown;
    DrawOverlay(movie);
    if (g_state.overlay && !g_state.overlayHidden && g_state.overlayShown != shown)
        if (Movie const overlay = Movie::Of(g_state.overlay); overlay && overlay.Defined("show")) g_state.overlayBuilds.Check(overlay);
}

double CardBottom() {
    if (!g_state.overlay || g_state.overlay != flash::FindPanel(kOverlayTag) || g_state.overlayHidden || g_state.overlayKind != "screens") return 0;
    Movie const overlay = Movie::Of(g_state.overlay);
    Value bounds;
    if (!overlay || !overlay.Bool("ui._visible") || !overlay.Bool("ui.b1._visible")) return 0;
    if (!overlay.Invoke("ui.b1.getBounds", &bounds) || !overlay.Set("mecoop_bounds", bounds)) return 0;
    return overlay.Number("mecoop_bounds.yMax");
}

void Uninstall() {
    if (g_state.overlay && g_state.overlay == flash::FindPanel(kOverlayTag)) {
        if (Movie const overlay = Movie::Of(g_state.overlay); overlay && overlay.Defined("clear")) overlay.Invoke("clear", nullptr);
        if (g_state.editing) flash::SetPanelInput(g_state.overlay, false);
        g_state.overlay->IsVisible = 0;
    }
    g_state.Reset();
}

bool OurPage(std::string const& screen) {
    return screen == kHub || screen == kHostLobby || screen == kInvite || screen == kJoinNet || screen == kJoinLan || screen == kPartnerLobby;
}

void BuildPage(Movie const& movie, std::string const& screen) {
    if (screen == kHostLobby) return ApplyHostLobby(movie, g_game.session.now());
    if (screen == kInvite) return ApplyInvite(movie);
    if (screen == kJoinNet) return ApplyJoinNet(movie);
    if (screen == kJoinLan) return ApplyJoinLan(movie);
    if (screen == kPartnerLobby) return ApplyPartnerLobby(movie, JoinFailed(g_game.session.now()));
    ApplyHub(movie);
}

void HubChosen() {
    g_state.hostError = session::StartError::None;
}

void Choose(Movie const& movie, int selected, std::function<void()> const& original) {
    std::string screen = movie.Text("mecoop_screen");
    if (screen == kHostLobby) {
        if ((selected == kNewCareer || selected == kLoadCareer) && !movie.Bool("mecoop_partner")) return;
        if (selected == kInviteEntry && movie.Bool("mecoop_inviteFull")) return;
        if (selected == kHostName && movie.Bool("mecoop_nameFixed")) return;
        original();
        if (selected == kCloseLobby) g_state.choice = Choice::CloseLobby;
        if (selected == kHostName) g_state.choice = Choice::EditName;
        if (selected == kInviteEntry) g_state.choice = Choice::Invite;
        return;
    }
    if (screen == kInvite) {
        if (selected == kCopyCode && !movie.Bool("mecoop_codeReady")) return;
        original();
        g_state.choice = selected == kCopyCode ? Choice::CopyCode : Choice::PasteCode;
        return;
    }
    bool const failed = movie.Bool("mecoop_failed");
    if (screen == kJoinNet && selected == kNetCopy && !movie.Bool("mecoop_codeReady")) return;
    if (screen == kJoinLan && selected == kLanConnect && g_state.address.empty()) return;
    if (screen == kPartnerLobby && !failed && selected == kPartnerName && movie.Bool("mecoop_nameFixed")) return;
    original();
    if (screen == kHub && selected >= 0)
        g_state.choice = selected == kHubHost                                                 ? Choice::Host
                         : selected == kHubJoinNet                                            ? Choice::JoinNet
                         : selected == kHubJoinLan                                            ? Choice::JoinLan
                         : selected == static_cast<int>(movie.Number("mecoop_hubRejoin", -1)) ? Choice::Rejoin
                         : selected == static_cast<int>(movie.Number("mecoop_hubForget", -1)) ? Choice::Forget
                                                                                              : Choice::None;
    if (screen == kJoinNet) g_state.choice = selected == kNetPaste ? Choice::PasteCode : Choice::CopyCode;
    if (screen == kJoinLan) g_state.choice = selected == kLanAddress ? Choice::EditAddress : Choice::Connect;
    if (screen == kPartnerLobby)
        g_state.choice = failed ? (selected == 0 ? Choice::Retry : Choice::BackToJoin) : selected == kPartnerName ? Choice::EditName : PartnerBack();
}

bool Back(Movie const& movie) {
    std::string const screen = movie.Text("mecoop_screen");
    if (screen == kHostLobby) return g_state.choice = Choice::CloseLobby, true;
    if (screen == kInvite) return g_state.choice = Choice::ToLobby, true;
    if (screen == kJoinNet || screen == kJoinLan) return g_state.choice = Choice::ToHub, true;
    if (screen == kPartnerLobby) return g_state.choice = movie.Bool("mecoop_failed") ? Choice::BackToJoin : PartnerBack(), true;
    return false;
}

void TakeCode(std::string const& text) {
    bool const host = g_game.session.now().hosting;
    g_state.codeRefusal = reach::Words(host ? reach::PasteReply(text) : reach::PasteHostCode(text));
    Log("menu: a code pasted (%zu characters) on the %s card: %s", text.size(), host ? "host" : "join", g_state.codeRefusal.empty() ? "taken" : "refused");
    g_state.overlayShown.clear();
}

void CopyCode() {
    reach::CodeView const c = reach::Codes();
    if (c.own != reach::CodeView::Own::Ready) return Log("menu: no code to copy yet");
    if (clipboard::Copy(c.code)) Log("menu: our %s copied to the clipboard", g_game.session.now().hosting ? "code" : "reply code");
}

std::string const& CodeRefusal() {
    return g_state.codeRefusal;
}

std::string InviteText() {
    reach::CodeView const code = reach::Codes();
    bool const refused = !CodeRefusal().empty();
    std::string const copy = code.own == reach::CodeView::Own::Ready    ? Tx(Id::InviteStepCopy)
                             : code.own == reach::CodeView::Own::Making ? Tx(Id::CodeMaking) + kEllipsis
                                                                        : Tx(Id::CodeNotMade);
    std::string const paste = refused ? Tx(Id::CodeNotTaken) : CodeLinkText(code, Tx(Id::InviteStepPaste));
    std::string const out = Tx(Id::InviteStep, {"1", copy}) + "\n" + Tx(Id::InviteStep, {"2", paste}) + "\n";
    if (refused) return out + CodeRefusal();
    if (code.link == reach::CodeView::Link::Failed) return out + NoPath();
    return out + Tx(Id::HintInviteInPlay);
}

void ClearCodeRefusal() {
    g_state.codeRefusal.clear();
}

void CodeCommand(std::string const& arg) {
    if (arg.empty() || arg == "show") {
        reach::CodeView const c = reach::Codes();
        return Log("code: own %s %s", c.own == reach::CodeView::Own::Ready ? "ready" : c.own == reach::CodeView::Own::Making ? "making" : "none",
                   c.code.c_str());
    }
    if (arg == "copy") return CopyCode();
    if (arg.rfind("clip ", 0) == 0) {
        bool const ok = clipboard::Copy(arg.substr(5));
        return Log("code: clip: %s (%zu characters)", ok ? "the text is on our clipboard" : "the clipboard refused it", arg.size() - 5);
    }
    if (arg == "paste") return TakeCode(clipboard::Text());
    if (arg.rfind("paste ", 0) == 0) return TakeCode(arg.substr(6));
    if (arg == "test restricted on" || arg == "test restricted off") return reach::TestRestricted(arg.back() == 'n');
    if (arg.rfind("test ", 0) == 0 && (arg.size() > 3 && (arg.compare(arg.size() - 3, 3, " on") == 0 || arg.compare(arg.size() - 4, 4, " off") == 0))) {
        bool const on = arg.compare(arg.size() - 3, 3, " on") == 0;
        return reach::TestKnob(arg.substr(5, arg.size() - 5 - (on ? 3 : 4)), on);
    }
    if (arg == "rejoin") {
        g_state.codeRefusal = reach::Words(reach::JoinRemembered());
        g_state.overlayShown.clear();
        return Log("code: rejoin %s", g_state.codeRefusal.empty() ? "started" : g_state.codeRefusal.c_str());
    }
    if (arg == "forget") return reach::ForgetPartner();
    if (arg == "fieldpaste") {
        if (!g_state.editing || !g_state.overlay) return Log("code: fieldpaste: no text field open");
        return cards::PasteIntoField(Movie::Of(g_state.overlay));
    }
    if (arg == "remembered") {
        reach::Remembered const r = reach::RememberedPartner();
        std::string const last = last_session::Role();
        return Log("code: remembered %s%s%s; the last session's role \"%s\", the hub's Rejoin last session %s", r.any ? (r.host ? "a partner we hosted: " : "a host we joined: ") : "none",
                   r.any ? r.name.c_str() : "", r.thisRun ? " (this run)" : "", last.c_str(), last_session::CanRejoin() ? "shown" : "not shown");
    }
    Log("usage: code show | copy | clip <text> | paste [<text>] | rejoin | forget | remembered | fieldpaste | test restricted|publicloop|wrongkey|making|nocode on|off");
}

void StatusCommand(std::string const& arg) {
    if (!arg.empty() && arg != "status") return Log("usage: menu [status]");
    bool const open = g_state.overlay && g_state.overlay == flash::FindPanel(kOverlayTag);
    Movie const overlay = open ? Movie::Of(g_state.overlay) : Movie();
    cards::Builds clips;
    if (overlay) clips.Take(overlay);
    Log("menu: overlay %s, kind %s; clips made card %.0f brand %.0f bar %.0f chip %.0f choosing %.0f edit %.0f; panels opened %u",
        !open ? "none" : g_state.overlayHidden || !g_state.overlay->IsVisible ? "open hidden" : "open", g_state.overlayKind.empty() ? "none" : g_state.overlayKind.c_str(), clips.made[0], clips.made[1],
        clips.made[2], clips.made[3], clips.made[4], clips.made[5], g_state.overlayOpens);
}

}
