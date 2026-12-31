// Copyright © 2026 Konstantin Köppe and Dominik König (Mellow Fellows) and contributors (see CONTRIBUTORS)
// SPDX-License-Identifier: LicenseRef-MellowFellows-Noncommercial-1.0
// See LICENSE.md.
#pragma once

#include "core/lockstep/record_parts.hpp"

namespace mecoop::record {

constexpr uint32_t HackOwnerValue(int slot, uint32_t interaction, bool paused) {
    return (slot ? 1u : 0u) | (paused ? 2u : 0u) | (slot == 2 ? 4u : 0u) | (slot ? interaction << 3 : 0u);
}
struct HackOwnerOf {
    int slot;
    bool paused;
    uint32_t interaction;
    constexpr explicit HackOwnerOf(uint32_t v) : slot((v & 1u) ? ((v & 4u) ? 2 : 1) : 0), paused((v & 2u) != 0), interaction(v >> 3) {}
};
static_assert(HackOwnerOf(HackOwnerValue(1, 12345, true)).slot == 1 && HackOwnerOf(HackOwnerValue(1, 12345, true)).paused &&
              HackOwnerOf(HackOwnerValue(1, 12345, true)).interaction == 12345, "HackOwner's value round-trips");
static_assert(HackOwnerOf(HackOwnerValue(2, 54321, false)).slot == 2 && !HackOwnerOf(HackOwnerValue(2, 54321, false)).paused &&
              HackOwnerOf(HackOwnerValue(2, 54321, false)).interaction == 54321, "HackOwner's slot 2 round-trips");
static_assert(HackOwnerOf(HackOwnerValue(0, 7, true)).slot == 0 && HackOwnerOf(HackOwnerValue(0, 7, true)).paused &&
              HackOwnerOf(HackOwnerValue(0, 7, false)).interaction == 0, "the host's own hack carries no interaction");

enum class DrawSource : uint8_t { NativeRand, RandomInt, RandomFloat, Seed, FindByTag, ConvTest, PlayerClear, StartCheck, Seat, HackOwner, TimerClock, FactoryTry, LootOwner, TutorialGate };
constexpr size_t kDrawSources = static_cast<size_t>(DrawSource::TutorialGate) + 1;
enum : uint32_t { kLootOwnerShared = 0, kLootOwnerHost = 1, kLootOwnerPartner = 2 };
constexpr uint32_t LootOwnerValue(uint32_t owner, uint32_t interaction, int slot) {
    return owner == kLootOwnerPartner ? ((slot == 2 ? 3u : 2u) | (interaction << 2)) : owner;
}
constexpr uint32_t LootOwnerOf(uint32_t value) { return (value & 3u) == 3u ? kLootOwnerPartner : value & 3u; }
constexpr int LootOwnerSlot(uint32_t value) { return (value & 3u) == 3u ? 2 : (value & 3u) == 2u ? 1 : 0; }
constexpr uint32_t LootOwnerInteraction(uint32_t value) { return value >> 2; }
static_assert(LootOwnerOf(LootOwnerValue(kLootOwnerPartner, 12345, 1)) == kLootOwnerPartner && LootOwnerInteraction(LootOwnerValue(kLootOwnerPartner, 12345, 1)) == 12345 &&
              LootOwnerSlot(LootOwnerValue(kLootOwnerPartner, 12345, 1)) == 1, "LootOwner's value round-trips");
static_assert(LootOwnerOf(LootOwnerValue(kLootOwnerPartner, 9, 2)) == kLootOwnerPartner && LootOwnerSlot(LootOwnerValue(kLootOwnerPartner, 9, 2)) == 2 &&
              LootOwnerInteraction(LootOwnerValue(kLootOwnerPartner, 9, 2)) == 9 && LootOwnerSlot(kLootOwnerHost) == 0, "LootOwner's slot round-trips");
constexpr uint32_t kTimerClockNoHandler = 0x80000000u;
constexpr bool GameDrawHasSite(DrawSource s) { return s == DrawSource::ConvTest || s == DrawSource::Seat; }
constexpr bool GameDrawHasAnswer(DrawSource s) {
    return s == DrawSource::Seat || s == DrawSource::TimerClock || s == DrawSource::LootOwner;
}

enum class SquadForm : uint8_t { None, Placed, Player, Hacked, Other, Owned };
struct Squad {
    ObjectName pawn;
    SquadForm form = SquadForm::None;
    ObjectName squad;
    bool member = true;
    Exact exact;
};

struct Collision {
    ObjectName pawn;
    uint8_t bits = 0;
    Exact exact;
};

struct HitRef {
    uint8_t kind = 0;
    uint32_t id = 0;
    std::string path;
    uint8_t place = 0;
};
struct Hit {
    ObjectName target;
    uint32_t n = 0;
    float amount = 0;
    float health = 0, shield = 0;
    float momentum[3] = {};
    bool killed = false;
    bool deathAnim = false;
    bool knockedDown = false;
    bool cleared = false;
    uint32_t instigatorId = 0;
    float location[3] = {};
    int32_t hitItem = 0;
    bool hitMesh = false;
    HitRef causer, damageObject, physMaterial;
    std::string damageType, bone;
};

struct PlaceableSet {
    ObjectName placeable;
    bool taken = false, completed = false;
};

struct Knockdown {
    ObjectName pawn;
    uint32_t n = 0;
    float momentum[3] = {};
    float place[3] = {};
    bool fell = true;
    bool cleared = false;
};

enum class UiCloseKind : uint8_t { GalaxyMap, MapConfirm, MessageStep, Tutorial, PartyConfirm };
struct UiClose {
    UiCloseKind kind = UiCloseKind::GalaxyMap;
    uint8_t command = 0;
    int32_t context = 0;
    OpRef op = 0;
};
inline char const* UiCloseName(UiCloseKind k) {
    return k == UiCloseKind::GalaxyMap      ? "galaxy map"
           : k == UiCloseKind::MapConfirm  ? "galaxy map's confirm box"
           : k == UiCloseKind::MessageStep ? "a message step's box"
           : k == UiCloseKind::Tutorial    ? "a tutorial's box"
           : k == UiCloseKind::PartyConfirm ? "the squad screen's confirm box"
                                            : "?";
}

enum : uint8_t {
    kMapZoom = 1,
    kMapBox = 2,
    kMapClosingPlanet = 4,
    kMapRefreshUsable = 8,
    kMapUnhidden = 16,
    kMapLevel = 32,
};
constexpr uint8_t kMapEffects = 63;
enum : uint8_t {
    kMapPressButton = 1,
    kMapPressPartner = 2,
};
constexpr uint8_t kMapPresses = 3;
constexpr size_t kMaxMapTag = 255;
enum class Screen : uint8_t { GalaxyMap, PartySelect, CharacterRecord };
constexpr uint8_t kPartyPicks = 0x80;
enum class MenuCall : uint8_t {
    ShowSquadGui, ShowEquipmentGui, TryEnterPhotoMode, Wheel, CharacterRecord, SharedIGG, ToggleHelmet, View, Notice,
    PartyMember, PartyAccept, PartyCompanion, MapCommand, ShowMenuGui, OwnPageBack, ShowJournalGui, Journal, JournalCollapse, JournalView,
    ShowCodexGui, Codex, CodexSelect, CodexView, ShowMapGui, AreaMap, AreaMapView, AreaMapReturn,
    Inventory, XMods, Loot, InventorySort, InventoryJunk, InventoryMovie, InventoryBox, InventoryRebuild, LootScreen, LootSection,
    ShopScreen, ShopSection, Shop, ShopMovie, ShopRebuild, LockerScreen, LootOpen, LootRun, LootClose, SpecializationScreen, Specialization,
    CrateList, HackClose, CarSeats, TutorialBox, TutorialAnswer,
};
constexpr uint8_t kCarSeatsHandover = 16;
inline uint8_t CarSeatsValue(int driver, int gunner, bool handover, int from) {
    return static_cast<uint8_t>((driver & 3) | (gunner & 3) << 2 | (handover ? kCarSeatsHandover : 0) | (from & 3) << 5);
}
inline bool PersonalCall(MenuCall c) {
    return c == MenuCall::LootOpen || c == MenuCall::LootRun || c == MenuCall::LootClose || c == MenuCall::CrateList || c == MenuCall::HackClose ||
           c == MenuCall::CarSeats;
}
struct ScreenCommand;
int PersonalOwner(ScreenCommand const& c);
inline bool PersonalLootCall(MenuCall c) {
    return PersonalCall(c) && c != MenuCall::HackClose && c != MenuCall::CarSeats;
}
enum : uint8_t { kLootTakeAll = 1, kLootSalvage = 9, kLootSalvageTakeAll = 10 };
enum : uint8_t {
    kLootCloseStory = 1, kLootCloseScene = 2, kLootCloseBox = 3, kLootCloseShop = 4, kLootCloseMenu = 5, kLootCloseGameOver = 6, kLootCloseSave = 7,
    kLootCloseAutosave = 8, kLootCloseTransition = 9, kLootCloseLevel = 10, kLootCloseLocker = 11, kLootCloseRefused = 12,
};
enum : uint8_t { kHackCloseObject = 13, kHackCloseLoad = 14 };
constexpr size_t kMaxCratePath = 160;
constexpr uint8_t kLockerMember = 0xFE;
inline bool ShopCall(MenuCall c) {
    return c == MenuCall::Shop || c == MenuCall::ShopMovie;
}
enum : uint8_t { kShopBuyTab = 1, kShopSellTab = 2, kShopBuybackTab = 3, kShopSort = 4, kShopJunk = 5, kShopSellAllJunk = 6, kShopCompare = 7 };
enum : uint8_t { kLootPending = 0, kLootMomentary = 1 };
inline bool InventoryCall(MenuCall c) {
    return c == MenuCall::Inventory || c == MenuCall::XMods || c == MenuCall::Loot || c == MenuCall::InventorySort || c == MenuCall::InventoryJunk ||
           c == MenuCall::InventoryMovie || c == MenuCall::InventoryBox || c == MenuCall::InventoryRebuild;
}
enum : uint8_t { kInvShowMods = 1, kInvCloseMods = 2, kInvShowDetails = 3, kInvCloseDetails = 4, kInvShowLeft = 5, kInvCloseLeft = 6, kInvSelect = 7 };
enum : uint8_t { kInvRebuildList = 1, kInvRebuildXMods = 2, kInvRebuildLoot = 4 };
enum : uint8_t {
    kInvBoxNotice = 0, kInvBoxEquip = 1, kInvBoxSalvage = 2, kInvBoxXModSalvage = 3, kInvBoxLootSalvage = 4, kInvBoxShopSale = 5, kInvBoxShopJunk = 6, kInvBoxes = 7
};
struct ProgressionLiveMod {
    uint8_t slot = 0;
    int32_t id = 0, manufacturer = 0, plotConditional = 0;
    uint8_t sophistication = 0;
};
constexpr uint8_t kItemNew = 1, kItemJunk = 2, kItemNull = 4;
constexpr size_t kMaxProgressionLiveMods = 16;
struct ProgressionLiveItem {
    int32_t id = 0, manufacturer = 0, plotConditional = 0;
    uint8_t flags = 0;
    uint8_t sophistication = 0;
    std::vector<ProgressionLiveMod> mods;
};
struct LootSection {
    std::vector<ProgressionLiveItem> items;
    int32_t credits = 0, grenades = 0;
    float medigel = 0, salvage = 0;
    float cacheNormal = 0;
    uint8_t cacheUseLast = 0;
};
constexpr size_t kMaxLootItems = 512;
enum : uint16_t {
    kMenuWheel = 1, kMenuCharacterRecord = 2, kMenuJournal = 4, kMenuCodex = 8, kMenuMap = 16, kMenuInventory = 32, kMenuLoot = 64, kMenuBox = 128,
    kMenuShop = 256, kMenuSpecialization = 512
};
enum : uint8_t { kOwnPageMainMenuBox = 8, kOwnPageExitBox = 9, kOwnPageInvite = 10, kNoOwnPage = 0xFF };
constexpr uint16_t kMenuPanels = 1023;
struct ScreenRow {
    uint8_t argument = 0;
    int32_t invIndex = -1;
    int32_t id = 0;
    int32_t sophistication = 0;
    int32_t maker = 0;
    bool operator==(ScreenRow const&) const = default;
};
constexpr size_t kMaxScreenRows = 4;
constexpr int32_t kShopPlotRow = -2;
constexpr uint8_t kShopBasis = 0xFE;
struct ShopView {
    uint8_t buying = 0xFF, slot = 0xFF, sort = 0xFF;
    ScreenRow row = {};
    bool operator==(ShopView const&) const = default;
};
struct ShopPlot {
    int32_t exportId = 0, price = 0, name = 0, conditional = 0;
    bool operator==(ShopPlot const&) const = default;
};
constexpr size_t kMaxShopPath = 160, kMaxShopPlots = kMaxLootItems;
struct ShopSection {
    std::string shop;
    std::vector<ProgressionLiveItem> lists[3];
    std::vector<ShopPlot> plots[3];
    int32_t level = 0;
    uint8_t initialized = 0;
    float adjustment = 0;
    std::vector<ProgressionLiveItem> buyback;
    uint8_t sort = 0;
    float buyFactor = 0, sellFactor = 0;
};
inline char const* MenuCallName(MenuCall c) {
    return c == MenuCall::ShowSquadGui        ? "ShowSquadGui"
           : c == MenuCall::ShowEquipmentGui  ? "ShowEquipmentGui"
           : c == MenuCall::TryEnterPhotoMode ? "TryEnterPhotoMode"
           : c == MenuCall::Wheel             ? "BrowserWheel.HandleEvent"
           : c == MenuCall::CharacterRecord   ? "PCCharacterRecord.HandleEvent"
           : c == MenuCall::SharedIGG         ? "SharedIGG.HandleEvent"
           : c == MenuCall::ToggleHelmet      ? "CharacterRecord.ToggleHelmet"
           : c == MenuCall::View              ? "CharacterRecord.View"
           : c == MenuCall::Notice            ? "BioEventNotifier.OnTalentNoticeInput"
           : c == MenuCall::PartyMember       ? "PartySelect.PressHenchman"
           : c == MenuCall::PartyAccept       ? "PartySelect.AcceptParty"
           : c == MenuCall::PartyCompanion    ? "PartySelect.CompanionMark"
           : c == MenuCall::MapCommand        ? "BioSFHandler_GalaxyMap.HandleEvent"
           : c == MenuCall::ShowMenuGui       ? "ShowMenuGui"
           : c == MenuCall::OwnPageBack       ? "OwnPageBack"
           : c == MenuCall::ShowJournalGui    ? "ShowJournalGui"
           : c == MenuCall::Journal           ? "Journal.HandleEvent"
           : c == MenuCall::JournalCollapse   ? "Journal.Collapse"
           : c == MenuCall::JournalView       ? "Journal.View"
           : c == MenuCall::ShowCodexGui      ? "ShowCodexGui"
           : c == MenuCall::Codex             ? "Codex.HandleEvent"
           : c == MenuCall::CodexSelect       ? "Codex.Select"
           : c == MenuCall::CodexView         ? "Codex.View"
           : c == MenuCall::ShowMapGui        ? "ShowMapGui"
           : c == MenuCall::AreaMap           ? "AreaMap.HandleEvent"
           : c == MenuCall::AreaMapView       ? "AreaMap.View"
           : c == MenuCall::AreaMapReturn     ? "AreaMap.RTNConfirm"
           : c == MenuCall::Inventory         ? "PCInventory.HandleEvent"
           : c == MenuCall::XMods             ? "XMods.HandleEvent"
           : c == MenuCall::Loot              ? "Loot.HandleEvent"
           : c == MenuCall::InventorySort     ? "Inventory.NextSort"
           : c == MenuCall::InventoryJunk     ? "Inventory.MarkItemAsJunk"
           : c == MenuCall::InventoryMovie    ? "Inventory.Movie"
           : c == MenuCall::InventoryBox      ? "Inventory.Box"
           : c == MenuCall::InventoryRebuild  ? "Inventory.Rebuild"
           : c == MenuCall::LootScreen        ? "PopupLootGui"
           : c == MenuCall::LootSection       ? "Loot.Momentary"
           : c == MenuCall::ShopScreen        ? "OpenShop"
           : c == MenuCall::ShopSection       ? "Shop.Section"
           : c == MenuCall::Shop              ? "Shop.HandleEvent"
           : c == MenuCall::ShopMovie         ? "Shop.Movie"
           : c == MenuCall::ShopRebuild       ? "Shop.Rebuild"
           : c == MenuCall::LockerScreen      ? "ShowInventoryScreen"
           : c == MenuCall::LootOpen          ? "Loot.PersonalOpen"
           : c == MenuCall::LootRun           ? "Loot.PersonalRun"
           : c == MenuCall::LootClose         ? "Loot.PersonalClose"
           : c == MenuCall::SpecializationScreen ? "ShowSpecializationGui"
           : c == MenuCall::Specialization    ? "Specialization.HandleEvent"
           : c == MenuCall::CrateList         ? "Loot.CrateList"
           : c == MenuCall::HackClose         ? "Hack.Close"
           : c == MenuCall::CarSeats          ? "Car.Seats"
           : c == MenuCall::TutorialBox       ? "Tutorial.Box"
           : c == MenuCall::TutorialAnswer    ? "Tutorial.Answer"
                                              : "?";
}
constexpr size_t kMaxScreenArguments = 8, kMaxScreenArgument = 32;
constexpr size_t kMaxMenuLocks = 16;
struct ScreenCommand {
    Screen screen = Screen::GalaxyMap;
    std::vector<std::string> arguments;
    MenuCall call = MenuCall::ShowSquadGui;
    uint8_t mode = 0;
    uint32_t opener = 0;
    uint16_t panels = 0;
    bool ends = false;
    uint8_t page = 0xFF;
    uint8_t member = 0xFF;
    std::string memberTag;
    int32_t talent = -1;
    uint8_t handler = 0;
    uint8_t locks = 0;
    uint16_t lockBits = 0;
    uint8_t slot = 0xFF, xmodSlot = 0xFF;
    std::vector<ScreenRow> rows = {};
    LootSection loot = {};
    ShopView shopStart = {}, shopEnd = {};
    ShopSection shop = {};
    uint32_t interaction = 0;
    std::string crate;
    uint8_t command = 0;
    uint8_t level = 0;
    uint8_t effects = 0;
    uint32_t commits = 0;
    int32_t index = -1;
    std::string selected;
    bool hasCursor = false;
    float cursor[3] = {};
    uint8_t press = 0;
};

using GameInput = std::variant<Squad, Collision, Hit, PlaceableSet, Knockdown>;
using GameGapItem = std::variant<Squad, Collision, UiClose, ScreenCommand>;
inline char const* GameItemName(GameGapItem const& g) {
    static char const* const names[] = {"Squad", "Collision", "UiClose", "ScreenCommand"};
    static_assert(std::size(names) == std::variant_size_v<GameGapItem>);
    return g.index() < std::size(names) ? names[g.index()] : "?";
}

constexpr uint8_t kTransitionKinds = 9;

#define MECOOP_GAME_PASS_ITEMS(X) X(Squad, 7, Input) X(Collision, 8, Input) X(Hit, 9, Input) X(PlaceableSet, 10, Input) X(Knockdown, 13, Input)

MECOOP_WIRE_ENUM(DrawSource, NativeRand, TutorialGate)
MECOOP_WIRE_ENUM(UiCloseKind, GalaxyMap, PartyConfirm)
MECOOP_WIRE_ENUM(Screen, GalaxyMap, CharacterRecord)
MECOOP_WIRE_ENUM(MenuCall, ShowSquadGui, TutorialAnswer)
MECOOP_WIRE_ENUM(SquadForm, None, Owned)

template <class IO> void Fields(IO& io, Squad& m) {
    Fields(io, m.pawn);
    io.Enum(m.form, "form");
    if (m.form != SquadForm::None && m.form != SquadForm::Player) Fields(io, m.squad);
    if (m.form != SquadForm::None) io.Bool(m.member, "member");
    Fields(io, m.exact);
}
template <class IO> void Fields(IO& io, Collision& m) {
    Fields(io, m.pawn);
    io.U8(m.bits, "bits");
    Fields(io, m.exact);
}
template <class IO> void Fields(IO& io, HitRef& m) {
    io.U8(m.kind, "kind");
    io.Varint32(m.id, "id");
    io.Str(m.path, kMaxText, "path");
    io.U8(m.place, "place");
}
template <class IO> void Fields(IO& io, PlaceableSet& m) {
    Fields(io, m.placeable);
    io.Bool(m.taken, "taken");
    io.Bool(m.completed, "completed");
}
template <class IO> void Fields(IO& io, Hit& m) {
    Fields(io, m.target);
    io.Varint32(m.n, "n");
    io.F32(m.amount, "amount");
    io.F32(m.health, "health");
    io.F32(m.shield, "shield");
    for (float& f : m.momentum) io.F32(f, "momentum");
    io.Bool(m.killed, "killed");
    io.Bool(m.deathAnim, "deathAnim");
    io.Bool(m.knockedDown, "knockedDown");
    io.Bool(m.cleared, "cleared");
    io.Varint32(m.instigatorId, "instigatorId");
    for (float& f : m.location) io.F32(f, "location");
    io.I32(m.hitItem, "hitItem");
    io.Bool(m.hitMesh, "hitMesh");
    Fields(io, m.causer);
    Fields(io, m.damageObject);
    Fields(io, m.physMaterial);
    io.Str(m.damageType, kMaxText, "damageType");
    io.Str(m.bone, kMaxText, "bone");
}
template <class IO> void Fields(IO& io, Knockdown& m) {
    Fields(io, m.pawn);
    io.Varint32(m.n, "n");
    for (float& f : m.momentum) io.F32(f, "momentum");
    for (float& f : m.place) io.F32(f, "place");
    io.Bool(m.fell, "fell");
    io.Bool(m.cleared, "cleared");
}
template <class IO> void Fields(IO& io, UiClose& m) {
    io.Enum(m.kind, "kind");
    if (m.kind == UiCloseKind::GalaxyMap) return;
    io.U8(m.command, "command");
    io.I32(m.context, "context");
    if (m.kind == UiCloseKind::MessageStep) io.Ref(Dict::Op, m.op, "op");
}
template <class IO> void Fields(IO& io, ProgressionLiveMod& m) {
    io.U8(m.slot, "slot");
    io.I32(m.id, "id");
    io.I32(m.manufacturer, "manufacturer");
    io.I32(m.plotConditional, "plotConditional");
    io.U8(m.sophistication, "sophistication");
}
template <class IO> void Fields(IO& io, ProgressionLiveItem& m) {
    io.I32(m.id, "id");
    io.I32(m.manufacturer, "manufacturer");
    io.I32(m.plotConditional, "plotConditional");
    io.U8(m.flags, "flags");
    io.U8(m.sophistication, "sophistication");
    io.Array(m.mods, kMaxProgressionLiveMods, "mods");
}
template <class IO> void Rows(IO& io, std::vector<ScreenRow>& rows) {
    size_t n = rows.size();
    io.Count(n, kMaxScreenRows, 17, "rows");
    if constexpr (IO::kDecodes) rows.assign(n, {});
    for (ScreenRow& r : rows) {
        io.U8(r.argument, "row.argument");
        io.I32(r.invIndex, "row.invIndex");
        io.I32(r.id, "row.id");
        io.I32(r.sophistication, "row.sophistication");
        io.I32(r.maker, "row.maker");
    }
}
template <class IO> void Fields(IO& io, ScreenRow& r) {
    io.U8(r.argument, "row.argument");
    io.I32(r.invIndex, "row.invIndex");
    io.I32(r.id, "row.id");
    io.I32(r.sophistication, "row.sophistication");
    io.I32(r.maker, "row.maker");
}
template <class IO> void Fields(IO& io, ShopView& m) {
    io.U8(m.buying, "shop.buying");
    io.U8(m.slot, "shop.slot");
    io.U8(m.sort, "shop.sort");
    Fields(io, m.row);
}
template <class IO> void Fields(IO& io, ShopPlot& m) {
    io.I32(m.exportId, "exportId");
    io.I32(m.price, "price");
    io.I32(m.name, "name");
    io.I32(m.conditional, "conditional");
}
template <class IO> void Fields(IO& io, ShopSection& m) {
    io.Str(m.shop, kMaxShopPath, "shop.path");
    for (auto& l : m.lists) io.Array(l, kMaxLootItems, "shop.list");
    for (auto& p : m.plots) io.Array(p, kMaxShopPlots, "shop.plots");
    io.I32(m.level, "shop.level");
    io.U8(m.initialized, "shop.initialized");
    io.F32(m.adjustment, "shop.adjustment");
    io.Array(m.buyback, kMaxLootItems, "shop.buyback");
    io.U8(m.sort, "shop.sort");
    io.F32(m.buyFactor, "shop.buyFactor");
    io.F32(m.sellFactor, "shop.sellFactor");
}
inline int PersonalOwner(ScreenCommand const& c) {
    return c.page == 0xFF ? 1 : c.page;
}

template <class IO> void Fields(IO& io, ScreenCommand& m) {
    io.Enum(m.screen, "screen");
    io.U8(m.command, "command");
    if (m.screen == Screen::CharacterRecord) {
        io.Enum(m.call, "call");
        io.U8(m.mode, "mode");
        io.Varint32(m.opener, "opener");
        io.Flags16(m.panels, kMenuPanels, "panels");
        io.Bool(m.ends, "ends");
        io.U8(m.page, "page");
        io.U8(m.member, "member");
        if (m.member != 0xFF) io.Str(m.memberTag, kMaxMapTag, "memberTag");
        io.I32(m.talent, "talent");
        if (m.call == MenuCall::ToggleHelmet) io.U8(m.handler, "handler");
        size_t locks = m.locks;
        io.Count(locks, kMaxMenuLocks, 0, "locks");
        if constexpr (IO::kDecodes) m.locks = static_cast<uint8_t>(locks);
        if (m.locks) io.U16(m.lockBits, "lockBits");
        if (InventoryCall(m.call)) {
            io.U8(m.slot, "slot");
            io.U8(m.xmodSlot, "xmodSlot");
            Rows(io, m.rows);
        }
        if (m.call == MenuCall::LootSection || m.call == MenuCall::LootOpen || m.call == MenuCall::CrateList) {
            io.Array(m.loot.items, kMaxLootItems, "loot.items");
            io.I32(m.loot.credits, "loot.credits");
            io.I32(m.loot.grenades, "loot.grenades");
            io.F32(m.loot.medigel, "loot.medigel");
            io.F32(m.loot.salvage, "loot.salvage");
            io.F32(m.loot.cacheNormal, "loot.cacheNormal");
            io.U8(m.loot.cacheUseLast, "loot.cacheUseLast");
        }
        if (m.panels & kMenuShop) {
            Fields(io, m.shopStart);
            Fields(io, m.shopEnd);
        }
        if (m.call == MenuCall::ShopSection) Fields(io, m.shop);
        if (ShopCall(m.call)) Rows(io, m.rows);
        if (PersonalCall(m.call)) {
            io.Varint32(m.interaction, "interaction");
            if (m.call == MenuCall::LootOpen || m.call == MenuCall::CrateList) io.Str(m.crate, kMaxCratePath, "crate");
            if (m.call == MenuCall::LootRun) Rows(io, m.rows);
        }
    }
    if (m.screen == Screen::PartySelect || m.screen == Screen::CharacterRecord) {
        size_t n = m.arguments.size();
        io.Count(n, kMaxScreenArguments, 1, "arguments");
        if constexpr (IO::kDecodes) m.arguments.assign(n, {});
        for (std::string& a : m.arguments) io.Str(a, kMaxScreenArgument, "arguments");
        return;
    }
    io.U8(m.level, "level");
    io.Flags(m.effects, kMapEffects, "effects");
    io.Varint32(m.commits, "commits");
    io.I32(m.index, "index");
    io.Str(m.selected, kMaxMapTag, "selected");
    io.Bool(m.hasCursor, "hasCursor");
    if (m.hasCursor)
        for (float& f : m.cursor) io.F32(f, "cursor");
    io.Flags(m.press, kMapPresses, "press");
}
}
