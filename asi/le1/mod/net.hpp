// Copyright © 2026 Konstantin Köppe and Dominik König (Mellow Fellows) and contributors (see CONTRIBUTORS)
// SPDX-License-Identifier: LicenseRef-MellowFellows-Noncommercial-1.0
// See LICENSE.md.
#pragma once

#include <functional>
#include <string>
#include <variant>

#include "common/module_api.hpp"
#include "common/protocol.hpp"
#include <vector>

typedef struct _ENetHost ENetHost;

class AActor;
class ABioArtPlaceable;
class UBioInventory;
class ABioWeapon;
class ABioGrenade;
class ABioTriggerStream;
class AController;
class APlayerController;
class APawn;
class UObject;
class USequenceObject;
class UFunction;
struct FFrame;

namespace net {

constexpr int kSnapshotIntervalMs = 33;

bool StartHost(bool anyInterface = false, uint16_t port = mecoop::proto::kDefaultPort);

enum class StartError : unsigned char {
    None,
    LoaderOld,
    UnsupportedBuild,
    HooksMissing,
    BadAddress,
    NoSocket,
};
StartError LastStartError();

struct RefusedJoin {
    enum class Kind : unsigned char { None, Release, GameVersion, UnsupportedBuild, SessionFull } kind = Kind::None;
    std::string theirs, ours;
    std::string name;
    std::string theirVersion;
    bool theirsOlder = false;
    int order = 0;
};

struct LobbyInfo {
    bool hosting = false, joining = false;
    bool partner = false;
    int players = 0;
    int admitted = 1;
    bool waitingForLoad = false;
    bool waitingForSave = false;
    int pingMs = -1;
    struct Player {
        int slot = 0;
        std::wstring name;
        int pingMs = -1;
    };
    std::vector<Player> others;
    unsigned short port = 0;
    enum class Link { Connecting, Connected, Accepted, Refused, NoAnswer, Lost } link = Link::Connecting;
    RefusedJoin refused;
    std::string address;
    bool byCode = false;
};
LobbyInfo Lobby();
bool SendMenu(mecoop::proto::MenuStart const& m);
bool SendMenu(mecoop::proto::MenuInput const& m);
bool SendMenu(mecoop::proto::MenuCareer const& m);
bool SendMenu(mecoop::proto::MenuTalents const& m);
bool SendMenu(mecoop::proto::MenuPointer const& m);
void HostCareerStartArrived();
bool SendMenu(mecoop::proto::MenuPartnerInput const& m);
bool SendPathQuery(mecoop::proto::PathQuery const& m);
bool SendScreenRequest(mecoop::proto::ScreenRequest const& m);
bool SendScreenAnswer(mecoop::proto::ScreenAnswer const& m);
int RequestSlot();
bool SendMenuSound(mecoop::proto::MenuSound const& m);
bool SendOwnName();
bool SendAgree(mecoop::proto::Agree const& m);
bool SendAgreeState(mecoop::proto::AgreeState const& m);
uint32_t HostConversationRun();
bool PartnerInOurWorld();
bool PartnerResyncHeld();
bool PlayerInOurWorld(int slot);
bool PlayerFollowsCreation(int slot);
uint32_t PlayerWorldTag(int slot, uint8_t world);
uint32_t PlayerEnteredTag(int slot);
bool PlayerResyncHeld(int slot);
std::wstring SlotName(int slot);
bool SlotInHostWorld(int slot);
void CareerStart();
constexpr int kNoCompanion = -1;
bool StartJoin(std::string const& hostAddress, int squadIndex, std::string const& character = {},
               mecoop::proto::JoinStart start = mecoop::proto::JoinStart::HostSave, uint16_t port = mecoop::proto::kDefaultPort,
               ENetHost* via = nullptr);
ENetHost* OpenJoinHost(uint16_t port = 0);
void CloseJoinHost(ENetHost* host);
std::string CodeRelease();
uint16_t CodeProtocol();
std::string RememberedCompanion();
void Resync();
void SetPossession(bool (*possessPawn)(APawn* pawn), bool (*release)(APawn* ours));
void SetHookInstaller(std::string (*install)());
bool InStoryMode();
bool SpawnDefaultAi(APawn* pawn);
AController* FreeAi(APawn* pawn);
void OnResurrect(UObject* pawn);
void Stop();
void StoryEndTravel(std::string const& area);
bool DesignerNoSave();
void TestVanish();
void TestFormat();
void SetConditions(int latencyMs, int lossPercent);
void SetReceiveConditions(std::string const& args);
void SetTestUseOff(bool on);
void SetTestBleedOutStays(bool on);
void SetTestSaveCharacterUnblocked(bool on);
void SetTestPossessFail(bool on);
void SetTestCut(bool on);
void SetTestLoadFail(bool on);
void SetTestNoTravel(bool on);
void SetTestNoPawn(bool on);
void SetTestStartDelay(unsigned ms);
void SetTestModVersion(std::string const& text);
void SetTestProtocol(unsigned protocol);
void JoinFromHostSave(char const* why);
void SetTestRed(unsigned checks);
void SetTestCoverRefused(unsigned applies);
void SetTestPauseSkip(unsigned n);
void SetTestNoClear(unsigned n);
void BeginOurPossess();
void EndOurPossess();
void SetTestNoBase(uint32_t id);
void SetTestKeepAis(bool on, bool released = false);
void SetSceneHold(unsigned frames);
void SetOrderedHold(unsigned ms);
void SetCheckDump(bool on);
void SetCheckEvery(int ms);
void SetCopiesForced(int forced);
void LogStats();
void LogAnim(std::string const& arg);
void LogActors();
void LogLatent(std::string const& running = {});

void RequestForcedMove();

bool RemotePaused();
bool RemotePausedByPauser();
bool PartnerPaused();
bool PartnerPausedByPanel(char const* panel);
bool HackLinkUp();
uint32_t OurWorldNumber();
void PauseReportNow(int* playersOnly, int* sentPaused);
bool WorldIsLive();
bool SendHack(mecoop::proto::HackOpen const& m);
bool SendHack(mecoop::proto::HackStart const& m);
bool SendHack(mecoop::proto::HackState const& m);
bool SendHack(mecoop::proto::HackEnd const& m);
bool SendHack(mecoop::proto::HackClose const& m);
bool SendHack(mecoop::proto::HackHover const& m);
bool PlayingOurCompanion();
void CoverStandUp(APawn* pawn);
bool PawnIsDead(APawn* pawn);
bool InHostsWorld();
bool ProgressionApplying();
void HostProgressionCompare();
bool InPlayerSquad(APawn* pawn);
bool IsSquadInventory(UObject* inventory);
void HostNotices(std::vector<mecoop::proto::ProgressionNotice>&& notices, char const* call);
bool InPlotSetter();
constexpr int kPlayerSlots = 2;
constexpr int kFirstPlayer = 1;
int SlotsByJoinOrder(int (&out)[kPlayerSlots]);
bool SlotConnected(int slot);
APawn* PartnersCompanion(int slot);
int PlayerSlotOf(APawn* pawn);
mecoop::proto::PartnerActivity PartnerActivity(int slot);
bool SendCarAim(mecoop::proto::CarAim const& m);
bool SendCarFire(mecoop::proto::CarFire const& m);
bool SendCarDrive(mecoop::proto::CarDrive const& m);
bool SendCarUse(mecoop::proto::CarUse const& m);
bool SendPhysics(mecoop::proto::PhysicsFlight const& m);
bool SendPhysics(mecoop::proto::PhysicsRest const& m);
bool PartnerTakesPhysics();
bool SendAiOutputs(mecoop::proto::AiOutputs const& m);
bool PartnerTakesAiOutputs();
APawn* ClientGrantedCompanion();
void HostForEachSyncedPawn(std::function<void(uint32_t id, APawn* pawn)> const& fn);
uint32_t LevelActorKey(AActor* actor);
bool SendCarUseAnswer(mecoop::proto::CarUseAnswer const& m, int slot);
int FirstPlayerSlot();
AActor* HostCarById(uint32_t id);
uint32_t CarId(AActor* actor);
bool DriveClockMs(uint32_t* ms);
bool PartnerBodyAge(uint32_t stampMs, double* beyond, double* oneWay);
bool SendCast(mecoop::proto::CastStart const& m);
bool SendCast(mecoop::proto::CastRelease const& m);
bool SendCast(mecoop::proto::CastEnd const& m);
bool SendCast(mecoop::proto::ProjectileEnd const& m);
bool SendCast(mecoop::proto::CastHit const& m);
bool StampCastImpact(mecoop::proto::CastImpact const& m);
bool StampStatus(mecoop::proto::StatusPut const& m);
bool SendGrenade(mecoop::proto::GrenadeStart const& m);
bool SendGrenade(mecoop::proto::GrenadeLaunch const& m);
bool SendGrenade(mecoop::proto::GrenadeStick const& m);
bool SendGrenade(mecoop::proto::GrenadeExplode const& m);
bool SendGrenade(mecoop::proto::GrenadeEnd const& m);
bool SendGrenade(mecoop::proto::GrenadeAnswer const& m);
bool SendCastToOwner(mecoop::proto::CastEnd const& m);
bool SendCastToOwner(mecoop::proto::ProjectileEnd const& m);
bool RelayCast(mecoop::proto::CastStart const& m);
bool RelayCast(mecoop::proto::CastRelease const& m);
bool RelayCast(mecoop::proto::CastEnd const& m);
bool RelayCast(mecoop::proto::ProjectileEnd const& m);
bool RelayGrenade(mecoop::proto::GrenadeStart const& m);
bool RelayGrenade(mecoop::proto::GrenadeLaunch const& m);
bool RelayGrenade(mecoop::proto::GrenadeStick const& m);
bool RelayGrenade(mecoop::proto::GrenadeExplode const& m);
bool RelayGrenade(mecoop::proto::GrenadeEnd const& m);
bool KeyOwnerSends(uint32_t key);
UObject* ResolveRef(mecoop::proto::ObjectRef const& ref);
void DescribeActorRef(AActor* actor, mecoop::proto::ObjectRef& ref);
void DescribeObjectRef(UObject* object, mecoop::proto::ObjectRef& ref);
bool DescribeItemRef(APawn* holder, UObject* item, mecoop::proto::ObjectRef& ref);
bool DescribeControllerRef(UObject* controller, mecoop::proto::ObjectRef& ref);
bool PartnerDrives(APawn* pawn);
bool ShotAimOf(APawn* pawn, mecoop::proto::ShotAim* out);
uint32_t ShotTargetIdOf(AActor* actor);
AActor* ShotWeaponOfPawn(APawn* pawn);
APawn* PartnerDrivenPawn(int slot);
enum class PartnerBlock { None, NoCompanion, Scene, Saving, GameOver };
PartnerBlock PartnerActionBlock(int slot);
uint32_t PartnersCompanionId(int slot);
std::string KnockdownState(APawn* pawn);
bool PartnerTakesCompanion(int slot);
std::string PartnerCharacter(int slot);
void ChooseCompanion(int slot, std::string const& tag, bool marked);
bool PartnerPauseNotice(std::wstring* heading, std::wstring* line, bool* away);
double RelayedCountdownUntilMs();
bool CatchUpNotice(std::wstring* heading, std::wstring* line, std::wstring* hint);
struct ConnectionWords {
    std::wstring heading, line, hint;
    char const* icon = "link";
    bool important = false;
    double countdownUntilMs = 0;
};
bool ConnectionNotice(ConnectionWords* words);
char const* CloseOurMenu(char const* why);
bool PartnerMenuOpen();
std::wstring PartnerPageNotice(char const* panel, int slot);
uint8_t RosterPage(int slot);
std::string SaveSystemBusy();
bool LoadWaiting();
bool AwaitingHostSave();
bool InScene();
bool InTalkOrCutscene();
bool Spectating();
bool HostPlayersWatching(std::wstring* heading);
std::wstring HackWatchersHeading();

void OnFrameEnd();

bool SyncLine(std::string* text, unsigned char rgb[3]);
void Status(MECoopModStatus& status);

std::vector<std::string> StatusLines();
std::string PartnerFrameRates();

std::string Install();
void Uninstall();
void PlotAudit(std::string const& arg);
void PlotGet(std::string const& arg);
void SyncItems(std::function<void(std::string const&)> const& line);
void ExistsCommand(std::string const& arg);
void OnScriptCall(UObject* self, FFrame* stack);
void OnScriptReturn(UObject* self, FFrame* stack);
int WeaponPlaceOf(APawn* holder, AActor const* weapon);
ABioWeapon* WeaponAtPlace(APawn* holder, uint8_t place);
bool ReadWeaponHeat(AActor* weapon, mecoop::proto::WeaponHeat& out);
void WriteWeaponHeat(AActor* weapon, mecoop::proto::WeaponHeat const& in);
ABioGrenade* GrenadeOf(APawn* holder);
UObject* WeaponDamageAtPlace(APawn* holder, uint8_t place);
UObject* PortArmsLeader(UObject* pawn, UObject* leader);
void FollowHostClear(char const* where);
void ControlsNow(char const* why);
struct InputKept {
    APlayerController* pc = nullptr;
    unsigned char move = 0, look = 0, shareMove = 0, shareLook = 0;
};
InputKept KeepInput();
void PutBackInput(InputKept const& k);
bool ScriptOverride(UObject* self, FFrame* stack, void* result);
void AimNode(UObject* node, bool after);

void OnProcessEvent(UObject* self, UFunction* function);

bool OnConversation(UObject* conversation, UObject* owner, UObject* target, MECoopConversationPhase phase, bool started);
void OnSquadLoop(MECoopSquadLoop loop, UObject* conversation, bool before);
UObject* ConversationTarget(UObject* conversation, UObject* owner, UObject* target);
UObject* OnPlayerVariable(UObject* variable, UObject* value);
bool OnSequenceUpdate(UObject* sequence, float deltaSeconds, uint32_t depth, MECoopSequenceUpdateFn* original, uint32_t* done);
void AdmitSequence(UObject* sequence);

void Tick();
void FrameStart();
void OnLoadGame(wchar_t const* file);
void OnLoadGameReturn(wchar_t const* file, int result);
void LevelStatesOwed();
void OnMapLoad(FURL const* url, bool after, bool loaded);
void OnMapLoadEntry(FURL const* url);
char const* CauseText(mecoop::proto::WorldCause cause);

uint32_t HostActorId(AActor* actor);
void NoteNamedInNativeSpawn(AActor* actor);
bool HostDestroyBegun(AActor* actor);
void HostSendActorPath(uint64_t hash, std::string const& path);
void HostScanSynced();
void OnKismetSpawn(AActor* actor);
bool HitKilled(AActor* target, bool wasDestroyed = false);
bool ReplayingHostHit();
void AfterUnitHits();
void ApplyHostHit(AActor* target, mecoop::record::Hit const& hit, char const* why);
void OnActorHidden(UObject* actor, bool hidden);
void BeginHostCall();
void EndHostCall();
uint32_t ClientActorId(AActor* actor);
bool InHostsTable(AActor* actor);
uint32_t QuietActorId(AActor* actor);
std::string PlaceKeyOf(AActor* actor, std::string const& ref);
AActor* ClientSyncedActor(uint32_t id);
bool AllowDestroy(UObject* actor, uintptr_t callerRva);
struct OwnRemovalScope {
    explicit OwnRemovalScope(AActor* actor);
    ~OwnRemovalScope();
    OwnRemovalScope(OwnRemovalScope const&) = delete;
    OwnRemovalScope& operator=(OwnRemovalScope const&) = delete;
};
AActor* ClientSyncedNamed(uint32_t id);
void HeldLevelUnloadAsked(std::string const& package);
void LevelDeathsEnd(std::string const& package);
bool PawnInListNow(std::string const& path);
std::string ClientLevelActorPath(uint32_t id);
bool WorldHereFor(uint8_t world);
ABioTriggerStream* CurrentStreamTrigger();
bool OpHooksCover(USequenceObject* object);

bool ClientInSession();
int OwnSlot();
APawn* OtherPlayersCompanion();
struct OtherPlayer {
    int slot = 0;
    mecoop::proto::PartnerActivity activity = mecoop::proto::PartnerActivity::None;
    APawn* companion = nullptr;
};
bool OtherPlayerPlaying(OtherPlayer* out);
int PartnerSlot();
bool ProfileOption(int option, int* value);
bool ImpactEventsAt(bool item, UObject* object, UObject* target);
enum class EquipCall { First, ItemOld, BehaviorOld, ItemNew, BehaviorNew };
bool EquipEventsAt(EquipCall call, UObject* self, UObject* target, bool making);
void SetPlayersAdmitted(int players);
void SetTestHostWait(unsigned seconds);
void SetTestNoEquipReplay(bool on);
bool ClientSettled();
struct PartnerHack {
    int slot = 0;
    uint32_t interaction = 0;
    bool paused = false, mission = false;
    ABioArtPlaceable* object = nullptr;
    UObject* step = nullptr;
};
bool HostPartnerHack(PartnerHack* out);
bool HostPlayerHack(int slot, PartnerHack* out);
void HostHoldPartnerHack(int slot);
void HostCancelPartnerHack(int slot, char const* why, bool consequence);
bool ClientOwnHackForm(uint32_t* interaction, bool* paused, bool* mission);
bool ClientHackClosed(uint32_t interaction);
bool HostWithPartner();
bool Hosting(int* free = nullptr);
int SessionPlayers();
bool IsHost();
bool HostPartnerInOurWorld();
bool HostLootToPending(UBioInventory* loot, char const* what);
void HostOweHackLoot(ABioArtPlaceable* object, uint32_t interaction, int slot);
void HandOverForSeat();
void ApplyHostPlot(int kind, int index, uint32_t raw, bool evaluateAchievement);
void ApplyHostSquad(uint32_t id, UObject* squad, bool member);
void ApplyHostCollision(uint32_t id, uint8_t bits);
void HostActorRemoved(AActor* actor);
bool ClientPawnHasSquad(uint32_t id);
bool AllowResurrect(UObject* pawn, uintptr_t callerRva);
UObject* MakeOwnedSquad(uint32_t id, uint64_t nameHash, char const* className = nullptr);
UObject* MakeHackedSquad(UObject* source);
AController* OurCompanionForm(APawn** companion = nullptr);
UObject* OurPlayerSquad();
void BeginDrivenUnit();
void EndDrivenUnit();
void AfterReplayedPass(uint32_t pass);
bool StepHeld(UObject* op);

struct Effect {
    std::variant<mecoop::proto::ActorAnnounce, mecoop::proto::ActorGone, mecoop::proto::ForcedMove, mecoop::proto::SpectateState,
                 mecoop::proto::ActorDead, mecoop::proto::ConvStart, mecoop::proto::SyncDone,
                 mecoop::proto::ActorDestroyed, mecoop::proto::ActorRevived, mecoop::proto::GameOver,
                 mecoop::proto::StateCheck, mecoop::proto::ScriptDetail, mecoop::proto::ScriptFix, mecoop::proto::PlotState,
                 mecoop::proto::PlaceableState, mecoop::proto::GameOptions, mecoop::proto::CompanionReleased, mecoop::proto::Progression,
                 mecoop::proto::ControlOffer, mecoop::proto::ActorSpawned, mecoop::proto::ActorPath,
                 mecoop::proto::CastImpact, mecoop::proto::StatusPut, mecoop::proto::Damage>
        message;
    uint8_t world = 0;
};
void ApplyEffect(Effect const& effect);
void HostPassStarts();
bool HostPlaceableState(mecoop::proto::PlaceableState const& m);
void ApplyHostTrigger(ABioTriggerStream* trigger, int32_t hostState);
void TraceMismatch(uint32_t pass, uint64_t place);
void Diverged(char const* why, uint64_t place = 0);
bool OurMissionHackOpened();
bool DivergedHere(char const* why);
void AfterReplay();
bool ClientLoading();
bool OurWorldLive();
bool ClientAtStartPoint();
void OnPaired(uint8_t hostWorld);

bool OnProfileSave(int argument);

void GameStopped(char const* why);
void GameCrashed();
void GameExit();
void FlushNow();
void HostBlocksOnLoad(uint32_t pass);

}
