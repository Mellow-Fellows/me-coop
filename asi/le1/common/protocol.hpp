// Copyright © 2026 Konstantin Köppe and Dominik König (Mellow Fellows) and contributors (see CONTRIBUTORS)
// SPDX-License-Identifier: LicenseRef-MellowFellows-Noncommercial-1.0
// See LICENSE.md.
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <string>
#include <utility>
#include <variant>
#include <vector>

#include "common/record.hpp"
#include "common/wire.hpp"

namespace mecoop::proto {

constexpr uint16_t kVersion = 264;
constexpr uint16_t kDefaultPort = 27960;

constexpr size_t kMaxString = 0xFFFF, kMaxList = 0xFFFF;
constexpr size_t kMaxLargeList = size_t{1} << 22;
constexpr size_t kMaxPausePanel = 30, kMaxMenuPanel = 32, kMaxCareerText = 1024, kMaxLevelName = 255, kMaxMoverPath = 255;
constexpr size_t kMaxSaveFile = size_t{16} << 20;

constexpr uint8_t kWorldGeneration = 0x7f, kWorldSyncPoint = 0x80;

enum class ActorKind : uint8_t {
    Player = 0,
    SquadMember = 1,
    LevelActor = 2,
};
MECOOP_WIRE_ENUM(ActorKind, Player, LevelActor)

enum class JoinStart : uint8_t {
    HostSave = 1,
    HostNextLoad = 2,
};
MECOOP_WIRE_ENUM(JoinStart, HostSave, HostNextLoad)

constexpr size_t kMaxEnvironmentText = 255;
struct Environment {
    std::string language;
    uint32_t mxcsr = 0;
    std::string proton;
};

struct Hello {
    uint64_t gameVersion = 0;
    uint8_t exeSha256[32] = {};
    JoinStart start = JoinStart::HostSave;
    Environment environment;
    uint8_t companionSlot = 1;
    std::string companionCharacter;
    std::string name;
    uint64_t player = 0;
};
constexpr size_t kMaxPlayerName = 64;

struct PlayerName {
    std::string name;
};

struct HostLoading {
    uint32_t pass = 0;
};

enum class Refusal : uint8_t {
    None = 0,
    GameVersion = 1,
    UnsupportedBuild = 2,
    ModRelease = 3,
    SessionFull = 4,
};
MECOOP_WIRE_ENUM(Refusal, None, SessionFull)

struct Welcome {
    bool accepted = false;
    uint32_t hostTimeMs = 0;
    Refusal refusal = Refusal::None;
    Environment environment;
    JoinStart start = JoinStart::HostSave;
    uint64_t gameVersion = 0;
    std::string name;
    uint8_t slot = 0;
};

struct Position {
    uint32_t gap = 0;
    uint8_t kismetWorld = 0;
};

struct ActorAnnounce {
    uint32_t id = 0;
    ActorKind kind = ActorKind::Player;
    uint8_t squadIndex = 0;
    std::string path;
    Position at{};
    bool keyed = false;
    uint64_t maker = 0;
    uint32_t madePass = 0, madeN = 0;
    bool placed = false;
};

enum class GoneReason : uint8_t {
    Removed = 0,
    Dead = 1,
    Hidden = 2,
};
MECOOP_WIRE_ENUM(GoneReason, Removed, Hidden)

struct ActorGone {
    uint32_t id = 0;
    GoneReason reason = GoneReason::Removed;
    std::string deadRef;
    Position at{};
};

struct ActorRevived {
    uint32_t id = 0;
    Position at{};
};

struct GameOption {
    uint8_t option = 0;
    int32_t value = 0;
};
struct GameOptions {
    std::vector<GameOption> options;
    Position at{};
};
constexpr size_t kMaxGameOptions = 16;
struct HostOptions {
    std::vector<GameOption> options;
};

struct ProgressionSquad {
    int32_t xp = 0, level = 0;
    int32_t credits = 0, grenades = 0;
    float medigel = 0, salvage = 0;
};
using record::kItemJunk;
using record::kItemNew;
using record::kItemNull;
using record::kMaxProgressionLiveMods;
using record::ProgressionLiveItem;
using record::ProgressionLiveMod;
struct ProgressionTalent {
    int32_t id = 0, rank = 0;
    uint8_t simple = 0;
    int32_t maxRank = 0, levelOffset = 0, levelsPerRank = 0, visualOrder = 0;
    std::vector<int32_t> prereqIds, prereqRanks;
};
constexpr size_t kMaxProgressionTalents = 64, kMaxProgressionPrereqs = 8;
struct ProgressionMember {
    std::string tag;
    int32_t level = 0;
    int32_t points = 0, poolPoints = 0;
    int32_t stamina = 0, focus = 0, precision = 0, coordination = 0;
    float healthPerLevel = 0;
    uint8_t shepard = 0;
    float charm = 0, intimidate = 0, haggle = 0;
    int32_t specialization = 0;
    uint8_t spectreRank = 0;
    std::vector<ProgressionTalent> talents;
    std::vector<ProgressionLiveItem> equipment, weapons;
    uint8_t helmet = 0;
};
constexpr size_t kProgressionGearSlots = 4;
struct ProgressionItemMod {
    int32_t id = 0, manufacturer = 0, plotConditional = 0;
    uint8_t sophistication = 0;
};
struct ProgressionItem {
    int32_t id = 0, manufacturer = 0, plotConditional = 0;
    uint8_t isNew = 0, junk = 0, sophistication = 0;
    std::vector<ProgressionItemMod> mods;
};
constexpr size_t kMaxProgressionItemMods = 8, kMaxProgressionRecordItems = 16, kMaxProgressionRecords = 16;
struct ProgressionRecord {
    std::string tag;
    std::vector<ProgressionTalent> talents;
    std::vector<ProgressionItem> equipment, weapons;
    int32_t points = 0, poolPoints = 0, autoLevelUpTemplate = 0, lastName = 0, className = 0;
    float healthPerLevel = 0, stability = 0, toxic = 0;
    int32_t stamina = 0, focus = 0, precision = 0, coordination = 0;
    float health = 0, shield = 0, healthMax = 0;
    int32_t level = 0;
    uint8_t helmetShown = 0, classBase = 0, gender = 0, race = 0, attributePrimary = 0, attributeSecondary = 0, quickSlot = 0;
};
struct ProgressionNotice {
    std::string title;
    int32_t type = 0, timeToLive = 0, icon = 0, context = 0;
    int32_t titleRef = 0;
    int32_t quantity = 0, quantityMin = 0, quantityMax = 0;
};
constexpr size_t kMaxProgressionNoticeTitle = 128;
constexpr size_t kMaxProgressionListItems = 512;
static_assert(record::kMaxLootItems == kMaxProgressionListItems, "the momentary loot's section keeps to the lists' maximum (record.hpp)");
constexpr uint8_t kProgressionSquad = 1, kProgressionMembers = 2, kProgressionRecords = 4, kProgressionBag = 8, kProgressionPending = 16;
constexpr size_t kMaxProgressionMembers = 8, kMaxProgressionTag = 64, kMaxProgressionNotices = 64;
struct Progression {
    uint8_t sections = 0;
    ProgressionSquad squad;
    std::vector<ProgressionMember> members;
    std::vector<ProgressionRecord> records;
    std::vector<std::string> squadTags;
    std::vector<ProgressionNotice> notices;
    std::vector<ProgressionLiveItem> bag;
    std::vector<ProgressionLiveItem> pending;
    Position at{};
};

struct CompanionReleased {
    uint32_t id = 0;
    uint8_t slot = 0;
    Position at{};
};

struct ControlOffer {
    uint32_t id = 0;
    uint8_t slot = 0;
    Position at{};
};

enum class PlaceableChange : uint8_t { Complete, Set };
MECOOP_WIRE_ENUM(PlaceableChange, Complete, Set)
struct PlaceableState {
    std::string path;
    PlaceableChange change = PlaceableChange::Complete;
    std::string from;
    std::string state;
    std::string transition;
    uint8_t flags = 0;
    Position at{};
};

struct GameOver {
    int32_t gameOverString = 0;
    Position at{};
};

struct ControlRequest {
    uint32_t id = 0;
};

struct ControlGrant {
    uint32_t id = 0;
    bool granted = false;
    bool picked = false;
};

struct ControlReturn {
    uint32_t id = 0;
};

enum class PausedUnit : uint8_t { None, Box, Screen, Menu, Wheels };
MECOOP_WIRE_ENUM(PausedUnit, None, Wheels)

enum class PartnerActivity : uint8_t { None, Looting, Hacking };
MECOOP_WIRE_ENUM(PartnerActivity, None, Hacking)

constexpr size_t kMaxRosterPlayers = 2;
enum class RosterLink : uint8_t {
    Joining = 0,
    InWorld = 1,
    Silent = 2,
};
MECOOP_WIRE_ENUM(RosterLink, Joining, Silent)
struct RosterPlayer {
    uint8_t slot = 0;
    std::string name;
    std::string companion;
    RosterLink link = RosterLink::Joining;
    PartnerActivity activity = PartnerActivity::None;
    uint8_t page = 0xFF;
    uint32_t join = 0;
};
enum class LeaveReason : uint8_t {
    Left = 0,
    LostConnection = 1,
    Crashed = 2,
};
MECOOP_WIRE_ENUM(LeaveReason, Left, Crashed)
struct RosterLeave {
    uint8_t slot = 0;
    LeaveReason reason = LeaveReason::Left;
};
struct Roster {
    std::vector<RosterPlayer> players;
    std::vector<RosterLeave> left;
};

struct PauseState {
    bool paused = false;
    uint8_t mode = 0;
    std::string panel;
    uint8_t kismetWorld = 0;
    uint32_t pass = 0;
    PausedUnit unit = PausedUnit::None;
    uint32_t opener = 0;
    bool wheel = false;
    PartnerActivity activity = PartnerActivity::None;
    uint8_t by = 0;
    uint32_t countdownMs = 0;
};

enum class MoveReason : uint8_t {
    Game = 0,
    CatchUp = 1,
    DoorsLocked = 2,
};
MECOOP_WIRE_ENUM(MoveReason, Game, DoorsLocked)

struct ForcedMove {
    uint32_t id = 0;
    uint16_t epoch = 0;
    float place[3] = {};
    uint32_t baseKey = 0;
    std::string moverPath;
    int32_t yaw = 0;
    MoveReason reason = MoveReason::Game;
    Position at{};
};

struct SpectateState {
    bool active = false;
    Position at{};
};

constexpr uint8_t kPhysicsInterpolating = 7, kPhysicsRigidBody = 10, kPhysicsSoftBody = 11;
constexpr uint8_t kPhysicsUnknown = 0xFF;
constexpr uint8_t kCollideWorld = 1, kCollideActors = 2, kBlockActors = 4, kIgnoreEncroachers = 8;

struct ActorDead {
    std::string path;
    Position at{};
};

struct PlotState {
    std::vector<uint32_t> bools, ints, floats;
    Position at{};
};

struct ConvStart {
    uint32_t run = 0;
    uint32_t ownerId = 0, targetId = 0;
    std::string conversation, owner, target;
    Position at{};
};

struct MapReady {
    uint32_t resync = 0;
    std::string map;
    uint8_t hostWorld = 0;
    bool hostWorldKnown = false;
};

struct SyncDone {
    uint32_t sequence = 0;
    std::string map;
    Position at{};
};
struct SyncAck {
    uint32_t sequence = 0;
};

constexpr uint8_t kCarWeaponPlace = 0x80;
constexpr uint8_t kNoWeaponPlace = 0xFF;
constexpr uint8_t kGrenadePlace = 4;
constexpr uint8_t kQuickItemPlace = 0x10;
static_assert((kGrenadePlace & kCarWeaponPlace) == 0 && kGrenadePlace > 3, "the grenade's place is neither a quick slot nor a car's");

struct Hit {
    uint32_t targetId = 0;
    float damage = 0;
    float hitLocation[3] = {};
    float momentum[3] = {};
    std::string target, damageType, bone;
    uint8_t place = kNoWeaponPlace;
};

constexpr uint32_t kShotNone = 0xFFFFFFFFu;
struct ShotAim {
    uint32_t target = kShotNone;
    float point[3] = {};
    float start[3] = {};
};
struct WeaponHeat {
    bool known = false;
    float heat = 0;
    bool overheated = false;
    bool hasFired = false;
};

struct FireState {
    uint32_t id = 0;
    uint8_t place = 0;
    bool firing = false;
    ShotAim shot;
    uint32_t burst = 0;
    WeaponHeat weapon;
};
struct ShotAimEntry {
    uint32_t id = 0;
    uint32_t burst = 0;
    ShotAim shot;
};
struct ShotAims {
    std::vector<ShotAimEntry> shots;
};

struct CarAim {
    uint32_t car = 0;
    int32_t pitch = 0, yaw = 0;
    ShotAim shot;
};
struct CarFire {
    uint32_t car = 0;
    bool fire = false, cannon = false;
};
struct CarDrive {
    uint32_t car = 0;
    uint32_t hostTimeMs = 0;
    float position[3] = {};
    float quaternion[4] = {};
    float linVel[3] = {}, angVel[3] = {};
    uint8_t flags = 0;
    float throttle = 0, steering = 0, rise = 0;
    bool jets = false, boost = false;
    float jumpFuel = 0, boostFuel = 0;
    bool ranOutJump = false, ranOutBoost = false;
};

struct PhysicsBody {
    uint32_t key = 0;
    float position[3] = {};
    float quaternion[4] = {};
    float linVel[3] = {}, angVel[3] = {};
    uint8_t flags = 0;
};
struct PhysicsFlight {
    uint32_t hostTimeMs = 0;
    std::vector<PhysicsBody> bodies;
};
struct PhysicsRest {
    uint32_t hostTimeMs = 0;
    std::vector<PhysicsBody> bodies;
    std::vector<uint32_t> still, gone;
};

enum class RefKind : uint8_t {
    None = 0,
    Actor = 1,
    WeaponOf = 2,
    WeaponDamageOf = 3,
    Path = 4,
    Level = 5,
    ItemOf = 6,
    ControllerOf = 7,
    ModOf = 8,
    MemberOf = 9,
    RetiredMadeDamage = 10,
};
MECOOP_WIRE_ENUM(RefKind, None, RetiredMadeDamage)
struct ObjectRef {
    RefKind kind = RefKind::None;
    uint32_t id = 0;
    std::string path;
    uint8_t place = 0;
};

struct Damage {
    ObjectRef target;
    uint32_t instigatorId = 0;
    float damage = 0;
    float health = 0, shield = 0;
    float force = 0;
    float hitLocation[3] = {};
    float momentum[3] = {};
    int32_t hitItem = 0;
    bool hitMesh = false;
    bool killed = false;
    ObjectRef causer, damageObject, physMaterial;
    std::string damageType, bone;
    Position at{};
};

constexpr uint8_t kUnknownItemPlace = 0xFE;
struct EquipEvents {
    uint32_t id = 0;
    uint8_t slot = 0;
    bool active = false;
    uint8_t oldPlace = kNoWeaponPlace;
    uint8_t newPlace = kNoWeaponPlace;
    uint8_t kismetWorld = 0;
    uint32_t pass = 0;
};
struct EquipAsk {
    uint32_t id = 0;
    uint8_t slot = 0;
    bool active = false;
    uint8_t oldPlace = kNoWeaponPlace;
    uint8_t newPlace = kNoWeaponPlace;
};

enum class AiOutputKind : uint8_t { Bark = 0, LookAt = 1 };
MECOOP_WIRE_ENUM(AiOutputKind, Bark, LookAt)
constexpr size_t kMaxAiOutputs = 64;
struct AiOutput {
    AiOutputKind kind = AiOutputKind::Bark;
    uint32_t pawn = 0;
    uint32_t target = 0;
    int32_t value = 0;
    std::string targetRef;
};
struct AiOutputs {
    std::vector<AiOutput> items;
};

constexpr uint32_t kCastKeyPlayerTwo = 0x80000000u;
constexpr uint32_t kCastKeySlotTwo = 0x40000000u;
constexpr uint32_t kCastKeyCounter = 0x3fffffffu;
constexpr uint32_t PlayerCastKey(uint32_t counter, int slot) {
    return (counter & kCastKeyCounter) | kCastKeyPlayerTwo | (slot == 2 ? kCastKeySlotTwo : 0u);
}
constexpr int CastKeySlot(uint32_t key) {
    return !(key & kCastKeyPlayerTwo) ? 0 : (key & kCastKeySlotTwo) ? 2 : 1;
}
static_assert(PlayerCastKey(5, 1) == (5u | kCastKeyPlayerTwo), "slot 1's keys are the one player's keys before v245");
static_assert(CastKeySlot(PlayerCastKey(5, 1)) == 1 && CastKeySlot(PlayerCastKey(5, 2)) == 2 && CastKeySlot(5) == 0, "a key's slot");
struct CastStart {
    uint32_t key = 0;
    ObjectRef caster;
    std::string power;
    ObjectRef target;
    float location[3] = {};
    uint8_t phase = 0;
    uint8_t kismetWorld = 0;
    uint32_t pass = 0;
};
struct CastRelease {
    uint32_t key = 0;
    ObjectRef target;
    float location[3] = {};
    float impact[3] = {};
    float impactNormal[3] = {};
    float cooldownRemaining = 0, cooldownTotal = 0;
    uint8_t kismetWorld = 0;
    uint32_t pass = 0;
};
enum class CastRefusal : uint8_t {
    None,
    CopyGone,
    CopyDead,
    CopyGivenBack,
    PowerMissing,
    StartRefused,
    HealCooling,
    HealNoMedigel,
    HealNobodyHurt,
    HealCantAct,
    Saving,
    GameOver,
};
MECOOP_WIRE_ENUM(CastRefusal, None, GameOver)
struct CastEnd {
    uint32_t key = 0;
    bool released = false;
    bool projectileFollows = false;
    uint32_t impacts = 0;
    uint8_t kismetWorld = 0;
    uint32_t pass = 0;
    CastRefusal refused = CastRefusal::None;
    float cooldownRemaining = 0, cooldownTotal = 0;
};
struct ProjectileEnd {
    uint32_t key = 0;
    float location[3] = {};
    float normal[3] = {};
    uint32_t impacts = 0;
    uint8_t kismetWorld = 0;
    uint32_t pass = 0;
};

struct CastHit {
    uint32_t key = 0;
    ObjectRef impacted;
    uint32_t previouslyImpacted = 0;
    bool hasPlace = false;
    float location[3] = {};
    float normal[3] = {};
    std::string bone;
    int32_t boneNumber = 0;
    bool projectile = false;
};

enum class EffectArgKind : uint8_t { None, Actor, DamageType, Float, Int, Bool, Byte, Name, Vector, StringRef };
MECOOP_WIRE_ENUM(EffectArgKind, None, StringRef)
struct EffectArg {
    EffectArgKind kind = EffectArgKind::None;
    ObjectRef actor;
    std::string text;
    int32_t number = 0;
    float v[3] = {};
};
enum class EffectOn : uint8_t { Script, Behavior, Power };
MECOOP_WIRE_ENUM(EffectOn, Script, Power)
enum class EffectReturn : uint8_t { None, False, True };
MECOOP_WIRE_ENUM(EffectReturn, None, True)
struct EffectCall {
    EffectOn on = EffectOn::Script;
    std::string function;
    ObjectRef target;
    std::vector<EffectArg> args;
    EffectReturn returned = EffectReturn::None;
    WeaponHeat casterWeapon;
};
constexpr size_t kMaxEffectCalls = 32, kMaxEffectArgs = 16;

struct CastImpact {
    uint32_t key = 0;
    ObjectRef impacted;
    uint32_t previouslyImpacted = 0;
    float location[3] = {};
    float normal[3] = {};
    std::string bone;
    int32_t boneNumber = 0;
    bool projectile = false;
    Position at{};
    bool result = true;
    bool pictured = true;
    std::vector<EffectCall> calls;
};

enum class GpValueKind : uint8_t { None, Int, Float, Byte, Bool, Name, StrRef, Str, Vector, Ref, Node };
MECOOP_WIRE_ENUM(GpValueKind, None, Node)
struct GpValue {
    GpValueKind kind = GpValueKind::None;
    int32_t number = 0;
    float v[3] = {};
    std::string text;
    ObjectRef ref;
};
struct GpField {
    std::string name;
    bool array = false;
    std::vector<GpValue> values;
};
struct GpNode {
    std::string cls;
    std::vector<GpField> fields;
};
constexpr size_t kMaxGpNodes = 24, kMaxGpFields = 64, kMaxGpValues = 64;
struct StatusPut {
    ObjectRef target;
    bool behavior = false;
    ObjectRef on;
    bool removed = false;
    uint32_t key = 0;
    std::string name;
    int32_t group = 0;
    float duration = 0;
    std::vector<GpNode> nodes;
    Position at{};
    bool stasis = false;
};

struct GrenadeStart {
    uint32_t key = 0;
    ObjectRef thrower;
    uint8_t kismetWorld = 0;
    uint32_t pass = 0;
};
struct GrenadeLaunch {
    uint32_t key = 0;
    bool launched = false;
    float point[3] = {};
    uint8_t kismetWorld = 0;
    uint32_t pass = 0;
};
struct GrenadeStick {
    uint32_t key = 0;
    float location[3] = {}, normal[3] = {};
    ObjectRef onto;
    uint8_t kismetWorld = 0;
    uint32_t pass = 0;
};
struct GrenadeExplode {
    uint32_t key = 0;
    float location[3] = {}, normal[3] = {};
    bool blast = false;
    uint8_t kismetWorld = 0;
    uint32_t pass = 0;
};
struct GrenadeEnd {
    uint32_t key = 0;
    bool launched = false;
    uint8_t kismetWorld = 0;
    uint32_t pass = 0;
};
enum class GrenadeResult : uint8_t {
    Started,
    NoGrenades,
    CopyGone,
    CopyDead,
    CopyGivenBack,
    StartRefused,
};
MECOOP_WIRE_ENUM(GrenadeResult, Started, StartRefused)
struct GrenadeAnswer {
    uint32_t key = 0;
    GrenadeResult result = GrenadeResult::Started;
};

enum class NativeSpawner : uint8_t { Beacon = 1, Barrier = 2 };
MECOOP_WIRE_ENUM(NativeSpawner, Beacon, Barrier)
struct ActorSpawned {
    uint32_t n = 0;
    NativeSpawner by = NativeSpawner::Beacon;
    std::string type;
    float location[3] = {};
    int32_t rotation[3] = {};
    ObjectRef owner;
    std::string level;
    Position at{};
};

struct ActorPath {
    uint64_t hash = 0;
    std::string path;
    Position at{};
};

struct UseRequest {
    uint32_t interaction = 0;
    std::string path;
};

enum class UseRefusal : uint8_t {
    None = 0,
    Busy = 1,
    NotFound = 2,
    NotUsable = 3,
    Scene = 4,
    PlayerOnly = 5,
    Menu = 6,
};
MECOOP_WIRE_ENUM(UseRefusal, None, Menu)

enum class CarAction : uint8_t { Enter = 0, Exit = 1, LeaveWorld = 2, Repair = 3, Guns = 4 };
MECOOP_WIRE_ENUM(CarAction, Enter, Guns)
struct CarUse {
    uint32_t car = 0;
    CarAction action = CarAction::Enter;
};
struct CarUseAnswer {
    uint32_t car = 0;
    CarAction action = CarAction::Enter;
    UseRefusal reason = UseRefusal::None;
};

struct UseResult {
    uint32_t interaction = 0;
    bool granted = false;
    UseRefusal reason = UseRefusal::None;
    bool skillGame = false;
    bool paused = false;
};

enum class UseOutcomeKind : uint8_t {
    Hacked = 0,
    Bypassed = 1,
    NoOmniGel = 2,
    Failed = 3,
    Canceled = 4,
};
MECOOP_WIRE_ENUM(UseOutcomeKind, Hacked, Canceled)
struct UseOutcome {
    uint32_t interaction = 0;
    UseOutcomeKind kind = UseOutcomeKind::Hacked;
    int32_t omniGel = 0;
    int32_t xp = 0;
};

enum class UiKind : uint8_t {
    SkillGame = 1,
};
MECOOP_WIRE_ENUM(UiKind, SkillGame, SkillGame)

enum class SaveReason : uint8_t {
    HostLoad = 0,
    Join = 1,
    Resync = 2,
    Retry = 3,
};
MECOOP_WIRE_ENUM(SaveReason, HostLoad, Retry)
struct SaveFile {
    uint32_t sequence = 0;
    std::string name;
    std::vector<uint8_t> file;
    bool ladder = false;
    SaveReason reason = SaveReason::HostLoad;
    uint32_t orderedBefore = 0;
};

enum class MenuKind : uint8_t {
    NewCareer = 1,
    CareerStart = 2,
};
MECOOP_WIRE_ENUM(MenuKind, NewCareer, CareerStart)
struct MenuStart {
    MenuKind kind = MenuKind::NewCareer;
};

struct MenuInput {
    std::string panel;
    uint8_t event[32] = {};
    bool mouse = false;
    float stage[2] = {};
    uint8_t from = 0;
    uint32_t frame = 0;
};

struct MenuPartnerInput {
    std::string panel;
    uint8_t event[32] = {};
    bool mouse = false;
    float stage[2] = {};
    uint32_t seen = 0;
};

struct PanelPointer {
    std::string panel;
    bool shown = false;
    float stageX = 0, stageY = 0;
};

enum class PointScreen : uint8_t { None, Wheel, GalaxyMap, PartySelect, Menu, Box, Minigame };
struct PlayerPointing;
struct Pointing {
    PointScreen screen = PointScreen::None;
    uint32_t run = 0;
    uint16_t arrowFrame = 1;
    uint8_t arrowIndicator = 1;
    uint8_t level = 0;
    bool crosshair = false;
    float crosshairX = 0, crosshairY = 0, crosshairZ = 0;
    uint32_t opening = 0;
    uint8_t highlight = 0xFF;
    bool examine = false;
    uint8_t companion = 0xFF;
    uint8_t companion2 = 0xFF;
    bool areaMap = false;
    bool reticle = false;
    float reticleX = 0, reticleY = 0;
    uint8_t hoverList = 0xFF;
    record::ScreenRow hoverRow;
    uint8_t layout = 0;
    uint32_t labelRef = 0;
    PanelPointer pointer;
    std::vector<PlayerPointing> players;
};
MECOOP_WIRE_ENUM(PointScreen, None, Minigame)

constexpr size_t kHackRefs = 6;
struct HackOpen {
    uint32_t id = 0;
    uint8_t type = 0;
    uint32_t refs[kHackRefs] = {};
    int32_t salvage = 0;
    uint8_t bits = 0;
    uint8_t slot = 0;
};
constexpr uint8_t kHackNoSalvage = 1, kHackFailed = 2;
constexpr size_t kMaxHackStatics = 16;
struct HackStart {
    uint32_t id = 0;
    uint8_t difficulty = 0;
    uint16_t places[4] = {};
    uint8_t reverse = 0;
    std::vector<uint8_t> statics;
};
struct HackState {
    uint32_t id = 0;
    float angle = 0, desired = 0, current = 0, timeLeft = 0;
    float phases[4] = {};
};
struct HackEnd {
    uint32_t id = 0;
    bool won = false;
};
struct HackClose {
    uint32_t id = 0;
};
struct HackHover {
    uint32_t id = 0;
    int8_t highlighted = -1;
    bool shown = false;
    float stageX = 0, stageY = 0;
    bool pad = false;
};

constexpr uint8_t kNoHover = 0xFF;
constexpr uint8_t kHoverInventory = 0, kHoverXMods = 1, kHoverShop = 2;
constexpr uint8_t kHoverLoot = 3;
constexpr uint8_t kHoverJournal = 4, kHoverCodex = 5;
constexpr uint8_t kHoverTalent = 6;
constexpr uint8_t kHoverMember = 7;
constexpr uint8_t kHoverWheel = 8;
constexpr uint8_t kHoverSpecialization = 9;
constexpr uint8_t kHoverBox = 10;
constexpr uint8_t kHoverSquad = 11;
constexpr uint8_t kHoverTab = 13;
constexpr uint8_t kHoverButton = 12;
struct ClientPointer {
    PanelPointer pointer;
    bool wheel = false;
    uint16_t arrowFrame = 1;
    uint8_t arrowIndicator = 1;
    bool map = false;
    uint8_t level = 0;
    bool crosshair = false;
    float crosshairX = 0, crosshairY = 0, crosshairZ = 0;
    bool areaMap = false;
    bool reticle = false;
    float reticleX = 0, reticleY = 0;
    uint8_t hoverList = 0xFF;
    record::ScreenRow hoverRow;
};
constexpr size_t kMaxPlayerPointing = 2;
struct PlayerPointing {
    uint8_t slot = 0;
    ClientPointer view;
};

constexpr size_t kMaxMenuSounds = 16, kMaxMenuSound = 64;
struct MenuSound {
    std::vector<std::string> names;
};

constexpr size_t kMaxScreenCalls = 8;
struct MapBasis {
    uint8_t level = 0;
    uint32_t commits = 0;
    bool hasCursor = false;
    float cursor[3] = {};
    int32_t index = -1;
    std::string selected;
    bool press = false;
};
struct ScreenCall {
    record::MenuCall call = record::MenuCall::CharacterRecord;
    uint8_t command = 0;
    std::vector<std::string> arguments;
    int32_t quest = -1;
    uint8_t tab = 0, sort = 0;
    uint32_t destination = 0;
    std::vector<record::ScreenRow> rows = {};
};
struct ScreenRequest {
    uint32_t sequence = 0;
    record::Screen screen = record::Screen::CharacterRecord;
    uint8_t kismetWorld = 0;
    uint32_t pass = 0, opener = 0;
    uint8_t member = 0xFF;
    std::string memberTag;
    uint32_t seen = 0;
    std::vector<ScreenCall> calls;
    MapBasis map;
    uint8_t reading = 0;
    uint32_t personal = 0;
};

enum class ScreenAnswerKind : uint8_t {
    Accepted,
    Closed,
    AnotherOpening,
    Stale,
    Busy,
    Answered,
    NotAllowed,
    CantOpen,
    OwnFirst,
    Full,
    Tutorial,
    Noop,
};
MECOOP_WIRE_ENUM(ScreenAnswerKind, Accepted, Noop)
struct ScreenAnswer {
    uint32_t sequence = 0;
    ScreenAnswerKind kind = ScreenAnswerKind::Accepted;
    std::string memberTag;
};

struct ConvPlace {
    uint32_t run = 0;
    uint8_t kismetWorld = 0;
    uint32_t gap = 0;
    uint32_t item = 0;
    bool operator==(ConvPlace const&) const = default;
};
struct AgreePress {
    uint8_t location = 0;
    int32_t reply = -1;
    int32_t exportId = 0;
    uint8_t command = 0;
};
enum class AgreeKind : uint8_t { View, Pick, Skip, OutOfStep, Box, BoxOutOfStep };
MECOOP_WIRE_ENUM(AgreeKind, View, BoxOutOfStep)
enum class AgreeBoxKind : uint8_t { PartyConfirm, MapConfirm, StoryBox, AreaMapReturn, Specialization, CareerStart };
MECOOP_WIRE_ENUM(AgreeBoxKind, PartyConfirm, CareerStart)
struct AgreeBox {
    AgreeBoxKind kind = AgreeBoxKind::PartyConfirm;
    uint8_t kismetWorld = 0;
    uint32_t gap = 0;
    uint32_t item = 0;
    bool operator==(AgreeBox const&) const = default;
};
struct AgreePlace {
    uint8_t kismetWorld = 0;
    uint32_t gap = 0;
    uint32_t items = 0;
    bool operator==(AgreePlace const&) const = default;
};
constexpr bool AtOrAfter(AgreePlace const& a, AgreePlace const& b) {
    return a.kismetWorld == b.kismetWorld && (a.gap != b.gap ? a.gap > b.gap : a.items >= b.items);
}
constexpr bool IsConversationAgree(AgreeKind k) {
    return k == AgreeKind::View || k == AgreeKind::Pick || k == AgreeKind::Skip || k == AgreeKind::OutOfStep;
}
constexpr size_t kMaxAgreeWhy = 255;
struct Agree {
    uint32_t sequence = 0;
    AgreeKind kind = AgreeKind::View;
    ConvPlace round;
    uint8_t page = 0;
    uint16_t pageCount = 0;
    bool wheel = false;
    ConvPlace line;
    AgreePress press;
    std::string why;
    AgreeBox box;
};
enum class AgreePlayers : uint8_t { Both, HostAlone, OutOfStep };
MECOOP_WIRE_ENUM(AgreePlayers, Both, OutOfStep)
enum class AgreeEvent : uint8_t { None, Committed, Refused, Cancelled };
MECOOP_WIRE_ENUM(AgreeEvent, None, Cancelled)
enum class AgreeBoxRule : uint8_t { Ready, ReadyCancel, Pick };
MECOOP_WIRE_ENUM(AgreeBoxRule, Ready, Pick)
enum class AgreeBoxPick : uint8_t { None, A, B };
MECOOP_WIRE_ENUM(AgreeBoxPick, None, B)
inline char const* AgreeBoxRuleName(AgreeBoxRule r) {
    switch (r) {
        case AgreeBoxRule::Ready: return "ready";
        case AgreeBoxRule::ReadyCancel: return "readycancel";
        case AgreeBoxRule::Pick: return "pick";
    }
    return "?";
}
struct AgreeMarks {
    uint8_t slot = 0;
    uint32_t acked = 0;
    bool pick = false;
    AgreePress press;
    bool skip = false;
    AgreeBoxPick boxPick = AgreeBoxPick::None;
    bool out = false;
    bool boxOut = false;
};
struct AgreeState {
    uint32_t sequence = 0;
    bool conversation = false;
    ConvPlace round;
    uint8_t page = 0;
    uint16_t pageCount = 0;
    bool wheel = false;
    bool closed = false;
    bool hostPick = false;
    AgreePress host;
    ConvPlace line;
    bool hostSkip = false;
    AgreePlayers players = AgreePlayers::Both;
    AgreeEvent event = AgreeEvent::None;
    bool box = false;
    AgreeBox boxKey;
    AgreeBoxRule boxRule = AgreeBoxRule::ReadyCancel;
    AgreeBoxPick boxHostPick = AgreeBoxPick::None;
    AgreePlayers boxPlayers = AgreePlayers::Both;
    AgreeEvent boxEvent = AgreeEvent::None;
    uint8_t boxBy = 0;
    AgreePlace place, opened;
    std::vector<AgreeMarks> others;
};

struct Heartbeat {
    uint64_t sentUs = 0;
    uint64_t echoUs = 0;
    uint64_t echoReceivedUs = 0;
    float gameTime = 0;
    uint8_t kismetWorld = 0;
    uint32_t pass = 0;
    uint16_t fpsTenths = 0;
    uint32_t datagramsIn = 0;
    uint32_t simulatedLost = 0;
    bool hostCouldPause = false;
    static constexpr uint16_t kNoLoss = 0xFFFF;
    uint64_t prevSentUs = 0;
    uint32_t prevDatagramsOut = 0;
    uint16_t linkPingMs = 0;
    uint16_t lossTenths = kNoLoss;
};

struct MenuCareer {
    uint8_t command = 0;
    bool male = false;
    uint8_t templ = 0;
    std::string text;
};

struct MenuTalents {
    std::string text;
};

struct MenuPointer {
    uint8_t slot = 0;
    std::string panel;
    float stage[2] = {};
};

struct SaveLoading {
    uint32_t sequence = 0;
};

enum class ResyncAsk : uint8_t {
    Asked,
    Ladder,
    GaveUp,
    NoWorld,
};
MECOOP_WIRE_ENUM(ResyncAsk, Asked, NoWorld)
struct ResyncRequest {
    ResyncAsk why = ResyncAsk::Asked;
};
struct ResyncGivenUp {
    uint32_t sequence = 0;
};

struct UiDecision {
    uint32_t interaction = 0;
    UiKind kind = UiKind::SkillGame;
    uint8_t args[3] = {};
};

enum StatePart : uint32_t {
    kPartPlot = 1,
    kPartSquad = 2,
    kPartDeaths = 4,
    kPartLevels = 8,
    kPartScripts = 16,
    kPartTimers = 32,
    kPartObjects = 64,
    kPartProgression = 128,
    kPartActors = 256,
    kPartInput = 512,
    kPartDiverged = 1024,
    kPartOptions = 2048,
    kPartCompanion = 4096,
    kPartMode = 8192,
    kPartPlacement = 16384,
    kPartUi = 32768,
    kPartStatuses = 65536,
    kPartAnim = 131072,
};
constexpr int kStateParts = 8;

struct ActorValue {
    uint32_t id = 0;
    uint32_t key = 0;
};

struct TimerValue {
    uint32_t id = 0;
    float value = 0;
};

struct ExistsLevel {
    uint32_t level = 0;
    uint32_t count = 0, sum = 0;
};
struct MoverPlace {
    uint32_t key = 0;
    float place[3] = {};
    int32_t rotation[3] = {};
    uint8_t atRest = 0;
};
struct MapCheck {
    bool up = false;
    bool box = false;
    uint32_t commits = 0;
    uint8_t level = 0;
    int32_t activeWorld = 0;
    std::string cluster, system, planet;
    uint32_t objects = 0, objectsSum = 0;
};
struct PartyCheck {
    bool up = false;
    bool box = false;
    uint8_t picks = 0xFF;
};
struct MenuCheck {
    uint32_t opener = 0;
    uint16_t panels = 0;
    uint8_t member = 0xFF, slot = 0xFF;
    uint8_t mode = 0;
    uint32_t loot = 0;
    uint32_t shop = 0;
    uint32_t specialization = 0;
    uint32_t selected = 0;
    uint32_t lootSelected = 0;
    uint32_t codexSelected = 0;
};
struct JournalCheck {
    bool world = false;
    uint8_t tab = 0;
    uint8_t sort = 0;
    int32_t lastMission = 0, lastAssignment = 0;
    uint32_t quests = 0;
    std::vector<int32_t> updated;
};
struct CodexCheck {
    bool world = false;
    uint8_t tab = 0;
    int32_t lastPrimary = 0, lastSecondary = 0;
    uint32_t sections = 0, pages = 0;
    std::vector<std::pair<int32_t, int32_t>> fresh;
};
struct DestinationNote {
    std::string path;
    uint32_t at[3] = {};
    uint8_t flags = 0;
    bool operator==(DestinationNote const&) const = default;
};
struct AreaMapCheck {
    bool world = false;
    uint32_t destination[3] = {};
    std::string map;
    std::vector<DestinationNote> notes;
};
struct StatusValue {
    std::string name;
    int32_t group = 0;
    float left = 0;
};
struct PawnStatuses {
    uint32_t id = 0;
    uint8_t stasis = 0;
    float stasisLeft = 0;
    std::vector<StatusValue> statuses;
};
constexpr uint8_t kStasisOn = 1, kStasisAllowDamage = 2;
constexpr size_t kMaxPawnStatuses = 64, kMaxStatusName = 255;

struct PawnAnim {
    uint32_t id = 0;
    uint8_t flags = 0;
    int8_t child = -1;
    uint8_t recover = 0;
};
constexpr uint8_t kAnimMatinee = 1, kAnimGestures = 2;

constexpr uint8_t kStoryModeVehicle = 1;
constexpr uint8_t kStoryModeConversation = 2;
constexpr uint8_t kStoryModeCinematic = 4;
constexpr uint8_t kStoryModeMovie = 8;
constexpr uint8_t kStoryModeGalaxy = 16;

struct CheckCompanion {
    uint8_t slot = 0;
    uint32_t id = 0;
    uint32_t snapshot = 0;
    uint8_t quickSlot = 0xFF, action = 0xFF;
    uint8_t cover = 0xFF, coverAction = 0xFF;
    float radius = 0, height = 0;
    uint32_t base = 0, baseSnapshot = 0;
    uint32_t personal = 0, personalList = 0;
};

struct StateCheck {
    uint32_t sequence = 0;
    uint32_t hash[kStateParts] = {};
    uint16_t deathCount = 0;
    std::vector<TimerValue> timers;
    std::vector<ActorValue> actors;
    std::vector<ExistsLevel> exists;
    std::vector<GameOption> options;
    std::vector<CheckCompanion> companions;
    uint8_t storyMode = 0;
    std::string hostDiverged;
    std::vector<MoverPlace> movers;
    uint8_t inputMove = 0, inputLook = 0;
    MapCheck map;
    PartyCheck party;
    MenuCheck menu;
    JournalCheck journal;
    CodexCheck codex;
    AreaMapCheck areaMap;
    std::vector<uint32_t> bodies;
    std::vector<PawnStatuses> statuses;
    float statusRate = 0;
    std::vector<PawnAnim> anims;
    Position at{};
};

struct ExistsAsk {
    uint32_t level = 0;
    uint32_t check = 0;
    std::vector<uint32_t> ids;
};
struct ExistsDetail {
    uint32_t level = 0;
    uint32_t check = 0;
    std::vector<uint32_t> ids;
};

struct ScriptItem {
    uint32_t id = 0;
    uint32_t value = 0;
};
struct ScriptDetail {
    std::vector<ScriptItem> items;
    uint32_t check = 0;
    Position at{};
};

enum class FixKind : uint8_t { Gate = 0, Enabled = 1, Fired = 2, Bool = 3, Int = 4, Name = 5, String = 6, Object = 7, ObjectList = 8, StrRef = 9, Switch = 10, Squad = 11 };
MECOOP_WIRE_ENUM(FixKind, Gate, Squad)
struct FixItem {
    uint32_t id = 0;
    FixKind kind = FixKind::Gate;
    int32_t a = 0, b = 0;
    uint32_t objectId = 0;
    bool objectPlayer = false;
    std::string text;
};
struct ScriptFix {
    std::vector<FixItem> items;
    uint32_t check = 0;
    Position at{};
};

struct PawnRef {
    uint32_t id = 0;
    std::string ref;
};
struct CorpseUnseen : PawnRef {};
struct ActorDestroyed : PawnRef {
    Position at{};
    bool held = false;
};

struct ScriptQuery {
    std::vector<uint32_t> ids;
    uint32_t check = 0;
};

enum class SyncStatus : uint8_t {
    Unknown = 0,
    InSync = 1,
    Checking = 2,
    OutOfSync = 3,
};
MECOOP_WIRE_ENUM(SyncStatus, Unknown, OutOfSync)

struct SyncVerdict {
    uint32_t sequence = 0;
    SyncStatus status = SyncStatus::Unknown;
    uint32_t mismatch = 0;
    bool wantPlot = false;
    bool wantScripts = false;
    uint16_t repairs = 0;
    uint8_t kismetWorld = 0;
    uint32_t gap = 0;
};

struct ActorState {
    uint32_t id = 0;
    float place[3] = {};
    uint32_t baseKey = 0;
    int32_t rotation[3] = {};
    float velocity[3] = {};
    uint8_t weaponSlot = 0;
    uint8_t actionState = 0;
    float health = 0;
    float shield = 0;
    int16_t aim[2] = {};
    uint8_t physics = 0;
    uint8_t cover = 0;
    uint8_t coverAction = 0xFF;
    float coverNormal[3] = {};
    float desiredSpeed = -1;
    bool sprint = false;
};
constexpr uint8_t kCoverIn = 0x01;
constexpr uint8_t kCoverTypeShift = 1;
constexpr uint8_t kCoverCrouched = 0x08;
constexpr uint8_t kCoverLean = 0x10;
constexpr uint8_t kCoverPlayer = 0x20;
constexpr uint8_t kCoverShrunk = 0x40;

constexpr size_t kDatagramMax = 1392;
constexpr size_t kSealOverhead = 24;
constexpr size_t kEnetMtu = kDatagramMax - kSealOverhead;
constexpr size_t kUnreliableBudget = kEnetMtu - 4 - 24;
static_assert(kUnreliableBudget == 1340, "the budget before the seal");
constexpr size_t kReliableCapacity = size_t{32} << 20;
constexpr size_t kActorStateWireSize = 78;
constexpr size_t kSnapshotOverhead = 33;
constexpr uint16_t kActorsPerSnapshotPacket = static_cast<uint16_t>((kUnreliableBudget - kSnapshotOverhead) / kActorStateWireSize);
static_assert(kActorsPerSnapshotPacket == 16, "the budget's snapshot packet (v264: 16 of 78 bytes)");
static_assert(kActorsPerSnapshotPacket <= 127, "the count is one varint byte");
constexpr size_t kShotAimEntryWireMax = 5 + 5 + 28;
constexpr uint32_t kMaxShotAims = static_cast<uint32_t>((kUnreliableBudget - 6) / kShotAimEntryWireMax);
static_assert(kMaxShotAims == 35 && kMaxShotAims <= 127, "the budget's ShotAims (v247: 35 of up to 38 bytes, a one-byte count)");

struct SnapshotBody {
    uint32_t sequence = 0;
    uint32_t hostTimeMs = 0;
    float gameTime = 0;
    uint8_t kismetWorld = 0;
    uint32_t pass = 0;
    uint16_t epoch = 0;
    float healRemaining = -1;
    float healTotal = -1;
    std::vector<ActorState> actors;
};
struct Snapshot : SnapshotBody {};
struct ClientSnapshot : SnapshotBody {};

template <class IO> void Fields(IO& io, ActorState& m) {
    io.U32(m.id, "id");
    for (float& f : m.place) io.F32(f, "place");
    io.U32(m.baseKey, "baseKey");
    for (int32_t& r : m.rotation) io.I32(r, "rotation");
    for (float& f : m.velocity) io.F32(f, "velocity");
    io.U8(m.weaponSlot, "weaponSlot");
    io.U8(m.actionState, "actionState");
    io.F32(m.health, "health");
    io.F32(m.shield, "shield");
    for (int16_t& a : m.aim) io.I16(a, "aim");
    io.U8(m.physics, "physics");
    io.U8(m.cover, "cover");
    io.U8(m.coverAction, "coverAction");
    for (float& f : m.coverNormal) io.F32(f, "coverNormal");
    io.F32(m.desiredSpeed, "desiredSpeed");
    io.Bool(m.sprint, "sprint");
}
template <class IO> void Fields(IO& io, SnapshotBody& m) {
    io.U32(m.sequence, "sequence");
    io.U32(m.hostTimeMs, "hostTimeMs");
    io.F32(m.gameTime, "gameTime");
    io.U8(m.kismetWorld, "kismetWorld");
    io.U32(m.pass, "pass");
    io.U16(m.epoch, "epoch");
    io.F32(m.healRemaining, "healRemaining");
    io.F32(m.healTotal, "healTotal");
    io.Array(m.actors, kActorsPerSnapshotPacket, "actors");
}
template <class IO> void Fields(IO& io, Environment& m) {
    io.Str(m.language, kMaxEnvironmentText, "language");
    io.U32(m.mxcsr, "mxcsr");
    io.Str(m.proton, kMaxEnvironmentText, "proton");
}
template <class IO> void Fields(IO& io, Hello& m) {
    io.U64(m.gameVersion, "gameVersion");
    io.Bytes(m.exeSha256, "exeSha256");
    io.Enum(m.start, "start");
    Fields(io, m.environment);
    io.U8(m.companionSlot, "companionSlot");
    io.Str(m.companionCharacter, kMaxEnvironmentText, "companionCharacter");
    io.Str(m.name, kMaxPlayerName, "name");
    io.U64(m.player, "player");
}
template <class IO> void Fields(IO& io, Welcome& m) {
    io.Bool(m.accepted, "accepted");
    io.U32(m.hostTimeMs, "hostTimeMs");
    io.Enum(m.refusal, "refusal");
    Fields(io, m.environment);
    io.Enum(m.start, "start");
    io.U64(m.gameVersion, "gameVersion");
    io.Str(m.name, kMaxPlayerName, "name");
    io.U8(m.slot, "slot");
}
template <class IO> void Fields(IO& io, RosterPlayer& m) {
    io.U8(m.slot, "slot");
    io.Str(m.name, kMaxPlayerName, "name");
    io.Str(m.companion, kMaxEnvironmentText, "companion");
    io.Enum(m.link, "link");
    io.Enum(m.activity, "activity");
    io.U8(m.page, "page");
    io.Varint32(m.join, "join");
}
template <class IO> void Fields(IO& io, RosterLeave& m) {
    io.U8(m.slot, "slot");
    io.Enum(m.reason, "reason");
}
template <class IO> void Fields(IO& io, Roster& m) {
    io.Array(m.players, kMaxRosterPlayers, "players");
    io.Array(m.left, kMaxRosterPlayers, "left");
}
template <class IO> void Fields(IO& io, PlayerName& m) {
    io.Str(m.name, kMaxPlayerName, "name");
}
template <class IO> void Fields(IO& io, HostLoading& m) {
    io.U32(m.pass, "pass");
}
template <class IO> void Fields(IO& io, Position& m) {
    io.U32(m.gap, "gap");
    io.U8(m.kismetWorld, "kismetWorld");
}
template <class IO> void Fields(IO& io, ActorAnnounce& m) {
    Fields(io, m.at);
    io.U32(m.id, "id");
    io.Enum(m.kind, "kind");
    io.U8(m.squadIndex, "squadIndex");
    io.Str(m.path, kMaxString, "path");
    io.Bool(m.placed, "placed");
    io.Bool(m.keyed, "keyed");
    if (m.keyed) {
        io.U64(m.maker, "maker");
        io.U32(m.madePass, "madePass");
        io.Varint32(m.madeN, "madeN");
    }
}
template <class IO> void Fields(IO& io, ActorGone& m) {
    Fields(io, m.at);
    io.U32(m.id, "id");
    io.Enum(m.reason, "reason");
    io.Str(m.deadRef, kMaxString, "deadRef");
}
template <class IO> void Fields(IO& io, ActorRevived& m) {
    Fields(io, m.at);
    io.U32(m.id, "id");
}
template <class IO> void Fields(IO& io, GameOption& m) {
    io.U8(m.option, "option");
    io.I32(m.value, "value");
}
template <class IO> void Fields(IO& io, HostOptions& m) {
    io.Array(m.options, kMaxGameOptions, "options");
}
template <class IO> void Fields(IO& io, GameOptions& m) {
    Fields(io, m.at);
    io.Array(m.options, kMaxGameOptions, "options");
}
template <class IO> void Fields(IO& io, ProgressionSquad& m) {
    io.I32(m.xp, "xp");
    io.I32(m.level, "level");
    io.I32(m.credits, "credits");
    io.I32(m.grenades, "grenades");
    io.F32(m.medigel, "medigel");
    io.F32(m.salvage, "salvage");
}
template <class IO> void Fields(IO& io, ProgressionTalent& m) {
    io.I32(m.id, "id");
    io.I32(m.rank, "rank");
    io.U8(m.simple, "simple");
    io.I32(m.maxRank, "maxRank");
    io.I32(m.levelOffset, "levelOffset");
    io.I32(m.levelsPerRank, "levelsPerRank");
    io.I32(m.visualOrder, "visualOrder");
    io.Array(m.prereqIds, kMaxProgressionPrereqs, "prereqIds");
    io.Array(m.prereqRanks, kMaxProgressionPrereqs, "prereqRanks");
}
template <class IO> void Fields(IO& io, ProgressionMember& m) {
    io.Str(m.tag, kMaxProgressionTag, "tag");
    io.I32(m.level, "level");
    io.I32(m.points, "points");
    io.I32(m.poolPoints, "poolPoints");
    io.I32(m.stamina, "stamina");
    io.I32(m.focus, "focus");
    io.I32(m.precision, "precision");
    io.I32(m.coordination, "coordination");
    io.F32(m.healthPerLevel, "healthPerLevel");
    io.U8(m.shepard, "shepard");
    io.F32(m.charm, "charm");
    io.F32(m.intimidate, "intimidate");
    io.F32(m.haggle, "haggle");
    io.I32(m.specialization, "specialization");
    io.U8(m.spectreRank, "spectreRank");
    io.Array(m.talents, kMaxProgressionTalents, "talents");
    io.Array(m.equipment, kProgressionGearSlots, "equipment");
    io.Array(m.weapons, kProgressionGearSlots, "weapons");
    io.U8(m.helmet, "helmet");
}
template <class IO> void Fields(IO& io, ProgressionItemMod& m) {
    io.I32(m.id, "id");
    io.I32(m.manufacturer, "manufacturer");
    io.I32(m.plotConditional, "plotConditional");
    io.U8(m.sophistication, "sophistication");
}
template <class IO> void Fields(IO& io, ProgressionItem& m) {
    io.I32(m.id, "id");
    io.I32(m.manufacturer, "manufacturer");
    io.I32(m.plotConditional, "plotConditional");
    io.U8(m.isNew, "isNew");
    io.U8(m.junk, "junk");
    io.U8(m.sophistication, "sophistication");
    io.Array(m.mods, kMaxProgressionItemMods, "mods");
}
template <class IO> void Fields(IO& io, ProgressionRecord& m) {
    io.Str(m.tag, kMaxProgressionTag, "tag");
    io.Array(m.talents, kMaxProgressionTalents, "talents");
    io.Array(m.equipment, kMaxProgressionRecordItems, "equipment");
    io.Array(m.weapons, kMaxProgressionRecordItems, "weapons");
    io.I32(m.points, "points");
    io.I32(m.poolPoints, "poolPoints");
    io.I32(m.autoLevelUpTemplate, "autoLevelUpTemplate");
    io.I32(m.lastName, "lastName");
    io.I32(m.className, "className");
    io.F32(m.healthPerLevel, "healthPerLevel");
    io.F32(m.stability, "stability");
    io.F32(m.toxic, "toxic");
    io.I32(m.stamina, "stamina");
    io.I32(m.focus, "focus");
    io.I32(m.precision, "precision");
    io.I32(m.coordination, "coordination");
    io.F32(m.health, "health");
    io.F32(m.shield, "shield");
    io.F32(m.healthMax, "healthMax");
    io.I32(m.level, "level");
    io.U8(m.helmetShown, "helmetShown");
    io.U8(m.classBase, "classBase");
    io.U8(m.gender, "gender");
    io.U8(m.race, "race");
    io.U8(m.attributePrimary, "attributePrimary");
    io.U8(m.attributeSecondary, "attributeSecondary");
    io.U8(m.quickSlot, "quickSlot");
}
template <class IO> void Fields(IO& io, ProgressionNotice& m) {
    io.Str(m.title, kMaxProgressionNoticeTitle, "title");
    io.I32(m.type, "type");
    io.I32(m.timeToLive, "timeToLive");
    io.I32(m.icon, "icon");
    io.I32(m.context, "context");
    io.I32(m.titleRef, "titleRef");
    io.I32(m.quantity, "quantity");
    io.I32(m.quantityMin, "quantityMin");
    io.I32(m.quantityMax, "quantityMax");
}
template <class IO> void Fields(IO& io, Progression& m) {
    Fields(io, m.at);
    io.U8(m.sections, "sections");
    Fields(io, m.squad);
    io.Array(m.members, kMaxProgressionMembers, "members");
    io.Array(m.records, kMaxProgressionRecords, "records");
    size_t tags = m.squadTags.size();
    io.Count(tags, kMaxProgressionMembers, 1, "squadTags");
    if constexpr (IO::kDecodes) m.squadTags.assign(tags, {});
    for (std::string& t : m.squadTags) io.Str(t, kMaxProgressionTag, "squadTags");
    io.Array(m.notices, kMaxProgressionNotices, "notices");
    io.Array(m.bag, kMaxProgressionListItems, "bag");
    io.Array(m.pending, kMaxProgressionListItems, "pending");
}
template <class IO> void Fields(IO& io, CompanionReleased& m) {
    Fields(io, m.at);
    io.U32(m.id, "id");
    io.U8(m.slot, "slot");
}
template <class IO> void Fields(IO& io, ControlOffer& m) {
    Fields(io, m.at);
    io.U32(m.id, "id");
    io.U8(m.slot, "slot");
}
template <class IO> void Fields(IO& io, PlaceableState& m) {
    Fields(io, m.at);
    io.Str(m.path, kMaxString, "path");
    io.Enum(m.change, "change");
    io.Str(m.from, kMaxString, "from");
    io.Str(m.state, kMaxString, "state");
    io.Str(m.transition, kMaxString, "transition");
    io.U8(m.flags, "flags");
}
template <class IO> void Fields(IO& io, GameOver& m) {
    Fields(io, m.at);
    io.I32(m.gameOverString, "gameOverString");
}
template <class IO> void Fields(IO& io, ControlRequest& m) { io.U32(m.id, "id"); }
template <class IO> void Fields(IO& io, ControlReturn& m) { io.U32(m.id, "id"); }
template <class IO> void Fields(IO& io, ControlGrant& m) {
    io.U32(m.id, "id");
    io.Bool(m.granted, "granted");
    io.Bool(m.picked, "picked");
}
template <class IO> void Fields(IO& io, PauseState& m) {
    io.Bool(m.paused, "paused");
    io.U8(m.mode, "mode");
    io.Str(m.panel, kMaxPausePanel, "panel");
    io.U8(m.kismetWorld, "kismetWorld");
    io.U32(m.pass, "pass");
    io.Enum(m.unit, "unit");
    if (m.unit == PausedUnit::Menu) io.Varint32(m.opener, "opener");
    io.Bool(m.wheel, "wheel");
    io.Enum(m.activity, "activity");
    io.U8(m.by, "by");
    io.Varint32(m.countdownMs, "countdownMs");
}
template <class IO> void Fields(IO& io, ForcedMove& m) {
    Fields(io, m.at);
    io.U32(m.id, "id");
    io.U16(m.epoch, "epoch");
    for (float& f : m.place) io.F32(f, "place");
    io.U32(m.baseKey, "baseKey");
    io.Str(m.moverPath, kMaxMoverPath, "moverPath");
    io.I32(m.yaw, "yaw");
    io.Enum(m.reason, "reason");
}
template <class IO> void Fields(IO& io, SpectateState& m) {
    Fields(io, m.at);
    io.Bool(m.active, "active");
}
template <class IO> void Fields(IO& io, ActorDead& m) {
    Fields(io, m.at);
    io.Str(m.path, kMaxString, "path");
}
template <class IO> void Fields(IO& io, PlotState& m) {
    Fields(io, m.at);
    io.Array(m.bools, kMaxLargeList, "bools");
    io.Array(m.ints, kMaxLargeList, "ints");
    io.Array(m.floats, kMaxLargeList, "floats");
}
template <class IO> void Fields(IO& io, ConvStart& m) {
    Fields(io, m.at);
    io.U32(m.run, "run");
    io.U32(m.ownerId, "ownerId");
    io.U32(m.targetId, "targetId");
    io.Str(m.conversation, kMaxString, "conversation");
    io.Str(m.owner, kMaxString, "owner");
    io.Str(m.target, kMaxString, "target");
}
template <class IO> void Fields(IO& io, MapReady& m) {
    io.U32(m.resync, "resync");
    io.Str(m.map, kMaxString, "map");
    io.Bool(m.hostWorldKnown, "hostWorldKnown");
    io.U8(m.hostWorld, "hostWorld");
}
template <class IO> void Fields(IO& io, SyncDone& m) {
    Fields(io, m.at);
    io.U32(m.sequence, "sequence");
    io.Str(m.map, kMaxString, "map");
}
template <class IO> void Fields(IO& io, SyncAck& m) { io.U32(m.sequence, "sequence"); }
template <class IO> void Fields(IO& io, Hit& m) {
    io.U32(m.targetId, "targetId");
    io.F32(m.damage, "damage");
    for (float& f : m.hitLocation) io.F32(f, "hitLocation");
    for (float& f : m.momentum) io.F32(f, "momentum");
    io.Str(m.target, kMaxString, "target");
    io.Str(m.damageType, kMaxString, "damageType");
    io.Str(m.bone, kMaxString, "bone");
    io.U8(m.place, "place");
}
template <class IO> void Fields(IO& io, ShotAim& m) {
    io.U32(m.target, "target");
    for (float& f : m.point) io.F32(f, "point");
    for (float& f : m.start) io.F32(f, "start");
}
template <class IO> void Fields(IO& io, WeaponHeat& m) {
    io.Bool(m.known, "known");
    io.F32(m.heat, "heat");
    io.Bool(m.overheated, "overheated");
    io.Bool(m.hasFired, "hasFired");
}
template <class IO> void Fields(IO& io, FireState& m) {
    io.U32(m.id, "id");
    io.U8(m.place, "place");
    io.Bool(m.firing, "firing");
    if (m.firing) Fields(io, m.shot), io.Varint32(m.burst, "burst");
    Fields(io, m.weapon);
}
template <class IO> void Fields(IO& io, ShotAimEntry& m) {
    io.Varint32(m.id, "id");
    io.Varint32(m.burst, "burst");
    Fields(io, m.shot);
}
template <class IO> void Fields(IO& io, ShotAims& m) {
    io.Array(m.shots, kMaxShotAims, "shots");
}
template <class IO> void Fields(IO& io, CarAim& m) {
    io.Varint32(m.car, "car");
    io.I32(m.pitch, "pitch");
    io.I32(m.yaw, "yaw");
    Fields(io, m.shot);
}
template <class IO> void Fields(IO& io, CarFire& m) {
    io.Varint32(m.car, "car");
    io.Bool(m.fire, "fire");
    io.Bool(m.cannon, "cannon");
}
template <class IO> void Fields(IO& io, CarDrive& m) {
    io.Varint32(m.car, "car");
    io.U32(m.hostTimeMs, "hostTimeMs");
    for (float& f : m.position) io.F32(f, "position");
    for (float& f : m.quaternion) io.F32(f, "quaternion");
    for (float& f : m.linVel) io.F32(f, "linVel");
    for (float& f : m.angVel) io.F32(f, "angVel");
    io.U8(m.flags, "flags");
    io.F32(m.throttle, "throttle");
    io.F32(m.steering, "steering");
    io.F32(m.rise, "rise");
    io.Bool(m.jets, "jets");
    io.Bool(m.boost, "boost");
    io.F32(m.jumpFuel, "jumpFuel");
    io.F32(m.boostFuel, "boostFuel");
    io.Bool(m.ranOutJump, "ranOutJump");
    io.Bool(m.ranOutBoost, "ranOutBoost");
}
constexpr size_t kPhysicsBodyWireSize = 57;
constexpr size_t kFlightOverhead = 16;
constexpr uint16_t kBodiesPerFlightPacket = static_cast<uint16_t>((kUnreliableBudget - kFlightOverhead) / kPhysicsBodyWireSize);
static_assert(kBodiesPerFlightPacket == 23, "the budget's flight packet");
constexpr uint16_t kObjectsPerRest = 512;
template <class IO> void Fields(IO& io, PhysicsBody& m) {
    io.U32(m.key, "key");
    for (float& f : m.position) io.F32(f, "position");
    for (float& f : m.quaternion) io.F32(f, "quaternion");
    for (float& f : m.linVel) io.F32(f, "linVel");
    for (float& f : m.angVel) io.F32(f, "angVel");
    io.U8(m.flags, "flags");
}
template <class IO> void Fields(IO& io, PhysicsFlight& m) {
    io.U32(m.hostTimeMs, "hostTimeMs");
    io.Array(m.bodies, kBodiesPerFlightPacket, "bodies");
}
template <class IO> void Fields(IO& io, PhysicsRest& m) {
    io.U32(m.hostTimeMs, "hostTimeMs");
    io.Array(m.bodies, kObjectsPerRest, "bodies");
    io.Array(m.still, kObjectsPerRest, "still");
    io.Array(m.gone, kObjectsPerRest, "gone");
}
template <class IO> void Fields(IO& io, CarUse& m) {
    io.U32(m.car, "car");
    io.Enum(m.action, "action");
}
template <class IO> void Fields(IO& io, CarUseAnswer& m) {
    io.U32(m.car, "car");
    io.Enum(m.action, "action");
    io.Enum(m.reason, "reason");
}
template <class IO> void Fields(IO& io, ObjectRef& m) {
    io.Enum(m.kind, "kind");
    io.U32(m.id, "id");
    io.Str(m.path, kMaxString, "path");
    io.U8(m.place, "place");
}
template <class IO> void Fields(IO& io, Damage& m) {
    Fields(io, m.at);
    Fields(io, m.target);
    io.U32(m.instigatorId, "instigatorId");
    io.F32(m.damage, "damage");
    io.F32(m.health, "health");
    io.F32(m.shield, "shield");
    io.F32(m.force, "force");
    for (float& f : m.hitLocation) io.F32(f, "hitLocation");
    for (float& f : m.momentum) io.F32(f, "momentum");
    io.I32(m.hitItem, "hitItem");
    io.Bool(m.hitMesh, "hitMesh");
    io.Bool(m.killed, "killed");
    Fields(io, m.causer);
    Fields(io, m.damageObject);
    Fields(io, m.physMaterial);
    io.Str(m.damageType, kMaxString, "damageType");
    io.Str(m.bone, kMaxString, "bone");
}
template <class IO> void Fields(IO& io, EquipEvents& m) {
    io.U32(m.id, "id");
    io.U8(m.slot, "slot");
    io.Bool(m.active, "active");
    io.U8(m.oldPlace, "oldPlace");
    io.U8(m.newPlace, "newPlace");
    io.U8(m.kismetWorld, "kismetWorld");
    io.U32(m.pass, "pass");
}
template <class IO> void Fields(IO& io, AiOutput& m) {
    io.Enum(m.kind, "kind");
    io.U32(m.pawn, "pawn");
    io.U32(m.target, "target");
    io.I32(m.value, "value");
    io.Str(m.targetRef, kMaxString, "targetRef");
}
template <class IO> void Fields(IO& io, AiOutputs& m) {
    io.Array(m.items, kMaxAiOutputs, "items");
}
template <class IO> void Fields(IO& io, EquipAsk& m) {
    io.U32(m.id, "id");
    io.U8(m.slot, "slot");
    io.Bool(m.active, "active");
    io.U8(m.oldPlace, "oldPlace");
    io.U8(m.newPlace, "newPlace");
}
template <class IO> void Fields(IO& io, CastStart& m) {
    io.U32(m.key, "key");
    Fields(io, m.caster);
    io.Str(m.power, kMaxString, "power");
    Fields(io, m.target);
    for (float& f : m.location) io.F32(f, "location");
    io.U8(m.phase, "phase");
    io.U8(m.kismetWorld, "kismetWorld");
    io.U32(m.pass, "pass");
}
template <class IO> void Fields(IO& io, CastRelease& m) {
    io.U32(m.key, "key");
    Fields(io, m.target);
    for (float& f : m.location) io.F32(f, "location");
    for (float& f : m.impact) io.F32(f, "impact");
    for (float& f : m.impactNormal) io.F32(f, "impactNormal");
    io.F32(m.cooldownRemaining, "cooldownRemaining");
    io.F32(m.cooldownTotal, "cooldownTotal");
    io.U8(m.kismetWorld, "kismetWorld");
    io.U32(m.pass, "pass");
}
template <class IO> void Fields(IO& io, CastEnd& m) {
    io.U32(m.key, "key");
    io.Bool(m.released, "released");
    io.Bool(m.projectileFollows, "projectileFollows");
    io.U32(m.impacts, "impacts");
    io.U8(m.kismetWorld, "kismetWorld");
    io.U32(m.pass, "pass");
    io.Enum(m.refused, "refused");
    io.F32(m.cooldownRemaining, "cooldownRemaining");
    io.F32(m.cooldownTotal, "cooldownTotal");
}
template <class IO> void Fields(IO& io, CastHit& m) {
    io.U32(m.key, "key");
    Fields(io, m.impacted);
    io.U32(m.previouslyImpacted, "previouslyImpacted");
    io.Bool(m.hasPlace, "hasPlace");
    for (float& f : m.location) io.F32(f, "location");
    for (float& f : m.normal) io.F32(f, "normal");
    io.Str(m.bone, kMaxString, "bone");
    io.I32(m.boneNumber, "boneNumber");
    io.Bool(m.projectile, "projectile");
}
template <class IO> void Fields(IO& io, ProjectileEnd& m) {
    io.U32(m.key, "key");
    for (float& f : m.location) io.F32(f, "location");
    for (float& f : m.normal) io.F32(f, "normal");
    io.U32(m.impacts, "impacts");
    io.U8(m.kismetWorld, "kismetWorld");
    io.U32(m.pass, "pass");
}
template <class IO> void Fields(IO& io, CastImpact& m) {
    Fields(io, m.at);
    io.U32(m.key, "key");
    Fields(io, m.impacted);
    io.U32(m.previouslyImpacted, "previouslyImpacted");
    for (float& f : m.location) io.F32(f, "location");
    for (float& f : m.normal) io.F32(f, "normal");
    io.Str(m.bone, kMaxString, "bone");
    io.I32(m.boneNumber, "boneNumber");
    io.Bool(m.projectile, "projectile");
    io.Bool(m.result, "result");
    io.Bool(m.pictured, "pictured");
    io.Array(m.calls, kMaxEffectCalls, "calls");
}
template <class IO> void Fields(IO& io, EffectArg& m) {
    io.Enum(m.kind, "kind");
    Fields(io, m.actor);
    io.Str(m.text, kMaxString, "text");
    io.I32(m.number, "number");
    for (float& f : m.v) io.F32(f, "v");
}
template <class IO> void Fields(IO& io, EffectCall& m) {
    io.Enum(m.on, "on");
    io.Str(m.function, kMaxString, "function");
    Fields(io, m.target);
    io.Array(m.args, kMaxEffectArgs, "args");
    io.Enum(m.returned, "returned");
    Fields(io, m.casterWeapon);
}
template <class IO> void Fields(IO& io, GpValue& m) {
    io.Enum(m.kind, "kind");
    io.I32(m.number, "number");
    for (float& f : m.v) io.F32(f, "v");
    io.Str(m.text, kMaxString, "text");
    Fields(io, m.ref);
}
template <class IO> void Fields(IO& io, GpField& m) {
    io.Str(m.name, kMaxString, "name");
    io.Bool(m.array, "array");
    io.Array(m.values, kMaxGpValues, "values");
}
template <class IO> void Fields(IO& io, GpNode& m) {
    io.Str(m.cls, kMaxString, "cls");
    io.Array(m.fields, kMaxGpFields, "fields");
}
template <class IO> void Fields(IO& io, StatusPut& m) {
    Fields(io, m.at);
    Fields(io, m.target);
    io.Bool(m.behavior, "behavior");
    Fields(io, m.on);
    io.Bool(m.removed, "removed");
    io.U32(m.key, "key");
    io.Str(m.name, kMaxString, "name");
    io.I32(m.group, "group");
    io.F32(m.duration, "duration");
    io.Array(m.nodes, kMaxGpNodes, "nodes");
    io.Bool(m.stasis, "stasis");
}
template <class IO> void Fields(IO& io, GrenadeStart& m) {
    io.U32(m.key, "key");
    Fields(io, m.thrower);
    io.U8(m.kismetWorld, "kismetWorld");
    io.U32(m.pass, "pass");
}
template <class IO> void Fields(IO& io, GrenadeLaunch& m) {
    io.U32(m.key, "key");
    io.Bool(m.launched, "launched");
    for (float& f : m.point) io.F32(f, "point");
    io.U8(m.kismetWorld, "kismetWorld");
    io.U32(m.pass, "pass");
}
template <class IO> void Fields(IO& io, GrenadeStick& m) {
    io.U32(m.key, "key");
    for (float& f : m.location) io.F32(f, "location");
    for (float& f : m.normal) io.F32(f, "normal");
    Fields(io, m.onto);
    io.U8(m.kismetWorld, "kismetWorld");
    io.U32(m.pass, "pass");
}
template <class IO> void Fields(IO& io, GrenadeExplode& m) {
    io.U32(m.key, "key");
    for (float& f : m.location) io.F32(f, "location");
    for (float& f : m.normal) io.F32(f, "normal");
    io.Bool(m.blast, "blast");
    io.U8(m.kismetWorld, "kismetWorld");
    io.U32(m.pass, "pass");
}
template <class IO> void Fields(IO& io, GrenadeEnd& m) {
    io.U32(m.key, "key");
    io.Bool(m.launched, "launched");
    io.U8(m.kismetWorld, "kismetWorld");
    io.U32(m.pass, "pass");
}
template <class IO> void Fields(IO& io, GrenadeAnswer& m) {
    io.U32(m.key, "key");
    io.Enum(m.result, "result");
}
template <class IO> void Fields(IO& io, ActorSpawned& m) {
    Fields(io, m.at);
    io.U32(m.n, "n");
    io.Enum(m.by, "by");
    io.Str(m.type, kMaxString, "type");
    for (float& f : m.location) io.F32(f, "location");
    for (int32_t& r : m.rotation) io.I32(r, "rotation");
    Fields(io, m.owner);
    io.Str(m.level, kMaxString, "level");
}
template <class IO> void Fields(IO& io, ActorPath& m) {
    Fields(io, m.at);
    io.U64(m.hash, "hash");
    io.Str(m.path, kMaxString, "path");
}
template <class IO> void Fields(IO& io, UseRequest& m) {
    io.U32(m.interaction, "interaction");
    io.Str(m.path, kMaxString, "path");
}
template <class IO> void Fields(IO& io, UseResult& m) {
    io.U32(m.interaction, "interaction");
    io.Bool(m.granted, "granted");
    io.Enum(m.reason, "reason");
    io.Bool(m.skillGame, "skillGame");
    io.Bool(m.paused, "paused");
}
template <class IO> void Fields(IO& io, SaveFile& m) {
    io.U32(m.sequence, "sequence");
    io.Str(m.name, kMaxString, "name");
    io.Blob(m.file, kMaxSaveFile, "file");
    io.Bool(m.ladder, "ladder");
    io.Enum(m.reason, "reason");
    io.U32(m.orderedBefore, "orderedBefore");
}
template <class IO> void Fields(IO& io, SaveLoading& m) { io.U32(m.sequence, "sequence"); }
template <class IO> void Fields(IO& io, ResyncRequest& m) {
    io.Enum(m.why, "why");
}
template <class IO> void Fields(IO& io, ResyncGivenUp& m) { io.U32(m.sequence, "sequence"); }
template <class IO> void Fields(IO& io, MenuStart& m) { io.Enum(m.kind, "kind"); }
template <class IO> void Fields(IO& io, MenuInput& m) {
    io.Str(m.panel, kMaxMenuPanel, "panel");
    io.Bytes(m.event, "event");
    io.Bool(m.mouse, "mouse");
    for (float& f : m.stage) io.F32(f, "stage");
    io.U8(m.from, "from");
    io.U32(m.frame, "frame");
}
template <class IO> void Fields(IO& io, MenuPartnerInput& m) {
    io.Str(m.panel, kMaxMenuPanel, "panel");
    io.Bytes(m.event, "event");
    io.Bool(m.mouse, "mouse");
    for (float& f : m.stage) io.F32(f, "stage");
    io.U32(m.seen, "seen");
}
template <class IO> void Fields(IO& io, MenuTalents& m) {
    io.Str(m.text, kMaxCareerText, "text");
}
template <class IO> void Fields(IO& io, MenuPointer& m) {
    io.U8(m.slot, "slot");
    io.Str(m.panel, kMaxMenuPanel, "panel");
    for (float& f : m.stage) io.F32(f, "stage");
}
template <class IO> void Fields(IO& io, MenuCareer& m) {
    io.U8(m.command, "command");
    io.Bool(m.male, "male");
    io.U8(m.templ, "templ");
    io.Str(m.text, kMaxCareerText, "text");
}
template <class IO> void Fields(IO& io, Heartbeat& m) {
    io.U64(m.sentUs, "sentUs");
    io.U64(m.echoUs, "echoUs");
    io.U64(m.echoReceivedUs, "echoReceivedUs");
    io.F32(m.gameTime, "gameTime");
    io.U8(m.kismetWorld, "kismetWorld");
    io.U32(m.pass, "pass");
    io.U16(m.fpsTenths, "fpsTenths");
    io.U32(m.datagramsIn, "datagramsIn");
    io.U32(m.simulatedLost, "simulatedLost");
    io.Bool(m.hostCouldPause, "hostCouldPause");
    io.U64(m.prevSentUs, "prevSentUs");
    io.U32(m.prevDatagramsOut, "prevDatagramsOut");
    io.U16(m.linkPingMs, "linkPingMs");
    io.U16(m.lossTenths, "lossTenths");
}
template <class IO> void Fields(IO& io, PanelPointer& m) {
    io.Str(m.panel, kMaxMenuPanel, "panel");
    io.Bool(m.shown, "shown");
    if (m.shown) {
        io.F32(m.stageX, "stageX");
        io.F32(m.stageY, "stageY");
    }
}
template <class IO> void Fields(IO& io, Pointing& m) {
    io.Enum(m.screen, "screen");
    if (m.screen == PointScreen::Wheel) {
        io.U32(m.run, "run");
        io.U16(m.arrowFrame, "arrowFrame");
        io.U8(m.arrowIndicator, "arrowIndicator");
    }
    if (m.screen == PointScreen::GalaxyMap) {
        io.U8(m.level, "level");
        io.Bool(m.crosshair, "crosshair");
        if (m.crosshair) {
            io.F32(m.crosshairX, "crosshairX");
            io.F32(m.crosshairY, "crosshairY");
            io.F32(m.crosshairZ, "crosshairZ");
        }
        io.Varint32(m.opening, "opening");
    }
    if (m.screen == PointScreen::PartySelect) {
        io.U8(m.highlight, "highlight");
        io.Bool(m.examine, "examine");
        io.U8(m.companion, "companion");
        io.U8(m.companion2, "companion2");
    }
    if (m.screen == PointScreen::Menu) {
        io.Bool(m.areaMap, "areaMap");
        if (m.areaMap) {
            io.Bool(m.reticle, "reticle");
            if (m.reticle) io.F32(m.reticleX, "reticleX"), io.F32(m.reticleY, "reticleY");
        }
    }
    if (m.screen != PointScreen::None && m.screen != PointScreen::Wheel) {
        io.U8(m.hoverList, "hoverList");
        if (m.hoverList != kNoHover) record::Fields(io, m.hoverRow);
    }
    if (m.screen == PointScreen::Minigame) {
        io.U8(m.layout, "layout");
        io.Varint32(m.labelRef, "labelRef");
    }
    Fields(io, m.pointer);
    io.Array(m.players, kMaxPlayerPointing, "players");
}
template <class IO> void Fields(IO& io, HackOpen& m) {
    io.Varint32(m.id, "id");
    io.U8(m.type, "type");
    for (uint32_t& r : m.refs) io.Varint32(r, "refs");
    io.I32(m.salvage, "salvage");
    io.Flags(m.bits, kHackNoSalvage | kHackFailed, "bits");
    io.U8(m.slot, "slot");
}
template <class IO> void Fields(IO& io, HackStart& m) {
    io.Varint32(m.id, "id");
    io.U8(m.difficulty, "difficulty");
    for (uint16_t& p : m.places) io.Flags16(p, 0x3ff, "places");
    io.Flags(m.reverse, 15, "reverse");
    io.Blob(m.statics, kMaxHackStatics, "statics");
}
template <class IO> void Fields(IO& io, HackState& m) {
    io.Varint32(m.id, "id");
    io.F32(m.angle, "angle");
    io.F32(m.desired, "desired");
    io.F32(m.current, "current");
    io.F32(m.timeLeft, "timeLeft");
    for (float& f : m.phases) io.F32(f, "phases");
}
template <class IO> void Fields(IO& io, HackEnd& m) {
    io.Varint32(m.id, "id");
    io.Bool(m.won, "won");
}
template <class IO> void Fields(IO& io, HackClose& m) {
    io.Varint32(m.id, "id");
}
template <class IO> void Fields(IO& io, HackHover& m) {
    io.Varint32(m.id, "id");
    io.I8(m.highlighted, "highlighted");
    io.Bool(m.shown, "shown");
    if (m.shown) {
        io.F32(m.stageX, "stageX");
        io.F32(m.stageY, "stageY");
    }
    io.Bool(m.pad, "pad");
}
template <class IO> void Fields(IO& io, ClientPointer& m) {
    Fields(io, m.pointer);
    io.Bool(m.wheel, "wheel");
    if (m.wheel) {
        io.U16(m.arrowFrame, "arrowFrame");
        io.U8(m.arrowIndicator, "arrowIndicator");
    }
    io.Bool(m.map, "map");
    if (m.map) {
        io.U8(m.level, "level");
        io.Bool(m.crosshair, "crosshair");
        if (m.crosshair) {
            io.F32(m.crosshairX, "crosshairX");
            io.F32(m.crosshairY, "crosshairY");
            io.F32(m.crosshairZ, "crosshairZ");
        }
    }
    io.Bool(m.areaMap, "areaMap");
    if (m.areaMap) {
        io.Bool(m.reticle, "reticle");
        if (m.reticle) io.F32(m.reticleX, "reticleX"), io.F32(m.reticleY, "reticleY");
    }
    io.U8(m.hoverList, "hoverList");
    if (m.hoverList != kNoHover) record::Fields(io, m.hoverRow);
}
template <class IO> void Fields(IO& io, PlayerPointing& m) {
    io.U8(m.slot, "slot");
    Fields(io, m.view);
}
template <class IO> void Fields(IO& io, ConvPlace& m) {
    io.Varint32(m.run, "run");
    io.U8(m.kismetWorld, "kismetWorld");
    io.Varint32(m.gap, "gap");
    io.Varint32(m.item, "item");
}
template <class IO> void Fields(IO& io, AgreePress& m) {
    io.U8(m.location, "location");
    io.I32(m.reply, "reply");
    io.I32(m.exportId, "exportId");
    io.U8(m.command, "command");
}
template <class IO> void Fields(IO& io, AgreeBox& m) {
    io.Enum(m.kind, "kind");
    io.U8(m.kismetWorld, "kismetWorld");
    io.Varint32(m.gap, "gap");
    io.Varint32(m.item, "item");
}
template <class IO> void Fields(IO& io, AgreePlace& m) {
    io.U8(m.kismetWorld, "kismetWorld");
    io.Varint32(m.gap, "gap");
    io.Varint32(m.items, "items");
}
template <class IO> void Fields(IO& io, Agree& m) {
    io.U32(m.sequence, "sequence");
    io.Enum(m.kind, "kind");
    if (IsConversationAgree(m.kind)) {
        Fields(io, m.round);
        io.U8(m.page, "page");
        io.U16(m.pageCount, "pageCount");
        io.Bool(m.wheel, "wheel");
        Fields(io, m.line);
    } else {
        Fields(io, m.box);
    }
    if (m.kind == AgreeKind::Pick || m.kind == AgreeKind::Skip) Fields(io, m.press);
    if (m.kind == AgreeKind::Box) io.U8(m.press.command, "command");
    if (m.kind == AgreeKind::OutOfStep || m.kind == AgreeKind::BoxOutOfStep) io.Str(m.why, kMaxAgreeWhy, "why");
}
template <class IO> void Fields(IO& io, AgreeState& m) {
    io.U32(m.sequence, "sequence");
    io.Bool(m.conversation, "conversation");
    if (m.conversation) {
        Fields(io, m.round);
        io.U8(m.page, "page");
        io.U16(m.pageCount, "pageCount");
        io.Bool(m.wheel, "wheel");
        io.Bool(m.closed, "closed");
        io.Bool(m.hostPick, "hostPick");
        if (m.hostPick) Fields(io, m.host);
        Fields(io, m.line);
        io.Bool(m.hostSkip, "hostSkip");
        io.Enum(m.players, "players");
        io.Enum(m.event, "event");
    }
    io.Bool(m.box, "box");
    if (m.box) {
        Fields(io, m.boxKey);
        io.Enum(m.boxRule, "boxRule");
        io.Enum(m.boxHostPick, "boxHostPick");
        io.Enum(m.boxPlayers, "boxPlayers");
        io.Enum(m.boxEvent, "boxEvent");
        io.U8(m.boxBy, "boxBy");
        Fields(io, m.place);
        Fields(io, m.opened);
    }
    size_t n = m.others.size();
    io.Count(n, kMaxRosterPlayers, 2, "others");
    if constexpr (IO::kDecodes) m.others.assign(n, {});
    for (AgreeMarks& o : m.others) {
        io.U8(o.slot, "slot");
        io.Varint32(o.acked, "acked");
        if (m.conversation) {
            io.Bool(o.pick, "pick");
            if (o.pick) Fields(io, o.press);
            io.Bool(o.skip, "skip");
            io.Bool(o.out, "out");
        }
        if (m.box) {
            io.Enum(o.boxPick, "boxPick");
            io.Bool(o.boxOut, "boxOut");
        }
    }
}
template <class IO> void Fields(IO& io, ScreenCall& m) {
    io.Enum(m.call, "call");
    io.U8(m.command, "command");
    size_t n = m.arguments.size();
    io.Count(n, record::kMaxScreenArguments, 1, "arguments");
    if constexpr (IO::kDecodes) m.arguments.assign(n, {});
    for (std::string& a : m.arguments) io.Str(a, record::kMaxScreenArgument, "arguments");
    if (m.call == record::MenuCall::Journal || m.call == record::MenuCall::JournalCollapse || m.call == record::MenuCall::Codex ||
        m.call == record::MenuCall::CodexSelect) {
        io.I32(m.quest, "quest");
        io.U8(m.tab, "tab");
        io.U8(m.sort, "sort");
    }
    if (m.call == record::MenuCall::AreaMap) io.U32(m.destination, "destination");
    if (record::InventoryCall(m.call)) record::Rows(io, m.rows);
    if (record::ShopCall(m.call)) {
        record::Rows(io, m.rows);
        io.U8(m.tab, "tab");
    }
    if (m.call == record::MenuCall::LootRun) record::Rows(io, m.rows);
}
template <class IO> void Fields(IO& io, MapBasis& m) {
    io.U8(m.level, "level");
    io.Varint32(m.commits, "commits");
    io.Bool(m.hasCursor, "hasCursor");
    if (m.hasCursor)
        for (float& c : m.cursor) io.F32(c, "cursor");
    io.I32(m.index, "index");
    io.Str(m.selected, record::kMaxMapTag, "selected");
    io.Bool(m.press, "press");
}
template <class IO> void Fields(IO& io, ScreenRequest& m) {
    io.U32(m.sequence, "sequence");
    io.Enum(m.screen, "screen");
    io.U8(m.kismetWorld, "kismetWorld");
    io.Varint32(m.pass, "pass");
    io.Varint32(m.opener, "opener");
    io.U8(m.member, "member");
    if (m.member != 0xFF) io.Str(m.memberTag, record::kMaxMapTag, "memberTag");
    io.Varint32(m.seen, "seen");
    size_t n = m.calls.size();
    io.Count(n, kMaxScreenCalls, 3, "calls");
    if constexpr (IO::kDecodes) m.calls.assign(n, {});
    for (ScreenCall& c : m.calls) Fields(io, c);
    if (m.screen == record::Screen::GalaxyMap) Fields(io, m.map);
    io.U8(m.reading, "reading");
    io.Varint32(m.personal, "personal");
}
template <class IO> void Fields(IO& io, MenuSound& m) {
    size_t n = m.names.size();
    io.Count(n, kMaxMenuSounds, 1, "names");
    if constexpr (IO::kDecodes) m.names.assign(n, {});
    for (std::string& s : m.names) io.Str(s, kMaxMenuSound, "names");
}
template <class IO> void Fields(IO& io, ScreenAnswer& m) {
    io.U32(m.sequence, "sequence");
    io.Enum(m.kind, "kind");
    io.Str(m.memberTag, record::kMaxMapTag, "memberTag");
}
template <class IO> void Fields(IO& io, UseOutcome& m) {
    io.U32(m.interaction, "interaction");
    io.Enum(m.kind, "kind");
    io.I32(m.omniGel, "omniGel");
    io.I32(m.xp, "xp");
}
template <class IO> void Fields(IO& io, UiDecision& m) {
    io.U32(m.interaction, "interaction");
    io.Enum(m.kind, "kind");
    for (uint8_t& a : m.args) io.U8(a, "args");
}
template <class IO> void Fields(IO& io, TimerValue& m) {
    io.U32(m.id, "id");
    io.F32(m.value, "value");
}
template <class IO> void Fields(IO& io, ActorValue& m) {
    io.U32(m.id, "id");
    io.U32(m.key, "key");
}
template <class IO> void Fields(IO& io, MapCheck& m) {
    io.Bool(m.up, "up");
    if (!m.up) return;
    io.Bool(m.box, "box");
    io.Varint32(m.commits, "commits");
    io.U8(m.level, "level");
    io.I32(m.activeWorld, "activeWorld");
    io.Str(m.cluster, record::kMaxMapTag, "cluster");
    io.Str(m.system, record::kMaxMapTag, "system");
    io.Str(m.planet, record::kMaxMapTag, "planet");
    io.Varint32(m.objects, "objects");
    io.U32(m.objectsSum, "objectsSum");
}
template <class IO> void Fields(IO& io, PartyCheck& m) {
    io.Bool(m.up, "up");
    io.Bool(m.box, "box");
    io.U8(m.picks, "picks");
}
template <class IO> void Fields(IO& io, MenuCheck& m) {
    io.Varint32(m.opener, "opener");
    io.Flags16(m.panels, record::kMenuPanels, "panels");
    io.U8(m.member, "member");
    io.U8(m.slot, "slot");
    io.U8(m.mode, "mode");
    io.U32(m.loot, "loot");
    io.U32(m.shop, "shop");
    io.U32(m.specialization, "specialization");
    io.U32(m.selected, "selected");
    io.U32(m.lootSelected, "lootSelected");
    io.U32(m.codexSelected, "codexSelected");
}
template <class IO> void Fields(IO& io, JournalCheck& m) {
    io.Bool(m.world, "world");
    if (!m.world) return;
    io.U8(m.tab, "tab");
    io.U8(m.sort, "sort");
    io.I32(m.lastMission, "lastMission");
    io.I32(m.lastAssignment, "lastAssignment");
    io.Varint32(m.quests, "quests");
    size_t n = m.updated.size();
    io.Count(n, kMaxList, 4, "updated");
    if constexpr (IO::kDecodes) m.updated.assign(n, 0);
    for (int32_t& q : m.updated) io.I32(q, "updated");
}
template <class IO> void Fields(IO& io, CodexCheck& m) {
    io.Bool(m.world, "world");
    if (!m.world) return;
    io.U8(m.tab, "tab");
    io.I32(m.lastPrimary, "lastPrimary");
    io.I32(m.lastSecondary, "lastSecondary");
    io.Varint32(m.sections, "sections");
    io.Varint32(m.pages, "pages");
    size_t n = m.fresh.size();
    io.Count(n, kMaxList, 8, "fresh");
    if constexpr (IO::kDecodes) m.fresh.assign(n, {});
    for (auto& [section, page] : m.fresh) io.I32(section, "fresh"), io.I32(page, "fresh");
}
template <class IO> void Fields(IO& io, StatusValue& m) {
    io.Str(m.name, kMaxStatusName, "name");
    io.I32(m.group, "group");
    io.F32(m.left, "left");
}
template <class IO> void Fields(IO& io, PawnStatuses& m) {
    io.U32(m.id, "id");
    io.U8(m.stasis, "stasis");
    io.F32(m.stasisLeft, "stasisLeft");
    io.Array(m.statuses, kMaxPawnStatuses, "statuses");
}
template <class IO> void Fields(IO& io, PawnAnim& m) {
    io.U32(m.id, "id");
    io.U8(m.flags, "flags");
    io.I8(m.child, "child");
    io.U8(m.recover, "recover");
}
template <class IO> void Fields(IO& io, AreaMapCheck& m) {
    io.Bool(m.world, "world");
    if (!m.world) return;
    for (uint32_t& b : m.destination) io.U32(b, "destination");
    io.Str(m.map, kMaxLevelName, "map");
    size_t n = m.notes.size();
    io.Count(n, kMaxList, 14, "notes");
    if constexpr (IO::kDecodes) m.notes.assign(n, {});
    for (DestinationNote& d : m.notes) {
        io.Str(d.path, kMaxLevelName, "notes");
        for (uint32_t& b : d.at) io.U32(b, "notes");
        io.U8(d.flags, "notes");
    }
}
template <class IO> void Fields(IO& io, StateCheck& m) {
    Fields(io, m.at);
    io.U32(m.sequence, "sequence");
    for (uint32_t& h : m.hash) io.U32(h, "hash");
    io.U16(m.deathCount, "deathCount");
    io.Array(m.timers, kMaxList, "timers");
    io.Array(m.actors, kMaxList, "actors");
    io.Array(m.exists, kMaxList, "exists");
    io.Array(m.options, kMaxList, "options");
    io.Array(m.companions, kMaxRosterPlayers, "companions");
    io.U8(m.storyMode, "storyMode");
    io.Str(m.hostDiverged, kMaxEnvironmentText, "hostDiverged");
    io.Array(m.movers, kMaxList, "movers");
    io.U8(m.inputMove, "inputMove");
    io.U8(m.inputLook, "inputLook");
    Fields(io, m.map);
    Fields(io, m.party);
    Fields(io, m.menu);
    Fields(io, m.journal);
    Fields(io, m.codex);
    Fields(io, m.areaMap);
    io.Array(m.bodies, kMaxLargeList, "bodies");
    io.Array(m.statuses, kMaxList, "statuses");
    io.F32(m.statusRate, "statusRate");
    io.Array(m.anims, kMaxList, "anims");
}
template <class IO> void Fields(IO& io, CheckCompanion& m) {
    io.U8(m.slot, "slot");
    io.U32(m.id, "id");
    io.U32(m.snapshot, "snapshot");
    io.U8(m.quickSlot, "quickSlot");
    io.U8(m.action, "action");
    io.U8(m.cover, "cover");
    io.U8(m.coverAction, "coverAction");
    io.F32(m.radius, "radius");
    io.F32(m.height, "height");
    io.U32(m.base, "base");
    io.U32(m.baseSnapshot, "baseSnapshot");
    io.Varint32(m.personal, "personal");
    io.U32(m.personalList, "personalList");
}
template <class IO> void Fields(IO& io, MoverPlace& m) {
    io.U32(m.key, "key");
    for (float& f : m.place) io.F32(f, "place");
    for (int32_t& r : m.rotation) io.I32(r, "rotation");
    io.U8(m.atRest, "atRest");
}
template <class IO> void Fields(IO& io, ExistsLevel& m) {
    io.U32(m.level, "level");
    io.U32(m.count, "count");
    io.U32(m.sum, "sum");
}
template <class IO> void Fields(IO& io, ExistsAsk& m) {
    io.U32(m.level, "level");
    io.U32(m.check, "check");
    io.Array(m.ids, kMaxLargeList, "ids");
}
template <class IO> void Fields(IO& io, ExistsDetail& m) {
    io.U32(m.level, "level");
    io.U32(m.check, "check");
    io.Array(m.ids, kMaxLargeList, "ids");
}
template <class IO> void Fields(IO& io, ScriptItem& m) {
    io.U32(m.id, "id");
    io.U32(m.value, "value");
}
template <class IO> void Fields(IO& io, ScriptDetail& m) {
    Fields(io, m.at);
    io.U32(m.check, "check");
    io.Array(m.items, kMaxLargeList, "items");
}
template <class IO> void Fields(IO& io, ScriptQuery& m) {
    io.Array(m.ids, kMaxLargeList, "ids");
    io.U32(m.check, "check");
}
template <class IO> void Fields(IO& io, FixItem& m) {
    io.U32(m.id, "id");
    io.Enum(m.kind, "kind");
    io.I32(m.a, "a");
    io.I32(m.b, "b");
    io.U32(m.objectId, "objectId");
    io.Bool(m.objectPlayer, "objectPlayer");
    io.Str(m.text, kMaxString, "text");
}
template <class IO> void Fields(IO& io, ScriptFix& m) {
    Fields(io, m.at);
    io.U32(m.check, "check");
    io.Array(m.items, kMaxList, "items");
}
template <class IO> void Fields(IO& io, PawnRef& m) {
    io.U32(m.id, "id");
    io.Str(m.ref, kMaxString, "ref");
}
template <class IO> void Fields(IO& io, ActorDestroyed& m) {
    Fields(io, m.at);
    Fields(io, static_cast<PawnRef&>(m));
    io.Bool(m.held, "held");
}
template <class IO> void Fields(IO& io, SyncVerdict& m) {
    io.U32(m.sequence, "sequence");
    io.Enum(m.status, "status");
    io.U32(m.mismatch, "mismatch");
    io.Bool(m.wantPlot, "wantPlot");
    io.Bool(m.wantScripts, "wantScripts");
    io.U16(m.repairs, "repairs");
    io.U8(m.kismetWorld, "kismetWorld");
    io.U32(m.gap, "gap");
}

#define MECOOP_PASS_ITEMS(X)          \
    X(Event,         1, Input)        \
    X(Plot,          2, Input)        \
    X(TimedEnd,      3, Input)        \
    X(Running,       4, Input)        \
    X(Draw,          5, Input)        \
    X(Preload,       6, Input)        \
    X(Squad,         7, Input)        \
    X(Collision,     8, Input)        \
    X(Hit,           9, Input)        \
    X(PlaceableSet, 10, Input)        \
    X(Matinee,      11, Input)        \
    X(Trigger,      12, Input)        \
    X(Activation,   16, Expectation)  \
    X(UpdateInput,  17, Expectation)  \
    X(End,          18, Expectation)  \
    X(Fired,        19, Expectation)  \
    X(PlotWritten,  20, Expectation)  \
    X(Request,      21, Expectation)  \
    X(Conversation, 22, Expectation)  \
    X(Made,         23, Expectation)  \
    X(Retouched,    24, Expectation)

enum class ItemRole : uint8_t { Input, Expectation };
struct ItemRow {
    uint8_t id;
    ItemRole role;
    char const* name;
};
inline constexpr ItemRow kItemRows[] = {
#define MECOOP_ITEM_ROW(item, id, role) {id, ItemRole::role, #item},
    MECOOP_PASS_ITEMS(MECOOP_ITEM_ROW)
#undef MECOOP_ITEM_ROW
};
template <class T> struct ItemOf;
#define MECOOP_ITEM_OF(item, id_, role_)                                \
    template <> struct ItemOf<record::item> {                           \
        static constexpr uint8_t id = id_;                              \
        static constexpr ItemRole role = ItemRole::role_;               \
    };
MECOOP_PASS_ITEMS(MECOOP_ITEM_OF)
#undef MECOOP_ITEM_OF

template <class V> constexpr auto ItemIds() {
    return []<size_t... I>(std::index_sequence<I...>) {
        return std::array<uint8_t, sizeof...(I)>{ItemOf<std::variant_alternative_t<I, V>>::id...};
    }(std::make_index_sequence<std::variant_size_v<V>>{});
}
inline constexpr auto kInputItems = ItemIds<record::Input>();
inline constexpr auto kTraceItems = ItemIds<record::TraceItem>();
inline constexpr auto kAllItems = [] {
    std::array<uint8_t, kInputItems.size() + kTraceItems.size()> all{};
    size_t n = 0;
    for (uint8_t id : kInputItems) all[n++] = id;
    for (uint8_t id : kTraceItems) all[n++] = id;
    return all;
}();
template <class V> consteval bool AllOfRole(ItemRole role) {
    return [role]<size_t... I>(std::index_sequence<I...>) {
        return ((ItemOf<std::variant_alternative_t<I, V>>::role == role) && ...);
    }(std::make_index_sequence<std::variant_size_v<V>>{});
}
consteval bool ItemIdsUnique() {
    bool seen[256] = {};
    for (ItemRow const& r : kItemRows) {
        if (r.id == 0 || seen[r.id]) return false;
        seen[r.id] = true;
    }
    return true;
}
static_assert(AllOfRole<record::Input>(ItemRole::Input) && AllOfRole<record::TraceItem>(ItemRole::Expectation),
              "record::Input's alternatives are the inputs, record::TraceItem's the expectations");
static_assert(std::size(kItemRows) == kAllItems.size(), "every item row is an alternative of record::Input or record::TraceItem");
static_assert(ItemIdsUnique(), "item ids are 1-255 and unique");

constexpr ItemRow const* ItemRowOf(uint8_t id) {
    for (ItemRow const& r : kItemRows)
        if (r.id == id) return &r;
    return nullptr;
}

template <class V, class IO> void ItemAlternative(IO& io, uint8_t id, V& v) {
    [&]<size_t... I>(std::index_sequence<I...>) {
        (void)((ItemOf<std::variant_alternative_t<I, V>>::id == id && (Fields(io, v.template emplace<I>()), true)) || ...);
    }(std::make_index_sequence<std::variant_size_v<V>>{});
}
template <class V> uint8_t ItemIdOf(V const& v) {
    return std::visit([](auto const& x) { return ItemOf<std::decay_t<decltype(x)>>::id; }, v);
}

template <class IO> void Items(IO& io, std::vector<record::Placed>& inputs, std::vector<record::TraceItem>& trace) {
    size_t n = inputs.size() + trace.size();
    io.Count(n, record::kMaxItems, 2, "items");
    if constexpr (IO::kDecodes) {
        inputs.clear();
        trace.clear();
        for (size_t i = 0; i < n && io.ok(); ++i) {
            uint8_t id = 0;
            io.Kind(id, trace.empty() ? std::span<uint8_t const>(kAllItems) : std::span<uint8_t const>(kTraceItems), "item");
            ItemRow const* row = ItemRowOf(id);
            if (!row) return;
            if (row->role == ItemRole::Input) {
                record::Placed& p = inputs.emplace_back();
                io.Framed([&](auto& s) {
                    Fields(s, p.place);
                    ItemAlternative(s, id, p.input);
                }, "item");
            } else {
                record::TraceItem& t = trace.emplace_back();
                io.Framed([&](auto& s) { ItemAlternative(s, id, t); }, "item");
            }
        }
    } else {
        for (record::Placed& p : inputs) {
            uint8_t id = ItemIdOf(p.input);
            io.Kind(id, kInputItems, "item");
            io.Framed([&](auto& s) {
                Fields(s, p.place);
                std::visit([&](auto& x) { Fields(s, x); }, p.input);
            }, "item");
        }
        for (record::TraceItem& t : trace) {
            uint8_t id = ItemIdOf(t);
            io.Kind(id, kTraceItems, "item");
            io.Framed([&](auto& s) { std::visit([&](auto& x) { Fields(s, x); }, t); }, "item");
        }
    }
}

}

namespace mecoop::record {
template <class IO> void Fields(IO& io, SubPass& m) {
    io.Ref(Dict::Op, m.sequence, "sequence");
    io.U32(m.callerRva, "callerRva");
    io.U16(m.ordinal, "ordinal");
    io.U32(m.deltaBits, "delta");
    proto::Items(io, m.inputs, m.trace);
}
template <class IO> void Fields(IO& io, Expect& m) {
    uint8_t id = 0;
    if constexpr (!IO::kDecodes) id = proto::ItemIdOf(m.item);
    io.Kind(id, proto::kTraceItems, "item");
    if constexpr (IO::kDecodes) {
        if (proto::ItemRowOf(id)) proto::ItemAlternative(io, id, m.item);
    } else {
        std::visit([&](auto& x) { Fields(io, x); }, m.item);
    }
}
}

namespace mecoop::proto {

template <class T> struct GapMessage {
    uint32_t gap = 0;
    uint8_t kismetWorld = 0;
    T item;
};
using Event = GapMessage<record::Event>;
using Plot = GapMessage<record::Plot>;
using Levels = GapMessage<record::Levels>;
using Trigger = GapMessage<record::Trigger>;
using Nested = GapMessage<record::Nested>;
using Clock = GapMessage<record::Clock>;
using SubPass = GapMessage<record::SubPass>;
using Expect = GapMessage<record::Expect>;
using Skip = GapMessage<record::Skip>;
using Transition = GapMessage<record::Transition>;
using Preload = GapMessage<record::Preload>;
using Matinee = GapMessage<record::Matinee>;
using Draw = GapMessage<record::Draw>;
using Squad = GapMessage<record::Squad>;
using Collision = GapMessage<record::Collision>;
using UiClose = GapMessage<record::UiClose>;
using ScreenCommand = GapMessage<record::ScreenCommand>;
using UnitRuns = GapMessage<record::UnitRuns>;
using Collect = GapMessage<record::Collect>;

struct Pass {
    uint8_t kismetWorld = 0;
    record::PassHeader header;
    uint32_t sentUs = 0;
    std::vector<record::Placed> inputs;
    std::vector<record::TraceItem> trace;
};

enum class WorldCause : uint8_t {
    Unshared = 0,
    Resync = 1,
    MapChange = 2,
    NewCareer = 3,
};
MECOOP_WIRE_ENUM(WorldCause, Unshared, NewCareer)
struct WorldBegin {
    uint8_t kismetWorld = 0;
    uint32_t resync = 0;
    WorldCause cause = WorldCause::Unshared;
    uint8_t fromWorld = 0;
    std::string map;
    std::string area, startPoint;
};
struct WorldEnd {
    uint8_t kismetWorld = 0;
    uint32_t lastPass = 0;
    uint32_t resync = 0;
};

struct PathQuery {
    uint8_t kismetWorld = 0;
    std::vector<uint64_t> hashes;
};
struct CopiedPacket {
    uint32_t number = 0;
    std::vector<uint8_t> packet;
};
struct Copies {
    std::vector<CopiedPacket> packets;
};
constexpr size_t kMaxCopiedPacket = 1300;
constexpr size_t kMaxCopies = 3;

struct PathEntry {
    uint64_t hash = 0;
    std::string path;
};
struct PathAnswer {
    uint8_t kismetWorld = 0;
    std::vector<PathEntry> entries;
};

template <class IO, class T> void Fields(IO& io, GapMessage<T>& m) {
    io.U32(m.gap, "gap");
    io.World(m.kismetWorld, "kismetWorld");
    Fields(io, m.item);
}
template <class IO> void Fields(IO& io, Pass& m) {
    io.U32(m.header.pass, "pass");
    io.World(m.kismetWorld, "kismetWorld");
    io.U32(m.header.deltaBits, "delta");
    io.Flags(m.header.flags, record::kHasGameTime | record::kHasTimeSeconds | record::kHasGapCount | record::kHasItems, "flags");
    if (m.header.flags & record::kHasGameTime) io.U32(m.header.gameTimeBits, "gameTime");
    if (m.header.flags & record::kHasTimeSeconds) io.U32(m.header.timeSecondsBits, "timeSeconds");
    if (m.header.flags & record::kHasGapCount) io.Varint32(m.header.gapCount, "gapCount");
    io.U32(m.sentUs, "sentUs");
    if (m.header.flags & record::kHasItems) Items(io, m.inputs, m.trace);
}
template <class IO> void Fields(IO& io, WorldBegin& m) {
    io.World(m.kismetWorld, "kismetWorld");
    io.U32(m.resync, "resync");
    io.Enum(m.cause, "cause");
    io.U8(m.fromWorld, "fromWorld");
    io.Str(m.map, kMaxLevelName, "map");
    io.Str(m.area, kMaxLevelName, "area");
    io.Str(m.startPoint, kMaxLevelName, "startPoint");
}
template <class IO> void Fields(IO& io, WorldEnd& m) {
    io.World(m.kismetWorld, "kismetWorld");
    io.U32(m.lastPass, "lastPass");
    io.U32(m.resync, "resync");
}
template <class IO> void Fields(IO& io, PathQuery& m) {
    io.U8(m.kismetWorld, "kismetWorld");
    io.Array(m.hashes, kMaxList, "hashes");
}
template <class IO> void Fields(IO& io, CopiedPacket& m) {
    io.U32(m.number, "number");
    io.Blob(m.packet, kMaxCopiedPacket, "packet");
}
template <class IO> void Fields(IO& io, Copies& m) { io.Array(m.packets, kMaxCopies, "packets"); }
template <class IO> void Fields(IO& io, PathEntry& m) {
    io.U64(m.hash, "hash");
    io.Str(m.path, kMaxString, "path");
}
template <class IO> void Fields(IO& io, PathAnswer& m) {
    io.U8(m.kismetWorld, "kismetWorld");
    io.Array(m.entries, kMaxList, "entries");
}

constexpr unsigned kMaxDefinitionDepth = 8;

class DictionaryEncoder final : public wire::RefEncoder {
public:
    void Reset() {
        for (auto& m : index_) m.clear();
        for (uint32_t& c : count_) c = 0;
        staged_.clear();
        worldKnown_ = false;
    }
    void Use(record::Dictionaries const* dictionaries) { dictionaries_ = dictionaries; }
    void Commit() { staged_.clear(); }
    void Rollback() {
        for (auto const& [d, ref] : staged_) index_[d][ref - 1] = 0, --count_[d];
        staged_.clear();
    }
    uint32_t Count(record::Dict d) const { return count_[static_cast<uint8_t>(d)]; }
    uint32_t IndexOf(record::Dict d, uint32_t ref) const {
        auto const& m = index_[static_cast<uint8_t>(d)];
        return ref && ref <= m.size() ? m[ref - 1] : 0;
    }

    void Ref(wire::Writer& w, uint8_t d, uint32_t ref, char const* f) override {
        if (!ref) return w.Varint32(ref, f);
        size_t size = d < record::kDictionaries && dictionaries_ ? Size(d) : 0;
        if (ref > size) return w.Reject(wire::Fail::BadRef, f);
        auto& m = index_[d];
        if (m.size() < size) m.resize(size, 0);
        if (uint32_t index = m[ref - 1]) return w.Varint32(index, f);
        if (depth_ >= kMaxDefinitionDepth) return w.Reject(wire::Fail::BadRef, f);
        uint32_t index = ++count_[d];
        m[ref - 1] = index;
        staged_.push_back({d, ref});
        w.Varint32(index, f);
        ++depth_;
        switch (static_cast<record::Dict>(d)) {
            case record::Dict::Level: Define(w, dictionaries_->levels[ref - 1]); break;
            case record::Dict::Op: Define(w, dictionaries_->ops[ref - 1]); break;
            case record::Dict::Actor: Define(w, dictionaries_->actors[ref - 1]); break;
            case record::Dict::Key: Define(w, dictionaries_->keys[ref - 1]); break;
            case record::Dict::Member: Define(w, dictionaries_->members[ref - 1]); break;
        }
        --depth_;
    }
    void World(wire::Writer&, uint8_t world) override {
        if (worldKnown_ && world == world_) return;
        Reset();
        worldKnown_ = true, world_ = world;
    }

private:
    size_t Size(uint8_t d) const {
        switch (static_cast<record::Dict>(d)) {
            case record::Dict::Level: return dictionaries_->levels.size();
            case record::Dict::Op: return dictionaries_->ops.size();
            case record::Dict::Actor: return dictionaries_->actors.size();
            case record::Dict::Key: return dictionaries_->keys.size();
            case record::Dict::Member: return dictionaries_->members.size();
        }
        return 0;
    }
    template <class T> void Define(wire::Writer& w, T const& definition) {
        T copy = definition;
        Fields(w, copy);
    }

    record::Dictionaries const* dictionaries_ = nullptr;
    std::vector<uint32_t> index_[record::kDictionaries];
    uint32_t count_[record::kDictionaries] = {};
    std::vector<std::pair<uint8_t, uint32_t>> staged_;
    unsigned depth_ = 0;
    bool worldKnown_ = false;
    uint8_t world_ = 0;
};

class DictionaryDecoder final : public wire::RefDecoder {
public:
    void Reset() {
        entries_ = {};
        worldKnown_ = false;
    }
    record::Dictionaries const& Entries() const { return entries_; }
    bool WorldKnown() const { return worldKnown_; }
    uint8_t CurrentWorld() const { return world_; }
    size_t Size(record::Dict d) const {
        switch (d) {
            case record::Dict::Level: return entries_.levels.size();
            case record::Dict::Op: return entries_.ops.size();
            case record::Dict::Actor: return entries_.actors.size();
            case record::Dict::Key: return entries_.keys.size();
            case record::Dict::Member: return entries_.members.size();
        }
        return 0;
    }

    void Ref(wire::Reader& r, uint8_t d, uint32_t& ref, char const* f) override {
        size_t at = r.offset();
        uint32_t v = 0;
        r.Varint32(v, f);
        ref = 0;
        if (!r.ok() || !v) return;
        if (d >= record::kDictionaries) return r.Reject(wire::Fail::BadRef, f, at);
        size_t n = Size(static_cast<record::Dict>(d));
        if (v <= n) {
            ref = v;
            return;
        }
        if (v != n + 1 || depth_ >= kMaxDefinitionDepth) return r.Reject(wire::Fail::BadRef, f, at);
        ++depth_;
        switch (static_cast<record::Dict>(d)) {
            case record::Dict::Level: Define(r, entries_.levels); break;
            case record::Dict::Op: Define(r, entries_.ops); break;
            case record::Dict::Actor: Define(r, entries_.actors); break;
            case record::Dict::Key: Define(r, entries_.keys); break;
            case record::Dict::Member: Define(r, entries_.members); break;
        }
        --depth_;
        if (r.ok()) ref = v;
    }
    void World(wire::Reader&, uint8_t world) override {
        if (worldKnown_ && world == world_) return;
        entries_ = {};
        worldKnown_ = true, world_ = world;
    }

private:
    template <class T> void Define(wire::Reader& r, std::vector<T>& list) {
        size_t slot = list.size();
        list.emplace_back();
        T definition{};
        Fields(r, definition);
        list[slot] = std::move(definition);
    }

    record::Dictionaries entries_;
    unsigned depth_ = 0;
    bool worldKnown_ = false;
    uint8_t world_ = 0;
};

enum class MsgClass : uint8_t { Session, Interaction, WorldState, PassStream };
enum class Direction : uint8_t { HostToClient = 1, ClientToHost = 2, Both = 3 };
enum class Channel : uint8_t {
    State = 0,
    Ordered = 1,
    Bulk = 2,
    Copies = 3,
};
constexpr uint8_t kChannelCount = 4;
constexpr bool Reliable(Channel c) {
    return c == Channel::Ordered || c == Channel::Bulk;
}

#define MECOOP_MESSAGES(X)                                       \
    X(Hello,           1, Session,     ClientToHost, Ordered,  1) \
    X(Welcome,         2, Session,     HostToClient, Ordered,  1) \
    X(Snapshot,        3, WorldState,  HostToClient, State,    1) \
    X(ActorAnnounce,   4, PassStream,  HostToClient, Ordered,  2) \
    X(ActorGone,       5, PassStream,  HostToClient, Ordered,  2) \
    X(ControlRequest,  6, Interaction, ClientToHost, Ordered,  3) \
    X(ControlGrant,    7, Interaction, HostToClient, Ordered,  3) \
    X(ClientSnapshot,  8, WorldState,  ClientToHost, State,    3) \
    X(PauseState,      9, Session,     Both,         Ordered,  5) \
    X(ForcedMove,     10, PassStream,  HostToClient, Ordered,  6) \
    X(SpectateState,  11, PassStream,  HostToClient, Ordered,  7) \
    X(ActorDead,      13, PassStream,  HostToClient, Ordered, 11) \
    X(PlotState,      15, PassStream,  HostToClient, Ordered, 13) \
    X(StateCheck,     17, PassStream,  HostToClient, Ordered, 15) \
    X(SyncVerdict,    18, Interaction, ClientToHost, Ordered, 15) \
    X(ConvStart,      20, PassStream,  HostToClient, Ordered, 18) \
    X(MapReady,       21, Session,     Both,         Ordered, 19) \
    X(SyncDone,       23, PassStream,  HostToClient, Ordered, 22) \
    X(SyncAck,        24, Session,     ClientToHost, Ordered, 22) \
    X(Hit,            25, Interaction, ClientToHost, Ordered, 25) \
    X(FireState,      26, WorldState,  Both,         Ordered, 26) \
    X(Damage,         27, PassStream,  HostToClient, Ordered, 30) \
    X(UseRequest,     29, Interaction, ClientToHost, Ordered, 32) \
    X(UseResult,      30, Interaction, HostToClient, Ordered, 32) \
    X(UiDecision,     31, Interaction, ClientToHost, Ordered, 32) \
    X(SaveFile,       32, Session,     HostToClient, Bulk,    35) \
    X(SaveLoading,    33, Session,     ClientToHost, Ordered, 35) \
    X(ResyncRequest,  34, Session,     ClientToHost, Ordered, 35) \
    X(ScriptDetail,   37, PassStream,  HostToClient, Ordered, 43) \
    X(ScriptQuery,    38, Interaction, ClientToHost, Ordered, 45) \
    X(CorpseUnseen,   41, Interaction, ClientToHost, Ordered, 51) \
    X(ActorDestroyed, 42, PassStream,  HostToClient, Ordered, 51) \
    X(ScriptFix,      43, PassStream,  HostToClient, Ordered, 53) \
    X(ActorRevived,   44, PassStream,  HostToClient, Ordered, 56) \
    X(GameOver,       45, PassStream,  HostToClient, Ordered, 56) \
    X(MenuStart,      46, Session,     HostToClient, Ordered, 60) \
    X(MenuInput,      47, Session,     HostToClient, Ordered, 60) \
    X(MenuCareer,     48, Session,     HostToClient, Ordered, 60) \
    X(Pointing,       49, WorldState,  HostToClient, Ordered, 61) \
    X(Pass,           50, PassStream,  HostToClient, Ordered, 71) \
    X(Event,          51, PassStream,  HostToClient, Ordered, 71) \
    X(Plot,           52, PassStream,  HostToClient, Ordered, 71) \
    X(Levels,         53, PassStream,  HostToClient, Ordered, 71) \
    X(Trigger,        54, PassStream,  HostToClient, Ordered, 71) \
    X(Nested,         55, PassStream,  HostToClient, Ordered, 71) \
    X(Clock,          56, PassStream,  HostToClient, Ordered, 71) \
    X(Transition,     57, PassStream,  HostToClient, Ordered, 72) \
    X(Skip,           58, PassStream,  HostToClient, Ordered, 72) \
    X(UiClose,        59, PassStream,  HostToClient, Ordered, 100) \
    X(Collect,        60, PassStream,  HostToClient, Ordered, 147) \
    X(WorldBegin,     61, PassStream,  HostToClient, Ordered, 72) \
    X(WorldEnd,       62, PassStream,  HostToClient, Ordered, 72) \
    X(PathQuery,      63, Interaction, ClientToHost, Ordered, 71) \
    X(PathAnswer,     64, Interaction, HostToClient, Ordered, 71) \
    X(SubPass,        65, PassStream,  HostToClient, Ordered, 71) \
    X(Expect,         66, PassStream,  HostToClient, Ordered, 71) \
    X(PlaceableState, 67, PassStream,  HostToClient, Ordered, 73) \
    X(Preload,        68, PassStream,  HostToClient, Ordered, 73) \
    X(Matinee,        69, PassStream,  HostToClient, Ordered, 74) \
    X(Copies,         70, PassStream,  HostToClient, Copies,  75) \
    X(Heartbeat,      71, Session,     Both,         State,   78) \
    X(GameOptions,    72, PassStream,  HostToClient, Ordered, 79) \
    X(CompanionReleased, 74, PassStream, HostToClient, Ordered, 86) \
    X(ExistsAsk,      75, Interaction, ClientToHost, Ordered, 88) \
    X(ExistsDetail,   76, Interaction, HostToClient, Ordered, 88) \
    X(Draw,           77, PassStream,  HostToClient, Ordered, 88) \
    X(Squad,          78, PassStream,  HostToClient, Ordered, 90) \
    X(Collision,      79, PassStream,  HostToClient, Ordered, 91) \
    X(ResyncGivenUp,  80, Session,     HostToClient, Ordered, 91) \
    X(ControlOffer,   81, PassStream,  HostToClient, Ordered, 91) \
    X(ActorSpawned,   82, PassStream,  HostToClient, Ordered, 93) \
    X(UseOutcome,     83, Interaction, HostToClient, Ordered, 95) \
    X(ControlReturn,  84, Interaction, ClientToHost, Ordered, 96) \
    X(ScreenCommand,  85, PassStream,  HostToClient, Ordered, 100) \
    X(ActorPath,      86, PassStream,  HostToClient, Ordered, 105) \
    X(UnitRuns,       87, PassStream,  HostToClient, Ordered, 106) \
    X(Progression,    88, PassStream,  HostToClient, Ordered, 108) \
    X(ClientPointer,  89, WorldState,  ClientToHost, Ordered, 110) \
    X(ScreenRequest,  90, Interaction, ClientToHost, Ordered, 111) \
    X(ScreenAnswer,   91, Interaction, HostToClient, Ordered, 111) \
    X(Agree,          92, Interaction, ClientToHost, Ordered, 112) \
    X(AgreeState,     93, Interaction, HostToClient, Ordered, 112) \
    X(HackOpen,       96, WorldState,  Both,         Ordered, 134) \
    X(HackStart,      97, WorldState,  Both,         Ordered, 134) \
    X(HackState,      98, WorldState,  Both,         State,   134) \
    X(HackEnd,        99, WorldState,  Both,         Ordered, 134) \
    X(HackClose,     100, WorldState,  Both,         Ordered, 134) \
    X(HackHover,     101, WorldState,  Both,         Ordered, 138) \
    X(MenuSound,     102, WorldState,  Both,         Ordered, 142) \
    X(CastStart,     103, WorldState,  Both,         Ordered, 144) \
    X(CastRelease,   104, WorldState,  Both,         Ordered, 144) \
    X(CastEnd,       105, WorldState,  Both,         Ordered, 144) \
    X(ProjectileEnd, 106, WorldState,  Both,         Ordered, 144) \
    X(CastImpact,    107, PassStream,  HostToClient, Ordered, 148) \
    X(CarAim,        108, WorldState,  Both,         State,   151) \
    X(CarFire,       109, WorldState,  Both,         Ordered, 151) \
    X(CarDrive,      110, WorldState,  Both,         State,   152) \
    X(CarUse,        111, Interaction, ClientToHost, Ordered, 153) \
    X(CarUseAnswer, 112, Interaction, HostToClient, Ordered, 153) \
    X(CastHit,       113, Interaction, ClientToHost, Ordered, 154) \
    X(GrenadeStart,  120, WorldState,  Both,         Ordered, 155) \
    X(GrenadeLaunch, 121, WorldState,  Both,         Ordered, 155) \
    X(GrenadeStick,  122, WorldState,  Both,         Ordered, 155) \
    X(GrenadeExplode,123, WorldState,  Both,         Ordered, 155) \
    X(GrenadeEnd,    124, WorldState,  Both,         Ordered, 155) \
    X(GrenadeAnswer, 125, Interaction, HostToClient, Ordered, 160) \
    X(PhysicsFlight, 126, WorldState,  HostToClient, State,   168) \
    X(PhysicsRest,   127, WorldState,  HostToClient, Ordered, 168) \
    X(EquipEvents,   128, WorldState,  HostToClient, Ordered, 170) \
    X(EquipAsk,      129, Interaction, ClientToHost, Ordered, 170) \
    X(StatusPut,     130, PassStream,  HostToClient, Ordered, 187) \
    X(AiOutputs,     131, WorldState,  HostToClient, Ordered, 189) \
    X(PlayerName,    132, Session,     Both,         Ordered, 204) \
    X(Roster,        133, Session,     HostToClient, Ordered, 229) \
    X(HostLoading,   134, Session,     HostToClient, Ordered, 236) \
    X(ShotAims,      135, WorldState,  Both,         State,   247) \
    X(MenuPartnerInput, 136, Session,  ClientToHost, Ordered, 248) \
    X(MenuTalents,   137, Session,     HostToClient, Ordered, 248) \
    X(MenuPointer,   138, Session,     HostToClient, Ordered, 252) \
    X(HostOptions,   139, Session,     HostToClient, Ordered, 255)

enum class MsgType : uint8_t {
#define MECOOP_MSG_ENUM(kind, id, ...) kind = id,
    MECOOP_MESSAGES(MECOOP_MSG_ENUM)
#undef MECOOP_MSG_ENUM
};

struct Row {
    MsgType type;
    char const* name;
    MsgClass cls;
    Direction dir;
    Channel channel;
    uint16_t since;
};

inline constexpr Row kRows[] = {
#define MECOOP_MSG_ROW(kind, id, cls, dir, channel, since) {MsgType::kind, #kind, MsgClass::cls, Direction::dir, Channel::channel, since},
    MECOOP_MESSAGES(MECOOP_MSG_ROW)
#undef MECOOP_MSG_ROW
};
constexpr size_t kKinds = sizeof kRows / sizeof kRows[0];

template <class M> struct KindOf;
#define MECOOP_MSG_KIND(kind, ...)                        \
    template <> struct KindOf<kind> {                     \
        static constexpr MsgType type = MsgType::kind;    \
    };
MECOOP_MESSAGES(MECOOP_MSG_KIND)
#undef MECOOP_MSG_KIND

struct RowIndex {
    uint8_t of[256] = {};
};
constexpr RowIndex MakeRowIndex() {
    RowIndex r;
    for (size_t i = 0; i < kKinds; ++i) r.of[static_cast<uint8_t>(kRows[i].type)] = static_cast<uint8_t>(i + 1);
    return r;
}
inline constexpr RowIndex kRowIndex = MakeRowIndex();

constexpr Row const* RowOf(uint8_t id) {
    return kRowIndex.of[id] ? &kRows[kRowIndex.of[id] - 1] : nullptr;
}
template <class M> constexpr Row const& RowOf() {
    return kRows[kRowIndex.of[static_cast<uint8_t>(KindOf<M>::type)] - 1];
}

consteval bool IdsUnique() {
    bool seen[256] = {};
    for (Row const& r : kRows) {
        uint8_t id = static_cast<uint8_t>(r.type);
        if (id == 0 || seen[id]) return false;
        seen[id] = true;
    }
    return true;
}
consteval bool SinceValid() {
    for (Row const& r : kRows)
        if (r.since == 0 || r.since > kVersion) return false;
    return true;
}
consteval bool UnreliableOnlySnapshots() {
    for (Row const& r : kRows)
        if ((r.channel == Channel::State) !=
            (r.type == MsgType::Snapshot || r.type == MsgType::ClientSnapshot || r.type == MsgType::Heartbeat || r.type == MsgType::HackState ||
             r.type == MsgType::CarAim || r.type == MsgType::CarDrive || r.type == MsgType::PhysicsFlight || r.type == MsgType::ShotAims))
            return false;
    return true;
}
static_assert(IdsUnique(), "message ids are 1-255 and unique");
static_assert(SinceValid(), "a kind's since is a protocol version up to kVersion");
static_assert(UnreliableOnlySnapshots(), "only Snapshot, ClientSnapshot, Heartbeat, HackState, CarAim, CarDrive, PhysicsFlight and ShotAims go on the unreliable channel");

constexpr uint8_t kEnvelopeVersion = 1;
constexpr size_t kEnvelopeHeader = 2;

template <class M> bool Decode(uint8_t const* p, size_t n, M& m, wire::Failure& why, wire::RefDecoder* refs = nullptr) {
    wire::Reader r(p, n);
    r.SetRefs(refs);
    Fields(r, m);
    if (r.Finish()) return true;
    why = r.failure();
    return false;
}

template <class M> bool EncodePacket(M const& m, uint8_t world, std::vector<uint8_t>& out, wire::Failure& why, wire::RefEncoder* refs = nullptr) {
    Row const& row = RowOf<M>();
    M& fields = const_cast<M&>(m);
    size_t capacity = Reliable(row.channel) ? kReliableCapacity : kUnreliableBudget;
    if (refs) {
        wire::Writer payload(capacity);
        payload.SetRefs(refs);
        Fields(payload, fields);
        if (!payload.ok()) return why = payload.failure(), false;
        wire::Writer w(capacity);
        w.reserve(kEnvelopeHeader + 1 + wire::VarintSize(payload.size()) + payload.size());
        w.U8(kEnvelopeVersion, "envelope version");
        w.U8(world, "world");
        w.U8(static_cast<uint8_t>(row.type), "kind");
        w.Varint(payload.size(), "length");
        w.Raw(payload.bytes().data(), payload.size(), "payload");
        if (!w.ok()) return why = w.failure(), false;
        out = std::move(w.bytes());
        return true;
    }
    wire::Sizer sizer;
    Fields(sizer, fields);
    wire::Writer w(capacity);
    w.reserve(kEnvelopeHeader + 1 + wire::VarintSize(sizer.size()) + sizer.size());
    w.U8(kEnvelopeVersion, "envelope version");
    w.U8(world, "world");
    w.U8(static_cast<uint8_t>(row.type), "kind");
    w.Varint(sizer.size(), "length");
    size_t start = w.size();
    Fields(w, fields);
    if (w.ok() && w.size() - start != sizer.size()) {
        why = {wire::Fail::LeftOver, "length", 0};
        return false;
    }
    if (!w.ok()) {
        why = w.failure();
        if (why.offset >= start) why.offset -= start;
        return false;
    }
    out = std::move(w.bytes());
    return true;
}

class EnvelopeReader {
public:
    EnvelopeReader(uint8_t const* data, size_t size) : data_(data), size_(size), pos_(kEnvelopeHeader) {}
    bool HeaderOk() const { return size_ >= kEnvelopeHeader && data_[0] == kEnvelopeVersion; }
    uint8_t Version() const { return size_ ? data_[0] : 0; }
    uint8_t World() const { return size_ >= kEnvelopeHeader ? data_[1] : 0; }
    enum class Next { Message, End, Broken };
    Next Read(uint8_t& kind, uint8_t const*& payload, size_t& length) {
        if (!HeaderOk() || pos_ >= size_) return Next::End;
        kind = data_[pos_];
        wire::Reader r(data_ + pos_ + 1, size_ - pos_ - 1);
        uint64_t n = 0;
        r.Varint(n, "length");
        if (!r.ok() || n > r.remaining()) {
            pos_ = size_;
            return Next::Broken;
        }
        payload = data_ + pos_ + 1 + r.offset();
        length = static_cast<size_t>(n);
        pos_ += 1 + r.offset() + length;
        return Next::Message;
    }
    size_t Offset() const { return pos_; }

private:
    uint8_t const* data_;
    size_t size_;
    size_t pos_;
};

constexpr uint16_t kConnectMagic = 0x4D43;
constexpr uint32_t ConnectData() {
    return uint32_t{kConnectMagic} << 16 | kVersion;
}
constexpr bool OurConnect(uint32_t data) {
    return data == ConnectData();
}
enum class DisconnectReason : uint16_t {
    End = 0,
    Protocol = 1,
    Format = 2,
    Resync = 3,
    HostLoad = 4,
    Repeat = 5,
    GameStopped = 6,
    Crashed = 7,
    Dropped = 8,
    StoryEnd = 9,
};
constexpr uint32_t DisconnectData(DisconnectReason r) {
    return uint32_t(r) << 16 | kVersion;
}
constexpr uint32_t ConnectDataOf(uint16_t protocol) {
    return uint32_t{kConnectMagic} << 16 | protocol;
}

constexpr uint16_t kFirstIntroProtocol = 174;
constexpr uint8_t kIntroMarker = 0xFF;
constexpr size_t kIntroHeader = 12;
static_assert(kEnvelopeVersion != kIntroMarker, "an envelope's version byte never reads as the intro's marker");
static_assert(kVersion >= kFirstIntroProtocol, "this release sends and reads the intro");

struct Intro {
    uint16_t protocol = 0;
    uint64_t buildId = 0;
    std::string release;
};

constexpr bool IntroExpected(uint32_t connectData) {
    return connectData >> 16 == kConnectMagic && (connectData & 0xffff) >= kFirstIntroProtocol;
}

inline bool IsIntro(uint8_t const* data, size_t size) {
    return size >= 1 && data[0] == kIntroMarker;
}

inline std::vector<uint8_t> EncodeIntro(Intro const& in) {
    size_t const n = in.release.size() < 255 ? in.release.size() : 255;
    std::vector<uint8_t> out(kIntroHeader + n);
    out[0] = kIntroMarker;
    for (unsigned i = 0; i < 2; ++i) out[1 + i] = static_cast<uint8_t>(in.protocol >> (8 * i));
    for (unsigned i = 0; i < 8; ++i) out[3 + i] = static_cast<uint8_t>(in.buildId >> (8 * i));
    out[11] = static_cast<uint8_t>(n);
    for (size_t i = 0; i < n; ++i) out[kIntroHeader + i] = static_cast<uint8_t>(in.release[i]);
    return out;
}

inline bool DecodeIntro(uint8_t const* data, size_t size, Intro& out) {
    if (!IsIntro(data, size) || size < kIntroHeader || size < kIntroHeader + data[11]) return false;
    out.protocol = static_cast<uint16_t>(data[1] | data[2] << 8);
    out.buildId = 0;
    for (unsigned i = 0; i < 8; ++i) out.buildId |= uint64_t{data[3 + i]} << (8 * i);
    out.release.assign(reinterpret_cast<char const*>(data + kIntroHeader), data[11]);
    return true;
}

}
