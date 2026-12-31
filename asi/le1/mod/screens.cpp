// Copyright © 2026 Konstantin Köppe and Dominik König (Mellow Fellows) and contributors (see CONTRIBUTORS)
// SPDX-License-Identifier: LicenseRef-MellowFellows-Noncommercial-1.0
// See LICENSE.md.
#include "screens.hpp"

#include <windows.h>

#include <algorithm>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <string>
#include <utility>
#include <vector>

#include "LESDK/Headers.hpp"
#include "common/engine.hpp"
#include "core/base/loader_guard.hpp"
#include "core/base/log.hpp"
#include "core/session/names.hpp"
#include "core/base/objref.hpp"
#include "core/base/reflect.hpp"
#include "common/protocol.hpp"
#include "agree.hpp"
#include "areamap.hpp"
#include "bag.hpp"
#include "codex.hpp"
#include "core/base/counters.hpp"
#include "core/ui/biosf.hpp"
#include "hacks.hpp"
#include "mako.hpp"
#include "inventory.hpp"
#include "loot.hpp"
#include "journal.hpp"
#include "kismetbox.hpp"
#include "core/lockstep/lockstep.hpp"
#include "menu.hpp"
#include "msgbox.hpp"
#include "menusound.hpp"
#include "text.hpp"
#include "tutorialbox.hpp"
#include "net.hpp"
#include "notice.hpp"
#include "readscreen.hpp"
#include "recorder_items.hpp"
#include "shop.hpp"
#include "slotcatch.hpp"
#include "specialization.hpp"
#include "uilock.hpp"
#include "core/base/wrap.hpp"

using namespace mecoop;
namespace R = mecoop::record;

namespace screens {

namespace {

enum class Fn : uint8_t {
    ShowSquadGui, ShowEquipmentGui, TryEnterPhotoMode, Wheel, CharacterRecord, SharedIGG, ToggleHelmet, ApplyOrNot,
    ShowMenuGui, ShowMapGui, QuitBox, Return, ShowJournalGui, ShowCodexGui, Inventory, XMods, Loot, InvSort, InvJunk, InvBox, Shop, ShopExt,
    LockerClose, Specialization, HideWheel, Count
};
struct Watched {
    char const* path;
    Fn fn;
    UFunction* function = nullptr;
};
Watched g_watched[] = {
    {"SFXGame.SFXGameModeBase.ShowSquadGui", Fn::ShowSquadGui},
    {"SFXGame.SFXGameModeBase.ShowEquipmentGui", Fn::ShowEquipmentGui},
    {"SFXGame.SFXGameModeGUI.TryEnterPhotoMode", Fn::TryEnterPhotoMode},
    {"SFXGame.BioSFHandler_BrowserWheel.HandleEvent", Fn::Wheel},
    {"SFXGame.BioSFHandler_PCCharacterRecord.HandleEvent", Fn::CharacterRecord},
    {"SFXGame.BioSFHandler_SharedIGG.HandleEvent", Fn::SharedIGG},
    {"SFXGame.BioSFHandler_CharacterRecord.ToggleHelmet", Fn::ToggleHelmet},
    {"SFXGame.BioSFHandler_PCCharacterRecord.ApplyOrNotThenExit", Fn::ApplyOrNot},
    {"SFXGame.SFXGameModeBase.ShowMenuGui", Fn::ShowMenuGui},
    {"SFXGame.SFXGameModeVehicle.ShowMenuGui", Fn::ShowMenuGui},
    {"SFXGame.SFXGameModeCommand.ShowMenuGui", Fn::ShowMenuGui},
    {"SFXGame.SFXGameModePowerWheel.ShowMenuGui", Fn::ShowMenuGui},
    {"SFXGame.SFXGameModeWeaponWheel.ShowMenuGui", Fn::ShowMenuGui},
    {"SFXGame.SFXGameModePhoto.ShowMenuGui", Fn::ShowMenuGui},
    {"SFXGame.SFXGameModeBase.ShowJournalGui", Fn::ShowJournalGui},
    {"SFXGame.SFXGameModeBase.ShowCodexGui", Fn::ShowCodexGui},
    {"SFXGame.SFXGameModeBase.ShowMapGui", Fn::ShowMapGui},
    {"SFXGame.BioSFHandler_BrowserWheel.ExitConfirm", Fn::QuitBox},
    {"SFXGame.BioSFHandler_BrowserWheel.MainMenuConfirm", Fn::QuitBox},
    {"SFXGame.MassEffectGuiManager.ReturnToBrowserWheel", Fn::Return},
    {"SFXGame.MassEffectGuiManager.ReturnToPauseMenu", Fn::Return},
    {"SFXGame.BioSFHandler_PCInventory.HandleEvent", Fn::Inventory},
    {"SFXGame.BioSFHandler_XMods.HandleEvent", Fn::XMods},
    {"SFXGame.BioSFHandler_Loot.HandleEvent", Fn::Loot},
    {"SFXGame.BioSFHandler_Inventory.NextSort", Fn::InvSort},
    {"SFXGame.BioSFHandler_Inventory.MarkItemAsJunk", Fn::InvJunk},
    {"SFXGame.BioSFHandler_Inventory.EquipItemProcessDoubleCheck", Fn::InvBox},
    {"SFXGame.BioSFHandler_Inventory.SalvageItemProcessDoubleCheck", Fn::InvBox},
    {"SFXGame.BioSFHandler_XMods.SalvageXModProcessDoubleCheck", Fn::InvBox},
    {"SFXGame.BioSFHandler_Loot.LootSalvageItemProcessDoubleCheck", Fn::InvBox},
    {"SFXGame.BioSFHandler_Shop.HandleEvent", Fn::Shop},
    {"SFXGame.BioSFHandler_Shop.NextSort", Fn::ShopExt},
    {"SFXGame.BioSFHandler_Shop.MarkItemAsJunk", Fn::ShopExt},
    {"SFXGame.BioSFHandler_Shop.SellAllJunk", Fn::ShopExt},
    {"SFXGame.BioSFHandler_Shop.SellItemDelegate", Fn::InvBox},
    {"SFXGame.BioSFHandler_Shop.ConfirmSellAllJunk", Fn::InvBox},
    {"SFXGame.BioSFHandler_InventoryIGGOverride.HandleEvent", Fn::LockerClose},
    {"SFXGame.BioSFHandler_Specialization.HandleEvent", Fn::Specialization},
    {"SFXGame.MassEffectGuiManager.HideBrowserWheel", Fn::HideWheel},
};
UFunction* g_sortFn = nullptr;
UFunction* g_junkFn = nullptr;
UFunction* g_photoFn = nullptr;
UFunction* g_menuFns[6] = {};
UFunction* g_canPauseFn = nullptr;
bool g_hostCanPause = false;
UFunction* g_noticeInput = nullptr;
wrap::Wrapped g_lock{L"Function Engine.WorldInfo.GetInputLock"};

constexpr int kCharacterRecordId = 3, kSharedId = 20, kWheelId = 21;
struct OpenedNote {
    wchar_t const* text;
    bool byHost;
    std::wstring Line() const { return byHost ? names::Host() + L" opened " + text : std::wstring(text); }
};
constexpr OpenedNote kOwnClosedNote{L"the squad screen", true};
constexpr OpenedNote kMenuOpenedNote{L"the menu", true};
constexpr int kMapPage = 0, kSquadPage = 2, kSavePage = 1, kLoadPage = 3, kJournalPage = 4, kCodexPage = 5, kInventoryPage = 6, kOptionsPage = 7;
bool SharedPage(int page) {
    return page == kSquadPage || page == kJournalPage || page == kCodexPage || page == kMapPage || page == kInventoryPage;
}
struct ReadingPage {
    char const* tag;
    uint8_t panel;
    R::MenuCall command, other, key, view;
    Fn keyFn;
    wchar_t const* keyExec;
    char const* letter;
    OpenedNote openedNote;
    wchar_t const* name;
    char const* word;
    bool (*started)();
    std::vector<std::string> (*viewArguments)();
    void (*hostFrameStart)(bool followed);
    void (*clientFrameStart)();
    std::string (*holdFor)(R::ScreenCommand const&);
    char const* (*runItem)(R::ScreenCommand const&);
    char const* (*runRequest)(proto::ScreenRequest const&, proto::ScreenAnswerKind*);
    void (*restore)(char const*);
};
constexpr ReadingPage kReadingPages[] = {
    {"Journal", R::kMenuJournal, R::MenuCall::Journal, R::MenuCall::JournalCollapse, R::MenuCall::ShowJournalGui, R::MenuCall::JournalView,
     Fn::ShowJournalGui, L"ShowJournalGui", "J", {L"the journal", true}, L"journal", "journal", &journal::Started, &journal::ViewArguments, &journal::HostFrameStart,
     &journal::ClientFrameStart, &journal::HoldFor, &journal::RunItem, &journal::RunRequest, &journal::Restore},
    {"Codex", R::kMenuCodex, R::MenuCall::Codex, R::MenuCall::CodexSelect, R::MenuCall::ShowCodexGui, R::MenuCall::CodexView, Fn::ShowCodexGui,
     L"ShowCodexGui", "O", {L"the codex", true}, L"codex", "codex", &codex::Started, &codex::ViewArguments, &codex::HostFrameStart, &codex::ClientFrameStart, &codex::HoldFor,
     &codex::RunItem, &codex::RunRequest, &codex::Restore},
    {"Map", R::kMenuMap, R::MenuCall::AreaMap, R::MenuCall::AreaMapReturn, R::MenuCall::ShowMapGui, R::MenuCall::AreaMapView, Fn::ShowMapGui,
     L"ShowMapGui", "M", {L"the map", true}, L"map", "map", &areamap::Started, &areamap::ViewArguments, &areamap::HostFrameStart,
     &areamap::ClientFrameStart, &areamap::HoldFor, &areamap::RunItem, &areamap::RunRequest, &areamap::Restore},
};
constexpr size_t kReadingCount = std::size(kReadingPages);
UFunction* g_readingFns[kReadingCount] = {};
ReadingPage const* ReadingOf(uint8_t panel) {
    for (ReadingPage const& p : kReadingPages)
        if (p.panel == panel) return &p;
    return nullptr;
}
uint8_t ReadingPageOf(R::MenuCall c) {
    for (ReadingPage const& p : kReadingPages)
        if (c == p.command || c == p.other || c == p.key || c == p.view) return p.panel;
    return 0;
}
bool ReadingKey(R::MenuCall c) {
    for (ReadingPage const& p : kReadingPages)
        if (c == p.key) return true;
    return false;
}
constexpr uint8_t ReadingPanels() {
    uint8_t out = 0;
    for (ReadingPage const& p : kReadingPages) out |= p.panel;
    return out;
}
char const* const kPageTags[] = {"Map", "Save", "CharacterRecord", "Load", "Journal", "Codex", "Inventory", "Options"};
constexpr uint8_t kWheelPage = 1, kWheelClose = 2, kWheelStart = 3, kWheelTitleMenu = 4, kWheelTitleBox = 5, kWheelLauncher = 6, kWheelExitBox = 7,
                  kWheelPhoto = 8;
uilock::Catch const kClientWheelCatch{{}, {}};
uilock::Catch const kHostWheelCatch{{}, {}};
struct Refusal {
    std::wstring (*heading)();
    std::wstring (*line)();
};
Refusal const kSaveNote{[] { return text::W(text::Id::CantSaveGame); }, [] { return text::W(text::Id::OnlyHostSaves, {names::Host()}); }};
Refusal const kLoadNote{[] { return text::W(text::Id::CantLoadSave); }, [] { return text::W(text::Id::OnlyHostLoads, {names::Host()}); }};
Refusal const kPhotoNote{[] { return text::W(text::GameId::CantUsePhotoMode); }, [] { return text::W(text::GameId::NotDuringSession); }};
Refusal const kInviteFullNote{[] { return text::W(text::Id::CantInvitePlayer); }, [] { return text::W(text::Id::SessionFull); }};
int g_waitedSlot = 0;
Refusal const kOptionsOnlyNote{[] { return text::W(text::GameId::PlayerInOptions, {net::SlotName(g_waitedSlot)}); },
                               [] { return text::W(text::GameId::OptionsTooNothingElse); }};
Refusal const* RefusedPage(int page) {
    if (page == kSavePage) return &kSaveNote;
    if (page == kLoadPage) return &kLoadNote;
    return nullptr;
}

struct Call {
    Fn fn = Fn::Count;
    uint8_t command = 0;
    std::vector<std::string> arguments;
    uint8_t mode = 0xFF;
    uint16_t before = 0;
    uint8_t page = 0;
    uint8_t member = 0xFF;
    std::string memberTag;
    int32_t talent = -1;
    uint8_t handler = 0;
    std::vector<bool> locks;
    bool lockOverflow = false;
    bool blocked = false;
    uint8_t slot = 0xFF, xmodSlot = 0xFF;
    std::vector<R::ScreenRow> rows;
    R::LootSection loot;
    R::ShopView shopStart;
    R::ShopSection shop;
};
std::vector<FFrame*> g_open;
Call g_call;

struct HostMenu {
    bool on = false;
    uint32_t world = 0, pass = 0, opener = 0;
    uint16_t panels = 0;
    bool unfollowed = false;
    bool viewDue = false;
    bool viewed = false;
    uint8_t viewMember = 0xFF;
    std::string viewTag;
    uint8_t page = R::kNoOwnPage;
    uint8_t playerPage[net::kPlayerSlots] = {R::kNoOwnPage, R::kNoOwnPage};
    bool boxYes = false;
    uint8_t readingViewDue = 0;
} g_host;
uint32_t g_openerWorld = 0, g_openers = 0;
unsigned g_hostLines = 0;
struct LootDue {
    bool on = false;
    uint32_t world = 0, pass = 0;
} g_lootDue;
struct LootReplayed {
    ObjRef<UBioSFPanel> panel;
    uint8_t world = 0;
    uint32_t pass = 0;
} g_lootReplayed;
bool g_lootUnfollow = false;
struct ShopDue {
    bool on = false;
    uint32_t world = 0, pass = 0;
} g_shopDue;
struct ShopReplayed {
    ObjRef<UBioSFPanel> panel;
    uint8_t world = 0;
    uint32_t pass = 0;
} g_shopReplayed;
struct ShopMovieCall {
    unsigned depth = 0;
    uint8_t which = 0;
    int row = -1;
    R::ShopView start;
} g_shopMovieCall;
struct ShopOurs {
    UBioSFPanel* seen = nullptr;
    bool started = false;
} g_shopOurs;
bool g_hostShopStarted = false;
bool g_shopUnfollow = false;

struct LockerDue {
    bool on = false;
    uint32_t world = 0, pass = 0;
} g_lockerDue;
struct LockerReplayed {
    ObjRef<UBioSFPanel> panel;
    uint8_t world = 0;
    uint32_t pass = 0;
} g_lockerReplayed;
bool g_lockerUnfollow = false;

struct SpecDue {
    bool on = false;
    uint32_t world = 0, pass = 0;
} g_specDue;
struct SpecReplayed {
    ObjRef<UBioSFPanel> panel;
    uint8_t world = 0;
    uint32_t pass = 0;
} g_specReplayed;
struct SpecKey {
    bool valid = false;
    proto::AgreeBox key;
} g_specKey;
bool g_specUnfollow = false;
bool g_specDropCopy = false;
unsigned g_testLootCheckMs = 0;

struct Ours {
    bool known = false;
    uint8_t world = 0;
    uint32_t pass = 0, opener = 0;
    kismetbox::Copy state = kismetbox::Copy::None;
    bool on = false;
    uint16_t panels = 0;
    bool ownLogged = false;
    bool runs = false;
    uint8_t hostPage = R::kNoOwnPage;
    uint8_t page = R::kNoOwnPage;
    bool boxYes = false;
    ObjRef<AWorldInfo> world0;
} g_our;
struct CopyMark {
    ObjRef<UBioSFPanel> panel;
    std::string tag;
};
std::vector<CopyMark> g_ourMarks;
int g_applying = 0;
unsigned g_ourLines = 0;
unsigned g_shopFollowLines = 0;
struct Inv {
    bool startsDue = false;
    ObjRef<UBioSFPanel> startedPanel;
    int startSkips = 0;
    bool xmodsDue = false;
    bool expectX16 = false;
    bool x16Skip = false;
    UBioSFPanel* lootSeen = nullptr;
} g_inv;
unsigned g_invLines = 0;
bool g_movieRun = false;
unsigned g_invHostLines = 0;
struct Rebuild {
    bool due = false;
    char const* what = nullptr;
    bool running = false;
} g_rebuild;
std::string g_lastDiffer;

struct Run {
    R::ScreenCommand const* item = nullptr;
    unsigned locks = 0;
    int32_t talent = -1;
};
Run* g_run = nullptr;
int32_t* g_rankInto = nullptr;

bool g_byClient = false;
bool g_hostPhoto = false;
bool g_hostInvite = false;
bool g_hostOptionsOnly = false;
unsigned g_hostClickLines = 0;
struct Second {
    uint32_t opener = 0;
    bool viewSeen = false;
    bool inventory = false;
    int slot = net::kFirstPlayer;
} g_second;

void FollowEnds() {
    g_host.on = false, g_host.page = R::kNoOwnPage;
    std::fill(std::begin(g_host.playerPage), std::end(g_host.playerPage), R::kNoOwnPage);
    g_second = {};
}

struct Clicks {
    std::vector<proto::ScreenCall> batch;
    uint8_t member = 0xFF;
    std::string memberTag;
    bool openAsked = false;
    bool invAsked = false;
    uint32_t sequence = 0;
    struct Out {
        uint32_t sequence = 0;
        bool member = false;
        std::string what;
        uint8_t ownPage = R::kNoOwnPage;
        bool wheel = false;
        uint8_t reading = 0;
        uint32_t opener = 0;
        bool invEquip = false, invJunk = false;
        bool invSelect = false;
        bool lootSelect = false;
    };
    std::vector<Out> out;
    unsigned holdMs = 0;
    std::deque<std::pair<double, proto::ScreenRequest>> held;
    uint32_t seen = 0;
    unsigned lines = 0;
    bool menuAsked = false;
    Refusal const* refusedNote = nullptr;
    uint8_t readingAsked = 0;
    uint8_t batchReading = 0;
} g_clicks;

uint8_t g_leave = 0;

constexpr double kNoteMs = 4000;
unsigned g_noteLines = 0;

void Event(std::wstring const& text) {
    counters::Add("screens: event", {}, "%s", names::Plain(text).c_str());
    if (g_noteLines++ < 200) Log("screens: event, no note: %s", names::Plain(text).c_str());
}
void Refuse(Refusal const& r, double ms = kNoteMs) {
    std::wstring const line = r.line();
    counters::Add("screens: note", {}, "%s", names::Plain(line).c_str());
    if (g_noteLines++ < 200) Log("screens: note: %s", names::Plain(line).c_str());
    notice::Answer(r.heading(), line, ms);
}
uilock::Catch const kInvBoxCatch{{"ABtn", "BBtn", "YBtn"}, {65, 66, 89}};
constexpr OpenedNote kInvOpenedNote{L"the inventory", true};
constexpr OpenedNote kLootOpenedNote{L"A loot screen opened for both of you", false};
constexpr OpenedNote kShopOpenedNote{L"A merchant opened for both of you", false};
constexpr OpenedNote kLockerOpenedNote{L"The crew locker opened for both of you", false};
constexpr OpenedNote kSpecOpenedNote{L"The specialization screen opened for both of you", false};
constexpr OpenedNote kTutorialOpenedNote{L"A tutorial opened for every player", false};
uilock::Catch const kScreenCatch{{"PCToggleHelmMC"}, {78}};
uilock::Catch const kNoticeCatch{{"ABtn", "BBtn"}, {65, 66}};

struct Apply {
    Apply() { ++g_applying; }
    ~Apply() { --g_applying; }
    Apply(Apply const&) = delete;
    Apply& operator=(Apply const&) = delete;
    uilock::Owned owned{"screens' run of a host's item or our closer"};
};

ABioPlayerController* Controller() {
    APlayerController* pc = LocalPlayerController();
    return pc && pc->IsA(ABioPlayerController::StaticClass()) ? static_cast<ABioPlayerController*>(pc) : nullptr;
}

ABioWorldInfo* BioWorld() {
    APlayerController* pc = LocalPlayerController();
    AWorldInfo* w = pc ? pc->WorldInfo : nullptr;
    return w && w->IsA(ABioWorldInfo::StaticClass()) ? static_cast<ABioWorldInfo*>(w) : nullptr;
}

void LoadAlert() {
    ABioWorldInfo* w = BioWorld();
    if (!w) return;
    uint8_t const want = net::ClientInSession() ? 2 : 0;
    uint8_t& alert = w->m_lstBrowserAlerts[kLoadPage];
    if (alert == want || (want == 0 && alert != 2)) return;
    alert = want;
    Log("screens: our wheel's Load segment %s at its start (its browser alert %u)", want ? "disabled: only the host loads in a session" : "enabled again", want);
}

USFXGameModeManager* Modes() {
    ABioPlayerController* pc = Controller();
    return pc ? pc->GameModeManager : nullptr;
}

int CurrentModeIndex() {
    return loot::ModeIndex();
}

USFXGameModeBase* ModeAt(int index) {
    USFXGameModeManager* m = Modes();
    if (!m || index < 0 || static_cast<unsigned>(index) >= m->GameModes.Count()) return nullptr;
    return m->GameModes.GetData()[index];
}

uint8_t ModeIndexOf(UObject* mode) {
    USFXGameModeManager* m = Modes();
    for (unsigned i = 0; m && i < m->GameModes.Count() && i < 0xFF; ++i)
        if (m->GameModes.GetData()[i] == mode) return static_cast<uint8_t>(i);
    return 0xFF;
}

UMassEffectGuiManager* Gui() {
    UBioSFManager* m = flash::Manager();
    return m && m->IsA(UMassEffectGuiManager::StaticClass()) ? static_cast<UMassEffectGuiManager*>(m) : nullptr;
}

UBioSFPanel* Up(char const* tag) {
    UBioSFManager* m = flash::Manager();
    for (unsigned i = 0; m && i < m->m_lstPanels.Count(); ++i) {
        UBioSFPanel* p = m->m_lstPanels.GetData()[i];
        char const* t = p ? p->nmTag.GetName() : nullptr;
        if (t && !p->bToBeRemoved && _stricmp(t, tag) == 0) return p;
    }
    return nullptr;
}

uint16_t FollowedPanels() {
    uint16_t out = (Up("MenuBrowser") ? R::kMenuWheel : 0) | (Up("CharacterRecord") ? R::kMenuCharacterRecord : 0);
    for (ReadingPage const& r : kReadingPages) out |= Up(r.tag) ? r.panel : 0;
    return out | inventory::Panels() | (shop::Panel() ? R::kMenuShop : 0) | (specialization::Panel() ? R::kMenuSpecialization : 0);
}

UBioSFPanel* PagePanel() {
    if (UBioSFPanel* c = Up("CharacterRecord")) return c;
    for (ReadingPage const& r : kReadingPages)
        if (UBioSFPanel* p = Up(r.tag)) return p;
    return inventory::Panel();
}

UBioSFHandler* LastHandler(UBioSFPanel* panel, int id);

UBioSFPanel* OwnPageUp() {
    UBioSFManager* m = flash::Manager();
    for (unsigned i = 0; m && i < m->m_lstPanels.Count(); ++i) {
        UBioSFPanel* p = m->m_lstPanels.GetData()[i];
        char const* t = p && !p->bToBeRemoved && LastHandler(p, kSharedId) ? p->nmTag.GetName() : nullptr;
        bool const shared = t && (_stricmp(t, "CharacterRecord") == 0 || _stricmp(t, "Inventory") == 0 ||
                                  std::any_of(std::begin(kReadingPages), std::end(kReadingPages), [&](ReadingPage const& r) { return _stricmp(t, r.tag) == 0; }));
        if (t && !shared) return p;
    }
    return nullptr;
}

bool QuitBoxUp() {
    return msgbox::Find(
        [](UObject* object, char const* function) {
            return object && object->IsA(UBioSFHandler_BrowserWheel::StaticClass()) && (!strcmp(function, "ExitConfirm") || !strcmp(function, "MainMenuConfirm"));
        },
        nullptr);
}

uint16_t MenuPanels() {
    uint8_t const own = lockstep::Driven() ? g_our.page : g_host.page;
    return FollowedPanels() | (own != R::kNoOwnPage ? R::kMenuWheel : 0);
}

char const* PageTag(uint8_t page) {
    return page < std::size(kPageTags) ? kPageTags[page] : page == R::kOwnPageInvite ? "Invite" : "Quit";
}

std::string PageText(uint8_t page) {
    return page == R::kNoOwnPage ? std::string("none") : page < std::size(kPageTags) ? std::string("page ") + std::to_string(page) + " (" + kPageTags[page] + ")"
                                                         : page == R::kOwnPageExitBox ? std::string("exit box")
                                                         : page == R::kOwnPageInvite  ? std::string("Invite Player box")
                                                                                      : std::string("title menu's box");
}

uint8_t OwnPageOf(uint8_t command, std::vector<std::string> const& arguments) {
    if (command == kWheelExitBox) return R::kOwnPageExitBox;
    if (command == kWheelTitleBox) return R::kOwnPageMainMenuBox;
    if (command != kWheelPage || arguments.empty()) return R::kNoOwnPage;
    int const n = atoi(arguments[0].c_str());
    return n >= 0 && n < static_cast<int>(std::size(kPageTags)) && !SharedPage(n) ? static_cast<uint8_t>(n) : R::kNoOwnPage;
}

bool WheelSpent(UBioSFPanel* wheel) {
    flash::Movie const movie = flash::Movie::Of(wheel);
    return movie && movie.Bool("_root.finished");
}

void RestoreWheel(UBioSFPanel* wheel, char const* why) {
    flash::Movie const movie = flash::Movie::Of(wheel);
    if (!movie || !movie.Bool("_root.finished")) return;
    flash::Value frame(9), result;
    movie.Set("_root.finished", flash::Value(false));
    movie.Invoke("_root.gotoAndStop", &result, &frame, 1);
    Log("screens: our wheel's spent flyout restored (%s): finished %d, frame %g", why, movie.Bool("_root.finished"), movie.Number("_root._currentframe", -1));
}

std::wstring PageNote(uint8_t page, int slot) {
    return names::Strip(net::PartnerPageNotice(PageTag(page), slot));
}

struct Waited {
    uint8_t page = R::kNoOwnPage;
    int slot = 0;
};
void Fold(Waited& w, uint8_t page, int slot) {
    if (page == R::kNoOwnPage) return;
    if (w.page == R::kNoOwnPage || (w.page == kOptionsPage && page != kOptionsPage)) w = {page, slot};
}
Waited WaitedPage() {
    Waited w;
    if (lockstep::Driven()) {
        Fold(w, g_our.hostPage, 0);
        for (int slot = 1; slot <= net::kPlayerSlots; ++slot)
            if (slot != net::OwnSlot()) Fold(w, net::RosterPage(slot), slot);
    } else if (g_host.on) {
        int order[net::kPlayerSlots];
        int const players = net::SlotsByJoinOrder(order);
        for (int i = 0; i < players; ++i) Fold(w, g_host.playerPage[order[i] - 1], order[i]);
    }
    return w;
}

bool OtherPlayerInPage(int slot) {
    for (int s = 1; s <= net::kPlayerSlots; ++s)
        if (s != slot && g_host.playerPage[s - 1] != R::kNoOwnPage) return true;
    return false;
}

bool WheelStarted(UBioSFPanel* panel);

bool IsOptionsPage(uint8_t command, std::vector<std::string> const& arguments) {
    return command == kWheelPage && !arguments.empty() && atoi(arguments[0].c_str()) == kOptionsPage;
}

bool OfferOptionsOnly(UBioSFPanel* wheel, bool on) {
    flash::Movie const movie = flash::Movie::Of(wheel);
    if (!movie || !WheelStarted(wheel)) return false;
    bool again = false;
    if (movie.Bool("_root.mecoop_optionsOnly") == on) {
        if (!on || movie.Number("_root.lstButtonStates.0", 2) == 2) return true;
        again = true;
    }
    unsigned changed = 0;
    for (int i = 0; i < 10; ++i) {
        if (i == kOptionsPage) continue;
        std::string const state = "_root.lstButtonStates." + std::to_string(i), kept = "_root.mecoop_oo" + std::to_string(i);
        if (on && !again) movie.Set(kept.c_str(), flash::Value(movie.Number(state.c_str(), 0)));
        double const value = on ? 2 : movie.Number(kept.c_str(), 0);
        movie.Set(state.c_str(), flash::Value(value));
        double const id = movie.Number(("_root.BUTTON0" + std::to_string(i)).c_str(), -1);
        if (id < 0) continue;
        flash::Value args[2] = {flash::Value(id), flash::Value(value != 2)};
        movie.Invoke("_root.buttonManager.setElementEnabled", nullptr, args, 2);
        ++changed;
    }
    movie.Set("_root.mecoop_optionsOnly", flash::Value(on));
    if (again) Log("screens: our waiting wheel's segments in the disabled look again (a rebuild gave them their start's states): %u", changed);
    else if (on) Log("screens: our waiting wheel offers its Options alone (the partner is in its options): %u segments in the movie's disabled look", changed);
    else Log("screens: our wheel's segments back as its start set them (%u)", changed);
    return true;
}

bool OffersOptionsOnly(UBioSFPanel* wheel) {
    flash::Movie const movie = flash::Movie::Of(wheel);
    return movie && movie.Bool("_root.mecoop_optionsOnly");
}

void WheelWait() {
    UBioSFPanel* wheel = Up("MenuBrowser");
    if (!wheel) return;
    if (lockstep::Driven()) {
        if (!g_our.on || g_our.page != R::kNoOwnPage) return;
    } else {
        if (!net::HostWithPartner()) return;
        uilock::CatchOwn(wheel, kHostWheelCatch);
    }
    Waited const w = WaitedPage();
    uint8_t const partner = w.page;
    g_waitedSlot = w.slot;
    std::wstring const note = partner != R::kNoOwnPage ? PageNote(partner, w.slot) : std::wstring();
    bool const offers = partner == kOptionsPage && OfferOptionsOnly(wheel, true);
    if (partner != kOptionsPage) OfferOptionsOnly(wheel, false);
    uilock::Wait(wheel, note.empty() ? nullptr : note.c_str(), offers);
}

void SetPartnerPage(uint8_t page, int slot = 0) {
    if (lockstep::Driven()) g_our.hostPage = page;
    else if (slot >= 1 && slot <= net::kPlayerSlots) g_host.playerPage[slot - 1] = page;
    WheelWait();
}

std::string PanelsText(uint16_t panels) {
    if (!panels) return "none";
    std::string out;
    if (panels & R::kMenuWheel) out = "the wheel";
    if (panels & R::kMenuCharacterRecord) out += out.empty() ? "the character screen" : " and the character screen";
    for (ReadingPage const& r : kReadingPages)
        if (panels & r.panel) out += std::string(out.empty() ? "the " : " and the ") + r.word;
    if (panels & R::kMenuInventory) out += out.empty() ? "the inventory" : " and the inventory";
    if (panels & R::kMenuLoot) out += (panels & R::kMenuInventory) ? " and its pending-loot panel" : out.empty() ? "the loot screen" : " and the loot screen";
    if (panels & R::kMenuShop) out += out.empty() ? "the shop" : " and the shop";
    if (panels & R::kMenuSpecialization) out += out.empty() ? "the specialization screen" : " and the specialization screen";
    if (panels & R::kMenuBox) out += out.empty() ? "a box" : " and a box over it";
    return out;
}

UBioSFHandler* LastHandler(UBioSFPanel* panel, int id) {
    for (unsigned i = panel ? panel->ScriptHandlers.Count() : 0; i > 0; --i)
        if (UBioSFHandler* h = panel->ScriptHandlers.GetData()[i - 1]; h && h->nHandlerID == id) return h;
    return nullptr;
}

UBioSFHandler_PCCharacterRecord* ScreenHandler() {
    UBioSFHandler* h = LastHandler(Up("CharacterRecord"), kCharacterRecordId);
    return h && h->IsA(UBioSFHandler_PCCharacterRecord::StaticClass()) ? static_cast<UBioSFHandler_PCCharacterRecord*>(h) : nullptr;
}

void ReadView(uint8_t* member, std::string* tag) {
    *member = 0xFF, tag->clear();
    UBioSFHandler_PCCharacterRecord* h = ScreenHandler();
    if (!h || !h->m_CurrentPawn || h->m_CurrentPawnIndex < 0 || h->m_CurrentPawnIndex >= 0xFF) return;
    *member = static_cast<uint8_t>(h->m_CurrentPawnIndex);
    char const* t = h->m_CurrentPawn->Tag.GetName();
    *tag = t ? t : "";
}

std::string ViewText(uint8_t member, std::string const& tag) {
    return member == 0xFF ? std::string("no member") : "member " + std::to_string(member) + " (" + tag + ")";
}

bool CharacterStarted(UBioSFPanel* panel) {
    flash::Movie const movie = flash::Movie::Of(panel);
    return movie && movie.Defined("_root.ScreenLayout") && movie.Number("_root.ScreenLayout", -1) == 0;
}

bool WheelStarted(UBioSFPanel* panel) {
    flash::Movie const movie = flash::Movie::Of(panel);
    return movie && movie.Text("_root.squad.arg") == "2";
}

constexpr double kGreyMultiply = 35;
constexpr double kGreyAdd[3] = {64, 70, 74};
constexpr int kWheelElements = 12;
constexpr int kInventoryElement = 0, kSaveElement = 5;
void GreyCopies(UBioSFPanel* wheel) {
    flash::Movie const m = flash::Movie::Of(wheel);
    if (!m) return;
    for (int i = 0; i < kWheelElements; ++i) {
        std::string const el = "_root.buttonManager.aElements." + std::to_string(i);
        std::string const clip = m.Text((el + ".mc._name").c_str());
        if (clip.empty()) continue;
        std::string const orig = "_root." + clip, copy = "_root.mecoop_grey_" + clip;
        bool const want = i != kInventoryElement && i != kSaveElement && !m.Bool((el + ".enabled").c_str());
        bool const has = m.Defined(copy.c_str());
        if (!want) {
            if (has) {
                m.Invoke((copy + ".removeMovieClip").c_str(), nullptr);
                Log("screens: our wheel's grey copy over %s gone (the element enabled again)", clip.c_str());
            }
            continue;
        }
        if (!has) {
            flash::Value depth;
            m.Invoke("_root.getNextHighestDepth", &depth);
            std::string const name = "mecoop_grey_" + clip;
            flash::Value args[2] = {flash::Value(name.c_str()), flash::Value(depth.AsNumber(0))};
            m.Invoke((orig + ".duplicateMovieClip").c_str(), nullptr, args, 2);
            if (!m.Defined(copy.c_str())) {
                std::string const said = "_root.mecoop_greyFailed_" + clip;
                if (!m.Bool(said.c_str())) {
                    m.Set(said.c_str(), flash::Value(true));
                    Log("screens: WARNING our wheel's grey copy over %s couldn't be made: it stays in its enabled look", clip.c_str());
                }
                continue;
            }
            for (char const* h : {"onRollOver", "onRollOut", "onPress", "onRelease", "onReleaseOutside", "onDragOver", "onDragOut", "onEnterFrame"})
                m.Set((copy + "." + h).c_str(), flash::Value());
            bool const extensions = m.Bool("_global.gfxExtensions");
            if (!extensions) m.Set("_global.gfxExtensions", flash::Value(true));
            m.Set((copy + ".hitTestDisable").c_str(), flash::Value(true));
            if (!extensions) m.Set("_global.gfxExtensions", flash::Value());
            flash::Value frame(1), target, color, transform;
            m.Invoke((copy + ".gotoAndStop").c_str(), nullptr, &frame, 1);
            bool tinted = m.Get(copy.c_str(), &target) && !target.IsUndefined();
            if (tinted) m.CreateObject(&color, "Color", &target, 1), m.CreateObject(&transform, "Object", nullptr, 0);
            tinted = tinted && !color.IsUndefined() && !transform.IsUndefined() && m.Set("_root.mecoop_greyColor", color) &&
                     m.Set("_root.mecoop_greyTransform", transform);
            if (tinted) {
                for (char const* c : {"ra", "ga", "ba"}) m.Set((std::string("_root.mecoop_greyTransform.") + c).c_str(), flash::Value(kGreyMultiply));
                m.Set("_root.mecoop_greyTransform.rb", flash::Value(kGreyAdd[0]));
                m.Set("_root.mecoop_greyTransform.gb", flash::Value(kGreyAdd[1]));
                m.Set("_root.mecoop_greyTransform.bb", flash::Value(kGreyAdd[2]));
                m.Set("_root.mecoop_greyTransform.aa", flash::Value(100.0)), m.Set("_root.mecoop_greyTransform.ab", flash::Value(0.0));
                flash::Value arg;
                tinted = m.Get("_root.mecoop_greyTransform", &arg) && m.Invoke("_root.mecoop_greyColor.setTransform", nullptr, &arg, 1);
            }
            m.Set("_root.mecoop_greyColor", flash::Value()), m.Set("_root.mecoop_greyTransform", flash::Value());
            Log("screens: our wheel's grey copy made over %s (its element disabled, its symbol has no disabled art)%s", clip.c_str(),
                tinted ? "" : ": WARNING not tinted");
        }
        std::string const from = orig + ".textMC.textBox.text", to = copy + ".textMC.textBox.text";
        if (m.Defined(from.c_str())) {
            std::string const t = m.Text(from.c_str());
            if (m.Text(to.c_str()) != t) m.Set(to.c_str(), flash::Value(t.c_str()));
        }
        for (char const* p : {"._x", "._y", "._xscale", "._yscale", "._rotation", "._alpha"})
            m.Set((copy + p).c_str(), flash::Value(m.Number((orig + p).c_str(), 0)));
        m.Set((copy + "._visible").c_str(), flash::Value(m.Bool((orig + "._visible").c_str())));
        flash::Value d, o;
        m.Invoke((copy + ".getDepth").c_str(), &d), m.Invoke((orig + ".getDepth").c_str(), &o);
        if (d.AsNumber(0) < o.AsNumber(0)) {
            flash::Value depth;
            m.Invoke("_root.getNextHighestDepth", &depth);
            m.Invoke((copy + ".swapDepths").c_str(), nullptr, &depth, 1);
        }
    }
}

bool InviteButton() {
    return !lockstep::Driven() && net::Hosting();
}

void SetPhotoLabel(flash::Movie const& movie, char const* label) {
    movie.Set("_root.m_srPhotoMode", flash::Value(label));
    movie.Set("_root.PC_Photo.textMC.textBox.text", flash::Value(label));
    movie.Set("_root.Photo.textBoxY.text", flash::Value(label));
    double const offset = movie.Number("_root.fPhotoButtonOffset", 0), width = movie.Number("_root.Photo.textBoxY._width", 0);
    movie.Set("_root.Photo.ButtonY._x", flash::Value(-(offset + width) / 2));
    movie.Set("_root.Photo.textBoxY._x", flash::Value(-(offset + width) / 2 + offset));
}
void InviteLabel(flash::Movie const& movie, bool invite) {
    std::string const label = text::U(text::Id::MenuInvitePlayer);
    if (!invite) {
        std::string const game = movie.Text("_root.mecoop_photoLabel");
        if (game.empty()) return;
        SetPhotoLabel(movie, game.c_str());
        movie.Set("_root.mecoop_photoLabel", flash::Value());
        return Log("screens: our wheel's photo button is the game's again (\"%s\"): we no longer host", game.c_str());
    }
    if (movie.Text("_root.PC_Photo.textMC.textBox.text") == label && movie.Text("_root.Photo.textBoxY.text") == label) return;
    if (movie.Text("_root.mecoop_photoLabel").empty()) {
        std::string const game = movie.Text("_root.PC_Photo.textMC.textBox.text");
        movie.Set("_root.mecoop_photoLabel", flash::Value(game.c_str()));
    }
    SetPhotoLabel(movie, label.c_str());
    Log("screens: our wheel's photo button is Invite Player (\"%s\"): we host", label.c_str());
}

void PhotoOff(UBioSFPanel* wheel) {
    flash::Movie const movie = flash::Movie::Of(wheel);
    double const id = movie.Number("_root.PHOTO", -1);
    if (id < 0) return;
    bool const invite = InviteButton();
    InviteLabel(movie, invite);
    int free = 0;
    net::Hosting(&free);
    bool const want = invite ? free <= 0 : net::HostWithPartner() || net::ClientInSession();
    bool const off = movie.Bool("_root.mecoop_photoOff");
    std::string const element = "_root.buttonManager.aElements." + std::to_string(static_cast<int>(id)) + ".enabled";
    if (want ? off && !movie.Bool(element.c_str()) : !off) return;
    flash::Value args[2] = {flash::Value(id), flash::Value(!want)}, frame(1), result;
    movie.Invoke("_root.buttonManager.setElementEnabled", nullptr, args, 2);
    movie.Invoke("_root.PC_Photo.gotoAndStop", &result, &frame, 1);
    movie.Set("_root.PC_Photo.enabled", flash::Value(!want));
    movie.Set("_root.Photo._alpha", flash::Value(want ? 35.0 : 100.0));
    movie.Set("_root.mecoop_photoOff", flash::Value(want));
    if (invite)
        Log("screens: our wheel's Invite Player %s", want ? "greyed: no player slot is free" : "enabled: a player slot is free");
    else
        Log("screens: our wheel's photo mode button %s", want ? "greyed: photo mode is off in a co-op session" : "enabled again (no session)");
}

void WheelGrey() {
    UBioSFPanel* wheel = Up("MenuBrowser");
    if (!wheel || !WheelStarted(wheel)) return;
    PhotoOff(wheel);
    GreyCopies(wheel);
}

std::string ArgumentsText(std::vector<std::string> const& arguments) {
    std::string out;
    for (std::string const& a : arguments) out += (out.empty() ? "\"" : " \"") + a + "\"";
    return out.empty() ? "none" : out;
}

void ReadCommand(FFrame const* stack, uint8_t* command, std::vector<std::string>* arguments) {
    BYTE const* locals = stack ? stack->Locals : nullptr;
    if (!locals) return;
    *command = locals[0];
    auto const* list = reinterpret_cast<TArray<FString> const*>(locals + 4);
    if (stack->OutParms && stack->OutParms->PropAddr) list = reinterpret_cast<TArray<FString> const*>(stack->OutParms->PropAddr);
    for (unsigned i = 0; i < list->Count() && i < R::kMaxScreenArguments; ++i) {
        FString const& a = list->GetData()[i];
        std::string text = a.Length() ? ToUtf8(std::wstring_view(*a, a.Length())) : std::string();
        if (text.size() > R::kMaxScreenArgument) text.resize(R::kMaxScreenArgument);
        arguments->push_back(std::move(text));
    }
}

Fn WatchedFn(UStruct const* node) {
    for (Watched const& w : g_watched)
        if (node == w.function) return w.fn;
    return Fn::Count;
}

R::MenuCall CallOf(Fn fn) {
    switch (fn) {
        case Fn::ShowSquadGui: return R::MenuCall::ShowSquadGui;
        case Fn::ShowEquipmentGui: return R::MenuCall::ShowEquipmentGui;
        case Fn::TryEnterPhotoMode: return R::MenuCall::TryEnterPhotoMode;
        case Fn::Wheel: return R::MenuCall::Wheel;
        case Fn::SharedIGG: return R::MenuCall::SharedIGG;
        case Fn::ToggleHelmet: return R::MenuCall::ToggleHelmet;
        case Fn::ShowMenuGui: return R::MenuCall::ShowMenuGui;
        case Fn::ShowJournalGui: return R::MenuCall::ShowJournalGui;
        case Fn::ShowCodexGui: return R::MenuCall::ShowCodexGui;
        case Fn::ShowMapGui: return R::MenuCall::ShowMapGui;
        case Fn::QuitBox:
        case Fn::Return:
        case Fn::HideWheel: return R::MenuCall::OwnPageBack;
        case Fn::Inventory: return R::MenuCall::Inventory;
        case Fn::XMods: return R::MenuCall::XMods;
        case Fn::Loot: return R::MenuCall::Loot;
        case Fn::InvSort: return R::MenuCall::InventorySort;
        case Fn::InvJunk: return R::MenuCall::InventoryJunk;
        case Fn::InvBox: return R::MenuCall::InventoryBox;
        case Fn::Shop: return R::MenuCall::Shop;
        case Fn::ShopExt: return R::MenuCall::ShopMovie;
        case Fn::LockerClose: return R::MenuCall::SharedIGG;
        case Fn::Specialization: return R::MenuCall::Specialization;
        default: return R::MenuCall::CharacterRecord;
    }
}

char const* FnName(Fn fn) {
    switch (fn) {
        case Fn::ApplyOrNot: return "ApplyOrNotThenExit";
        case Fn::QuitBox: return "a quit box's answer (ExitConfirm, MainMenuConfirm)";
        case Fn::Return: return "a return to the wheel (ReturnToBrowserWheel, ReturnToPauseMenu)";
        case Fn::LockerClose: return "InventoryIGGOverride.HandleEvent";
        case Fn::HideWheel: return "HideBrowserWheel (the game's own close of its wheel and page: the save screen's when its save ends)";
        default: return R::MenuCallName(CallOf(fn));
    }
}

bool CarriesView(R::MenuCall call) {
    return call == R::MenuCall::CharacterRecord || call == R::MenuCall::SharedIGG || call == R::MenuCall::ToggleHelmet;
}

bool OwnStart(Fn fn, uint8_t command) {
    return (fn == Fn::CharacterRecord && (command == 1 || command == 11)) || (fn == Fn::Wheel && command == 3) ||
           (fn == Fn::Inventory && (command == 1 || command == 19 || command == 8)) || (fn == Fn::XMods && command == 1) ||
           (fn == Fn::Specialization && command == 2);
}

std::string LocksText(uint8_t count, uint16_t bits) {
    std::string out;
    for (unsigned i = 0; i < count; ++i) out += std::string(out.empty() ? "" : " ") + ((bits >> i) & 1 ? "TRUE" : "FALSE");
    return out.empty() ? "none" : out;
}

bool IsLootSelect(std::vector<std::string> const& arguments) {
    return !arguments.empty() && atoi(arguments[0].c_str()) == inventory::kLootView;
}

bool OwnSelectAsked(bool loot) {
    return !inventory::Kept("ask", loot).empty() || std::any_of(g_clicks.batch.begin(), g_clicks.batch.end(), [loot](proto::ScreenCall const& c) {
               return c.call == R::MenuCall::InventoryMovie && c.command == R::kInvSelect && IsLootSelect(c.arguments) == loot;
           });
}

uint32_t SelectionFold(inventory::Selection const& sel) {
    uint32_t h = 2166136261u;
    for (char ch : inventory::SelectionKey(sel)) h = (h ^ static_cast<unsigned char>(ch)) * 16777619u;
    return h ? h : 1;
}

bool g_selectionDue[2] = {};

rec::ItemPlace Record(Call const& c, R::MenuCall call, uint16_t after, uint32_t opener, bool ends) {
    if (R::InventoryCall(call) && !(call == R::MenuCall::InventoryMovie && c.command == R::kInvSelect)) g_selectionDue[0] = g_selectionDue[1] = true;
    R::ScreenCommand item;
    item.screen = R::Screen::CharacterRecord;
    item.call = call, item.command = c.command, item.arguments = c.arguments, item.mode = c.mode == 0xFF ? 0 : c.mode;
    item.opener = opener, item.panels = after, item.ends = ends, item.page = g_host.page;
    if (CarriesView(call) || call == R::MenuCall::View || R::InventoryCall(call)) item.member = c.member, item.memberTag = c.memberTag;
    if (R::InventoryCall(call)) item.slot = c.slot, item.xmodSlot = c.xmodSlot, item.rows = c.rows;
    if (R::ShopCall(call)) item.rows = c.rows;
    if (call == R::MenuCall::LootSection) item.loot = c.loot;
    if (after & R::kMenuShop) item.shopEnd = shop::View(), item.shopStart = c.shopStart.buying != 0xFF ? c.shopStart : item.shopEnd;
    if (call == R::MenuCall::ShopSection) item.shop = c.shop;
    item.talent = c.talent, item.handler = c.handler;
    item.locks = static_cast<uint8_t>(c.locks.size());
    for (size_t i = 0; i < c.locks.size(); ++i)
        if (c.locks[i]) item.lockBits |= static_cast<uint16_t>(1u << i);
    rec::ItemPlace const place = rec::OnScreenCommand(item);
    g_host.panels = after;
    counters::Add("screens: host item", R::MenuCallName(call), "%u %s; %s up", c.command, ArgumentsText(c.arguments).c_str(), PanelsText(after).c_str());
    return place;
}

void HostView() {
    if (!g_host.on || !g_host.viewDue || !Up("CharacterRecord")) return;
    g_host.viewDue = false, g_host.viewed = true;
    Call v;
    ReadView(&v.member, &v.memberTag);
    g_host.viewMember = v.member, g_host.viewTag = v.memberTag;
    Record(v, R::MenuCall::View, FollowedPanels(), 0, false);
    if (g_hostLines++ < 200) Log("screens: the host's character screen started on %s: its view item", ViewText(v.member, v.memberTag).c_str());
}

bool HostLootSection(char const* why) {
    UBioInventory* m = bag::Momentary();
    Call c;
    std::string err;
    if (!m || !bag::Read(m, &c.loot.items, &err) || c.loot.items.size() > R::kMaxLootItems) {
        Log("screens: WARNING our momentary loot at %s can't go as its section (%s): our own divergence", why,
            !m ? "no momentary loot" : err.empty() ? (std::to_string(c.loot.items.size()) + " items, past the item's " + std::to_string(R::kMaxLootItems)).c_str() : err.c_str());
        net::DivergedHere("our momentary loot under a shared loot screen couldn't be sent");
        return false;
    }
    c.loot.credits = m->m_nResourceCredits, c.loot.grenades = m->m_nResourceGrenades, c.loot.medigel = m->m_fResourceMedigel, c.loot.salvage = m->m_fResourceSalvage;
    c.loot.cacheNormal = m->m_fNormalRandom2, c.loot.cacheUseLast = m->m_bUseLast ? 1 : 0;
    Record(c, R::MenuCall::LootSection, MenuPanels(), 0, false);
    if (g_invHostLines++ < 200)
        Log("screens: the host's momentary loot at %s (%s; credits %d, grenades %d, medi-gel %.0f, omni-gel %.0f; its treasure cache %.9g, %u): its section, an item",
            why, bag::Text(c.loot.items).c_str(), c.loot.credits, c.loot.grenades, c.loot.medigel, c.loot.salvage, c.loot.cacheNormal, c.loot.cacheUseLast);
    return true;
}

void HostLootOpener() {
    if (!g_lootDue.on) return;
    LootDue const due = std::exchange(g_lootDue, {});
    uint32_t world = 0, pass = 0;
    bool inPass = false;
    if (lockstep::Driven() || !rec::Position(&world, &pass, &inPass)) return;
    uint8_t const list = inventory::ScriptLootList();
    char const* why = world != due.world         ? "our Kismet world changed since its pass"
                      : g_host.on                ? "a followed menu of ours is up already"
                      : !inventory::ScriptLoot() ? "it is gone"
                      : list == 0xFF             ? "it shows another list than the momentary or the pending loot"
                                                 : nullptr;
    if (why) {
        Log("screens: WARNING the loot screen our pass %u of world %u opened can't be followed (%s): no opener item, our own divergence", due.pass,
            due.world, why);
        net::DivergedHere("a loot screen our pass opened couldn't be followed");
        return;
    }
    if (std::exchange(g_lootUnfollow, false))
        return Log("screens: test: the loot screen our pass %u of world %u opened gets no opener item (a plant): player 2's replayed screen waits for one",
                   due.pass, due.world);
    net::HostProgressionCompare();
    g_host = {};
    g_host.on = true, g_host.world = world, g_host.pass = due.pass, g_host.opener = NextOpener(world);
    Call c;
    c.command = list;
    Record(c, R::MenuCall::LootScreen, MenuPanels(), g_host.opener, false);
    if (g_invHostLines++ < 200)
        Log("screens: the host's loot screen opened by its pass %u (opener %u of world %u, %s): followed, %s up", due.pass, g_host.opener, world,
            list == R::kLootMomentary ? "its momentary loot" : "the pending loot", PanelsText(MenuPanels()).c_str());
    if (list == R::kLootMomentary) HostLootSection("its opening");
}

bool HostShopSection(char const* why) {
    Call c;
    std::string err;
    if (!shop::ReadSection(&c.shop, &err)) {
        Log("screens: WARNING our shop at %s can't go as its section (%s): our own divergence", why, err.c_str());
        net::DivergedHere("our shop under a shared shop screen couldn't be sent");
        return false;
    }
    Record(c, R::MenuCall::ShopSection, MenuPanels(), 0, false);
    if (g_invHostLines++ < 200)
        Log("screens: the host's shop at %s (%s: %zu, %zu, %zu items, %zu bought back, sort %u, factors %.3f %.3f): its section, an item", why, c.shop.shop.c_str(),
            c.shop.lists[0].size(), c.shop.lists[1].size(), c.shop.lists[2].size(), c.shop.buyback.size(), c.shop.sort, c.shop.buyFactor, c.shop.sellFactor);
    return true;
}

void HostShopOpener() {
    if (!g_shopDue.on) return;
    ShopDue const due = std::exchange(g_shopDue, {});
    uint32_t world = 0, pass = 0;
    bool inPass = false;
    if (lockstep::Driven() || !rec::Position(&world, &pass, &inPass)) return;
    char const* why = world != due.world       ? "our Kismet world changed since its pass"
                      : g_host.on              ? "a followed menu of ours is up already"
                      : !shop::HandlerReady()  ? "it is gone"
                                               : nullptr;
    if (why) {
        Log("screens: WARNING the shop our pass %u of world %u opened can't be followed (%s): no opener item, our own divergence", due.pass, due.world, why);
        net::DivergedHere("a shop our pass opened couldn't be followed");
        return;
    }
    if (std::exchange(g_shopUnfollow, false))
        return Log("screens: test: the shop our pass %u of world %u opened gets no opener item (a plant): player 2's replayed shop waits for one", due.pass,
                   due.world);
    net::HostProgressionCompare();
    g_host = {};
    g_host.on = true, g_host.world = world, g_host.pass = due.pass, g_host.opener = NextOpener(world);
    g_hostShopStarted = false, g_shopMovieCall = {};
    Call c;
    Record(c, R::MenuCall::ShopScreen, MenuPanels(), g_host.opener, false);
    if (g_invHostLines++ < 200)
        Log("screens: the host's shop opened by its pass %u (opener %u of world %u, %s): followed, %s up; its view %s", due.pass, g_host.opener, world,
            shop::ShopPath().c_str(), PanelsText(MenuPanels()).c_str(), shop::ViewText(shop::View()).c_str());
    HostShopSection("its opening");
}

void HostLockerOpener() {
    if (!g_lockerDue.on) return;
    LockerDue const due = std::exchange(g_lockerDue, {});
    uint32_t world = 0, pass = 0;
    bool inPass = false;
    if (lockstep::Driven() || !rec::Position(&world, &pass, &inPass)) return;
    std::string const tag = inventory::LockerTag();
    char const* why = world != due.world               ? "our Kismet world changed since its pass"
                      : g_host.on                      ? "a followed menu of ours is up already"
                      : !inventory::Locker()           ? "it is gone"
                      : tag.size() > R::kMaxScreenArgument ? "its member's tag is past an argument's length"
                                                       : nullptr;
    if (why) {
        Log("screens: WARNING the crew locker our pass %u of world %u opened can't be followed (%s): no opener item, our own divergence", due.pass, due.world, why);
        net::DivergedHere("a crew locker our pass opened couldn't be followed");
        return;
    }
    if (std::exchange(g_lockerUnfollow, false))
        return Log("screens: test: the crew locker our pass %u of world %u opened gets no opener item (a plant): player 2's replayed locker waits for one",
                   due.pass, due.world);
    net::HostProgressionCompare();
    g_host = {};
    g_host.on = true, g_host.world = world, g_host.pass = due.pass, g_host.opener = NextOpener(world);
    Call c;
    c.arguments.push_back(tag);
    Record(c, R::MenuCall::LockerScreen, MenuPanels(), g_host.opener, false);
    if (g_invHostLines++ < 200)
        Log("screens: the host's crew locker opened by its pass %u (opener %u of world %u, its member %s): followed, %s up", due.pass, g_host.opener, world,
            tag.c_str(), PanelsText(MenuPanels()).c_str());
}

void HostSpecializationOpener() {
    if (!g_specDue.on) return;
    SpecDue const due = std::exchange(g_specDue, {});
    uint32_t world = 0, pass = 0;
    bool inPass = false;
    if (lockstep::Driven() || !rec::Position(&world, &pass, &inPass)) return;
    char const* why = world != due.world           ? "our Kismet world changed since its pass"
                      : g_host.on                  ? "a followed menu of ours is up already"
                      : !specialization::Ready()   ? "it is gone"
                                                   : nullptr;
    if (why) {
        Log("screens: WARNING the specialization screen our pass %u of world %u opened can't be followed (%s): no opener item, our own divergence", due.pass,
            due.world, why);
        net::DivergedHere("a specialization screen our pass opened couldn't be followed");
        return;
    }
    if (std::exchange(g_specUnfollow, false))
        return Log("screens: test: the specialization screen our pass %u of world %u opened gets no opener item (a plant): player 2's replayed screen waits "
                   "for one",
                   due.pass, due.world);
    net::HostProgressionCompare();
    g_host = {};
    g_host.on = true, g_host.world = world, g_host.pass = due.pass, g_host.opener = NextOpener(world);
    Call c;
    rec::ItemPlace const place = Record(c, R::MenuCall::SpecializationScreen, MenuPanels(), g_host.opener, false);
    g_specKey = {};
    if (place.recorded) g_specKey = {true, {proto::AgreeBoxKind::Specialization, static_cast<uint8_t>(place.world), place.gap, place.index}};
    if (g_invHostLines++ < 200)
        Log("screens: the host's specialization screen opened by its pass %u (opener %u of world %u, %s; its key %u/%u/%u): followed, %s up", due.pass,
            g_host.opener, world, specialization::Text().c_str(), place.world, place.gap, place.index, PanelsText(MenuPanels()).c_str());
}

void HostSpecializationChoice(Call c, uint16_t after) {
    c.arguments.resize(1);
    c.arguments.push_back(std::to_string(specialization::ShepardBonus()));
    Record(c, R::MenuCall::Specialization, after, 0, false);
    counters::Add("screens: the host's specialization choice", {}, "option %s, Shepard's bonus id %s; %s up", c.arguments[0].c_str(), c.arguments[1].c_str(),
                  PanelsText(after).c_str());
    Log("screens: the host's specialization choice %s on its followed screen: Shepard's bonus id %s after it, %s up%s", c.arguments[0].c_str(),
        c.arguments[1].c_str(), PanelsText(after).c_str(), after ? "" : ": the follow ends");
    if (!after) FollowEnds(), g_specKey = {};
}

void NotFollowed(Call const& c) {
    if (std::exchange(g_host.unfollowed, true)) return;
    Log("screens: WARNING the host's %s command %u (%s) on its followed character screen isn't one we follow: our own divergence", FnName(c.fn), c.command,
        ArgumentsText(c.arguments).c_str());
    net::DivergedHere("the host's call on its followed character screen isn't one we follow");
}

void HostOwnPageCall(Call const& c) {
    bool const box = g_host.page == R::kOwnPageExitBox || g_host.page == R::kOwnPageMainMenuBox;
    if (c.fn == Fn::Wheel && (c.command == kWheelTitleMenu || c.command == kWheelLauncher)) {
        Record(c, R::MenuCall::Wheel, MenuPanels(), 0, true);
        FollowEnds();
        if (g_hostLines++ < 200) Log("screens: the host's wheel's %u (its quit box's yes): the follow ends, the host leaves the session next", c.command);
        return;
    }
    if (c.fn == Fn::QuitBox && c.command) return void(g_host.boxYes = box);
    bool const wheel = Up("MenuBrowser") != nullptr;
    bool const invite = g_host.page == R::kOwnPageInvite;
    bool const back = wheel && (box ? c.fn == Fn::QuitBox || !QuitBoxUp() : invite ? !menu::InviteUp() : !OwnPageUp());
    if (back) {
        uint8_t const was = std::exchange(g_host.page, R::kNoOwnPage);
        Call b = c;
        b.command = 0, b.arguments.clear();
        Record(b, R::MenuCall::OwnPageBack, MenuPanels(), 0, false);
        if (g_hostLines++ < 200)
            Log("screens: the host back on its wheel from its own %s (%s): an item, player 2's copy takes input again", PageText(was).c_str(), FnName(c.fn));
        return;
    }
    if (!wheel && !OwnPageUp() && !(invite && menu::InviteUp())) {
        g_host.page = R::kNoOwnPage;
        Record(c, CallOf(c.fn), FollowedPanels(), 0, true);
        FollowEnds();
        Log("screens: the host's %s left neither its own page nor its wheel up: the follow ends", FnName(c.fn));
    }
}

void HostCallEnded(Call const& c) {
    uint32_t world = 0, pass = 0;
    bool inPass = false;
    if (lockstep::Driven() || !rec::Position(&world, &pass, &inPass)) {
        g_host = {};
        return;
    }
    if (c.blocked) {
        if (g_hostLines++ < 200) Log("screens: the host's %s(%u) refused by us on its followed screen: no item", FnName(c.fn), c.command);
        return;
    }
    if (c.fn == Fn::ShowMenuGui) {
        uint16_t const now = FollowedPanels();
        if (!g_host.on && (now & R::kMenuWheel) && !(c.before & R::kMenuWheel)) {
            g_host = {};
            g_host.on = true, g_host.world = world, g_host.pass = pass, g_host.opener = NextOpener(world);
            Record(c, R::MenuCall::ShowMenuGui, MenuPanels(), g_host.opener, false);
            if (g_hostLines++ < 200)
                Log("screens: the host's wheel opened by its ShowMenuGui on its mode %u (opener %u of world %u, after pass %u): followed", c.mode, g_host.opener, world, pass);
            return;
        }
        if (now == c.before) {
            if (g_hostLines++ < 200) Log("screens: the host's ShowMenuGui on its mode %u brought nothing up (its CanPause, or its wheel up already): no item", c.mode);
            return;
        }
        if (g_host.on) return NotFollowed(c);
        return;
    }
    if ((c.fn == Fn::Shop || c.fn == Fn::ShopExt) && (g_shopMovieCall.depth > 0 || g_rebuild.running)) return;
    uint16_t const after = MenuPanels();
    uint16_t brings = c.fn == Fn::ShowSquadGui && c.command        ? R::kMenuCharacterRecord
                     : c.fn == Fn::ShowEquipmentGui && c.command   ? R::kMenuInventory
                     : c.fn == Fn::Wheel && c.command == kWheelPage ? c.page
                                                                     : 0;
    for (ReadingPage const& r : kReadingPages)
        if (c.fn == r.keyFn && c.command) brings = r.panel;
    if (brings && (after & brings) && !(c.before & brings)) {
        if (brings == R::kMenuCharacterRecord || brings == R::kMenuInventory) net::HostProgressionCompare();
        bool const first = !g_host.on;
        if (first) g_host = {};
        g_host.on = true, g_host.world = world, g_host.pass = pass, g_host.opener = NextOpener(world), g_host.viewDue = false, g_host.viewed = false;
        g_host.page = R::kNoOwnPage, g_host.readingViewDue = 0;
        Record(c, CallOf(c.fn), after, g_host.opener, false);
        if (g_hostLines++ < 200)
            Log("screens: the host's %s opened by %s (opener %u of world %u, after pass %u%s): followed, %s up",
                ReadingOf(brings) ? ReadingOf(brings)->word : brings == R::kMenuInventory ? "inventory" : "character screen",
                FnName(c.fn), g_host.opener, world, pass, first ? "" : ", from its followed wheel", PanelsText(after).c_str());
        return;
    }
    if (!g_host.on) return;
    if (g_host.page != R::kNoOwnPage) return HostOwnPageCall(c);
    bool ends = false;
    switch (c.fn) {
        case Fn::ShowSquadGui:
        case Fn::ShowEquipmentGui:
        case Fn::ShowJournalGui:
        case Fn::ShowCodexGui:
        case Fn::ShowMapGui:
            if (after == c.before) {
                if (g_hostLines++ < 200)
                    Log("screens: the host's %s(%u) on its followed screen did nothing (its own tests): no item", FnName(c.fn), c.command);
                return;
            }
            break;
        case Fn::QuitBox:
        case Fn::Return:
            if (after == c.before) return;
            return NotFollowed(c);
        case Fn::HideWheel: return;
        case Fn::TryEnterPhotoMode: ends = true; break;
        case Fn::Wheel:
            if (c.command == kWheelStart) return;
            if (c.command == kWheelClose) break;
            if (c.command == kWheelPage && c.page) break;
            if (uint8_t const page = OwnPageOf(c.command, c.arguments); page != R::kNoOwnPage) {
                bool const box = page == R::kOwnPageExitBox || page == R::kOwnPageMainMenuBox;
                if (box ? !QuitBoxUp() : (!OwnPageUp() || Up("MenuBrowser"))) {
                    if (g_hostLines++ < 200) Log("screens: the host's wheel's %u (%s) opened nothing: no item", c.command, PageText(page).c_str());
                    return;
                }
                g_host.page = page, g_host.boxYes = false;
                Record(c, R::MenuCall::Wheel, MenuPanels(), 0, false);
                if (g_hostLines++ < 200)
                    Log("screens: the host in its own %s (its wheel's %u): an item, player 2's copy waits on the wheel, taking no input",
                        PageText(page).c_str(), c.command);
                return;
            }
            ends = true;
            break;
        case Fn::CharacterRecord:
            if (c.command == 1) g_host.viewDue = true, g_host.viewed = false;
            if (c.command == 1 || c.command == 11) return;
            break;
        case Fn::SharedIGG: break;
        case Fn::LockerClose: break;
        case Fn::Inventory:
        case Fn::XMods:
            if (OwnStart(c.fn, c.command)) return void(g_host.panels = MenuPanels());
            break;
        case Fn::Loot:
        case Fn::InvSort:
        case Fn::InvJunk:
        case Fn::InvBox:
            break;
        case Fn::ToggleHelmet:
            if (c.handler == 0xFF) return NotFollowed(c);
            break;
        case Fn::Shop:
            if (c.command == 2) g_hostShopStarted = true;
            break;
        case Fn::ShopExt: return NotFollowed(c);
        case Fn::Specialization:
            if (c.command != 1) return;
            return HostSpecializationChoice(c, after);
        default: return NotFollowed(c);
    }
    if (c.lockOverflow)
        Log("screens: WARNING the host's %s(%u) took more than %zu input lock answers: the rest not carried", FnName(c.fn), c.command, R::kMaxMenuLocks);
    Record(c, CallOf(c.fn), after, 0, ends);
    bool const over = ends || !after;
    uint16_t bits = 0;
    for (size_t i = 0; i < c.locks.size(); ++i) bits |= c.locks[i] ? static_cast<uint16_t>(1u << i) : 0;
    std::string const view = R::InventoryCall(CallOf(c.fn)) ? inventory::ViewText({c.member, c.memberTag, c.slot, c.xmodSlot}) + ", rows " + inventory::RowsText(c.rows)
                             : CarriesView(CallOf(c.fn))     ? ViewText(c.member, c.memberTag)
                             : c.fn == Fn::Shop              ? "the shop's " + shop::ViewText(c.shopStart) + ", now " + shop::ViewText(shop::View())
                                                             : std::string("its menu");
    if (g_hostLines++ < 200)
        Log("screens: the host's %s(%u%s%s) on its followed screen on %s: %s up after it, talent %d, lock answers %s%s", FnName(c.fn), c.command,
            c.arguments.empty() ? "" : ", ", c.arguments.empty() ? "" : ArgumentsText(c.arguments).c_str(), view.c_str(), PanelsText(after).c_str(), c.talent,
            LocksText(static_cast<uint8_t>(c.locks.size()), bits).c_str(), ends ? ": unfollowed, the follow ends" : over ? ": the follow ends" : "");
    if (over) FollowEnds();
}

void Share(UBioSFPanel* panel, uilock::Catch const& keep) {
    if (!panel) return;
    uilock::MarkShared(panel, keep);
    for (CopyMark const& m : g_ourMarks)
        if (m.panel.Is(panel)) return;
    char const* tag = panel->nmTag.GetName();
    g_ourMarks.push_back({ObjRef<UBioSFPanel>(panel), tag ? tag : "?"});
}

void Mark(uint16_t panels) {
    if (UBioSFPanel* w = (panels & R::kMenuWheel) ? Up("MenuBrowser") : nullptr) Share(w, kClientWheelCatch);
    if (UBioSFPanel* c = (panels & R::kMenuCharacterRecord) ? Up("CharacterRecord") : nullptr) Share(c, kScreenCatch);
    for (ReadingPage const& r : kReadingPages)
        if (UBioSFPanel* page = (panels & r.panel) ? Up(r.tag) : nullptr) Share(page, uilock::Catch{});
    if (UBioSFPanel* i = (panels & R::kMenuInventory) ? inventory::Panel() : nullptr) Share(i, uilock::Catch{});
    if (UBioSFPanel* l = (panels & R::kMenuLoot) ? inventory::LootPanel() : nullptr) Share(l, uilock::Catch{});
    if (UBioSFPanel* b = (panels & R::kMenuBox) ? inventory::BoxPanel() : nullptr) Share(b, kInvBoxCatch);
    if (UBioSFPanel* sp = (panels & R::kMenuShop) ? shop::Panel() : nullptr) Share(sp, uilock::Catch{});
    if (UBioSFPanel* sp = (panels & R::kMenuSpecialization) ? specialization::Panel() : nullptr) Share(sp, uilock::Catch{});
}

std::string TakeOurEnds() {
    std::string unowned;
    std::erase_if(g_ourMarks, [&](CopyMark const& m) {
        if (uilock::IsShared(m.panel.Held())) return false;
        uilock::End end{};
        if (!uilock::TakeEnd(m.panel.Raw(), &end)) {
            Log("screens: WARNING our copy's %s: its mark ended with no end kept (a read our frame starts missed)", m.tag.c_str());
        } else if (end == uilock::End::Unowned) {
            Log("screens: WARNING our copy's %s went with no decision of the host's (%s): a divergence", m.tag.c_str(), msgbox::BoxesText().c_str());
            if (unowned.empty()) unowned = m.tag;
        } else if (g_ourLines++ < 200) {
            Log("screens: our copy's %s went: %s", m.tag.c_str(), uilock::EndName(end));
        }
        return true;
    });
    return unowned;
}

void CallHandleEvent(UBioSFHandler* h, uint8_t command, std::vector<std::string> const& arguments) {
    UBioSFHandler_SharedIGG_execHandleEvent_Parms parms{};
    parms.nCommand = command;
    for (std::string const& a : arguments) parms.lstArguments.Add(FString(FromUtf8(a).c_str()));
    CallFunction(h, L"HandleEvent", &parms, true);
}

void RunHandleEvent(UBioSFHandler* h, uint8_t command, std::vector<std::string> const& arguments) {
    Apply apply;
    CallHandleEvent(h, command, arguments);
}

bool NoticeBox(msgbox::Box* out) {
    ABioWorldInfo* w = BioWorld();
    UObject* notifier = w ? w->EventNotifier : nullptr;
    return notifier && msgbox::Find([&](UObject* object, char const* function) { return object == notifier && !strcmp(function, "OnTalentNoticeInput"); }, out);
}

bool NoticePending() {
    ABioWorldInfo* w = BioWorld();
    UBioSFHandler_PCCharacterRecord* h = ScreenHandler();
    if (!w || !w->EventNotifier || !h || !h->m_CurrentPawn) return false;
    UBioEventNotifier_execPendingTalentNotify_Parms p{};
    p.oCharacter = h->m_CurrentPawn;
    CallFunction(w->EventNotifier, L"PendingTalentNotify", &p, true);
    return p.ReturnValue != 0;
}

void ShowMember() {
    UBioSFPanel* screen = Up("CharacterRecord");
    UBioSFHandler_PCCharacterRecord* h = ScreenHandler();
    if (!screen || !h || !h->m_CurrentPawn) return;
    flash::Movie const movie = flash::Movie::Of(screen);
    flash::Value index(h->m_CurrentPawnIndex), result;
    ++g_applying;
    if (movie) movie.Invoke("InitializeTeamList", &result, &index, 1);
    --g_applying;
}

UBioSFPanel* BoxToClose(bool any) {
    if (!inventory::BoxPanel(any)) return nullptr;
    std::vector<UBioSFPanel*> const boxes = flash::Panels("MessageBox");
    for (auto it = boxes.rbegin(); it != boxes.rend(); ++it)
        if (*it && !(*it)->bToBeRemoved && !kismetbox::StepBox(*it) && (any || inventory::BoxKind(*it) != R::kInvBoxes)) return *it;
    return nullptr;
}

void CloseBoxes(bool any, char const* over) {
    for (int i = 0; i < 8; ++i) {
        UBioSFPanel* box = BoxToClose(any);
        if (!box) break;
        msgbox::Dismiss(box, over);
    }
    if (BoxToClose(any)) Log("screens: WARNING a box still up over %s after 8 closes of its own: %s", over, msgbox::BoxesText().c_str());
    for (UBioSFPanel* p : flash::Panels("MessageBox"))
        if (p && !p->bToBeRemoved && kismetbox::StepBox(p))
            Log("screens: WARNING a Kismet step's box is up over %s at our closer: left up for the host's answer (%s)", over, msgbox::BoxesText().c_str());
}

void CloseOurs(char const* why) {
    UMassEffectGuiManager* gui = Gui();
    uint16_t const before = FollowedPanels();
    {
        Apply apply;
        areamap::CloseBox(why);
        tutorialbox::CloseCopy(why);
    }
    if (!gui || !before) return;
    Apply apply;
    msgbox::Box box;
    for (int i = 0; i < 8 && NoticeBox(&box); ++i) msgbox::Press(box.handler, msgbox::kA);
    if (Up("CharacterRecord")) {
        UBioSFHandler_PCCharacterRecord* h = ScreenHandler();
        if (h && h->m_TalentContainer) RunHandleEvent(h, 12, {});
        if (UBioSFPanel* still = Up("CharacterRecord")) {
            UMassEffectGuiManager_eventHidePauseMenu_Parms p{};
            p.oCurrentPanel = still;
            CallFunction(gui, L"HidePauseMenu", &p, true);
        }
    }
    if (UBioSFPanel* inv = inventory::Panel()) {
        bool const locker = inventory::Locker() == inv;
        CloseBoxes(true, "our copy of the host's inventory");
        if (UBioSFPanel* loot = inventory::LootPanel()) flash::ClosePanel(loot);
        if (locker) {
            unsigned char parms[16] = {};
            CallFunction(gui, L"HideInventoryScreen", parms, true);
        } else {
            UMassEffectGuiManager_eventHidePauseMenu_Parms p{};
            p.oCurrentPanel = inv;
            CallFunction(gui, L"HidePauseMenu", &p, true);
        }
    }
    if (inventory::ScriptLoot()) {
        CloseBoxes(true, "our copy of the host's loot screen");
        unsigned char parms[16] = {};
        CallFunction(gui, L"HideLootGui", parms, true);
    }
    if (UBioSFPanel* sp = shop::Panel()) {
        CloseBoxes(true, "our copy of the host's shop");
        if (UBioSFHandler_Shop* h = shop::Handler()) {
            UBioSFHandler_Shop_execShutDown_Parms p{};
            CallFunction(h, L"ShutDown", &p, true);
        }
        if (shop::Panel() == sp) flash::ClosePanel(sp);
    }
    if (specialization::Panel()) {
        unsigned char parms[16] = {};
        CallFunction(gui, L"HideSpecializationGui", parms, true);
    }
    for (ReadingPage const& r : kReadingPages)
        if (UBioSFPanel* page = Up(r.tag)) {
            UMassEffectGuiManager_eventHidePauseMenu_Parms p{};
            p.oCurrentPanel = page;
            CallFunction(gui, L"HidePauseMenu", &p, true);
        }
    if (Up("MenuBrowser")) {
        UMassEffectGuiManager_eventHideBrowserWheel_Parms p{};
        p.bUnpauseSound = 1;
        CallFunction(gui, L"HideBrowserWheel", &p, true);
    }
    Log("screens: our copy of the host's followed menu closed by our own closer (%s): %s up before, %s after", why, PanelsText(before).c_str(),
        PanelsText(FollowedPanels()).c_str());
}

void OursDiverged(char const* why) {
    Log("screens: WARNING %s (our panels %s)", why, PanelsText(FollowedPanels()).c_str());
    net::Diverged(why);
    if (lockstep::Driven() && g_specKey.valid) agree::BoxMissing(g_specKey.key, why), g_specKey = {};
    tutorialbox::CopyMissing(why);
    CloseOurs("the games went apart");
    g_our.on = false, g_our.panels = 0, g_our.state = kismetbox::Copy::Missing;
}

UBioSFPanel* OwnPage() {
    UBioSFManager* m = flash::Manager();
    UBioSFPanel* const locker = inventory::Locker();
    for (unsigned i = 0; m && i < m->m_lstPanels.Count(); ++i)
        if (UBioSFPanel* p = m->m_lstPanels.GetData()[i]; p && !p->bToBeRemoved && p != locker && LastHandler(p, kSharedId)) return p;
    return nullptr;
}

bool CloseOwnMenu(uint32_t opener, char const* where, OpenedNote const& note = kOwnClosedNote) {
    UMassEffectGuiManager* gui = Gui();
    if (!lockstep::Driven() || g_our.on || g_applying || !gui) return false;
    uilock::Owned owned("player 2's own menu closed at the host's opener");
    char const* const menu = net::CloseOurMenu("the host's opener");
    UBioSFPanel* const first = OwnPage();
    if (!first && !Up("MenuBrowser")) {
        if (!menu) return false;
        Event(note.Line());
        Log("screens: player 2's own %s open at the host's opener %u (%s): closed by the game's own exit", menu, opener, where);
        return true;
    }
    std::string closed;
    int const modeBefore = CurrentModeIndex();
    if (first && first == inventory::Panel()) CloseBoxes(false, "player 2's own inventory");
    for (int i = 0; i < 4; ++i) {
        UBioSFPanel* p = i ? OwnPage() : first;
        if (!p) break;
        char const* tag = p->nmTag.GetName();
        closed += std::string(closed.empty() ? "" : ", ") + "its " + (tag ? tag : "?");
        UMassEffectGuiManager_eventHidePauseMenu_Parms hp{};
        hp.oCurrentPanel = p;
        CallFunction(gui, L"HidePauseMenu", &hp, true);
    }
    if (Up("MenuBrowser")) {
        UMassEffectGuiManager_eventHideBrowserWheel_Parms hw{};
        hw.bUnpauseSound = 1;
        CallFunction(gui, L"HideBrowserWheel", &hw, true);
        closed += std::string(closed.empty() ? "" : ", ") + "its wheel";
    }
    Event(note.Line());
    APlayerController* pc = LocalPlayerController();
    Log("screens: player 2's own menu up at the host's opener %u (%s): %s closed by our own closer (mode %d -> %d, players-only %d, %s up after)",
        opener, where, closed.c_str(), modeBefore, CurrentModeIndex(), pc && pc->WorldInfo ? pc->WorldInfo->bPlayersOnly : -1, PanelsText(FollowedPanels()).c_str());
    return true;
}

void FocusGuard(uint32_t opener) {
    ABioWorldInfo* w = BioWorld();
    UMassEffectGuiManager* gui = Gui();
    if (!w || !gui || !w->m_bPausedByFocusLoss || !gui->m_bGameWasPaused || lockstep::PlayersOnlyByReplay()) return;
    gui->m_bGameWasPaused = 0, w->m_bPausedByFocusLoss = 0;
    Log("screens: our opener %u ran with our players-only the focus loss's alone: the wheel's saved players-only (m_bGameWasPaused) and the "
        "focus pause's flag cleared, so the copy holds our world and its close doesn't restore the pause (the game's own flaw: open.md)",
        opener);
}

char const* RefusedBy() {
    USFXGameModeBase* mode = ModeAt(CurrentModeIndex());
    if (!mode) return "we have no game mode";
    USFXGameModeBase_execCanPause_Parms p{};
    CallFunction(mode, L"CanPause", &p, true);
    if (!p.ReturnValue) return "our CanPause refused our opener";
    if (Up("MessageBox")) return "a box of ours was up at our opener";
    return nullptr;
}

template <class F>
char const* RunItem(R::ScreenCommand const& item, F&& call) {
    Run run;
    run.item = &item;
    Run* const outer = std::exchange(g_run, &run);
    int32_t* const rankOuter = std::exchange(g_rankInto, &run.talent);
    call();
    g_run = outer, g_rankInto = rankOuter;
    if (run.locks != item.locks) {
        Log("screens: WARNING our run of the host's %s(%u) took %u input lock answers, the host's call %u (%s)", R::MenuCallName(item.call), item.command, run.locks,
            item.locks, LocksText(item.locks, item.lockBits).c_str());
        return "our run of the host's call took other input lock answers than the host's";
    }
    if (run.talent != item.talent) {
        Log("screens: WARNING our run of the host's %s(%u, %s) changed talent %d first, the host's call talent %d (-1: none)", R::MenuCallName(item.call), item.command,
            ArgumentsText(item.arguments).c_str(), run.talent, item.talent);
        return "our run of the host's call changed another talent's rank than the host's";
    }
    return nullptr;
}

char const* BeforeCall(R::ScreenCommand const& item) {
    if ((item.panels & R::kMenuShop) && g_shopOurs.started && item.shopStart.buying != 0xFF && shop::HandlerReady()) {
        R::ShopView const v = shop::View();
        if (v.buying != item.shopStart.buying || v.slot != item.shopStart.slot || v.sort != item.shopStart.sort || !shop::SameRow(v.row, item.shopStart.row)) {
            Log("screens: WARNING the host's %s(%u) came on its shop's %s, ours shows %s", R::MenuCallName(item.call), item.command, shop::ViewText(item.shopStart).c_str(),
                shop::ViewText(v).c_str());
            return "our copy of the host's shop shows another view than the host's at its call";
        }
    }
    if (R::InventoryCall(item.call)) {
        if (item.member == 0xFF) return nullptr;
        inventory::View const v = inventory::ReadView();
        if (inventory::SameView(v, item.member, item.memberTag, item.slot, item.xmodSlot)) return nullptr;
        Log("screens: WARNING the host's %s(%u) came on its inventory's %s, ours shows %s", R::MenuCallName(item.call), item.command,
            inventory::ViewText({item.member, item.memberTag, item.slot, item.xmodSlot}).c_str(), inventory::ViewText(v).c_str());
        return "our copy of the host's inventory shows another view than the host's at its call";
    }
    if (!CarriesView(item.call)) return nullptr;
    uint8_t member = 0xFF;
    std::string tag;
    ReadView(&member, &tag);
    if (member == item.member && tag == item.memberTag) return nullptr;
    Log("screens: WARNING the host's %s(%u) came on its screen's %s, ours shows %s", R::MenuCallName(item.call), item.command,
        ViewText(item.member, item.memberTag).c_str(), ViewText(member, tag).c_str());
    return "our copy of the host's character screen shows another member than the host's at its call";
}

char const* RunView(R::ScreenCommand const& item) {
    uint8_t member = 0xFF;
    std::string tag;
    ReadView(&member, &tag);
    if (member == item.member && tag == item.memberTag) {
        if (g_ourLines++ < 200) Log("screens: the host's character screen view (%s): ours started on it too", ViewText(item.member, item.memberTag).c_str());
        return nullptr;
    }
    UBioSFHandler_PCCharacterRecord* h = ScreenHandler();
    if (!h || item.member == 0xFF) return "our copy of the host's character screen has no handler or member for the host's view";
    RunHandleEvent(h, 9, {std::to_string(item.member)});
    ShowMember();
    std::string was = ViewText(member, tag);
    ReadView(&member, &tag);
    Log("screens: the host's character screen view (%s): ours started on %s, set to the host's by our own member change (%s now)",
        ViewText(item.member, item.memberTag).c_str(), was.c_str(), ViewText(member, tag).c_str());
    return member == item.member && tag == item.memberTag ? nullptr : "our copy of the host's character screen can't show the host's member";
}

char const* RunNotice(R::ScreenCommand const& item) {
    msgbox::Box box;
    if (!NoticeBox(&box)) return "the host answered its talent notice, and no talent notice of ours is up";
    msgbox::Press(box.handler, item.command == msgbox::kB ? msgbox::kB : msgbox::kA);
    if (g_ourLines++ < 200)
        Log("screens: the host's answer %s to its talent notice: ours pressed with it (%s)", item.command == msgbox::kB ? "B" : "A",
            NoticeBox(nullptr) ? "another notice of ours up" : "none of ours up after it");
    return nullptr;
}

char const* ApplyLootSection(R::LootSection const& host, uint32_t gap) {
    return ApplyListSection(bag::Momentary(), "momentary loot", host, gap);
}

}

char const* ApplyListSection(UBioInventory* m, char const* what, R::LootSection const& host, uint32_t gap) {
    if (!m) return "we have no such list";
    bag::List before;
    std::string err;
    bag::Read(m, &before, &err);
    bag::Done d;
    std::string const failed = bag::Reconcile(m, host.items, &d);
    bool const resources = m->m_nResourceCredits != host.credits || m->m_nResourceGrenades != host.grenades || m->m_fResourceMedigel != host.medigel ||
                           m->m_fResourceSalvage != host.salvage;
    m->m_nResourceCredits = host.credits, m->m_nResourceGrenades = host.grenades, m->m_fResourceMedigel = host.medigel, m->m_fResourceSalvage = host.salvage;
    m->m_fNormalRandom2 = host.cacheNormal, m->m_bUseLast = host.cacheUseLast ? 1 : 0;
    bool const same = failed.empty() && bag::Same(m, host.items);
    bool const changed = d.fixed || d.made || d.removed || d.added || d.reordered || resources;
    counters::Add(m == bag::Momentary() ? "screens: loot section" : "screens: crate section", changed ? "written" : "equal", "%zu items at gap %u: %u kept, %u fixed, %u made, %u removed, %u added%s%s", host.items.size(), gap,
                  d.exact, d.fixed, d.made, d.removed, d.added, d.reordered ? ", reordered" : "", resources ? ", resources written" : "");
    if (g_ourLines++ < 200)
        Log("screens: the host's %s at gap %u (%s) made ours in %.0f us: ours was %s; %u kept, %u fixed, %u made, %u removed, %u added%s%s%s", what, gap,
            bag::Text(host.items).c_str(), d.us, bag::Text(before).c_str(), d.exact, d.fixed, d.made, d.removed, d.added, d.reordered ? ", the host's order written" : "",
            resources ? ", its resources written" : "", changed ? "" : " (ours was the host's already)");
    if (!failed.empty()) {
        Log("screens: WARNING the host's %s couldn't be made ours (%s)", what, failed.c_str());
        return "our list couldn't be made the host's";
    }
    return same ? nullptr : "our list isn't the host's after its section";
}

namespace {

void LockWrapper(UObject* self, FFrame* stack, void* result) {
    loaderguard::Frame guard;
    g_lock.original(self, stack, result);
    if (!result) return;
    auto* answer = static_cast<uint32_t*>(result);
    bool const ours = *answer != 0;
    if (!lockstep::Driven()) {
        if (g_open.empty()) return;
        if (g_call.locks.size() < R::kMaxMenuLocks) g_call.locks.push_back(ours);
        else g_call.lockOverflow = true;
        return;
    }
    if (!g_run) return;
    unsigned const i = g_run->locks++;
    if (i >= g_run->item->locks) return;
    bool const host = (g_run->item->lockBits >> i) & 1;
    if (host != ours && g_ourLines++ < 200)
        Log("screens: our input lock answered %s inside our run of the host's %s(%u), the host's %s: the host's taken", ours ? "TRUE" : "FALSE",
            R::MenuCallName(g_run->item->call), g_run->item->command, host ? "TRUE" : "FALSE");
    *answer = host ? 1 : 0;
}

int SquadIndexOf(APawn* pawn) {
    ABioWorldInfo* w = BioWorld();
    ABioPlayerSquad* squad = w ? w->m_playerSquad : nullptr;
    for (unsigned i = 0; squad && pawn && i < squad->Members.Count(); ++i)
        if (squad->Members.GetData()[i].SquadMember == pawn) return static_cast<int>(i);
    return -1;
}

std::string TagOfPawn(APawn* pawn) {
    char const* t = pawn ? pawn->Tag.GetName() : nullptr;
    return t ? t : "";
}

std::string CallsText(std::vector<proto::ScreenCall> const& calls) {
    std::string out;
    for (proto::ScreenCall const& c : calls)
        out += std::string(out.empty() ? "" : ", ") + R::MenuCallName(c.call) + "(" + std::to_string(c.command) +
               (c.arguments.empty() ? "" : ", " + ArgumentsText(c.arguments)) + ")";
    return out.empty() ? "none" : out;
}

char const* AnswerName(proto::ScreenAnswerKind k) {
    switch (k) {
        case proto::ScreenAnswerKind::Accepted: return "accepted";
        case proto::ScreenAnswerKind::Closed: return "the screen closed";
        case proto::ScreenAnswerKind::AnotherOpening: return "another opening";
        case proto::ScreenAnswerKind::Stale: return "the host's view changed first";
        case proto::ScreenAnswerKind::Busy: return "a box of the host's up";
        case proto::ScreenAnswerKind::Answered: return "the notice answered first";
        case proto::ScreenAnswerKind::NotAllowed: return "not a shared screen's click";
        case proto::ScreenAnswerKind::CantOpen: return "the host's opener refused";
        case proto::ScreenAnswerKind::OwnFirst: return "our own earlier click moved the screen first";
        case proto::ScreenAnswerKind::Full: return "the shared bag can't take it now";
        case proto::ScreenAnswerKind::Noop: return "a click that does nothing in the game alone now";
    }
    return "?";
}

void ReadBasis() {
    if (g_our.on && inventory::Panel()) {
        inventory::View const v = inventory::ReadView();
        g_clicks.member = v.member, g_clicks.memberTag = v.tag;
        return;
    }
    ReadView(&g_clicks.member, &g_clicks.memberTag);
}

void AddCall(R::MenuCall call, uint8_t command, std::vector<std::string> arguments) {
    if (g_clicks.batch.empty()) ReadBasis();
    if (g_clicks.batch.size() >= proto::kMaxScreenCalls) {
        if (g_clicks.lines++ < 300) Log("screens: WARNING more than %zu calls caught on our shared copy in one frame: the rest dropped", proto::kMaxScreenCalls);
        return;
    }
    proto::ScreenCall c{call, command, std::move(arguments)};
    if (R::InventoryCall(call)) c.rows = inventory::RowsOf(call, command, c.arguments);
    g_clicks.batch.push_back(std::move(c));
}

void AddCall(proto::ScreenCall call) {
    if (g_clicks.batch.empty()) ReadBasis();
    if (g_clicks.batch.size() >= proto::kMaxScreenCalls) {
        if (g_clicks.lines++ < 300) Log("screens: WARNING more than %zu calls caught on our shared copy in one frame: the rest dropped", proto::kMaxScreenCalls);
        return;
    }
    g_clicks.batch.push_back(std::move(call));
}

bool ClientCatch(UBioSFPanel* panel, bool pc, uint8_t command, void const* arguments) {
    if (!g_our.on || !uilock::IsShared(panel)) return false;
    std::vector<std::string> args;
    auto const* list = static_cast<TArray<FString> const*>(arguments);
    for (unsigned i = 0; list && i < list->Count() && i < R::kMaxScreenArguments; ++i) {
        FString const& a = list->GetData()[i];
        std::string text = a.Length() ? ToUtf8(std::wstring_view(*a, a.Length())) : std::string();
        if (text.size() > R::kMaxScreenArgument) text.resize(R::kMaxScreenArgument);
        args.push_back(std::move(text));
    }
    AddCall(pc ? R::MenuCall::CharacterRecord : R::MenuCall::SharedIGG, command, std::move(args));
    return true;
}

bool ClientWheelCatch(UBioSFPanel* panel, uint8_t command, void const* arguments) {
    if (!g_our.on || command == kWheelStart || !uilock::IsShared(panel)) return false;
    std::vector<std::string> args;
    auto const* list = static_cast<TArray<FString> const*>(arguments);
    for (unsigned i = 0; list && i < list->Count() && i < R::kMaxScreenArguments; ++i) {
        FString const& a = list->GetData()[i];
        std::string text = a.Length() ? ToUtf8(std::wstring_view(*a, a.Length())) : std::string();
        if (text.size() > R::kMaxScreenArgument) text.resize(R::kMaxScreenArgument);
        args.push_back(std::move(text));
    }
    if (Waited const w = WaitedPage(); w.page == kOptionsPage && command != kWheelPhoto && !IsOptionsPage(command, args)) {
        g_waitedSlot = w.slot;
        if (g_clicks.lines++ < 300)
            Log("screens: our wheel copy's %u (%s) refused at its slot: %s is in its options, our copy offers its Options alone", command,
                ArgumentsText(args).c_str(), w.slot ? ("player " + std::to_string(w.slot + 1)).c_str() : "the host");
        g_clicks.refusedNote = &kOptionsOnlyNote;
        return true;
    }
    if (command == kWheelPage && !args.empty())
        if (Refusal const* note = RefusedPage(atoi(args[0].c_str()))) {
            if (g_clicks.lines++ < 300) Log("screens: our wheel copy's page %s refused at its slot: %s", args[0].c_str(), names::Plain(note->line()).c_str());
            g_clicks.refusedNote = note;
            return true;
        }
    if (command == kWheelPhoto) return g_clicks.refusedNote = &kPhotoNote, true;
    if (command == kWheelTitleMenu || command == kWheelLauncher) return g_leave = command, false;
    if (command != kWheelPage && command != kWheelClose && command != kWheelExitBox && command != kWheelTitleBox) return false;
    AddCall(R::MenuCall::Wheel, command, std::move(args));
    return true;
}

std::vector<std::string> ArgsOf(void const* arguments) {
    std::vector<std::string> args;
    auto const* list = static_cast<TArray<FString> const*>(arguments);
    for (unsigned i = 0; list && i < list->Count() && i < R::kMaxScreenArguments; ++i) {
        FString const& a = list->GetData()[i];
        std::string text = a.Length() ? ToUtf8(std::wstring_view(*a, a.Length())) : std::string();
        if (text.size() > R::kMaxScreenArgument) text.resize(R::kMaxScreenArgument);
        args.push_back(std::move(text));
    }
    return args;
}

bool ClientInventoryDispatch(UBioSFHandler* handler, uint8_t command, void const* arguments) {
    int const id = handler->nHandlerID;
    UBioSFPanel* panel = handler->oPanel;
    UBioSFPanel* copy = inventory::Panel();
    bool const loot = id == inventory::kLootId;
    if (id == inventory::kInventoryId && command == 1 && panel && panel == copy) g_inv.startedPanel = panel;
    if (loot && panel && panel == inventory::ScriptLoot()) {
        std::vector<std::string> args = ArgsOf(arguments);
        if (command == 2) {
            g_inv.lootSeen = panel;
            counters::Add("screens: inventory skip", "LootScreen", "%u %s", command, ArgumentsText(args).c_str());
            if (g_invLines++ < 300) Log("screens: our loot screen's own Loot 2 (%s) skipped: the host's Loot 2 runs on our panel", ArgumentsText(args).c_str());
            return true;
        }
        if (!g_our.on || !uilock::IsShared(panel)) {
            counters::Add("screens: loot click dropped", {}, "%u %s", command, ArgumentsText(args).c_str());
            if (g_invLines++ < 300)
                Log("screens: our loot screen's Loot %u (%s) before the host's opener item marked it shared: dropped (the host's screen decides)", command,
                    ArgumentsText(args).c_str());
            return true;
        }
        return AddCall(R::MenuCall::Loot, command, std::move(args)), true;
    }
    if (copy && panel && (panel == copy || panel == inventory::LootPanel()) && LockerToBe()) {
        std::vector<std::string> args = ArgsOf(arguments);
        char const* const who = loot ? "Loot" : id == inventory::kXModsId ? "XMods" : id == kSharedId ? "InventoryIGGOverride" : "PCInventory";
        if (id == inventory::kInventoryId && command == 1) return g_inv.startSkips = !args.empty() && args[0] == "1" ? 2 : 0, false;
        if (id == inventory::kInventoryId && (command == 19 || command == 8)) return false;
        if (id == inventory::kXModsId && command == 1) return false;
        bool const startSkip = id == inventory::kInventoryId && ((g_inv.startSkips == 2 && command == 15) || (g_inv.startSkips == 1 && command == 16));
        if (id == inventory::kInventoryId) g_inv.startSkips = startSkip ? g_inv.startSkips - 1 : 0;
        if (loot && command == 2) g_inv.lootSeen = panel;
        if (startSkip || (loot && command == 2)) {
            counters::Add("screens: inventory skip", who, "%u %s, the crew locker's own start", command, ArgumentsText(args).c_str());
            if (g_invLines++ < 300)
                Log("screens: our crew locker's own %s %u (%s) skipped: its start's own (the host's is the item)", who, command, ArgumentsText(args).c_str());
            return true;
        }
        counters::Add("screens: locker click dropped", who, "%u %s before the opener", command, ArgumentsText(args).c_str());
        if (g_invLines++ < 300)
            Log("screens: our crew locker's %s %u (%s) before the host's opener item marked it shared: dropped (the host's screen decides)", who, command,
                ArgumentsText(args).c_str());
        return true;
    }
    if (!g_our.on || !copy || !panel || panel != (loot ? inventory::LootPanel() : copy) || !uilock::IsShared(copy)) return false;
    std::vector<std::string> args = ArgsOf(arguments);
    auto skip = [&](char const* why) {
        counters::Add("screens: inventory skip", loot ? "Loot" : id == inventory::kXModsId ? "XMods" : "PCInventory", "%u %s", command, ArgumentsText(args).c_str());
        if (g_invLines++ < 300) Log("screens: our inventory copy's own %s %u (%s) skipped: %s", loot ? "Loot" : id == inventory::kXModsId ? "XMods" : "PCInventory",
                                     command, ArgumentsText(args).c_str(), why);
        return true;
    };
    if (id == kSharedId) return AddCall(R::MenuCall::SharedIGG, command, std::move(args)), true;
    if (id == inventory::kInventoryId) {
        if (command == 1) {
            g_inv.startSkips = !args.empty() && args[0] == "1" ? 2 : 0, g_inv.startsDue = false;
            return false;
        }
        if (command == 19 || command == 8) return false;
        if (g_inv.startSkips == 2 && command == 15) return g_inv.startSkips = 1, skip("our start's member (the host's 15 is the item)");
        if (g_inv.startSkips == 1 && command == 16) return g_inv.startSkips = 0, skip("our start's first slot (the host's 16 is the item)");
        g_inv.startSkips = 0;
        if (command == 6) return skip("the equip's animation's own (the host's 6 is the item)");
        if (command == 12 || command == 13) return skip("the details pane's own (the host's is the item)");
        return AddCall(R::MenuCall::Inventory, command, std::move(args)), true;
    }
    if (id == inventory::kXModsId) {
        if (command == 1) {
            g_inv.xmodsDue = false, g_inv.x16Skip = std::exchange(g_inv.expectX16, false);
            return false;
        }
        if (command == 16 && std::exchange(g_inv.x16Skip, false)) return skip("our X-mods view's start's slot (the host's 16 is the item)");
        g_inv.x16Skip = false;
        return AddCall(R::MenuCall::XMods, command, std::move(args)), true;
    }
    if (command == 2) {
        g_inv.lootSeen = panel;
        return skip("Loot's own start (the host's Loot 2 runs on our panel)");
    }
    return AddCall(R::MenuCall::Loot, command, std::move(args)), true;
}

bool ClientShopDispatch(UBioSFHandler* handler, uint8_t command, void const* arguments) {
    UBioSFPanel* panel = handler->oPanel;
    if (!panel || panel != shop::Panel() || !handler->IsA(UBioSFHandler_Shop::StaticClass())) return false;
    if (!static_cast<UBioSFHandler_Shop*>(handler)->m_preInitializationSucceeded) return false;
    std::vector<std::string> args = ArgsOf(arguments);
    if (command == 2) {
        g_shopOurs.seen = panel;
        counters::Add("screens: shop skip", {}, "%u %s", command, ArgumentsText(args).c_str());
        if (g_invLines++ < 300) Log("screens: our shop's own start (2) skipped: the host's 2 runs on our handler");
        return true;
    }
    if (!g_our.on || !uilock::IsShared(panel)) {
        counters::Add("screens: shop click dropped", {}, "%u %s", command, ArgumentsText(args).c_str());
        if (g_invLines++ < 300)
            Log("screens: our shop's %u (%s) before the host's opener item marked it shared: dropped (the host's shop decides)", command, ArgumentsText(args).c_str());
        return true;
    }
    if (command != 1 && command != 5 && command != 6 && command != 7) {
        counters::Add("screens: shop click dropped", {}, "%u %s outside its tab's wrap", command, ArgumentsText(args).c_str());
        if (g_invLines++ < 300) Log("screens: WARNING our shop's %u (%s) came outside its tab's wrapped function: dropped", command, ArgumentsText(args).c_str());
        return true;
    }
    proto::ScreenCall c{R::MenuCall::Shop, command, args};
    c.rows = shop::RowsOf(command, args);
    if (command == 6 || command == 7) {
        R::ScreenRow basis = shop::RowAt(shop::ActiveRow());
        basis.argument = R::kShopBasis;
        c.rows.push_back(basis);
    }
    c.tab = static_cast<uint8_t>(shop::MovieTab());
    AddCall(std::move(c));
    return true;
}

void Send(proto::ScreenRequest const& r) {
    if (g_clicks.holdMs) {
        g_clicks.held.push_back({static_cast<double>(GetTickCount64()) + g_clicks.holdMs, r});
        Log("screens: test: our request %u held %u ms before it goes", r.sequence, g_clicks.holdMs);
        return;
    }
    if (!net::SendScreenRequest(r)) Log("screens: our request %u not sent: no session", r.sequence);
}

void SendBatch() {
    proto::ScreenRequest r;
    r.sequence = ++g_clicks.sequence, r.screen = R::Screen::CharacterRecord;
    r.kismetWorld = g_our.world, r.pass = g_our.pass, r.opener = g_our.opener;
    r.member = g_clicks.member, r.memberTag = g_clicks.memberTag, r.seen = g_clicks.seen;
    r.calls = std::move(g_clicks.batch);
    g_clicks.batch.clear();
    r.reading = std::exchange(g_clicks.batchReading, 0);
    bool member = false, wheel = false, readingClick = false;
    uint8_t own = R::kNoOwnPage;
    for (proto::ScreenCall const& c : r.calls) {
        member |= c.call == R::MenuCall::CharacterRecord && (c.command == 2 || c.command == 8 || c.command == 9);
        if (c.call == R::MenuCall::Wheel) wheel = true, own = OwnPageOf(c.command, c.arguments);
        readingClick |= r.reading && !ReadingKey(c.call);
    }
    std::string const what = CallsText(r.calls);
    g_clicks.out.push_back({r.sequence, member, what, own, wheel, static_cast<uint8_t>(readingClick ? r.reading : 0), r.opener});
    for (proto::ScreenCall const& c : r.calls) {
        g_clicks.out.back().invEquip |= c.call == R::MenuCall::Inventory && c.command == 14;
        g_clicks.out.back().invJunk |= c.call == R::MenuCall::InventoryJunk || (c.call == R::MenuCall::XMods && c.command == 18);
        bool const select = c.call == R::MenuCall::InventoryMovie && c.command == R::kInvSelect;
        bool const loot = select && IsLootSelect(c.arguments);
        g_clicks.out.back().invSelect |= select && !loot;
        g_clicks.out.back().lootSelect |= loot;
    }
    if (g_clicks.out.back().invSelect) inventory::Keep("ask", std::to_string(r.sequence));
    if (g_clicks.out.back().lootSelect) inventory::Keep("ask", std::to_string(r.sequence), true);
    if (r.reading == R::kMenuCodex && std::any_of(r.calls.begin(), r.calls.end(), [](proto::ScreenCall const& c) { return c.call == R::MenuCall::CodexSelect; }))
        codex::Asked(r.sequence);
    counters::Add("screens: our click", {}, "%u %s", r.sequence, what.c_str());
    if (g_clicks.lines++ < 300)
        Log("screens: our click on our shared copy (%s) on %s, after the host's item %u of opener %u: request %u to the host", what.c_str(),
            ViewText(r.member, r.memberTag).c_str(), r.seen, r.opener, r.sequence);
    Send(r);
}

void SendBack(char const* how) {
    proto::ScreenRequest r;
    r.sequence = ++g_clicks.sequence, r.screen = R::Screen::CharacterRecord;
    r.kismetWorld = g_our.world, r.pass = g_our.pass, r.opener = g_our.opener, r.seen = g_clicks.seen;
    r.calls.push_back({R::MenuCall::OwnPageBack, 0, {}});
    g_clicks.out.push_back({r.sequence, false, "our back on the shared wheel", R::kNoOwnPage, false});
    if (g_clicks.lines++ < 300) Log("screens: we're back on the shared wheel (%s): request %u to the host", how, r.sequence);
    Send(r);
}

void OpenOwnPage(uint8_t page) {
    UBioSFPanel* wheel = g_our.on ? Up("MenuBrowser") : nullptr;
    UBioSFHandler* h = LastHandler(wheel, kWheelId);
    if (!h) {
        Log("screens: WARNING the host accepted our own %s, and our wheel copy isn't up to open it: our back at once", PageText(page).c_str());
        return SendBack("our own page couldn't open");
    }
    bool const box = page == R::kOwnPageExitBox || page == R::kOwnPageMainMenuBox;
    uint8_t const command = page == R::kOwnPageExitBox ? kWheelExitBox : page == R::kOwnPageMainMenuBox ? kWheelTitleBox : kWheelPage;
    std::vector<std::string> args;
    if (!box) args.push_back(std::to_string(page));
    {
        Apply apply;
        CallHandleEvent(h, command, args);
    }
    bool const opened = box ? QuitBoxUp() : (OwnPageUp() && !Up("MenuBrowser"));
    if (!opened) {
        Log("screens: WARNING our own %s didn't open on our game (our wheel's %u): our back at once", PageText(page).c_str(), command);
        if (UBioSFPanel* w = Up("MenuBrowser")) RestoreWheel(w, "our own page didn't open");
        return SendBack("our own page didn't open");
    }
    g_our.page = page, g_our.boxYes = false;
    Log("screens: our own %s opened on our game (our wheel's %u, the host's acceptance): the host's wheel waits for us", PageText(page).c_str(), command);
}

void LeaveByMenu(uint8_t command) {
    Log("screens: our quit by the wheel (its %u: the title menu, our game's own): we leave the session before it", command);
    net::Stop();
}

void SelectionBack(bool loot) {
    if (inventory::Kept("back", loot).empty() || OwnSelectAsked(loot) || !(loot ? inventory::LootSelectionRest() : inventory::SelectionRest())) return;
    inventory::Keep("back", {}, loot);
    std::vector<std::string> args;
    std::vector<R::ScreenRow> rows;
    if (!inventory::ParseSelection(inventory::Kept("host", loot), &args, &rows)) return;
    Apply apply;
    char const* why = inventory::ApplySelection(args, rows);
    if (g_invLines++ < 300)
        Log("screens: our %s copy's selection back on the host's (%s): %s", loot ? "Loot list" : "inventory", inventory::Kept("host", loot).c_str(), why ? why : "done");
}

void ClientClicksFrame() {
    if (!lockstep::Driven() || !net::ClientInSession() || net::ClientLoading()) {
        if ((!g_clicks.batch.empty() || !g_clicks.held.empty() || !g_clicks.out.empty()) && g_clicks.lines++ < 300)
            Log("screens: our world goes (a load, the session's end): %zu caught calls, %zu held and %zu unanswered requests of ours dropped",
                g_clicks.batch.size(), g_clicks.held.size(), g_clicks.out.size());
        g_clicks.batch.clear(), g_clicks.held.clear(), g_clicks.out.clear(), g_clicks.openAsked = false, g_clicks.menuAsked = false, g_clicks.invAsked = false;
        g_clicks.refusedNote = nullptr, g_clicks.readingAsked = 0, g_clicks.batchReading = 0;
        return;
    }
    UBioSFPanel* wheel = g_our.on ? Up("MenuBrowser") : nullptr;
    if (Refusal const* refused = std::exchange(g_clicks.refusedNote, nullptr)) {
        Refuse(*refused);
        if (wheel) RestoreWheel(wheel, "a click our slot refused");
    }
    if (std::exchange(g_clicks.menuAsked, false) && !g_our.on) {
        if (char const* refused = RefusedBy()) {
            Log("screens: our Escape with no copy up: %s, so no request to the host (as the game alone, nothing)", refused);
        } else {
            proto::ScreenRequest r;
            r.sequence = ++g_clicks.sequence, r.screen = R::Screen::CharacterRecord;
            r.calls.push_back({R::MenuCall::ShowMenuGui, 0, {}});
            g_clicks.out.push_back({r.sequence, false, "the host's wheel opener", R::kNoOwnPage, true});
            Log("screens: our Escape with no copy up (our CanPause passes): request %u for the host's wheel opener", r.sequence);
            Send(r);
        }
    }
    UBioSFPanel* copy = g_our.on ? Up("CharacterRecord") : nullptr;
    msgbox::Box notice;
    if (copy && NoticeBox(&notice) && uilock::IsShared(notice.panel))
        for (uilock::Kept const& k : uilock::ResolveHeld(notice.panel)) {
            if (k.element == "ABtn" || k.key == 65) AddCall(R::MenuCall::Notice, msgbox::kA, {});
            else if (k.element == "BBtn" || k.key == 66) AddCall(R::MenuCall::Notice, msgbox::kB, {});
        }
    if (copy && uilock::IsShared(copy))
        for (uilock::Kept const& k : uilock::ResolveHeld(copy))
            if (k.element == "PCToggleHelmMC" || k.key == 78) AddCall(R::MenuCall::ToggleHelmet, 0, {});
    if (UBioSFPanel* box = g_our.on ? inventory::BoxPanel() : nullptr; box && uilock::IsShared(box)) {
        uint8_t const kind = inventory::BoxKind(box);
        for (uilock::Kept const& k : uilock::ResolveHeld(box)) {
            uint8_t const button = k.element == "ABtn" || k.key == 65 ? msgbox::kA : k.element == "BBtn" || k.key == 66 ? msgbox::kB
                                   : k.element == "YBtn" || k.key == 89 ? msgbox::kY : 0;
            if (button) AddCall(R::MenuCall::InventoryBox, button, {std::to_string(kind)});
        }
    }
    uint8_t const asked = std::exchange(g_clicks.readingAsked, 0);
    for (ReadingPage const& page : kReadingPages) {
        if (!(asked & page.panel) || g_our.on) continue;
        if (char const* refused = RefusedBy()) {
            Log("screens: our %s with no copy up: %s, so no request to the host (as the game alone, nothing)", page.letter, refused);
            continue;
        }
        proto::ScreenRequest r;
        r.sequence = ++g_clicks.sequence, r.screen = R::Screen::CharacterRecord;
        r.calls.push_back({page.key, 1, {}});
        g_clicks.out.push_back({r.sequence, false, std::string("the host's ") + page.word + " opener", R::kNoOwnPage, false});
        Log("screens: our %s with no copy up (our CanPause passes): request %u for the host's %s opener", page.letter, r.sequence, page.word);
        Send(r);
    }
    if (std::exchange(g_clicks.invAsked, false) && !g_our.on) {
        if (char const* refused = RefusedBy()) {
            Log("screens: our I with no copy up: %s, so no request to the host", refused);
            notice::GameRefusal(notice::GameNo::Silent, "our inventory key: our own game's opener refused it");
        } else {
            proto::ScreenRequest r;
            r.sequence = ++g_clicks.sequence, r.screen = R::Screen::CharacterRecord;
            r.calls.push_back({R::MenuCall::ShowEquipmentGui, 1, {}});
            g_clicks.out.push_back({r.sequence, false, "the host's inventory opener"});
            Log("screens: our I with no copy up (our CanPause passes): request %u for the host's inventory opener", r.sequence);
            Send(r);
        }
    }
    if (std::exchange(g_clicks.openAsked, false) && !g_our.on) {
        if (char const* refused = RefusedBy()) {
            Log("screens: our U with no copy up: %s, so no request to the host", refused);
            notice::GameRefusal(notice::GameNo::Silent, "our squad screen key: our own game's opener refused it");
        } else {
            proto::ScreenRequest r;
            r.sequence = ++g_clicks.sequence, r.screen = R::Screen::CharacterRecord;
            r.calls.push_back({R::MenuCall::ShowSquadGui, 1, {}});
            g_clicks.out.push_back({r.sequence, false, "the host's opener"});
            Log("screens: our U with no copy up (our CanPause passes): request %u for the host's opener", r.sequence);
            Send(r);
        }
    }
    for (ReadingPage const& r : kReadingPages) r.clientFrameStart();
    if (!g_clicks.batch.empty()) SendBatch();
    double const now = static_cast<double>(GetTickCount64());
    while (!g_clicks.held.empty() && g_clicks.held.front().first <= now) {
        proto::ScreenRequest const r = std::move(g_clicks.held.front().second);
        g_clicks.held.pop_front();
        Log("screens: test: our held request %u goes now", r.sequence);
        if (!net::SendScreenRequest(r)) Log("screens: our request %u not sent: no session", r.sequence);
    }
}

void Answer(uint32_t sequence, proto::ScreenAnswerKind kind, std::string const& tag) {
    proto::ScreenAnswer a;
    a.sequence = sequence, a.kind = kind, a.memberTag = tag;
    net::SendScreenAnswer(a);
}

char const* CheckWheel(proto::ScreenRequest const& m, proto::ScreenAnswerKind* kind) {
    using K = proto::ScreenAnswerKind;
    for (proto::ScreenCall const& c : m.calls) {
        if (c.call == R::MenuCall::OwnPageBack) continue;
        if (c.call != R::MenuCall::Wheel) return *kind = K::NotAllowed, "a wheel request with a call of another screen's";
        if (c.command != kWheelPage && c.command != kWheelClose && c.command != kWheelExitBox && c.command != kWheelTitleBox)
            return *kind = K::NotAllowed, "a wheel command player 2's own game keeps (its start, its quit, photo mode)";
        if (c.command == kWheelPage && OwnPageOf(c.command, c.arguments) == R::kNoOwnPage && (c.arguments.empty() || !SharedPage(atoi(c.arguments[0].c_str()))))
            return *kind = K::NotAllowed, "a page the wheel doesn't have";
        if (c.command == kWheelPage && !c.arguments.empty() && RefusedPage(atoi(c.arguments[0].c_str())))
            return *kind = K::NotAllowed, "a page player 2 doesn't open in a session (save, load, the inventory: our page rule)";
        if (MenuPanels() != R::kMenuWheel) return *kind = K::Stale, "our followed menu isn't at its wheel (a page of ours came first)";
        int const slot = net::RequestSlot();
        if (slot >= 1 && slot <= net::kPlayerSlots && g_host.playerPage[slot - 1] != R::kNoOwnPage)
            return *kind = K::NotAllowed, "the player is in a page of its own already";
        bool const own = OwnPageOf(c.command, c.arguments) != R::kNoOwnPage;
        UBioSFPanel* wheel = Up("MenuBrowser");
        if (!own && g_host.page != R::kNoOwnPage) return *kind = K::Busy, "we are in a page of our own";
        if (!own && OtherPlayerInPage(slot)) return *kind = K::Busy, "another player is in a page of its own (our wheel waits under it)";
        if (g_host.page == R::kNoOwnPage) {
            if (!wheel || !WheelStarted(wheel)) return *kind = K::Stale, "our wheel isn't up and started (a page of ours came first)";
            if (WheelSpent(wheel)) return *kind = K::Stale, "our own click on our wheel came first (its flyout under way)";
        }
    }
    return nullptr;
}

char const* CheckBoxAnswer(proto::ScreenCall const& c, proto::ScreenAnswerKind* kind) {
    using K = proto::ScreenAnswerKind;
    if (c.command != msgbox::kA && c.command != msgbox::kB && c.command != msgbox::kY) return *kind = K::NotAllowed, "a box's answer other than A, B or Y";
    UBioSFPanel* box = inventory::BoxPanel();
    if (!box || c.arguments.empty() || inventory::BoxKind(box) != atoi(c.arguments[0].c_str())) return *kind = K::Answered, "our box isn't that box (answered first)";
    if (!flash::Movie::Of(box).Text("_root.sPendingEvent").empty()) return *kind = K::Answered, "our box pressed already (its fade-out runs)";
    return nullptr;
}

char const* NoopCall(proto::ScreenCall const& c) {
    if (c.call == R::MenuCall::ShopMovie && shop::Panel() && (FollowedPanels() & R::kMenuShop) &&
        (c.command == R::kShopBuyTab || c.command == R::kShopSellTab || c.command == R::kShopBuybackTab) && shop::MovieTab() == c.command - R::kShopBuyTab)
        return "our shop is on that tab already (a no-op click)";
    if (inventory::Panel() && (FollowedPanels() & R::kMenuInventory)) return inventory::NoopClick(c.call, c.command, c.arguments, c.rows);
    return nullptr;
}

char const* CheckSelect(proto::ScreenCall const& c, proto::ScreenAnswerKind* kind) {
    using K = proto::ScreenAnswerKind;
    int const view = c.arguments.empty() ? -1 : atoi(c.arguments[0].c_str());
    inventory::Selection now;
    if (view == inventory::kLootView) {
        if (!inventory::LootPanel() || !inventory::LootStarted()) return *kind = K::Closed, "our Loot panel isn't up and started";
        if (!inventory::LootSelectionRest()) return *kind = K::Stale, "our Loot list isn't at rest (a box over it, its list being built)";
    } else {
        if (inventory::LootPanel()) return *kind = K::Stale, "our pending-loot panel is up over our inventory (it takes every click)";
        if (!inventory::AtRest(view) || !inventory::SelectionRest()) return *kind = K::Stale, "our inventory isn't at rest in the view player 2 selected in";
    }
    if (!inventory::ReadSelectionOf(view, &now)) return *kind = K::Closed, "our list player 2 selected on isn't up";
    if (!c.rows.empty() && !inventory::HasRow(view, c.rows[0])) return *kind = K::Stale, "the item player 2 selected isn't in our list now";
    return nullptr;
}

char const* CheckScreen(proto::ScreenRequest const& m, proto::ScreenAnswerKind* kind, std::string* tag) {
    using K = proto::ScreenAnswerKind;
    uint32_t world = 0, pass = 0;
    bool inPass = false;
    bool const hosting = rec::Position(&world, &pass, &inPass);
    if (m.screen != R::Screen::CharacterRecord || m.calls.empty()) return *kind = K::NotAllowed, "not a screen's request we take";
    if (!m.opener) {
        bool const u = m.calls.size() == 1 && (m.calls[0].call == R::MenuCall::ShowSquadGui || m.calls[0].call == R::MenuCall::ShowEquipmentGui) &&
                       m.calls[0].command == 1;
        bool const j = m.calls.size() == 1 && ReadingKey(m.calls[0].call) && m.calls[0].command == 1;
        bool const menu = m.calls.size() == 1 && m.calls[0].call == R::MenuCall::ShowMenuGui;
        if (!u && !j && !menu) return *kind = K::NotAllowed, "a request with no screen key that isn't an opener's";
        if (g_host.on) return *kind = K::AnotherOpening, "our followed menu is up already (its copy is on its way)";
        if (!hosting) return *kind = K::Closed, "we aren't recording";
        if (menu) return nullptr;
        USFXGameModeBase* mode = ModeAt(CurrentModeIndex());
        if (j) return mode && (mode->IsA(USFXGameModeDefault::StaticClass()) || mode->IsA(USFXGameModeVehicle::StaticClass())) ? nullptr
                                                                                                                                : (*kind = K::CantOpen, "our game mode isn't one whose J or O opens its screen");
        if (!mode || !mode->IsA(USFXGameModeDefault::StaticClass())) return *kind = K::CantOpen, "our game mode isn't the default one, whose U or I opens the screen";
        return nullptr;
    }
    if (!g_host.on || !hosting || static_cast<uint8_t>(g_host.world) != m.kismetWorld) return *kind = K::Closed, "our followed menu isn't up (closed, or another world)";
    if (g_host.pass != m.pass || g_host.opener != m.opener) return *kind = K::AnotherOpening, "our followed menu is another opening's";
    bool wheelCalls = false;
    for (proto::ScreenCall const& c : m.calls) {
        wheelCalls |= c.call == R::MenuCall::Wheel || c.call == R::MenuCall::OwnPageBack;
        if (uint8_t const page = ReadingPageOf(c.call); page && page != m.reading) return *kind = K::NotAllowed, "a reading screen's call outside its request's page";
    }
    if (wheelCalls) return CheckWheel(m, kind);
    if (m.reading) {
        ReadingPage const* r = ReadingOf(m.reading);
        if (!r) return *kind = K::NotAllowed, "a request of a reading page we don't know";
        if (!(FollowedPanels() & r->panel) || !r->started()) return *kind = K::Closed, "our reading page isn't up and started";
        for (proto::ScreenCall const& c : m.calls)
            if (ReadingPageOf(c.call) != r->panel && c.call != R::MenuCall::SharedIGG) return *kind = K::NotAllowed, "a reading screen's request with another screen's call";
        return nullptr;
    }
    if (shop::Panel() && (FollowedPanels() & R::kMenuShop)) {
        if (!g_hostShopStarted || !shop::HandlerReady()) return *kind = K::Closed, "our shop isn't up and started";
        R::ScreenRow current = shop::View().row;
        int const tab = shop::MovieTab();
        size_t noops = 0;
        for (proto::ScreenCall const& c : m.calls) {
            if (NoopCall(c)) {
                ++noops;
                continue;
            }
            if (c.call == R::MenuCall::InventoryBox) {
                if (char const* why = CheckBoxAnswer(c, kind)) return why;
                continue;
            }
            if (c.call != R::MenuCall::Shop && c.call != R::MenuCall::ShopMovie) return *kind = K::NotAllowed, "a call no shop's movie sends";
            R::ScreenRow const* basis = nullptr;
            for (R::ScreenRow const& r : c.rows)
                if (r.argument == R::kShopBasis) basis = &r;
            bool const anyTab = (c.call == R::MenuCall::Shop && c.command == 1) || (c.call == R::MenuCall::ShopMovie && (c.command == R::kShopSort || c.command == R::kShopCompare));
            if (!anyTab && c.tab != tab) return *kind = K::Stale, "our shop's tab isn't the one player 2 clicked on";
            if (c.call == R::MenuCall::Shop) {
                switch (c.command) {
                    case 5: {
                        std::vector<std::string> args = c.arguments;
                        if (shop::MapRows(c.rows, &args)) return *kind = K::Stale, "the item player 2 selected isn't in our list now";
                        for (R::ScreenRow const& r : c.rows)
                            if (r.argument == 0) current = r;
                        break;
                    }
                    case 6:
                    case 7:
                        if (!shop::AcceptEnabled()) return *kind = K::Stale, "our shop's Accept is off (its row has nothing to buy or sell)";
                        if ((c.command == 7) != (tab == 1)) return *kind = K::NotAllowed, "a purchase in the sell tab or a sale in a buy tab";
                        if (!basis || !shop::SameRow(*basis, current)) return *kind = K::Stale, "our current row is another item than the one player 2 acted on";
                        break;
                    case 1: break;
                    default: return *kind = K::NotAllowed, "a shop command no click sends";
                }
                continue;
            }
            switch (c.command) {
                case R::kShopBuyTab:
                case R::kShopSellTab:
                case R::kShopBuybackTab:
                    break;
                case R::kShopSort: break;
                case R::kShopJunk:
                    if (!basis || !shop::SameRow(*basis, current)) return *kind = K::Stale, "our current row is another item than the one player 2 marked";
                    if (c.arguments.empty() || shop::JunkValue(shop::RowOf(current)) != atoi(c.arguments[0].c_str()))
                        return *kind = K::Stale, "the item's junk mark changed first";
                    break;
                case R::kShopSellAllJunk:
                    if (!shop::ElementEnabled("SELL_JUNK_TAB")) return *kind = K::Stale, "our shop's Sell all junk is off (not the sell tab)";
                    break;
                case R::kShopCompare: {
                    bool const open = !c.arguments.empty() && c.arguments[0] == "1";
                    if (open && open != shop::CompareOpen() && !shop::ElementEnabled("DETAILS_TAB"))
                        return *kind = K::Stale, "our shop's Details is off (its row has no stats)";
                    break;
                }
                default: return *kind = K::NotAllowed, "a shop movie function we don't follow";
            }
        }
        if (noops == m.calls.size()) return *kind = K::Noop, "every click of the request does nothing on our shop now";
        return nullptr;
    }
    if (inventory::ScriptLoot() && (FollowedPanels() & R::kMenuLoot) && !(FollowedPanels() & R::kMenuInventory)) {
        for (proto::ScreenCall const& c : m.calls) {
            if (c.call == R::MenuCall::InventoryBox) {
                if (char const* why = CheckBoxAnswer(c, kind)) return why;
                continue;
            }
            if (c.call == R::MenuCall::InventoryMovie && c.command == R::kInvSelect && IsLootSelect(c.arguments)) {
                if (char const* why = inventory::NoopClick(c.call, c.command, c.arguments, c.rows)) return *kind = K::Noop, why;
                if (char const* why = CheckSelect(c, kind)) return why;
                continue;
            }
            if (c.call != R::MenuCall::Loot || (c.command != 1 && c.command != 9)) return *kind = K::NotAllowed, "a call no loot screen's movie sends";
            if (char const* why = inventory::InputGate(c.call, c.command)) return *kind = K::Stale, why;
            std::vector<std::string> args = c.arguments;
            if (inventory::MapRows(c.call, c.rows, &args)) return *kind = K::Stale, "the item player 2 clicked isn't in our list now";
        }
        return nullptr;
    }
    if (inventory::Panel() && (FollowedPanels() & R::kMenuInventory)) {
        if (!inventory::Started()) return *kind = K::Closed, "our inventory isn't up and started";
        inventory::View const v = inventory::ReadView();
        *tag = v.tag;
        if (v.member != m.member || v.tag != m.memberTag) return *kind = K::Stale, "our inventory's member isn't the one player 2 clicked on";
        size_t noops = 0;
        for (proto::ScreenCall const& c : m.calls) {
            if (NoopCall(c)) {
                ++noops;
                continue;
            }
            switch (c.call) {
                case R::MenuCall::Inventory:
                    if (c.command != 14 && c.command != 7 && c.command != 15 && c.command != 16) return *kind = K::NotAllowed, "an inventory command no click sends";
                    break;
                case R::MenuCall::XMods:
                    if (c.command < 7 || c.command == 8 || c.command > 19 || (c.command > 7 && c.command < 15))
                        return *kind = K::NotAllowed, "an X-mods command no click sends";
                    break;
                case R::MenuCall::Loot:
                    if (c.command != 1 && c.command != 9) return *kind = K::NotAllowed, "a Loot command no click sends";
                    if (!inventory::LootPanel() || !inventory::LootStarted()) return *kind = K::Closed, "our pending-loot panel isn't up";
                    break;
                case R::MenuCall::InventoryMovie:
                    if (c.command < R::kInvShowMods || c.command > R::kInvSelect) return *kind = K::NotAllowed, "a movie function we don't follow";
                    break;
                case R::MenuCall::InventorySort:
                case R::MenuCall::InventoryJunk:
                case R::MenuCall::SharedIGG: break;
                case R::MenuCall::ShowEquipmentGui:
                    if (c.command != 0) return *kind = K::NotAllowed, "our inventory's opener asked with it up";
                    break;
                case R::MenuCall::InventoryBox:
                    if (char const* why = CheckBoxAnswer(c, kind)) return why;
                    break;
                default: return *kind = K::NotAllowed, "a call no shared screen's movie sends";
            }
            if (c.call == R::MenuCall::InventoryMovie && c.command == R::kInvSelect) {
                if (char const* why = CheckSelect(c, kind)) return why;
                continue;
            }
            if (R::InventoryCall(c.call) && c.call != R::MenuCall::InventoryBox)
                if (char const* why = inventory::InputGate(c.call, c.command)) return *kind = K::Stale, why;
            std::vector<std::string> args = c.arguments;
            if (R::InventoryCall(c.call) && inventory::MapRows(c.call, c.rows, &args)) return *kind = K::Stale, "the item player 2 clicked isn't in our list now";
        }
        if (noops == m.calls.size()) return *kind = K::Noop, "every click of the request does nothing on our inventory now";
        return nullptr;
    }
    UBioSFPanel* screen = Up("CharacterRecord");
    UBioSFHandler_PCCharacterRecord* h = ScreenHandler();
    if (!screen || !h || !CharacterStarted(screen)) return *kind = K::Closed, "our character screen isn't up (the wheel between its pages)";
    uint8_t member = 0xFF;
    ReadView(&member, tag);
    if (member != m.member || *tag != m.memberTag) return *kind = K::Stale, "our screen's view isn't the one player 2 clicked on";
    for (proto::ScreenCall const& c : m.calls) {
        switch (c.call) {
            case R::MenuCall::CharacterRecord:
                if (c.command == 1 || c.command == 11) return *kind = K::NotAllowed, "the movie's own start or update (each game's own)";
                break;
            case R::MenuCall::SharedIGG: break;
            case R::MenuCall::ShowSquadGui:
                if (c.command != 0) return *kind = K::NotAllowed, "our opener asked with our screen up";
                break;
            case R::MenuCall::ToggleHelmet: break;
            case R::MenuCall::Notice: {
                if (c.command != msgbox::kA && c.command != msgbox::kB) return *kind = K::NotAllowed, "a notice's answer other than its A or B (a notice has no Y)";
                msgbox::Box box;
                if (!NoticeBox(&box)) return *kind = K::Answered, "no talent notice of ours up (answered first)";
                flash::Movie const movie = flash::Movie::Of(box.panel);
                if (!movie.Text("_root.sPendingEvent").empty()) return *kind = K::Answered, "our talent notice pressed already (its fade-out runs): ours came first";
                if (c.command == msgbox::kB && !movie.Bool("_root.bBIsValidInput"))
                    return *kind = K::Answered, "our talent notice has no B (the member's last: an earlier answer of ours came first)";
                break;
            }
            default: return *kind = K::NotAllowed, "a call no shared screen's movie sends";
        }
    }
    return nullptr;
}

char const* CheckRequest(proto::ScreenRequest const& m, proto::ScreenAnswerKind* kind, std::string* tag) {
    if (char const* why = CheckScreen(m, kind, tag)) return why;
    if (!m.opener) return nullptr;
    for (proto::ScreenCall const& c : m.calls) {
        if (c.call == R::MenuCall::Notice) break;
        if (char const* why = UnderBox(c, kind)) return why;
    }
    return nullptr;
}

void RecordSelection(inventory::Selection const& sel, uint32_t request) {
    Call c;
    c.command = R::kInvSelect, c.arguments = inventory::SelectionArguments(sel);
    c.arguments.push_back(std::to_string(request));
    inventory::View const v = inventory::ReadView();
    c.member = v.member, c.memberTag = v.tag, c.slot = v.slot, c.rows = sel.rows;
    Record(c, R::MenuCall::InventoryMovie, MenuPanels(), 0, false);
    bool const loot = sel.view == inventory::kLootView;
    g_selectionDue[loot ? 1 : 0] = false;
    inventory::Keep("host", inventory::SelectionText(sel), loot);
    if (g_invHostLines++ < 200)
        Log("screens: the host's %s selection %s on %s: an item%s", loot ? "Loot list" : "inventory", inventory::SelectionText(sel).c_str(),
            inventory::ViewText(v).c_str(), request ? " (player 2's request, run by us)" : "");
}

void HostSelection() {
    if (!(FollowedPanels() & R::kMenuInventory) || !inventory::SelectionRest()) return;
    inventory::Selection sel;
    if (!inventory::ReadSelection(&sel) || (!g_selectionDue[0] && inventory::SelectionText(sel) == inventory::Kept("host"))) return;
    RecordSelection(sel, 0);
}

void HostLootSelection() {
    if (!(FollowedPanels() & R::kMenuLoot) || !inventory::LootSelectionRest()) return;
    inventory::Selection sel;
    if (!inventory::ReadLootSelection(&sel) || (!g_selectionDue[1] && inventory::SelectionText(sel) == inventory::Kept("host", true))) return;
    RecordSelection(sel, 0);
}

uint32_t g_runningRequest = 0;
void RunSelect(proto::ScreenCall const& c) {
    if (char const* why = inventory::ApplySelection(c.arguments, c.rows))
        Log("screens: player %d's select %s finds no row here (%s): ours stays, the item says it", net::RequestSlot() + 1, ArgumentsText(c.arguments).c_str(), why);
    inventory::Selection sel;
    if (IsLootSelect(c.arguments) ? inventory::ReadLootSelection(&sel) : inventory::ReadSelection(&sel)) RecordSelection(sel, g_runningRequest);
}

void RunCall(proto::ScreenCall const& c) {
    UBioSFPanel* screen = Up("CharacterRecord");
    switch (c.call) {
        case R::MenuCall::Wheel: {
            if (uint8_t const own = OwnPageOf(c.command, c.arguments); own != R::kNoOwnPage) {
                int const slot = net::RequestSlot();
                Log("screens: player %d in its own %s (its wheel's %u, accepted): our wheel waits, taking no input, until its back", slot + 1,
                    PageText(own).c_str(), c.command);
                return SetPartnerPage(own, slot);
            }
            if (UBioSFHandler* h = LastHandler(Up("MenuBrowser"), kWheelId)) CallHandleEvent(h, c.command, c.arguments);
            return;
        }
        case R::MenuCall::OwnPageBack: {
            int const slot = net::RequestSlot();
            uint8_t const was = slot >= 1 && slot <= net::kPlayerSlots ? g_host.playerPage[slot - 1] : R::kNoOwnPage;
            Log("screens: player %d back on the shared wheel from its own %s: our wheel takes input again%s", slot + 1, PageText(was).c_str(),
                OtherPlayerInPage(slot) ? " once the other player is back too" : "");
            return SetPartnerPage(R::kNoOwnPage, slot);
        }
        case R::MenuCall::ShowJournalGui:
        case R::MenuCall::ShowCodexGui:
        case R::MenuCall::ShowMapGui: {
            USFXGameModeBase* mode = ModeAt(CurrentModeIndex());
            if (!mode) return;
            USFXGameModeBase_execShowSquadGui_Parms p{};
            p.bShow = c.command ? 1 : 0;
            CallFunction(mode, ReadingOf(ReadingPageOf(c.call))->keyExec, &p, true);
            return;
        }
        case R::MenuCall::CharacterRecord:
        case R::MenuCall::SharedIGG: {
            if (c.call == R::MenuCall::SharedIGG) screen = PagePanel();
            UBioSFHandler* h = LastHandler(screen, c.call == R::MenuCall::CharacterRecord ? kCharacterRecordId : kSharedId);
            if (!h) return void(Log("screens: player %d's %s(%u) finds no handler on our screen (an earlier call of its request closed it): nothing, as the movie's dispatch",
                                    net::RequestSlot() + 1, R::MenuCallName(c.call), c.command));
            CallHandleEvent(h, c.command, c.arguments);
            return;
        }
        case R::MenuCall::ShowSquadGui:
        case R::MenuCall::ShowEquipmentGui: {
            USFXGameModeBase* mode = ModeAt(CurrentModeIndex());
            if (!mode) return;
            USFXGameModeBase_execShowSquadGui_Parms p{};
            p.bShow = c.command ? 1 : 0;
            CallFunction(mode, c.call == R::MenuCall::ShowSquadGui ? L"ShowSquadGui" : L"ShowEquipmentGui", &p, true);
            return;
        }
        case R::MenuCall::Inventory:
        case R::MenuCall::XMods:
        case R::MenuCall::Loot:
        case R::MenuCall::InventorySort:
        case R::MenuCall::InventoryJunk:
        case R::MenuCall::InventoryMovie: {
            if (c.call == R::MenuCall::InventoryMovie && c.command == R::kInvSelect) return RunSelect(c);
            std::vector<std::string> args = c.arguments;
            if (char const* why = inventory::MapRows(c.call, c.rows, &args))
                return void(Log("screens: player %d's %s(%u) finds no row of its item in our list (%s): nothing", net::RequestSlot() + 1, R::MenuCallName(c.call), c.command, why));
            if (c.call == R::MenuCall::InventoryMovie) {
                if (c.command == R::kInvShowDetails && !args.empty()) inventory::SetActiveRow(atoi(args[0].c_str()));
                return inventory::CallMovie(c.command, c.command == R::kInvShowMods && !args.empty() ? atoi(args[0].c_str()) : -1);
            }
            UBioSFHandler* h = inventory::HandlerOf(c.call);
            if (!h) return void(Log("screens: player %d's %s(%u) finds no handler on our inventory: nothing", net::RequestSlot() + 1, R::MenuCallName(c.call), c.command));
            if (c.call == R::MenuCall::Inventory && c.command == 15 && !args.empty()) return inventory::SwitchToChar(atoi(args[0].c_str()));
            if (c.call == R::MenuCall::Inventory && c.command == 14 && !args.empty()) inventory::SetActiveRow(atoi(args[0].c_str()));
            if (c.call == R::MenuCall::InventorySort) {
                UBioSFHandler_Inventory_execNextSort_Parms p{};
                return void(CallFunction(h, L"NextSort", &p, true));
            }
            if (c.call == R::MenuCall::InventoryJunk) {
                UBioSFHandler_Inventory_execMarkItemAsJunk_Parms p{};
                p.Index = args.empty() ? -1 : atoi(args[0].c_str()), p.val = c.command ? 1 : 0;
                CallFunction(h, L"MarkItemAsJunk", &p, true);
                return inventory::Redisplay("player 2's junk mark");
            }
            CallHandleEvent(h, c.command, args);
            if (c.call == R::MenuCall::XMods && c.command == 18) inventory::Redisplay("player 2's X-mods junk mark");
            return;
        }
        case R::MenuCall::Shop: {
            UBioSFHandler_Shop* h = shop::Handler();
            std::vector<std::string> args = c.arguments;
            if (!h) return void(Log("screens: player %d's shop %u finds no shop handler of ours: nothing", net::RequestSlot() + 1, c.command));
            if (char const* why = shop::MapRows(c.rows, &args))
                return void(Log("screens: player %d's shop %u finds no row of its item in our list (%s): nothing", net::RequestSlot() + 1, c.command, why));
            if (c.command == 5 && !args.empty()) return shop::SetActiveRow(atoi(args[0].c_str()));
            if (c.command == 6 || c.command == 7) {
                flash::Value row(h->m_currentGUIIndex), result;
                flash::Movie::Of(shop::Panel()).Invoke("buySellBuybackItem", &result, &row, 1);
                return;
            }
            if (c.command == 1) return CallHandleEvent(h, 1, {});
            return;
        }
        case R::MenuCall::ShopMovie: {
            UBioSFHandler_Shop* h = shop::Handler();
            if (c.command == R::kShopCompare) {
                bool const open = !c.arguments.empty() && c.arguments[0] == "1";
                if (shop::CompareOpen() == open) {
                    if (g_hostClickLines++ < 200) Log("screens: player %d's compare panel %s finds ours so already: nothing", net::RequestSlot() + 1, open ? "open" : "close");
                    return;
                }
            }
            return shop::CallMovie(c.command, h ? h->m_currentGUIIndex : -1);
        }
        case R::MenuCall::InventoryBox: {
            if (UBioSFPanel* box = inventory::BoxPanel()) {
                flash::Value result;
                flash::Movie::Of(box).Invoke(c.command == msgbox::kB ? "bOnPress" : c.command == msgbox::kY ? "yOnPress" : "aOnPress", &result);
            }
            return;
        }
        case R::MenuCall::ToggleHelmet: {
            flash::Value result;
            flash::Movie::Of(screen).Invoke("toggleHelmetOnPress", &result);
            return;
        }
        case R::MenuCall::Notice: {
            msgbox::Box box;
            if (NoticeBox(&box)) {
                flash::Value result;
                flash::Movie::Of(box.panel).Invoke(c.command == msgbox::kB ? "bOnPress" : "aOnPress", &result);
            }
            return;
        }
        default: return;
    }
}

void RunOpenMenu(proto::ScreenRequest const& m) {
    USFXGameModeBase* mode = ModeAt(CurrentModeIndex());
    USFXGameModeBase_execShowMenuGui_Parms p{};
    g_byClient = true;
    if (mode) CallFunction(mode, L"ShowMenuGui", &p, true);
    g_byClient = false;
    if (!g_host.on || !(FollowedPanels() & R::kMenuWheel)) {
        char const* refused = RefusedBy();
        Log("screens: player %d's request %u for our wheel's opener: our ShowMenuGui brought nothing up (our own tests: %s): refused", net::RequestSlot() + 1, m.sequence,
            refused ? refused : "our game mode's own ShowMenuGui");
        return Answer(m.sequence, proto::ScreenAnswerKind::CantOpen, {});
    }
    Log("screens: player %d's request %u for our wheel's opener: our wheel opened by our own ShowMenuGui (opener %u)", net::RequestSlot() + 1, m.sequence, g_host.opener);
    Event(net::SlotName(net::RequestSlot()) + L" opened the menu");
    Answer(m.sequence, proto::ScreenAnswerKind::Accepted, {});
}

void RunOpenReading(proto::ScreenRequest const& m) {
    ReadingPage const* r = ReadingOf(ReadingPageOf(m.calls[0].call));
    if (!r) return Answer(m.sequence, proto::ScreenAnswerKind::NotAllowed, {});
    USFXGameModeBase* mode = ModeAt(CurrentModeIndex());
    USFXGameModeBase_execShowSquadGui_Parms p{};
    p.bShow = 1;
    g_byClient = true;
    if (mode) CallFunction(mode, r->keyExec, &p, true);
    g_byClient = false;
    if (!g_host.on || !(FollowedPanels() & r->panel)) {
        char const* refused = RefusedBy();
        Log("screens: player %d's request %u for our %s's opener: our %s(true) brought nothing up (our own tests: %s): refused", net::RequestSlot() + 1, m.sequence, r->word,
            R::MenuCallName(r->key), refused ? refused : "a panel of ours up, or the mode's own");
        return Answer(m.sequence, proto::ScreenAnswerKind::CantOpen, {});
    }
    Log("screens: player %d's request %u for our %s's opener: our %s opened by our own %s(true) (opener %u)", net::RequestSlot() + 1, m.sequence, r->word, r->word, R::MenuCallName(r->key),
        g_host.opener);
    Event(net::SlotName(net::RequestSlot()) + L" opened the " + r->name);
    Answer(m.sequence, proto::ScreenAnswerKind::Accepted, {});
}

void RunOpen(proto::ScreenRequest const& m) {
    bool const inv = m.calls[0].call == R::MenuCall::ShowEquipmentGui;
    USFXGameModeBase* mode = ModeAt(CurrentModeIndex());
    USFXGameModeBase_execShowSquadGui_Parms p{};
    p.bShow = 1;
    g_byClient = true;
    if (mode) CallFunction(mode, inv ? L"ShowEquipmentGui" : L"ShowSquadGui", &p, true);
    g_byClient = false;
    if (!g_host.on || !(FollowedPanels() & (inv ? R::kMenuInventory : R::kMenuCharacterRecord))) {
        Log("screens: player %d's request %u for our opener: our %s(true) brought nothing up (our own tests): refused", net::RequestSlot() + 1, m.sequence, inv ? "ShowEquipmentGui" : "ShowSquadGui");
        return Answer(m.sequence, proto::ScreenAnswerKind::CantOpen, {});
    }
    if (inv) {
        g_second = {g_host.opener, false, true, net::RequestSlot()};
        Log("screens: player %d's request %u for our opener: our inventory opened by our own ShowEquipmentGui(true) (opener %u); the member change to its "
            "companion waits for our movie's start",
            net::RequestSlot() + 1, m.sequence, g_host.opener);
        Event(net::SlotName(net::RequestSlot()) + L" opened the inventory");
        return Answer(m.sequence, proto::ScreenAnswerKind::Accepted, {});
    }
    g_second = {g_host.opener, false, false, net::RequestSlot()};
    Log("screens: player %d's request %u for our opener: our character screen opened by our own ShowSquadGui(true) (opener %u); the member change "
        "to its companion waits for our view item",
        net::RequestSlot() + 1, m.sequence, g_host.opener);
    Event(net::SlotName(net::RequestSlot()) + L" opened the squad screen");
    Answer(m.sequence, proto::ScreenAnswerKind::Accepted, {});
}

void SecondStep() {
    if (!g_second.opener) return;
    if (!g_host.on || g_host.opener != g_second.opener) return void(g_second = {});
    if (g_second.inventory) {
        if (!inventory::Started()) return;
        if (inventory::LootPanel() || inventory::BoxPanel(true)) return;
        if (!std::exchange(g_second.viewSeen, true)) return;
        int const slot = g_second.slot;
        g_second = {};
        UBioSFHandler* h = inventory::HandlerOf(R::MenuCall::Inventory);
        int const k = SquadIndexOf(net::PartnersCompanion(slot));
        inventory::View const v = inventory::ReadView();
        if (!h || k < 0) return void(Log("screens: player %d's I's second step: %s, so its member change doesn't run", slot + 1, !h ? "our inventory has no handler" : "its player has no companion of our squad"));
        if (v.member == k) return void(Log("screens: player %d's I's second step: our inventory shows its companion already (%s)", slot + 1, inventory::ViewText(v).c_str()));
        if (v.member != 0) return void(Log("screens: player %d's I's second step: our view moved from its start first (%s): no member change for it", slot + 1, inventory::ViewText(v).c_str()));
        g_byClient = true;
        CallHandleEvent(h, 15, {std::to_string(k)});
        g_byClient = false;
        return void(Log("screens: player %d's I's second step: our inventory's member change to its companion %d (%s now)", slot + 1, k, inventory::ViewText(inventory::ReadView()).c_str()));
    }
    if (!g_host.viewed) return;
    if (!std::exchange(g_second.viewSeen, true)) return;
    int const slot = g_second.slot;
    g_second = {};
    UBioSFHandler_PCCharacterRecord* h = ScreenHandler();
    APawn* companion = net::PartnersCompanion(slot);
    int const k = SquadIndexOf(companion);
    uint8_t member = 0xFF;
    std::string tag;
    ReadView(&member, &tag);
    if (!h || k < 0) return void(Log("screens: player %d's U's second step: %s, so its member change doesn't run", slot + 1, !h ? "our screen has no handler" : "its player has no companion of our squad"));
    if (member == k) return void(Log("screens: player %d's U's second step: our screen's view is its companion already (%s)", slot + 1, ViewText(member, tag).c_str()));
    if (member != g_host.viewMember || tag != g_host.viewTag)
        return void(Log("screens: player %d's U's second step: our view moved from our view item's %s to %s first: no member change for it",
                        slot + 1, ViewText(g_host.viewMember, g_host.viewTag).c_str(), ViewText(member, tag).c_str()));
    g_byClient = true;
    CallHandleEvent(h, 9, {std::to_string(k)});
    g_byClient = false;
    ShowMember();
    Log("screens: player %d's U's second step: our member change to its companion %d (%s), run after our view item (%s)", slot + 1, k, TagOfPawn(companion).c_str(),
        ViewText(member, tag).c_str());
}

void OpenInvite(UBioSFPanel* wheel) {
    RestoreWheel(wheel, "our Invite Player");
    if (menu::InviteUp()) return Log("screens: our Invite Player: our box is up already (no second item)");
    if (Waited const w = WaitedPage(); w.page != R::kNoOwnPage) {
        g_waitedSlot = w.slot;
        Log("screens: our Invite Player refused: player %d is in its own %s", w.slot + 1, PageText(w.page).c_str());
        if (w.page == kOptionsPage) Refuse(kOptionsOnlyNote);
        return;
    }
    int free = 0;
    if (!net::Hosting(&free) || free <= 0) {
        Log("screens: our Invite Player refused: no player slot is free");
        return Refuse(kInviteFullNote);
    }
    if (!menu::InviteOpen()) return;
    if (!g_host.on) return;
    g_host.page = R::kOwnPageInvite, g_host.boxYes = false;
    Call c;
    c.fn = Fn::Wheel, c.command = kWheelPhoto;
    Record(c, R::MenuCall::Wheel, MenuPanels(), 0, false);
    if (g_hostLines++ < 200) Log("screens: the host in its own Invite Player box (its wheel's photo button): an item, player 2's copy waits on the wheel, taking no input");
}

void HostInviteBack() {
    g_host.page = R::kNoOwnPage;
    Call b;
    b.fn = Fn::Wheel;
    Record(b, R::MenuCall::OwnPageBack, MenuPanels(), 0, false);
    if (g_hostLines++ < 200) Log("screens: the host back on its wheel from its own Invite Player box: an item, player 2's copy takes input again");
}

void HostWheelFrame() {
    bool const session = net::HostWithPartner();
    for (int slot = 1; slot <= net::kPlayerSlots; ++slot)
        if (!g_host.on || !session || !net::SlotConnected(slot)) g_host.playerPage[slot - 1] = R::kNoOwnPage;
    UBioSFPanel* wheel = Up("MenuBrowser");
    if (!wheel) {
        g_hostPhoto = g_hostOptionsOnly = g_hostInvite = false;
        return;
    }
    if (std::exchange(g_hostInvite, false)) OpenInvite(wheel);
    if (std::exchange(g_hostPhoto, false)) {
        Refuse(kPhotoNote);
        RestoreWheel(wheel, "our photo mode button refused");
    }
    if (std::exchange(g_hostOptionsOnly, false)) {
        Refuse(kOptionsOnlyNote);
        RestoreWheel(wheel, "a button of our options-only wheel refused");
    }
    if (!session) {
        OfferOptionsOnly(wheel, false);
        uilock::Wait(wheel, nullptr);
        return uilock::EndCatch(wheel, "no session: the game alone");
    }
    WheelWait();
}

void HostReadingView(ReadingPage const& r) {
    if (!g_host.on || !(g_host.readingViewDue & r.panel) || !(FollowedPanels() & r.panel) || !r.started()) return;
    g_host.readingViewDue &= static_cast<uint8_t>(~r.panel);
    Call v;
    v.arguments = r.viewArguments();
    Record(v, r.view, MenuPanels(), 0, false);
    if (g_hostLines++ < 200) Log("screens: the host's %s started (%s): its view item", r.word, ArgumentsText(v.arguments).c_str());
}

void HostRebuild() {
    if (!g_rebuild.due) return;
    if (g_host.on && (FollowedPanels() & R::kMenuShop)) {
        if (inventory::BoxPanel(true)) return;
        char const* const what = g_rebuild.what;
        g_rebuild = {};
        net::HostProgressionCompare();
        if (!HostShopSection("a write of our world's under it")) return;
        Call c;
        c.shopStart = shop::View();
        g_rebuild.running = true;
        char const* const why = shop::Rebuild();
        g_rebuild.running = false;
        if (why) return void(Log("screens: WARNING our rebuild of our followed shop after %s: %s: no item", what ? what : "a write", why));
        Record(c, R::MenuCall::ShopRebuild, MenuPanels(), 0, false);
        if (g_invHostLines++ < 200)
            Log("screens: the host's shop rebuilt after its world's %s outside the shop's commands (%s): an item", what ? what : "write",
                shop::ViewText(shop::View()).c_str());
        return;
    }
    bool const inventoryUp = FollowedPanels() & R::kMenuInventory;
    bool const scriptLoot = !inventoryUp && inventory::ScriptLoot() && (FollowedPanels() & R::kMenuLoot);
    if (!g_host.on || (!inventoryUp && !scriptLoot)) return void(g_rebuild = {});
    if (inventory::BoxPanel(true) || (inventoryUp && !inventory::AtRest(-1)) || (inventory::LootPanel() && !inventory::LootStarted())) return;
    char const* const what = g_rebuild.what;
    g_rebuild = {};
    uint8_t const parts = inventory::RebuildParts();
    if (!parts) return;
    net::HostProgressionCompare();
    if (scriptLoot && inventory::ScriptLootList() == R::kLootMomentary && !HostLootSection("a write of our world's under it")) return;
    Call c;
    inventory::View const v = inventory::ReadView();
    c.member = v.member, c.memberTag = v.tag, c.slot = v.slot, c.xmodSlot = (parts & R::kInvRebuildXMods) ? v.xmodSlot : 0xFF;
    g_rebuild.running = true;
    char const* const why = inventory::RebuildLists(parts);
    g_rebuild.running = false;
    if (why) return void(Log("screens: WARNING our rebuild of our followed inventory's lists after %s: %s: no item", what ? what : "a write", why));
    if (!g_host.on || !MenuPanels())
        return void(Log("screens: our rebuild after %s: its Loot populate took all and closed our followed screen (its own item): no rebuild item", what ? what : "a write"));
    c.command = inventory::LootPanel() && inventory::LootStarted() ? parts : static_cast<uint8_t>(parts & ~R::kInvRebuildLoot);
    Record(c, R::MenuCall::InventoryRebuild, MenuPanels(), 0, false);
    if (g_invHostLines++ < 200)
        Log("screens: the host's lists rebuilt under its followed inventory after its world's %s outside the screen's commands (parts %u, %u as they "
            "stand after it, on %s): an item",
            what ? what : "write", parts, c.command, inventory::ViewText(v).c_str());
}

void HostClicksFrame() {
    HostWheelFrame();
    bool const inventoryUp = FollowedPanels() & R::kMenuInventory;
    bool const shopUp = FollowedPanels() & R::kMenuShop;
    if (g_host.on && shopUp) shop::WrapMovie();
    if (g_host.on && (inventoryUp || (FollowedPanels() & R::kMenuLoot) || shopUp) && net::HostWithPartner()) {
        if (inventoryUp) inventory::WrapMovie();
        if (FollowedPanels() & R::kMenuLoot) inventory::WrapLoot();
        HostRebuild();
        if (inventoryUp) inventory::KeepMovieView("our");
        if (inventoryUp) HostSelection();
        HostLootSelection();
    } else {
        g_rebuild = {};
    }
    for (ReadingPage const& r : kReadingPages) {
        bool const followed = g_host.on && (FollowedPanels() & r.panel);
        r.hostFrameStart(followed);
        if (followed) HostReadingView(r);
    }
    if (!g_host.on) return void(g_second = {});
    SecondStep();
}

}

bool Install() {
    for (Watched& w : g_watched) {
        UObject* o = EngineFindObject(w.path);
        if (!o || !o->IsA(UFunction::StaticClass()))
            return Log("screens: WARNING %s not found: the host's character screen can't be followed", w.path), false;
        w.function = static_cast<UFunction*>(o);
    }
    size_t menus = 0;
    g_photoFn = nullptr;
    for (UFunction*& f : g_readingFns) f = nullptr;
    for (Watched const& w : g_watched) {
        if (w.fn == Fn::TryEnterPhotoMode) g_photoFn = w.function;
        if (w.fn == Fn::InvSort) g_sortFn = w.function;
        if (w.fn == Fn::InvJunk) g_junkFn = w.function;
        for (size_t i = 0; i < kReadingCount; ++i)
            if (w.fn == kReadingPages[i].keyFn) g_readingFns[i] = w.function;
        if (w.fn == Fn::ShowMenuGui && menus < std::size(g_menuFns)) g_menuFns[menus] = w.function;
        menus += w.fn == Fn::ShowMenuGui;
    }
    bool const keys = std::all_of(std::begin(g_readingFns), std::end(g_readingFns), [](UFunction* f) { return f != nullptr; });
    if (!g_photoFn || !keys || menus != std::size(g_menuFns))
        return Log("screens: WARNING the watched table has %zu ShowMenuGui (we compare %zu) and %s TryEnterPhotoMode: the host's character screen can't be followed",
                   menus, std::size(g_menuFns), g_photoFn ? "its" : "no"),
               false;
    UClass* const classes[] = {UBioSFHandler::StaticClass(), UBioSFHandler_PCCharacterRecord::StaticClass(), UBioSFHandler_CharacterRecord::StaticClass(),
                               UBioSFHandler_SharedIGG::StaticClass(), UBioSFHandler_BrowserWheel::StaticClass(), USFXGameModeDefault::StaticClass(),
                               USFXGameModeVehicle::StaticClass(),
                               ABioPlayerController::StaticClass(), ABioWorldInfo::StaticClass(), UMassEffectGuiManager::StaticClass()};
    for (UClass* c : classes)
        if (!c) return Log("screens: WARNING a handler or mode class isn't found: the host's character screen can't be followed"), false;
    UObject* notice = EngineFindObject("SFXGame.BioEventNotifier.OnTalentNoticeInput");
    if (!notice || !notice->IsA(UFunction::StaticClass()))
        return Log("screens: WARNING BioEventNotifier.OnTalentNoticeInput not found: the host's talent notices can't be followed"), false;
    g_noticeInput = static_cast<UFunction*>(notice);
    UObject* canPause = EngineFindObject("SFXGame.SFXGameModeBase.CanPause");
    if (!canPause || !canPause->IsA(UFunction::StaticClass()))
        return Log("screens: WARNING SFXGameModeBase.CanPause not found: the host's openers can't take the host's pause answer"), false;
    g_canPauseFn = static_cast<UFunction*>(canPause);
    if (!loaderguard::Available()) return Log("screens: WARNING no loader guard: the input lock not wrapped"), false;
    if (!wrap::Wrap(g_lock, &LockWrapper) || wrap::IndexMissed(g_lock))
        return Log("screens: WARNING WorldInfo.GetInputLock not wrapped: the host's lock answers can't be carried"), false;
    Log("screens: WorldInfo.GetInputLock wrapped (its entry rva 0x%llx, native index %d%s): the host's answers go with its followed calls",
        static_cast<unsigned long long>(reinterpret_cast<uintptr_t>(g_lock.original) - reinterpret_cast<uintptr_t>(GetModuleHandleW(nullptr))),
        g_lock.function->iNative, g_lock.indexed ? ", its GNatives entry too" : "");
    return true;
}

void Uninstall() {
    wrap::Unwrap(g_lock);
}

void OnRank(int32_t talent) {
    if (g_rankInto && *g_rankInto < 0 && talent >= 0) *g_rankInto = talent;
}

bool WatchingRanks() {
    return g_rankInto != nullptr;
}

void OnScriptCall(UObject* self, FFrame* stack) {
    Fn const fn = WatchedFn(stack->Node);
    if (fn == Fn::Count) return;
    if (g_open.empty() && !lockstep::Driven() && readscreen::InCommand()) return;
    if (g_open.empty() && !lockstep::Driven()) HostLootOpener(), HostShopOpener(), HostLockerOpener(), HostSpecializationOpener();
    g_open.push_back(stack);
    if (g_open.size() > 1) return;
    Call& c = g_call;
    c = {};
    c.fn = fn;
    c.before = FollowedPanels();
    switch (c.fn) {
        case Fn::ShowSquadGui:
        case Fn::ShowEquipmentGui:
        case Fn::ShowMapGui:
        case Fn::ShowJournalGui:
        case Fn::ShowCodexGui:
            c.command = stack->Locals && (*reinterpret_cast<uint32_t const*>(stack->Locals) & 1) ? 1 : 0;
            c.mode = ModeIndexOf(self);
            break;
        case Fn::TryEnterPhotoMode:
        case Fn::ShowMenuGui: c.mode = ModeIndexOf(self); break;
        case Fn::QuitBox:
            c.command = stack->Locals && (*reinterpret_cast<uint32_t const*>(stack->Locals) & 1) ? 1 : 0;
            if (lockstep::Driven() && c.command && (g_our.page == R::kOwnPageExitBox || g_our.page == R::kOwnPageMainMenuBox)) g_our.boxYes = true;
            break;
        case Fn::ToggleHelmet: {
            c.handler = 0xFF;
            UBioSFPanel* panel = self && self->IsA(UBioSFHandler::StaticClass()) ? static_cast<UBioSFHandler*>(self)->oPanel : nullptr;
            for (unsigned k = 0; panel && k < panel->ScriptHandlers.Count() && k < 0xFF; ++k)
                if (panel->ScriptHandlers.GetData()[k] == self) c.handler = static_cast<uint8_t>(k);
            break;
        }
        case Fn::Wheel:
        case Fn::CharacterRecord:
        case Fn::SharedIGG:
        case Fn::LockerClose:
        case Fn::Inventory:
        case Fn::XMods:
        case Fn::Loot:
        case Fn::Shop:
        case Fn::Specialization:
            ReadCommand(stack, &c.command, &c.arguments);
            if (c.fn == Fn::Wheel && c.command == 1 && !c.arguments.empty() && self && self->IsA(UBioSFHandler_BrowserWheel::StaticClass())) {
                int const page = atoi(c.arguments[0].c_str());
                char const* tag = page >= 0 && page < 8 ? static_cast<UBioSFHandler_BrowserWheel*>(self)->lstPages[page].Tag.GetName() : nullptr;
                c.page = tag && !strcmp(tag, "CharacterRecord") ? R::kMenuCharacterRecord : tag && !strcmp(tag, "Inventory") ? R::kMenuInventory : 0;
                for (ReadingPage const& r : kReadingPages)
                    if (tag && !strcmp(tag, r.tag)) c.page = r.panel;
            }
            break;
        case Fn::InvJunk:
            if (BYTE const* locals = stack->Locals) {
                auto const* p = reinterpret_cast<UBioSFHandler_Inventory_execMarkItemAsJunk_Parms const*>(locals);
                c.command = p->val & 1 ? 1 : 0;
                c.arguments.push_back(std::to_string(p->Index));
            }
            break;
        case Fn::InvBox:
            if (BYTE const* locals = stack->Locals) {
                auto const* p = reinterpret_cast<UBioSFHandler_Inventory_execEquipItemProcessDoubleCheck_Parms const*>(locals);
                c.command = p->bYPressed & 1 ? msgbox::kY : p->bAcceptedXferOption & 1 ? msgbox::kA : msgbox::kB;
                char const* name = stack->Node->Name.GetName();
                uint8_t const kind = !name                                              ? R::kInvBoxes
                                     : !strcmp(name, "EquipItemProcessDoubleCheck")     ? R::kInvBoxEquip
                                     : !strcmp(name, "SalvageItemProcessDoubleCheck")   ? R::kInvBoxSalvage
                                     : !strcmp(name, "SalvageXModProcessDoubleCheck")   ? R::kInvBoxXModSalvage
                                     : !strcmp(name, "LootSalvageItemProcessDoubleCheck") ? R::kInvBoxLootSalvage
                                     : !strcmp(name, "SellItemDelegate")                ? R::kInvBoxShopSale
                                     : !strcmp(name, "ConfirmSellAllJunk")              ? R::kInvBoxShopJunk
                                                                                        : R::kInvBoxes;
                c.arguments.push_back(std::to_string(kind));
            }
            break;
        default: break;
    }
    if (!lockstep::Driven() && c.fn == Fn::Specialization && c.command == 1 && g_host.on && g_specKey.valid)
        agree::OnHostBoxAnswer(g_specKey.key, c.arguments.empty() || atoi(c.arguments[0].c_str()) == 0);
    if (lockstep::Driven()) {
        bool const command = c.fn == Fn::Wheel || c.fn == Fn::CharacterRecord || c.fn == Fn::SharedIGG || c.fn == Fn::ToggleHelmet || c.fn == Fn::ApplyOrNot ||
                             c.fn == Fn::Inventory || c.fn == Fn::XMods || c.fn == Fn::Loot || c.fn == Fn::InvBox || c.fn == Fn::Shop || c.fn == Fn::ShopExt ||
                             c.fn == Fn::LockerClose || c.fn == Fn::Specialization;
        bool const quit = c.fn == Fn::Wheel && g_leave && c.command == g_leave;
        if (!command || quit || !g_our.on || g_applying > 0 || OwnStart(c.fn, c.command) || !self || !self->IsA(UBioSFHandler::StaticClass())) return;
        UBioSFPanel* panel = static_cast<UBioSFHandler*>(self)->oPanel;
        if (c.fn == Fn::InvBox) panel = inventory::Panel() ? inventory::Panel() : inventory::LootPanel() ? inventory::LootPanel() : shop::Panel();
        if (!panel || (panel != Up("CharacterRecord") && panel != Up("MenuBrowser") && panel != inventory::Panel() && panel != inventory::LootPanel() &&
                       panel != shop::Panel() && panel != specialization::Panel()))
            return;
        Log("screens: WARNING player 2's own %s(%u, %s) into its copy of the host's followed screen: a divergence", FnName(c.fn), c.command,
            ArgumentsText(c.arguments).c_str());
        if (!std::exchange(g_our.ownLogged, true)) net::Diverged("player 2's own command into its copy of the host's followed screen");
        return;
    }
    if (CarriesView(CallOf(c.fn)) && g_host.on && !OwnStart(c.fn, c.command)) {
        HostView();
        ReadView(&c.member, &c.memberTag);
    }
    if (g_host.on && (FollowedPanels() & R::kMenuShop)) {
        c.shopStart = shop::View();
        if (c.fn == Fn::Shop) c.rows = shop::RowsOf(c.command, c.arguments);
    }
    if (R::InventoryCall(CallOf(c.fn)) && g_host.on && !OwnStart(c.fn, c.command)) {
        inventory::View const v = inventory::ReadView();
        c.member = v.member, c.memberTag = v.tag, c.slot = v.slot, c.xmodSlot = c.fn == Fn::XMods ? v.xmodSlot : 0xFF;
        c.rows = inventory::RowsOf(CallOf(c.fn), c.command, c.arguments);
    }
    g_rankInto = &c.talent;
}

void OnScriptReturn(UObject*, FFrame* stack) {
    if (g_open.empty() || g_open.back() != stack) return;
    g_open.pop_back();
    if (!g_open.empty()) return;
    if (g_rankInto == &g_call.talent) g_rankInto = nullptr;
    Call const c = std::move(g_call);
    g_call = {};
    if (!lockstep::Driven()) return HostCallEnded(c);
    if (g_our.on && (c.fn == Fn::Inventory || c.fn == Fn::XMods) && OwnStart(c.fn, c.command)) {
        g_our.panels = MenuPanels();
        Mark(g_our.panels);
    }
}

void OnProcessEvent(UObject*, UFunction* function, void* parms) {
    if (!function || function != g_noticeInput || !parms) return;
    auto const* p = static_cast<UBioEventNotifier_execOnTalentNoticeInput_Parms const*>(parms);
    if (!lockstep::Driven()) {
        if (!g_host.on) return;
        Call c;
        c.command = p->bAPressed ? msgbox::kA : msgbox::kB;
        Record(c, R::MenuCall::Notice, FollowedPanels(), 0, false);
        if (g_hostLines++ < 200) Log("screens: the host's answer %s to its talent notice on its followed screen: an item", p->bAPressed ? "A" : "B");
        return;
    }
    if (!g_our.on || g_applying) return;
    Log("screens: WARNING player 2's own answer %s to its talent notice under its copy of the host's followed screen: a divergence", p->bAPressed ? "A" : "B");
    if (!std::exchange(g_our.ownLogged, true)) net::Diverged("player 2's own answer to its talent notice under its copy of the host's followed screen");
}

void FrameEnd() {
    uint8_t const leave = std::exchange(g_leave, 0);
    if (leave == kWheelTitleMenu) LeaveByMenu(leave);
    else if (leave == kWheelLauncher) Log("screens: our exit by the wheel (its 6: the launcher, our game's own): we leave the session at the game's exit");
}

void FrameStart() {
    if (!g_open.empty()) {
        Log("screens: WARNING %zu watched calls open at a frame start (their return unseen): cleared", g_open.size());
        g_open.clear(), g_call = {};
    }
    g_rankInto = nullptr, g_run = nullptr;
    WheelGrey();
    if (!lockstep::Driven()) {
        g_our = {}, g_lootReplayed = {}, g_shopReplayed = {}, g_shopOurs = {}, g_lockerReplayed = {}, g_specReplayed = {};
        g_ourMarks.clear();
        HostLootOpener();
        HostShopOpener();
        HostLockerOpener();
        HostSpecializationOpener();
        uint32_t world = 0, pass = 0;
        bool inPass = false;
        if (!g_host.on) return HostClicksFrame();
        if (!rec::Position(&world, &pass, &inPass) || world != g_host.world) {
            g_host = {};
            return HostClicksFrame();
        }
        if (g_host.page == R::kOwnPageInvite && !menu::InviteUp() && Up("MenuBrowser")) HostInviteBack();
        if (g_host.page != R::kNoOwnPage) {
            bool const box = g_host.page == R::kOwnPageExitBox || g_host.page == R::kOwnPageMainMenuBox;
            bool const invite = g_host.page == R::kOwnPageInvite;
            if (box ? (!QuitBoxUp() && !g_host.boxYes) || !Up("MenuBrowser") : invite ? !menu::InviteUp() || !Up("MenuBrowser") : !OwnPageUp()) {
                Log("screens: WARNING the host's own %s is gone outside every call we follow (%s up): our own divergence", PageText(g_host.page).c_str(),
                    PanelsText(FollowedPanels()).c_str());
                net::DivergedHere("the host's own page of its followed wheel went outside every call we follow");
                g_host = {};
                return HostClicksFrame();
            }
        }
        uint16_t const now = MenuPanels();
        if (now != g_host.panels) {
            Log("screens: WARNING the host's followed screen changed outside every call we follow (%s up after its last item, %s now): our own divergence",
                PanelsText(g_host.panels).c_str(), PanelsText(now).c_str());
            net::DivergedHere("the host's followed screen changed outside every call we follow");
            g_host = {};
            return HostClicksFrame();
        }
        HostView();
        if (g_host.panels & R::kMenuSpecialization) specialization::WrapMovie();
        HostClicksFrame();
        return;
    }
    g_host = {}, g_second = {}, g_lootDue = {}, g_shopDue = {}, g_shopMovieCall = {}, g_hostShopStarted = false, g_lockerDue = {}, g_specDue = {};
    if (g_lootReplayed.panel.Kept() && !g_lootReplayed.panel.Is(inventory::ScriptLoot())) {
        Log("screens: the loot screen our replay of the host's pass %u opened went before the host's opener item", g_lootReplayed.pass);
        g_lootReplayed = {};
    }
    if (g_shopReplayed.panel.Kept() && !g_shopReplayed.panel.Is(shop::Panel())) {
        Log("screens: the shop our replay of the host's pass %u opened went before the host's opener item", g_shopReplayed.pass);
        g_shopReplayed = {};
    }
    if (shop::Panel()) shop::WrapMovie();
    else g_shopOurs = {};
    if (g_lockerReplayed.panel.Kept() && !g_lockerReplayed.panel.Is(inventory::Locker())) {
        Log("screens: the crew locker our replay of the host's pass %u opened went before the host's opener item", g_lockerReplayed.pass);
        g_lockerReplayed = {};
    }
    if (LockerToBe()) inventory::WrapMovie();
    if (g_specReplayed.panel.Kept() && !g_specReplayed.panel.Is(specialization::Panel())) {
        counters::Add("screens: specialization screen gone before the opener", {}, "pass %u", g_specReplayed.pass);
        Log("screens: the specialization screen our replay of the host's pass %u opened went before the host's opener item", g_specReplayed.pass);
        g_specReplayed = {};
    }
    if (SpecializationToBe() || (g_our.on && (g_our.panels & R::kMenuSpecialization))) specialization::WrapMovie();
    if (!g_our.on && !specialization::Panel()) g_specKey = {};
    ClientClicksFrame();
    if (!net::ClientInSession()) g_ourMarks.clear();
    else if (std::string const gone = TakeOurEnds(); !gone.empty()) {
        if (g_our.on) return OursDiverged("our copy of the host's followed menu lost a panel with no decision of the host's");
        net::Diverged("our copy of the host's followed menu lost a panel with no decision of the host's");
    }
    if (!g_our.on) return;
    APlayerController* const pc = LocalPlayerController();
    if (net::ClientLoading() || !pc || !g_our.world0.Is(pc->WorldInfo)) {
        Log("screens: our copy of the host's followed menu went with our load");
        g_our.on = false, g_our.panels = 0, g_our.state = kismetbox::Copy::Closed, g_our.page = g_our.hostPage = R::kNoOwnPage;
        return;
    }
    if ((g_our.panels & R::kMenuSpecialization) && specialization::CopyFaded())
        return OursDiverged("our copy of the host's specialization screen ran its own fade (an Accept before our wraps): it takes no pick");
    if (g_our.page != R::kNoOwnPage) {
        bool const box = g_our.page == R::kOwnPageExitBox || g_our.page == R::kOwnPageMainMenuBox;
        bool const wheelUp = Up("MenuBrowser") != nullptr;
        if (wheelUp && (box ? !QuitBoxUp() && !g_our.boxYes : !OwnPageUp())) {
            uint8_t const was = std::exchange(g_our.page, R::kNoOwnPage);
            Mark(MenuPanels());
            SendBack(box ? "our quit box's no" : "our own page's back");
            if (g_ourLines++ < 200) Log("screens: our own %s ended, our wheel up again and marked shared", PageText(was).c_str());
        } else if (!wheelUp && !OwnPageUp()) {
            g_our.page = R::kNoOwnPage;
            return OursDiverged("our own page of the host's followed wheel went with no wheel of ours after it");
        }
    }
    if (MenuPanels() != g_our.panels) return OursDiverged("our copy of the host's followed menu changed without the host's call");
    WheelWait();
    g_inv.startSkips = 0, g_inv.x16Skip = false;
    if (g_our.panels & R::kMenuInventory) {
        Mark(g_our.panels);
        inventory::WrapMovie();
        if (g_clicks.out.empty() && g_clicks.held.empty()) inventory::KeepMovieView("our copy's");
        SelectionBack(false);
    }
    if (g_our.panels & R::kMenuLoot) {
        inventory::WrapLoot();
        SelectionBack(true);
    }
    if (g_our.panels & R::kMenuShop) {
        Mark(g_our.panels);
        UBioSFHandler_Shop* h = shop::Handler();
        if (h && g_shopOurs.started && g_clicks.out.empty() && g_clicks.held.empty() && g_clicks.batch.empty() && !inventory::BoxPanel(true) &&
            shop::ActiveRow() != h->m_currentGUIIndex && shop::Shown(h->m_currentGUIIndex)) {
            int const was = shop::ActiveRow();
            Apply apply;
            shop::SetActiveRow(h->m_currentGUIIndex);
            if (g_shopFollowLines++ < 200) Log("screens: our shop copy's movie's row %d moved to its handler's %d", was, h->m_currentGUIIndex);
        }
    }
    msgbox::Box box;
    if (NoticeBox(&box) && !uilock::IsMarked(box.panel)) {
        Share(box.panel, kNoticeCatch);
        if (g_ourLines++ < 200) Log("screens: our copy's talent notice up: marked shared, the first answer of either player's closes it");
    }
}

uint32_t NextOpener(uint32_t world) {
    if (world != g_openerWorld) g_openerWorld = world, g_openers = 0;
    return ++g_openers;
}

mecoop::proto::PausedUnit HostPausedUnit(uint8_t* world, uint32_t* pass, uint32_t* opener) {
    if (tutorialbox::HostPausedUnit(world, pass, opener)) return proto::PausedUnit::Menu;
    if (!g_host.on || !MenuPanels()) return proto::PausedUnit::None;
    *world = static_cast<uint8_t>(g_host.world), *pass = g_host.pass, *opener = g_host.opener;
    return proto::PausedUnit::Menu;
}

bool HostPassStarts(R::UnitRuns* runs) {
    uint8_t world = 0;
    uint32_t pass = 0, opener = 0;
    if (tutorialbox::HostPausedUnit(&world, &pass, &opener)) return runs->unit = R::HeldUnit::Menu, runs->pass = pass, runs->opener = opener, true;
    if (lockstep::Driven() || !g_host.on || !MenuPanels()) return false;
    runs->unit = R::HeldUnit::Menu, runs->pass = g_host.pass, runs->opener = g_host.opener;
    return true;
}

bool HostMenuOn() {
    return g_host.on && !lockstep::Driven();
}

UBioSFPanel* HostPanel() {
    if (!g_host.on || lockstep::Driven()) return nullptr;
    if (UBioSFPanel* sp = shop::Panel(); sp && (FollowedPanels() & R::kMenuShop)) return sp;
    if (UBioSFPanel* sp = specialization::Panel(); sp && (FollowedPanels() & R::kMenuSpecialization)) return sp;
    if (UBioSFPanel* loot = inventory::LootPanel()) return loot;
    if (UBioSFPanel* page = PagePanel()) return page;
    return Up("MenuBrowser");
}

UBioSFPanel* HostNotice() {
    if (!g_host.on || lockstep::Driven()) return nullptr;
    msgbox::Box box;
    if (NoticeBox(&box)) return box.panel;
    return (FollowedPanels() & (R::kMenuInventory | R::kMenuLoot | R::kMenuShop)) ? inventory::BoxPanel() : nullptr;
}

bool Applying() {
    return g_applying > 0;
}

bool HostInCall() {
    return !g_open.empty() && !lockstep::Driven();
}

void HostWrote(char const* what) {
    if (lockstep::Driven() || g_rebuild.running || !g_host.on || !(g_host.panels & (R::kMenuInventory | R::kMenuLoot | R::kMenuShop)) || !g_open.empty() ||
        g_shopMovieCall.depth > 0)
        return;
    if (!std::exchange(g_rebuild.due, true)) g_rebuild.what = what;
}

bool HostLootOpened(uint32_t world, uint32_t pass) {
    if (lockstep::Driven() || !inventory::ScriptLoot()) return false;
    if (g_host.on) {
        Log("screens: WARNING our pass %u of world %u opened a loot screen over our followed menu (opener %u): not followed, our own divergence", pass, world,
            g_host.opener);
        net::DivergedHere("a loot screen our pass opened over our followed menu");
        return true;
    }
    g_lootDue = {true, world, pass};
    if (g_invHostLines++ < 200)
        Log("screens: our pass %u of world %u opened a loot screen (%s): the paused unit's form, its opener item next", pass, world,
            inventory::ScriptLootList() == R::kLootMomentary ? "the momentary loot" : inventory::ScriptLootList() == R::kLootPending ? "the pending loot" : "another list");
    return true;
}

bool ReplayLootOpened(uint8_t world, uint32_t pass) {
    UBioSFPanel* loot = lockstep::Driven() ? inventory::ScriptLoot() : nullptr;
    if (!loot) return false;
    if (g_our.on && uilock::IsMarked(loot)) return true;
    g_lootReplayed.panel = loot, g_lootReplayed.world = world, g_lootReplayed.pass = pass;
    counters::Add("screens: loot screen replayed", {}, "pass %u of world %u", pass, world);
    if (g_ourLines++ < 200)
        Log("screens: our replay of the host's pass %u opened a loot screen (%s): it holds us by its own players-only until the host's opener item makes it "
            "our shared copy",
            pass, inventory::ScriptLootList() == R::kLootMomentary ? "the momentary loot" : "the pending loot");
    return true;
}

bool HostShopOpened(uint32_t world, uint32_t pass) {
    if (lockstep::Driven() || !shop::HandlerReady()) return false;
    if (g_host.on) {
        Log("screens: WARNING our pass %u of world %u opened a shop over our followed menu (opener %u): not followed, our own divergence", pass, world, g_host.opener);
        net::DivergedHere("a shop our pass opened over our followed menu");
        return true;
    }
    g_shopDue = {true, world, pass};
    if (g_invHostLines++ < 200)
        Log("screens: our pass %u of world %u opened a shop (%s): the paused unit's form, its opener item next", pass, world, shop::ShopPath().c_str());
    return true;
}

bool ReplayShopOpened(uint8_t world, uint32_t pass) {
    UBioSFPanel* panel = lockstep::Driven() ? shop::Panel() : nullptr;
    if (!panel || !shop::HandlerReady()) return false;
    if (g_our.on && uilock::IsMarked(panel)) return true;
    g_shopReplayed.panel = panel, g_shopReplayed.world = world, g_shopReplayed.pass = pass;
    counters::Add("screens: shop replayed", {}, "pass %u of world %u", pass, world);
    if (g_ourLines++ < 200)
        Log("screens: our replay of the host's pass %u opened a shop (%s): it holds us by its own players-only until the host's opener item makes it our "
            "shared copy",
            pass, shop::ShopPath().c_str());
    return true;
}

bool HostShop() {
    return !lockstep::Driven() && g_host.on && shop::Panel() && (FollowedPanels() & R::kMenuShop);
}

bool HostLockerOpened(uint32_t world, uint32_t pass) {
    if (lockstep::Driven() || !inventory::Locker()) return false;
    if (g_host.on) {
        Log("screens: WARNING our pass %u of world %u opened a crew locker over our followed menu (opener %u): not followed, our own divergence", pass, world,
            g_host.opener);
        net::DivergedHere("a crew locker our pass opened over our followed menu");
        return true;
    }
    g_lockerDue = {true, world, pass};
    if (g_invHostLines++ < 200)
        Log("screens: our pass %u of world %u opened a crew locker (its member %s): the paused unit's form, its opener item next", pass, world,
            inventory::LockerTag().c_str());
    return true;
}

bool ReplayLockerOpened(uint8_t world, uint32_t pass) {
    UBioSFPanel* panel = lockstep::Driven() ? inventory::Locker() : nullptr;
    if (!panel) return false;
    if (g_our.on && uilock::IsMarked(panel)) return true;
    g_lockerReplayed.panel = panel, g_lockerReplayed.world = world, g_lockerReplayed.pass = pass;
    counters::Add("screens: crew locker replayed", {}, "pass %u of world %u", pass, world);
    if (g_ourLines++ < 200)
        Log("screens: our replay of the host's pass %u opened a crew locker (its member %s): it holds us by its own players-only until the host's opener "
            "item makes it our shared copy",
            pass, inventory::LockerTag().c_str());
    return true;
}

bool HostLocker() {
    return !lockstep::Driven() && g_host.on && inventory::Locker() && (FollowedPanels() & R::kMenuInventory);
}

bool LockerWaiting() {
    if (!lockstep::Driven() || g_our.on) return false;
    UBioSFPanel* panel = inventory::Locker();
    return panel && g_lockerReplayed.panel.Is(panel);
}

bool LockerToBe() {
    return lockstep::Driven() && !g_our.on && inventory::Locker();
}

bool HostSpecializationOpened(uint32_t world, uint32_t pass) {
    if (lockstep::Driven() || !specialization::Ready()) return false;
    if (g_host.on) {
        Log("screens: WARNING our pass %u of world %u opened a specialization screen over our followed menu (opener %u): not followed, our own divergence",
            pass, world, g_host.opener);
        net::DivergedHere("a specialization screen our pass opened over our followed menu");
        return true;
    }
    g_specDue = {true, world, pass};
    if (g_invHostLines++ < 200)
        Log("screens: our pass %u of world %u opened a specialization screen (%s): the paused unit's form, its opener item next", pass, world,
            specialization::Text().c_str());
    return true;
}

bool ReplaySpecializationOpened(uint8_t world, uint32_t pass) {
    UBioSFPanel* panel = lockstep::Driven() ? specialization::Panel() : nullptr;
    if (!panel) return false;
    if (g_our.on && uilock::IsMarked(panel)) return true;
    g_specReplayed.panel = panel, g_specReplayed.world = world, g_specReplayed.pass = pass;
    counters::Add("screens: specialization screen replayed", {}, "pass %u of world %u", pass, world);
    if (g_ourLines++ < 200)
        Log("screens: our replay of the host's pass %u opened a specialization screen (%s): it holds us by its own players-only until the host's opener "
            "item makes it our shared copy",
            pass, specialization::Text().c_str());
    if (std::exchange(g_specDropCopy, false)) {
        if (UMassEffectGuiManager* gui = Gui()) {
            unsigned char parms[16] = {};
            CallFunction(gui, L"HideSpecializationGui", parms, true);
        }
        Log("screens: test: our specialization screen from the host's pass %u closed by its own HideSpecializationGui before the host's opener item (a "
            "plant): %s",
            pass, specialization::Panel() ? "still up" : "gone");
    }
    return true;
}

bool HostSpecialization() {
    return !lockstep::Driven() && g_host.on && specialization::Panel() && (FollowedPanels() & R::kMenuSpecialization);
}

bool SpecializationWaiting() {
    if (!lockstep::Driven() || g_our.on) return false;
    UBioSFPanel* panel = specialization::Panel();
    return panel && g_specReplayed.panel.Is(panel);
}

bool SpecializationToBe() {
    return lockstep::Driven() && !g_our.on && specialization::Panel();
}

SpecShare SpecializationShare() {
    if (!lockstep::Driven()) return HostSpecialization() && (g_host.panels & R::kMenuSpecialization) && g_specKey.valid && agree::HostChecks() ? SpecShare::Shared
                                                                                                                                              : SpecShare::None;
    if (SpecializationToBe()) return SpecShare::ToBe;
    UBioSFPanel* panel = specialization::Panel();
    return g_our.on && (g_our.panels & R::kMenuSpecialization) && panel && uilock::IsShared(panel) ? SpecShare::Shared : SpecShare::None;
}

bool SpecializationKey(proto::AgreeBox* key) {
    if (!g_specKey.valid || SpecializationShare() != SpecShare::Shared) return false;
    *key = g_specKey.key;
    return true;
}

bool ShopWaiting() {
    if (!lockstep::Driven() || g_our.on) return false;
    UBioSFPanel* panel = shop::Panel();
    return panel && g_shopReplayed.panel.Is(panel);
}

bool ShopMovieBegin(uint8_t which, int row) {
    if (!lockstep::Driven()) {
        if (g_shopMovieCall.depth > 0) return ++g_shopMovieCall.depth, true;
        if (!g_host.on || !(FollowedPanels() & R::kMenuShop) || !g_open.empty() || g_rebuild.running) return true;
        g_shopMovieCall.depth = 1, g_shopMovieCall.which = which, g_shopMovieCall.row = row, g_shopMovieCall.start = shop::View();
        return true;
    }
    if (g_applying) return true;
    UBioSFPanel* panel = shop::Panel();
    if (!panel) return true;
    if (g_our.on && uilock::IsShared(panel)) {
        proto::ScreenCall c{R::MenuCall::ShopMovie, which, {}};
        R::ScreenRow basis = shop::RowAt(which == R::kShopJunk ? row : shop::ActiveRow());
        basis.argument = R::kShopBasis;
        c.rows.push_back(basis);
        if (which == R::kShopJunk) c.arguments.push_back(std::to_string(shop::JunkValue(row)));
        if (which == R::kShopCompare) c.arguments.push_back(shop::CompareOpen() ? "0" : "1");
        c.tab = static_cast<uint8_t>(shop::MovieTab());
        AddCall(std::move(c));
        if (g_invLines++ < 300) Log("screens: our shop copy's %s caught: a request (our movie on tab %u)", shop::MovieName(which), c.tab);
        return false;
    }
    if (ShopWaiting()) {
        counters::Add("screens: shop click dropped", {}, "%s before the opener", shop::MovieName(which));
        if (g_invLines++ < 300) Log("screens: our shop's %s before the host's opener item marked it shared: dropped", shop::MovieName(which));
        return false;
    }
    return true;
}

void ShopMovieEnd(uint8_t which, int) {
    if (lockstep::Driven() || g_shopMovieCall.depth == 0 || --g_shopMovieCall.depth > 0) return;
    ShopMovieCall const m = std::exchange(g_shopMovieCall, {});
    Call c;
    c.command = which, c.shopStart = m.start;
    if (which == R::kShopJunk) {
        R::ScreenRow r = shop::RowAt(m.row);
        r.argument = 0;
        c.rows.push_back(r);
        c.arguments.push_back(std::to_string(shop::JunkValue(m.row) == 0 ? 1 : 0));
    }
    if (which == R::kShopCompare) c.arguments.push_back(shop::CompareOpen() ? "1" : "0");
    Record(c, R::MenuCall::ShopMovie, MenuPanels(), 0, false);
    if (g_invHostLines++ < 200)
        Log("screens: the host's shop movie's %s(%s) on %s: an item%s, %s now", shop::MovieName(which), ArgumentsText(c.arguments).c_str(),
            shop::ViewText(m.start).c_str(), g_byClient ? " (player 2's request, run by us)" : "", shop::ViewText(shop::View()).c_str());
}

bool HostScriptLoot() {
    return !lockstep::Driven() && g_host.on && inventory::ScriptLoot() && (FollowedPanels() & R::kMenuLoot) && !(FollowedPanels() & R::kMenuInventory);
}

bool HoldsProgression() {
    return lockstep::Driven() && g_our.on && !g_our.runs;
}

bool ApplyUnitRuns(R::UnitRuns const& runs, uint32_t gap) {
    uint8_t world = 0;
    uint32_t replayed = 0;
    lockstep::ReplayedPass(&world, &replayed);
    bool const tutorial = tutorialbox::CopyOf(world, runs.pass, runs.opener) == kismetbox::Copy::Held;
    bool const held = tutorial || (g_our.on && Marked());
    if (!tutorial && (!held || !g_our.known || g_our.pass != runs.pass || g_our.opener != runs.opener)) {
        Log("screens: WARNING the host's pass %u runs with its followed menu of opener %u (after pass %u) up, and ours %s (our copy of opener %u after pass %u, %s up)",
            gap, runs.opener, runs.pass, !held ? "isn't up and marked" : !g_our.known ? "has no opener noted" : "is another opener's", g_our.opener, g_our.pass,
            PanelsText(FollowedPanels()).c_str());
        net::Diverged("the host's pass runs with its followed menu up, and our copy of it isn't up");
        return false;
    }
    if (!tutorial) g_our.runs = true;
    APlayerController* pc = LocalPlayerController();
    if (!pc || !pc->WorldInfo || !pc->WorldInfo->bPlayersOnly) return true;
    pc->WorldInfo->bPlayersOnly = false;
    Log("screens: the host's pass %u runs with its followed menu of opener %u up: our players-only off, our copy stays up and marked; the host's "
        "progression sections apply here as outside a screen from now on",
        gap, runs.opener);
    return true;
}

bool Marked() {
    if (!lockstep::Driven()) return false;
    if (tutorialbox::CopyUp()) return true;
    if (!g_our.on) return LootWaiting() || ShopWaiting() || LockerWaiting() || SpecializationWaiting();
    UBioSFPanel* w = Up("MenuBrowser");
    UBioSFPanel* c = Up("CharacterRecord");
    if ((w && uilock::IsMarked(w)) || (c && uilock::IsMarked(c))) return true;
    for (ReadingPage const& r : kReadingPages)
        if (UBioSFPanel* page = Up(r.tag); page && uilock::IsMarked(page)) return true;
    UBioSFPanel* i = inventory::Panel();
    if (i && uilock::IsMarked(i)) return true;
    UBioSFPanel* loot = inventory::ScriptLoot();
    UBioSFPanel* sp = shop::Panel();
    UBioSFPanel* spec = specialization::Panel();
    return (loot && uilock::IsMarked(loot)) || (sp && uilock::IsMarked(sp)) || (spec && uilock::IsMarked(spec));
}

bool LootWaiting() {
    if (!lockstep::Driven() || g_our.on) return false;
    UBioSFPanel* loot = inventory::ScriptLoot();
    return loot && g_lootReplayed.panel.Is(loot);
}

bool InventoryCopyUp() {
    if (!lockstep::Driven() || !g_our.on) return false;
    UBioSFPanel* i = inventory::Panel();
    return i && uilock::IsShared(i);
}

char const* PartnerPageWaited(int* slot) {
    UBioSFPanel* wheel = Up("MenuBrowser");
    if (!wheel || !uilock::IsWaiting(wheel)) return nullptr;
    Waited const w = WaitedPage();
    *slot = w.slot;
    return w.page != R::kNoOwnPage ? PageTag(w.page) : nullptr;
}

uint8_t PlayerPage(int slot) {
    return !lockstep::Driven() && g_host.on && slot >= 1 && slot <= net::kPlayerSlots ? g_host.playerPage[slot - 1] : R::kNoOwnPage;
}

bool WheelOffersOptions() {
    UBioSFPanel* wheel = Up("MenuBrowser");
    return wheel && uilock::IsWaiting(wheel) && OffersOptionsOnly(wheel);
}

bool HoldsUs() {
    return Marked() || InOwnPage();
}

bool CharacterCopyUp() {
    if (!lockstep::Driven() || !g_our.on) return false;
    UBioSFPanel* c = Up("CharacterRecord");
    return c && uilock::IsMarked(c);
}

bool InOwnPage() {
    return lockstep::Driven() && g_our.on && g_our.page != R::kNoOwnPage;
}

void Prepare(R::ScreenCommand const& item, uint32_t) {
    if (item.screen != R::Screen::CharacterRecord || !item.opener) return;
    ReadingPage const* r = ReadingKey(item.call) ? ReadingOf(ReadingPageOf(item.call)) : nullptr;
    CloseOwnMenu(item.opener, "its opener item here",
                 item.call == R::MenuCall::ShowMenuGui        ? kMenuOpenedNote
                 : r                                          ? r->openedNote
                 : item.call == R::MenuCall::ShowEquipmentGui ? kInvOpenedNote
                 : item.call == R::MenuCall::LootScreen       ? kLootOpenedNote
                 : item.call == R::MenuCall::ShopScreen       ? kShopOpenedNote
                 : item.call == R::MenuCall::LockerScreen     ? kLockerOpenedNote
                 : item.call == R::MenuCall::SpecializationScreen ? kSpecOpenedNote
                 : item.call == R::MenuCall::TutorialBox          ? kTutorialOpenedNote
                                                              : kOwnClosedNote);
}

std::string HoldFor(R::ScreenCommand const& item) {
    if (item.screen != R::Screen::CharacterRecord) return {};
    if (R::PersonalLootCall(item.call)) return loot::HoldFor(item);
    if (item.call == R::MenuCall::HackClose) return {};
    if (item.call == R::MenuCall::CarSeats) return {};
    if (item.call == R::MenuCall::TutorialAnswer) return {};
    if (item.call == R::MenuCall::TutorialBox) {
        if (inventory::Panel() && (g_inv.startsDue || !g_inv.startedPanel.Is(inventory::Panel()))) return "our inventory copy's start is still to come (its movie's next advance)";
        UBioSFPanel* screen = Up("CharacterRecord");
        return screen && !CharacterStarted(screen) ? "our character screen copy's movie hasn't run its start yet" : std::string();
    }
    for (ReadingPage const& r : kReadingPages)
        if (std::string why = r.holdFor(item); !why.empty()) return why;
    if (item.call == R::MenuCall::Wheel) {
        UBioSFPanel* wheel = Up("MenuBrowser");
        return !wheel || WheelStarted(wheel) ? std::string() : "our wheel copy's movie hasn't run its start yet";
    }
    if (item.opener) return {};
    if (item.call == R::MenuCall::Shop && item.command == 2 && shop::Panel() && g_shopOurs.seen != shop::Panel())
        return "our shop's movie hasn't run its start yet";
    if (R::InventoryCall(item.call) && (inventory::Panel() || inventory::ScriptLoot())) {
        if (inventory::Panel()) {
            if (g_inv.startsDue || !g_inv.startedPanel.Is(inventory::Panel())) return "our inventory copy's start is still to come (its movie's next advance)";
            bool const select = item.call == R::MenuCall::InventoryMovie && item.command == R::kInvSelect && !IsLootSelect(item.arguments);
            bool const xmods = item.call == R::MenuCall::XMods || (item.call == R::MenuCall::InventoryMovie && item.command == R::kInvCloseMods) ||
                               (select && !item.arguments.empty() && item.arguments[0] == "1");
            if (xmods && g_inv.xmodsDue) return "our inventory copy's X-mods view's start (XMods 1) is still to come (its animation)";
            if (item.call == R::MenuCall::InventoryRebuild && (item.command & R::kInvRebuildXMods) && g_inv.xmodsDue)
                return "our inventory copy's X-mods view's start (XMods 1) is still to come (its animation)";
            if (item.call == R::MenuCall::InventoryRebuild && inventory::Animating()) return "our inventory copy's movie is in an animation of its own (it ends at rest)";
            if (select && inventory::Animating()) return "our inventory copy's movie is in an animation of its own (it ends at rest)";
        }
        if (item.call == R::MenuCall::Loot && item.command == 2 && inventory::LootPanel() && g_inv.lootSeen != inventory::LootPanel())
            return "our Loot panel's movie hasn't run its start yet";
        return {};
    }
    UBioSFPanel* screen = Up("CharacterRecord");
    if (screen && !CharacterStarted(screen)) return "our character screen copy's movie hasn't run its start yet";
    if (item.call == R::MenuCall::Notice && g_our.on && !NoticeBox(nullptr) && NoticePending()) return "our copy's talent notice comes at its screen's next tick";
    return {};
}

namespace {
ItemKey g_running;
}

void OnHostCommand(R::ScreenCommand const& item, uint8_t itemWorld, uint32_t gap, uint32_t index) {
    g_running = {itemWorld, gap, index};
    if (item.call == R::MenuCall::HackClose) return hacks::OnHostItem(item, gap);
    if (item.call == R::MenuCall::CarSeats) return mako::OnHostSeats(item.command, item.interaction, gap);
    if (item.call == R::MenuCall::TutorialBox || item.call == R::MenuCall::TutorialAnswer) {
        if (item.opener) CloseOwnMenu(item.opener, "at our run of its opener", kTutorialOpenedNote);
        Apply apply;
        return tutorialbox::OnHostItem(item, itemWorld, gap, index);
    }
    if (R::PersonalLootCall(item.call)) {
        Apply apply;
        return loot::OnHostItem(item, gap);
    }
    uint8_t world = 0;
    uint32_t replayed = 0;
    lockstep::ReplayedPass(&world, &replayed);
    g_clicks.seen = item.opener ? 1 : g_clicks.seen + 1;
    char const* call = R::MenuCallName(item.call);
    if (item.opener) {
        g_our.known = true, g_our.world = world, g_our.pass = gap - 1, g_our.opener = item.opener, g_our.state = kismetbox::Copy::Missing;
        g_our.ownLogged = false, g_our.runs = false;
        if (APlayerController* pc = LocalPlayerController()) g_our.world0 = pc->WorldInfo;
        char const* why = nullptr;
        char const* state = nullptr;
        bool const gated = item.call == R::MenuCall::ShowSquadGui || item.call == R::MenuCall::ShowEquipmentGui || item.call == R::MenuCall::ShowMenuGui ||
                           ReadingKey(item.call);
        if (gated) {
            USFXGameModeBase* own = ModeAt(CurrentModeIndex());
            USFXGameModeBase_execCanPause_Parms can{};
            if (own) CallFunction(own, L"CanPause", &can, true);
            if (!can.ReturnValue && g_ourLines++ < 200) {
                ABioWorldInfo* w = BioWorld();
                Log("screens: the host's opener %u (%s) at gap %u: our own CanPause would refuse it (game mode %s, its bAllowPauseMenu %d, the wheel's "
                    "no-browser timer %.2f s, a box %s; else IsAbleToInstigate); our run takes the host's answer",
                    item.opener, call, gap, own ? "ours" : "none", own ? static_cast<int>(own->bAllowPauseMenu) : -1, w ? w->m_fNoBrowserWheelTimer : -1.0f,
                    Up("MessageBox") ? "up" : "none");
            }
        }
        g_hostCanPause = gated;
        if (item.call == R::MenuCall::ShowSquadGui || item.call == R::MenuCall::ShowEquipmentGui) {
            bool const inv = item.call == R::MenuCall::ShowEquipmentGui;
            CloseOwnMenu(item.opener, "at our run of its opener", inv ? kInvOpenedNote : kOwnClosedNote);
            USFXGameModeBase* mode = ModeAt(item.mode);
            if (!mode || CurrentModeIndex() != item.mode) why = inv ? "our game mode isn't the host's at its inventory's opener" : "our game mode isn't the host's at its character screen's opener";
            else {
                USFXGameModeBase_execShowSquadGui_Parms p{};
                p.bShow = 1;
                state = RunItem(item, [&] {
                    Apply apply;
                    CallFunction(mode, inv ? L"ShowEquipmentGui" : L"ShowSquadGui", &p, true);
                });
                FocusGuard(item.opener);
            }
        } else if (item.call == R::MenuCall::Wheel) {
            UBioSFHandler* h = LastHandler(Up("MenuBrowser"), kWheelId);
            if (!h) why = "our wheel isn't up at the host's shared page";
            else state = RunItem(item, [&] { RunHandleEvent(h, item.command, item.arguments); });
        } else if (ReadingKey(item.call)) {
            ReadingPage const& r = *ReadingOf(ReadingPageOf(item.call));
            CloseOwnMenu(item.opener, "at our run of its opener", r.openedNote);
            USFXGameModeBase* mode = ModeAt(CurrentModeIndex());
            if (!mode) why = "we have no game mode at the host's reading screen's opener";
            else {
                USFXGameModeBase_execShowSquadGui_Parms p{};
                p.bShow = 1;
                state = RunItem(item, [&] {
                    Apply apply;
                    CallFunction(mode, r.keyExec, &p, true);
                });
                FocusGuard(item.opener);
            }
        } else if (item.call == R::MenuCall::LootScreen) {
            CloseOwnMenu(item.opener, "at our run of its opener", kLootOpenedNote);
            if (!inventory::ScriptLoot()) why = "our replay of the host's pass opened no loot screen";
            else if (inventory::ScriptLootList() != item.command) why = "our loot screen shows another list than the host's";
            else if (!g_lootReplayed.panel.Is(inventory::ScriptLoot()) && g_ourLines++ < 200)
                Log("screens: the host's loot screen's opener %u at gap %u before our frame start after the pass that opened ours (its X11): taken here",
                    item.opener, gap);
        } else if (item.call == R::MenuCall::ShopScreen) {
            CloseOwnMenu(item.opener, "at our run of its opener", kShopOpenedNote);
            if (!shop::HandlerReady()) why = "our replay of the host's pass opened no shop";
            else if (!g_shopReplayed.panel.Is(shop::Panel()) && g_ourLines++ < 200)
                Log("screens: the host's shop's opener %u at gap %u before our frame start after the pass that opened ours (its X11): taken here", item.opener,
                    gap);
        } else if (item.call == R::MenuCall::LockerScreen) {
            CloseOwnMenu(item.opener, "at our run of its opener", kLockerOpenedNote);
            if (!inventory::Locker()) why = "our replay of the host's pass opened no crew locker";
            else if (item.arguments.empty() || inventory::LockerTag() != item.arguments[0]) why = "our crew locker shows another member than the host's";
            else if (!g_lockerReplayed.panel.Is(inventory::Locker()) && g_ourLines++ < 200)
                Log("screens: the host's crew locker's opener %u at gap %u before our frame start after the pass that opened ours (its X11): taken here",
                    item.opener, gap);
        } else if (item.call == R::MenuCall::SpecializationScreen) {
            CloseOwnMenu(item.opener, "at our run of its opener", kSpecOpenedNote);
            g_specKey = {true, {proto::AgreeBoxKind::Specialization, itemWorld, gap, index}};
            if (!specialization::Ready()) why = "our replay of the host's pass opened no specialization screen";
            else if (specialization::CopyFaded()) why = "our specialization screen ran its own fade before the host's opener item: it takes no pick";
            else if (!g_specReplayed.panel.Is(specialization::Panel()) && g_ourLines++ < 200)
                Log("screens: the host's specialization screen's opener %u at gap %u before our frame start after the pass that opened ours (its X11): taken "
                    "here",
                    item.opener, gap);
        } else if (item.call == R::MenuCall::ShowMenuGui) {
            CloseOwnMenu(item.opener, "at our run of its opener", kMenuOpenedNote);
            g_our.page = g_our.hostPage = R::kNoOwnPage, g_our.boxYes = false;
            USFXGameModeBase* mode = ModeAt(CurrentModeIndex());
            if (!mode) why = "we have no game mode at the host's wheel's opener";
            else {
                USFXGameModeBase_execShowMenuGui_Parms p{};
                state = RunItem(item, [&] {
                    Apply apply;
                    CallFunction(mode, L"ShowMenuGui", &p, true);
                });
                FocusGuard(item.opener);
            }
        } else {
            why = "the host's opener isn't a call we open by";
        }
        g_hostCanPause = false;
        uint16_t const after = MenuPanels();
        bool const lockerStarted = item.call == R::MenuCall::LockerScreen && g_inv.startedPanel.Is(inventory::Locker());
        uint16_t const ownStart = lockerStarted ? R::kMenuLoot : 0;
        if (!why && (after & ~ownStart) != (item.panels & ~ownStart)) {
            why = !after && Up("MessageBox") ? "a box of ours was up at the host's opener" : "our panels after the host's menu opener aren't the host's";
        }
        if (why) {
            Log("screens: WARNING the host's opener %u (%s, %s) at gap %u: %s (the host's %s, ours %s)", item.opener, call, ArgumentsText(item.arguments).c_str(),
                gap, why, PanelsText(item.panels).c_str(), PanelsText(after).c_str());
            g_our.state = kismetbox::Copy::Missing;
            return OursDiverged(why);
        }
        g_our.on = true, g_our.panels = after, g_our.state = kismetbox::Copy::Held;
        g_lootReplayed = {};
        g_shopReplayed = {};
        g_lockerReplayed = {};
        g_specReplayed = {};
        if (g_shopOurs.seen != shop::Panel()) g_shopOurs.seen = nullptr;
        g_shopOurs.started = false;
        Mark(after);
        UBioSFPanel* const lootSeen = g_inv.lootSeen;
        ObjRef<UBioSFPanel> const startedPanel = g_inv.startedPanel;
        g_inv = {};
        if (lootSeen && lootSeen == inventory::LootPanel()) g_inv.lootSeen = lootSeen;
        if (startedPanel.Is(inventory::Panel())) g_inv.startedPanel = startedPanel;
        if (state) {
            Log("screens: WARNING the host's opener %u (%s) at gap %u: %s: a divergence, our copy follows", item.opener, call, gap, state);
            net::Diverged(state);
        }
        counters::Add("screens: opener ours too", call, "%u at gap %u; %s up", item.opener, gap, PanelsText(after).c_str());
        if (g_ourLines++ < 200)
            Log("screens: the host's %s opener %u (%s) at gap %u: ours too, %s up and marked",
                item.call == R::MenuCall::ShowMenuGui  ? "wheel"
                : item.call == R::MenuCall::LootScreen ? "loot screen"
                : item.call == R::MenuCall::ShopScreen ? "shop"
                : item.call == R::MenuCall::LockerScreen ? "crew locker"
                : item.call == R::MenuCall::SpecializationScreen ? "specialization screen"
                : ReadingOf(after & ReadingPanels())   ? ReadingOf(after & ReadingPanels())->word
                : (after & R::kMenuInventory)          ? "inventory"
                                                       : "character screen",
                item.opener, call, gap, PanelsText(after).c_str());
        return;
    }
    if (!g_our.on && item.call == R::MenuCall::AreaMapReturn) {
        Apply apply;
        if (char const* state = areamap::RunItem(item)) {
            Log("screens: WARNING the host's %s(%u) at gap %u with no copy of its followed menu here: %s", call, item.command, gap, state);
            net::Diverged(state);
        }
        return;
    }
    if (!g_our.on) {
        if (g_ourLines++ < 200) Log("screens: WARNING the host's %s(%u) at gap %u, and no copy of its followed menu is up here", call, item.command, gap);
        return net::Diverged("the host's character screen call came, and ours isn't followed");
    }
    if (!item.ends && (item.page != R::kNoOwnPage || g_our.hostPage != R::kNoOwnPage)) {
        uint8_t const was = g_our.hostPage;
        uint16_t const after = MenuPanels();
        if (after != item.panels) {
            Log("screens: WARNING the host's %s(%u, %s) at gap %u, its own %s: our copy shows %s, the host's %s", call, item.command,
                ArgumentsText(item.arguments).c_str(), gap, PageText(item.page != R::kNoOwnPage ? item.page : was).c_str(), PanelsText(after).c_str(),
                PanelsText(item.panels).c_str());
            return OursDiverged("our copy of the host's followed menu isn't the wheel at the host's own page");
        }
        g_our.panels = after;
        Mark(after);
        SetPartnerPage(item.page);
        if (g_ourLines++ < 200)
            Log("screens: the host's %s(%u%s%s) at gap %u: %s; not run here, our copy %s", call, item.command, item.arguments.empty() ? "" : ", ",
                item.arguments.empty() ? "" : ArgumentsText(item.arguments).c_str(), gap,
                item.page != R::kNoOwnPage ? ("the host in its own " + PageText(item.page)).c_str() : ("the host back from its own " + PageText(was)).c_str(),
                item.page != R::kNoOwnPage ? "waits on the wheel, taking no input" : "takes input again");
        return;
    }
    if (item.ends) {
        CloseOurs("the host's call isn't followed");
        g_our.on = false, g_our.panels = 0, g_our.state = kismetbox::Copy::Closed;
        if (g_ourLines++ < 200)
            Log("screens: the host's %s(%u) at gap %u ends its followed menu (unfollowed): our copy closed, the host's pause holds us as for its menus", call,
                item.command, gap);
        return;
    }
    if (char const* state = BeforeCall(item)) {
        Log("screens: WARNING before the host's %s(%u, %s) at gap %u: %s: a divergence, our copy goes on following", call, item.command,
            ArgumentsText(item.arguments).c_str(), gap, state);
        net::Diverged(state);
    }
    char const* state = nullptr;
    char const* ran = nullptr;
    bool member = false;
    switch (item.call) {
        case R::MenuCall::ShowSquadGui:
        case R::MenuCall::ShowEquipmentGui: {
            USFXGameModeBase* mode = ModeAt(item.mode);
            if (!mode || CurrentModeIndex() != item.mode) {
                ran = "our game mode isn't the host's at its character screen's call";
                break;
            }
            USFXGameModeBase_execShowSquadGui_Parms p{};
            p.bShow = item.command ? 1 : 0;
            state = RunItem(item, [&] {
                Apply apply;
                CallFunction(mode, item.call == R::MenuCall::ShowSquadGui ? L"ShowSquadGui" : L"ShowEquipmentGui", &p, true);
            });
            break;
        }
        case R::MenuCall::ShowJournalGui:
        case R::MenuCall::ShowCodexGui:
        case R::MenuCall::ShowMapGui: {
            USFXGameModeBase* mode = ModeAt(CurrentModeIndex());
            if (!mode) {
                ran = "we have no game mode at the host's J or O";
                break;
            }
            USFXGameModeBase_execShowSquadGui_Parms p{};
            p.bShow = item.command ? 1 : 0;
            state = RunItem(item, [&] {
                Apply apply;
                CallFunction(mode, ReadingOf(ReadingPageOf(item.call))->keyExec, &p, true);
            });
            break;
        }
        case R::MenuCall::Journal:
        case R::MenuCall::JournalCollapse:
        case R::MenuCall::JournalView:
        case R::MenuCall::Codex:
        case R::MenuCall::CodexSelect:
        case R::MenuCall::CodexView:
        case R::MenuCall::AreaMap:
        case R::MenuCall::AreaMapView:
        case R::MenuCall::AreaMapReturn: {
            Apply apply;
            state = ReadingOf(ReadingPageOf(item.call))->runItem(item);
            break;
        }
        case R::MenuCall::Wheel:
        case R::MenuCall::CharacterRecord:
        case R::MenuCall::SharedIGG: {
            UBioSFPanel* panel = item.call == R::MenuCall::Wheel ? Up("MenuBrowser") : item.call == R::MenuCall::SharedIGG ? PagePanel() : Up("CharacterRecord");
            int const id = item.call == R::MenuCall::Wheel ? kWheelId : item.call == R::MenuCall::SharedIGG ? kSharedId : kCharacterRecordId;
            UBioSFHandler* h = LastHandler(panel, id);
            if (!h) {
                ran = "our copy has no handler the host's call went to";
                break;
            }
            state = RunItem(item, [&] { RunHandleEvent(h, item.command, item.arguments); });
            member = item.call == R::MenuCall::CharacterRecord && (item.command == 2 || item.command == 8 || item.command == 9);
            break;
        }
        case R::MenuCall::ToggleHelmet: {
            UBioSFPanel* panel = Up("CharacterRecord");
            UBioSFHandler* h = panel && item.handler < panel->ScriptHandlers.Count() ? panel->ScriptHandlers.GetData()[item.handler] : nullptr;
            if (!h || !h->IsA(UBioSFHandler_CharacterRecord::StaticClass())) {
                ran = "our copy has no character screen handler at the host's helmet's place";
                break;
            }
            state = RunItem(item, [&] {
                BYTE parms[16] = {};
                Apply apply;
                CallFunction(h, L"ToggleHelmet", parms, true);
            });
            break;
        }
        case R::MenuCall::Inventory:
        case R::MenuCall::XMods:
        case R::MenuCall::Loot:
        case R::MenuCall::InventorySort:
        case R::MenuCall::InventoryJunk: {
            UBioSFHandler* h = inventory::HandlerOf(item.call);
            if (!h) {
                ran = "our copy has no handler the host's inventory call went to";
                break;
            }
            std::vector<std::string> args = item.arguments;
            if (char const* why = inventory::MapRows(item.call, item.rows, &args)) {
                Log("screens: WARNING the host's %s(%u, %s) at gap %u: %s (its rows %s): a divergence, not run here", call, item.command,
                    ArgumentsText(item.arguments).c_str(), gap, why, inventory::RowsText(item.rows).c_str());
                state = why;
                break;
            }
            if (item.call == R::MenuCall::Inventory && item.command == 14 && !args.empty()) inventory::SetActiveRow(atoi(args[0].c_str()));
            state = RunItem(item, [&] {
                Apply apply;
                if (item.call == R::MenuCall::InventorySort) {
                    UBioSFHandler_Inventory_execNextSort_Parms p{};
                    CallFunction(h, L"NextSort", &p, true);
                } else if (item.call == R::MenuCall::InventoryJunk) {
                    UBioSFHandler_Inventory_execMarkItemAsJunk_Parms p{};
                    p.Index = args.empty() ? -1 : atoi(args[0].c_str()), p.val = item.command ? 1 : 0;
                    CallFunction(h, L"MarkItemAsJunk", &p, true);
                } else {
                    CallHandleEvent(h, item.command, args);
                }
            });
            if (item.call == R::MenuCall::Loot && item.command == 2) g_inv.lootSeen = nullptr;
            if (item.call == R::MenuCall::InventoryJunk || (item.call == R::MenuCall::XMods && item.command == 18)) {
                Apply apply;
                inventory::Redisplay("the host's junk mark");
            }
            break;
        }
        case R::MenuCall::InventoryMovie: {
            if (item.command == R::kInvSelect) {
                {
                    Apply apply;
                    state = inventory::ApplySelection(item.arguments, item.rows);
                }
                if (state) break;
                bool const loot = IsLootSelect(item.arguments);
                inventory::Selection sel;
                if (loot) inventory::ReadLootSelection(&sel);
                else inventory::ReadSelection(&sel);
                inventory::Keep("host", inventory::SelectionText(sel), loot);
                inventory::Keep("back", {}, loot);
                uint32_t const answers = item.arguments.size() > 2 ? static_cast<uint32_t>(strtoul(item.arguments[2].c_str(), nullptr, 10)) : 0;
                std::string const ask = inventory::Kept("ask", loot);
                if (!ask.empty() && answers && answers >= strtoul(ask.c_str(), nullptr, 10)) inventory::Keep("ask", {}, loot);
                if (g_invLines++ < 300)
                    Log("screens: the host's %s selection %s run on our copy (%s)%s", loot ? "Loot list" : "inventory", ArgumentsText(item.arguments).c_str(),
                        inventory::SelectionText(sel).c_str(), answers ? " (our request's answer)" : "");
                break;
            }
            std::vector<std::string> args = item.arguments;
            if (char const* why = inventory::MapRows(item.call, item.rows, &args)) {
                Log("screens: WARNING the host's %s %s at gap %u: %s (its rows %s): a divergence, not run here", call, inventory::MovieName(item.command), gap, why,
                    inventory::RowsText(item.rows).c_str());
                state = why;
                break;
            }
            int const n = item.command == R::kInvShowMods && !args.empty() ? atoi(args[0].c_str()) : -1;
            if (item.command == R::kInvShowDetails && !args.empty()) inventory::SetActiveRow(atoi(args[0].c_str()));
            {
                Apply apply;
                g_movieRun = true;
                inventory::CallMovie(item.command, n);
                g_movieRun = false;
            }
            if (item.command == R::kInvShowMods) g_inv.xmodsDue = true, g_inv.expectX16 = n != 1;
            if (item.command == R::kInvCloseMods) g_inv.startsDue = true;
            if (item.command == R::kInvCloseMods && g_testLootCheckMs) {
                Log("screens: test: the host's records after its CloseMods held %u ms (a plant: its checks before the Loot 2 meet our own panel)",
                    g_testLootCheckMs);
                net::SetOrderedHold(std::exchange(g_testLootCheckMs, 0u));
            }
            break;
        }
        case R::MenuCall::ShopSection: {
            Apply apply;
            state = shop::ApplySection(item.shop, gap);
            break;
        }
        case R::MenuCall::Shop: {
            UBioSFHandler_Shop* h = shop::Handler();
            if (!h) {
                ran = "our copy has no shop handler the host's call went to";
                break;
            }
            std::vector<std::string> args = item.arguments;
            if (char const* why = shop::MapRows(item.rows, &args)) {
                Log("screens: WARNING the host's %s(%u, %s) at gap %u: %s (its rows %s): a divergence, not run here", call, item.command,
                    ArgumentsText(item.arguments).c_str(), gap, why, item.rows.empty() ? "none" : shop::RowText(item.rows[0]).c_str());
                state = why;
                break;
            }
            state = RunItem(item, [&] { RunHandleEvent(h, item.command, args); });
            if (item.command == 2) g_shopOurs.started = true;
            break;
        }
        case R::MenuCall::ShopMovie: {
            Apply apply;
            UBioSFHandler_Shop* h = shop::Handler();
            if (!h) {
                ran = "our copy has no shop handler for the host's movie function";
                break;
            }
            if (item.command == R::kShopJunk) {
                int const row = item.rows.empty() ? -1 : shop::RowOf(item.rows[0]);
                if (row < 0) {
                    state = "the host's junk mark's item isn't in our shop's list";
                    break;
                }
                shop::CallMovie(R::kShopJunk, row);
                int const flag = shop::JunkValue(row) == 0 ? 1 : 0;
                if (item.arguments.empty() || flag != atoi(item.arguments[0].c_str())) state = "our junk mark set another flag than the host's";
                break;
            }
            if (item.command == R::kShopCompare) {
                bool const open = !item.arguments.empty() && item.arguments[0] == "1";
                if (shop::CompareOpen() != open) shop::CallMovie(R::kShopCompare);
                break;
            }
            shop::CallMovie(item.command);
            break;
        }
        case R::MenuCall::ShopRebuild: {
            Apply apply;
            state = shop::Rebuild();
            break;
        }
        case R::MenuCall::LootSection: {
            Apply apply;
            state = ApplyLootSection(item.loot, gap);
            break;
        }
        case R::MenuCall::InventoryRebuild: {
            Apply apply;
            state = inventory::RebuildLists(item.command);
            break;
        }
        case R::MenuCall::InventoryBox: {
            uint8_t const kind = item.arguments.empty() ? R::kInvBoxes : static_cast<uint8_t>(atoi(item.arguments[0].c_str()));
            UBioSFPanel* box = inventory::BoxPanel();
            UBioSFHandler_MessageBox* bh = box ? msgbox::HandlerOf(box) : nullptr;
            if (!bh || inventory::BoxKind(box) != kind) {
                Log("screens: WARNING the host answered %s of its inventory at gap %u, and ours %s", inventory::BoxName(kind), gap,
                    bh ? inventory::BoxName(inventory::BoxKind(box)) : "isn't up");
                state = "the host answered a box of its inventory's, and ours isn't that box";
                break;
            }
            state = RunItem(item, [&] {
                Apply apply;
                msgbox::Press(bh, item.command);
            });
            break;
        }
        case R::MenuCall::Specialization: {
            UBioSFHandler* h = LastHandler(specialization::Panel(), 23);
            if (!h) {
                ran = "our copy has no specialization handler the host's choice went to";
                break;
            }
            std::vector<std::string> const args{item.arguments.empty() ? std::string("0") : item.arguments[0]};
            int const before = specialization::ShepardBonus();
            state = RunItem(item, [&] { RunHandleEvent(h, 1, args); });
            int const bonus = specialization::ShepardBonus(), want = item.arguments.size() > 1 ? atoi(item.arguments[1].c_str()) : -2;
            bool const gone = specialization::Panel() == nullptr;
            counters::Add("screens: our run of the host's specialization", {}, "option %s: Shepard's bonus id %d -> %d (the host's %d), our screen %s", args[0].c_str(),
                          before, bonus, want, gone ? "gone" : "up");
            if (!state && (bonus != want || !gone)) {
                Log("screens: WARNING our run of the host's specialization choice %s went otherwise: Shepard's bonus id %d -> %d, the host's %d; our screen %s",
                    args[0].c_str(), before, bonus, want, gone ? "gone" : "still up");
                state = "player 2's run of the host's specialization went otherwise";
            }
            break;
        }
        case R::MenuCall::View: {
            Apply apply;
            state = RunView(item);
            break;
        }
        case R::MenuCall::Notice: {
            Apply apply;
            state = RunNotice(item);
            break;
        }
        default: ran = "the host's call isn't one we follow"; break;
    }
    if (!ran && (item.panels & R::kMenuShop) && g_shopOurs.started && item.shopEnd.buying != 0xFF && shop::HandlerReady()) {
        Apply apply;
        if (char const* why = shop::FollowRow(item.shopEnd.row, g_clicks.out.empty() && g_clicks.held.empty() && g_clicks.batch.empty()); why && !state)
            state = why;
        R::ShopView const v = shop::View();
        if (!state && (v.buying != item.shopEnd.buying || v.slot != item.shopEnd.slot || v.sort != item.shopEnd.sort)) {
            Log("screens: WARNING after the host's %s(%u) at gap %u its shop shows %s, ours %s", call, item.command, gap, shop::ViewText(item.shopEnd).c_str(),
                shop::ViewText(v).c_str());
            state = "our shop's tab, slot or sort index isn't the host's after its call";
        }
    }
    if (member && !ran) ShowMember();
    if (state) {
        Log("screens: WARNING the host's %s(%u, %s) at gap %u: %s: a divergence, our copy goes on following", call, item.command,
            ArgumentsText(item.arguments).c_str(), gap, state);
        net::Diverged(state);
    }
    uint16_t const after = MenuPanels();
    if (!ran && after != item.panels) ran = "our panels after the host's character screen call aren't the host's";
    if (ran) {
        Log("screens: WARNING the host's %s(%u, %s) at gap %u: %s (the host's %s after it, ours %s)", call, item.command, ArgumentsText(item.arguments).c_str(), gap,
            ran, PanelsText(item.panels).c_str(), PanelsText(after).c_str());
        return OursDiverged(ran);
    }
    g_our.panels = after;
    Mark(after);
    if (!after) g_our.on = false, g_our.state = kismetbox::Copy::Closed, g_specKey = {};
    counters::Add("screens: ours too", call, "%u %s at gap %u; %s up", item.command, ArgumentsText(item.arguments).c_str(), gap, PanelsText(after).c_str());
    if (g_ourLines++ < 200)
        Log("screens: the host's %s(%u%s%s) at gap %u: ours too, %s up after it%s", call, item.command, item.arguments.empty() ? "" : ", ",
            item.arguments.empty() ? "" : ArgumentsText(item.arguments).c_str(), gap, PanelsText(after).c_str(), after ? "" : ": our copy closed with the host's");
}

void HostMenuUp(uint32_t opener, char const* panel) {
    bool const wheel = panel && _stricmp(panel, "MenuBrowser") == 0;
    OpenedNote note = wheel ? kMenuOpenedNote : kOwnClosedNote;
    for (ReadingPage const& r : kReadingPages)
        if (panel && _stricmp(panel, r.tag) == 0) note = r.openedNote;
    if (panel && (_stricmp(panel, "Inventory") == 0 || _stricmp(panel, "Loot") == 0)) note = kInvOpenedNote;
    if (panel && _stricmp(panel, "LootScreen") == 0) note = kLootOpenedNote;
    if (panel && _stricmp(panel, "ShopScreen") == 0) note = kShopOpenedNote;
    if (panel && _stricmp(panel, "LockerScreen") == 0) note = kLockerOpenedNote;
    if (panel && _stricmp(panel, "MessageBox") == 0) note = kTutorialOpenedNote;
    if (panel && _stricmp(panel, "SpecializationScreen") == 0) note = kSpecOpenedNote;
    CloseOwnMenu(opener, "its pause", note);
}

kismetbox::Copy CopyOf(uint8_t world, uint32_t pass, uint32_t opener) {
    if (!g_our.known || g_our.world != world || g_our.pass != pass || g_our.opener != opener) return tutorialbox::CopyOf(world, pass, opener);
    return g_our.state;
}

void Release(char const* why) {
    if (!g_our.on && tutorialbox::CopyUp()) CloseOurs(why);
    if (!g_our.on && lockstep::Driven() && g_lootReplayed.panel.Is(inventory::ScriptLoot())) CloseOurs(why);
    g_lootReplayed = {};
    if (!g_our.on && lockstep::Driven() && g_shopReplayed.panel.Is(shop::Panel())) CloseOurs(why);
    g_shopReplayed = {}, g_shopOurs = {};
    if (!g_our.on && lockstep::Driven() && g_lockerReplayed.panel.Is(inventory::Locker())) CloseOurs(why);
    g_lockerReplayed = {};
    if (!g_our.on && lockstep::Driven() && g_specReplayed.panel.Is(specialization::Panel())) CloseOurs(why);
    g_specReplayed = {}, g_specKey = {};
    if (g_our.on && lockstep::Driven()) {
        UBioSFHandler_PCCharacterRecord* h = ScreenHandler();
        if (h && h->m_TalentContainer && h->m_TalentContainer->m_TalentPointsSpent > 0) {
            int const spent = h->m_TalentContainer->m_TalentPointsSpent;
            RunHandleEvent(h, 6, {});
            Log("screens: the session's end (%s) with our copy of the host's character screen up: its pending spend of %d points cleared by its 6 (%d now)", why,
                spent, h->m_TalentContainer ? h->m_TalentContainer->m_TalentPointsSpent : -1);
        }
        CloseOurs(why);
    }
    g_our = {};
    if (!g_clicks.out.empty() || !g_clicks.held.empty() || !g_clicks.batch.empty())
        Log("screens: the session's end (%s): %zu requests of ours unanswered, %zu held and %zu calls unsent dropped with it", why, g_clicks.out.size(),
            g_clicks.held.size(), g_clicks.batch.size());
    unsigned const holdMs = g_clicks.holdMs;
    g_clicks = {};
    g_clicks.holdMs = holdMs;
}

void NewSession() {
    g_hostLines = g_ourLines = g_noteLines = g_hostClickLines = g_invHostLines = g_shopFollowLines = 0;
    g_invLines = 0;
    g_clicks.lines = 0;
    uilock::NewSession();
    shop::NewSession();
    specialization::NewSession();
}

void FillCheck(proto::MenuCheck* out) {
    bool const on = lockstep::Driven() ? g_our.on : g_host.on;
    out->opener = on ? (lockstep::Driven() ? g_our.opener : g_host.opener) : 0;
    out->panels = on ? MenuPanels() : 0;
    if ((out->panels & R::kMenuLoot) && !inventory::LootStarted()) {
        out->panels &= static_cast<uint16_t>(~R::kMenuLoot);
        counters::Add("screens: check loot in flight", inventory::ScriptLoot() ? "LootScreen" : "PendingLoot", "%s", "its Loot 2 not run here yet");
    }
    if (on && (out->panels & R::kMenuInventory)) {
        inventory::View const v = inventory::ReadView();
        out->member = v.member, out->slot = v.slot, out->mode = inventory::Mode();
        inventory::Selection sel;
        bool const ownAsk = lockstep::Driven() && OwnSelectAsked(false);
        if (!ownAsk && inventory::SelectionRest() && inventory::ReadSelection(&sel)) out->selected = SelectionFold(sel);
    }
    if (on && (out->panels & R::kMenuLoot)) {
        inventory::Selection sel;
        if (!(lockstep::Driven() && OwnSelectAsked(true)) && inventory::LootSelectionRest() && inventory::ReadLootSelection(&sel)) out->lootSelected = SelectionFold(sel);
    }
    if (on && (out->panels & R::kMenuShop)) out->shop = shop::Fold();
    if (on && (out->panels & R::kMenuCodex)) {
        int section = 0;
        out->codexSelected = codex::SelectedFold(&section);
    }
    if (on && (out->panels & R::kMenuSpecialization)) out->specialization = specialization::Fold();
    if (on && (out->panels & R::kMenuLoot) && !(out->panels & R::kMenuInventory) && inventory::ScriptLootList() == R::kLootMomentary)
        if (UBioInventory* m = bag::Momentary()) {
            uint32_t h = bag::Fold(2166136261u, m);
            struct {
                int32_t credits, grenades;
                float medigel, salvage, cache;
                int32_t useLast;
            } const values{m->m_nResourceCredits, m->m_nResourceGrenades, m->m_fResourceMedigel, m->m_fResourceSalvage, m->m_fNormalRandom2, m->m_bUseLast ? 1 : 0};
            auto const* bytes = reinterpret_cast<unsigned char const*>(&values);
            for (size_t k = 0; k < sizeof values; ++k) h = (h ^ bytes[k]) * 16777619u;
            out->loot = h ? h : 1;
        }
}

bool OnDispatch(UBioSFHandler* handler, uint8_t command, void const* arguments) {
    if (handler->nHandlerID == kWheelId && command == kWheelStart) LoadAlert();
    if (handler->nHandlerID == inventory::kLootId && loot::OnDispatch(handler, command)) return true;
    if (!lockstep::Driven()) {
        bool const quit = command == kWheelTitleMenu || command == kWheelLauncher;
        bool const invite = command == kWheelPhoto && InviteButton();
        Waited const waited = WaitedPage();
        bool const optionsOnly = waited.page == kOptionsPage && command != kWheelStart && (command != kWheelPhoto || invite) && !IsOptionsPage(command, ArgsOf(arguments));
        if ((command != kWheelPhoto && !quit && !optionsOnly) || g_applying || handler->nHandlerID != kWheelId || (!net::HostWithPartner() && !invite)) return false;
        if (!handler->oPanel || handler->oPanel != Up("MenuBrowser") || !handler->IsA(UBioSFHandler_BrowserWheel::StaticClass())) return false;
        if (optionsOnly) {
            if (g_hostClickLines++ < 200)
                Log("screens: our own wheel's %u (%s) refused at its slot: player %d is in its options, our wheel offers its Options alone", command,
                    ArgumentsText(ArgsOf(arguments)).c_str(), waited.slot + 1);
            return g_waitedSlot = waited.slot, g_hostOptionsOnly = true, true;
        }
        if (quit) return g_leave = command, false;
        if (invite) {
            if (g_hostClickLines++ < 200) Log("screens: our own wheel's Invite Player (its photo button's 8) caught at its slot: our invite box at the frame start");
            return g_hostInvite = true, true;
        }
        if (g_hostClickLines++ < 200) Log("screens: our own wheel's photo mode command (8) caught at its slot: photo mode is off in a co-op session");
        return g_hostPhoto = true, true;
    }
    int const id = handler->nHandlerID;
    if (g_applying) {
        if (g_movieRun && id == inventory::kInventoryId && handler->oPanel == inventory::Panel()) {
            counters::Add("screens: inventory skip", "PCInventory", "%u inside our run of the host's pane function", command);
            if (g_invLines++ < 300) Log("screens: our inventory copy's own PCInventory %u inside our run of the host's pane function skipped: the host's is the item", command);
            return true;
        }
        return false;
    }
    if (id == inventory::kInventoryId || id == inventory::kXModsId || id == inventory::kLootId || (id == kSharedId && handler->oPanel && handler->oPanel == inventory::Panel()))
        if (ClientInventoryDispatch(handler, command, arguments)) return true;
    if (id == shop::kShopId && ClientShopDispatch(handler, command, arguments)) return true;
    if (id == 23 && handler->oPanel && handler->oPanel == specialization::Panel() && command != 2 && SpecializationShare() != SpecShare::None) {
        counters::Add("screens: specialization click dropped", command == 1 ? "its own 1" : "another command", "%u", command);
        if (g_ourLines++ < 200)
            Log("screens: our specialization screen's own command %u from its movie (%s): dropped, the host's choice is the item", command,
                SpecializationShare() == SpecShare::ToBe ? "before the host's opener item" : "our shared copy");
        return true;
    }
    if (id == kWheelId) {
        UBioSFPanel* panel = handler->oPanel;
        return panel && panel == Up("MenuBrowser") && handler->IsA(UBioSFHandler_BrowserWheel::StaticClass()) && ClientWheelCatch(panel, command, arguments);
    }
    if (id != kCharacterRecordId && id != kSharedId) return false;
    UBioSFPanel* panel = handler->oPanel;
    for (ReadingPage const& r : kReadingPages) {
        if (id != kSharedId || !panel || panel != Up(r.tag)) continue;
        if (!ReadingCopy(panel, r.panel) || !handler->IsA(UBioSFHandler_SharedIGG::StaticClass()) || !ClientCatch(panel, false, command, arguments)) return false;
        g_clicks.batchReading = r.panel;
        return true;
    }
    if (!panel || panel != Up("CharacterRecord")) return false;
    bool const pc = id == kCharacterRecordId && handler->IsA(UBioSFHandler_PCCharacterRecord::StaticClass());
    if (!pc && !handler->IsA(UBioSFHandler_SharedIGG::StaticClass())) return false;
    if (pc && (command == 1 || command == 11)) return false;
    return ClientCatch(panel, pc, command, arguments);
}

bool OnInventoryMovie(uint8_t which, int n) {
    std::vector<std::string> args;
    if (which == R::kInvShowMods) args.push_back(std::to_string(n));
    if (which == R::kInvShowDetails) args.push_back(std::to_string(inventory::ActiveRow()));
    if (!lockstep::Driven()) {
        if (!g_host.on || !(FollowedPanels() & R::kMenuInventory) || !g_open.empty()) return true;
        Call c;
        c.command = which, c.arguments = args;
        inventory::View const v = inventory::ReadView();
        c.member = v.member, c.memberTag = v.tag, c.slot = v.slot, c.rows = inventory::RowsOf(R::MenuCall::InventoryMovie, which, args);
        Record(c, R::MenuCall::InventoryMovie, MenuPanels(), 0, false);
        if (g_invHostLines++ < 200)
            Log("screens: the host's inventory movie's %s(%s) on %s%s: an item, rows %s", inventory::MovieName(which), which == R::kInvShowMods ? args[0].c_str() : "",
                inventory::ViewText(v).c_str(), g_byClient ? " (player 2's request, run by us)" : "", inventory::RowsText(c.rows).c_str());
        return true;
    }
    if (g_applying) return true;
    if (LockerToBe()) {
        counters::Add("screens: locker click dropped", inventory::MovieName(which), "before the opener");
        if (g_invLines++ < 300) Log("screens: our crew locker's %s before the host's opener item marked it shared: dropped", inventory::MovieName(which));
        return false;
    }
    UBioSFPanel* copy = g_our.on ? inventory::Panel() : nullptr;
    if (!copy || !uilock::IsShared(copy)) return true;
    AddCall(R::MenuCall::InventoryMovie, which, std::move(args));
    if (g_invLines++ < 300) Log("screens: our inventory copy's %s caught: a request", inventory::MovieName(which));
    return false;
}

void HostSharedPanels(std::vector<UBioSFPanel const*>* out) {
    if (lockstep::Driven() || !g_host.on) return;
    UBioSFPanel* const panels[] = {Up("MenuBrowser"), Up("CharacterRecord"), inventory::Panel(), inventory::LootPanel(), inventory::BoxPanel(true), shop::Panel(),
                                   specialization::Panel()};
    for (UBioSFPanel* p : panels)
        if (p) out->push_back(p);
    for (ReadingPage const& r : kReadingPages)
        if (UBioSFPanel* p = Up(r.tag)) out->push_back(p);
}

static bool PressNeverRan(proto::ScreenCall const& c) {
    return c.call == R::MenuCall::ShopMovie || (c.call == R::MenuCall::InventoryMovie && c.command != R::kInvSelect) || c.call == R::MenuCall::InventoryBox ||
           c.call == R::MenuCall::Notice || c.call == R::MenuCall::ToggleHelmet;
}

void OnInventorySelected(inventory::Selection const& sel) {
    if (!lockstep::Driven() || g_applying) return;
    if (LockerToBe()) {
        counters::Add("screens: locker click dropped", "select", "before the opener");
        return;
    }
    bool const loot = sel.view == inventory::kLootView;
    UBioSFPanel* copy = g_our.on ? (loot ? inventory::LootPanel() : inventory::Panel()) : nullptr;
    if (!copy || !uilock::IsShared(copy)) return;
    char const* const list = loot ? "Loot list" : "inventory";
    std::vector<std::string> args = inventory::SelectionArguments(sel);
    if (g_clicks.batch.empty()) ReadBasis();
    if (g_clicks.batch.size() >= proto::kMaxScreenCalls) {
        inventory::Keep("back", "1", loot);
        if (g_invLines++ < 300) Log("screens: our %s copy's selection %s with our batch full: no request, back on the host's", list, inventory::SelectionText(sel).c_str());
        return;
    }
    proto::ScreenCall c{R::MenuCall::InventoryMovie, R::kInvSelect, std::move(args)};
    c.rows = sel.rows;
    g_clicks.batch.push_back(std::move(c));
    if (g_invLines++ < 300) Log("screens: our %s copy's selection %s by our own input: a request", list, inventory::SelectionText(sel).c_str());
}

bool InventoryBoxClosing(UBioSFPanel* panel) {
    if (lockstep::Driven() || !g_host.on || !g_open.empty() || !panel || panel != inventory::BoxPanel()) return false;
    return inventory::BoxKind(panel) == R::kInvBoxNotice;
}

void InventoryBoxClosed() {
    Call c;
    c.command = msgbox::kA, c.arguments = {std::to_string(R::kInvBoxNotice)};
    inventory::View const v = inventory::ReadView();
    c.member = v.member, c.memberTag = v.tag, c.slot = v.slot;
    Record(c, R::MenuCall::InventoryBox, MenuPanels(), 0, false);
    if (g_invHostLines++ < 200) Log("screens: the host's notice over its followed inventory closed (no delegate): an item, %s up after it", PanelsText(MenuPanels()).c_str());
}

void OnRequest(proto::ScreenRequest const& m) {
    if (lockstep::Driven()) return;
    if (m.personal) return loot::HostOnRequest(m);
    std::string const calls = CallsText(m.calls);
    proto::ScreenAnswerKind kind = proto::ScreenAnswerKind::Accepted;
    std::string tag;
    if (char const* why = CheckRequest(m, &kind, &tag)) {
        counters::Add("screens: request refused", AnswerName(kind), "%u %s: %s", m.sequence, calls.c_str(), why);
        Log("screens: player %d's request %u (%s) on %s refused: %s (%s; opener %u, its copy after our item %u)", net::RequestSlot() + 1, m.sequence, calls.c_str(),
            ViewText(m.member, m.memberTag).c_str(), why, AnswerName(kind), m.opener, m.seen);
        return Answer(m.sequence, kind, tag);
    }
    if (!m.opener) {
        if (m.calls[0].call == R::MenuCall::ShowMenuGui) return RunOpenMenu(m);
        if (ReadingKey(m.calls[0].call)) return RunOpenReading(m);
        return RunOpen(m);
    }
    ReadingPage const* clicks = m.reading && std::any_of(m.calls.begin(), m.calls.end(), [](proto::ScreenCall const& c) { return !ReadingKey(c.call); })
                                    ? ReadingOf(m.reading)
                                    : nullptr;
    if (clicks) {
        proto::ScreenAnswerKind kind = proto::ScreenAnswerKind::Accepted;
        g_byClient = true;
        char const* why = clicks->runRequest(m, &kind);
        g_byClient = false;
        char const* tag = clicks->word;
        if (why) Log("screens: player %d's request %u (%s) on our %s refused: %s (%s)", net::RequestSlot() + 1, m.sequence, calls.c_str(), tag, why, AnswerName(kind));
        else Log("screens: player %d's request %u (%s) on our %s run at our frame start: %s up", net::RequestSlot() + 1, m.sequence, calls.c_str(), tag, PanelsText(FollowedPanels()).c_str());
        return Answer(m.sequence, why ? kind : proto::ScreenAnswerKind::Accepted, {});
    }
    uint8_t before = 0xFF, after = 0xFF;
    std::string beforeTag, afterTag;
    ReadView(&before, &beforeTag);
    char const* under = nullptr;
    proto::ScreenAnswerKind underKind = proto::ScreenAnswerKind::Busy;
    g_byClient = true;
    bool switched = false;
    for (proto::ScreenCall const& c : m.calls) {
        if ((under = UnderBox(c, &underKind))) break;
        bool const own16 = switched && c.call == R::MenuCall::Inventory && c.command == 16;
        switched = c.call == R::MenuCall::Inventory && c.command == 15;
        if (own16) {
            Log("screens: player %d's request %u: its PC 16 (%s) after its member click is its SwitchToChar's own, from the old member's slot buttons: "
                "not run (our SwitchToChar sent its own)", net::RequestSlot() + 1, m.sequence, ArgumentsText(c.arguments).c_str());
            continue;
        }
        if (char const* why = NoopCall(c)) {
            Log("screens: player %d's request %u: its %s(%u) skipped: %s", net::RequestSlot() + 1, m.sequence, R::MenuCallName(c.call), c.command, why);
            continue;
        }
        g_runningRequest = m.sequence;
        if (PressNeverRan(c)) {
            menusound::PressScope press;
            RunCall(c);
        } else {
            RunCall(c);
        }
        g_runningRequest = 0;
    }
    g_byClient = false;
    ReadView(&after, &afterTag);
    if (after != 0xFF && after != before) ShowMember();
    if (under) {
        Log("screens: player %d's request %u (%s) on %s run in part at our frame start, the rest refused: %s (%s now, %s up)", net::RequestSlot() + 1, m.sequence, calls.c_str(),
            ViewText(m.member, m.memberTag).c_str(), under, ViewText(after, afterTag).c_str(), PanelsText(FollowedPanels()).c_str());
        return Answer(m.sequence, underKind, afterTag);
    }
    counters::Add("screens: request run", {}, "%u %s", m.sequence, calls.c_str());
    Log("screens: player %d's request %u (%s) on %s run through our own handler at our frame start: %s now, %s up", net::RequestSlot() + 1, m.sequence, calls.c_str(),
        ViewText(m.member, m.memberTag).c_str(), ViewText(after, afterTag).c_str(), PanelsText(FollowedPanels()).c_str());
    Answer(m.sequence, proto::ScreenAnswerKind::Accepted, afterTag);
}

void OnAnswer(proto::ScreenAnswer const& m) {
    if (!lockstep::Driven()) return;
    if (loot::OnAnswer(m)) return;
    bool member = false, wheel = false, invEquip = false, invJunk = false, invSelect = false, lootSelect = false;
    uint8_t readingClick = 0;
    uint32_t opener = 0;
    uint8_t own = R::kNoOwnPage;
    std::string what = "no request of ours";
    {
        auto it = std::find_if(g_clicks.out.begin(), g_clicks.out.end(), [&](Clicks::Out const& o) { return o.sequence == m.sequence; });
        if (it != g_clicks.out.end())
            member = it->member, wheel = it->wheel, own = it->ownPage, what = it->what, readingClick = it->reading,
            opener = it->opener, invEquip = it->invEquip, invJunk = it->invJunk, invSelect = it->invSelect,
            lootSelect = it->lootSelect, g_clicks.out.erase(it);
        else what = "a request we no longer have";
    }
    counters::Add("screens: the host's answer to our request", AnswerName(m.kind), "%u (%s)", m.sequence, what.c_str());
    if (g_clicks.lines++ < 300) Log("screens: the host's answer to our request %u (%s): %s (%s)", m.sequence, what.c_str(), AnswerName(m.kind), m.memberTag.c_str());
    if (m.kind == proto::ScreenAnswerKind::Accepted) return own != R::kNoOwnPage ? OpenOwnPage(own) : void();
    codex::Answered(m.sequence);
    if (m.kind == proto::ScreenAnswerKind::CantOpen) notice::HeardRefusal(notice::GameNo::Silent, "our screen key: the host's opener refused it");
    if (member && g_our.on) ShowMember();
    if (UBioSFPanel* inv = (invEquip || invJunk) && g_our.on ? inventory::Panel() : nullptr) {
        flash::Movie const movie = flash::Movie::Of(inv);
        Apply apply;
        if (invEquip && movie) {
            flash::Value listener, result;
            if (movie.Get("_root.keyListener", &listener)) movie.Invoke("_root.com.Nav.enable", &result, &listener, 1);
        }
        if (invJunk) inventory::Redisplay("the host refused our junk mark");
    }
    if (g_our.on && inventory::Panel() && inventory::Kept("ask") == std::to_string(m.sequence)) inventory::Keep("ask", {}), invSelect = true;
    if (invSelect && g_our.on && inventory::Panel()) inventory::Keep("back", "1");
    if (g_our.on && inventory::LootPanel() && inventory::Kept("ask", true) == std::to_string(m.sequence)) inventory::Keep("ask", {}, true), lootSelect = true;
    if (lootSelect && g_our.on && inventory::LootPanel()) inventory::Keep("back", "1", true);
    if (UBioSFPanel* w = wheel && g_our.on ? Up("MenuBrowser") : nullptr) RestoreWheel(w, "the host refused our click");
    if (ReadingPage const* r = readingClick && g_our.on && opener == g_our.opener ? ReadingOf(readingClick) : nullptr) {
        Apply apply;
        r->restore(AnswerName(m.kind));
    }
}

ItemKey RunningItem() {
    return g_running;
}

char const* UnderBox(proto::ScreenCall const& c, proto::ScreenAnswerKind* kind) {
    *kind = proto::ScreenAnswerKind::Busy;
    if (lockstep::Driven() || !msgbox::AnyUp()) return nullptr;
    bool other = false;
    for (UBioSFPanel* p : flash::Panels("MessageBox")) other |= p && !p->bToBeRemoved && !msgbox::OnItsOwnClock(msgbox::HandlerOf(p));
    if (!other) return nullptr;
    if (c.call == R::MenuCall::Notice || c.call == R::MenuCall::OwnPageBack || c.call == R::MenuCall::InventoryBox) return nullptr;
    if (c.call == R::MenuCall::Wheel && OwnPageOf(c.command, c.arguments) != R::kNoOwnPage) return nullptr;
    if (areamap::AsksBoxUp(c)) return nullptr;
    return NoticeBox(nullptr) ? "a talent notice of ours came up over the screen" : "a box of ours is up over our followed menu (it takes every click in the game alone)";
}

bool ReadingCopy(UBioSFPanel* panel, uint8_t page) {
    ReadingPage const* r = ReadingOf(page);
    return r && lockstep::Driven() && g_our.on && panel && panel == Up(r->tag) && uilock::IsShared(panel);
}

bool Batched(R::MenuCall call) {
    return std::any_of(g_clicks.batch.begin(), g_clicks.batch.end(), [call](proto::ScreenCall const& c) { return c.call == call; });
}

bool BatchFull() {
    return g_clicks.batch.size() >= proto::kMaxScreenCalls;
}

bool CatchReading(UBioSFPanel* panel, uint8_t page, proto::ScreenCall call) {
    if (!ReadingCopy(panel, page)) return false;
    AddCall(std::move(call));
    g_clicks.batchReading = page;
    return true;
}

Recorded RecordReading(uint8_t page, R::MenuCall call, uint8_t command, std::vector<std::string> const& arguments, bool followedAtStart, bool always) {
    ReadingPage const* r = ReadingOf(page);
    if (!r || lockstep::Driven() || (!always && (!g_host.on || !(followedAtStart || (FollowedPanels() & page))))) return {};
    Call c;
    c.command = command, c.arguments = arguments;
    uint16_t const after = MenuPanels();
    rec::ItemPlace const place = Record(c, call, after, 0, false);
    if (g_hostLines++ < 200)
        Log("screens: the host's %s(%u, %s) on its followed %s: an item%s, %s up after it", R::MenuCallName(call), command, ArgumentsText(arguments).c_str(),
            r->word, g_byClient ? " (player 2's request, run by us)" : "", PanelsText(after).c_str());
    if (!after && g_host.on) FollowEnds();
    return {place.recorded, static_cast<uint8_t>(place.world), place.gap, place.index};
}

bool Follows(uint8_t page) {
    return !lockstep::Driven() && g_host.on && (FollowedPanels() & page);
}

void OnReadingStart(uint8_t page) {
    if (lockstep::Driven() || !g_host.on || !(FollowedPanels() & page) || !ReadingOf(page)) return;
    g_host.readingViewDue |= page;
}

uint32_t SendRequest(proto::ScreenRequest r) {
    r.sequence = ++g_clicks.sequence;
    Send(r);
    return r.sequence;
}

void AsksOpen() {
    g_clicks.openAsked = true;
}

void AsksOpenInventory() {
    g_clicks.invAsked = true;
}

bool AsksCloseInventory() {
    if (!InventoryCopyUp()) return false;
    AddCall(R::MenuCall::ShowEquipmentGui, 0, {});
    return true;
}

bool AsksClose() {
    UBioSFPanel* copy = g_our.on ? Up("CharacterRecord") : nullptr;
    if (!copy || !uilock::IsShared(copy)) return false;
    AddCall(R::MenuCall::ShowSquadGui, 0, {});
    return true;
}

bool ScriptOverride(UObject* self, FFrame* stack, void* result) {
    if (!stack) return false;
    UStruct const* const node = stack->Node;
    if (node == g_canPauseFn && g_hostCanPause) {
        if (result) *static_cast<uint32_t*>(result) = Up("MessageBox") ? 0 : 1;
        return true;
    }
    if (node == g_photoFn) {
        bool const driven = lockstep::Driven();
        if (!driven && !g_byClient && !g_applying && InviteButton() && Up("MenuBrowser") && !PagePanel() && !OwnPageUp()) {
            if (!g_open.empty() && g_open.front() == stack) g_call.blocked = true;
            if (g_hostClickLines++ < 200) Log("screens: our own TryEnterPhotoMode (the gamepad's Y) on our wheel: Invite Player, our invite box at the frame start");
            g_hostInvite = true;
            return true;
        }
        if ((!driven && (!net::HostWithPartner() || g_byClient)) || g_applying) return false;
        if (!g_open.empty() && g_open.front() == stack) g_call.blocked = true;
        if (g_hostClickLines++ < 200) Log("screens: our own TryEnterPhotoMode refused: photo mode is off in a co-op session");
        Refuse(kPhotoNote);
        return true;
    }
    if (!lockstep::Driven() || g_applying) return false;
    if ((node == g_sortFn || node == g_junkFn) && self && self->IsA(UBioSFHandler::StaticClass()) && static_cast<UBioSFHandler*>(self)->oPanel == inventory::Panel() &&
        LockerToBe()) {
        counters::Add("screens: locker click dropped", node == g_sortFn ? "NextSort" : "MarkItemAsJunk", "before the opener");
        if (g_invLines++ < 300) Log("screens: our crew locker's %s before the host's opener item marked it shared: dropped", node == g_sortFn ? "NextSort" : "MarkItemAsJunk");
        return true;
    }
    if ((node == g_sortFn || node == g_junkFn) && self && self->IsA(UBioSFHandler::StaticClass()) && static_cast<UBioSFHandler*>(self)->oPanel == inventory::Panel() &&
        InventoryCopyUp()) {
        if (node == g_sortFn) {
            AddCall(R::MenuCall::InventorySort, 0, {});
        } else if (stack->Locals) {
            auto const* p = reinterpret_cast<UBioSFHandler_Inventory_execMarkItemAsJunk_Parms const*>(stack->Locals);
            AddCall(R::MenuCall::InventoryJunk, p->val & 1 ? 1 : 0, {std::to_string(p->Index)});
        }
        if (g_invLines++ < 300) Log("screens: our inventory copy's %s caught: a request", node == g_sortFn ? "NextSort" : "MarkItemAsJunk");
        return true;
    }
    for (size_t i = 0; i < kReadingCount; ++i) {
        ReadingPage const& r = kReadingPages[i];
        if (node != g_readingFns[i]) continue;
        for (FFrame const* f : g_open)
            if (f != stack) return false;
        bool const show = stack->Locals && (*reinterpret_cast<uint32_t const*>(stack->Locals) & 1);
        if (show && !g_our.on) {
            g_clicks.readingAsked |= r.panel;
            if (g_clicks.lines++ < 300)
                Log("screens: our own %s (%s(true)) with no copy up: a request for the host's %s at our next frame start", r.letter, R::MenuCallName(r.key), r.word);
            return true;
        }
        if (!show && ReadingCopy(Up(r.tag), r.panel)) {
            AddCall(r.key, 0, {});
            g_clicks.batchReading = r.panel;
            if (g_clicks.lines++ < 300) Log("screens: our own %s (%s(false)) over our %s copy: its close, a request", r.letter, R::MenuCallName(r.key), r.word);
            return true;
        }
        return false;
    }
    bool menu = false;
    for (UFunction const* f : g_menuFns) menu |= node == f;
    if (!menu) return false;
    for (FFrame const* f : g_open)
        if (f != stack && WatchedFn(f->Node) != Fn::ShowMenuGui) return false;
    g_clicks.menuAsked = true;
    if (result) *static_cast<uint32_t*>(result) = 0;
    char const* mode = node->Outer ? node->Outer->Name.GetName() : nullptr;
    if (g_clicks.lines++ < 300)
        Log("screens: our own %s.ShowMenuGui with no screen key around it: a request for the host's wheel at our next frame start", mode ? mode : "?");
    return true;
}

void Command(std::string const& arg) {
    if (int row = -1; sscanf(arg.c_str(), "test plantrow %d", &row) == 1) return inventory::PlantRow(row);
    if (arg == "test unfollowloot") return g_lootUnfollow = true, Log("screens: test: the next loot screen our pass opens gets no opener item (a plant)");
    if (arg == "test unfollowshop") return g_shopUnfollow = true, Log("screens: test: the next shop our pass opens gets no opener item (a plant)");
    if (arg == "test unfollowspec") return g_specUnfollow = true, Log("screens: test: the next specialization screen our pass opens gets no opener item (a plant)");
    if (arg == "test dropcopy specialization")
        return g_specDropCopy = true, Log("screens: test: the next specialization screen our replay opens closes before the host's opener item (a plant)");
    if (arg == "test unfollowlocker")
        return g_lockerUnfollow = true, Log("screens: test: the next crew locker our pass opens gets no opener item (a plant)");
    if (arg == "test shopsort") {
        Apply apply;
        return shop::SortCopy();
    }
    if (arg == "test sortcopy") {
        Apply apply;
        return inventory::SortCopy();
    }
    if (arg == "test slot off") {
        slotcatch::Uninstall();
        return Log("screens: test: our command slot catch off (the slots the game's again; player 2's clicks on a shared copy run there now)");
    }
    if (arg == "test slot on") return void(slotcatch::Install());
    unsigned ms = 0;
    if (arg == "test lootcheck off" || sscanf(arg.c_str(), "test lootcheck %u", &ms) == 1) {
        g_testLootCheckMs = arg == "test lootcheck off" ? 0 : ms;
        return Log("screens: test: at our run of the host's next CloseMods the ordered channel held %u ms (a plant; 0 off)", g_testLootCheckMs);
    }
    if (arg == "test hold off" || sscanf(arg.c_str(), "test hold %u", &ms) == 1) {
        g_clicks.holdMs = arg == "test hold off" ? 0 : ms;
        return Log("screens: test: our requests to the host %s", g_clicks.holdMs ? ("held " + std::to_string(g_clicks.holdMs) + " ms each before they go").c_str() : "go at once");
    }
    if (!arg.empty() && arg != "status")
        return Log("usage: screens [status] | screens test hold <ms>|off | screens test slot off|on | screens test plantrow <row> | screens test sortcopy | screens test lootcheck <ms>|off | screens test unfollowloot | "
                   "screens test unfollowshop | screens test shopsort | screens test unfollowlocker | screens test unfollowspec | screens test dropcopy specialization");
    Log("screens: status: host %s (opener %u), ours %s (opener %u, shared %d); player 2's requests: %u sent, %zu unanswered, %zu held, hold %u ms; the U's "
        "second step %s",
        g_host.on ? "followed" : "none", g_host.opener, g_our.on ? "up" : "none", g_our.opener, Up("CharacterRecord") && uilock::IsShared(Up("CharacterRecord")),
        g_clicks.sequence, g_clicks.out.size(), g_clicks.held.size(), g_clicks.holdMs, g_second.opener ? "due" : "none");
    UBioSFPanel* wheel = Up("MenuBrowser");
    for (ReadingPage const& r : kReadingPages)
        Log("screens: %s: side=%s followed=%d copy=%d", r.word, lockstep::Driven() ? "p2" : "host", (MenuPanels() & r.panel) ? 1 : 0,
            ReadingCopy(Up(r.tag), r.panel) ? 1 : 0);
    Waited const waited = WaitedPage();
    Log("screens: wheel: side=%s on=%d opener=%u panels=%u hostpage=%u partnerpage=%u waitedslot=%d playerpages=%u/%u ourpage=%u waiting=%d shared=%d spent=%d "
        "optionsonly=%d",
        lockstep::Driven() ? "p2" : "host", lockstep::Driven() ? g_our.on : g_host.on, lockstep::Driven() ? g_our.opener : g_host.opener, MenuPanels(),
        lockstep::Driven() ? g_our.hostPage : g_host.page, waited.page, waited.slot, g_host.playerPage[0], g_host.playerPage[1], g_our.page,
        wheel && uilock::IsWaiting(wheel), wheel && uilock::IsShared(wheel), wheel && WheelSpent(wheel), wheel && OffersOptionsOnly(wheel));
}

uint16_t CheckDiffers(proto::MenuCheck const& host, uint32_t hostPersonal, uint32_t hostPersonalList) {
    proto::MenuCheck ours;
    FillCheck(&ours);
    uint32_t ourPersonal = 0, ourPersonalList = 0;
    loot::FillCheck(0, &ourPersonal, &ourPersonalList);
    std::string const now = std::to_string(host.opener) + "/" + std::to_string(host.panels) + "/" + std::to_string(host.member) + "/" + std::to_string(host.slot) + "/" +
                            std::to_string(host.mode) + "/" + std::to_string(host.loot) + "/" + std::to_string(host.shop) + "/" + std::to_string(hostPersonal) + "/" +
                            std::to_string(hostPersonalList) + "/" + std::to_string(ours.opener) + "/" + std::to_string(ours.panels) + "/" + std::to_string(ours.member) +
                            "/" + std::to_string(ours.slot) + "/" + std::to_string(ours.mode) + "/" + std::to_string(ours.loot) + "/" + std::to_string(ours.shop) + "/" +
                            std::to_string(ourPersonal) + "/" + std::to_string(ourPersonalList) + "/" + std::to_string(host.specialization) + "/" +
                            std::to_string(ours.specialization) + "/" + std::to_string(host.selected) + "/" + std::to_string(ours.selected) + "/" +
                            std::to_string(host.lootSelected) + "/" + std::to_string(ours.lootSelected) + "/" + std::to_string(host.codexSelected) + "/" +
                            std::to_string(ours.codexSelected);
    bool const changed = now != std::exchange(g_lastDiffer, now);
    bool const selected = !ours.selected || !host.selected || ours.selected == host.selected;
    bool const lootSelected = !ours.lootSelected || !host.lootSelected || ours.lootSelected == host.lootSelected;
    bool const codexSelected = !ours.codexSelected || !host.codexSelected || ours.codexSelected == host.codexSelected;
    if (ours.opener == host.opener && ours.panels == host.panels && ours.member == host.member && ours.slot == host.slot && ours.mode == host.mode &&
        ours.loot == host.loot && ours.shop == host.shop && ourPersonal == hostPersonal && ourPersonalList == hostPersonalList &&
        ours.specialization == host.specialization && selected && lootSelected && codexSelected)
        return 0;
    if (changed)
        Log("screens: the check's followed menu differs: the host's opener %u with %s up (the inventory's member %u, slot %u, mode %u, selection %08x; the "
            "momentary loot %08x, the Loot list's selection %08x; the shop %08x; player 2's own loot screen %u, its crate's list %08x; the specialization "
            "screen %08x; the codex's selection %08x), ours %u with %s up (%u, %u, %u, %08x; %08x, %08x; %08x; %u, %08x; %08x (%s); %08x)",
            host.opener, PanelsText(host.panels).c_str(), host.member, host.slot, host.mode, host.selected, host.loot, host.lootSelected, host.shop, hostPersonal,
            hostPersonalList, host.specialization, host.codexSelected, ours.opener, PanelsText(ours.panels).c_str(), ours.member, ours.slot, ours.mode,
            ours.selected, ours.loot, ours.lootSelected, ours.shop, ourPersonal, ourPersonalList, ours.specialization, specialization::Text().c_str(),
            ours.codexSelected);
    return proto::kPartUi;
}

}
