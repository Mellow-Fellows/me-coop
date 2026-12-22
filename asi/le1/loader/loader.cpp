// Copyright © 2026 Konstantin Köppe and Dominik König (Mellow Fellows) and contributors (see CONTRIBUTORS)
// SPDX-License-Identifier: LicenseRef-MellowFellows-Noncommercial-1.0
// See LICENSE.md.
#include <windows.h>
#include <tlhelp32.h>
#include <intrin.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <initializer_list>
#include <iterator>
#include <map>
#include <string>
#include <utility>
#include <vector>

#include "LESDK/Headers.hpp"
#include "SPI.h"
#include "common/engine.hpp"
#include "common/log.hpp"
#include "common/module_api.hpp"
#include "log_writer.hpp"

SPI_PLUGINSIDE_SUPPORT(L"MECoopLoader", L"me-coop", L"0.1.0", SPI_GAME_LE1, SPI_VERSION_ANY);
SPI_PLUGINSIDE_POSTLOAD;
SPI_PLUGINSIDE_ASYNCATTACH;

using namespace mecoop;

namespace {

struct Module {
    std::wstring name;
    FILETIME writeTime{};
    HMODULE handle = nullptr;
    std::wstring loadedPath;
    MECoopModuleUnloadFn* unload = nullptr;
    MECoopModuleProcessEventFn* processEvent = nullptr;
    MECoopModuleProcessInternalFn* processInternal = nullptr;
    MECoopModuleScriptOverrideFn* scriptOverride = nullptr;
    MECoopModuleProcessInternalEndFn* processInternalEnd = nullptr;
    MECoopModuleActivateEventFn* activateEvent = nullptr;
    MECoopModuleConversationFn* conversation = nullptr;
    MECoopModuleConversationTargetFn* conversationTarget = nullptr;
    MECoopModulePlayerVariableFn* playerVariable = nullptr;
    MECoopModuleFindByTagFn* findByTag = nullptr;
    MECoopModuleRandomVariableFn* randomVariable = nullptr;
    MECoopModuleRandFn* rand = nullptr;
    MECoopModuleAimNodeFn* aimNode = nullptr;
    MECoopModuleClientTickFn* clientTick = nullptr;
    MECoopModuleFrameEndFn* frameEnd = nullptr;
    MECoopModuleLoadGameFn* loadGame = nullptr;
    MECoopModuleLoadingMovieFn* loadingMovie = nullptr;
    MECoopModuleMovieEventFn* movieEvent = nullptr;
    MECoopModuleClipEventFn* clipEvent = nullptr;
    MECoopModuleSequenceUpdateFn* sequenceUpdate = nullptr;
    MECoopModuleMapLoadFn* mapLoad = nullptr;
    MECoopModuleLevelVisibilityFn* levelVisibility = nullptr;
    MECoopModuleGarbageCollectFn* garbageCollect = nullptr;
    MECoopModuleAllowCollectFn* allowCollect = nullptr;
    MECoopModuleInPlaceLoadFn* inPlaceLoad = nullptr;
    MECoopModuleResurrectFn* resurrect = nullptr;
    MECoopModuleAllowResurrectFn* allowResurrect = nullptr;
    MECoopModuleConversationTestFn* conversationTest = nullptr;
    MECoopModuleStartCheckFn* startCheck = nullptr;
    MECoopModulePortArmsLeaderFn* portArmsLeader = nullptr;
    MECoopModuleSquadLoopFn* squadLoop = nullptr;
    MECoopModuleProfileSaveFn* profileSave = nullptr;
    MECoopModuleActorHiddenFn* actorHidden = nullptr;
    MECoopModuleLoadGameReturnFn* loadGameReturn = nullptr;
    MECoopModuleGrenadeTargetFn* grenadeTarget = nullptr;
    MECoopModulePropertyAddFn* propertyAdd = nullptr;
    MECoopModuleAllowDestroyFn* allowDestroy = nullptr;
    MECoopModuleGameStoppedFn* gameStopped = nullptr;
    MECoopModuleGameExitFn* gameExit = nullptr;
    bool seen = false;
    bool loadFailed = false;
};

ISharedProxyInterface* g_spi = nullptr;
ProcessEventFn* g_processEventOrig = nullptr;
ProcessInternalFn* g_processInternalOrig = nullptr;
std::wstring g_modulesDir;
std::wstring g_loadedDir;
std::vector<Module> g_modules;
extern "C" IMAGE_DOS_HEADER __ImageBase;
unsigned g_generation = 0;
int g_depth = 0;

using ActivateEventFn = void(UObject* self, UObject* originator, UObject* instigator, void* indices, unsigned long pushTop,
                             unsigned long fromQueued);
ActivateEventFn* g_activateEventOrig = nullptr;
constexpr uintptr_t kActivateEventRva = 0x510f30;
MECoopSequenceUpdateFn* g_sequenceUpdateOrig = nullptr;
constexpr uintptr_t kSequenceUpdateRva = 0x547ac0;
uint32_t g_sequenceDepth = 0;
using StartConversationFn = unsigned(UObject* self, UObject* conversation, UObject* owner, UObject* target);
StartConversationFn* g_startConversationOrig = nullptr;
using EndConversationFn = void(UObject* self);
EndConversationFn* g_endConversationOrig = nullptr;
using PlayerVariableFn = UObject**(UObject* self, int index);
PlayerVariableFn* g_playerVariableOrig = nullptr;
using RandomVariableFn = void*(UObject* self);
RandomVariableFn* g_randomIntOrig = nullptr;
RandomVariableFn* g_randomFloatOrig = nullptr;
using TickAnimFn = void(UObject* self, float deltaSeconds, float totalWeight);
TickAnimFn* g_aimNodeTickOrig = nullptr;
using ClientTickFn = void(UObject* self, float deltaSeconds);
ClientTickFn* g_clientTickOrig = nullptr;
using EngineTickFn = void(UObject* self, float deltaSeconds);
EngineTickFn* g_engineTickOrig = nullptr;
using LoadMapFn = unsigned(UObject* self, FURL const* url, UObject* pending, void* error);
LoadMapFn* g_loadMapOrig = nullptr;
constexpr uintptr_t kClientTickRva = 0x9914a0, kEngineTickRva = 0x3ca090, kLoadMapRva = 0x3c44d0;
constexpr uintptr_t kFrameClientTickReturnRva = 0x3ca193;
bool g_frameHooksTried = false;
using LoadGameFn = int(UObject* saveGame, wchar_t const* file, int device, unsigned flags);
LoadGameFn* g_loadGameOrig = nullptr;
constexpr uintptr_t kLoadGameRva = 0xadafa0, kLoadGameCallRva = 0x3a3998;
using PlayLoadingMovieFn = unsigned(UObject* manager, void const* levelName);
PlayLoadingMovieFn* g_playLoadingMovieOrig = nullptr;
constexpr uintptr_t kPlayLoadingMovieRva = 0xcb7310;
constexpr uintptr_t kPlayLoadingMovieCallRvas[] = {0x3c5452, 0xaee04c, 0xb95fd6};
using MovieHandleEventFn = unsigned(void* movie, void const* event);
MovieHandleEventFn* g_movieHandleEventOrig = nullptr;
constexpr uintptr_t kMovieVtableRva = 0x144d808, kMovieHandleEventSlot = 0x180, kMovieHandleEventRva = 0xe15d20;
using ClipEventFn = bool(void* character, uint32_t const* eventId);
ClipEventFn* g_clipEventOrig = nullptr;
constexpr uintptr_t kClipEventRva = 0xe02e30, kClipEventSlotRvas[] = {0x144d330, 0x144fdc0, 0x1452948}, kClipEventNameCallRva = 0xe02f7d,
                    kEventNameRva = 0xdf9490;
bool g_clipEventHooked = false;
using GetTimeSecondsFn = float(UObject* world);
GetTimeSecondsFn* g_getTimeSecondsOrig = nullptr;
constexpr uintptr_t kGetTimeSecondsRva = 0x617b40;
constexpr uintptr_t kKismetClockReturnRvas[] = {0x510f68, 0x516e74, 0x51adb2, 0x521798, 0x5217c1, 0x5477c7};
uintptr_t g_kismetClockSites[std::size(kKismetClockReturnRvas)] = {};
using AddToWorldFn = uintptr_t(uintptr_t world, uintptr_t level, uintptr_t offset, uintptr_t noTimeLimit, uintptr_t timeSpent);
using RemoveFromWorldFn = uintptr_t(uintptr_t world, uintptr_t level, uintptr_t a3, uintptr_t a4);
AddToWorldFn* g_addToWorldOrig = nullptr;
RemoveFromWorldFn* g_removeFromWorldOrig = nullptr;
constexpr uintptr_t kAddToWorldRva = 0x611a40, kRemoveFromWorldRva = 0x61c5b0;
constexpr uintptr_t kAddToWorldCallRvas[] = {0x621c54, 0x621c7c}, kRemoveFromWorldCallRvas[] = {0x6217cf, 0x621f87};
using CollectGarbageFn = uintptr_t(uintptr_t keepFlags, uintptr_t fullPurge, uintptr_t a3, uintptr_t a4);
CollectGarbageFn* g_collectGarbageOrig = nullptr;
using LoadPackageFn = uintptr_t(uintptr_t outer, wchar_t const* package, uintptr_t flags);
LoadPackageFn* g_loadPackageOrig = nullptr;
using ResurrectFn = uintptr_t(UObject* pawn, float percent, uint32_t instantaneous);
using ConversationTestFn = uintptr_t(UObject* conversation, int32_t isEntry, int32_t index);
ConversationTestFn* g_conversationTestOrig = nullptr;
constexpr uintptr_t kConversationTestRva = 0xc7d830;
constexpr uintptr_t kConversationTestCallRvas[] = {0xc86e23, 0xc7f3b0, 0xc7c8c2, 0xc7d24f};
using ReleaseActiveFn = uintptr_t(UObject* behavior);
ReleaseActiveFn* g_releaseActiveOrig = nullptr;
constexpr uintptr_t kReleaseActiveRva = 0xbfbca0;
constexpr uintptr_t kStartCheckCallRva = 0xc96bb7, kStartCheckReturnRva = 0xc96bbd;
constexpr uintptr_t kReleaseActiveVtableRvas[] = {0x1251e50, 0x1252420, 0x1252b90};
using PortArmsUpdateFn = void(UObject* pawn, float deltaSeconds);
using SquadLeaderFn = UObject*(UObject* squad);
PortArmsUpdateFn* g_portArmsUpdateOrig = nullptr;
SquadLeaderFn* g_squadLeaderBaseOrig = nullptr;
SquadLeaderFn* g_squadLeaderPlayerOrig = nullptr;
UObject* g_portArmsPawn = nullptr;
constexpr uintptr_t kPortArmsUpdateRva = 0xaa30e0, kPortArmsCallRva = 0xaa0d90, kPortArmsJumpRva = 0xc56f3b;
constexpr uintptr_t kPortArmsLeaderCallRva = 0xaa34e5, kPortArmsLeaderReturnRva = 0xaa34eb;
constexpr uintptr_t kSquadLeaderBaseRva = 0x9db580, kSquadLeaderPlayerRva = 0xabbaf0;
constexpr uintptr_t kSquadLeaderBaseSlotRvas[] = {0x1255fc0, 0x1289188}, kSquadLeaderPlayerSlotRva = 0x12569c0;
ResurrectFn* g_resurrectOrig = nullptr;
using SquadStateLoopFn = uintptr_t(UObject* controller, uint32_t state);
SquadStateLoopFn* g_squadStateLoopOrig = nullptr;
using SquadConversationLoopFn = uintptr_t(UObject* conversation);
SquadConversationLoopFn* g_squadConversationLoopOrig = nullptr;

using ProfileSaveFn = int(void* self, int argument);
ProfileSaveFn* g_profileSaveOrig = nullptr;
constexpr uintptr_t kResurrectRva = 0xa9fa50;
constexpr uintptr_t kResurrectCallRvas[] = {0xb94f9d, 0xab7f80, 0xac0a9b};
constexpr uintptr_t kSquadStateLoopRva = 0xc760e0;
constexpr uintptr_t kSquadStateLoopCallRvas[] = {0xbac857, 0xc820a2};
constexpr uintptr_t kSquadStateLoopStepReturnRva = 0xbac85c;
constexpr uintptr_t kSquadConversationLoopRva = 0xc85470;
constexpr uintptr_t kSquadConversationLoopCallRvas[] = {0xc7e980, 0xc7e1bc};
constexpr uintptr_t kSquadConversationLoopEndReturnRva = 0xc7e985;
constexpr uintptr_t kProfileSaveRva = 0xa08eb0;
constexpr uintptr_t kProfileSaveCallRvas[] = {0xa8c9b8, 0xa8b004};
constexpr uintptr_t kCollectGarbageRva = 0x172820, kCollectGarbagePeriodicCallRva = 0x414e13;
constexpr uintptr_t kLoadPackageRva = 0x166650, kLoadPackageInPlaceCallRva = 0x621510, kLoadPackageInPlaceReturnRva = 0x621515;
std::atomic<bool> g_kismetClockOn{false};
float g_kismetClock = 0;
bool g_nativeHooksTried = false;
ULONGLONG g_nextScan = 0;

std::atomic<bool> g_movieSkipBlock{false};
std::atomic<uint32_t> g_movieSkipsBlocked{0}, g_movieSkipsPassed{0};

void Unload(Module& m) {
    if (!m.handle) return;
    g_kismetClockOn.store(false, std::memory_order_relaxed);
    g_movieSkipBlock.store(false, std::memory_order_relaxed);
    if (m.unload) m.unload();
    FreeLibrary(m.handle);
    DeleteFileW(m.loadedPath.c_str());
    Log("unloaded %s", ToUtf8(m.name).c_str());
    m.handle = nullptr;
    m.unload = nullptr;
    m.processEvent = nullptr;
    m.processInternal = nullptr;
    m.scriptOverride = nullptr;
    m.processInternalEnd = nullptr;
    m.activateEvent = nullptr;
    m.conversation = nullptr;
    m.conversationTarget = nullptr;
    m.playerVariable = nullptr;
    m.findByTag = nullptr;
    m.randomVariable = nullptr;
    m.rand = nullptr;
    m.aimNode = nullptr;
    m.clientTick = nullptr;
    m.frameEnd = nullptr;
    m.loadGame = nullptr;
    m.loadingMovie = nullptr;
    m.movieEvent = nullptr;
    m.clipEvent = nullptr;
    m.sequenceUpdate = nullptr;
    m.mapLoad = nullptr;
    m.levelVisibility = nullptr;
    m.garbageCollect = nullptr;
    m.allowCollect = nullptr;
    m.inPlaceLoad = nullptr;
    m.resurrect = nullptr;
    m.squadLoop = nullptr;
    m.profileSave = nullptr;
    m.allowResurrect = nullptr;
    m.conversationTest = nullptr;
    m.startCheck = nullptr;
    m.portArmsLeader = nullptr;
    m.actorHidden = nullptr;
    m.loadGameReturn = nullptr;
    m.grenadeTarget = nullptr;
    m.propertyAdd = nullptr;
    m.allowDestroy = nullptr;
    m.gameStopped = nullptr;
    m.gameExit = nullptr;
}

void Load(Module& m) {
    std::wstring src = g_modulesDir + m.name;
    m.loadedPath = g_loadedDir + std::to_wstring(++g_generation) + L"_" + m.name;
    if (!CopyFileW(src.c_str(), m.loadedPath.c_str(), FALSE)) {
        Log("load %s: copy failed (%lu)", ToUtf8(m.name).c_str(), GetLastError());
        return;
    }
    HMODULE h = LoadLibraryW(m.loadedPath.c_str());
    if (!h) {
        Log("load %s: LoadLibrary failed (%lu)", ToUtf8(m.name).c_str(), GetLastError());
        DeleteFileW(m.loadedPath.c_str());
        return;
    }
    auto* load = reinterpret_cast<MECoopModuleLoadFn*>(GetProcAddress(h, MECOOP_MODULE_LOAD));
    auto* unload = reinterpret_cast<MECoopModuleUnloadFn*>(GetProcAddress(h, MECOOP_MODULE_UNLOAD));
    auto* processEvent = reinterpret_cast<MECoopModuleProcessEventFn*>(GetProcAddress(h, MECOOP_MODULE_PROCESSEVENT));
    auto* processInternal =
        reinterpret_cast<MECoopModuleProcessInternalFn*>(GetProcAddress(h, MECOOP_MODULE_PROCESSINTERNAL));
    auto* activateEvent = reinterpret_cast<MECoopModuleActivateEventFn*>(GetProcAddress(h, MECOOP_MODULE_ACTIVATEEVENT));
    auto* scriptOverride = reinterpret_cast<MECoopModuleScriptOverrideFn*>(GetProcAddress(h, MECOOP_MODULE_SCRIPTOVERRIDE));
    auto* processInternalEnd =
        reinterpret_cast<MECoopModuleProcessInternalEndFn*>(GetProcAddress(h, MECOOP_MODULE_PROCESSINTERNALEND));
    auto* conversation = reinterpret_cast<MECoopModuleConversationFn*>(GetProcAddress(h, MECOOP_MODULE_CONVERSATION));
    auto* conversationTarget =
        reinterpret_cast<MECoopModuleConversationTargetFn*>(GetProcAddress(h, MECOOP_MODULE_CONVERSATIONTARGET));
    auto* playerVariable =
        reinterpret_cast<MECoopModulePlayerVariableFn*>(GetProcAddress(h, MECOOP_MODULE_PLAYERVARIABLE));
    auto* findByTag = reinterpret_cast<MECoopModuleFindByTagFn*>(GetProcAddress(h, MECOOP_MODULE_FINDBYTAG));
    auto* randomVariable =
        reinterpret_cast<MECoopModuleRandomVariableFn*>(GetProcAddress(h, MECOOP_MODULE_RANDOMVARIABLE));
    auto* rand = reinterpret_cast<MECoopModuleRandFn*>(GetProcAddress(h, MECOOP_MODULE_RAND));
    auto* aimNode = reinterpret_cast<MECoopModuleAimNodeFn*>(GetProcAddress(h, MECOOP_MODULE_AIMNODE));
    auto* clientTick = reinterpret_cast<MECoopModuleClientTickFn*>(GetProcAddress(h, MECOOP_MODULE_CLIENTTICK));
    auto* frameEnd = reinterpret_cast<MECoopModuleFrameEndFn*>(GetProcAddress(h, MECOOP_MODULE_FRAMEEND));
    auto* loadGame = reinterpret_cast<MECoopModuleLoadGameFn*>(GetProcAddress(h, MECOOP_MODULE_LOADGAME));
    auto* loadingMovie = reinterpret_cast<MECoopModuleLoadingMovieFn*>(GetProcAddress(h, MECOOP_MODULE_LOADINGMOVIE));
    auto* movieEvent = reinterpret_cast<MECoopModuleMovieEventFn*>(GetProcAddress(h, MECOOP_MODULE_MOVIEEVENT));
    auto* clipEvent = reinterpret_cast<MECoopModuleClipEventFn*>(GetProcAddress(h, MECOOP_MODULE_CLIPEVENT));
    auto* sequenceUpdate = reinterpret_cast<MECoopModuleSequenceUpdateFn*>(GetProcAddress(h, MECOOP_MODULE_SEQUENCEUPDATE));
    auto* mapLoad = reinterpret_cast<MECoopModuleMapLoadFn*>(GetProcAddress(h, MECOOP_MODULE_MAPLOAD));
    auto* levelVisibility = reinterpret_cast<MECoopModuleLevelVisibilityFn*>(GetProcAddress(h, MECOOP_MODULE_LEVELVISIBILITY));
    auto* garbageCollect = reinterpret_cast<MECoopModuleGarbageCollectFn*>(GetProcAddress(h, MECOOP_MODULE_GARBAGECOLLECT));
    auto* allowCollect = reinterpret_cast<MECoopModuleAllowCollectFn*>(GetProcAddress(h, MECOOP_MODULE_ALLOWCOLLECT));
    auto* inPlaceLoad = reinterpret_cast<MECoopModuleInPlaceLoadFn*>(GetProcAddress(h, MECOOP_MODULE_INPLACELOAD));
    auto* resurrect = reinterpret_cast<MECoopModuleResurrectFn*>(GetProcAddress(h, MECOOP_MODULE_RESURRECT));
    auto* allowResurrect = reinterpret_cast<MECoopModuleAllowResurrectFn*>(GetProcAddress(h, MECOOP_MODULE_ALLOWRESURRECT));
    auto* conversationTest = reinterpret_cast<MECoopModuleConversationTestFn*>(GetProcAddress(h, MECOOP_MODULE_CONVERSATIONTEST));
    auto* startCheck = reinterpret_cast<MECoopModuleStartCheckFn*>(GetProcAddress(h, MECOOP_MODULE_STARTCHECK));
    auto* portArmsLeader = reinterpret_cast<MECoopModulePortArmsLeaderFn*>(GetProcAddress(h, MECOOP_MODULE_PORTARMSLEADER));
    auto* squadLoop = reinterpret_cast<MECoopModuleSquadLoopFn*>(GetProcAddress(h, MECOOP_MODULE_SQUADLOOP));
    auto* profileSave = reinterpret_cast<MECoopModuleProfileSaveFn*>(GetProcAddress(h, MECOOP_MODULE_PROFILESAVE));
    auto* actorHidden = reinterpret_cast<MECoopModuleActorHiddenFn*>(GetProcAddress(h, MECOOP_MODULE_ACTORHIDDEN));
    auto* loadGameReturn = reinterpret_cast<MECoopModuleLoadGameReturnFn*>(GetProcAddress(h, MECOOP_MODULE_LOADGAMERETURN));
    auto* grenadeTarget = reinterpret_cast<MECoopModuleGrenadeTargetFn*>(GetProcAddress(h, MECOOP_MODULE_GRENADETARGET));
    auto* propertyAdd = reinterpret_cast<MECoopModulePropertyAddFn*>(GetProcAddress(h, MECOOP_MODULE_PROPERTYADD));
    auto* allowDestroy = reinterpret_cast<MECoopModuleAllowDestroyFn*>(GetProcAddress(h, MECOOP_MODULE_ALLOWDESTROY));
    auto* gameStopped = reinterpret_cast<MECoopModuleGameStoppedFn*>(GetProcAddress(h, MECOOP_MODULE_GAMESTOPPED));
    auto* gameExit = reinterpret_cast<MECoopModuleGameExitFn*>(GetProcAddress(h, MECOOP_MODULE_GAMEEXIT));
    if (!load || !unload) {
        Log("load %s: missing %s/%s exports", ToUtf8(m.name).c_str(), MECOOP_MODULE_LOAD, MECOOP_MODULE_UNLOAD);
        FreeLibrary(h);
        DeleteFileW(m.loadedPath.c_str());
        return;
    }
    if (!load(g_spi)) {
        Log("load %s: module Load returned false", ToUtf8(m.name).c_str());
        FreeLibrary(h);
        DeleteFileW(m.loadedPath.c_str());
        return;
    }
    m.handle = h;
    m.unload = unload;
    m.processEvent = processEvent;
    m.processInternal = processInternal;
    m.scriptOverride = scriptOverride;
    m.processInternalEnd = processInternalEnd;
    m.activateEvent = activateEvent;
    m.conversation = conversation;
    m.conversationTarget = conversationTarget;
    m.playerVariable = playerVariable;
    m.findByTag = findByTag;
    m.randomVariable = randomVariable;
    m.rand = rand;
    m.aimNode = aimNode;
    m.clientTick = clientTick;
    m.frameEnd = frameEnd;
    m.loadGame = loadGame;
    m.loadingMovie = loadingMovie;
    m.movieEvent = movieEvent;
    m.clipEvent = clipEvent;
    m.sequenceUpdate = sequenceUpdate;
    m.mapLoad = mapLoad;
    m.levelVisibility = levelVisibility;
    m.garbageCollect = garbageCollect;
    m.allowCollect = allowCollect;
    m.inPlaceLoad = inPlaceLoad;
    m.resurrect = resurrect;
    m.allowResurrect = allowResurrect;
    m.conversationTest = conversationTest;
    m.startCheck = startCheck;
    m.portArmsLeader = portArmsLeader;
    m.squadLoop = squadLoop;
    m.profileSave = profileSave;
    m.actorHidden = actorHidden;
    m.loadGameReturn = loadGameReturn;
    m.grenadeTarget = grenadeTarget;
    m.propertyAdd = propertyAdd;
    m.allowDestroy = allowDestroy;
    m.gameStopped = gameStopped;
    m.gameExit = gameExit;
    Log("loaded %s (generation %u)", ToUtf8(m.name).c_str(), g_generation);
}

void ScanModules() {
    for (Module& m : g_modules) m.seen = false;

    WIN32_FIND_DATAW fd;
    HANDLE find = FindFirstFileW((g_modulesDir + L"*.dll").c_str(), &fd);
    if (find != INVALID_HANDLE_VALUE) {
        do {
            if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) continue;
            std::wstring name = fd.cFileName;
            Module* m = nullptr;
            for (Module& existing : g_modules)
                if (_wcsicmp(existing.name.c_str(), name.c_str()) == 0) m = &existing;
            if (!m) {
                m = &g_modules.emplace_back();
                m->name = name;
            }
            m->seen = true;
            bool const changed = CompareFileTime(&m->writeTime, &fd.ftLastWriteTime) != 0;
            if ((!m->handle && !m->loadFailed) || changed) {
                if (m->handle) Log("reloading %s", ToUtf8(name).c_str());
                Unload(*m);
                m->writeTime = fd.ftLastWriteTime;
                Load(*m);
                m->loadFailed = !m->handle;
                if (m->loadFailed) Log("load %s: failed; tried again when its file changes", ToUtf8(name).c_str());
            }
        } while (FindNextFileW(find, &fd));
        FindClose(find);
    }

    for (Module& m : g_modules)
        if (!m.seen) {
            if (m.handle) Unload(m);
            m.loadFailed = false;
        }
}

void ActivateEventHook(UObject* self, UObject* originator, UObject* instigator, void* indices, unsigned long pushTop,
                       unsigned long fromQueued) {
    ++g_depth;
    bool allow = true;
    for (size_t i = 0; i < g_modules.size(); ++i)
        if (g_modules[i].activateEvent && !g_modules[i].activateEvent(self, originator, instigator, indices, pushTop != 0, fromQueued != 0))
            allow = false;
    if (allow) g_activateEventOrig(self, originator, instigator, indices, pushTop, fromQueued);
    --g_depth;
}

uint32_t SequenceUpdateHook(UObject* self, float deltaSeconds) {
    ++g_depth;
    uint32_t depth = g_sequenceDepth++;
    uint32_t done = 0;
    bool handled = false;
    for (size_t i = 0; i < g_modules.size() && !handled; ++i)
        handled = g_modules[i].sequenceUpdate && g_modules[i].sequenceUpdate(self, deltaSeconds, depth, g_sequenceUpdateOrig, &done);
    if (!handled) done = g_sequenceUpdateOrig(self, deltaSeconds);
    --g_sequenceDepth;
    --g_depth;
    return done;
}

bool NotifyConversation(UObject* world, UObject* conversation, UObject* owner, UObject* target, MECoopConversationPhase phase) {
    bool allow = true;
    for (size_t i = 0; i < g_modules.size(); ++i)
        if (g_modules[i].conversation && !g_modules[i].conversation(world, conversation, owner, target, phase)) allow = false;
    return allow;
}

unsigned StartConversationHook(UObject* self, UObject* conversation, UObject* owner, UObject* target) {
    ++g_depth;
    for (size_t i = 0; i < g_modules.size(); ++i)
        if (g_modules[i].conversationTarget) target = g_modules[i].conversationTarget(self, conversation, owner, target);
    unsigned started = 0;
    if (NotifyConversation(self, conversation, owner, target, MECoopConversationPhase::BeforeStart)) {
        started = g_startConversationOrig(self, conversation, owner, target);
        NotifyConversation(self, conversation, owner, target, MECoopConversationPhase::AfterStart);
    }
    --g_depth;
    return started;
}

void EndConversationHook(UObject* self) {
    ++g_depth;
    if (NotifyConversation(self, nullptr, nullptr, nullptr, MECoopConversationPhase::BeforeEnd)) {
        g_endConversationOrig(self);
        NotifyConversation(self, nullptr, nullptr, nullptr, MECoopConversationPhase::AfterEnd);
    }
    --g_depth;
}

std::map<std::pair<void const*, int>, UObject*> g_playerSlots;

using FindByTagFn = UObject**(UObject* self, int index);
FindByTagFn* g_findByTagOrig = nullptr;
FindByTagFn* g_findByTagListOrig = nullptr;
UObject** ReadFindByTag(FindByTagFn* original, UObject* self, int index) {
    ++g_depth;
    UObject** ref = nullptr;
    bool answered = false;
    for (size_t i = 0; i < g_modules.size() && !answered; ++i)
        if (g_modules[i].findByTag) answered = g_modules[i].findByTag(self, index, &ref);
    if (!answered) {
        ref = original(self, index);
        for (size_t i = 0; i < g_modules.size(); ++i)
            if (g_modules[i].findByTag) g_modules[i].findByTag(self, index, nullptr);
    }
    --g_depth;
    return ref;
}
UObject** FindByTagHook(UObject* self, int index) {
    return ReadFindByTag(g_findByTagOrig, self, index);
}
UObject** FindByTagListHook(UObject* self, int index) {
    return ReadFindByTag(g_findByTagListOrig, self, index);
}

UObject** PlayerVariableHook(UObject* self, int index) {
    ++g_depth;
    UObject** ref = g_playerVariableOrig(self, index);
    if (ref && *ref) {
        UObject* value = *ref;
        for (size_t i = 0; i < g_modules.size(); ++i)
            if (g_modules[i].playerVariable) value = g_modules[i].playerVariable(self, value);
        if (value != *ref) {
            ref = &g_playerSlots[{self, static_cast<int>(index)}];
            *ref = value;
        }
    }
    --g_depth;
    return ref;
}

void* RandomVariable(RandomVariableFn* original, UObject* self) {
    ++g_depth;
    void* value = original(self);
    if (value)
        for (size_t i = 0; i < g_modules.size(); ++i)
            if (g_modules[i].randomVariable) g_modules[i].randomVariable(self, value);
    --g_depth;
    return value;
}
void* RandomIntHook(UObject* self) { return RandomVariable(g_randomIntOrig, self); }

void* RandomFloatHook(UObject* self) { return RandomVariable(g_randomFloatOrig, self); }

uint32_t g_hooks = 0;

using RandFn = int (*)();
RandFn g_randOrig = nullptr;
DWORD g_gameThread = 0;
uintptr_t g_imageBase = 0;

int RandHook() {
    if (GetCurrentThreadId() == g_gameThread) {
        uintptr_t site = reinterpret_cast<uintptr_t>(__builtin_return_address(0)) - g_imageBase;
        int value;
        ++g_depth;
        for (size_t i = 0; i < g_modules.size(); ++i)
            if (g_modules[i].rand && g_modules[i].rand(site, &value)) return --g_depth, value;
        --g_depth;
    }
    return g_randOrig();
}

void** RandSlot() {
    HMODULE crt = GetModuleHandleW(L"ucrtbase.dll");
    void* rand = crt ? reinterpret_cast<void*>(GetProcAddress(crt, "rand")) : nullptr;
    if (!rand) return nullptr;
    auto* base = reinterpret_cast<BYTE*>(GetModuleHandleW(nullptr));
    auto* nt = reinterpret_cast<IMAGE_NT_HEADERS64*>(base + reinterpret_cast<IMAGE_DOS_HEADER*>(base)->e_lfanew);
    BYTE* end = base + nt->OptionalHeader.SizeOfImage;
    void** found = nullptr;
    unsigned hits = 0;
    MEMORY_BASIC_INFORMATION mbi;
    for (BYTE* at = base; at < end && VirtualQuery(at, &mbi, sizeof mbi); at = static_cast<BYTE*>(mbi.BaseAddress) + mbi.RegionSize) {
        DWORD p = mbi.Protect & 0xff;
        bool readable = p == PAGE_READONLY || p == PAGE_READWRITE || p == PAGE_WRITECOPY || p == PAGE_EXECUTE_READ ||
                        p == PAGE_EXECUTE_READWRITE || p == PAGE_EXECUTE_WRITECOPY;
        if (mbi.State != MEM_COMMIT || !readable || (mbi.Protect & PAGE_GUARD)) continue;
        auto* words = static_cast<void**>(mbi.BaseAddress);
        size_t count = std::min<size_t>(mbi.RegionSize, end - static_cast<BYTE*>(mbi.BaseAddress)) / sizeof(void*);
        for (size_t i = 0; i < count; ++i)
            if (words[i] == rand) found = &words[i], ++hits;
    }
    if (hits != 1) {
        Log("MECoopLoader_Rand: ucrtbase!rand's address is in %u places of the image (expected 1)", hits);
        return nullptr;
    }
    Log("MECoopLoader_Rand: ucrtbase!rand's slot at rva 0x%llx", static_cast<unsigned long long>(reinterpret_cast<BYTE*>(found) - base));
    return found;
}

void HookRand() {
    if (g_randOrig) return;
    g_imageBase = reinterpret_cast<uintptr_t>(GetModuleHandleW(nullptr));
    void** slot = RandSlot();
    if (!slot) return Log("MECoopLoader_Rand: WARNING no slot of rand found; not hooked");
    DWORD old;
    if (!VirtualProtect(slot, sizeof *slot, PAGE_READWRITE, &old)) return Log("MECoopLoader_Rand: WARNING the import slot can't be written");
    g_randOrig = reinterpret_cast<RandFn>(*slot);
    *slot = reinterpret_cast<void*>(&RandHook);
    VirtualProtect(slot, sizeof *slot, old, &old);
    g_hooks |= MECOOP_HOOK_RAND;
    Log("MECoopLoader_Rand: the import slot answered by the modules on the game thread");
}

void AimNodeTickHook(UObject* self, float deltaSeconds, float totalWeight) {
    ++g_depth;
    for (size_t i = 0; i < g_modules.size(); ++i)
        if (g_modules[i].aimNode) g_modules[i].aimNode(self, false);
    g_aimNodeTickOrig(self, deltaSeconds, totalWeight);
    for (size_t i = 0; i < g_modules.size(); ++i)
        if (g_modules[i].aimNode) g_modules[i].aimNode(self, true);
    --g_depth;
}

uintptr_t g_nestedCaller = 0;
unsigned g_nestedCalls = 0;
LARGE_INTEGER g_nestedSince{};
int g_engineTickNesting = 0;
bool g_frameClientTickDone = false;

std::atomic<uint64_t> g_ticks{0};
std::atomic<uint64_t> g_frameTicks{0};
constexpr ULONGLONG kFrameStartStallMs = 30000;
DWORD g_gameThreadId = 0;
DWORD g_watchdogThreadId = 0;

void DescribeCode(uint64_t address, char* out, size_t size) {
    HMODULE module = nullptr;
    char name[MAX_PATH] = "?";
    if (GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT, reinterpret_cast<LPCSTR>(address),
                           &module) &&
        module) {
        GetModuleFileNameA(module, name, sizeof name);
        char const* base = strrchr(name, '\\');
        snprintf(out, size, "%s+0x%llx", base ? base + 1 : name, static_cast<unsigned long long>(address - reinterpret_cast<uint64_t>(module)));
    } else {
        snprintf(out, size, "0x%llx", static_cast<unsigned long long>(address));
    }
}

bool InImage(void const* module, uint64_t address) {
    if (!module) return false;
    auto const* base = static_cast<BYTE const*>(module);
    auto const* nt = reinterpret_cast<IMAGE_NT_HEADERS64 const*>(base + reinterpret_cast<IMAGE_DOS_HEADER const*>(base)->e_lfanew);
    return address >= reinterpret_cast<uint64_t>(base) && address < reinterpret_cast<uint64_t>(base) + nt->OptionalHeader.SizeOfImage;
}

bool OurCode(uint64_t address) {
    if (InImage(&__ImageBase, address)) return true;
    for (Module const& m : g_modules)
        if (InImage(m.handle, address)) return true;
    return false;
}

constexpr size_t kStackCopyBytes = 128 * 1024;
constexpr int kMaxThreads = 128, kMaxStackFrames = 24, kFramesPerLine = 4;
constexpr size_t kStackSlack = 4096;
alignas(16) uint8_t g_stackCopy[kStackCopyBytes + kStackSlack];

struct StackCopy {
    uint8_t* buffer = nullptr;
    uint64_t from = 0;
    size_t bytes = 0;
    uint64_t Begin() const { return reinterpret_cast<uint64_t>(buffer); }
    bool Original(uint64_t v) const { return v >= from && v < from + bytes; }
    bool Copied(uint64_t v) const { return v >= Begin() && v < Begin() + bytes; }
    void Rebase(DWORD64& r) const {
        if (Original(r)) r = r - from + Begin();
    }
    void RebaseAll(CONTEXT& c) const {
        for (DWORD64* r : {&c.Rsp, &c.Rbp, &c.Rbx, &c.Rsi, &c.Rdi, &c.R12, &c.R13, &c.R14, &c.R15}) Rebase(*r);
    }
    void Take(uint64_t rsp, size_t limit) {
        from = 0, bytes = 0;
        MEMORY_BASIC_INFORMATION mbi;
        auto* sp = reinterpret_cast<BYTE const*>(rsp);
        if (VirtualQuery(sp, &mbi, sizeof mbi) && mbi.State == MEM_COMMIT) {
            size_t left = static_cast<size_t>(static_cast<BYTE const*>(mbi.BaseAddress) + mbi.RegionSize - sp);
            from = rsp, bytes = std::min(limit, left) & ~size_t{7};
            memcpy(buffer, sp, bytes);
        }
        memset(buffer + bytes, 0, limit + kStackSlack - bytes);
    }
};

bool IsCode(uint64_t v) {
    MEMORY_BASIC_INFORMATION mbi;
    return v >= 0x10000 && VirtualQuery(reinterpret_cast<void*>(v), &mbi, sizeof mbi) && mbi.State == MEM_COMMIT &&
           (mbi.Protect & (PAGE_EXECUTE | PAGE_EXECUTE_READ | PAGE_EXECUTE_READWRITE | PAGE_EXECUTE_WRITECOPY));
}

int UnwindOnCopy(CONTEXT* c, bool topFrame) {
    __try {
        DWORD64 base = 0;
        PRUNTIME_FUNCTION function = RtlLookupFunctionEntry(topFrame ? c->Rip : c->Rip - 1, &base, nullptr);
        if (!function) {
            if (!topFrame) return 1;
            c->Rip = *reinterpret_cast<DWORD64 const*>(c->Rsp);
            c->Rsp += 8;
            return 0;
        }
        void* handlerData = nullptr;
        DWORD64 establisher = 0;
        RtlVirtualUnwind(UNW_FLAG_NHANDLER, base, c->Rip, function, c, &handlerData, &establisher, nullptr);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return 2;
    }
    return 0;
}

struct Walk {
    uint64_t frames[kMaxStackFrames];
    int count = 0, walked = 0, scanned = 0;
    char const* end = "the frame limit";
    bool Ours() const {
        for (int j = 0; j <= walked && j < count; ++j)
            if (OurCode(frames[j])) return true;
        return false;
    }
};

Walk WalkCopy(CONTEXT c, StackCopy const& stack) {
    Walk w;
    w.frames[w.count++] = c.Rip;
    stack.RebaseAll(c);
    for (;;) {
        if (w.count == kMaxStackFrames) break;
        if (!stack.Copied(c.Rsp)) {
            w.end = c.Rsp == stack.Begin() + stack.bytes ? "the stack's bottom" : "the stack copy's end";
            break;
        }
        DWORD64 const below = c.Rsp;
        int const step = UnwindOnCopy(&c, w.count == 1);
        if (step == 1) {
            w.end = nullptr;
            break;
        }
        if (step == 2) {
            w.end = "the unwind faulted";
            break;
        }
        stack.RebaseAll(c);
        if (c.Rsp > stack.Begin() + stack.bytes) {
            w.end = "the stack copy's end";
            break;
        }
        if (!c.Rip) {
            w.end = "the stack's bottom";
            break;
        }
        if (c.Rsp <= below) {
            w.end = "the stack doesn't move";
            break;
        }
        w.frames[w.count++] = c.Rip;
        ++w.walked;
    }
    if (!w.end) {
        w.end = "no unwind data, then a scan";
        if (stack.Copied(c.Rsp)) {
            auto const* word = reinterpret_cast<uint64_t const*>(c.Rsp);
            auto const* last = reinterpret_cast<uint64_t const*>(stack.buffer + stack.bytes);
            for (; word < last && w.count < kMaxStackFrames; ++word)
                if (IsCode(*word)) w.frames[w.count++] = *word, ++w.scanned;
        }
    }
    return w;
}

void LogFrames(DWORD id, Walk const& w, bool probe) {
    char where[300], line[480];
    size_t used = 0;
    int inLine = 0;
    auto flush = [&] {
        if (probe) Log("first chance:   %lu: %s", id, line);
        else Log("watchdog:   %lu: %s", id, line);
        used = 0, inLine = 0;
    };
    for (int j = 0; j < w.count; ++j) {
        DescribeCode(w.frames[j], where, sizeof where);
        for (int attempt = 0; attempt < 2; ++attempt) {
            if (inLine == kFramesPerLine || attempt == 1) flush();
            int n = snprintf(line + used, sizeof line - used, "%s#%d %s %s", inLine ? "  " : "", j, j == 0 ? "rip" : j <= w.walked ? "walked" : "scanned",
                             where);
            if (n >= 0 && static_cast<size_t>(n) < sizeof line - used) {
                used += static_cast<size_t>(n), ++inLine;
                break;
            }
            line[used] = 0;
            if (!inLine) {
                used = sizeof line - 1, ++inLine;
                break;
            }
        }
    }
    if (inLine) flush();
}

using NtQueryInformationThreadFn = LONG(WINAPI*)(HANDLE, int, void*, ULONG, ULONG*);

NtQueryInformationThreadFn g_queryThread = nullptr;

uint64_t ThreadStart(HANDLE thread) {
    uint64_t start = 0;
    if (g_queryThread) g_queryThread(thread, 9, &start, sizeof start, nullptr);
    return start;
}

constexpr uintptr_t kRenderHealthyRva = 0x164dfe4;
constexpr uintptr_t kThreadedRenderingRva = 0x1777740;
constexpr uintptr_t kRenderReportGateRva = 0x1777744;
constexpr uintptr_t kRequestingExitRva = 0x16b66f0;
constexpr uintptr_t kRenderErrorRva = 0x1777818;
constexpr uintptr_t kRenderingThreadRva = 0x1777658;
constexpr uintptr_t kRunnableThreadIdOffset = 0x2c;
bool g_renderProbe = false;

bool NamesGlobal(BYTE const* base, uintptr_t rva, std::initializer_list<BYTE> op, size_t immediate, uintptr_t target) {
    BYTE const* at = base + rva;
    if (memcmp(at, op.begin(), op.size())) return false;
    int32_t disp = 0;
    memcpy(&disp, at + op.size(), sizeof disp);
    return at + op.size() + 4 + immediate + disp == base + target;
}

void RenderProbeCheck() {
    g_queryThread = reinterpret_cast<NtQueryInformationThreadFn>(GetProcAddress(GetModuleHandleW(L"ntdll.dll"), "NtQueryInformationThread"));
    auto const* base = reinterpret_cast<BYTE const*>(GetModuleHandleW(nullptr));
    static constexpr BYTE kLeaRbxRdi2c[] = {0x48, 0x8d, 0x5f, 0x2c};
    g_renderProbe = NamesGlobal(base, 0x259a01, {0xc7, 0x05}, 4, kRenderHealthyRva) &&
                    NamesGlobal(base, 0x2599f5, {0x48, 0x8d, 0x0d}, 0, kRenderErrorRva) &&
                    NamesGlobal(base, 0x25b729, {0xc7, 0x05}, 4, kThreadedRenderingRva) &&
                    NamesGlobal(base, 0x25b7a6, {0x48, 0x89, 0x05}, 0, kRenderingThreadRva) &&
                    NamesGlobal(base, 0x24c8fe, {0x8b, 0x05}, 0, kRequestingExitRva) &&
                    NamesGlobal(base, 0x24c908, {0x39, 0x05}, 0, kRenderReportGateRva) &&
                    !memcmp(base + 0x1856dd, kLeaRbxRdi2c, sizeof kLeaRbxRdi2c);
    if (g_renderProbe) Log("watchdog: the render thread's probe is on (the engine's flags checked at their instructions)");
    else Log("watchdog: WARNING the engine's render thread flags aren't where expected (another build?): its probe is off");
}

int ReadInt(uintptr_t rva) {
    return *reinterpret_cast<int volatile const*>(reinterpret_cast<BYTE const*>(GetModuleHandleW(nullptr)) + rva);
}

DWORD RenderThreadId() {
    if (!g_renderProbe) return 0;
    auto const* base = reinterpret_cast<BYTE const*>(GetModuleHandleW(nullptr));
    uint64_t const object = *reinterpret_cast<uint64_t volatile const*>(base + kRenderingThreadRva);
    MEMORY_BASIC_INFORMATION mbi;
    if (!object || !VirtualQuery(reinterpret_cast<void const*>(object), &mbi, sizeof mbi) || mbi.State != MEM_COMMIT ||
        object + kRunnableThreadIdOffset + 4 > reinterpret_cast<uint64_t>(mbi.BaseAddress) + mbi.RegionSize)
        return 0;
    return *reinterpret_cast<DWORD volatile const*>(object + kRunnableThreadIdOffset);
}

struct RenderState {
    int healthy = 1, threaded = 0, reportGate = 0, exiting = 0;
    DWORD thread = 0;
    char const* presence = "none";
    char error[400] = "";
};

void ReadRenderError(char* out, size_t size) {
    out[0] = 0;
    __try {
        auto const* base = reinterpret_cast<BYTE const*>(GetModuleHandleW(nullptr));
        wchar_t const* text = *reinterpret_cast<wchar_t const* const*>(base + kRenderErrorRva);
        int const count = *reinterpret_cast<int const*>(base + kRenderErrorRva + 8);
        if (!text || count <= 0) return;
        int const n = WideCharToMultiByte(CP_UTF8, 0, text, std::min(count, 130), out, static_cast<int>(size) - 1, nullptr, nullptr);
        out[n > 0 ? n : 0] = 0;
        for (char* c = out; *c; ++c)
            if (*c == '\r' || *c == '\n') *c = ' ';
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        snprintf(out, size, "(unreadable)");
    }
}

RenderState ReadRenderState() {
    RenderState s;
    if (!g_renderProbe) return s;
    s.healthy = ReadInt(kRenderHealthyRva), s.threaded = ReadInt(kThreadedRenderingRva), s.reportGate = ReadInt(kRenderReportGateRva),
    s.exiting = ReadInt(kRequestingExitRva);
    s.thread = RenderThreadId();
    if (s.thread) {
        s.presence = "gone";
        if (HANDLE t = OpenThread(THREAD_QUERY_LIMITED_INFORMATION, FALSE, s.thread)) {
            DWORD code = 0;
            if (GetProcessIdOfThread(t) == GetCurrentProcessId() && GetExitCodeThread(t, &code) && code == STILL_ACTIVE) s.presence = "present";
            CloseHandle(t);
        }
    }
    ReadRenderError(s.error, sizeof s.error);
    return s;
}

void LogRenderState(RenderState const& s) {
    if (!g_renderProbe) return Log("watchdog: the render thread's state unknown (its probe is off)");
    Log("watchdog: the render thread: healthy %d, threaded rendering %d, report gate %d, exit requested %d; its thread %lu %s; the engine's error text \"%s\"",
        s.healthy, s.threaded, s.reportGate, s.exiting, s.thread, s.presence, s.error);
}

void LogThreadStack(DWORD id, bool game) {
    HANDLE thread = OpenThread(THREAD_SUSPEND_RESUME | THREAD_GET_CONTEXT | THREAD_QUERY_INFORMATION, FALSE, id);
    if (!thread) return Log("watchdog: thread %lu can't be opened", id);
    if (GetProcessIdOfThread(thread) != GetCurrentProcessId()) {
        CloseHandle(thread);
        return Log("watchdog: thread %lu ended", id);
    }
    uint64_t const start = ThreadStart(thread);
    CONTEXT c{};
    c.ContextFlags = CONTEXT_FULL;
    StackCopy stack{g_stackCopy};
    if (SuspendThread(thread) == static_cast<DWORD>(-1)) {
        CloseHandle(thread);
        return Log("watchdog: thread %lu can't be suspended", id);
    }
    bool got = GetThreadContext(thread, &c) != 0;
    if (got) stack.Take(c.Rsp, kStackCopyBytes);
    ResumeThread(thread);
    CloseHandle(thread);
    if (!got) return Log("watchdog: thread %lu's registers can't be read", id);
    if (game)
        Log("watchdog: the game thread (%lu): rip 0x%llx, rsp 0x%llx", id, static_cast<unsigned long long>(c.Rip), static_cast<unsigned long long>(c.Rsp));
    Walk const w = WalkCopy(c, stack);
    char startName[300];
    DescribeCode(start, startName, sizeof startName);
    Log("watchdog: thread %lu%s, start %s: rip + %d frames walked by unwind data + %d scanned (code addresses on its stack), ended by %s",
        id, game ? " (the game thread)" : id == RenderThreadId() ? " (the render thread)" : "", startName, w.walked, w.scanned, w.end);
    LogFrames(id, w, false);
}

void LogAllThreads(double seconds, bool frameStartOnly) {
    std::vector<DWORD> ids{g_gameThreadId};
    DWORD const pid = GetCurrentProcessId(), self = GetCurrentThreadId();
    HANDLE snapshot = CreateToolhelp32Snapshot(TH32CS_SNAPTHREAD, 0);
    if (snapshot != INVALID_HANDLE_VALUE) {
        THREADENTRY32 entry{};
        entry.dwSize = sizeof entry;
        for (BOOL more = Thread32First(snapshot, &entry); more; more = Thread32Next(snapshot, &entry))
            if (entry.th32OwnerProcessID == pid && entry.th32ThreadID != self && entry.th32ThreadID != g_gameThreadId) ids.push_back(entry.th32ThreadID);
        CloseHandle(snapshot);
    } else {
        Log("watchdog: no thread snapshot: the game thread's stack alone");
    }
    size_t const total = ids.size();
    if (ids.size() > static_cast<size_t>(kMaxThreads)) ids.resize(kMaxThreads);
    if (frameStartOnly)
        Log("watchdog: the modules' frame start hasn't come for %.1f s while the client's tick still runs nested (the game thread loops in a wait inside its own processing, a load's or a movie's): the stacks of %zu of the game's %zu threads follow (the watchdog's own aside)",
            seconds, ids.size(), total);
    else
        Log("watchdog: the game thread hasn't ticked for %.1f s: the stacks of %zu of the game's %zu threads follow (the watchdog's own aside)", seconds,
            ids.size(), total);
    LogRenderState(ReadRenderState());
    for (size_t i = 0; i < ids.size(); ++i) LogThreadStack(ids[i], i == 0);
    Log("watchdog: the stacks end");
}

constexpr size_t kFaultStackBytes = 64 * 1024;
constexpr unsigned kMaxProbeFaults = 8;
struct Fault {
    std::atomic<int> state{0};
    alignas(16) uint8_t stackBuffer[kFaultStackBytes + kStackSlack];
    StackCopy stack{stackBuffer};
    EXCEPTION_RECORD record{};
    CONTEXT context{};
    DWORD thread = 0;
    uint64_t start = 0;
    bool render = false;
};
Fault g_faults[2];
constexpr unsigned kMaxRenderFaults = 16;
std::atomic<unsigned> g_renderFaultsTaken{0}, g_faultsTaken{0}, g_faultsMissed{0};
HANDLE g_faultEvent = nullptr;

bool ThreadEnding(DWORD code) {
    return code == EXCEPTION_ACCESS_VIOLATION || code == EXCEPTION_ILLEGAL_INSTRUCTION || code == EXCEPTION_PRIV_INSTRUCTION ||
           code == EXCEPTION_STACK_OVERFLOW || code == EXCEPTION_INT_DIVIDE_BY_ZERO || code == EXCEPTION_IN_PAGE_ERROR;
}

bool Informational(DWORD code) {
    return code == 0x406D1388 || code == 0x40010006 || code == 0x4001000A;
}

LONG CALLBACK FirstChance(EXCEPTION_POINTERS* info) {
    DWORD const code = info->ExceptionRecord->ExceptionCode;
    DWORD const self = GetCurrentThreadId();
    if (self == g_gameThreadId || self == g_watchdogThreadId) return EXCEPTION_CONTINUE_SEARCH;
    if (Informational(code)) return EXCEPTION_CONTINUE_SEARCH;
    bool const render = self == RenderThreadId();
    if (!render && !ThreadEnding(code)) return EXCEPTION_CONTINUE_SEARCH;
    if ((render ? g_renderFaultsTaken.load() >= kMaxRenderFaults : g_faultsTaken.load() >= kMaxProbeFaults)) return EXCEPTION_CONTINUE_SEARCH;
    Fault& f = g_faults[render ? 0 : 1];
    int free = 0;
    if (!f.state.compare_exchange_strong(free, 1)) {
        g_faultsMissed.fetch_add(1);
        return EXCEPTION_CONTINUE_SEARCH;
    }
    (render ? g_renderFaultsTaken : g_faultsTaken).fetch_add(1);
    f.record = *info->ExceptionRecord;
    f.context = *info->ContextRecord;
    f.thread = self, f.render = render;
    f.start = ThreadStart(GetCurrentThread());
    f.stack.Take(f.context.Rsp, kFaultStackBytes);
    f.state.store(2);
    if (g_faultEvent) SetEvent(g_faultEvent);
    return EXCEPTION_CONTINUE_SEARCH;
}

char const* FaultKind(DWORD code) {
    switch (code) {
        case EXCEPTION_ACCESS_VIOLATION: return "an access violation";
        case EXCEPTION_ILLEGAL_INSTRUCTION: return "an illegal instruction";
        case EXCEPTION_PRIV_INSTRUCTION: return "a privileged instruction";
        case EXCEPTION_STACK_OVERFLOW: return "a stack overflow";
        case 0xE06D7363: return "a C++ exception";
        default: return "an error";
    }
}

void LogFaults() {
    for (Fault& f : g_faults) {
        if (f.state.load() != 2) continue;
        char where[300], startName[300];
        DescribeCode(reinterpret_cast<uint64_t>(f.record.ExceptionAddress), where, sizeof where);
        DescribeCode(f.start, startName, sizeof startName);
        bool const access = (f.record.ExceptionCode == EXCEPTION_ACCESS_VIOLATION || f.record.ExceptionCode == EXCEPTION_IN_PAGE_ERROR) &&
                            f.record.NumberParameters > 1;
        Log("first chance: %s (0x%08lx) at %s on thread %lu%s (start %s), access %llu at 0x%llx; passed on to the thread's own handlers",
            FaultKind(f.record.ExceptionCode), f.record.ExceptionCode, where, f.thread, f.render ? " (the render thread)" : "", startName,
            access ? static_cast<unsigned long long>(f.record.ExceptionInformation[0]) : 0ull,
            access ? static_cast<unsigned long long>(f.record.ExceptionInformation[1]) : 0ull);
        CONTEXT const& c = f.context;
        Log("first chance:   rax 0x%llx rbx 0x%llx rcx 0x%llx rdx 0x%llx rsi 0x%llx rdi 0x%llx rbp 0x%llx rsp 0x%llx", c.Rax, c.Rbx, c.Rcx, c.Rdx, c.Rsi,
            c.Rdi, c.Rbp, c.Rsp);
        Log("first chance:   r8 0x%llx r9 0x%llx r10 0x%llx r11 0x%llx r12 0x%llx r13 0x%llx r14 0x%llx r15 0x%llx", c.R8, c.R9, c.R10, c.R11, c.R12,
            c.R13, c.R14, c.R15);
        Walk const w = WalkCopy(c, f.stack);
        Log("first chance:   thread %lu: rip + %d frames walked by unwind data + %d scanned, ended by %s", f.thread, w.walked, w.scanned, w.end);
        LogFrames(f.thread, w, true);
        if (unsigned const missed = g_faultsMissed.exchange(0))
            Log("first chance: %u more came while this one waited to be logged (not taken)", missed);
        if (!f.render && g_faultsTaken.load() == kMaxProbeFaults) Log("first chance: the other threads' %u taken: no more of theirs (the render thread's still)", kMaxProbeFaults);
        if (f.render && g_renderFaultsTaken.load() == kMaxRenderFaults) Log("first chance: the render thread's %u taken: no more of its", kMaxRenderFaults);
        f.state.store(0);
    }
}

constexpr DWORD kStopTellMs = 4000, kStopReaperMs = 20000;

DWORD WINAPI StopReaper(void*) {
    Sleep(kStopReaperMs);
    Log("watchdog: WARNING the game's end didn't finish in %lu ms: terminated now", kStopReaperMs);
    logwriter::Crash();
    TerminateProcess(GetCurrentProcess(), MECOOP_GAME_STOPPED_EXCEPTION);
    return 0;
}

char const* const kRenderDeathWhy = "the game's render thread died: the game can't draw another frame";

DWORD WINAPI TellModules(void*) {
    for (size_t i = 0; i < g_modules.size(); ++i)
        if (g_modules[i].gameStopped) g_modules[i].gameStopped(kRenderDeathWhy);
    return 0;
}

LONG StopFilter(EXCEPTION_POINTERS* info) {
    LPTOP_LEVEL_EXCEPTION_FILTER const top = SetUnhandledExceptionFilter(nullptr);
    SetUnhandledExceptionFilter(top);
    if (top) top(info);
    return EXCEPTION_EXECUTE_HANDLER;
}

void RaiseThroughCrashReport() {
    ULONG_PTR const why[1] = {reinterpret_cast<ULONG_PTR>(kRenderDeathWhy)};
    __try {
        RaiseException(MECOOP_GAME_STOPPED_EXCEPTION, EXCEPTION_NONCONTINUABLE, 1, why);
    } __except (StopFilter(GetExceptionInformation())) {
    }
}

void GameStopped(double seconds) {
    if (HANDLE t = CreateThread(nullptr, 0, &StopReaper, nullptr, 0, nullptr)) CloseHandle(t);
    Log("watchdog: the render thread died and the game thread has waited on it for %.1f s: the game ends through the crash report", seconds);
    LogAllThreads(seconds, false);
    HANDLE game = OpenThread(THREAD_SUSPEND_RESUME | THREAD_GET_CONTEXT, FALSE, g_gameThreadId);
    CONTEXT c{};
    c.ContextFlags = CONTEXT_FULL;
    StackCopy stack{g_stackCopy};
    bool const suspended = game && SuspendThread(game) != static_cast<DWORD>(-1);
    bool const got = suspended && GetThreadContext(game, &c);
    if (got) stack.Take(c.Rsp, kStackCopyBytes);
    if (!got) {
        Log("watchdog: WARNING the game thread can't be suspended and read: the partner isn't told (it sees the link's timeout)");
    } else {
        Walk const w = WalkCopy(c, stack);
        if (w.Ours()) {
            Log("watchdog: WARNING the game thread stands in our code: the partner isn't told (it sees the link's timeout)");
        } else {
            Log("watchdog: the game thread held: rip + %d frames walked, ended by %s, none of ours", w.walked, w.end);
            if (HANDLE tell = CreateThread(nullptr, 0, &TellModules, nullptr, 0, nullptr)) {
                if (WaitForSingleObject(tell, kStopTellMs) != WAIT_OBJECT_0) Log("watchdog: WARNING the modules took over %lu ms to tell the partner: going on", kStopTellMs);
                CloseHandle(tell);
            }
        }
    }
    RaiseThroughCrashReport();
    Log("watchdog: the crash report is done: the game ends");
    logwriter::Crash();
    TerminateProcess(GetCurrentProcess(), MECOOP_GAME_STOPPED_EXCEPTION);
}

DWORD WINAPI Watchdog(void*) {
    g_watchdogThreadId = GetCurrentThreadId();
    uint64_t last = g_ticks.load();
    ULONGLONG since = GetTickCount64(), nextPoll = since + 1000;
    bool reported = false, focused = true, deathSeen = false;
    uint64_t lastFrame = g_frameTicks.load();
    ULONGLONG frameSince = since;
    bool frameReported = false;
    uint64_t deathTicks = 0;
    RECT clip{};
    GetClipCursor(&clip);
    for (;;) {
        ULONGLONG const before = GetTickCount64();
        if (before < nextPoll) {
            if (g_faultEvent) WaitForSingleObject(g_faultEvent, static_cast<DWORD>(nextPoll - before));
            else Sleep(static_cast<DWORD>(nextPoll - before));
        }
        LogFaults();
        if (GetTickCount64() < nextPoll) continue;
        nextPoll = std::max(nextPoll + 1000, GetTickCount64() + 1000);
        uint64_t now = g_ticks.load();
        ULONGLONG ms = GetTickCount64();
        if (now != last) {
            if (reported) {
                Log("watchdog: the game thread ticks again after %.1f s", (ms - since) / 1000.0);
                frameSince = ms;
            }
            last = now, since = ms, reported = false;
        } else if (!reported && ms - since >= 10000) {
            LogAllThreads((ms - since) / 1000.0, false);
            reported = true;
        }
        if (uint64_t const frame = g_frameTicks.load(); frame != lastFrame) {
            if (frameReported) Log("watchdog: the modules' frame start came again after %.1f s", (ms - frameSince) / 1000.0);
            lastFrame = frame, frameSince = ms, frameReported = false;
        } else if (frame && !frameReported && !reported && ms - frameSince >= kFrameStartStallMs) {
            LogAllThreads((ms - frameSince) / 1000.0, true);
            frameReported = true;
        }
        RenderState const render = ReadRenderState();
        if (g_renderProbe && render.threaded && !render.healthy && !render.exiting) {
            if (!deathSeen) {
                deathSeen = true, deathTicks = now;
                Log("watchdog: WARNING the engine's render thread reports its death (the healthy flag cleared)");
                LogRenderState(render);
            } else if (now == deathTicks) {
                GameStopped((ms - since) / 1000.0);
            } else {
                deathTicks = now;
            }
        }
        DWORD pid = 0;
        GetWindowThreadProcessId(GetForegroundWindow(), &pid);
        bool ours = pid == GetCurrentProcessId();
        RECT c{};
        GetClipCursor(&c);
        static unsigned lines = 0;
        if (ours != focused && lines++ < 200) Log("watchdog: the game %s the focus", ours ? "has" : "lost");
        if (memcmp(&c, &clip, sizeof c) && lines++ < 200) Log("watchdog: the cursor's clip is now (%ld, %ld)-(%ld, %ld)", c.left, c.top, c.right, c.bottom);
        focused = ours, clip = c;
    }
}

void ClientTickHook(UObject* self, float deltaSeconds) {
    g_ticks.fetch_add(1, std::memory_order_relaxed);
    if (!g_gameThreadId) {
        g_gameThreadId = GetCurrentThreadId();
        RenderProbeCheck();
        g_faultEvent = CreateEventW(nullptr, FALSE, FALSE, nullptr);
        if (!AddVectoredExceptionHandler(1, &FirstChance)) Log("watchdog: WARNING the first-chance probe couldn't be added");
        if (HANDLE t = CreateThread(nullptr, 0, &Watchdog, nullptr, 0, nullptr)) CloseHandle(t);
    }
    uintptr_t caller = reinterpret_cast<uintptr_t>(__builtin_return_address(0)) - reinterpret_cast<uintptr_t>(GetModuleHandleW(nullptr));
    bool frameOwn = (g_hooks & MECOOP_HOOK_FRAMEEND) ? g_engineTickNesting == 1 && !g_frameClientTickDone : caller == kFrameClientTickReturnRva;
    if (!frameOwn) {
        if (!g_nestedCalls++) {
            g_nestedCaller = caller;
            QueryPerformanceCounter(&g_nestedSince);
            Log("MECoopLoader_ClientTick: the client's Tick runs inside the game's processing (return rva 0x%llx, a movie's wait): the modules' frame start skipped there", static_cast<unsigned long long>(caller));
        }
        ++g_depth;
        g_clientTickOrig(self, deltaSeconds);
        --g_depth;
        return;
    }
    g_frameClientTickDone = true;
    g_frameTicks.fetch_add(1, std::memory_order_relaxed);
    if (ULONGLONG const now = GetTickCount64(); now >= g_nextScan) {
        g_nextScan = now + 500;
        ScanModules();
    }
    static bool otherCallerLogged = false;
    if (caller != kFrameClientTickReturnRva && !otherCallerLogged)
        otherCallerLogged = true, Log("MECoopLoader_ClientTick: WARNING the frame's client tick returns to rva 0x%llx, not the engine's input step (another hook on the slot?)", static_cast<unsigned long long>(caller));
    if (g_nestedCalls) {
        LARGE_INTEGER now, frequency;
        QueryPerformanceCounter(&now);
        QueryPerformanceFrequency(&frequency);
        Log("MECoopLoader_ClientTick: the nested stretch from return rva 0x%llx ended: %u calls in %.0f ms", static_cast<unsigned long long>(g_nestedCaller), g_nestedCalls,
            static_cast<double>(now.QuadPart - g_nestedSince.QuadPart) * 1000.0 / static_cast<double>(frequency.QuadPart));
        g_nestedCalls = 0;
    }
    ++g_depth;
    for (size_t i = 0; i < g_modules.size(); ++i)
        if (g_modules[i].clientTick) g_modules[i].clientTick(deltaSeconds, false);
    g_clientTickOrig(self, deltaSeconds);
    for (size_t i = 0; i < g_modules.size(); ++i)
        if (g_modules[i].clientTick) g_modules[i].clientTick(deltaSeconds, true);
    --g_depth;
}

void EngineTickHook(UObject* self, float deltaSeconds) {
    static bool nestingLogged = false;
    if (g_engineTickNesting && !nestingLogged)
        nestingLogged = true, Log("MECoopLoader_FrameEnd: WARNING the engine's Tick ran inside itself: one frame end, after the outer one");
    if (!g_engineTickNesting) g_frameClientTickDone = false;
    ++g_engineTickNesting;
    g_engineTickOrig(self, deltaSeconds);
    if (--g_engineTickNesting) return;
    static unsigned framesWithout = 0;
    if (g_frameClientTickDone) framesWithout = 0;
    else if (++framesWithout == 60) Log("MECoopLoader_ClientTick: WARNING 60 engine frames without the frame's own client tick: the modules' frame start isn't running");
    ++g_depth;
    for (size_t i = 0; i < g_modules.size(); ++i)
        if (g_modules[i].frameEnd) g_modules[i].frameEnd(deltaSeconds);
    --g_depth;
}

unsigned LoadMapHook(UObject* self, FURL const* url, UObject* pending, void* error) {
    ++g_depth;
    for (size_t i = 0; i < g_modules.size(); ++i)
        if (g_modules[i].mapLoad) g_modules[i].mapLoad(url, false, false);
    --g_depth;
    unsigned loaded = g_loadMapOrig(self, url, pending, error);
    ++g_depth;
    if (loaded) g_playerSlots.clear();
    for (size_t i = 0; i < g_modules.size(); ++i)
        if (g_modules[i].mapLoad) g_modules[i].mapLoad(url, true, loaded != 0);
    --g_depth;
    return loaded;
}

int LoadGameHook(UObject* saveGame, wchar_t const* file, int device, unsigned flags) {
    ++g_depth;
    for (size_t i = 0; i < g_modules.size(); ++i)
        if (g_modules[i].loadGame) g_modules[i].loadGame(file, device);
    int result = g_loadGameOrig(saveGame, file, device, flags);
    for (size_t i = 0; i < g_modules.size(); ++i)
        if (g_modules[i].loadGameReturn) g_modules[i].loadGameReturn(file, result);
    --g_depth;
    return result;
}

unsigned PlayLoadingMovieHook(UObject* manager, void const* levelName) {
    uintptr_t caller = reinterpret_cast<uintptr_t>(__builtin_return_address(0)) - reinterpret_cast<uintptr_t>(GetModuleHandleW(nullptr));
    ++g_depth;
    for (size_t i = 0; i < g_modules.size(); ++i)
        if (g_modules[i].loadingMovie) g_modules[i].loadingMovie(manager, caller, false, false);
    unsigned started = g_playLoadingMovieOrig(manager, levelName);
    for (size_t i = 0; i < g_modules.size(); ++i)
        if (g_modules[i].loadingMovie) g_modules[i].loadingMovie(manager, caller, true, started != 0);
    --g_depth;
    return started;
}

unsigned MovieHandleEventHook(void* movie, void const* event) {
    ++g_depth;
    bool pass = true;
    for (size_t i = 0; i < g_modules.size(); ++i)
        if (g_modules[i].movieEvent && !g_modules[i].movieEvent(movie, event)) pass = false;
    unsigned result = pass ? g_movieHandleEventOrig(movie, event) : 0;
    --g_depth;
    return result;
}

bool ClipEventHook(void* character, uint32_t const* eventId) {
    ++g_depth;
    uint32_t const id = eventId ? *eventId : 0;
    for (size_t i = 0; i < g_modules.size(); ++i)
        if (g_modules[i].clipEvent) g_modules[i].clipEvent(id, false);
    bool const result = g_clipEventOrig(character, eventId);
    for (size_t i = 0; i < g_modules.size(); ++i)
        if (g_modules[i].clipEvent) g_modules[i].clipEvent(id, true);
    --g_depth;
    return result;
}

void HookClipEvent() {
    auto* base = reinterpret_cast<BYTE*>(GetModuleHandleW(nullptr));
    for (uintptr_t slot : kClipEventSlotRvas)
        if (*reinterpret_cast<BYTE* const*>(base + slot) != base + kClipEventRva)
            return Log("MECoopLoader_ClipEvent: WARNING a character vtable's event run isn't where expected (another build?): not hooked");
    BYTE const* call = base + kClipEventNameCallRva;
    int32_t rel = 0;
    memcpy(&rel, call + 1, sizeof rel);
    if (call[0] != 0xE8 || call + 5 + rel != base + kEventNameRva)
        return Log("MECoopLoader_ClipEvent: WARNING the event run's GetFunctionName call isn't where expected (another build?): not hooked");
    SPIReturn rc = g_spi->InstallHook("MECoopLoader_ClipEvent", base + kClipEventRva, reinterpret_cast<void*>(&ClipEventHook),
                                      reinterpret_cast<void**>(&g_clipEventOrig));
    g_clipEventHooked = rc == SPIReturn::Success;
    Log("MECoopLoader_ClipEvent hook at rva 0x%llx: %s", static_cast<unsigned long long>(kClipEventRva), g_clipEventHooked ? "ok" : "WARNING FAILED");
}

void HookMovieEvent() {
    auto* base = reinterpret_cast<BYTE*>(GetModuleHandleW(nullptr));
    auto slot = *reinterpret_cast<BYTE* const*>(base + kMovieVtableRva + kMovieHandleEventSlot);
    if (slot != base + kMovieHandleEventRva)
        return Log("MECoopLoader_MovieEvent: WARNING the movie vtable's HandleEvent isn't where expected (another build?): not hooked");
    SPIReturn rc = g_spi->InstallHook("MECoopLoader_MovieEvent", base + kMovieHandleEventRva, reinterpret_cast<void*>(&MovieHandleEventHook),
                                      reinterpret_cast<void**>(&g_movieHandleEventOrig));
    if (rc == SPIReturn::Success) g_hooks |= MECOOP_HOOK_MOVIEEVENT;
    Log("MECoopLoader_MovieEvent hook at rva 0x%llx: %s", static_cast<unsigned long long>(kMovieHandleEventRva),
        rc == SPIReturn::Success ? "ok" : "WARNING FAILED");
}

void HookLoadGame() {
    auto* base = reinterpret_cast<BYTE*>(GetModuleHandleW(nullptr));
    BYTE* call = base + kLoadGameCallRva;
    int32_t rel = 0;
    memcpy(&rel, call + 1, sizeof rel);
    if (call[0] != 0xE8 || call + 5 + rel != base + kLoadGameRva)
        return Log("MECoopLoader_LoadGame: WARNING the LOADGAME command's call isn't where expected (another build?): not hooked");
    SPIReturn rc = g_spi->InstallHook("MECoopLoader_LoadGame", base + kLoadGameRva, reinterpret_cast<void*>(&LoadGameHook),
                                      reinterpret_cast<void**>(&g_loadGameOrig));
    if (rc == SPIReturn::Success) g_hooks |= MECOOP_HOOK_LOADGAME | MECOOP_HOOK_LOADGAMERETURN;
    Log("MECoopLoader_LoadGame hook at rva 0x%llx: %s", static_cast<unsigned long long>(kLoadGameRva),
        rc == SPIReturn::Success ? "ok" : "WARNING FAILED");
}

float GetTimeSecondsHook(UObject* world) {
    if (g_kismetClockOn.load(std::memory_order_relaxed)) {
        auto site = reinterpret_cast<uintptr_t>(__builtin_return_address(0));
        for (uintptr_t kismet : g_kismetClockSites)
            if (site == kismet) return g_kismetClock;
    }
    return g_getTimeSecondsOrig(world);
}

void NotifyLevelVisibility(uintptr_t world, uintptr_t level, bool add, bool after) {
    for (size_t i = 0; i < g_modules.size(); ++i)
        if (g_modules[i].levelVisibility)
            g_modules[i].levelVisibility(reinterpret_cast<UObject*>(world), reinterpret_cast<UObject*>(level), add, after);
}

uintptr_t AddToWorldHook(uintptr_t world, uintptr_t level, uintptr_t offset, uintptr_t noTimeLimit, uintptr_t timeSpent) {
    ++g_depth;
    NotifyLevelVisibility(world, level, true, false);
    uintptr_t r = g_addToWorldOrig(world, level, offset, noTimeLimit, timeSpent);
    NotifyLevelVisibility(world, level, true, true);
    --g_depth;
    return r;
}

uintptr_t RemoveFromWorldHook(uintptr_t world, uintptr_t level, uintptr_t a3, uintptr_t a4) {
    ++g_depth;
    NotifyLevelVisibility(world, level, false, false);
    uintptr_t r = g_removeFromWorldOrig(world, level, a3, a4);
    NotifyLevelVisibility(world, level, false, true);
    --g_depth;
    return r;
}

void NotifySquadLoop(MECoopSquadLoop loop, UObject* conversation, bool before) {
    for (size_t i = 0; i < g_modules.size(); ++i)
        if (g_modules[i].squadLoop) g_modules[i].squadLoop(loop, conversation, before);
}

uintptr_t SquadStateLoopHook(UObject* controller, uint32_t state) {
    ++g_depth;
    uintptr_t const caller = reinterpret_cast<uintptr_t>(__builtin_return_address(0)) - reinterpret_cast<uintptr_t>(GetModuleHandleW(nullptr));
    MECoopSquadLoop const loop = caller == kSquadStateLoopStepReturnRva ? MECoopSquadLoop::ActionStateStep : MECoopSquadLoop::ActionStateConversationStart;
    NotifySquadLoop(loop, nullptr, true);
    uintptr_t r = g_squadStateLoopOrig(controller, state);
    NotifySquadLoop(loop, nullptr, false);
    --g_depth;
    return r;
}

uintptr_t SquadConversationLoopHook(UObject* conversation) {
    ++g_depth;
    uintptr_t const caller = reinterpret_cast<uintptr_t>(__builtin_return_address(0)) - reinterpret_cast<uintptr_t>(GetModuleHandleW(nullptr));
    MECoopSquadLoop const loop = caller == kSquadConversationLoopEndReturnRva ? MECoopSquadLoop::ConversationEnd : MECoopSquadLoop::ConversationEntry;
    NotifySquadLoop(loop, conversation, true);
    uintptr_t r = g_squadConversationLoopOrig(conversation);
    NotifySquadLoop(loop, conversation, false);
    --g_depth;
    return r;
}

uintptr_t ConversationTestHook(UObject* conversation, int32_t isEntry, int32_t index) {
    ++g_depth;
    uintptr_t const r = g_conversationTestOrig(conversation, isEntry, index);
    uint32_t answer = static_cast<uint32_t>(r & 0xff);
    bool replaced = false;
    for (size_t i = 0; i < g_modules.size(); ++i)
        if (g_modules[i].conversationTest && g_modules[i].conversationTest(conversation, isEntry, index, static_cast<uint32_t>(r & 0xff), &answer)) replaced = true;
    --g_depth;
    return replaced ? (r & ~uintptr_t{0xff}) | (answer ? 1 : 0) : r;
}

uintptr_t ReleaseActiveHook(UObject* behavior) {
    uintptr_t const caller = reinterpret_cast<uintptr_t>(__builtin_return_address(0)) - g_imageBase;
    if (caller != kStartCheckReturnRva) return g_releaseActiveOrig(behavior);
    ++g_depth;
    uint32_t answer = 0;
    for (size_t i = 0; i < g_modules.size(); ++i)
        if (g_modules[i].startCheck && g_modules[i].startCheck(behavior, true, &answer)) {
            --g_depth;
            return answer ? 1 : 0;
        }
    uintptr_t const r = g_releaseActiveOrig(behavior);
    answer = static_cast<uint32_t>(r & 0xffffffff) ? 1 : 0;
    for (size_t i = 0; i < g_modules.size(); ++i)
        if (g_modules[i].startCheck) g_modules[i].startCheck(behavior, false, &answer);
    --g_depth;
    return r;
}

uintptr_t ResurrectHook(UObject* pawn, float percent, uint32_t instantaneous) {
    uintptr_t const caller = reinterpret_cast<uintptr_t>(__builtin_return_address(0)) - g_imageBase;
    ++g_depth;
    for (size_t i = 0; i < g_modules.size(); ++i)
        if (g_modules[i].allowResurrect && !g_modules[i].allowResurrect(pawn, caller)) {
            --g_depth;
            return 0;
        }
    uintptr_t r = g_resurrectOrig(pawn, percent, instantaneous);
    for (size_t i = 0; i < g_modules.size(); ++i)
        if (g_modules[i].resurrect) g_modules[i].resurrect(pawn);
    --g_depth;
    return r;
}

uintptr_t LoadPackageHook(uintptr_t outer, wchar_t const* package, uintptr_t flags) {
    uintptr_t caller = reinterpret_cast<uintptr_t>(__builtin_return_address(0)) - g_imageBase;
    if (caller != kLoadPackageInPlaceReturnRva) return g_loadPackageOrig(outer, package, flags);
    ++g_depth;
    for (size_t i = 0; i < g_modules.size(); ++i)
        if (g_modules[i].inPlaceLoad) g_modules[i].inPlaceLoad(package, false);
    uintptr_t r = g_loadPackageOrig(outer, package, flags);
    for (size_t i = 0; i < g_modules.size(); ++i)
        if (g_modules[i].inPlaceLoad) g_modules[i].inPlaceLoad(package, true);
    --g_depth;
    return r;
}

uintptr_t CollectGarbageHook(uintptr_t keepFlags, uintptr_t fullPurge, uintptr_t a3, uintptr_t a4) {
    uintptr_t caller = reinterpret_cast<uintptr_t>(__builtin_return_address(0)) - g_imageBase;
    ++g_depth;
    for (size_t i = 0; i < g_modules.size(); ++i)
        if (g_modules[i].allowCollect && !g_modules[i].allowCollect(caller, (fullPurge & 0xffffffff) != 0)) {
            --g_depth;
            return 0;
        }
    for (size_t i = 0; i < g_modules.size(); ++i)
        if (g_modules[i].garbageCollect) g_modules[i].garbageCollect(caller, (fullPurge & 0xffffffff) != 0, false);
    uintptr_t r = g_collectGarbageOrig(keepFlags, fullPurge, a3, a4);
    for (size_t i = 0; i < g_modules.size(); ++i)
        if (g_modules[i].garbageCollect) g_modules[i].garbageCollect(caller, (fullPurge & 0xffffffff) != 0, true);
    --g_depth;
    return r;
}

void* g_profileSaveSelf = nullptr;

int ProfileSaveHook(void* self, int argument) {
    g_profileSaveSelf = self;
    ++g_depth;
    bool save = true;
    for (size_t i = 0; i < g_modules.size(); ++i)
        if (g_modules[i].profileSave && !g_modules[i].profileSave(argument)) save = false;
    int result = save ? g_profileSaveOrig(self, argument) : 1;
    --g_depth;
    return result;
}

bool CallsAt(BYTE* base, uintptr_t const* rvas, size_t count, uintptr_t target, char const* name) {
    for (size_t i = 0; i < count; ++i) {
        BYTE* call = base + rvas[i];
        int32_t rel = 0;
        memcpy(&rel, call + 1, sizeof rel);
        if (call[0] != 0xE8 || call + 5 + rel != base + target) {
            Log("%s: WARNING the call at rva 0x%llx isn't where expected (another build?): not hooked", name, static_cast<unsigned long long>(rvas[i]));
            return false;
        }
    }
    return true;
}

void HookLevelVisibility() {
    auto* base = reinterpret_cast<BYTE*>(GetModuleHandleW(nullptr));
    if (!CallsAt(base, kAddToWorldCallRvas, std::size(kAddToWorldCallRvas), kAddToWorldRva, "MECoopLoader_LevelVisibility") ||
        !CallsAt(base, kRemoveFromWorldCallRvas, std::size(kRemoveFromWorldCallRvas), kRemoveFromWorldRva, "MECoopLoader_LevelVisibility"))
        return;
    SPIReturn add = g_spi->InstallHook("MECoopLoader_AddToWorld", base + kAddToWorldRva, reinterpret_cast<void*>(&AddToWorldHook),
                                       reinterpret_cast<void**>(&g_addToWorldOrig));
    SPIReturn remove = g_spi->InstallHook("MECoopLoader_RemoveFromWorld", base + kRemoveFromWorldRva, reinterpret_cast<void*>(&RemoveFromWorldHook),
                                          reinterpret_cast<void**>(&g_removeFromWorldOrig));
    if (add == SPIReturn::Success && remove == SPIReturn::Success) g_hooks |= MECOOP_HOOK_LEVELVISIBILITY;
    Log("MECoopLoader_LevelVisibility hooks at rva 0x%llx and 0x%llx: %s", static_cast<unsigned long long>(kAddToWorldRva),
        static_cast<unsigned long long>(kRemoveFromWorldRva), add == SPIReturn::Success && remove == SPIReturn::Success ? "ok" : "WARNING FAILED");
}

void HookConversationTest() {
    auto* base = reinterpret_cast<BYTE*>(GetModuleHandleW(nullptr));
    if (!CallsAt(base, kConversationTestCallRvas, std::size(kConversationTestCallRvas), kConversationTestRva, "MECoopLoader_ConversationTest")) return;
    SPIReturn rc = g_spi->InstallHook("MECoopLoader_ConversationTest", base + kConversationTestRva, reinterpret_cast<void*>(&ConversationTestHook),
                                      reinterpret_cast<void**>(&g_conversationTestOrig));
    if (rc == SPIReturn::Success) g_hooks |= MECOOP_HOOK_CONVERSATIONTEST;
    Log("MECoopLoader_ConversationTest hook at rva 0x%llx: %s", static_cast<unsigned long long>(kConversationTestRva),
        rc == SPIReturn::Success ? "ok" : "WARNING FAILED");
}

void PortArmsUpdateHook(UObject* pawn, float deltaSeconds) {
    UObject* const outer = g_portArmsPawn;
    g_portArmsPawn = pawn;
    g_portArmsUpdateOrig(pawn, deltaSeconds);
    g_portArmsPawn = outer;
}

UObject* PortArmsLeaderAnswer(UObject* leader) {
    UObject* const pawn = g_portArmsPawn;
    if (!pawn) return leader;
    ++g_depth;
    for (size_t i = 0; i < g_modules.size(); ++i)
        if (g_modules[i].portArmsLeader) leader = g_modules[i].portArmsLeader(pawn, leader);
    --g_depth;
    return leader;
}
UObject* SquadLeaderBaseHook(UObject* squad) {
    uintptr_t const caller = reinterpret_cast<uintptr_t>(__builtin_return_address(0)) - g_imageBase;
    UObject* const leader = g_squadLeaderBaseOrig(squad);
    return caller == kPortArmsLeaderReturnRva ? PortArmsLeaderAnswer(leader) : leader;
}
UObject* SquadLeaderPlayerHook(UObject* squad) {
    uintptr_t const caller = reinterpret_cast<uintptr_t>(__builtin_return_address(0)) - g_imageBase;
    UObject* const leader = g_squadLeaderPlayerOrig(squad);
    return caller == kPortArmsLeaderReturnRva ? PortArmsLeaderAnswer(leader) : leader;
}

void HookPortArms() {
    auto* base = reinterpret_cast<BYTE*>(GetModuleHandleW(nullptr));
    static BYTE const kLeaderCall[] = {0xff, 0x90, 0x20, 0x08, 0x00, 0x00};
    bool ok = CallsAt(base, &kPortArmsCallRva, 1, kPortArmsUpdateRva, "MECoopLoader_PortArms");
    int32_t rel = 0;
    memcpy(&rel, base + kPortArmsJumpRva + 1, sizeof rel);
    ok = ok && base[kPortArmsJumpRva] == 0xE9 && base + kPortArmsJumpRva + 5 + rel == base + kPortArmsUpdateRva;
    static_assert(kPortArmsLeaderCallRva + sizeof kLeaderCall == kPortArmsLeaderReturnRva, "the leader call returns right after it");
    ok = ok && memcmp(base + kPortArmsLeaderCallRva, kLeaderCall, sizeof kLeaderCall) == 0;
    for (uintptr_t slotRva : kSquadLeaderBaseSlotRvas) {
        uintptr_t slot = 0;
        memcpy(&slot, base + slotRva, sizeof slot);
        ok = ok && slot == reinterpret_cast<uintptr_t>(base + kSquadLeaderBaseRva);
    }
    uintptr_t playerSlot = 0;
    memcpy(&playerSlot, base + kSquadLeaderPlayerSlotRva, sizeof playerSlot);
    ok = ok && playerSlot == reinterpret_cast<uintptr_t>(base + kSquadLeaderPlayerRva);
    if (!ok) {
        Log("MECoopLoader_PortArms: WARNING the port-arms update's call, jump or leader call, or the squads' getter slots, aren't where "
            "expected (another build?): not hooked");
        return;
    }
    SPIReturn const a = g_spi->InstallHook("MECoopLoader_PortArmsUpdate", base + kPortArmsUpdateRva, reinterpret_cast<void*>(&PortArmsUpdateHook),
                                           reinterpret_cast<void**>(&g_portArmsUpdateOrig));
    SPIReturn const b = g_spi->InstallHook("MECoopLoader_SquadLeaderBase", base + kSquadLeaderBaseRva, reinterpret_cast<void*>(&SquadLeaderBaseHook),
                                           reinterpret_cast<void**>(&g_squadLeaderBaseOrig));
    SPIReturn const c = g_spi->InstallHook("MECoopLoader_SquadLeaderPlayer", base + kSquadLeaderPlayerRva,
                                           reinterpret_cast<void*>(&SquadLeaderPlayerHook), reinterpret_cast<void**>(&g_squadLeaderPlayerOrig));
    bool const all = a == SPIReturn::Success && b == SPIReturn::Success && c == SPIReturn::Success;
    if (all) g_hooks |= MECOOP_HOOK_PORTARMSLEADER;
    Log("MECoopLoader_PortArms hooks at rvas 0x%llx, 0x%llx, 0x%llx: %s", static_cast<unsigned long long>(kPortArmsUpdateRva),
        static_cast<unsigned long long>(kSquadLeaderBaseRva), static_cast<unsigned long long>(kSquadLeaderPlayerRva), all ? "ok" : "WARNING FAILED");
}

using GrenadeInterfaceFn = void*(UObject* active);
GrenadeInterfaceFn* g_grenadeInterfaceOrig = nullptr;
constexpr uintptr_t kGrenadeInterfaceRva = 0xbc6af0;
constexpr uintptr_t kGrenadeInterfaceCallRvas[] = {0xbf1ce3, 0xbf1f93};
bool g_grenadeTargetHooked = false;
UObject* g_grenadeActive = nullptr;
unsigned g_grenadeLines = 0;
constexpr unsigned kGrenadeLines = 40;

int GrenadeStandInTarget(void*, float* point, float distance) {
    UObject* const active = std::exchange(g_grenadeActive, nullptr);
    ++g_depth;
    bool answered = false, asked = false;
    for (size_t i = 0; i < g_modules.size() && !answered; ++i)
        if (g_modules[i].grenadeTarget) asked = true, answered = g_modules[i].grenadeTarget(active, point, distance);
    --g_depth;
    if (!asked && g_grenadeLines++ < kGrenadeLines)
        Log("MECoopLoader_GrenadeTarget: a throw by a pawn under neither a player's nor a Bio AI's controller (active %p) with no module "
            "to answer: no launch",
            static_cast<void*>(active));
    return answered ? 1 : 0;
}
int GrenadeStandInBallistic(void*, void*) {
    if (g_grenadeLines++ < kGrenadeLines)
        Log("MECoopLoader_GrenadeTarget: WARNING a ballistic throw (off in LE1) by a pawn under our controllers: answered 0 (the pawn's "
            "rotation)");
    return 0;
}
template <size_t Slot>
uintptr_t GrenadeStandInOther(void*, uintptr_t, uintptr_t, uintptr_t) {
    if (g_grenadeLines++ < kGrenadeLines)
        Log("MECoopLoader_GrenadeTarget: WARNING the stand-in interface's slot +0x%llx called (unexpected): answered 0",
            static_cast<unsigned long long>(Slot * sizeof(void*)));
    return 0;
}
constexpr size_t kGrenadeStandInSlots = 0x300 / sizeof(void*);
template <size_t... I>
constexpr std::array<void*, kGrenadeStandInSlots> GrenadeStandInTable(std::index_sequence<I...>) {
    return {{reinterpret_cast<void*>(&GrenadeStandInOther<I>)...}};
}
std::array<void*, kGrenadeStandInSlots> g_grenadeStandInVtable = [] {
    auto t = GrenadeStandInTable(std::make_index_sequence<kGrenadeStandInSlots>{});
    t[0x2c0 / sizeof(void*)] = reinterpret_cast<void*>(&GrenadeStandInTarget);
    t[0x2c8 / sizeof(void*)] = reinterpret_cast<void*>(&GrenadeStandInBallistic);
    return t;
}();
struct GrenadeStandIn {
    void* const* vtable;
} g_grenadeStandIn{g_grenadeStandInVtable.data()};

void* GrenadeInterfaceHook(UObject* active) {
    void* const own = g_grenadeInterfaceOrig(active);
    if (own) return own;
    g_grenadeActive = active;
    return &g_grenadeStandIn;
}

void HookGrenadeTarget() {
    auto* base = reinterpret_cast<BYTE*>(GetModuleHandleW(nullptr));
    if (!CallsAt(base, kGrenadeInterfaceCallRvas, std::size(kGrenadeInterfaceCallRvas), kGrenadeInterfaceRva, "MECoopLoader_GrenadeTarget")) return;
    SPIReturn rc = g_spi->InstallHook("MECoopLoader_GrenadeTarget", base + kGrenadeInterfaceRva, reinterpret_cast<void*>(&GrenadeInterfaceHook),
                                      reinterpret_cast<void**>(&g_grenadeInterfaceOrig));
    g_grenadeTargetHooked = rc == SPIReturn::Success;
    Log("MECoopLoader_GrenadeTarget hook at rva 0x%llx: %s", static_cast<unsigned long long>(kGrenadeInterfaceRva),
        g_grenadeTargetHooked ? "ok" : "WARNING FAILED");
}

using MotionBlurScaleFn = float(BYTE* component);
MotionBlurScaleFn* g_motionBlurScaleOrig = nullptr;
constexpr uintptr_t kMotionBlurScaleRva = 0x251eb0;
constexpr uintptr_t kMotionBlurScaleCallRvas[] = {0x79d3af, 0x79d442, 0x7a2073, 0x87aa84};
constexpr uintptr_t kMotionBlurScaleShareRva = 0x1022814;
float const* g_motionBlurScaleShare = nullptr;
bool g_motionBlurScaleHooked = false;

template <typename R>
R CallSlot(BYTE* object, size_t offset) {
    return reinterpret_cast<R (*)(BYTE*)>(*reinterpret_cast<void**>(*reinterpret_cast<BYTE**>(object) + offset))(object);
}

float MotionBlurScaleHook(BYTE* component) {
    float const own = *reinterpret_cast<float const*>(component + 0x164);
    BYTE* const owner = *reinterpret_cast<BYTE* volatile*>(component + 0x78);
    BYTE* const pawn = owner ? CallSlot<BYTE*>(owner, 0x6e8) : nullptr;
    BYTE* const controller = pawn ? *reinterpret_cast<BYTE* volatile*>(pawn + 0x400) : nullptr;
    if (!controller) return own;
    if (CallSlot<int>(controller, 0x8c8) || *reinterpret_cast<void* volatile*>(pawn + 0x490)) return 0.f;
    return CallSlot<BYTE>(controller, 0x320) != 0 ? own : own * *g_motionBlurScaleShare;
}

void HookMotionBlurScale() {
    auto* base = reinterpret_cast<BYTE*>(GetModuleHandleW(nullptr));
    if (!CallsAt(base, kMotionBlurScaleCallRvas, std::size(kMotionBlurScaleCallRvas), kMotionBlurScaleRva, "MECoopLoader_MotionBlurScale")) return;
    g_motionBlurScaleShare = reinterpret_cast<float const*>(base + kMotionBlurScaleShareRva);
    SPIReturn rc = g_spi->InstallHook("MECoopLoader_MotionBlurScale", base + kMotionBlurScaleRva, reinterpret_cast<void*>(&MotionBlurScaleHook),
                                      reinterpret_cast<void**>(&g_motionBlurScaleOrig));
    g_motionBlurScaleHooked = rc == SPIReturn::Success;
    Log("MECoopLoader_MotionBlurScale hook at rva 0x%llx: %s", static_cast<unsigned long long>(kMotionBlurScaleRva),
        g_motionBlurScaleHooked ? "ok" : "WARNING FAILED");
}

using PropertyAddFn = void(UObject* manager, UObject* property, UObject* target);
PropertyAddFn* g_propertyAddOrig = nullptr;
PropertyAddFn* g_propertyRemoveOrig = nullptr;
constexpr uintptr_t kPropertyAddRva = 0xa01b00;
constexpr uintptr_t kPropertyAddCallRvas[] = {0x9e7c7e, 0x9f33e9, 0x9f348e, 0x9f3cd2, 0xb829be};
constexpr uintptr_t kPropertyRemoveRva = 0xa0b310;
constexpr uintptr_t kPropertyRemoveCallRvas[] = {0x9e8714, 0x9fee12, 0xa01b4d, 0xa07936, 0xb82b3e};
bool g_propertyAddHooked = false, g_propertyRemoveHooked = false;
uintptr_t g_exeBase = 0;

void PropertyChange(PropertyAddFn* orig, bool remove, UObject* manager, UObject* property, UObject* target, uintptr_t caller) {
    ++g_depth;
    bool allow = true;
    for (size_t i = 0; i < g_modules.size() && allow; ++i)
        if (g_modules[i].propertyAdd) allow = g_modules[i].propertyAdd(manager, property, target, caller, true, remove);
    --g_depth;
    if (!allow) return;
    orig(manager, property, target);
    ++g_depth;
    for (size_t i = 0; i < g_modules.size(); ++i)
        if (g_modules[i].propertyAdd) g_modules[i].propertyAdd(manager, property, target, caller, false, remove);
    --g_depth;
}

void PropertyAddHook(UObject* manager, UObject* property, UObject* target) {
    PropertyChange(g_propertyAddOrig, false, manager, property, target, reinterpret_cast<uintptr_t>(_ReturnAddress()) - g_exeBase);
}

void PropertyRemoveHook(UObject* manager, UObject* property, UObject* target) {
    PropertyChange(g_propertyRemoveOrig, true, manager, property, target, reinterpret_cast<uintptr_t>(_ReturnAddress()) - g_exeBase);
}

using DestroyActorFn = uint32_t(void* world, UObject* actor, uint32_t netForce, uint32_t modifyLevel);
DestroyActorFn* g_destroyActorOrig = nullptr;
constexpr uintptr_t kDestroyActorRva = 0x3facd0;
constexpr uintptr_t kDestroyActorCallRvas[] = {0x503f84, 0xb488c7, 0xb584d1};
bool g_destroyActorHooked = false;
uintptr_t g_destroyExeBase = 0;

uint32_t DestroyActorHook(void* world, UObject* actor, uint32_t netForce, uint32_t modifyLevel) {
    uintptr_t const caller = reinterpret_cast<uintptr_t>(_ReturnAddress()) - g_destroyExeBase;
    ++g_depth;
    bool allow = true;
    for (size_t i = 0; i < g_modules.size() && allow; ++i)
        if (g_modules[i].allowDestroy) allow = g_modules[i].allowDestroy(actor, caller);
    --g_depth;
    return allow ? g_destroyActorOrig(world, actor, netForce, modifyLevel) : 0;
}

void HookDestroyActor() {
    auto* base = reinterpret_cast<BYTE*>(GetModuleHandleW(nullptr));
    g_destroyExeBase = reinterpret_cast<uintptr_t>(base);
    if (!CallsAt(base, kDestroyActorCallRvas, std::size(kDestroyActorCallRvas), kDestroyActorRva, "MECoopLoader_DestroyActor")) return;
    SPIReturn rc = g_spi->InstallHook("MECoopLoader_DestroyActor", base + kDestroyActorRva, reinterpret_cast<void*>(&DestroyActorHook),
                                      reinterpret_cast<void**>(&g_destroyActorOrig));
    g_destroyActorHooked = rc == SPIReturn::Success;
    Log("MECoopLoader_DestroyActor hook at rva 0x%llx: %s", static_cast<unsigned long long>(kDestroyActorRva), g_destroyActorHooked ? "ok" : "WARNING FAILED");
}

void HookPropertyAdd() {
    auto* base = reinterpret_cast<BYTE*>(GetModuleHandleW(nullptr));
    g_exeBase = reinterpret_cast<uintptr_t>(base);
    if (!CallsAt(base, kPropertyAddCallRvas, std::size(kPropertyAddCallRvas), kPropertyAddRva, "MECoopLoader_PropertyAdd")) return;
    if (!CallsAt(base, kPropertyRemoveCallRvas, std::size(kPropertyRemoveCallRvas), kPropertyRemoveRva, "MECoopLoader_PropertyRemove")) return;
    SPIReturn rc = g_spi->InstallHook("MECoopLoader_PropertyAdd", base + kPropertyAddRva, reinterpret_cast<void*>(&PropertyAddHook),
                                      reinterpret_cast<void**>(&g_propertyAddOrig));
    g_propertyAddHooked = rc == SPIReturn::Success;
    Log("MECoopLoader_PropertyAdd hook at rva 0x%llx: %s", static_cast<unsigned long long>(kPropertyAddRva), g_propertyAddHooked ? "ok" : "WARNING FAILED");
    rc = g_spi->InstallHook("MECoopLoader_PropertyRemove", base + kPropertyRemoveRva, reinterpret_cast<void*>(&PropertyRemoveHook),
                            reinterpret_cast<void**>(&g_propertyRemoveOrig));
    g_propertyRemoveHooked = rc == SPIReturn::Success;
    Log("MECoopLoader_PropertyRemove hook at rva 0x%llx: %s", static_cast<unsigned long long>(kPropertyRemoveRva),
        g_propertyRemoveHooked ? "ok" : "WARNING FAILED");
}

void HookStartCheck() {
    auto* base = reinterpret_cast<BYTE*>(GetModuleHandleW(nullptr));
    static BYTE const kCall[] = {0xff, 0x90, 0x10, 0x04, 0x00, 0x00};
    bool ok = memcmp(base + kStartCheckCallRva, kCall, sizeof kCall) == 0 && kStartCheckCallRva + sizeof kCall == kStartCheckReturnRva;
    for (uintptr_t vt : kReleaseActiveVtableRvas) {
        uintptr_t slot = 0;
        memcpy(&slot, base + vt + 0x410, sizeof slot);
        ok = ok && slot == reinterpret_cast<uintptr_t>(base + kReleaseActiveRva);
    }
    if (!ok) {
        Log("MECoopLoader_StartCheck: WARNING the start step's call or the behaviours' slot isn't where expected (another build?): not hooked");
        return;
    }
    SPIReturn rc = g_spi->InstallHook("MECoopLoader_StartCheck", base + kReleaseActiveRva, reinterpret_cast<void*>(&ReleaseActiveHook),
                                      reinterpret_cast<void**>(&g_releaseActiveOrig));
    if (rc == SPIReturn::Success) g_hooks |= MECOOP_HOOK_STARTCHECK;
    Log("MECoopLoader_StartCheck hook at rva 0x%llx: %s", static_cast<unsigned long long>(kReleaseActiveRva), rc == SPIReturn::Success ? "ok" : "WARNING FAILED");
}

using ReviveCopyFn = uintptr_t(UObject* pawn);
ReviveCopyFn* g_reviveCopyOrig = nullptr;
constexpr uintptr_t kReviveCopyRva = 0xa98c70;
constexpr uintptr_t kReviveCopyCallRvas[] = {0xaab89c, 0xc8147d, 0xc81754, 0xc8185b, 0xc81bf0, 0xc81e15};
bool PawnDead(UObject* pawn) {
    auto* behavior = pawn ? *reinterpret_cast<BYTE**>(reinterpret_cast<BYTE*>(pawn) + 0x7d4) : nullptr;
    return behavior && (behavior[0x274] & 0x40);
}
uintptr_t ReviveCopyHook(UObject* pawn) {
    uintptr_t const caller = reinterpret_cast<uintptr_t>(__builtin_return_address(0)) - g_imageBase;
    bool const dead = PawnDead(pawn);
    ++g_depth;
    if (dead)
        for (size_t i = 0; i < g_modules.size(); ++i)
            if (g_modules[i].allowResurrect && !g_modules[i].allowResurrect(pawn, caller)) {
                --g_depth;
                return 0;
            }
    uintptr_t r = g_reviveCopyOrig(pawn);
    if (dead && !PawnDead(pawn))
        for (size_t i = 0; i < g_modules.size(); ++i)
            if (g_modules[i].resurrect) g_modules[i].resurrect(pawn);
    --g_depth;
    return r;
}

void HookReviveCopy() {
    auto* base = reinterpret_cast<BYTE*>(GetModuleHandleW(nullptr));
    if (!CallsAt(base, kReviveCopyCallRvas, std::size(kReviveCopyCallRvas), kReviveCopyRva, "MECoopLoader_ReviveCopy")) return;
    SPIReturn rc = g_spi->InstallHook("MECoopLoader_ReviveCopy", base + kReviveCopyRva, reinterpret_cast<void*>(&ReviveCopyHook),
                                      reinterpret_cast<void**>(&g_reviveCopyOrig));
    if (rc == SPIReturn::Success) g_hooks |= MECOOP_HOOK_REVIVECOPY;
    Log("MECoopLoader_ReviveCopy hook at rva 0x%llx: %s", static_cast<unsigned long long>(kReviveCopyRva), rc == SPIReturn::Success ? "ok" : "WARNING FAILED");
}

using ActorBoolFn = uintptr_t(UObject* actor, uint32_t value);
ActorBoolFn* g_setHiddenOrig = nullptr;
ActorBoolFn* g_setActiveOrig = nullptr;
constexpr uintptr_t kSetHiddenRva = 0x2bf170, kSetActiveRva = 0x2bcb70;
constexpr uintptr_t kSetHiddenCallRvas[] = {0x36ba3a, 0xa7d282, 0xbfc20a};
constexpr uintptr_t kSetActiveSlotRvas[] = {0xfd4318, 0x104ea58, 0x12ebff0};
bool ActorHiddenBit(UObject* actor) {
    return actor && (reinterpret_cast<BYTE*>(actor)[0x270] & 0x2);
}
uintptr_t ActorHiddenCall(ActorBoolFn* original, UObject* actor, uint32_t value) {
    bool const before = ActorHiddenBit(actor);
    ++g_depth;
    uintptr_t r = original(actor, value);
    bool const after = ActorHiddenBit(actor);
    if (after != before)
        for (size_t i = 0; i < g_modules.size(); ++i)
            if (g_modules[i].actorHidden) g_modules[i].actorHidden(actor, after);
    --g_depth;
    return r;
}
uintptr_t SetHiddenHook(UObject* actor, uint32_t hidden) {
    return ActorHiddenCall(g_setHiddenOrig, actor, hidden);
}
uintptr_t SetActiveHook(UObject* actor, uint32_t active) {
    return ActorHiddenCall(g_setActiveOrig, actor, active);
}

void HookActorHidden() {
    auto* base = reinterpret_cast<BYTE*>(GetModuleHandleW(nullptr));
    if (!CallsAt(base, kSetHiddenCallRvas, std::size(kSetHiddenCallRvas), kSetHiddenRva, "MECoopLoader_ActorHidden")) return;
    for (uintptr_t slot : kSetActiveSlotRvas)
        if (*reinterpret_cast<BYTE* const*>(base + slot) != base + kSetActiveRva)
            return Log("MECoopLoader_ActorHidden: WARNING the slot at rva 0x%llx doesn't hold SetActive (another build?): not hooked",
                       static_cast<unsigned long long>(slot));
    SPIReturn a = g_spi->InstallHook("MECoopLoader_SetHidden", base + kSetHiddenRva, reinterpret_cast<void*>(&SetHiddenHook),
                                     reinterpret_cast<void**>(&g_setHiddenOrig));
    SPIReturn b = a == SPIReturn::Success ? g_spi->InstallHook("MECoopLoader_SetActive", base + kSetActiveRva, reinterpret_cast<void*>(&SetActiveHook),
                                                               reinterpret_cast<void**>(&g_setActiveOrig))
                                          : a;
    if (a == SPIReturn::Success && b == SPIReturn::Success) g_hooks |= MECOOP_HOOK_ACTORHIDDEN;
    Log("MECoopLoader_ActorHidden hooks at rva 0x%llx and 0x%llx: %s", static_cast<unsigned long long>(kSetHiddenRva),
        static_cast<unsigned long long>(kSetActiveRva), a == SPIReturn::Success && b == SPIReturn::Success ? "ok" : "WARNING FAILED");
}

using MovieSkipFn = void(void* player);
MovieSkipFn* g_movieSkipOrig = nullptr;
constexpr uintptr_t kMovieSkipRva = 0x83a3e0;
constexpr uintptr_t kMovieSkipSlotRvas[] = {0x12220c8 + 0x148, 0x11af3d0 + 0x148};
void MovieSkipHook(void* player) {
    if (g_movieSkipBlock.load(std::memory_order_relaxed)) {
        g_movieSkipsBlocked.fetch_add(1, std::memory_order_relaxed);
        return;
    }
    g_movieSkipsPassed.fetch_add(1, std::memory_order_relaxed);
    g_movieSkipOrig(player);
}

void HookMovieSkip() {
    auto* base = reinterpret_cast<BYTE*>(GetModuleHandleW(nullptr));
    for (uintptr_t slot : kMovieSkipSlotRvas)
        if (*reinterpret_cast<BYTE* const*>(base + slot) != base + kMovieSkipRva)
            return Log("MECoopLoader_MovieSkip: WARNING the slot at rva 0x%llx doesn't hold the skip (another build?): not hooked",
                       static_cast<unsigned long long>(slot));
    SPIReturn rc = g_spi->InstallHook("MECoopLoader_MovieSkip", base + kMovieSkipRva, reinterpret_cast<void*>(&MovieSkipHook),
                                      reinterpret_cast<void**>(&g_movieSkipOrig));
    if (rc == SPIReturn::Success) g_hooks |= MECOOP_HOOK_MOVIESKIP;
    Log("MECoopLoader_MovieSkip hook at rva 0x%llx: %s", static_cast<unsigned long long>(kMovieSkipRva), rc == SPIReturn::Success ? "ok" : "WARNING FAILED");
}

void HookResurrect() {
    auto* base = reinterpret_cast<BYTE*>(GetModuleHandleW(nullptr));
    if (!CallsAt(base, kResurrectCallRvas, std::size(kResurrectCallRvas), kResurrectRva, "MECoopLoader_Resurrect")) return;
    SPIReturn rc = g_spi->InstallHook("MECoopLoader_Resurrect", base + kResurrectRva, reinterpret_cast<void*>(&ResurrectHook), reinterpret_cast<void**>(&g_resurrectOrig));
    if (rc == SPIReturn::Success) g_hooks |= MECOOP_HOOK_RESURRECT;
    Log("MECoopLoader_Resurrect hook at rva 0x%llx: %s", static_cast<unsigned long long>(kResurrectRva), rc == SPIReturn::Success ? "ok" : "WARNING FAILED");
}

void HookSquadLoops() {
    auto* base = reinterpret_cast<BYTE*>(GetModuleHandleW(nullptr));
    if (!CallsAt(base, kSquadStateLoopCallRvas, std::size(kSquadStateLoopCallRvas), kSquadStateLoopRva, "MECoopLoader_SquadLoops") ||
        !CallsAt(base, kSquadConversationLoopCallRvas, std::size(kSquadConversationLoopCallRvas), kSquadConversationLoopRva, "MECoopLoader_SquadLoops"))
        return;
    SPIReturn state = g_spi->InstallHook("MECoopLoader_SquadStateLoop", base + kSquadStateLoopRva, reinterpret_cast<void*>(&SquadStateLoopHook), reinterpret_cast<void**>(&g_squadStateLoopOrig));
    SPIReturn conversation = g_spi->InstallHook("MECoopLoader_SquadConversationLoop", base + kSquadConversationLoopRva, reinterpret_cast<void*>(&SquadConversationLoopHook), reinterpret_cast<void**>(&g_squadConversationLoopOrig));
    bool const both = state == SPIReturn::Success && conversation == SPIReturn::Success;
    if (both) g_hooks |= MECOOP_HOOK_SQUADLOOPS;
    Log("MECoopLoader_SquadLoops hooks at rva 0x%llx and 0x%llx: %s", static_cast<unsigned long long>(kSquadStateLoopRva), static_cast<unsigned long long>(kSquadConversationLoopRva),
        both ? "ok" : "WARNING FAILED");
}

void HookLoadPackage() {
    auto* base = reinterpret_cast<BYTE*>(GetModuleHandleW(nullptr));
    g_imageBase = reinterpret_cast<uintptr_t>(base);
    if (!CallsAt(base, &kLoadPackageInPlaceCallRva, 1, kLoadPackageRva, "MECoopLoader_InPlaceLoad")) return;
    SPIReturn rc = g_spi->InstallHook("MECoopLoader_InPlaceLoad", base + kLoadPackageRva, reinterpret_cast<void*>(&LoadPackageHook),
                                      reinterpret_cast<void**>(&g_loadPackageOrig));
    if (rc == SPIReturn::Success) g_hooks |= MECOOP_HOOK_INPLACELOAD;
    Log("MECoopLoader_InPlaceLoad hook at rva 0x%llx: %s", static_cast<unsigned long long>(kLoadPackageRva),
        rc == SPIReturn::Success ? "ok" : "WARNING FAILED");
}

void HookGarbageCollect() {
    auto* base = reinterpret_cast<BYTE*>(GetModuleHandleW(nullptr));
    g_imageBase = reinterpret_cast<uintptr_t>(base);
    if (!CallsAt(base, &kCollectGarbagePeriodicCallRva, 1, kCollectGarbageRva, "MECoopLoader_GarbageCollect")) return;
    SPIReturn rc = g_spi->InstallHook("MECoopLoader_GarbageCollect", base + kCollectGarbageRva, reinterpret_cast<void*>(&CollectGarbageHook),
                                      reinterpret_cast<void**>(&g_collectGarbageOrig));
    if (rc == SPIReturn::Success) g_hooks |= MECOOP_HOOK_GARBAGECOLLECT;
    Log("MECoopLoader_GarbageCollect hook at rva 0x%llx: %s", static_cast<unsigned long long>(kCollectGarbageRva),
        rc == SPIReturn::Success ? "ok" : "WARNING FAILED");
}

void HookProfileSave() {
    auto* base = reinterpret_cast<BYTE*>(GetModuleHandleW(nullptr));
    if (!CallsAt(base, kProfileSaveCallRvas, std::size(kProfileSaveCallRvas), kProfileSaveRva, "MECoopLoader_ProfileSave")) return;
    SPIReturn rc = g_spi->InstallHook("MECoopLoader_ProfileSave", base + kProfileSaveRva, reinterpret_cast<void*>(&ProfileSaveHook),
                                      reinterpret_cast<void**>(&g_profileSaveOrig));
    if (rc == SPIReturn::Success) g_hooks |= MECOOP_HOOK_PROFILESAVE;
    Log("MECoopLoader_ProfileSave hook at rva 0x%llx: %s", static_cast<unsigned long long>(kProfileSaveRva),
        rc == SPIReturn::Success ? "ok" : "WARNING FAILED");
}

using EngineLoopExitFn = void(void* loop);
EngineLoopExitFn* g_engineLoopExitOrig = nullptr;
constexpr uintptr_t kEngineLoopExitRva = 0x9b7980;
constexpr uintptr_t kEngineLoopExitCallRvas[] = {0x9b8dbc, 0x9b6fc4};
constexpr uintptr_t kEngineLoopExitLoopReturnRva = 0x9b8dc1;

void EngineLoopExitHook(void* loop) {
    static bool told = false;
    uintptr_t const caller = reinterpret_cast<uintptr_t>(__builtin_return_address(0)) - g_imageBase;
    if (caller != kEngineLoopExitLoopReturnRva)
        Log("MECoopLoader_GameExit: the engine loop's Exit from rva 0x%llx (an exception's unwinding): the modules not told", static_cast<unsigned long long>(caller));
    else if (!std::exchange(told, true)) {
        Log("MECoopLoader_GameExit: the game exits (the engine loop's Exit; exit flag %d): the modules told", *reinterpret_cast<int const*>(g_imageBase + kRequestingExitRva));
        ++g_depth;
        for (size_t i = 0; i < g_modules.size(); ++i)
            if (g_modules[i].gameExit) g_modules[i].gameExit();
        --g_depth;
        Log("MECoopLoader_GameExit: the modules are done; the engine's exit runs");
    }
    g_engineLoopExitOrig(loop);
}

void HookGameExit() {
    auto* base = reinterpret_cast<BYTE*>(GetModuleHandleW(nullptr));
    g_imageBase = reinterpret_cast<uintptr_t>(base);
    if (!CallsAt(base, kEngineLoopExitCallRvas, std::size(kEngineLoopExitCallRvas), kEngineLoopExitRva, "MECoopLoader_GameExit")) return;
    SPIReturn rc = g_spi->InstallHook("MECoopLoader_GameExit", base + kEngineLoopExitRva, reinterpret_cast<void*>(&EngineLoopExitHook),
                                      reinterpret_cast<void**>(&g_engineLoopExitOrig));
    Log("MECoopLoader_GameExit hook at rva 0x%llx: %s", static_cast<unsigned long long>(kEngineLoopExitRva),
        rc == SPIReturn::Success ? "ok" : "WARNING FAILED");
}

void HookKismetClock() {
    auto* base = reinterpret_cast<BYTE*>(GetModuleHandleW(nullptr));
    for (size_t i = 0; i < std::size(kKismetClockReturnRvas); ++i) {
        BYTE* call = base + kKismetClockReturnRvas[i] - 5;
        int32_t rel = 0;
        memcpy(&rel, call + 1, sizeof rel);
        if (call[0] != 0xE8 || call + 5 + rel != base + kGetTimeSecondsRva)
            return Log("MECoopLoader_KismetClock: WARNING the call before rva 0x%llx isn't where expected (another build?): not hooked",
                       static_cast<unsigned long long>(kKismetClockReturnRvas[i]));
        g_kismetClockSites[i] = reinterpret_cast<uintptr_t>(base + kKismetClockReturnRvas[i]);
    }
    SPIReturn rc = g_spi->InstallHook("MECoopLoader_KismetClock", base + kGetTimeSecondsRva, reinterpret_cast<void*>(&GetTimeSecondsHook),
                                      reinterpret_cast<void**>(&g_getTimeSecondsOrig));
    if (rc == SPIReturn::Success) g_hooks |= MECOOP_HOOK_KISMETCLOCK;
    Log("MECoopLoader_KismetClock hook at rva 0x%llx (%zu Kismet sites): %s", static_cast<unsigned long long>(kGetTimeSecondsRva),
        std::size(kKismetClockReturnRvas), rc == SPIReturn::Success ? "ok" : "WARNING FAILED");
}

void HookLoadingMovie() {
    auto* base = reinterpret_cast<BYTE*>(GetModuleHandleW(nullptr));
    for (uintptr_t rva : kPlayLoadingMovieCallRvas) {
        BYTE* call = base + rva;
        int32_t rel = 0;
        memcpy(&rel, call + 1, sizeof rel);
        if (call[0] != 0xE8 || call + 5 + rel != base + kPlayLoadingMovieRva)
            return Log("MECoopLoader_LoadingMovie: WARNING the call at rva 0x%llx isn't where expected (another build?): not hooked",
                       static_cast<unsigned long long>(rva));
    }
    SPIReturn rc = g_spi->InstallHook("MECoopLoader_LoadingMovie", base + kPlayLoadingMovieRva, reinterpret_cast<void*>(&PlayLoadingMovieHook),
                                      reinterpret_cast<void**>(&g_playLoadingMovieOrig));
    if (rc == SPIReturn::Success) g_hooks |= MECOOP_HOOK_LOADINGMOVIE;
    Log("MECoopLoader_LoadingMovie hook at rva 0x%llx: %s", static_cast<unsigned long long>(kPlayLoadingMovieRva),
        rc == SPIReturn::Success ? "ok" : "WARNING FAILED");
}

void HookVtableSlot(char const* name, uint32_t bit, UObject* object, size_t offset, void* detour, void** original,
                    uintptr_t expectedRva = 0) {
    if (!object) return Log("%s: WARNING no object: not hooked", name);
    auto* base = reinterpret_cast<BYTE*>(GetModuleHandleW(nullptr));
    auto* nt = reinterpret_cast<IMAGE_NT_HEADERS64*>(base + reinterpret_cast<IMAGE_DOS_HEADER*>(base)->e_lfanew);
    void* target = (*reinterpret_cast<void***>(object))[offset / 8];
    auto t = reinterpret_cast<BYTE*>(target);
    if (t < base || t >= base + nt->OptionalHeader.SizeOfImage) return Log("%s: WARNING vtable entry %p outside the exe: not hooked", name, target);
    if (expectedRva && t != base + expectedRva)
        return Log("%s: WARNING vtable entry at rva 0x%llx, expected 0x%llx (another build?): not hooked", name,
                   static_cast<unsigned long long>(t - base), static_cast<unsigned long long>(expectedRva));
    SPIReturn rc = g_spi->InstallHook(name, target, detour, original);
    if (rc == SPIReturn::Success) g_hooks |= bit;
    Log("%s hook at rva 0x%llx: %s", name, static_cast<unsigned long long>(t - base), rc == SPIReturn::Success ? "ok" : "WARNING FAILED");
}

void HookNatives() {
    g_nativeHooksTried = true;
    UObject* event = UObject::FindObject<UObject>(L"SequenceEvent Engine.Default__SequenceEvent");
    UObject* world = UObject::FindObject<UObject>(L"BioWorldInfo SFXGame.Default__BioWorldInfo");
    if (!event || !world) {
        g_nativeHooksTried = false;
        return;
    }
    HookVtableSlot("MECoopLoader_ActivateEvent", MECOOP_HOOK_ACTIVATEEVENT, event, 0x488, reinterpret_cast<void*>(&ActivateEventHook),
                   reinterpret_cast<void**>(&g_activateEventOrig), kActivateEventRva);
    HookVtableSlot("MECoopLoader_SequenceUpdate", MECOOP_HOOK_SEQUENCEUPDATE, UObject::FindObject<UObject>(L"Sequence Engine.Default__Sequence"),
                   0x400, reinterpret_cast<void*>(&SequenceUpdateHook), reinterpret_cast<void**>(&g_sequenceUpdateOrig), kSequenceUpdateRva);
    HookVtableSlot("MECoopLoader_StartConversation", MECOOP_HOOK_STARTCONVERSATION, world, 0x9d8, reinterpret_cast<void*>(&StartConversationHook),
                   reinterpret_cast<void**>(&g_startConversationOrig));
    HookVtableSlot("MECoopLoader_EndConversation", MECOOP_HOOK_ENDCONVERSATION, world, 0x9e0, reinterpret_cast<void*>(&EndConversationHook),
                   reinterpret_cast<void**>(&g_endConversationOrig));
    HookVtableSlot("MECoopLoader_PlayerVariable", MECOOP_HOOK_PLAYERVARIABLE,
                   UObject::FindObject<UObject>(L"SeqVar_Player Engine.Default__SeqVar_Player"), 0x3b8,
                   reinterpret_cast<void*>(&PlayerVariableHook), reinterpret_cast<void**>(&g_playerVariableOrig));
    HookVtableSlot("MECoopLoader_FindByTag", MECOOP_HOOK_FINDBYTAG,
                   UObject::FindObject<UObject>(L"BioSeqVar_ObjectFindByTag SFXGame.Default__BioSeqVar_ObjectFindByTag"), 0x3b8,
                   reinterpret_cast<void*>(&FindByTagHook), reinterpret_cast<void**>(&g_findByTagOrig), 0xaf2100);
    HookVtableSlot("MECoopLoader_FindByTagList", MECOOP_HOOK_FINDBYTAGLIST,
                   UObject::FindObject<UObject>(L"BioSeqVar_ObjectListFindByTag SFXGame.Default__BioSeqVar_ObjectListFindByTag"), 0x3b8,
                   reinterpret_cast<void*>(&FindByTagListHook), reinterpret_cast<void**>(&g_findByTagListOrig), 0xaf25a0);
    HookVtableSlot("MECoopLoader_RandomInt", MECOOP_HOOK_RANDOMINT, UObject::FindObject<UObject>(L"SeqVar_RandomInt Engine.Default__SeqVar_RandomInt"),
                   0x400, reinterpret_cast<void*>(&RandomIntHook), reinterpret_cast<void**>(&g_randomIntOrig));
    HookVtableSlot("MECoopLoader_RandomFloat", MECOOP_HOOK_RANDOMFLOAT,
                   UObject::FindObject<UObject>(L"SeqVar_RandomFloat Engine.Default__SeqVar_RandomFloat"), 0x400,
                   reinterpret_cast<void*>(&RandomFloatHook), reinterpret_cast<void**>(&g_randomFloatOrig));
    HookVtableSlot("MECoopLoader_AimNodeTick", MECOOP_HOOK_AIMNODE,
                   UObject::FindObject<UObject>(L"BioAnimNodeBlendByAim SFXGame.Default__BioAnimNodeBlendByAim"), 0x318,
                   reinterpret_cast<void*>(&AimNodeTickHook), reinterpret_cast<void**>(&g_aimNodeTickOrig));
    HookLoadGame();
    HookKismetClock();
    HookLevelVisibility();
    HookGarbageCollect();
    HookLoadPackage();
    HookResurrect();
    HookReviveCopy();
    HookActorHidden();
    HookMovieSkip();
    HookConversationTest();
    HookStartCheck();
    HookPortArms();
    HookGrenadeTarget();
    HookMotionBlurScale();
    HookPropertyAdd();
    HookDestroyActor();
    HookSquadLoops();
    HookProfileSave();
    HookGameExit();
    HookLoadingMovie();
    HookMovieEvent();
    HookClipEvent();
    HookRand();
}

void HookFrame() {
    if (!GEngine || !*GEngine || !(*GEngine)->Client) return;
    g_frameHooksTried = true;
    HookVtableSlot("MECoopLoader_ClientTick", MECOOP_HOOK_CLIENTTICK, (*GEngine)->Client, 0x2c8, reinterpret_cast<void*>(&ClientTickHook),
                   reinterpret_cast<void**>(&g_clientTickOrig), kClientTickRva);
    HookVtableSlot("MECoopLoader_FrameEnd", MECOOP_HOOK_FRAMEEND, *GEngine, 0x2c0, reinterpret_cast<void*>(&EngineTickHook),
                   reinterpret_cast<void**>(&g_engineTickOrig), kEngineTickRva);
    HookVtableSlot("MECoopLoader_MapLoad", MECOOP_HOOK_MAPLOAD, *GEngine, 0x410, reinterpret_cast<void*>(&LoadMapHook),
                   reinterpret_cast<void**>(&g_loadMapOrig), kLoadMapRva);
}

void ProcessEventHook(UObject* self, UFunction* function, void* parms, void* result) {
    ++g_depth;
    if (!g_gameThread) g_gameThread = GetCurrentThreadId();
    if (g_depth == 1 && !g_nativeHooksTried && EngineReady()) HookNatives();
    if (g_depth == 1 && !g_frameHooksTried && g_nativeHooksTried) HookFrame();
    for (size_t i = 0; i < g_modules.size(); ++i)
        if (g_modules[i].processEvent) g_modules[i].processEvent(self, function, parms, result);
    g_processEventOrig(self, function, parms, result);
    --g_depth;
}

void ProcessInternalHook(UObject* self, FFrame* stack, void* result) {
    ++g_depth;
    for (size_t i = 0; i < g_modules.size(); ++i)
        if (g_modules[i].processInternal) g_modules[i].processInternal(self, stack);
    bool handled = false;
    for (size_t i = 0; i < g_modules.size() && !handled; ++i)
        handled = g_modules[i].scriptOverride && g_modules[i].scriptOverride(self, stack, result);
    if (!handled) g_processInternalOrig(self, stack, result);
    for (size_t i = 0; i < g_modules.size(); ++i)
        if (g_modules[i].processInternalEnd) g_modules[i].processInternalEnd(self, stack);
    --g_depth;
}

}

MECOOP_MODULE_EXPORT void MECoopLoaderEnter() { ++g_depth; }
MECOOP_MODULE_EXPORT void MECoopLoaderLeave() { --g_depth; }
MECOOP_MODULE_EXPORT uint32_t MECoopLoaderHooks() { return g_hooks; }
MECOOP_MODULE_EXPORT uint32_t MECoopLoaderCollectGate() { return 1; }
MECOOP_MODULE_EXPORT bool MECoopLoaderClipEventHooked() { return g_clipEventHooked; }
MECOOP_MODULE_EXPORT uint32_t MECoopLoaderDestroyGate() { return g_destroyActorHooked ? 1u : 0u; }
MECOOP_MODULE_EXPORT uint32_t MECoopLoaderPropertyAdd() { return g_propertyAddHooked && g_propertyRemoveHooked ? 2u : 0u; }
MECOOP_MODULE_EXPORT uint32_t MECoopLoaderGrenadeTarget() { return g_grenadeTargetHooked ? 1u : 0u; }
MECOOP_MODULE_EXPORT uint32_t MECoopLoaderMotionBlurScale() { return g_motionBlurScaleHooked ? 1u : 0u; }
MECOOP_MODULE_EXPORT void MECoopLoaderSetKismetClock(bool on, float timeSeconds) {
    g_kismetClock = timeSeconds;
    g_kismetClockOn.store(on, std::memory_order_relaxed);
}
MECOOP_MODULE_EXPORT void MECoopLoaderSetMovieSkipBlock(bool block) {
    g_movieSkipBlock.store(block, std::memory_order_relaxed);
}
MECOOP_MODULE_EXPORT void MECoopLoaderMovieSkips(uint32_t* blocked, uint32_t* passed) {
    if (blocked) *blocked = g_movieSkipsBlocked.load(std::memory_order_relaxed);
    if (passed) *passed = g_movieSkipsPassed.load(std::memory_order_relaxed);
}
MECOOP_MODULE_EXPORT MECoopLogFile* MECoopLoaderLogOpen(wchar_t const* path) {
    return logwriter::Open(path);
}
MECOOP_MODULE_EXPORT void MECoopLoaderLogText(MECoopLogFile* file, char const* text, size_t size, size_t stampSize) {
    logwriter::Line(file, text, size, stampSize);
}
MECOOP_MODULE_EXPORT void MECoopLoaderLogCrash() {
    logwriter::Crash();
}
MECOOP_MODULE_EXPORT void MECoopLoaderLogHold(MECoopLogFile* file, uint32_t ms, uint32_t mode) {
    logwriter::Hold(file, ms, mode);
}
MECOOP_MODULE_EXPORT void MECoopLoaderLogLimit(MECoopLogFile* file, uint32_t bytes) {
    logwriter::Limit(file, bytes);
}
MECOOP_MODULE_EXPORT bool MECoopLoaderLogStats(MECoopLogFile* file, MECoopLogStats* stats) {
    return logwriter::Stats(file, stats);
}
MECOOP_MODULE_EXPORT bool MECoopLoaderSaveProfile() {
    if (!g_profileSaveOrig || !g_profileSaveSelf) return false;
    int result = g_profileSaveOrig(g_profileSaveSelf, 0);
    Log("MECoopLoader_ProfileSave: a module's owed save: %s", result ? "done" : "WARNING it failed");
    return result != 0;
}

SPI_IMPLEMENT_ATTACH {
    g_spi = InterfacePtr;
    if (!LogOpen(DataDir() + L"loader.log")) OutputDebugStringW(L"MECoopLoader: loader.log can't be opened: no log\n");
    SYSTEMTIME local;
    GetLocalTime(&local);
    Log("MECoopLoader attached, pid=%lu instance=%s, %04u-%02u-%02u", GetCurrentProcessId(), ToUtf8(InstanceName()).c_str(), local.wYear, local.wMonth, local.wDay);

    g_modulesDir = ExeDir() + L"MECoop\\modules\\";
    g_loadedDir = g_modulesDir + L".loaded\\";
    CreateDirectoryW((ExeDir() + L"MECoop\\").c_str(), nullptr);
    CreateDirectoryW(g_modulesDir.c_str(), nullptr);
    CreateDirectoryW(g_loadedDir.c_str(), nullptr);

    WIN32_FIND_DATAW fd;
    HANDLE find = FindFirstFileW((g_loadedDir + L"*").c_str(), &fd);
    if (find != INVALID_HANDLE_VALUE) {
        do {
            if (!(fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)) DeleteFileW((g_loadedDir + fd.cFileName).c_str());
        } while (FindNextFileW(find, &fd));
        FindClose(find);
    }

    if (!ResolveEngine(InterfacePtr)) {
        Log("engine resolve failed; not hooking");
        return false;
    }
    g_hooks |= MECOOP_HOOK_SCRIPTEND;
    ScanModules();
    SPIReturn rc = InterfacePtr->InstallHook("MECoopLoader_ProcessEvent", reinterpret_cast<void*>(ProcessEventTarget()),
                                             reinterpret_cast<void*>(&ProcessEventHook),
                                             reinterpret_cast<void**>(&g_processEventOrig));
    if (rc != SPIReturn::Success) {
        Log("ProcessEvent hook failed rc=%d", static_cast<int>(rc));
        g_hooks &= ~uint32_t{MECOOP_HOOK_SCRIPTEND};
        return false;
    }
    rc = InterfacePtr->InstallHook("MECoopLoader_ProcessInternal", reinterpret_cast<void*>(ProcessInternalTarget()),
                                   reinterpret_cast<void*>(&ProcessInternalHook),
                                   reinterpret_cast<void**>(&g_processInternalOrig));
    if (rc != SPIReturn::Success) {
        Log("ProcessInternal hook failed rc=%d", static_cast<int>(rc));
        g_hooks &= ~uint32_t{MECOOP_HOOK_SCRIPTEND};
        return false;
    }
    Log("ProcessEvent + ProcessInternal hooked; watching %s", ToUtf8(g_modulesDir).c_str());
    return true;
}

SPI_IMPLEMENT_DETACH {
    (void)InterfacePtr;
    return true;
}
