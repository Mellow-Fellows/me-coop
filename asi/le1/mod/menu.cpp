// Copyright © 2026 Konstantin Köppe and Dominik König (Mellow Fellows) and contributors (see CONTRIBUTORS)
// SPDX-License-Identifier: LicenseRef-MellowFellows-Noncommercial-1.0
// See LICENSE.md.
#include "menu.hpp"

#include <cstdio>
#include <string>
#include <string_view>

#include "LESDK/Headers.hpp"
#include "agree.hpp"
#include "common/engine.hpp"
#include "core/base/objref.hpp"
#include "core/base/log.hpp"
#include "core/net/reach.hpp"
#include "core/ui/biosf.hpp"
#include "core/ui/cards.hpp"
#include "core/ui/clipboard.hpp"
#include "core/ui/lobby.hpp"
#include "mirror.hpp"
#include "msgbox.hpp"
#include "net.hpp"
#include "text.hpp"

using namespace mecoop;

namespace menu {
namespace {

using cards::kDot;
using flash::CallParams;
using flash::Movie;
using flash::Value;
using lobby::Command;

constexpr char const* kPanel = "MainMenu";
constexpr double kMoveInit = 2;
constexpr char const* kUnusedCommand = "\x01\x08\x07";
constexpr char const* kShowLoadGui = "\x01\x08\x06";
constexpr char const* kStartNewGame = "\x01\x08\x01";
using text::Id;
std::string Tx(Id id, std::initializer_list<std::string_view> args = {}) {
    return text::U(id, args);
}
std::string Tx(text::GameId id) {
    return text::U(id);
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
    if (movie.Text("mecoop_screen") == lobby::kHub) selected = extras, movie.Set("mecoop_screen", Value(""));
    else if (selected >= extras) ++selected;
    movie.Set("nSelectedEntry", Value(selected));
    PlaceSelection(movie, "menuOptionsMC", length + 1);
}

void ExtrasEntry(Movie const& movie, int index, std::string const& label, Command command, bool dim) {
    movie.Set(Path("extraMC.Text%02d.textBoxMC.textBox.text", index + 1).c_str(), Value(label.c_str()));
    movie.Set(Path("extraMC.Text%02d.sAction", index + 1).c_str(), Value(command == Command::NewCareer    ? kStartNewGame
                                                                         : command == Command::LoadCareer ? kShowLoadGui
                                                                                                          : kUnusedCommand));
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

void Title(Movie const& movie, std::string const& text) {
    movie.Set("TitleBar.Title.text", Value(text.c_str()));
}

std::string Label(Movie const& movie, int index) {
    return movie.Text(Path("extraMC.Text%02d.textBoxMC.textBox.text", index + 1).c_str());
}

int Selected(Movie const& movie) {
    return static_cast<int>(movie.Number("nSelectedEntry", -1));
}

int Mark(Movie const& movie) {
    return static_cast<int>(movie.Number("extraMC.mecoop_codeShown", lobby::kNoMark));
}

void SetMark(Movie const& movie, int mark) {
    movie.Set("extraMC.mecoop_codeShown", Value(mark));
}

void DotsEntry(Movie const& movie, int index, std::string const& label, int dots, int most, bool dim) {
    std::string const field = Path("extraMC.Text%02d.textBoxMC.textBox", index + 1);
    if (!movie.Defined("extraMC.mecoop_codeX")) movie.Copy((field + "._x").c_str(), "extraMC.mecoop_codeX");
    double left = 0;
    if (dots) {
        movie.Set((field + ".text").c_str(), Value((label + std::string(most, '.')).c_str()));
        double const full = movie.Number((field + ".textWidth").c_str(), 0);
        ExtrasEntry(movie, index, label + std::string(dots, '.'), Command::None, dim);
        left = (full - movie.Number((field + ".textWidth").c_str(), full)) * movie.Number((field + "._xscale").c_str(), 100) / 100;
    } else {
        ExtrasEntry(movie, index, label, Command::None, dim);
    }
    movie.Set((field + "._x").c_str(), Value(movie.Number("extraMC.mecoop_codeX", 0) - left));
}

void ApplyExtras(Movie const& movie) {
    std::string screen = movie.Text("mecoop_screen");
    if (!lobby::OurPage(screen)) {
        if (movie.Defined("mecoop_extrasTitle")) movie.Copy("mecoop_extrasTitle", "TitleBar.Title.text");
        return;
    }
    if (!movie.Defined("mecoop_extrasTitle")) movie.Copy("TitleBar.Title.text", "mecoop_extrasTitle");
    lobby::BuildPage(movie, screen);
}

bool EnterPage(Movie const& movie, char const* page) {
    movie.Set("mecoop_screen", Value(page));
    Value frame("MainMenu");
    movie.Invoke("gotoAndStop", nullptr, &frame, 1);
    Value none;
    movie.Invoke("mecoop_ExecuteAButton", nullptr, &none, 1);
    return true;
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

void ExecuteAButton(Movie const& movie, CallParams const& call) {
    int selected = Selected(movie);
    if (!movie.Bool("bInExtras")) {
        bool coop = movie.Bool("menuOptionsMC.mecoop") && selected == static_cast<int>(movie.Number("mecoop_coopEntry", -1));
        movie.Set("mecoop_screen", Value(coop ? lobby::kHub : ""));
        if (coop) lobby::HubChosen();
        return CallOriginal(movie, "ExecuteAButton", call);
    }
    lobby::Choose(movie, selected, [&] { CallOriginal(movie, "ExecuteAButton", call); });
}

void ExecuteBButton(Movie const& movie, CallParams const& call) {
    if (movie.Bool("bInExtras") && lobby::Back(movie)) return;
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

bool InstallTick(Movie const& movie) {
    if (!g_addedOver)
        g_addedOver = new flash::Function(&AddedEntryOver), g_addedOut = new flash::Function(&AddedEntryOut),
        g_addedRelease = new flash::Function(&AddedEntryRelease), g_addedFollow = new flash::Function(&AddedEntryFollow);
    if (!movie.Defined("mecoop_setMainOptions")) Install(movie);
    return movie.Defined("mecoop_setMainOptions");
}

bool Started(Movie const& movie) {
    return movie.Bool("mecoop_ready");
}

bool InPages(Movie const& movie) {
    return movie.Bool("bInExtras");
}

bool ListBuilt(Movie const& movie) {
    return movie.Defined(movie.Bool("bInExtras") ? "extraMC.Text01" : "menuOptionsMC.Text01");
}

void KeepMainEntry(Movie const& movie) {
    if (!movie.Bool("menuOptionsMC.mecoop") && !movie.Bool("menuOptionsMC.mecoopNotOurs") && movie.Defined("nMainMenuOptions")) ApplyMain(movie);
}

bool FreeArea(Movie const& menu, Movie const&, double* left, double* top, double* right, double* bottom) {
    Value root, bounds;
    if (!menu.Get("_root", &root)) return false;
    if (!menu.Invoke("extraMC.selectorMC.getBounds", &bounds, &root, 1) || !menu.Set("mecoop_bounds", bounds)) return false;
    *right = menu.Number("mecoop_bounds.xMin", 640) - 24;
    if (!menu.Invoke("TitleBar.getBounds", &bounds, &root, 1) || !menu.Set("mecoop_bounds", bounds)) return false;
    *top = menu.Number("mecoop_bounds.yMax", 140) + 24;
    *left = 40, *bottom = 640;
    return *right - *left > 300;
}

void ShowLockbar(Movie const& overlay) {
    Value args[3];
    std::string const title = Tx(text::GameId::LockbarTitle), line = Tx(text::GameId::LockbarGaveUp), chip = Tx(text::GameId::LockbarChip);
    args[0] = Value(title.c_str());
    args[1] = Value(line.c_str());
    args[2] = Value(chip.c_str());
    overlay.Invoke("lockbar", nullptr, args, 3);
}

void ShowChip(Movie const& overlay, int pingMs) {
    std::string text = pingMs < 0 ? Tx(text::GameId::ChipCreatingTogether) : Tx(text::GameId::ChipCreatingTogether) + kDot + Tx(Id::PingMs, {std::to_string(pingMs)});
    Value arg(text.c_str());
    overlay.Invoke("chip", nullptr, &arg, 1);
}

void ShowChoosing(Movie const& overlay, std::string const& line) {
    Value text(line.c_str());
    overlay.Invoke("choosing", nullptr, &text, 1);
}

constexpr std::string_view kFollow = "follow", kFollowWait = "follow-wait", kLead = "lead", kChoosing = "choosing";

char const* OverlayKind() {
    if (mirror::Following()) return (mirror::GaveUp() ? kFollowWait : kFollow).data();
    if (mirror::Leading()) return kLead.data();
    return agree::StateLine().empty() ? nullptr : kChoosing.data();
}

void OverlayDraw(Movie const& overlay, std::string_view kind, std::string* shown) {
    if (kind == kChoosing) {
        std::string const line = ToUtf8(agree::StateLine());
        if (*shown != line) ShowChoosing(overlay, line), *shown = line;
    } else if (kind == kFollowWait) {
        if (shown->empty()) ShowLockbar(overlay), *shown = kind;
    } else {
        int const pingMs = net::Lobby().pingMs;
        if (std::string const state = std::to_string(pingMs < 0 ? -1 : pingMs / 10); state != *shown) ShowChip(overlay, pingMs), *shown = state;
    }
}

bool Join(std::string const& address, uint16_t port, ENetHost* via) {
    return net::StartJoin(address, 1, net::RememberedCompanion(), proto::JoinStart::HostSave, port, via);
}

[[maybe_unused]] bool const g_gameSet = (lobby::SetGame({
    .menu = {
        .panel = kPanel,
        .shown = [](UBioSFPanel const*) { return true; },
        .noticePlace = [](Movie const&, Movie const&, lobby::MenuAdapter::Place* place) { return *place = {.left = 109, .top = 200, .width = 446}, true; },
        .install = InstallTick,
        .started = Started,
        .inPages = InPages,
        .listBuilt = ListBuilt,
        .keepMainEntry = KeepMainEntry,
        .enter = EnterPage,
        .title = Title,
        .entry = ExtrasEntry,
        .dotsEntry = DotsEntry,
        .label = Label,
        .length = ExtrasLength,
        .selected = Selected,
        .mark = Mark,
        .setMark = SetMark,
        .freeArea = FreeArea,
    },
    .overlay = {
        .z = 225,
        .kind = OverlayKind,
        .draw = OverlayDraw,
        .everyCharacter = true,
    },
    .session = {
        .now = net::Lobby,
        .host = [] { return net::StartHost(true); },
        .hostAgain = [] { return net::StartHost(true); },
        .join = Join,
        .lastError = net::LastStartError,
        .stop = net::Stop,
        .ownSlot = net::OwnSlot,
    },
}), true);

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
    std::wstring const text = FromUtf8(lobby::InviteText());
    UBioSFHandler_MessageBox_execDisplayMessageBoxEx_Parms shown{};
    new (&shown.sGamepadMessage) FString(text.c_str());
    new (&shown.sPCMessage) FString(text.c_str());
    shown.stParams.srAText = kBoxYesText, shown.stParams.srBText = kBoxNoText, shown.stParams.srYText = kBoxYesText;
    bool const ok = CallFunction(made.ReturnValue, L"DisplayMessageBoxEx", &shown, true);
    shown.sGamepadMessage.~FString(), shown.sPCMessage.~FString();
    if (!ok) return Log("menu: WARNING Invite Player: its box didn't show"), false;
    g_invite = {};
    g_invite.handler = made.ReturnValue;
    lobby::ClearCodeRefusal();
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
            if (press == 1) lobby::CopyCode();
            else lobby::TakeCode(clipboard::Text());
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
    std::string const text = lobby::InviteText();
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

void FrameStart() {
    Movie const movie = lobby::Menu();
    lobby::FrameStart(movie);
    InviteTick();
    lobby::OverlayTick(movie);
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
    lobby::Uninstall();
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
