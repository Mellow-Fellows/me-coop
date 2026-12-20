// Copyright © 2026 Konstantin Köppe and Dominik König (Mellow Fellows) and contributors (see CONTRIBUTORS)
// SPDX-License-Identifier: LicenseRef-MellowFellows-Noncommercial-1.0
// See LICENSE.md.
#include "menu.hpp"

#include <winsock2.h>
#include <ws2tcpip.h>
#include <iphlpapi.h>

#include <cstdio>
#include <cstring>
#include <fstream>
#include <algorithm>
#include <iterator>
#include <string>
#include <utility>
#include <vector>

#include "LESDK/Headers.hpp"
#include "common/engine.hpp"
#include "common/objref.hpp"
#include "common/log.hpp"
#include "agree.hpp"
#include "flash.hpp"
#include "game_build.hpp"
#include "mirror.hpp"
#include "msgbox.hpp"
#include "names.hpp"
#include "text.hpp"
#include "net.hpp"
#include "notice.hpp"
#include "reach.hpp"
#include "ui/movies.hpp"
#include "version.hpp"

using namespace mecoop;

namespace menu {
namespace {

using flash::CallParams;
using flash::Movie;
using flash::Value;

constexpr char const* kPanel = "MainMenu";
constexpr double kMoveInit = 2;
constexpr char const* kUnusedCommand = "\x01\x08\x07";
using text::Id;
std::string Tx(Id id, std::initializer_list<std::string_view> args = {}) {
    return text::U(id, args);
}
constexpr char const* kShowLoadGui = "\x01\x08\x06";
constexpr char const* kStartNewGame = "\x01\x08\x01";
constexpr char const* kHub = "coop";
constexpr char const* kHostLobby = "host";
constexpr char const* kJoinNet = "joinnet";
constexpr char const* kJoinLan = "joinlan";
constexpr char const* kPartnerLobby = "partner";
constexpr char const* kInvite = "invite";
constexpr int kNewCareer = 0, kLoadCareer = 1, kHostName = 2, kCloseLobby = 3;
constexpr int kCopyCode = 0, kPasteReply = 1;
struct HostEntries {
    int invite = -1, name = kHostName, close = kCloseLobby, length = 4;
};
HostEntries HostEntriesOf(bool invite) {
    return invite ? HostEntries{2, 3, 4, 5} : HostEntries{};
}
bool InviteShown(net::LobbyInfo const& lobby) {
    return lobby.players > 0 && lobby.players < lobby.admitted;
}
constexpr int kHubHost = 0, kHubJoinNet = 1, kHubJoinLan = 2;
constexpr int kNetPaste = 0, kNetCopy = 1;
constexpr int kLanAddress = 0, kLanConnect = 1;
constexpr int kPartnerName = 0, kPartnerLeave = 1;
constexpr int kHostNameRow = 3, kLanAddressRow = 0, kPartnerNameRow = 2;
constexpr char const* kOverlayTag = "MECoopOverlay";
constexpr int kOverlayZ = 225;

enum class Choice { None, Host, JoinNet, JoinLan, Rejoin, Forget, CloseLobby, ToHub, EditAddress, EditName, Connect, LeaveLobby, Retry,
                    BackToJoin, CopyCode, PasteCode, Invite, ToLobby };
Choice g_choice = Choice::None;
UBioSFPanel* g_overlay = nullptr;
bool g_overlayHidden = false;
unsigned g_overlayOpens = 0;
constexpr char const* kOverlayElements[] = {"card", "brand", "bar", "chip", "choosing", "edit"};
double g_overlayBuilds[std::size(kOverlayElements)] = {};
double g_cardDropped = 0;
std::string g_overlayKind;
std::string g_overlayShown;
bool g_editing = false;
bool g_editingName = false;
std::string g_address;
net::StartError g_joinError = net::StartError::None;
net::StartError g_hostError = net::StartError::None;
ULONGLONG g_connectSinceMs = 0;
bool g_byCode = false;
std::string g_codeRefusal;
bool g_lastHostLoaded = false;
bool g_sessionIn = false;
std::string g_namesLogged;

std::wstring LastHostFile() {
    return DataDir() + L"last_host.txt";
}

std::wstring LastJoinFile() {
    return DataDir() + L"last_join.txt";
}

void LoadLastHost() {
    if (g_lastHostLoaded) return;
    g_lastHostLoaded = true;
    std::ifstream in(LastHostFile());
    std::string line;
    if (g_address.empty() && std::getline(in, line)) g_address = line;
}

std::string LastHost() {
    std::ifstream in(LastHostFile());
    std::string line;
    std::getline(in, line);
    return line;
}

void RememberHost(std::string const& address) {
    std::ofstream out(LastHostFile(), std::ios::trunc);
    out << address << "\n";
}

std::string LastJoin() {
    std::ifstream in(LastJoinFile());
    std::string line;
    std::getline(in, line);
    return line == "code" || line == "lan" || line == "hosted" ? line : std::string();
}

void RememberJoin(char const* role) {
    std::ofstream out(LastJoinFile(), std::ios::trunc);
    out << role << "\n";
    if (!out) return Log("menu: WARNING last_join.txt couldn't be written");
    Log("menu: the last session remembered: %s", role);
}

bool Exists(std::wstring const& file) {
    return GetFileAttributesW(file.c_str()) != INVALID_FILE_ATTRIBUTES;
}

bool CanRejoin() {
    std::string const last = LastJoin();
    return last == "code" || last == "lan";
}

bool CanForget() {
    return !LastJoin().empty() || reach::RememberedPartner().any || Exists(LastHostFile());
}

void ForgetLastSession() {
    reach::ForgetPartner();
    DeleteFileW(LastJoinFile().c_str());
    DeleteFileW(LastHostFile().c_str());
    g_address.clear(), g_lastHostLoaded = true;
    Log("menu: the last session forgotten (last_join.txt, partner.txt, last_host.txt)");
}

void RecordSession(net::LobbyInfo const& lobby) {
    if (lobby.hosting) return RememberJoin("hosted");
    if (lobby.byCode) return RememberJoin("code");
    RememberJoin("lan");
    std::string address = lobby.address;
    if (lobby.port != mecoop::proto::kDefaultPort) address += ":" + std::to_string(lobby.port);
    RememberHost(address);
    g_address = address, g_lastHostLoaded = true;
}

void SplitAddress(std::string const& typed, std::string* host, uint16_t* port) {
    *host = typed, *port = mecoop::proto::kDefaultPort;
    size_t const colon = typed.rfind(':');
    if (colon == std::string::npos || typed.find(':') != colon) return;
    char* end = nullptr;
    unsigned long const p = strtoul(typed.c_str() + colon + 1, &end, 10);
    if (colon + 1 == typed.size() || *end || !p || p > 65535) return;
    *host = typed.substr(0, colon), *port = static_cast<uint16_t>(p);
}

bool JoinFailed(net::LobbyInfo const& lobby) {
    return !lobby.joining || lobby.link == net::LobbyInfo::Link::Refused || lobby.link == net::LobbyInfo::Link::NoAnswer ||
           lobby.link == net::LobbyInfo::Link::Lost;
}

std::string Path(char const* format, int n) {
    char p[96];
    snprintf(p, sizeof p, format, n);
    return p;
}

std::string Slot(int slot) {
    return Path("menuOptionsMC.Text%02d", slot);
}

std::string Entry(int slot, char const* member) {
    return Slot(slot) + "." + member;
}

void PlaceSelection(Movie const& movie, char const* list, int length) {
    Value args[5];
    args[0] = Value(kMoveInit);
    movie.Get(list, &args[1]);
    args[2] = Value(length);
    args[3] = Value(false);
    args[4] = Value(0);
    movie.Invoke("moveSelector", nullptr, args, 5);
}

void CallOriginal(Movie const& movie, char const* name, CallParams const& call) {
    std::string original = std::string("mecoop_") + name;
    movie.Invoke(original.c_str(), call.result, call.args, call.count);
}

constexpr int kAddedSlot = 6;
flash::Function* g_addedOver = nullptr;
flash::Function* g_addedOut = nullptr;
flash::Function* g_addedRelease = nullptr;
flash::Function* g_addedFollow = nullptr;

void AddedEntryOver(Movie const& movie, CallParams const&) {
    movie.Set("nLastHovered", Value(kAddedSlot - 1));
    Value args[2];
    movie.Get(Slot(kAddedSlot).c_str(), &args[0]);
    args[1] = Value(kAddedSlot - 1);
    movie.Invoke("doHighlight", nullptr, args, 2);
}

void AddedEntryOut(Movie const& movie, CallParams const&) {
    movie.Set("nLastHovered", Value(-1));
}

void AddedEntryRelease(Movie const& movie, CallParams const&) {
    movie.Invoke("doClick", nullptr);
}

void AddedEntryFollow(Movie const& movie, CallParams const&) {
    std::string mc = Slot(kAddedSlot), above = Slot(kAddedSlot - 1), twoAbove = Slot(kAddedSlot - 2);
    for (char const* p : {"._alpha", "._x", "._xscale", "._yscale"}) movie.Copy((above + p).c_str(), (mc + p).c_str());
    double y = movie.Number((above + "._y").c_str());
    movie.Set((mc + "._y").c_str(), Value(2 * y - movie.Number((twoAbove + "._y").c_str())));
}

void GiveAddedEntryHandlers(Movie const& movie) {
    std::string mc = Slot(kAddedSlot);
    if (!movie.Defined(mc.c_str())) return;
    Value over, out, release, follow;
    movie.CreateFunction(&over, g_addedOver);
    movie.CreateFunction(&out, g_addedOut);
    movie.CreateFunction(&release, g_addedRelease);
    movie.CreateFunction(&follow, g_addedFollow);
    movie.Set((mc + ".onRollOver").c_str(), over);
    movie.Set((mc + ".onDragOver").c_str(), over);
    movie.Set((mc + ".onRollOut").c_str(), out);
    movie.Set((mc + ".onDragOut").c_str(), out);
    movie.Set((mc + ".onRelease").c_str(), release);
    movie.Set((mc + ".onEnterFrame").c_str(), follow);
    movie.Set((mc + ".m_Index").c_str(), Value(kAddedSlot - 1));
}

bool MakeAddedEntry(Movie const& movie) {
    std::string mc = Slot(kAddedSlot), name = Path("Text%02d", kAddedSlot);
    if (!movie.Defined(mc.c_str())) {
        Value args[2];
        args[0] = Value(name.c_str());
        args[1] = Value(100);
        movie.Invoke((Slot(kAddedSlot - 1) + ".duplicateMovieClip").c_str(), nullptr, args, 2);
        if (!movie.Defined(mc.c_str())) return Log("menu: could not add the main list's sixth entry"), false;
    }
    GiveAddedEntryHandlers(movie);
    AddedEntryFollow(movie, {});
    return true;
}

void ApplyMain(Movie const& movie) {
    int length = static_cast<int>(movie.Number("nMainMenuOptions"));
    bool saves = movie.Bool("m_bHasSaves");
    if (length != (saves ? 5 : 3)) {
        movie.Set("menuOptionsMC.mecoopNotOurs", Value(true));
        return Log("menu: the main list has %d entries (saves: %d), not the movie's own; Co-Op not added", length, saves ? 1 : 0);
    }
    int extras = saves ? 3 : 1;
    if (length + 1 == kAddedSlot && !MakeAddedEntry(movie)) return;
    for (int i = length - 1; i >= extras; --i) {
        movie.Copy(Entry(i + 1, "textBoxMC.textBox.text").c_str(), Entry(i + 2, "textBoxMC.textBox.text").c_str());
        movie.Copy(Entry(i + 1, "sAction").c_str(), Entry(i + 2, "sAction").c_str());
    }
    movie.Set(Entry(extras + 1, "textBoxMC.textBox.text").c_str(), Value(Tx(Id::MenuCoop).c_str()));
    movie.Set(Entry(extras + 1, "sAction").c_str(), Value());
    movie.Set(Entry(length + 1, "_visible").c_str(), Value(true));
    movie.Set("nMainMenuOptions", Value(length + 1));
    movie.Set("mecoop_coopEntry", Value(extras));
    movie.Set("menuOptionsMC.mecoop", Value(true));
    int selected = static_cast<int>(movie.Number("nSelectedEntry"));
    if (movie.Text("mecoop_screen") == "coop") selected = extras, movie.Set("mecoop_screen", Value(""));
    else if (selected >= extras) ++selected;
    movie.Set("nSelectedEntry", Value(selected));
    PlaceSelection(movie, "menuOptionsMC", length + 1);
}

void ExtrasEntry(Movie const& movie, int index, std::string const& label, char const* command, bool dim = false) {
    movie.Set(Path("extraMC.Text%02d.textBoxMC.textBox.text", index + 1).c_str(), Value(label.c_str()));
    movie.Set(Path("extraMC.Text%02d.sAction", index + 1).c_str(), Value(command));
    movie.Set(Path("extraMC.Text%02d.textBoxMC.textBox._alpha", index + 1).c_str(), Value(dim ? 40 : 100));
}

void ExtrasLength(Movie const& movie, int length, int selected) {
    for (int slot = 4; slot <= length && slot <= 5; ++slot)
        movie.Set(Path("extraMC.Text%02d._visible", slot).c_str(), Value(true)), movie.Set(Path("extraMC.Text%02d.enabled", slot).c_str(), Value(true));
    for (int slot = length + 1; slot <= 5; ++slot) movie.Set(Path("extraMC.Text%02d._visible", slot).c_str(), Value(false));
    movie.Set("nExtrasOptions", Value(length));
    movie.Set("nSelectedEntry", Value(selected));
    PlaceSelection(movie, "extraMC", length);
}

void ApplyHostLobby(Movie const& movie, net::LobbyInfo const& lobby) {
    movie.Set("TitleBar.Title.text", Value(Tx(Id::MenuHostCoop).c_str()));
    bool const partner = lobby.partner, invite = InviteShown(lobby);
    HostEntries const e = HostEntriesOf(invite);
    bool const ready = reach::Codes().own == reach::CodeView::Own::Ready;
    bool const fixed = !names::OwnChangeable();
    if (partner) {
        ExtrasEntry(movie, kNewCareer, Tx(Id::MenuStartNewCareer), kStartNewGame);
        ExtrasEntry(movie, kLoadCareer, Tx(Id::MenuLoadCareer), kShowLoadGui);
    } else {
        ExtrasEntry(movie, kCopyCode, Tx(Id::MenuCopyCode), kUnusedCommand, !ready);
        ExtrasEntry(movie, kPasteReply, Tx(Id::MenuPasteReply), kUnusedCommand);
    }
    movie.Set("mecoop_codeReady", Value(ready));
    if (invite) ExtrasEntry(movie, e.invite, Tx(Id::MenuInvitePlayer), kUnusedCommand);
    ExtrasEntry(movie, e.name, Tx(Id::MenuYourName), kUnusedCommand, fixed);
    ExtrasEntry(movie, e.close, Tx(Id::MenuCloseLobby), kUnusedCommand);
    movie.Set("mecoop_partner", Value(partner));
    movie.Set("mecoop_invite", Value(invite));
    movie.Set("mecoop_nameFixed", Value(fixed));
    ExtrasLength(movie, e.length, partner ? kLoadCareer : e.close);
}

void ApplyInvite(Movie const& movie) {
    movie.Set("TitleBar.Title.text", Value(Tx(Id::MenuInvitePlayer).c_str()));
    bool const ready = reach::Codes().own == reach::CodeView::Own::Ready;
    ExtrasEntry(movie, kCopyCode, Tx(Id::MenuCopyCode), kUnusedCommand, !ready);
    ExtrasEntry(movie, kPasteReply, Tx(Id::MenuPasteReply), kUnusedCommand);
    movie.Set("mecoop_codeReady", Value(ready));
    ExtrasLength(movie, 2, ready ? kCopyCode : kPasteReply);
}

void ApplyJoinNet(Movie const& movie) {
    movie.Set("TitleBar.Title.text", Value(Tx(Id::MenuJoinInternet).c_str()));
    bool const ready = reach::Codes().own == reach::CodeView::Own::Ready;
    ExtrasEntry(movie, kNetPaste, Tx(Id::MenuPasteHostCode), kUnusedCommand);
    ExtrasEntry(movie, kNetCopy, Tx(Id::MenuCopyReply), kUnusedCommand, !ready);
    movie.Set("mecoop_codeReady", Value(ready));
    ExtrasLength(movie, 2, ready ? kNetCopy : kNetPaste);
}

void ApplyJoinLan(Movie const& movie) {
    LoadLastHost();
    movie.Set("TitleBar.Title.text", Value(Tx(Id::MenuJoinLan).c_str()));
    ExtrasEntry(movie, kLanAddress, Tx(Id::MenuHostAddress), kUnusedCommand);
    ExtrasEntry(movie, kLanConnect, Tx(Id::MenuConnect), kUnusedCommand, g_address.empty());
    ExtrasLength(movie, 2, g_address.empty() ? kLanAddress : kLanConnect);
}

std::string PartnerEntry(net::LobbyInfo const& lobby) {
    return Tx(lobby.link == net::LobbyInfo::Link::Accepted ? Id::MenuLeaveLobby : Id::MenuCancel);
}

void ApplyPartnerLobby(Movie const& movie, bool failed) {
    movie.Set("TitleBar.Title.text", Value(Tx(Id::MenuCoopLobby).c_str()));
    movie.Set("mecoop_failed", Value(failed));
    if (failed) {
        ExtrasEntry(movie, 0, Tx(Id::MenuRetry), kUnusedCommand);
        ExtrasEntry(movie, 1, Tx(Id::MenuBack), kUnusedCommand);
        ExtrasLength(movie, 2, 0);
    } else {
        bool const fixed = !names::OwnChangeable();
        ExtrasEntry(movie, kPartnerName, Tx(Id::MenuYourName), kUnusedCommand, fixed);
        ExtrasEntry(movie, kPartnerLeave, PartnerEntry(net::Lobby()), kUnusedCommand);
        movie.Set("mecoop_nameFixed", Value(fixed));
        ExtrasLength(movie, 2, kPartnerLeave);
    }
}

void ApplyHub(Movie const& movie) {
    movie.Set("TitleBar.Title.text", Value(Tx(Id::MenuCoop).c_str()));
    ExtrasEntry(movie, kHubHost, Tx(Id::MenuHostCoop), kUnusedCommand);
    ExtrasEntry(movie, kHubJoinNet, Tx(Id::MenuJoinInternet), kUnusedCommand);
    ExtrasEntry(movie, kHubJoinLan, Tx(Id::MenuJoinLan), kUnusedCommand);
    int length = 3;
    int const rejoin = CanRejoin() ? length++ : -1;
    int const forget = CanForget() ? length++ : -1;
    if (rejoin >= 0) ExtrasEntry(movie, rejoin, Tx(Id::MenuRejoin), kUnusedCommand);
    if (forget >= 0) ExtrasEntry(movie, forget, Tx(Id::MenuForget), kUnusedCommand);
    movie.Set("mecoop_hubRejoin", Value(rejoin));
    movie.Set("mecoop_hubForget", Value(forget));
    ExtrasLength(movie, length, 0);
}

bool OurScreen(std::string const& screen) {
    return screen == kHub || screen == kHostLobby || screen == kInvite || screen == kJoinNet || screen == kJoinLan || screen == kPartnerLobby;
}

void ApplyExtras(Movie const& movie) {
    std::string screen = movie.Text("mecoop_screen");
    if (!OurScreen(screen)) {
        if (movie.Defined("mecoop_extrasTitle")) movie.Copy("mecoop_extrasTitle", "TitleBar.Title.text");
        return;
    }
    if (!movie.Defined("mecoop_extrasTitle")) movie.Copy("TitleBar.Title.text", "mecoop_extrasTitle");
    if (screen == kHostLobby) return ApplyHostLobby(movie, net::Lobby());
    if (screen == kInvite) return ApplyInvite(movie);
    if (screen == kJoinNet) return ApplyJoinNet(movie);
    if (screen == kJoinLan) return ApplyJoinLan(movie);
    if (screen == kPartnerLobby) return ApplyPartnerLobby(movie, JoinFailed(net::Lobby()));
    ApplyHub(movie);
}

void EnterScreen(Movie const& movie, char const* screen) {
    movie.Set("mecoop_screen", Value(screen));
    Value frame("MainMenu");
    movie.Invoke("gotoAndStop", nullptr, &frame, 1);
    Value none;
    movie.Invoke("mecoop_ExecuteAButton", nullptr, &none, 1);
}

void ForgetHover(Movie const& movie) {
    movie.Set("nLastHovered", Value(-1));
}

void StopSelectionGlide(Movie const& movie) {
    Value seed(0);
    movie.Invoke("removeTween", nullptr, &seed, 1);
}

void SetMainOptions(Movie const& movie, CallParams const& call) {
    StopSelectionGlide(movie);
    CallOriginal(movie, "setMainOptions", call);
    movie.Set("mecoop_ready", Value(true));
    ApplyMain(movie);
    ForgetHover(movie);
}

void SetExtrasOptions(Movie const& movie, CallParams const& call) {
    StopSelectionGlide(movie);
    CallOriginal(movie, "setExtrasOptions", call);
    movie.Set("mecoop_ready", Value(true));
    ApplyExtras(movie);
    ForgetHover(movie);
}

Choice PartnerBack() {
    return net::Lobby().link == net::LobbyInfo::Link::Accepted ? Choice::LeaveLobby : Choice::BackToJoin;
}

char const* JoinPage() {
    return g_byCode ? kJoinNet : kJoinLan;
}

void ExecuteAButton(Movie const& movie, CallParams const& call) {
    int selected = static_cast<int>(movie.Number("nSelectedEntry", -1));
    if (!movie.Bool("bInExtras")) {
        bool coop = movie.Bool("menuOptionsMC.mecoop") && selected == static_cast<int>(movie.Number("mecoop_coopEntry", -1));
        movie.Set("mecoop_screen", Value(coop ? "coop" : ""));
        if (coop) g_hostError = net::StartError::None;
        return CallOriginal(movie, "ExecuteAButton", call);
    }
    std::string screen = movie.Text("mecoop_screen");
    if (screen == kHostLobby) {
        bool partner = movie.Bool("mecoop_partner");
        HostEntries const e = HostEntriesOf(movie.Bool("mecoop_invite"));
        if (selected == kCopyCode && !partner && !movie.Bool("mecoop_codeReady")) return;
        if (selected == e.name && movie.Bool("mecoop_nameFixed")) return;
        CallOriginal(movie, "ExecuteAButton", call);
        if (selected == e.close) g_choice = Choice::CloseLobby;
        if (selected == e.name) g_choice = Choice::EditName;
        if (e.invite >= 0 && selected == e.invite) g_choice = Choice::Invite;
        if (!partner && selected == kCopyCode) g_choice = Choice::CopyCode;
        if (!partner && selected == kPasteReply) g_choice = Choice::PasteCode;
        return;
    }
    if (screen == kInvite) {
        if (selected == kCopyCode && !movie.Bool("mecoop_codeReady")) return;
        CallOriginal(movie, "ExecuteAButton", call);
        g_choice = selected == kCopyCode ? Choice::CopyCode : Choice::PasteCode;
        return;
    }
    bool const failed = movie.Bool("mecoop_failed");
    if (screen == kJoinNet && selected == kNetCopy && !movie.Bool("mecoop_codeReady")) return;
    if (screen == kJoinLan && selected == kLanConnect && g_address.empty()) return;
    if (screen == kPartnerLobby && !failed && selected == kPartnerName && movie.Bool("mecoop_nameFixed")) return;
    CallOriginal(movie, "ExecuteAButton", call);
    if (screen == kHub && selected >= 0)
        g_choice = selected == kHubHost                                                    ? Choice::Host
                   : selected == kHubJoinNet                                               ? Choice::JoinNet
                   : selected == kHubJoinLan                                               ? Choice::JoinLan
                   : selected == static_cast<int>(movie.Number("mecoop_hubRejoin", -1)) ? Choice::Rejoin
                   : selected == static_cast<int>(movie.Number("mecoop_hubForget", -1)) ? Choice::Forget
                                                                                           : Choice::None;
    if (screen == kJoinNet) g_choice = selected == kNetPaste ? Choice::PasteCode : Choice::CopyCode;
    if (screen == kJoinLan) g_choice = selected == kLanAddress ? Choice::EditAddress : Choice::Connect;
    if (screen == kPartnerLobby)
        g_choice = failed ? (selected == 0 ? Choice::Retry : Choice::BackToJoin) : selected == kPartnerName ? Choice::EditName : PartnerBack();
}

void ExecuteBButton(Movie const& movie, CallParams const& call) {
    std::string screen = movie.Bool("bInExtras") ? movie.Text("mecoop_screen") : std::string();
    if (screen == kHostLobby) return void(g_choice = Choice::CloseLobby);
    if (screen == kInvite) return void(g_choice = Choice::ToLobby);
    if (screen == kJoinNet || screen == kJoinLan) return void(g_choice = Choice::ToHub);
    if (screen == kPartnerLobby) return void(g_choice = movie.Bool("mecoop_failed") ? Choice::BackToJoin : PartnerBack());
    CallOriginal(movie, "ExecuteBButton", call);
}

struct Wrapped {
    char const* name;
    flash::FunctionBody body;
    flash::Function* function;
};
Wrapped g_wrapped[] = {
    {"setMainOptions", &SetMainOptions, nullptr},
    {"setExtrasOptions", &SetExtrasOptions, nullptr},
    {"ExecuteAButton", &ExecuteAButton, nullptr},
    {"ExecuteBButton", &ExecuteBButton, nullptr},
};

void Install(Movie const& movie) {
    for (Wrapped const& w : g_wrapped)
        if (!movie.Defined(w.name)) return;
    for (Wrapped& w : g_wrapped) {
        if (!w.function) w.function = new flash::Function(w.body);
        std::string original = std::string("mecoop_") + w.name;
        movie.Copy(w.name, original.c_str());
        Value fn;
        movie.CreateFunction(&fn, w.function);
        movie.Set(w.name, fn);
    }
    Log("menu: co-op entry installed in the main menu");
    if (movie.Defined("nMainMenuOptions")) movie.Set("mecoop_ready", Value(true));
    if (movie.Bool("menuOptionsMC.mecoop")) GiveAddedEntryHandlers(movie);
}

void Keep(Movie const& movie) {
    if (!movie.Bool("mecoop_ready")) return;
    bool extras = movie.Bool("bInExtras");
    if (!movie.Defined(extras ? "extraMC.Text01" : "menuOptionsMC.Text01")) return;
    std::string screen = movie.Text("mecoop_screen");
    bool lobbyShown = extras && (screen == kHostLobby || screen == kInvite);
    bool hosting = net::Lobby().hosting;
    if (lobbyShown && !hosting) {
        Log("menu: the lobby on screen: hosting again");
        net::StartHost(true);
    } else if (!lobbyShown && hosting) {
        Log("menu: back in the main menu while hosting: the lobby again");
        notice::DropEnded("the lobby's screen again");
        EnterScreen(movie, kHostLobby);
    } else if (extras && screen == kPartnerLobby && !net::Lobby().joining) {
        EnterScreen(movie, JoinPage());
    } else if (!(extras && screen == kPartnerLobby) && net::Lobby().joining) {
        Log("menu: back in the main menu while joined: the partner's lobby again");
        notice::DropEnded("the partner's lobby's screen again");
        EnterScreen(movie, kPartnerLobby);
    } else if (!extras && !movie.Bool("menuOptionsMC.mecoop") && !movie.Bool("menuOptionsMC.mecoopNotOurs") && movie.Defined("nMainMenuOptions")) {
        ApplyMain(movie);
    }
}

std::string LocalAddress() {
    ULONG size = 16 * 1024;
    std::string best;
    for (int attempt = 0; attempt < 2; ++attempt) {
        std::string buffer(size, '\0');
        auto* list = reinterpret_cast<IP_ADAPTER_ADDRESSES*>(buffer.data());
        ULONG r = GetAdaptersAddresses(AF_INET, GAA_FLAG_SKIP_ANYCAST | GAA_FLAG_SKIP_MULTICAST | GAA_FLAG_SKIP_DNS_SERVER, nullptr, list, &size);
        if (r == ERROR_BUFFER_OVERFLOW) continue;
        if (r != NO_ERROR) return {};
        for (auto* a = list; a; a = a->Next) {
            if (a->OperStatus != IfOperStatusUp || a->IfType == IF_TYPE_SOFTWARE_LOOPBACK) continue;
            for (auto* u = a->FirstUnicastAddress; u; u = u->Next) {
                auto const* in = reinterpret_cast<sockaddr_in const*>(u->Address.lpSockaddr);
                unsigned char const* b = reinterpret_cast<unsigned char const*>(&in->sin_addr);
                if (b[0] == 127 || (b[0] == 169 && b[1] == 254)) continue;
                char text[32];
                snprintf(text, sizeof text, "%u.%u.%u.%u", b[0], b[1], b[2], b[3]);
                bool lan = b[0] == 10 || (b[0] == 192 && b[1] == 168) || (b[0] == 172 && b[1] >= 16 && b[1] <= 31);
                if (best.empty() || lan) best = text;
                if (lan) return best;
            }
        }
        break;
    }
    return best;
}

bool FreeArea(Movie const& menu, double* left, double* top, double* right, double* bottom) {
    Value root, bounds;
    if (!menu.Get("_root", &root)) return false;
    if (!menu.Invoke("extraMC.selectorMC.getBounds", &bounds, &root, 1) || !menu.Set("mecoop_bounds", bounds)) return false;
    *right = menu.Number("mecoop_bounds.xMin", 640) - 24;
    if (!menu.Invoke("TitleBar.getBounds", &bounds, &root, 1) || !menu.Set("mecoop_bounds", bounds)) return false;
    *top = menu.Number("mecoop_bounds.yMax", 140) + 24;
    *left = 40, *bottom = 640;
    return *right - *left > 300;
}

enum RowStyle { kPlain = 0, kPending = 1, kAddress = 2, kDim = 3, kFieldError = 4, kErrorLine = 5, kWarn = 6, kWarnValue = 7 };

void OverlayRow(Movie const& overlay, std::string const& label, std::string const& value, RowStyle style = kPlain) {
    Value args[3];
    args[0] = Value(label.c_str());
    args[1] = Value(value.c_str());
    args[2] = Value(static_cast<int>(style));
    overlay.Invoke("row", nullptr, args, 3);
}

void OverlayCard(Movie const& overlay, std::string const& title, std::string const& sub = "", bool pending = false, bool warn = false) {
    Value args[4];
    args[0] = Value(title.c_str());
    args[1] = Value(sub.c_str());
    args[2] = Value(pending);
    args[3] = Value(warn);
    overlay.Invoke("card", nullptr, args, 4);
}

void OverlayHint(Movie const& overlay, std::string const& text) {
    Value hint(text.c_str());
    overlay.Invoke("hint", nullptr, &hint, 1);
}

constexpr char kDot[] = "  \xc2\xb7  ";
constexpr char kEllipsis[] = "\xe2\x80\xa6";
constexpr char kNone[] = "\xe2\x80\x94";

std::string Connected(int pingMs) {
    return pingMs < 0 ? Tx(Id::CardConnected) : Tx(Id::CardConnected) + kDot + Tx(Id::PingMs, {std::to_string(pingMs)});
}

std::string Named(std::wstring const& name, std::string const& value) {
    return name.empty() ? value : ToUtf8(name) + kDot + value;
}

std::string OwnRow() {
    std::wstring const own = names::Own();
    return own.empty() ? Tx(Id::CardYou) : Tx(Id::CardNameYou, {ToUtf8(own)});
}

std::string NameHint(Id role) {
    return Tx(Id::NameHint, {Tx(role)});
}

std::string PlayerCount(int in, int admitted) {
    return "\xc2\xb7 " + Tx(Id::CardPlayerCount, {std::to_string(in), std::to_string(1 + admitted)});
}

std::string OthersKey(net::LobbyInfo const& lobby) {
    std::string key;
    for (net::LobbyInfo::Player const& p : lobby.others)
        key += std::to_string(p.slot) + ":" + ToUtf8(p.name) + ":" + std::to_string(p.pingMs < 0 ? -1 : p.pingMs / 10) + ";";
    return key;
}

std::string PlayerLabel(int slot, int admitted) {
    return admitted == 1 ? Tx(Id::CardPartnerSquadmate) : Tx(Id::CardPlayerNSquadmate, {std::to_string(slot + 1)});
}

void SetFooter(Movie const& overlay) {
    std::string text = Tx(Id::FooterMod, {kModVersion}) + kDot + Tx(Id::ByMellowFellows);
    Value args[2];
    args[0] = Value(text.c_str());
    args[1] = Value("mellow-fellows.eu");
    overlay.Invoke("footer", nullptr, args, 2);
}

struct StartErrorWords {
    std::string line, hint;
};
StartErrorWords WordsOf(net::StartError why, bool hosting) {
    using E = net::StartError;
    switch (why) {
        case E::LoaderOld:
            return {Tx(Id::ErrLoaderOld), Tx(Id::ErrLoaderOldHint)};
        case E::UnsupportedBuild:
            return {Tx(Id::ErrUnsupportedVersion), Tx(Id::ErrUnsupportedVersionHint, {game_build::VersionText(game_build::Current().version)})};
        case E::HooksMissing: return {Tx(Id::ErrHooksMissing), Tx(Id::AnotherModChangedIt)};
        case E::BadAddress: return {Tx(Id::ErrBadAddress), Tx(Id::ErrBadAddressHint)};
        case E::NoSocket:
            return hosting ? StartErrorWords{Tx(Id::ErrPortInUse, {std::to_string(mecoop::proto::kDefaultPort)}), Tx(Id::ErrPortInUseHint)}
                           : StartErrorWords{Tx(Id::ErrNoConnection), Tx(Id::ErrNoConnectionHint)};
        case E::None: break;
    }
    return {};
}

void ShowHub(Movie const& overlay, int selected, int rejoin, int forget) {
    if (g_hostError != net::StartError::None) {
        StartErrorWords const w = WordsOf(g_hostError, true);
        OverlayCard(overlay, Tx(Id::CardCantHost), "", false, true);
        OverlayRow(overlay, "", w.line, kErrorLine);
        OverlayHint(overlay, w.hint);
        Log("menu: card \"Can't host co-op\": %s", w.line.c_str());
        return overlay.Invoke("show", nullptr), void();
    }
    OverlayCard(overlay, "");
    std::string hint;
    if (selected == kHubHost) {
        hint = Tx(Id::HintHubHost);
    } else if (selected == kHubJoinNet) {
        hint = Tx(Id::HintHubJoinNet);
    } else if (selected == kHubJoinLan) {
        hint = Tx(Id::HintHubJoinLan);
    } else if (selected >= 0 && selected == rejoin) {
        std::string const last = LastJoin();
        reach::Remembered const r = reach::RememberedPartner();
        hint = last == "code" ? (r.any && !r.host ? Tx(Id::HintRejoinCodeNamed, {r.name}) : Tx(Id::HintRejoinCode))
                              : (LastHost().empty() ? Tx(Id::HintRejoinLan) : Tx(Id::HintRejoinLanAddress, {LastHost()}));
    } else if (selected >= 0 && selected == forget) {
        hint = Tx(Id::HintForget);
    } else {
        hint = Tx(Id::HintHub);
    }
    OverlayHint(overlay, hint);
    overlay.Invoke("show", nullptr);
}

std::string Bare(std::string const& release) {
    static constexpr char kPrefix[] = "ME-Coop ";
    return release.rfind(kPrefix, 0) == 0 ? release.substr(sizeof kPrefix - 1) : release;
}

std::string UnknownRelease(net::RefusedJoin const& r) {
    return Tx(r.theirsOlder ? Id::AnOlderRelease : Id::AnotherRelease);
}

std::string NoPath() {
    return Tx(Id::HintNoPath);
}
std::string NoAnswer(std::string const& name) {
    return Tx(Id::HintNoAnswer, {name});
}
std::string Listed(std::vector<std::string> const& names) {
    std::string out;
    for (size_t i = 0; i < names.size(); ++i) out = i == 0 ? names[i] : i + 1 == names.size() ? Tx(Id::ListAnd, {out, names[i]}) : out + ", " + names[i];
    return out;
}
std::string CodeLinkText(reach::CodeView const& c, std::string const& idle) {
    using L = reach::CodeView::Link;
    return c.link == L::Connecting ? Tx(Id::CardConnecting) + kEllipsis
           : c.link == L::Trying   ? Tx(Id::CardTryingAnotherWay) + kEllipsis
           : c.link == L::Failed   ? Tx(Id::CardNoDirectConnection)
                                   : idle;
}
RowStyle CodeLinkStyle(reach::CodeView const& c) {
    using L = reach::CodeView::Link;
    return c.link == L::Connecting || c.link == L::Trying ? kPending : c.link == L::Failed ? kErrorLine : kDim;
}
void LogCodeCard(char const* card, reach::CodeView const& c) {
    static std::string logged[2];
    std::string& last = logged[card[0] == 'j' ? 1 : 0];
    std::string const key = c.Key() + "/" + g_codeRefusal;
    if (key == last) return;
    last = key;
    Log("menu: the %s card's code rows: own %s, link %s%s%s", card, c.own == reach::CodeView::Own::Ready ? "ready" : c.own == reach::CodeView::Own::Making ? "making" : "none",
        CodeLinkText(c, "idle").c_str(), g_codeRefusal.empty() ? "" : "; refused: ", g_codeRefusal.c_str());
}

void ShowHostLobby(Movie const& overlay, net::LobbyInfo const& lobby, int selected, bool typing = false) {
    std::string address = LocalAddress();
    std::string port = std::to_string(lobby.port);
    int const players = lobby.players, admitted = lobby.admitted;
    HostEntries const entries = HostEntriesOf(InviteShown(lobby));
    OverlayCard(overlay, Tx(players >= admitted ? Id::CardLobbyFull : Id::CardLobbyOpen), PlayerCount(1 + players, admitted));
    OverlayRow(overlay, Tx(Id::RowLanAddress), (address.empty() ? std::string("?") : address) + " : " + port, kAddress);
    reach::CodeView const code = reach::Codes();
    bool const refused = !g_codeRefusal.empty();
    if (!lobby.partner) {
        OverlayRow(overlay, Tx(Id::RowYourCode), code.own == reach::CodeView::Own::Ready ? Tx(Id::CodeReadySend) : Tx(Id::CodeMaking) + kEllipsis,
                   code.own == reach::CodeView::Own::Ready ? kPlain : kPending);
        OverlayRow(overlay, Tx(Id::RowTheirReply), refused ? Tx(Id::CodeNotTaken) : CodeLinkText(code, Tx(Id::CodePasteReplyHere)),
                   refused ? kFieldError : code.link == reach::CodeView::Link::Idle ? kPlain : CodeLinkStyle(code));
    } else {
        OverlayRow(overlay, Tx(Id::RowYourCode), Tx(Id::CodeDone), kDim);
        OverlayRow(overlay, Tx(Id::RowTheirReply), Tx(Id::CodeDone), kDim);
    }
    LogCodeCard("host", code);
    OverlayRow(overlay, Tx(Id::RowHostShepard), OwnRow());
    using K = net::RefusedJoin::Kind;
    net::RefusedJoin const& r = lobby.refused;
    if (!lobby.partner && r.kind != K::None && !typing) {
        std::string row, hint;
        if (r.kind == K::Release)
            row = Tx(Id::CouldntJoin) + kDot + Tx(Id::RowDifferentRelease),
            hint = Tx(Id::HintPartnerTriedRelease, {r.theirs.empty() ? UnknownRelease(r) : r.theirs, Bare(r.ours)}) + " " +
                   Tx(r.order < 0 ? Id::HintPartnerNeedsCurrent : r.order > 0 ? Id::HintUpdateToCurrent : Id::HintBothSameRelease) + " " +
                   Tx(Id::HintLobbyStaysOpen);
        else if (r.kind == K::GameVersion)
            row = Tx(Id::CouldntJoin) + kDot + Tx(Id::RowDifferentGameVersion),
            hint = Tx(Id::HintPartnerTriedGameVersion, {r.theirs, r.ours}) + " " + Tx(Id::HintLobbyStaysOpen);
        else
            row = Tx(Id::CouldntJoin) + kDot + Tx(Id::RowUnsupportedBuild),
            hint = Tx(Id::HintPartnerBuildUnsupported, {r.theirs}) + " " + Tx(Id::HintLobbyStaysOpen);
        OverlayRow(overlay, PlayerLabel(1, admitted), row, kWarn);
        OverlayHint(overlay, hint);
        Log("menu: card \"Lobby open\": the partner's row \"%s\": %s", row.c_str(), hint.c_str());
        return overlay.Invoke("show", nullptr), void();
    }
    size_t waiting = 0;
    for (int slot = 1; slot <= admitted; ++slot) {
        auto in = std::find_if(lobby.others.begin(), lobby.others.end(), [slot](net::LobbyInfo::Player const& p) { return p.slot == slot; });
        if (in != lobby.others.end()) OverlayRow(overlay, PlayerLabel(slot, admitted), Named(in->name, Connected(in->pingMs)));
        else OverlayRow(overlay, PlayerLabel(slot, admitted),
                        (waiting < code.waiting.size() ? Tx(Id::WaitingFor, {code.waiting[waiting]}) : Tx(Id::WaitingForPlayer)) + kEllipsis, kPending),
            ++waiting;
    }
    OverlayHint(overlay, typing                   ? Tx(Id::HintTypeName)
                         : selected == entries.name ? (!names::OwnChangeable() ? Tx(Id::NameFixed)
                                                    : NameHint(Id::RoleHost) + " " + Tx(Id::NameChangeUntilCareer))
                         : !lobby.partner && refused ? g_codeRefusal
                         : !lobby.partner && code.link == reach::CodeView::Link::Failed ? NoPath()
                         : !lobby.partner && !code.waiting.empty() && !code.pasted
                             ? Tx(Id::HintRememberedCanJoin, {Listed(code.waiting)}) + " " + Tx(Id::HintAnyoneElseCopyCode)
                         : !lobby.partner ? Tx(Id::HintHostLobbyCodes)
                         : selected == kNewCareer ? Tx(Id::HintNewCareer)
                         : selected == kLoadCareer ? Tx(Id::HintLoadCareer)
                         : entries.invite >= 0 && selected == entries.invite ? Tx(Id::HintInvite)
                                                   : Tx(Id::HintCloseLobby));
    overlay.Invoke("show", nullptr);
}

void ShowInvite(Movie const& overlay, net::LobbyInfo const& lobby, int selected) {
    reach::CodeView const code = reach::Codes();
    bool const refused = !g_codeRefusal.empty();
    OverlayCard(overlay, Tx(Id::CardInvite), PlayerCount(1 + lobby.players, lobby.admitted));
    OverlayRow(overlay, Tx(Id::RowYourCode), code.own == reach::CodeView::Own::Ready ? Tx(Id::CodeReadySend) : Tx(Id::CodeMaking) + kEllipsis,
               code.own == reach::CodeView::Own::Ready ? kPlain : kPending);
    OverlayRow(overlay, Tx(Id::RowTheirReply), refused ? Tx(Id::CodeNotTaken) : CodeLinkText(code, Tx(Id::CodePasteReplyHere)),
               refused ? kFieldError : code.link == reach::CodeView::Link::Idle ? kPlain : CodeLinkStyle(code));
    LogCodeCard("invite", code);
    OverlayHint(overlay, refused                                         ? g_codeRefusal
                         : code.link == reach::CodeView::Link::Failed    ? NoPath()
                         : selected == kCopyCode || selected == kPasteReply || code.waiting.empty()
                             ? Tx(Id::HintInviteCodes)
                             : Tx(Id::HintRememberedCanJoin, {Listed(code.waiting)}));
    overlay.Invoke("show", nullptr);
}

void ShowJoinNet(Movie const& overlay, int selected) {
    StartErrorWords const w = WordsOf(g_joinError, false);
    bool const failed = g_joinError != net::StartError::None;
    OverlayCard(overlay, Tx(Id::CardJoinInternet));
    reach::CodeView const code = reach::Codes();
    bool const refused = !g_codeRefusal.empty();
    OverlayRow(overlay, Tx(Id::RowHostsCode),
               refused           ? Tx(Id::CodeNotTaken)
               : code.remembered ? Tx(Id::CodeNoneNeededRejoining, {code.friendName})
               : code.pasted     ? Tx(Id::CodePasted)
                                 : Tx(Id::CodePasteHostHere),
               refused ? kFieldError : kPlain);
    OverlayRow(overlay, Tx(Id::RowYourReply),
               code.own == reach::CodeView::Own::Ready    ? Tx(Id::CodeSendBack)
               : code.own == reach::CodeView::Own::Making ? Tx(Id::CodeMakingIt) + kEllipsis
                                                          : std::string(kNone),
               code.own == reach::CodeView::Own::Ready ? kPlain : code.own == reach::CodeView::Own::Making ? kPending : kDim);
    OverlayRow(overlay, Tx(Id::RowStatus), CodeLinkText(code, kNone), CodeLinkStyle(code));
    LogCodeCard("join", code);
    if (failed) OverlayRow(overlay, "", w.line, kErrorLine);
    OverlayHint(overlay, failed    ? w.line + ". " + w.hint
                         : refused ? g_codeRefusal
                         : code.link == reach::CodeView::Link::Failed && code.remembered ? NoAnswer(code.friendName)
                         : code.link == reach::CodeView::Link::Failed ? NoPath()
                         : code.remembered ? Tx(Id::HintLookingFor, {code.friendName})
                         : code.own == reach::CodeView::Own::Ready ? Tx(Id::HintSendReply)
                         : selected == kNetCopy ? Tx(Id::HintReplyAfterPaste)
                             : Tx(Id::HintJoinNetSteps));
    if (failed) Log("menu: card \"Join over the internet\": %s", w.line.c_str());
    overlay.Invoke("show", nullptr);
}

void ShowJoinLan(Movie const& overlay, bool typing, int selected = -1) {
    bool const failed = g_joinError != net::StartError::None && !typing;
    bool const unknown = failed && g_joinError == net::StartError::BadAddress;
    StartErrorWords const w = WordsOf(g_joinError, false);
    OverlayCard(overlay, Tx(Id::CardJoinLan));
    OverlayRow(overlay, Tx(Id::RowHostAddress), g_address.empty() ? Tx(Id::NotSet) : g_address,
               unknown ? kFieldError : g_address.empty() ? kDim : kAddress);
    std::string typedHost;
    uint16_t typedPort = 0;
    SplitAddress(g_address, &typedHost, &typedPort);
    OverlayRow(overlay, Tx(Id::RowPort), std::to_string(typedPort) + " (UDP)");
    if (failed) OverlayRow(overlay, "", w.line, kErrorLine);
    OverlayHint(overlay, typing   ? Tx(Id::HintTypeAddress, {std::to_string(mecoop::proto::kDefaultPort)})
                         : failed ? w.line + ". " + w.hint
                         : selected == kLanConnect ? Tx(Id::HintLanConnect)
                             : Tx(Id::HintJoinLan));
    if (failed) Log("menu: card \"Join on your network\": %s", w.line.c_str());
    overlay.Invoke("show", nullptr);
}

void ShowRefused(Movie const& overlay, net::LobbyInfo const& lobby, std::string const& host) {
    using K = net::RefusedJoin::Kind;
    net::RefusedJoin const& r = lobby.refused;
    std::string title, hint;
    if (r.kind == K::GameVersion) {
        title = Tx(Id::CardWrongGameVersion);
        OverlayCard(overlay, title, "", false, true);
        OverlayRow(overlay, Tx(Id::RowHost), host, kAddress);
        OverlayRow(overlay, Tx(Id::RowHostRuns), Tx(Id::GameVersionN, {r.theirs}));
        OverlayRow(overlay, Tx(Id::RowYouRun), Tx(Id::GameVersionN, {r.ours}), kWarnValue);
        hint = Tx(Id::HintSameGameVersion);
    } else if (r.kind == K::UnsupportedBuild) {
        title = Tx(Id::CardBuildUnsupported);
        OverlayCard(overlay, title, "", false, true);
        OverlayRow(overlay, Tx(Id::RowHost), host, kAddress);
        OverlayRow(overlay, Tx(Id::RowYourGame), Tx(Id::VersionN, {r.ours}), kWarnValue);
        hint = Tx(Id::HintBuildUnsupported);
    } else if (r.kind == K::SessionFull) {
        title = Tx(Id::CardHostInSession);
        OverlayCard(overlay, title, "", false, true);
        OverlayRow(overlay, Tx(Id::RowHost), host, kAddress);
        hint = Tx(Id::HintHostInSession);
    } else {
        title = Tx(Id::CardWrongRelease);
        OverlayCard(overlay, title, "", false, true);
        OverlayRow(overlay, Tx(Id::RowHost), host, kAddress);
        std::string const theirs = r.theirs.empty() ? UnknownRelease(r) : r.theirs;
        OverlayRow(overlay, Tx(Id::RowHostRuns), r.theirs.empty() ? Tx(r.theirsOlder ? Id::AnOlderReleaseRow : Id::AnotherReleaseRow) : theirs);
        OverlayRow(overlay, Tx(Id::RowYouRun), r.ours, kWarnValue);
        hint = Tx(Id::HintBothSameRelease) + " " +
               (r.order < 0              ? Tx(Id::HintHostNeedsUpdate)
                : r.theirVersion.empty() ? Tx(Id::HintGetHostsRelease)
                                         : Tx(Id::HintGetRelease, {r.theirVersion}));
    }
    OverlayHint(overlay, hint);
    Log("menu: card \"%s\": host runs \"%s\", we run \"%s\"", title.c_str(), r.theirs.c_str(), r.ours.c_str());
    overlay.Invoke("show", nullptr);
}

void ShowPartnerLobby(Movie const& overlay, net::LobbyInfo const& lobby, int waitedS, int selected, bool typing = false) {
    using Link = net::LobbyInfo::Link;
    Link link = lobby.joining ? lobby.link : Link::Lost;
    bool in = link == Link::Accepted;
    std::string host = g_byCode ? Tx(Id::JoinedWithCode) : (lobby.address.empty() ? g_address : lobby.address) + " : " + std::to_string(lobby.port);
    if (link == Link::Refused) return ShowRefused(overlay, lobby, host);
    bool const fixed = !names::OwnChangeable();
    std::string const nameHint = typing  ? Tx(Id::HintTypeName)
                                 : fixed ? Tx(Id::NameFixed)
                                         : NameHint(net::OwnSlot() == 2 ? Id::RolePlayer3 : Id::RolePartner) + " " + Tx(Id::NameChangeUntilJoinLoad);
    if (link == Link::Connecting || link == Link::Connected) {
        OverlayCard(overlay, Tx(Id::CardConnecting) + kEllipsis, "", true);
        OverlayRow(overlay, Tx(Id::RowHost), host, kAddress);
        OverlayRow(overlay, Tx(Id::RowHostShepard), kNone, kDim);
        OverlayRow(overlay, Tx(Id::RowYouSquadmate), OwnRow());
        OverlayRow(overlay, Tx(Id::RowStatus), Tx(Id::WaitingForAnswer) + kDot + Tx(Id::SecondsShort, {std::to_string(waitedS)}), kPending);
        OverlayRow(overlay, Tx(Id::RowCareer), kNone, kDim);
        OverlayHint(overlay, typing || selected == kPartnerName ? nameHint : Tx(Id::HintReachingHost));
        return overlay.Invoke("show", nullptr), void();
    }
    OverlayCard(overlay, Tx(in                       ? Id::CardConnected
                            : link == Link::NoAnswer ? Id::CardCouldNotConnect
                                                     : Id::CardConnectionLost),
                in ? PlayerCount(2 + static_cast<int>(lobby.others.size()), lobby.admitted) : "");
    OverlayRow(overlay, Tx(Id::RowHost), host, kAddress);
    OverlayRow(overlay, Tx(Id::RowHostShepard), in ? Named(names::PartnerName(), Connected(lobby.pingMs)) : std::string(kNone), in ? kPlain : kDim);
    OverlayRow(overlay, Tx(Id::RowYouSquadmate), OwnRow());
    for (net::LobbyInfo::Player const& p : lobby.others)
        if (in) OverlayRow(overlay, PlayerLabel(p.slot, lobby.admitted), Named(p.name, Tx(Id::CardConnected)));
    if (in && lobby.waitingForSave) OverlayRow(overlay, Tx(Id::RowCareer), Tx(Id::CareerHostsSave) + kEllipsis, kPending);
    else if (in) OverlayRow(overlay, Tx(Id::RowCareer), Tx(Id::CareerHostChoosing) + kEllipsis, kPending);
    else OverlayRow(overlay, Tx(Id::RowCareer), kNone, kDim);
    OverlayHint(overlay, in && (typing || selected == kPartnerName) ? nameHint
                         : in && lobby.waitingForSave
                             ? Tx(Id::HintInHostPlaying)
                         : in ? Tx(Id::HintInHostChoosing)
                         : link == Link::NoAnswer && g_byCode ? Tx(Id::HintNoAnswerCode)
                         : link == Link::NoAnswer ? Tx(Id::HintNoAnswerAddress, {g_address})
                                                  : Tx(Id::HintConnectionLost));
    overlay.Invoke("show", nullptr);
}

std::string PastedText();

void PasteIntoField(Movie const& overlay) {
    std::string text = PastedText();
    if (size_t const end = text.find_first_of("\r\n"); end != std::string::npos) text.resize(end);
    size_t const a = text.find_first_not_of(" \t"), b = text.find_last_not_of(" \t");
    text = a == std::string::npos ? "" : text.substr(a, b - a + 1);
    Value arg(text.c_str());
    overlay.Invoke("editInsert", nullptr, &arg, 1);
    Log("menu: pasted into the text field (%zu characters)", text.size());
}

void EditTick(Movie const& menu, Movie const& overlay) {
    std::string state = overlay.Text("editState");
    if (state == "editing" && overlay.Bool("editPaste")) overlay.Set("editPaste", Value(false)), PasteIntoField(overlay);
    if (state == "editing") return;
    g_editing = false;
    flash::SetPanelInput(g_overlay, false);
    bool const name = std::exchange(g_editingName, false);
    if (state == "done" && name) {
        if (names::OwnChangeable()) names::SetOwn(FromUtf8(overlay.Text("editText")));
        else Log("menu: our name not changed: our load into the session began while we typed");
    } else if (state == "done") {
        std::string text = overlay.Text("editText");
        size_t a = text.find_first_not_of(" \t"), b = text.find_last_not_of(" \t");
        g_address = a == std::string::npos ? "" : text.substr(a, b - a + 1);
        g_joinError = net::StartError::None;
        Log("menu: host address set");
    }
    g_overlayShown.clear();
    if (menu.Text("mecoop_screen") == kJoinLan) ApplyJoinLan(menu);
}

constexpr double kGameLogoLeft = 109, kGameLogoRight = 555, kGameLogoBottom = 175;

void ShowNotice(Movie const& overlay) {
    std::string const brandTitle = Tx(Id::BrandTitle), brandLine = Tx(Id::BrandLine), brandBy = Tx(Id::ByMellowFellows) + "  \xc2\xb7  mellow-fellows.eu",
                      brandDisclaimer = Tx(Id::BrandDisclaimer);
    Value args[8];
    args[0] = Value(kGameLogoLeft), args[1] = Value(kGameLogoBottom + 25), args[2] = Value(kGameLogoRight - kGameLogoLeft);
    args[3] = Value(brandTitle.c_str());
    args[4] = Value(kModVersion);
    args[5] = Value(brandLine.c_str());
    args[6] = Value(brandBy.c_str());
    args[7] = Value(brandDisclaimer.c_str());
    overlay.Invoke("brand", nullptr, args, 8);
}

void ShowLockbar(Movie const& overlay) {
    Value args[3];
    std::string const title = Tx(Id::LockbarTitle), line = Tx(Id::LockbarGaveUp), chip = Tx(Id::LockbarChip);
    args[0] = Value(title.c_str());
    args[1] = Value(line.c_str());
    args[2] = Value(chip.c_str());
    overlay.Invoke("lockbar", nullptr, args, 3);
}

void ShowChoosing(Movie const& overlay, std::string const& line) {
    Value text(line.c_str());
    overlay.Invoke("choosing", nullptr, &text, 1);
}

void ShowChip(Movie const& overlay, int pingMs) {
    std::string text = pingMs < 0 ? Tx(Id::ChipCreatingTogether) : Tx(Id::ChipCreatingTogether) + kDot + Tx(Id::PingMs, {std::to_string(pingMs)});
    Value arg(text.c_str());
    overlay.Invoke("chip", nullptr, &arg, 1);
}

void CheckBuilds(Movie const& overlay) {
    for (size_t i = 0; i < std::size(kOverlayElements); ++i) {
        double const made = overlay.Number((std::string("overlayBuilds.") + kOverlayElements[i]).c_str(), 0);
        if (made == g_overlayBuilds[i]) continue;
        g_overlayBuilds[i] = made;
        if (made > 1) Log("menu: WARNING the overlay movie made its %s clips again (%.0f times in this panel): they should be made once", kOverlayElements[i], made);
        else if (made == 1) Log("menu: the overlay movie made its %s clips (once per panel)", kOverlayElements[i]);
    }
    if (double const dropped = overlay.Number("cardDropped", 0); dropped != g_cardDropped) {
        g_cardDropped = dropped;
        if (dropped > 0) Log("menu: WARNING the overlay's card had %.0f rows more than its movie's slots: not shown", dropped);
    }
}

void OverlayTick(Movie const& menu) {
    std::string screen = menu && menu.Bool("bInExtras") ? menu.Text("mecoop_screen") : std::string();
    bool notice = menu && !menu.Bool("bInExtras") && menu.Bool("mecoop_ready") && flash::FocusPanel() == flash::FindPanel(kPanel);
    bool following = mirror::Following(), leading = mirror::Leading();
    std::string const agreeLine = ToUtf8(agree::StateLine());
    bool choosing = !agreeLine.empty();
    bool wanted = !::notice::UiHidden() && (notice || following || leading || choosing || screen == kHub || screen == kHostLobby || screen == kInvite ||
                                          screen == kJoinNet || screen == kJoinLan || screen == kPartnerLobby);
    if (g_overlay && g_overlay != flash::FindPanel(kOverlayTag)) g_overlay = nullptr, g_editing = false;
    if (!wanted) {
        if (g_overlay && !g_overlayHidden) {
            if (Movie overlay = Movie::Of(g_overlay); overlay && overlay.Defined("clear")) overlay.Invoke("clear", nullptr);
            if (g_editing) flash::SetPanelInput(g_overlay, false);
            g_overlayHidden = true;
            Log("menu: overlay hidden (its panel kept)");
        }
        if (g_overlay) g_overlay->IsVisible = 0;
        g_overlayKind.clear(), g_overlayShown.clear();
        g_editing = false;
        return;
    }
    if (!g_overlay) {
        g_overlay = flash::FindPanel(kOverlayTag);
        if (!g_overlay) {
            if (!flash::RegisterPanel(kOverlayTag, "Overlay", ui::kOverlay, ui::kOverlaySize, kOverlayZ))
                return Log("menu: WARNING the overlay's panel type couldn't be registered");
            g_overlay = flash::OpenPanel(kOverlayTag);
            if (!g_overlay) return Log("menu: WARNING the overlay panel didn't open");
            ++g_overlayOpens;
            for (double& b : g_overlayBuilds) b = 0;
            Log("menu: overlay opened");
            g_overlayHidden = false;
        } else {
            Log("menu: overlay panel found open: taken");
            g_overlayHidden = true;
            if (Movie const kept = Movie::Of(g_overlay))
                for (size_t i = 0; i < std::size(kOverlayElements); ++i)
                    g_overlayBuilds[i] = kept.Number((std::string("overlayBuilds.") + kOverlayElements[i]).c_str(), 0);
        }
        g_overlayKind.clear(), g_overlayShown.clear();
    }
    if (g_overlayHidden) {
        g_overlay->IsVisible = 1;
        g_overlayHidden = false;
        Log("menu: overlay shown (its panel kept)");
    }
    Movie overlay = Movie::Of(g_overlay);
    if (!overlay || !overlay.Defined("show")) return;
    char const* kind = notice ? "notice" : following ? (mirror::GaveUp() ? "follow-wait" : "follow") : leading ? "lead" : choosing ? "choosing"
                                                                                                                       : "screens";
    if (g_overlayKind != kind) overlay.Invoke("clear", nullptr), g_overlayKind = kind, g_overlayShown.clear();
    net::LobbyInfo lobby = net::Lobby();
    int pingStep = lobby.pingMs < 0 ? -1 : lobby.pingMs / 10;
    if (choosing && !notice && !following && !leading) {
        if (g_overlayShown != agreeLine) ShowChoosing(overlay, agreeLine), g_overlayShown = agreeLine;
        return;
    }
    if (notice || (following && mirror::GaveUp())) {
        if (!g_overlayShown.empty()) return;
        if (notice) ShowNotice(overlay);
        else ShowLockbar(overlay);
        g_overlayShown = kind;
        return;
    }
    if (leading || following) {
        if (std::string state = std::to_string(pingStep); state != g_overlayShown) ShowChip(overlay, lobby.pingMs), g_overlayShown = state;
        return;
    }
    if (g_editing) return EditTick(menu, overlay);
    bool failed = JoinFailed(lobby);
    int selected = static_cast<int>(menu.Number("nSelectedEntry", -1));
    int waitedS = static_cast<int>((GetTickCount64() - g_connectSinceMs) / 1000);
    bool const waiting = screen == kPartnerLobby && (lobby.link == net::LobbyInfo::Link::Connecting || lobby.link == net::LobbyInfo::Link::Connected);
    std::string state = screen + "/" + std::to_string(lobby.partner) + "/" + std::to_string(lobby.players) + "/" + std::to_string(pingStep) + "/" +
                        std::to_string(static_cast<int>(lobby.link)) + "/" + g_address + "/" + std::to_string(static_cast<int>(g_joinError)) + "/" +
                        std::to_string(static_cast<int>(g_hostError)) + "/" + std::to_string(static_cast<int>(lobby.refused.kind)) + "/" +
                        lobby.refused.theirs + "/" + lobby.refused.ours + "/" + lobby.refused.theirVersion + "/" + std::to_string(lobby.refused.order) + "/" +
                        (lobby.refused.theirsOlder ? "o" : "") + "/" + (waiting ? std::to_string(waitedS) : "") + "/" +
                        ToUtf8(names::Own()) + "/" + ToUtf8(names::PartnerName()) + "/" + OthersKey(lobby) + "/" + reach::Current().Key() + "/" + reach::Codes().Key() + "/" + g_codeRefusal + "/" +
                        std::to_string(selected) + "/" + (names::OwnChangeable() ? "c" : "f");
    if (state == g_overlayShown) return;
    double left, top, right, bottom;
    if (!FreeArea(menu, &left, &top, &right, &bottom)) return;
    Value area[4];
    area[0] = Value(left), area[1] = Value(top), area[2] = Value(right), area[3] = Value(bottom);
    overlay.Invoke("area", nullptr, area, 4);
    SetFooter(overlay);
    std::string const ownName = ToUtf8(names::Own()), partnerName = lobby.partner ? ToUtf8(names::PartnerName()) : std::string();
    if (std::string const shown = ownName + "\n" + partnerName; screen != kHub && shown != g_namesLogged)
        g_namesLogged = shown, Log("menu: the card's names: ours \"%s\", the partner's \"%s\"", ownName.c_str(), partnerName.c_str());
    bool const fixed = !names::OwnChangeable();
    if (screen == kHub) {
        ShowHub(overlay, selected, static_cast<int>(menu.Number("mecoop_hubRejoin", -1)), static_cast<int>(menu.Number("mecoop_hubForget", -1)));
    } else if (screen == kHostLobby) {
        ShowHostLobby(overlay, lobby, selected);
        HostEntries const e = HostEntriesOf(menu.Bool("mecoop_invite"));
        if (menu.Bool("mecoop_invite") != InviteShown(lobby)) EnterScreen(menu, kHostLobby);
        else if (menu.Bool("mecoop_partner") != lobby.partner) ApplyHostLobby(menu, lobby);
        else if (bool const ready = reach::Codes().own == reach::CodeView::Own::Ready; !lobby.partner && menu.Bool("mecoop_codeReady") != ready)
            ExtrasEntry(menu, kCopyCode, Tx(Id::MenuCopyCode), kUnusedCommand, !ready), menu.Set("mecoop_codeReady", Value(ready));
        if (menu.Bool("mecoop_nameFixed") != fixed) ExtrasEntry(menu, e.name, Tx(Id::MenuYourName), kUnusedCommand, fixed), menu.Set("mecoop_nameFixed", Value(fixed));
    } else if (screen == kInvite) {
        if (!InviteShown(lobby)) {
            Log("menu: Invite Player: %s: back to the lobby", lobby.players >= lobby.admitted ? "the lobby is full" : "no player in");
            g_codeRefusal.clear();
            EnterScreen(menu, kHostLobby);
        } else {
            ShowInvite(overlay, lobby, selected);
            if (bool const ready = reach::Codes().own == reach::CodeView::Own::Ready; menu.Bool("mecoop_codeReady") != ready)
                ExtrasEntry(menu, kCopyCode, Tx(Id::MenuCopyCode), kUnusedCommand, !ready), menu.Set("mecoop_codeReady", Value(ready));
        }
    } else if (screen == kJoinNet) {
        ShowJoinNet(overlay, selected);
        if (bool const ready = reach::Codes().own == reach::CodeView::Own::Ready; menu.Bool("mecoop_codeReady") != ready)
            ExtrasEntry(menu, kNetCopy, Tx(Id::MenuCopyReply), kUnusedCommand, !ready), menu.Set("mecoop_codeReady", Value(ready));
    } else if (screen == kJoinLan) {
        ShowJoinLan(overlay, false, selected);
    } else {
        ShowPartnerLobby(overlay, lobby, waitedS, selected);
        if (menu.Bool("mecoop_failed") != failed) EnterScreen(menu, kPartnerLobby);
        else if (!failed && menu.Text("extraMC.Text02.textBoxMC.textBox.text") != PartnerEntry(lobby))
            ExtrasEntry(menu, kPartnerLeave, PartnerEntry(lobby), kUnusedCommand);
        if (!failed && menu.Bool("mecoop_nameFixed") != fixed)
            ExtrasEntry(menu, kPartnerName, Tx(Id::MenuYourName), kUnusedCommand, fixed), menu.Set("mecoop_nameFixed", Value(fixed));
    }
    g_overlayShown = state;
}

void Connect(Movie const& movie, std::string const& address) {
    reach::JoinCancel();
    g_byCode = false;
    g_address = address;
    g_joinError = net::StartError::None;
    g_connectSinceMs = GetTickCount64();
    Log("menu: connecting to the host");
    std::string host;
    uint16_t port = 0;
    SplitAddress(address, &host, &port);
    if (!net::StartJoin(host, 1, net::RememberedCompanion(), proto::JoinStart::HostSave, port)) {
        g_joinError = net::LastStartError();
        return EnterScreen(movie, kJoinLan);
    }
    notice::DropEnded("the partner's lobby opened");
    EnterScreen(movie, kPartnerLobby);
}

void ConnectByCode(Movie const& movie, ENetHost* via, std::string const& address, uint16_t port) {
    g_byCode = true;
    g_joinError = net::StartError::None;
    g_connectSinceMs = GetTickCount64();
    Log("menu: connecting to the host through the codes");
    if (!net::StartJoin(address, 1, net::RememberedCompanion(), proto::JoinStart::HostSave, port, via)) {
        g_joinError = net::LastStartError();
        if (movie) EnterScreen(movie, kJoinNet);
        return;
    }
    notice::DropEnded("the partner's lobby opened");
    if (movie) EnterScreen(movie, kPartnerLobby);
}

HWND OurWindow() {
    if (HWND w = GetActiveWindow()) return w;
    struct Find {
        DWORD pid;
        HWND found;
    } find{GetCurrentProcessId(), nullptr};
    EnumWindows(
        [](HWND w, LPARAM p) -> BOOL {
            auto* f = reinterpret_cast<Find*>(p);
            DWORD pid = 0;
            GetWindowThreadProcessId(w, &pid);
            if (pid != f->pid || !IsWindowVisible(w)) return TRUE;
            f->found = w;
            return FALSE;
        },
        reinterpret_cast<LPARAM>(&find));
    return find.found;
}

bool CopyText(std::string const& text) {
    std::wstring const wide = FromUtf8(text);
    if (!OpenClipboard(OurWindow())) return Log("menu: WARNING the clipboard couldn't be opened (%lu)", GetLastError()), false;
    EmptyClipboard();
    HGLOBAL h = GlobalAlloc(GMEM_MOVEABLE, (wide.size() + 1) * sizeof(wchar_t));
    bool ok = false;
    if (h) {
        memcpy(GlobalLock(h), wide.c_str(), (wide.size() + 1) * sizeof(wchar_t));
        GlobalUnlock(h);
        ok = SetClipboardData(CF_UNICODETEXT, h) != nullptr;
        if (!ok) GlobalFree(h);
    }
    CloseClipboard();
    if (!ok) Log("menu: WARNING the code couldn't be put on the clipboard (%lu)", GetLastError());
    return ok;
}

std::string PastedText() {
    std::string text;
    if (!OpenClipboard(OurWindow())) return Log("menu: WARNING the clipboard couldn't be opened (%lu)", GetLastError()), text;
    if (HANDLE h = GetClipboardData(CF_UNICODETEXT)) {
        if (auto const* w = static_cast<wchar_t const*>(GlobalLock(h))) {
            std::wstring const wide(w, wcsnlen(w, 4096));
            GlobalUnlock(h);
            text = ToUtf8(wide);
        }
    }
    CloseClipboard();
    return text;
}

void TakeCode(std::string const& text) {
    bool const host = net::Lobby().hosting;
    g_codeRefusal = host ? reach::PasteReply(text) : reach::PasteHostCode(text);
    Log("menu: a code pasted (%zu characters) on the %s card: %s", text.size(), host ? "host" : "join", g_codeRefusal.empty() ? "taken" : "refused");
    g_overlayShown.clear();
}

void CopyCode() {
    reach::CodeView const c = reach::Codes();
    if (c.own != reach::CodeView::Own::Ready) return Log("menu: no code to copy yet");
    if (CopyText(c.code)) Log("menu: our %s copied to the clipboard", net::Lobby().hosting ? "code" : "reply code");
}

constexpr int kBoxYesText = 153362, kBoxNoText = 153363;
struct InvitePage {
    ObjRef<UBioSFHandler_MessageBox> handler;
    std::string shown;
    unsigned lines = 0;
} g_invite;
flash::Function* g_inviteHide = nullptr;

UBioSFPanel* InvitePanel() {
    UBioSFHandler_MessageBox* h = g_invite.handler.Held();
    UBioSFPanel* p = h ? h->oPanel : nullptr;
    return p && flash::IsOpen(p) && !p->bToBeRemoved && msgbox::HandlerOf(p) == h ? p : nullptr;
}

std::string InviteText() {
    reach::CodeView const code = reach::Codes();
    bool const refused = !g_codeRefusal.empty();
    std::string const copy = code.own == reach::CodeView::Own::Ready ? Tx(Id::InviteStepCopy) : Tx(Id::CodeMaking) + kEllipsis;
    std::string const paste = refused ? Tx(Id::CodeNotTaken) : CodeLinkText(code, Tx(Id::InviteStepPaste));
    std::string const out = Tx(Id::InviteStep, {"1", copy}) + "\n" + Tx(Id::InviteStep, {"2", paste}) + "\n";
    if (refused) return out + g_codeRefusal;
    if (code.link == reach::CodeView::Link::Failed) return out + NoPath();
    return out + Tx(Id::HintInviteInPlay);
}

constexpr double kInvitePlateKeep = 30;
void InviteLook(Movie const& movie) {
    if (movie.Bool("_root.windowMC.boxMC.Internal.mecoop_inviteLook")) return;
    Value depth(-16380.0), layer;
    bool dark = movie.Invoke("_root.windowMC.boxMC.Internal.getInstanceAtDepth", &layer, &depth, 1) && !layer.IsUndefined();
    Value color, transform;
    if (dark) movie.CreateObject(&color, "Color", &layer, 1), movie.CreateObject(&transform, "Object", nullptr, 0);
    dark = dark && !color.IsUndefined() && !transform.IsUndefined() && movie.Set("_root.mecoop_plateColor", color) &&
           movie.Set("_root.mecoop_plateTransform", transform);
    if (dark) {
        for (char const* c : {"ra", "ga", "ba"}) movie.Set((std::string("_root.mecoop_plateTransform.") + c).c_str(), Value(kInvitePlateKeep));
        for (char const* c : {"rb", "gb", "bb", "ab"}) movie.Set((std::string("_root.mecoop_plateTransform.") + c).c_str(), Value(0.0));
        movie.Set("_root.mecoop_plateTransform.aa", Value(100.0));
        Value arg;
        dark = movie.Get("_root.mecoop_plateTransform", &arg) && movie.Invoke("_root.mecoop_plateColor.setTransform", nullptr, &arg, 1);
    }
    movie.Set("_root.mecoop_plateColor", Value()), movie.Set("_root.mecoop_plateTransform", Value());
    double const b = movie.Number("_root.windowMC.boxMC.Internal.BBtn._y", 0), y = movie.Number("_root.windowMC.boxMC.Internal.YBtn._y", 0);
    movie.Set("_root.windowMC.boxMC.Internal.BBtn._y", Value(y));
    movie.Set("_root.windowMC.boxMC.Internal.YBtn._y", Value(b));
    movie.Set("_root.windowMC.boxMC.Internal.mecoop_inviteLook", Value(true));
    if (!dark) Log("menu: WARNING Invite Player's box plate couldn't be darkened (its multiply layer or the colour transform)");
    Log("menu: Invite Player's box look: its plate darker, Paste Reply Code above Back (B's place %.1f, Y's %.1f)", b, y);
}

void InviteHide(Movie const& movie, CallParams const&) {
    movie.Set("_root.mecoop_hideAsked", Value(true));
}

void InviteUnwrap(Movie const& movie) {
    if (movie.Defined("_root.mecoop_HideMessageBox")) movie.Copy("_root.mecoop_HideMessageBox", "_root.HideMessageBox");
}
void InviteClose(Movie const& movie, char const* event) {
    InviteUnwrap(movie);
    movie.Invoke("_root.HideMessageBox", nullptr);
    movie.Set("_root.sPendingEvent", Value(event));
}

}

bool InviteOpen() {
    if (InvitePanel()) return Log("menu: Invite Player: our box is up already"), true;
    UBioSFManager* m = flash::Manager();
    UMassEffectGuiManager* gui = m && m->IsA(UMassEffectGuiManager::StaticClass()) ? static_cast<UMassEffectGuiManager*>(m) : nullptr;
    if (!gui) return Log("menu: WARNING Invite Player: no GUI manager for its box"), false;
    UMassEffectGuiManager_execCreateMessageBox_Parms made{};
    if (!CallFunction(gui, L"CreateMessageBox", &made, true) || !made.ReturnValue)
        return Log("menu: WARNING Invite Player: the GUI manager made no box"), false;
    std::wstring const text = FromUtf8(InviteText());
    UBioSFHandler_MessageBox_execDisplayMessageBoxEx_Parms shown{};
    new (&shown.sGamepadMessage) FString(text.c_str());
    new (&shown.sPCMessage) FString(text.c_str());
    shown.stParams.srAText = kBoxYesText, shown.stParams.srBText = kBoxNoText, shown.stParams.srYText = kBoxYesText;
    bool const ok = CallFunction(made.ReturnValue, L"DisplayMessageBoxEx", &shown, true);
    shown.sGamepadMessage.~FString(), shown.sPCMessage.~FString();
    if (!ok) return Log("menu: WARNING Invite Player: its box didn't show"), false;
    g_invite = {};
    g_invite.handler = made.ReturnValue;
    g_codeRefusal.clear();
    if (!InvitePanel()) return g_invite.handler = nullptr, Log("menu: WARNING Invite Player: its box showed no panel"), false;
    Log("menu: Invite Player: our box over the wheel");
    return true;
}

bool InviteUp() {
    return InvitePanel() != nullptr;
}

namespace {

void InviteTick() {
    UBioSFPanel* panel = InvitePanel();
    if (!panel) {
        if (g_invite.handler.Kept()) Log("menu: Invite Player: our box is gone"), g_invite = {};
        return;
    }
    Movie const movie = Movie::Of(panel);
    if (!movie || movie.Text("_root.sAButtonText").empty()) return;
    if (!movie.Defined("_root.mecoop_HideMessageBox")) {
        if (!g_inviteHide) g_inviteHide = new flash::Function(&InviteHide);
        Value fn;
        movie.Copy("_root.HideMessageBox", "_root.mecoop_HideMessageBox");
        movie.CreateFunction(&fn, g_inviteHide);
        movie.Set("_root.HideMessageBox", fn);
    }
    int free = 0;
    if (bool const hosting = net::Hosting(&free); !hosting || free <= 0) {
        Log("menu: Invite Player: %s: our box closes, back to the wheel", hosting ? "no player slot is free any more" : "we no longer host");
        movie.Set("_root.mecoop_hideAsked", Value(false));
        InviteClose(movie, "\x01\x18\x02");
        g_invite.handler = nullptr;
        return;
    }
    if (movie.Bool("_root.mecoop_hideAsked")) {
        movie.Set("_root.mecoop_hideAsked", Value(false));
        std::string const event = movie.Text("_root.sPendingEvent");
        char const press = event.size() == 3 && event[0] == 1 && event[1] == 24 ? event[2] : 0;
        if (press == 1 || press == 4) {
            movie.Set("_root.sPendingEvent", Value(""));
            Log("menu: Invite Player: %s", press == 1 ? "Copy Code" : "Paste Reply Code");
            if (press == 1) CopyCode();
            else TakeCode(PastedText());
        } else if (press == 2) {
            Log("menu: Invite Player: Back: our box closes, back to the wheel");
            InviteClose(movie, "\x01\x18\x02");
            g_invite.handler = nullptr;
            return;
        } else {
            Log("menu: Invite Player: our box hidden by the game (no press): it closes");
            InviteUnwrap(movie);
            movie.Invoke("_root.HideMessageBox", nullptr);
            g_invite.handler = nullptr;
            return;
        }
    }
    std::string const text = InviteText();
    std::string const a = Tx(Id::MenuCopyCode), b = Tx(Id::MenuBack), y = Tx(Id::MenuPasteReply);
    if (std::string const key = text + "\n" + a + b + y; key != g_invite.shown) {
        g_invite.shown = key;
        movie.Set("_root.sAButtonText", Value(a.c_str()));
        movie.Set("_root.sBButtonText", Value(b.c_str()));
        movie.Set("_root.sYButtonText", Value(y.c_str()));
        movie.Set("_root.sGamepadMessage", Value(text.c_str()));
        movie.Set("_root.sPCMessage", Value(text.c_str()));
        Value pad(movie.Bool("_root.bUsingGamepad"));
        movie.Invoke("_root.RefreshButtonHelp", nullptr, &pad, 1);
        InviteLook(movie);
        if (g_invite.lines++ < 40) Log("menu: Invite Player's box shows: %s", text.c_str());
        double const top = movie.Number("_root.windowMC.boxMC.Internal.Text._y", 0), high = movie.Number("_root.windowMC.boxMC.Internal.Text._height", 0),
                     button = movie.Number("_root.windowMC.boxMC.Internal.ABtn._y", 1e9);
        if (top + high > button)
            Log("menu: WARNING Invite Player's box text runs under its buttons (its bottom at %.1f, the first button's top at %.1f)", top + high, button);
    }
}

}

void CodeCommand(std::string const& arg) {
    if (arg.empty() || arg == "show") {
        reach::CodeView const c = reach::Codes();
        return Log("code: own %s %s", c.own == reach::CodeView::Own::Ready ? "ready" : c.own == reach::CodeView::Own::Making ? "making" : "none",
                   c.code.c_str());
    }
    if (arg == "copy") return CopyCode();
    if (arg.rfind("clip ", 0) == 0) {
        bool const ok = CopyText(arg.substr(5));
        return Log("code: clip: %s (%zu characters)", ok ? "the text is on our clipboard" : "the clipboard refused it", arg.size() - 5);
    }
    if (arg == "paste") return TakeCode(PastedText());
    if (arg.rfind("paste ", 0) == 0) return TakeCode(arg.substr(6));
    if (arg == "test restricted on" || arg == "test restricted off") return reach::TestRestricted(arg.back() == 'n');
    if (arg.rfind("test ", 0) == 0 && (arg.size() > 3 && (arg.compare(arg.size() - 3, 3, " on") == 0 || arg.compare(arg.size() - 4, 4, " off") == 0))) {
        bool const on = arg.compare(arg.size() - 3, 3, " on") == 0;
        return reach::TestKnob(arg.substr(5, arg.size() - 5 - (on ? 3 : 4)), on);
    }
    if (arg == "rejoin") {
        g_codeRefusal = reach::JoinRemembered();
        g_overlayShown.clear();
        return Log("code: rejoin %s", g_codeRefusal.empty() ? "started" : g_codeRefusal.c_str());
    }
    if (arg == "forget") return reach::ForgetPartner();
    if (arg == "fieldpaste") {
        if (!g_editing || !g_overlay) return Log("code: fieldpaste: no text field open");
        return PasteIntoField(Movie::Of(g_overlay));
    }
    if (arg == "remembered") {
        reach::Remembered const r = reach::RememberedPartner();
        std::string const last = LastJoin();
        return Log("code: remembered %s%s%s; the last session's role \"%s\", the hub's Rejoin last session %s", r.any ? (r.host ? "a partner we hosted: " : "a host we joined: ") : "none",
                   r.any ? r.name.c_str() : "", r.thisRun ? " (this run)" : "", last.c_str(), CanRejoin() ? "shown" : "not shown");
    }
    Log("usage: code show | copy | clip <text> | paste [<text>] | rejoin | forget | remembered | fieldpaste | test restricted|publicloop|wrongkey on|off");
}

void FrameStart() {
    if (!g_addedOver)
        g_addedOver = new flash::Function(&AddedEntryOver), g_addedOut = new flash::Function(&AddedEntryOut),
        g_addedRelease = new flash::Function(&AddedEntryRelease), g_addedFollow = new flash::Function(&AddedEntryFollow);
    Movie movie = Movie::Of(flash::FindPanel(kPanel));
    if (movie && !movie.Defined("mecoop_setMainOptions")) Install(movie);
    if (movie && movie.Defined("mecoop_setMainOptions")) Keep(movie);
    Choice choice = g_choice;
    g_choice = Choice::None;
    if (choice == Choice::Host) {
        Log("menu: Host Co-Op: opening the lobby");
        g_hostError = net::StartError::None;
        if (net::StartHost(true)) notice::DropEnded("the lobby opened"), EnterScreen(movie, kHostLobby);
        else g_hostError = net::LastStartError(), g_overlayShown.clear();
    } else if (choice == Choice::Invite) {
        Log("menu: Invite Player");
        g_codeRefusal.clear();
        EnterScreen(movie, kInvite);
    } else if (choice == Choice::ToLobby) {
        Log("menu: Invite Player: back to the lobby");
        g_codeRefusal.clear();
        EnterScreen(movie, kHostLobby);
    } else if (choice == Choice::CloseLobby) {
        Log("menu: lobby closed");
        g_codeRefusal.clear();
        net::Stop();
        EnterScreen(movie, kHub);
    } else if (choice == Choice::JoinNet || choice == Choice::JoinLan || choice == Choice::BackToJoin) {
        g_hostError = net::StartError::None;
        if (choice == Choice::BackToJoin) net::Stop();
        if (choice != Choice::BackToJoin) g_byCode = choice == Choice::JoinNet;
        EnterScreen(movie, choice == Choice::JoinNet ? kJoinNet : choice == Choice::JoinLan ? kJoinLan : JoinPage());
    } else if (choice == Choice::ToHub) {
        reach::JoinCancel();
        g_codeRefusal.clear();
        EnterScreen(movie, kHub);
    } else if (choice == Choice::CopyCode) {
        CopyCode();
    } else if (choice == Choice::Rejoin) {
        g_hostError = net::StartError::None;
        if (LastJoin() == "code") {
            g_byCode = true;
            g_codeRefusal = reach::JoinRemembered();
            Log("menu: Rejoin last session by code: %s", g_codeRefusal.empty() ? "punching" : "refused");
            EnterScreen(movie, kJoinNet);
        } else if (std::string const address = LastHost(); !address.empty()) {
            Log("menu: Rejoin last session on the LAN");
            g_byCode = false;
            Connect(movie, address);
        } else {
            Log("menu: Rejoin last session: no address remembered");
            g_byCode = false;
            EnterScreen(movie, kJoinLan);
        }
    } else if (choice == Choice::Forget) {
        ForgetLastSession();
        EnterScreen(movie, kHub);
    } else if (choice == Choice::PasteCode) {
        TakeCode(PastedText());
    } else if (choice == Choice::LeaveLobby) {
        Log("menu: left the lobby");
        net::Stop();
        EnterScreen(movie, kHub);
    } else if (choice == Choice::EditAddress && g_overlay) {
        ShowJoinLan(Movie::Of(g_overlay), true);
        Value args[2];
        args[0] = Value(kLanAddressRow);
        args[1] = Value(g_address.c_str());
        Movie::Of(g_overlay).Invoke("edit", nullptr, args, 2);
        flash::SetPanelInput(g_overlay, true);
        g_editing = true;
    } else if (choice == Choice::EditName && g_overlay && names::OwnChangeable()) {
        bool const host = movie.Text("mecoop_screen") == kHostLobby;
        if (host) ShowHostLobby(Movie::Of(g_overlay), net::Lobby(), HostEntriesOf(movie.Bool("mecoop_invite")).name, true);
        else ShowPartnerLobby(Movie::Of(g_overlay), net::Lobby(), static_cast<int>((GetTickCount64() - g_connectSinceMs) / 1000), kPartnerName, true);
        std::string const own = ToUtf8(names::Own());
        Value args[3];
        args[0] = Value(host ? kHostNameRow : kPartnerNameRow);
        args[1] = Value(own.c_str());
        args[2] = Value(static_cast<int>(names::kMaxChars));
        Movie::Of(g_overlay).Invoke("edit", nullptr, args, 3);
        flash::SetPanelInput(g_overlay, true);
        g_editing = true, g_editingName = true;
    } else if (choice == Choice::Connect && !g_address.empty()) {
        Connect(movie, g_address);
    } else if (choice == Choice::Retry && g_byCode) {
        net::Stop();
        EnterScreen(movie, kJoinNet);
    } else if (choice == Choice::Retry) {
        Connect(movie, g_address);
    }
    ENetHost* via = nullptr;
    std::string viaAddress;
    uint16_t viaPort = 0;
    if (reach::TakeJoinPath(&via, &viaAddress, &viaPort)) ConnectByCode(movie, via, viaAddress, viaPort);
    net::LobbyInfo const lobby = net::Lobby();
    if (lobby.joining) g_byCode = lobby.byCode;
    if (lobby.partner && !g_sessionIn) RecordSession(lobby);
    g_sessionIn = lobby.partner;
    InviteTick();
    std::string const shown = g_overlayShown;
    OverlayTick(movie);
    if (g_overlay && !g_overlayHidden && g_overlayShown != shown)
        if (Movie const overlay = Movie::Of(g_overlay); overlay && overlay.Defined("show")) CheckBuilds(overlay);
}

void Command(std::string const& arg) {
    if (!arg.empty() && arg != "status") return Log("usage: menu [status]");
    bool const open = g_overlay && g_overlay == flash::FindPanel(kOverlayTag);
    Movie const overlay = open ? Movie::Of(g_overlay) : Movie();
    double made[std::size(kOverlayElements)] = {};
    for (size_t i = 0; i < std::size(kOverlayElements); ++i)
        made[i] = overlay ? overlay.Number((std::string("overlayBuilds.") + kOverlayElements[i]).c_str(), 0) : 0;
    Log("menu: overlay %s, kind %s; clips made card %.0f brand %.0f bar %.0f chip %.0f choosing %.0f edit %.0f; panels opened %u",
        !open ? "none" : g_overlayHidden || !g_overlay->IsVisible ? "open hidden" : "open", g_overlayKind.empty() ? "none" : g_overlayKind.c_str(), made[0], made[1],
        made[2], made[3], made[4], made[5], g_overlayOpens);
}

void Uninstall() {
    if (UBioSFPanel* panel = InvitePanel())
        if (Movie const box = Movie::Of(panel); box && box.Defined("_root.mecoop_HideMessageBox")) {
            box.Copy("_root.mecoop_HideMessageBox", "_root.HideMessageBox");
            box.Invoke("_root.HideMessageBox", nullptr);
            box.Set("_root.sPendingEvent", Value("\x01\x18\x02"));
            Log("menu: Invite Player: our box closed (the module unloads)");
        }
    g_invite = {};
    if (g_overlay && g_overlay == flash::FindPanel(kOverlayTag)) {
        if (Movie const overlay = Movie::Of(g_overlay); overlay && overlay.Defined("clear")) overlay.Invoke("clear", nullptr);
        if (g_editing) flash::SetPanelInput(g_overlay, false);
        g_overlay->IsVisible = 0;
    }
    g_overlay = nullptr, g_overlayHidden = false, g_editing = false;
    Movie movie = Movie::Of(flash::FindPanel(kPanel));
    if (!movie || !movie.Defined("mecoop_setMainOptions")) return;
    for (Wrapped const& w : g_wrapped) {
        std::string original = std::string("mecoop_") + w.name;
        movie.Copy(original.c_str(), w.name);
        movie.Set(original.c_str(), Value());
    }
    for (char const* handler : {"onRollOver", "onDragOver", "onRollOut", "onDragOut", "onRelease", "onEnterFrame"})
        movie.Set((Slot(kAddedSlot) + "." + handler).c_str(), Value());
    Log("menu: the main menu's own functions given back");
}

}
