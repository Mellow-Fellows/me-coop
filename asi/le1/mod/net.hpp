// Copyright © 2026 Konstantin Köppe and Dominik König (Mellow Fellows) and contributors (see CONTRIBUTORS)
// SPDX-License-Identifier: LicenseRef-MellowFellows-Noncommercial-1.0
// See LICENSE.md.
#pragma once

#include "core/session/handshake.hpp"
#include "core/lockstep/game.hpp"
#include "core/session/lobby.hpp"
#include "core/session/way_out.hpp"

#include <functional>
#include <string>
#include <variant>

#include "common/module_api.hpp"
#include "common/protocol.hpp"
#include <vector>

typedef struct _ENetHost ENetHost;
namespace notice {
struct Words;
}

class AActor;
class ABioArtPlaceable;
class UBioInventory;
class ABioWeapon;
class ABioGrenade;
class ABioTriggerStream;
class AController;
class APlayerController;
class APawn;
class ABioPlayerController;
class UObject;
class USequenceObject;
class UFunction;
struct FFrame;

namespace net {

constexpr int kSnapshotIntervalMs = 33;

bool StartHost(bool anyInterface = false, uint16_t port = mecoop::proto::kDefaultPort);

mecoop::session::StartError LastStartError();

using RefusedJoin = mecoop::handshake::RefusedJoin;

mecoop::session::LobbyInfo Lobby();
bool SendMenu(mecoop::proto::MenuStart const& m);
bool SendMenu(mecoop::proto::MenuInput const& m);
bool SendMenu(mecoop::proto::MenuCareer const& m);
bool SendMenu(mecoop::proto::MenuTalents const& m);
bool SendMenu(mecoop::proto::MenuPointer const& m);
void HostCareerStartArrived();
bool SendMenu(mecoop::proto::MenuPartnerInput const& m);
bool SendScreenRequest(mecoop::proto::ScreenRequest const& m);
bool SendScreenAnswer(mecoop::proto::ScreenAnswer const& m);
int RequestSlot();
bool SendMenuSound(mecoop::proto::MenuSound const& m);
bool SendOwnName();
bool SendAgree(mecoop::proto::Agree const& m);
bool SendAgreeState(mecoop::proto::AgreeState const& m);
bool PartnerInOurWorld();
bool PlayerInOurWorld(int slot);
std::vector<APawn*> PlayersCompanions();
APawn* OurPlayedCompanion();
void SendTaskKey(uint32_t interaction, uint8_t button);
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
void SetTestUseOff(bool on);
void SetTestBleedOutStays(bool on);
void SetTestSaveCharacterUnblocked(bool on);
void SetTestPossessFail(bool on);
void SetTestLoseParting(bool on);
void SetTestCut(bool on);
void SetTestLoadFail(bool on);
void SetTestNoTravel(bool on);
void SetTestNoPawn(bool on);
void SetTestWaitStep(unsigned ms);
void SetTestStartWait(unsigned seconds);
void SetTestSignsLimit(unsigned seconds);
void SetTestStartDelay(unsigned ms);
void SetTestModVersion(std::string const& text);
void SetTestProtocol(unsigned protocol);
void SetTestGame(unsigned game);
void SetTestGameProtocol(unsigned protocol);
void JoinFromHostSave(char const* why);
void SetTestRed(unsigned checks);
void SetTestCoverRefused(unsigned applies);
void SetTestPauseSkip(unsigned n);
void SetTestNoClear(unsigned n);
void BeginOurPossess();
void EndOurPossess();
void SetTestKnockNoEnd(bool on);
void SetTestKnockNoStay(bool on);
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
void PauseReportNow(int* playersOnly, int* sentPaused);
bool WorldIsLive();
bool SendHack(mecoop::proto::HackOpen const& m);
bool SendHack(mecoop::proto::HackStart const& m);
bool SendHack(mecoop::proto::HackState const& m);
bool SendHack(mecoop::proto::HackEnd const& m);
bool SendHack(mecoop::proto::HackClose const& m);
bool SendHack(mecoop::proto::HackHover const& m);
bool PlayingOurCompanion();
enum class PersonUse {
    Nothing,
    TooFar,
    NoCompanion,
    Talk,
};
PersonUse OurUseOnPerson(ABioPlayerController* pc, AActor* selection);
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
void ForEachSyncedPawn(std::function<void(uint32_t id, APawn* pawn)> const& fn);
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
bool StampKnockdown(mecoop::proto::Knockdown const& m, std::vector<uint64_t> const& running);
bool HitKnockedDown(uint64_t serial);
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
bool ConnectionNotice(notice::Words* words);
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
void ControlsNow(char const* why);
bool ScriptOverride(UObject* self, FFrame* stack, void* result);
void AimNode(UObject* node, bool after);

void OnProcessEvent(UObject* self, UFunction* function);

bool OnConversation(UObject* conversation, UObject* owner, UObject* target, MECoopConversationPhase phase, bool started);
void OnSquadLoop(MECoopSquadLoop loop, UObject* conversation, bool before);
UObject* ConversationTarget(UObject* conversation, UObject* owner, UObject* target);
UObject* OnPlayerVariable(UObject* variable, UObject* value);
bool OnSequenceUpdate(UObject* sequence, float deltaSeconds, uint32_t depth, MECoopSequenceUpdateFn* original, uint32_t* done);
void HostStepStarts(USequenceOp* op);
void HostStepStarted(USequenceOp* op);
bool LoadingMovieUp();

void Tick();
void FrameStart();
void OnLoadGame(wchar_t const* file);
void OnLoadGameReturn(wchar_t const* file, int result);
void OnMapLoad(FURL const* url, bool after, bool loaded);
void OnMapLoadEntry(FURL const* url);

void OnActorHidden(UObject* actor, bool hidden);
bool InHostsTable(AActor* actor);
uint32_t QuietActorId(AActor* actor);
std::string PlaceKeyOf(AActor* actor, std::string const& ref);
bool AllowDestroy(UObject* actor, uintptr_t callerRva);
bool WorldHereFor(uint8_t world);

APawn* OtherPlayersCompanion();
struct OtherPlayer {
    int slot = 0;
    mecoop::proto::PartnerActivity activity = mecoop::proto::PartnerActivity::None;
    APawn* companion = nullptr;
};
bool OtherPlayerPlaying(OtherPlayer* out);
int PartnerSlot();
bool ProfileOption(int option, int* value);
void HostPageOptions(mecoop::proto::MenuStart* m);
void ClientPageOptions(mecoop::proto::MenuStart const& m);
void ClientChosenOptions(mecoop::proto::MenuStart const& m);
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
char const* StartScreenEnds();
bool Hosting(int* free = nullptr);
mecoop::wayout::Held HeldNow();
void LeaveWhileHeld();
int SessionPlayers();
bool IsHost();
bool HostPartnerInOurWorld();
bool HostLootToPending(UBioInventory* loot, char const* what);
void HostOweHackLoot(ABioArtPlaceable* object, uint32_t interaction, int slot);
void HandOverForSeat();
void HostActorRemoved(AActor* actor);
bool AllowResurrect(UObject* pawn, uintptr_t callerRva);

bool HostPlaceableState(mecoop::proto::PlaceableState const& m);
bool OurMissionHackOpened();

bool OnProfileSave(int argument);

void GameStopped(char const* why);
void GameCrashed();
void GameExit();
void FlushNow();

}
