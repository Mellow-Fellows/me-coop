// Copyright © 2026 Konstantin Köppe and Dominik König (Mellow Fellows) and contributors (see CONTRIBUTORS)
// SPDX-License-Identifier: LicenseRef-MellowFellows-Noncommercial-1.0
// See LICENSE.md.
#pragma once

#include <array>
#include <cstdint>
#include <cstdio>
#include <string>
#include <string_view>
#include <variant>
#include <vector>

#include "wire.hpp"

namespace mecoop::record {

using wire::PathHash;

inline uint32_t Fold(uint64_t h) {
    return static_cast<uint32_t>(h >> 32) ^ static_cast<uint32_t>(h);
}

inline uint64_t KeyIdentity(uint64_t makerPathHash, uint32_t pass, uint32_t n) {
    char bytes[16];
    for (int i = 0; i < 8; ++i) bytes[i] = static_cast<char>(makerPathHash >> (8 * i));
    for (int i = 0; i < 4; ++i) bytes[8 + i] = static_cast<char>(pass >> (8 * i)), bytes[12 + i] = static_cast<char>(n >> (8 * i));
    return PathHash(std::string_view(bytes, sizeof bytes));
}
inline uint64_t CopyIdentity(uint64_t counterFreePathHash, uint64_t keyIdentity) {
    char bytes[16];
    for (int i = 0; i < 8; ++i) bytes[i] = static_cast<char>(counterFreePathHash >> (8 * i)), bytes[8 + i] = static_cast<char>(keyIdentity >> (8 * i));
    return PathHash(std::string_view(bytes, sizeof bytes));
}
inline uint64_t MemberIdentity(uint8_t holderKind, uint64_t holderIdentity, std::string_view chain) {
    std::string bytes = "member ";
    bytes.append(chain);
    bytes.push_back(' ');
    bytes.push_back(static_cast<char>(holderKind));
    for (int i = 0; i < 8; ++i) bytes.push_back(static_cast<char>(holderIdentity >> (8 * i)));
    return PathHash(bytes);
}

enum class Dict : uint8_t { Level = 0, Op = 1, Actor = 2, Key = 3, Member = 4 };
constexpr unsigned kDictionaries = 5;
using LevelRef = uint32_t;
using OpRef = uint32_t;
using ActorRef = uint32_t;
using MemberRef = uint32_t;
using KeyRef = uint32_t;

struct LevelDef {
    std::string package;
};
enum class OpForm : uint8_t { Placed, Copy };
struct OpDef {
    OpForm form = OpForm::Placed;
    uint64_t pathHash = 0;
    LevelRef level = 0;
    KeyRef key = 0;
};
enum class ActorForm : uint8_t { Placed, Keyed };
struct ActorDef {
    ActorForm form = ActorForm::Placed;
    uint64_t pathHash = 0;
    LevelRef level = 0;
    KeyRef key = 0;
};
struct KeyDef {
    OpRef op = 0;
    uint32_t pass = 0;
    uint32_t n = 0;
};
struct MemberDef;
struct Dictionaries {
    std::vector<LevelDef> levels;
    std::vector<OpDef> ops;
    std::vector<ActorDef> actors;
    std::vector<KeyDef> keys;
    std::vector<MemberDef> members;
};

enum class ObjectKind : uint8_t { None, Synced, Actor, Object, Unnamed, Member, Player };
struct ObjectName {
    ObjectKind kind = ObjectKind::None;
    uint32_t ref = 0;
    uint64_t pathHash = 0;
    bool operator==(ObjectName const&) const = default;
};
struct MemberDef {
    ObjectName holder;
    std::string chain;
};

enum class ValueKind : uint8_t { Bool, Int, Float, String, Name, Object, ObjectList, Vector, StrRef, Unread, VectorList };
struct Value {
    ValueKind kind = ValueKind::Unread;
    uint32_t bits = 0;
    int32_t number = 0;
    std::string text;
    std::array<uint32_t, 3> vec{};
    std::vector<uint32_t> vecs;
    std::vector<ObjectName> objects;
};
struct VarValue {
    OpRef variable = 0;
    Value value;
};

enum class Slot : uint8_t { Activated = 0, Update = 1, DeActivated = 2, Script = 3 };
struct Place {
    OpRef op = 0;
    Slot slot = Slot::Update;
    uint32_t call = 0;
    uint32_t queueCalls = 0;
};
struct Exact {
    bool after = false;
    uint32_t items = 0;
};

struct Event {
    OpRef event = 0;
    ObjectName originator, instigator;
    bool allOutputs = true;
    std::vector<int32_t> outputs;
    bool pushTop = false;
    bool queues = false;
    std::vector<VarValue> vars;
    Exact exact;
};
enum class PlotKind : uint8_t { Bool, Int, Float };
enum class Writer : uint8_t { Gap, KismetPlotOp, PlotVariable, OpCall, Load, Unknown };
struct Plot {
    PlotKind kind = PlotKind::Bool;
    int32_t index = 0;
    uint32_t raw = 0;
    bool evaluateAchievement = false;
    Writer writer = Writer::Unknown;
    uint32_t callerRva = 0;
    uint32_t callerFunctionRva = 0;
    Exact exact;
};
enum : uint16_t {
    kLevelVisible = 0x1,
    kLevelLoaded = 0x2,
    kLevelLoadPending = 0x8,
    kLevelUnloadPending = 0x10,
    kLevelShouldBeLoaded = 0x200,
    kLevelShouldBeVisible = 0x400,
};
struct LevelState {
    LevelRef level = 0;
    uint16_t flags = 0;
    uint32_t generation = 0;
};
struct Levels {
    std::vector<LevelState> changed;
};
struct Trigger {
    ObjectName trigger;
    int32_t state = -1;
    Exact exact;
};
struct Nested {
    std::vector<OpRef> sequences;
};
enum : uint8_t { kClockTimeSeconds = 1, kClockTimeDilation = 2 };
struct Clock {
    uint8_t has = 0;
    uint32_t timeSecondsBits = 0;
    uint32_t timeDilationBits = 0;
};
struct OutputBits {
    static constexpr unsigned kWidth = 128;
    uint64_t lo = 0, hi = 0;
    bool Test(unsigned i) const { return i < 64 ? ((lo >> i) & 1) != 0 : i < kWidth && ((hi >> (i - 64)) & 1) != 0; }
    void Set(unsigned i) {
        if (i < 64) lo |= 1ull << i;
        else if (i < kWidth) hi |= 1ull << (i - 64);
    }
    bool Any() const { return lo || hi; }
    OutputBits operator|(OutputBits const& o) const { return {lo | o.lo, hi | o.hi}; }
    friend bool operator==(OutputBits const&, OutputBits const&) = default;
};
inline std::string HexOf(OutputBits const& b) {
    char buf[40];
    if (b.hi) snprintf(buf, sizeof buf, "0x%llx%016llx", static_cast<unsigned long long>(b.hi), static_cast<unsigned long long>(b.lo));
    else snprintf(buf, sizeof buf, "0x%llx", static_cast<unsigned long long>(b.lo));
    return buf;
}

struct TimedEnd {
    OpRef op = 0;
    OutputBits outputs;
    std::vector<VarValue> vars;
};
struct Running {
    OpRef op = 0;
    OutputBits outputs;
    std::vector<VarValue> vars;
};
struct Preload {
    OpRef sequence = 0;
    OpRef op = 0;
    Exact exact;
};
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
struct Draw {
    DrawSource source = DrawSource::NativeRand;
    uint32_t siteRva = 0;
    OpRef variable = 0;
    uint32_t n = 0;
    uint32_t value = 0;
    Value answer;
};

struct Activation {
    OpRef op = 0;
    uint32_t inputs = 0;
    uint32_t varHash = 0;
    OutputBits outputs;
};
struct UpdateInput {
    OpRef op = 0;
    uint32_t inputs = 0;
};
struct End {
    OpRef op = 0;
    OutputBits outputs;
    uint32_t varHash = 0;
};
enum class EventKind : uint8_t { World, Replay, Internal };
struct Fired {
    OpRef event = 0;
    bool allOutputs = true;
    std::vector<int32_t> outputs;
    ObjectName instigator, originator;
    bool fromQueued = false;
    EventKind kind = EventKind::World;
    bool queues = false;
};
struct PlotWritten {
    PlotKind kind = PlotKind::Bool;
    int32_t index = 0;
    uint32_t raw = 0;
};
enum : uint16_t { kRequestLoaded = 1, kRequestVisible = 2 };
struct Request {
    LevelRef level = 0;
    uint16_t requested = 0;
};
struct Conversation {
    ObjectName conversation, owner, target;
    OpRef node = 0;
    bool activated = false;
};
struct Made {
    KeyRef key = 0;
    ObjectName made;
    std::string hostName;
};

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
    float force = 0;
    float momentum[3] = {};
    bool killed = false;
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

enum : uint8_t { kMatineePlaying = 1, kMatineePaused = 2, kMatineeReverse = 4 };
struct Matinee {
    OpRef op = 0;
    uint32_t positionBits = 0;
    uint8_t flags = 0;
    Exact exact;
};

using Input = std::variant<Event, Plot, TimedEnd, Running, Draw, Preload, Squad, Collision, Hit, PlaceableSet, Matinee, Trigger>;
struct Retouched {
    ObjectName trigger;
    int32_t state = -1;
};
using TraceItem = std::variant<Activation, UpdateInput, End, Fired, PlotWritten, Request, Conversation, Made, Retouched>;
struct Placed {
    Place place;
    Input input;
};

struct SubPass {
    OpRef sequence = 0;
    uint32_t callerRva = 0;
    uint16_t ordinal = 0;
    uint32_t deltaBits = 0;
    std::vector<Placed> inputs;
    std::vector<TraceItem> trace;
};
struct Expect {
    TraceItem item;
};
struct Skip {
    bool on = false;
};
enum class TransitionKind : uint8_t { SelectReply, QueueReply, FinishSelectedReply, SkipNode, FinishEntryNode, End, Over, ForceReplies };
struct Transition {
    uint64_t conversation = 0;
    TransitionKind kind = TransitionKind::SelectReply;
    int32_t arg = -1;
    int32_t entry = -1;
    uint32_t result = 0;
    uint32_t inner = 0;
    uint32_t state = 0;
};
enum : uint32_t { kSkipRequested = 1, kSkipForceShowReplies = 2, kSkipProtectionDisabled = 4 };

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
    CrateList, HackClose, CarSeats,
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

enum class HeldUnit : uint8_t { Box, Screen, Menu };
struct UnitRuns {
    HeldUnit unit = HeldUnit::Box;
    uint32_t pass = 0;
    uint32_t opener = 0;
};

struct PurgedLevel {
    LevelRef level = 0;
};
struct Collect {
    bool fullPurge = false;
    uint32_t callerRva = 0;
    uint32_t collections = 1;
    std::vector<PurgedLevel> purged;
};

using GapItem = std::variant<Event, Plot, Levels, Trigger, Nested, Clock, SubPass, Expect, Skip, Transition, Preload, Matinee, Draw, Squad, Collision, UiClose,
                             ScreenCommand, UnitRuns, Collect>;
inline char const* GapItemName(GapItem const& g) {
    static char const* const names[] = {"Event", "Plot", "Levels",  "Trigger", "Nested", "Clock", "SubPass", "Expect",   "Skip",
                                        "Transition", "Preload", "Matinee", "Draw", "Squad", "Collision", "UiClose", "ScreenCommand",
                                        "UnitRuns", "Collect"};
    static_assert(std::size(names) == std::variant_size_v<GapItem>);
    return g.index() < std::size(names) ? names[g.index()] : "?";
}

enum : uint8_t { kHasGameTime = 1, kHasTimeSeconds = 2, kHasGapCount = 4, kHasItems = 8 };
struct PassHeader {
    uint32_t pass = 0;
    uint32_t deltaBits = 0;
    uint8_t flags = 0;
    uint32_t gameTimeBits = 0;
    uint32_t timeSecondsBits = 0;
    uint32_t gapCount = 0;
};
struct Record {
    uint32_t kismetWorld = 0;
    uint8_t d30World = 0;
    PassHeader header;
    std::vector<GapItem> gap;
    std::vector<Placed> inputs;
    std::vector<TraceItem> trace;
    uint64_t queueHash = 0;
};

inline void AppendU8(std::string& out, uint8_t v) {
    out.push_back(static_cast<char>(v));
}
inline void AppendU32(std::string& out, uint32_t v) {
    for (int i = 0; i < 4; ++i) out.push_back(static_cast<char>(v >> (8 * i)));
}
inline void AppendU64(std::string& out, uint64_t v) {
    for (int i = 0; i < 8; ++i) out.push_back(static_cast<char>(v >> (8 * i)));
}
inline void AppendVarint(std::string& out, uint64_t v) {
    do {
        uint8_t b = v & 0x7f;
        v >>= 7;
        out.push_back(static_cast<char>(v ? b | 0x80 : b));
    } while (v);
}
inline void AppendString(std::string& out, std::string_view s) {
    AppendVarint(out, s.size());
    out.append(s.data(), s.size());
}

inline void AppendObject(std::string& out, ObjectName const& o) {
    AppendU8(out, static_cast<uint8_t>(o.kind));
    if (o.kind == ObjectKind::Synced) AppendU32(out, o.ref);
    else if (o.kind != ObjectKind::None && o.kind != ObjectKind::Player) AppendU64(out, o.pathHash);
}

inline void AppendValue(std::string& out, Value const& v) {
    AppendU8(out, static_cast<uint8_t>(v.kind));
    switch (v.kind) {
        case ValueKind::Bool:
        case ValueKind::Int:
        case ValueKind::Float:
        case ValueKind::StrRef: AppendU32(out, v.bits); break;
        case ValueKind::String: AppendString(out, v.text); break;
        case ValueKind::Name:
            AppendString(out, v.text);
            AppendU32(out, static_cast<uint32_t>(v.number));
            break;
        case ValueKind::Object:
        case ValueKind::Unread: AppendObject(out, v.objects.empty() ? ObjectName{} : v.objects.front()); break;
        case ValueKind::ObjectList:
            AppendVarint(out, v.objects.size());
            for (ObjectName const& o : v.objects) AppendObject(out, o);
            break;
        case ValueKind::Vector:
            for (uint32_t b : v.vec) AppendU32(out, b);
            break;
        case ValueKind::VectorList:
            AppendVarint(out, v.vecs.size());
            for (uint32_t b : v.vecs) AppendU32(out, b);
            break;
    }
}

inline uint32_t VariableHash(std::string_view encodings) {
    return Fold(PathHash(encodings));
}

constexpr size_t kMaxPackage = 255;
constexpr size_t kMaxText = 0xFFFF;
constexpr size_t kMaxList = 0xFFFF;
constexpr size_t kMaxOutputs = 255;
constexpr size_t kMaxItems = 1u << 16;

MECOOP_WIRE_ENUM(OpForm, Placed, Copy)
MECOOP_WIRE_ENUM(ActorForm, Placed, Keyed)
MECOOP_WIRE_ENUM(ObjectKind, None, Player)
MECOOP_WIRE_ENUM(ValueKind, Bool, VectorList)
MECOOP_WIRE_ENUM(Slot, Activated, Script)
MECOOP_WIRE_ENUM(PlotKind, Bool, Float)
MECOOP_WIRE_ENUM(Writer, Gap, Unknown)
MECOOP_WIRE_ENUM(DrawSource, NativeRand, TutorialGate)
MECOOP_WIRE_ENUM(EventKind, World, Internal)
MECOOP_WIRE_ENUM(TransitionKind, SelectReply, ForceReplies)
MECOOP_WIRE_ENUM(UiCloseKind, GalaxyMap, PartyConfirm)
MECOOP_WIRE_ENUM(Screen, GalaxyMap, CharacterRecord)
MECOOP_WIRE_ENUM(MenuCall, ShowSquadGui, CarSeats)
MECOOP_WIRE_ENUM(HeldUnit, Box, Menu)
MECOOP_WIRE_ENUM(SquadForm, None, Owned)

template <class IO> void Fields(IO& io, LevelDef& m) { io.Str(m.package, kMaxPackage, "package"); }
template <class IO> void Fields(IO& io, OpDef& m) {
    io.Enum(m.form, "form");
    io.U64(m.pathHash, "pathHash");
    if (m.form == OpForm::Placed) io.Ref(Dict::Level, m.level, "level");
    else io.Ref(Dict::Key, m.key, "key");
}
template <class IO> void Fields(IO& io, ActorDef& m) {
    io.Enum(m.form, "form");
    if (m.form == ActorForm::Placed) {
        io.U64(m.pathHash, "pathHash");
        io.Ref(Dict::Level, m.level, "level");
    } else {
        io.Ref(Dict::Key, m.key, "key");
    }
}
template <class IO> void Fields(IO& io, KeyDef& m) {
    io.Ref(Dict::Op, m.op, "op");
    io.U32(m.pass, "pass");
    io.Varint32(m.n, "n");
}

template <class IO> void Fields(IO& io, ObjectName& m) {
    io.Enum(m.kind, "kind");
    switch (m.kind) {
        case ObjectKind::Synced: io.U32(m.ref, "id"); break;
        case ObjectKind::Actor: io.Ref(Dict::Actor, m.ref, "actor"); break;
        case ObjectKind::Object:
            io.Ref(Dict::Member, m.ref, "path");
            io.U64(m.pathHash, "pathHash");
            break;
        case ObjectKind::Unnamed: io.U64(m.pathHash, "pathHash"); break;
        case ObjectKind::Member:
            io.Ref(Dict::Member, m.ref, "member");
            io.U64(m.pathHash, "pathHash");
            break;
        case ObjectKind::None:
        case ObjectKind::Player: break;
    }
}
template <class IO> void Fields(IO& io, MemberDef& m) {
    Fields(io, m.holder);
    io.Str(m.chain, kMaxText, "chain");
}

template <class IO> void Fields(IO& io, Value& m) {
    io.Enum(m.kind, "kind");
    switch (m.kind) {
        case ValueKind::Bool:
        case ValueKind::Int:
        case ValueKind::Float:
        case ValueKind::StrRef: io.U32(m.bits, "bits"); break;
        case ValueKind::String: io.Str(m.text, kMaxText, "text"); break;
        case ValueKind::Name:
            io.Str(m.text, kMaxText, "text");
            io.I32(m.number, "number");
            break;
        case ValueKind::Vector:
            for (uint32_t& b : m.vec) io.U32(b, "vec");
            break;
        case ValueKind::VectorList: io.Array(m.vecs, kMaxList, "vecs"); break;
        case ValueKind::ObjectList: io.Array(m.objects, kMaxList, "objects"); break;
        case ValueKind::Object:
        case ValueKind::Unread: {
            ObjectName o = m.objects.empty() ? ObjectName{} : m.objects.front();
            Fields(io, o);
            if constexpr (IO::kDecodes) {
                m.objects.clear();
                if (o.kind != ObjectKind::None) m.objects.push_back(o);
            }
            break;
        }
    }
}
template <class IO> void Fields(IO& io, VarValue& m) {
    io.Ref(Dict::Op, m.variable, "variable");
    Fields(io, m.value);
}

template <class IO> void Fields(IO& io, Place& m) {
    io.Ref(Dict::Op, m.op, "op");
    io.Enum(m.slot, "slot");
    io.Varint32(m.call, "call");
    io.Varint32(m.queueCalls, "queueCalls");
}
template <class IO> void Fields(IO& io, Exact& m) {
    io.Bool(m.after, "after");
    io.Varint32(m.items, "items");
}

template <class IO> void Fields(IO& io, Event& m) {
    io.Ref(Dict::Op, m.event, "event");
    Fields(io, m.originator);
    Fields(io, m.instigator);
    io.Bool(m.allOutputs, "allOutputs");
    if (!m.allOutputs) io.Array(m.outputs, kMaxOutputs, "outputs");
    io.Bool(m.pushTop, "pushTop");
    io.Bool(m.queues, "queues");
    io.Array(m.vars, kMaxList, "vars");
    Fields(io, m.exact);
}
template <class IO> void Fields(IO& io, Plot& m) {
    io.Enum(m.kind, "kind");
    io.I32(m.index, "index");
    io.U32(m.raw, "raw");
    io.Bool(m.evaluateAchievement, "evaluateAchievement");
    io.Enum(m.writer, "writer");
    Fields(io, m.exact);
}
template <class IO> void Fields(IO& io, OutputBits& m) {
    io.Varint(m.lo, "outputsLo");
    io.Varint(m.hi, "outputsHi");
}
template <class IO> void Fields(IO& io, TimedEnd& m) {
    io.Ref(Dict::Op, m.op, "op");
    Fields(io, m.outputs);
    io.Array(m.vars, kMaxList, "vars");
}
template <class IO> void Fields(IO& io, Running& m) {
    io.Ref(Dict::Op, m.op, "op");
    Fields(io, m.outputs);
    io.Array(m.vars, kMaxList, "vars");
}
template <class IO> void Fields(IO& io, Preload& m) {
    io.Ref(Dict::Op, m.sequence, "sequence");
    io.Ref(Dict::Op, m.op, "op");
    Fields(io, m.exact);
}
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
    io.F32(m.force, "force");
    for (float& f : m.momentum) io.F32(f, "momentum");
    io.Bool(m.killed, "killed");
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
template <class IO> void Fields(IO& io, Draw& m) {
    io.Enum(m.source, "source");
    if (m.source == DrawSource::NativeRand || m.source == DrawSource::ConvTest || m.source == DrawSource::Seat) io.U32(m.siteRva, "siteRva");
    if (m.source == DrawSource::RandomInt || m.source == DrawSource::RandomFloat || m.source == DrawSource::FindByTag)
        io.Ref(Dict::Op, m.variable, "variable");
    io.Varint32(m.n, "n");
    if (m.source == DrawSource::FindByTag) Fields(io, m.answer);
    else io.U32(m.value, "value");
    if (m.source == DrawSource::Seat || m.source == DrawSource::TimerClock || m.source == DrawSource::LootOwner) Fields(io, m.answer);
}

template <class IO> void Fields(IO& io, Activation& m) {
    io.Ref(Dict::Op, m.op, "op");
    io.U32(m.inputs, "inputs");
    io.U32(m.varHash, "varHash");
    Fields(io, m.outputs);
}
template <class IO> void Fields(IO& io, UpdateInput& m) {
    io.Ref(Dict::Op, m.op, "op");
    io.U32(m.inputs, "inputs");
}
template <class IO> void Fields(IO& io, End& m) {
    io.Ref(Dict::Op, m.op, "op");
    Fields(io, m.outputs);
    io.U32(m.varHash, "varHash");
}
template <class IO> void Fields(IO& io, Fired& m) {
    io.Ref(Dict::Op, m.event, "event");
    io.Bool(m.allOutputs, "allOutputs");
    if (!m.allOutputs) io.Array(m.outputs, kMaxOutputs, "outputs");
    Fields(io, m.instigator);
    Fields(io, m.originator);
    io.Bool(m.fromQueued, "fromQueued");
    io.Enum(m.kind, "kind");
    io.Bool(m.queues, "queues");
}
template <class IO> void Fields(IO& io, PlotWritten& m) {
    io.Enum(m.kind, "kind");
    io.I32(m.index, "index");
    io.U32(m.raw, "raw");
}
template <class IO> void Fields(IO& io, Request& m) {
    io.Ref(Dict::Level, m.level, "level");
    io.U16(m.requested, "requested");
}
template <class IO> void Fields(IO& io, Conversation& m) {
    Fields(io, m.conversation);
    Fields(io, m.owner);
    Fields(io, m.target);
    io.Ref(Dict::Op, m.node, "node");
    io.Bool(m.activated, "activated");
}
template <class IO> void Fields(IO& io, Retouched& m) {
    Fields(io, m.trigger);
    io.I32(m.state, "state");
}
template <class IO> void Fields(IO& io, Made& m) {
    io.Ref(Dict::Key, m.key, "key");
    Fields(io, m.made);
    io.Str(m.hostName, kMaxText, "hostName");
}

template <class IO> void Fields(IO& io, LevelState& m) {
    io.Ref(Dict::Level, m.level, "level");
    io.U16(m.flags, "flags");
    io.Varint32(m.generation, "generation");
}
template <class IO> void Fields(IO& io, Levels& m) { io.Array(m.changed, kMaxList, "changed"); }
template <class IO> void Fields(IO& io, Trigger& m) {
    Fields(io, m.trigger);
    io.I32(m.state, "state");
    Fields(io, m.exact);
}
template <class IO> void Fields(IO& io, Skip& m) { io.Bool(m.on, "on"); }
template <class IO> void Fields(IO& io, UiClose& m) {
    io.Enum(m.kind, "kind");
    if (m.kind == UiCloseKind::GalaxyMap) return;
    io.U8(m.command, "command");
    io.I32(m.context, "context");
    if (m.kind == UiCloseKind::MessageStep) io.Ref(Dict::Op, m.op, "op");
}
template <class IO> void Fields(IO& io, PurgedLevel& m) { io.Ref(Dict::Level, m.level, "level"); }
template <class IO> void Fields(IO& io, Collect& m) {
    io.Bool(m.fullPurge, "fullPurge");
    io.U32(m.callerRva, "callerRva");
    io.U32(m.collections, "collections");
    io.Array(m.purged, kMaxList, "purged");
}
template <class IO> void Fields(IO& io, UnitRuns& m) {
    io.Enum(m.unit, "unit");
    io.U32(m.pass, "pass");
    if (m.unit == HeldUnit::Menu) io.U32(m.opener, "opener");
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
template <class IO> void Fields(IO& io, Matinee& m) {
    io.Ref(Dict::Op, m.op, "op");
    io.U32(m.positionBits, "positionBits");
    io.U8(m.flags, "flags");
    Fields(io, m.exact);
}
template <class IO> void Fields(IO& io, Transition& m) {
    io.U64(m.conversation, "conversation");
    io.Enum(m.kind, "kind");
    io.I32(m.arg, "arg");
    io.I32(m.entry, "entry");
    io.U32(m.result, "result");
    io.U32(m.inner, "inner");
    io.U32(m.state, "state");
}
template <class IO> void Fields(IO& io, Nested& m) {
    size_t n = m.sequences.size();
    io.Count(n, kMaxList, 1, "sequences");
    if constexpr (IO::kDecodes) m.sequences.assign(n, 0);
    for (OpRef& s : m.sequences) io.Ref(Dict::Op, s, "sequences");
}
template <class IO> void Fields(IO& io, Clock& m) {
    io.Flags(m.has, kClockTimeSeconds | kClockTimeDilation, "has");
    if (m.has & kClockTimeSeconds) io.U32(m.timeSecondsBits, "timeSeconds");
    if (m.has & kClockTimeDilation) io.U32(m.timeDilationBits, "timeDilation");
}

}
