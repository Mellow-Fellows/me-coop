// Copyright © 2026 Konstantin Köppe and Dominik König (Mellow Fellows) and contributors (see CONTRIBUTORS)
// SPDX-License-Identifier: LicenseRef-MellowFellows-Noncommercial-1.0
// See LICENSE.md.
#include <windows.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <sstream>
#include <string>
#include <vector>

#include "LESDK/Headers.hpp"
#include "agree.hpp"
#include "areamap.hpp"
#include "tutorialbox.hpp"
#include "focus.hpp"
#include "core/net/signs.hpp"
#include "core/session/inbox.hpp"
#include "core/ui/owncolour.hpp"
#include "core/ui/wheellook.hpp"
#include "core/ui/boxlook.hpp"
#include "core/base/makename.hpp"
#include "core/ui/gfx.hpp"
#include "core/ui/lobby.hpp"
#include "core/lockstep/engine_check.hpp"
#include "core/ui/padicon.hpp"
#include "core/ui/pointers.hpp"
#include "common/engine.hpp"
#include "core/base/log.hpp"
#include "core/session/names.hpp"
#include "core/ui/text.hpp"
#include "common/module_api.hpp"
#include "core/base/reflect.hpp"
#include "companion_input.hpp"
#include "blockbox.hpp"
#include "core/lockstep/collect.hpp"
#include "conversation.hpp"
#include "crash.hpp"
#include "core/lockstep/matinee.hpp"
#include "placeable.hpp"
#include "doorfollow.hpp"
#include "ownsteps.hpp"
#include "pointing.hpp"
#include "travel.hpp"
#include "galaxy.hpp"
#include "journal.hpp"
#include "codex.hpp"
#include "core/base/counters.hpp"
#include "mako.hpp"
#include "physobj.hpp"
#include "uilock.hpp"
#include "movie.hpp"
#include "core/lockstep/kismet.hpp"
#include "kismet_reach.hpp"
#include "kismetbox.hpp"
#include "profileread.hpp"
#include "tutorial.hpp"
#include "hacks.hpp"
#include "loot.hpp"
#include "partnerhover.hpp"
#include "partyselect.hpp"
#include "loadscreen.hpp"
#include "hotbar.hpp"
#include "shots.hpp"
#include "casts.hpp"
#include "statuses.hpp"
#include "grenades.hpp"
#include "cover.hpp"
#include "playeraim.hpp"
#include "medigel.hpp"
#include "heldleave.hpp"
#include "menukey.hpp"
#include "savescan.hpp"
#include "menusound.hpp"
#include "soundprobe.hpp"
#include "knockrecord.hpp"
#include "knockwatch.hpp"
#include "probes.hpp"
#include "animbranch.hpp"
#include "crouchcam.hpp"
#include "aicosmetics.hpp"
#include "gear.hpp"
#include "progression.hpp"
#include "inventory.hpp"
#include "shop.hpp"
#include "specialization.hpp"
#include "screens.hpp"
#include "slotcatch.hpp"
#include "menu_lock.hpp"
#include "useprompt.hpp"
#include "minigame.hpp"
#include "impact.hpp"
#include "hackwatch.hpp"
#include "hud_slots.hpp"
#include "partnerstatus.hpp"
#include "core/lockstep/levelstate.hpp"
#include "core/lockstep/lockstep.hpp"
#include "menu.hpp"
#include "mirror.hpp"
#include "net.hpp"
#include "core/lockstep/stephooks.hpp"
#include "notice.hpp"
#include "optionspage.hpp"
#include "gameoverlay.hpp"
#include "overlay.hpp"
#include "recorder_items.hpp"
#include "core/session/version.hpp"
#include "core/base/wrap.hpp"

using namespace mecoop;

namespace {

bool g_busy = false;

FILE* OpenDump(wchar_t const* name) {
    std::wstring path = DataDir(L"dumps") + name;
    FILE* f = _wfopen(path.c_str(), L"wb");
    if (!f) Log("cannot open %s", ToUtf8(path).c_str());
    return f;
}

struct PossessState {
    APawn* target = nullptr;
    AController* targetAi = nullptr;
    APawn* shepard = nullptr;
};
PossessState g_possess;

void LogPossession(char const* when) {
    APlayerController* pc = LocalPlayerController();
    Log("[%s] pc->Pawn=%s", when, FullName(pc ? pc->Pawn : nullptr).c_str());
    if (g_possess.target) Log("[%s] target->Controller=%s", when, FullName(g_possess.target->Controller).c_str());
    if (g_possess.shepard) Log("[%s] shepard->Controller=%s", when, FullName(g_possess.shepard->Controller).c_str());
    if (g_possess.targetAi) Log("[%s] old AI->Pawn=%s", when, FullName(g_possess.targetAi->Pawn).c_str());
}

ABioPlayerSquad* FindPlayerSquad() {
    APlayerController* pc = LocalPlayerController();
    auto* world = pc && pc->WorldInfo && pc->WorldInfo->IsA(ABioWorldInfo::StaticClass()) ? static_cast<ABioWorldInfo*>(pc->WorldInfo) : nullptr;
    return world ? world->m_playerSquad : nullptr;
}

bool ReleaseCompanion(APawn* ours);

bool PossessPawn(APawn* target);

bool PossessIndex(long index) {
    ABioPlayerSquad* squad = FindPlayerSquad();
    if (!squad || index < 0 || index >= static_cast<long>(squad->Members.Count())) {
        Log("possess: no squad or bad index %ld", index);
        return false;
    }
    APawn* target = squad->Members.GetData()[index].SquadMember;
    if (!target || target == squad->m_playerPawn) {
        Log("possess: member %ld is %s", index, FullName(target).c_str());
        return false;
    }
    return PossessPawn(target);
}

void InitializePlayerWeapon(AWeapon* weapon, char const* when) {
    if (!weapon || !weapon->IsA(ABioWeaponRanged::StaticClass())) return;
    auto* ranged = static_cast<ABioWeaponRanged*>(weapon);
    if (gear::StatsFromItem(ranged) || !ranged->Instigator || !ranged->Instigator->Controller ||
        !ranged->Instigator->Controller->IsA(APlayerController::StaticClass()))
        return;
    bool const had = ranged->Stats != nullptr;
    unsigned char parms[16] = {};
    CallFunction(ranged, L"InitializeWeapon", parms);
    Log("weapon: %s %s player stats (%s%s)", FullName(ranged).c_str(), ranged->Stats ? "got its" : "got NO", when,
        had ? "; its Stats weren't made from its current item" : "");
}

wrap::Wrapped g_activateWeapon{L"Function SFXGame.BioWeapon.ActivateWeapon"};

UFunction* g_getPrimaryWeaponIndex = nullptr;
unsigned g_primaryWeaponLogged = 0;
bool ScriptOverride(UObject* self, FFrame* stack, void* result) {
    if (!g_getPrimaryWeaponIndex || stack->Node != g_getPrimaryWeaponIndex || !result) return false;
    auto* pc = self->Outer && self->Outer->IsA(APlayerController::StaticClass()) ? static_cast<APlayerController*>(self->Outer) : nullptr;
    APawn* pawn = pc ? pc->Pawn : nullptr;
    if (!pawn || pawn->IsA(ASFXPawn_Player::StaticClass()) || !pawn->IsA(ABioPawn::StaticClass())) return false;
    UBioPawnBehavior* behavior = static_cast<ABioPawn*>(pawn)->m_oBehavior;
    if (!behavior || !behavior->m_oEquipment) return false;
    *static_cast<int*>(result) = behavior->m_oEquipment->m_eQuickSlotCurrent;
    if (g_primaryWeaponLogged++ < 5)
        Log("weapon: %s's current weapon slot %d (GetPrimaryWeaponIndex answered for a companion)", FullName(pawn).c_str(),
            behavior->m_oEquipment->m_eQuickSlotCurrent);
    return true;
}
void ActivateWeaponWrapper(UObject* self, FFrame* stack, void* result) {
    g_activateWeapon.original(self, stack, result);
    InitializePlayerWeapon(static_cast<AWeapon*>(self), "activated");
}

void ViewTargetNow(APlayerController* pc, APawn* pawn) {
    if (!pc || !pawn || (pc->PlayerCamera && pc->PlayerCamera->ViewTarget.Target == pawn)) return;
    APlayerController_execSetViewTarget_Parms view;
    view.NewViewTarget = pawn;
    CallFunction(pc, L"SetViewTarget", &view, true);
}

void PossessKeepingInputIgnores(APlayerController* pc, APawn* pawn) {
    auto* manager = pc->IsA(ABioPlayerController::StaticClass()) ? static_cast<ABioPlayerController*>(pc)->GameModeManager : nullptr;
    int mode = manager ? static_cast<int>(manager->CurrentMode) : -1;
    unsigned char move = pc->bIgnoreMoveInput, look = pc->bIgnoreLookInput;
    alignas(16) unsigned char parms[256] = {};
    auto* p = reinterpret_cast<APlayerController_eventPossess_Parms*>(parms);
    p->aPawn = pawn;
    p->bVehicleTransition = 0;
    net::BeginOurPossess();
    CallFunction(pc, L"Possess", parms);
    net::EndOurPossess();
    if (pc->bIgnoreMoveInput >= move && pc->bIgnoreLookInput >= look) return;
    int now = manager ? static_cast<int>(manager->CurrentMode) : -1;
    if (now != mode) {
        Log("possess: WARNING the game mode went from %d to %d during our controller's Possess: its input ignores (move %u, look %u; before %u, %u) left as they are",
            mode, now, pc->bIgnoreMoveInput, pc->bIgnoreLookInput, move, look);
        net::DivergedHere("our controller's input ignores lowered by its restart during a mode change");
        return;
    }
    Log("possess: our controller's restart cleared its input ignores (move %u, look %u) in game mode %d: kept", move, look, mode);
    if (pc->bIgnoreMoveInput < move) pc->bIgnoreMoveInput = move;
    if (pc->bIgnoreLookInput < look) pc->bIgnoreLookInput = look;
}

bool PossessPawn(APawn* target) {
    APlayerController* pc = LocalPlayerController();
    if (!pc || !target) return Log("possess: no player controller or pawn"), false;
    if (pc->Pawn == target) return true;
    if (ABioPawn* possessed = companion_input::PossessedCompanion(pc); possessed && !ReleaseCompanion(possessed)) return false;

    g_possess = {target, target->Controller, pc->Pawn};
    LogPossession("before");
    alignas(16) unsigned char parms[256] = {};
    if (g_possess.targetAi) CallFunction(g_possess.targetAi, L"UnPossess", parms);
    memset(parms, 0, sizeof parms);
    CallFunction(pc, L"UnPossess", parms);
    PossessKeepingInputIgnores(pc, target);
    ViewTargetNow(pc, target);
    LogPossession("after PC Possess");
    bool ok = pc->Pawn == target;
    g_possess = {};
    if (ok) playeraim::Take(target);
    if (ok && target->IsA(ABioPawn::StaticClass())) {
        UBioPawnBehavior* behavior = static_cast<ABioPawn*>(target)->m_oBehavior;
        UBioEquipment* equipment = behavior ? behavior->m_oEquipment : nullptr;
        for (int slot = 0; equipment && slot < 4; ++slot) InitializePlayerWeapon(equipment->m_QuickSlotArray[slot], "possessed");
    }
    return ok;
}

void CmdTeleport(std::string const& arg, bool summon) {
    long index = -1;
    float dx = 0, dy = 0, dz = 0;
    ABioPlayerSquad* squad = FindPlayerSquad();
    bool parsed = summon ? sscanf(arg.c_str(), "%ld", &index) == 1 : sscanf(arg.c_str(), "%ld %f %f %f", &index, &dx, &dy, &dz) >= 3;
    if (!parsed || !squad || !squad->m_playerPawn || index < 0 || index >= static_cast<long>(squad->Members.Count()))
        return Log("usage: teleport <squad index> <dx> <dy> [dz] | summon <squad index>");
    APawn* pawn = squad->Members.GetData()[index].SquadMember;
    auto* bpc = static_cast<ABioPlayerController*>(LocalPlayerController());
    if (summon && bpc && bpc->GameModeManager && net::InStoryMode())
        return Log("summon: skipped, story mode %d", static_cast<int>(bpc->GameModeManager->CurrentMode));
    FVector base = summon ? squad->m_playerPawn->Location : pawn->Location;
    if (summon) {
        float yaw = static_cast<float>(squad->m_playerPawn->Rotation.Yaw) * 3.14159265f / 32768.0f;
        dx = -150.0f * std::cos(yaw), dy = -150.0f * std::sin(yaw);
    }
    alignas(16) unsigned char parms[32] = {};
    auto* p = reinterpret_cast<AActor_execSetLocation_Parms*>(parms);
    p->NewLocation = {base.X + dx, base.Y + dy, base.Z + dz};
    CallFunction(pawn, L"SetLocation", parms, true);
    bool moved = p->ReturnValue != 0;
    if (summon) {
        memset(parms, 0, sizeof parms);
        reinterpret_cast<AActor_execSetRotation_Parms*>(parms)->NewRotation = {0, squad->m_playerPawn->Rotation.Yaw, 0};
        CallFunction(pawn, L"SetRotation", parms, true);
        net::RequestForcedMove();
    }
    Log("teleport: %s -> (%.0f, %.0f, %.0f), %s", FullName(pawn).c_str(), pawn->Location.X, pawn->Location.Y,
        pawn->Location.Z, moved ? "ok" : "refused");
}

void CmdPossess(std::string const& arg) {
    char* end = nullptr;
    long index = strtol(arg.c_str(), &end, 10);
    if (arg.empty() || *end) return Log("usage: possess <squad index> (see `squad`)");
    PossessIndex(index);
}

void CmdPower(std::string const& name) {
    APlayerController* const pc = LocalPlayerController();
    ABioPawn* companion = companion_input::PossessedCompanion(pc);
    if (!companion) return Log("power: the player controller doesn't own a companion");
    companion_input::OrderPower(pc, companion, MakeName(name));
    UBioActive* const modal = companion->m_oBehavior ? companion->m_oBehavior->m_oCurrentModalActive : nullptr;
    Log("power: %s ordered: %s", name.c_str(), modal && modal->IsA(UBioActivePower::StaticClass()) ? "started" : "no power active");
}

void CmdInput(std::string const& arg) {
    if (arg == "answered") return companion_input::AnsweredCommand();
    if (arg == "on" || arg == "off") companion_input::SetEnabled(arg == "on");
    Log("input layer: %s", companion_input::Enabled() ? "on" : "off");
}

void CmdNet(std::string const& arg) {
    char sub[32] = {}, tag[64] = {};
    int a = 0, b = 0;
    sscanf(arg.c_str(), "%31s", sub);
    std::string verb = sub;
    char address[64] = {};
    if (verb == "host") {
        std::istringstream words(arg);
        std::string word;
        bool any = false, bad = false;
        long port = mecoop::proto::kDefaultPort;
        words >> word;
        while (words >> word) {
            if (word == "any") any = true;
            else if (word == "port" && words >> word) {
                char* end = nullptr;
                port = strtol(word.c_str(), &end, 10);
                bad = bad || *end != 0;
            }
            else bad = true;
        }
        if (bad || port <= 0 || port > 65535) Log("net host: bad arguments in '%s' (net host [any] [port <n>])", arg.c_str());
        else net::StartHost(any, static_cast<uint16_t>(port));
    }
    else if (verb == "join" && sscanf(arg.c_str(), "%*s %63s", address) == 1) {
        std::istringstream words(arg);
        std::string word, who;
        proto::JoinStart start = proto::JoinStart::HostSave;
        words >> word >> word;
        while (words >> word) {
            if (word == "nextload") start = proto::JoinStart::HostNextLoad;
            else who = word;
        }
        if (who == "remembered") who = net::RememberedCompanion();
        long port = mecoop::proto::kDefaultPort;
        if (char* colon = strchr(address, ':')) {
            char* end = nullptr;
            port = strtol(colon + 1, &end, 10);
            if (end == colon + 1 || *end != 0) port = 0;
            *colon = 0;
        }
        bool slot = !who.empty() && who.find_first_not_of("0123456789") == std::string::npos;
        bool none = who == "none";
        if (port <= 0 || port > 65535) Log("net join: bad port in '%s'", arg.c_str());
        else net::StartJoin(address, none ? net::kNoCompanion : slot ? std::stoi(who) : 1, slot || none ? std::string() : who, start,
                            static_cast<uint16_t>(port));
    }
    else if (verb == "resync") net::Resync();
    else if (verb == "players" && sscanf(arg.c_str(), "%*s %d", &a) == 1) net::SetPlayersAdmitted(a);
    else if (verb == "lag" && sscanf(arg.c_str(), "%*s %d %d", &a, &b) == 2) net::SetConditions(a, b);
    else if (verb == "delay") inbox::DelayCommand(arg.substr(arg.find("delay") + 5));
    else if (verb == "test" && arg.find("keepais") != std::string::npos) net::SetTestKeepAis(arg.find("release") == std::string::npos, arg.find("release") != std::string::npos);
    else if (verb == "test" && arg.find("useoff") != std::string::npos) net::SetTestUseOff(true);
    else if (verb == "test" && arg.find("possessfail") != std::string::npos) net::SetTestPossessFail(true);
    else if (verb == "test" && sscanf(arg.c_str(), "%*s %31s", tag) == 1 && std::string(tag) == "cut") net::SetTestCut(true);
    else if (verb == "test" && sscanf(arg.c_str(), "%*s %31s", tag) == 1 && std::string(tag) == "loseparting") net::SetTestLoseParting(true);
    else if (verb == "test" && arg.find("noequipreplay") != std::string::npos) net::SetTestNoEquipReplay(true);
    else if (verb == "test" && arg.find("bleedout") != std::string::npos) net::SetTestBleedOutStays(true);
    else if (verb == "test" && arg.find("savechar") != std::string::npos) net::SetTestSaveCharacterUnblocked(true);
    else if (verb == "test" && arg.find("loadfail") != std::string::npos) net::SetTestLoadFail(true);
    else if (verb == "test" && sscanf(arg.c_str(), "%*s %31s", tag) == 1 && std::string(tag) == "notravel") net::SetTestNoTravel(true);
    else if (verb == "test" && sscanf(arg.c_str(), "%*s %31s", tag) == 1 && std::string(tag) == "nopawn") net::SetTestNoPawn(true);
    else if (verb == "test" && sscanf(arg.c_str(), "%*s %31s %d", tag, &a) == 2 && std::string(tag) == "startdelay" && a > 0)
        net::SetTestStartDelay(static_cast<unsigned>(a));
    else if (verb == "test" && sscanf(arg.c_str(), "%*s %31s %d", tag, &a) == 2 && std::string(tag) == "startwait" && a >= 0)
        net::SetTestStartWait(static_cast<unsigned>(a));
    else if (verb == "test" && sscanf(arg.c_str(), "%*s %31s %d", tag, &a) == 2 && std::string(tag) == "waitstep" && a >= 0)
        net::SetTestWaitStep(static_cast<unsigned>(a));
    else if (verb == "test" && sscanf(arg.c_str(), "%*s %31s %d", tag, &a) == 2 && std::string(tag) == "signslimit" && a >= 0)
        net::SetTestSignsLimit(static_cast<unsigned>(a));
    else if (verb == "test" && arg.find("nocareer") != std::string::npos) mirror::SetTestNoCareer(true);
    else if (verb == "test" && sscanf(arg.c_str(), "%*s %63s %63s", tag, address) == 2 && std::string(tag) == "modversion")
        net::SetTestModVersion(address);
    else if (verb == "test" && sscanf(arg.c_str(), "%*s %31s %63s", tag, address) == 2 && std::string(tag) == "protocol")
        net::SetTestProtocol(std::string(address) == "off" ? 0u : static_cast<unsigned>(strtoul(address, nullptr, 10)));
    else if (verb == "test" && sscanf(arg.c_str(), "%*s %31s %63s", tag, address) == 2 && std::string(tag) == "game")
        net::SetTestGame(std::string(address) == "off" ? 0u : static_cast<unsigned>(strtoul(address, nullptr, 10)));
    else if (verb == "test" && sscanf(arg.c_str(), "%*s %31s %63s", tag, address) == 2 && std::string(tag) == "gameprotocol")
        net::SetTestGameProtocol(std::string(address) == "off" ? 0u : static_cast<unsigned>(strtoul(address, nullptr, 10)));
    else if (verb == "test" && sscanf(arg.c_str(), "%*s %31s %d", tag, &a) == 2 && std::string(tag) == "red" && a >= 0)
        net::SetTestRed(static_cast<unsigned>(a));
    else if (verb == "test" && sscanf(arg.c_str(), "%*s %31s %d", tag, &a) == 2 && std::string(tag) == "nobase" && a >= 0)
        net::SetTestNoBase(static_cast<uint32_t>(a));
    else if (verb == "test" && sscanf(arg.c_str(), "%*s %31s %d", tag, &a) == 2 && std::string(tag) == "pauseskip" && a >= 0)
        net::SetTestPauseSkip(static_cast<unsigned>(a));
    else if (verb == "test" && sscanf(arg.c_str(), "%*s %31s %d", tag, &a) == 2 && std::string(tag) == "noclear" && a >= 0)
        net::SetTestNoClear(static_cast<unsigned>(a));
    else if (verb == "test" && sscanf(arg.c_str(), "%*s %31s %d", tag, &a) == 2 && std::string(tag) == "knockmiss" && a >= 0)
        knockrecord::SetTestMiss(static_cast<unsigned>(a));
    else if (verb == "test" && sscanf(arg.c_str(), "%*s %31s %d", tag, &a) == 2 && std::string(tag) == "knockbusy" && a >= 0)
        knockrecord::SetTestBusy(static_cast<unsigned>(a));
    else if (verb == "test" && sscanf(arg.c_str(), "%*s %31s %d", tag, &a) == 2 && std::string(tag) == "knocknoobject" && a >= 0)
        knockrecord::SetTestNoObject(static_cast<unsigned>(a));
    else if (verb == "test" && sscanf(arg.c_str(), "%*s %31s %d", tag, &a) == 2 && std::string(tag) == "knockuncounted" && a >= 0)
        knockrecord::SetTestUncounted(static_cast<unsigned>(a));
    else if (verb == "test" && sscanf(arg.c_str(), "%*s %31s %d", tag, &a) == 2 && std::string(tag) == "knocknoend") net::SetTestKnockNoEnd(a != 0);
    else if (verb == "test" && sscanf(arg.c_str(), "%*s %31s %d", tag, &a) == 2 && std::string(tag) == "knocknostay") net::SetTestKnockNoStay(a != 0);
    else if (verb == "test" && sscanf(arg.c_str(), "%*s %31s %d", tag, &a) == 2 && std::string(tag) == "startrefuse" && a >= 0)
        rec::SetTestStartRefuse(static_cast<unsigned>(a));
    else if (verb == "test" && arg.find("loadcollection") != std::string::npos) rec::SetTestLoadCollection(true);
    else if (verb == "test" && sscanf(arg.c_str(), "%*s %31s", tag) == 1 && std::string(tag) == "collect") collect::PlantNext(arg.find(" full") != std::string::npos);
    else if (verb == "test" && sscanf(arg.c_str(), "%*s %31s %d", tag, &a) == 2 && std::string(tag) == "flip" && a >= 0) {
        std::istringstream words(arg);
        std::string word;
        std::vector<std::string> levels;
        bool show = false;
        words >> word >> word >> word;
        while (words >> word)
            if (word == "show") show = true;
            else levels.push_back(word);
        if (!net::IsHost()) Log("net test: flip refused: the host's plant");
        else collect::PlantFlip(std::move(levels), static_cast<unsigned>(a), show);
    }
    else if (verb == "test" && sscanf(arg.c_str(), "%*s %31s %63s", tag, address) == 2 && std::string(tag) == "choose")
        Log("net: test: player 2's choice of %s at a squad screen planted (as its confirm makes it)", address), net::ChooseCompanion(net::kFirstPlayer, address, false);
    else if (verb == "test" && sscanf(arg.c_str(), "%*s %31s %d", tag, &a) == 2 && std::string(tag) == "note" && a > 0)
        Log("net: test: a note planted for %d s", a), notice::Ended(L"Session ended", L"A test note", a * 1000.0);
    else if (verb == "test" && sscanf(arg.c_str(), "%*s %31s", tag) == 1 && std::string(tag) == "diverge" && arg.find(" other") != std::string::npos)
        Log("net: test: a divergence planted (the other cause)"), net::Diverged("a planted divergence (net test diverge other)");
    else if (verb == "test" && sscanf(arg.c_str(), "%*s %31s", tag) == 1 && std::string(tag) == "diverge")
        Log("net: test: a divergence planted"), net::Diverged("a planted divergence (net test diverge)");
    else if (verb == "test" && sscanf(arg.c_str(), "%*s %31s %d", tag, &a) == 2 && std::string(tag) == "hostwait" && a >= 0 && a <= 600)
        net::SetTestHostWait(static_cast<unsigned>(a));
    else if (verb == "test" && sscanf(arg.c_str(), "%*s %31s", tag) == 1 && std::string(tag) == "signs" && (arg.ends_with(" on") || arg.ends_with(" off")))
        signs::SetTestOff(arg.ends_with(" off")), Log("net: test: signs of life %s", arg.ends_with(" off") ? "off" : "on");
    else if (verb == "test" && sscanf(arg.c_str(), "%*s %31s", tag) == 1 && std::string(tag) == "vanish") net::TestVanish();
    else if (verb == "test" && sscanf(arg.c_str(), "%*s %31s", tag) == 1 && std::string(tag) == "format") net::TestFormat();
    else if (verb == "test" && arg.find("off") != std::string::npos) net::SetTestHostWait(0), net::SetTestStartWait(0), net::SetTestWaitStep(0), net::SetTestSignsLimit(0), signs::SetTestOff(false), net::SetTestUseOff(false), net::SetTestPossessFail(false), net::SetTestNoEquipReplay(false), net::SetTestCut(false), net::SetTestLoseParting(false), net::SetTestBleedOutStays(false), net::SetTestSaveCharacterUnblocked(false), net::SetTestKeepAis(false), net::SetTestRed(0), net::SetTestNoBase(0), net::SetTestKnockNoEnd(false), net::SetTestKnockNoStay(false), net::SetTestNoClear(0), knockrecord::SetTestMiss(0), knockrecord::SetTestBusy(0), knockrecord::SetTestNoObject(0), knockrecord::SetTestUncounted(0), net::SetTestPauseSkip(0), rec::SetTestStartRefuse(0), net::SetTestLoadFail(false), net::SetTestNoTravel(false), net::SetTestNoPawn(false), net::SetTestStartDelay(0), net::SetTestModVersion("off"), net::SetTestGame(0), net::SetTestGameProtocol(0), mirror::SetTestNoCareer(false), rec::SetTestLoadCollection(false);
    else if (verb == "hold" && sscanf(arg.c_str(), "%*s %31s %d", tag, &a) >= 1 && std::string(tag) == "off")
        net::SetSceneHold(0), net::SetOrderedHold(0);
    else if (verb == "hold" && sscanf(arg.c_str(), "%*s %31s %d", tag, &a) == 2 && std::string(tag) == "scene" && a > 0)
        net::SetSceneHold(static_cast<unsigned>(a));
    else if (verb == "hold" && sscanf(arg.c_str(), "%*s %31s %d", tag, &a) == 2 && std::string(tag) == "ordered" && a > 0)
        net::SetOrderedHold(static_cast<unsigned>(a));
    else if (verb == "copies" && sscanf(arg.c_str(), "%*s %31s", tag) == 1 &&
             (std::string(tag) == "on" || std::string(tag) == "off" || std::string(tag) == "auto"))
        net::SetCopiesForced(std::string(tag) == "auto" ? -1 : std::string(tag) == "on" ? 1 : 0);
    else if (verb == "checkdump" && sscanf(arg.c_str(), "%*s %31s", tag) == 1 && (std::string(tag) == "on" || std::string(tag) == "off"))
        net::SetCheckDump(std::string(tag) == "on");
    else if (verb == "check" && sscanf(arg.c_str(), "%*s %31s %d", tag, &a) == 2 && std::string(tag) == "every") net::SetCheckEvery(a);
    else if (verb == "stats") net::LogStats();
    else if (verb == "actors") net::LogActors();
    else if (verb == "anim") net::LogAnim(arg);
    else if (verb == "latent") net::LogLatent(sscanf(arg.c_str(), "%*s running %31s", tag) == 1 ? std::string(tag) : std::string());
    else if (verb == "stop") net::Stop();
    else Log("usage: net host [any] [port <n>] | net join <address>[:<port>] [squad index] | net lag <ms> <loss %%> | net delay <ms> [jitter <ms>] [loss <percent>] [seed <n>] | net hold scene <frames> | net hold off | net test keepais [release] | net test useoff | net test red <checks> | net test nobase <id> | net test noclear <n> | net test knockmiss <n> | net test knockbusy <n> | net test knocknoobject <n> | net test pauseskip <n> | net test startrefuse <n> | net test loadcollection | net test collect [full] | net test notravel | net test nopawn | net test startdelay <ms> | net test diverge [other] | net test note <seconds> | net test hostwait <s> | net test vanish | net test format | net test off | net stats | net actors | net anim [power <id>|ours [watch]] | net latent | net stop");
}

bool HasBioAi(APawn* pawn) {
    return pawn && pawn->Controller && pawn->Controller->IsA(ABioAiController::StaticClass());
}

bool Dead(APawn* pawn) {
    auto* behavior = pawn && pawn->IsA(ABioPawn::StaticClass()) ? static_cast<ABioPawn*>(pawn)->m_oBehavior : nullptr;
    return behavior && behavior->m_bIsDead;
}

bool ReleaseCompanion(APawn* ours) {
    APlayerController* pc = LocalPlayerController();
    auto* world = pc && pc->WorldInfo && pc->WorldInfo->IsA(ABioWorldInfo::StaticClass()) ? static_cast<ABioWorldInfo*>(pc->WorldInfo) : nullptr;
    ABioPlayerSquad* squad = world ? world->m_playerSquad : nullptr;
    APawn* shepard = squad ? squad->m_playerPawn : nullptr;
    if (!pc || !shepard) {
        Log("release: no player controller or Shepard");
        return false;
    }
    if (pc->Pawn && pc->Pawn->IsA(AVehicle::StaticClass())) {
        APawn* const driver = static_cast<AVehicle*>(pc->Pawn)->Driver;
        if (driver != shepard) {
            Log("release: WARNING our controller is in the car %s whose driver is %s, not our Shepard %s: no seat of the game's; left as it is",
                FullName(pc->Pawn).c_str(), FullName(driver).c_str(), FullName(shepard).c_str());
            return false;
        }
        Log("release: our controller is in the car %s, its driver our Shepard (the game's own seat): left as it is", FullName(pc->Pawn).c_str());
        return true;
    }

    APawn* companion = pc->Pawn != shepard ? pc->Pawn : nullptr;
    for (unsigned m = 0; m < squad->Members.Count() && !companion; ++m) {
        APawn* member = squad->Members.GetData()[m].SquadMember;
        if (member && member != shepard && member->Controller == pc) companion = member;
    }
    if (!companion && ours && ours != shepard && !ours->bDeleteMe && !HasBioAi(ours)) {
        if (Dead(ours)) Log("release: %s is dead without a Bio AI: left as its death left it", FullName(ours).c_str());
        else companion = ours;
    }
    if (!companion && pc->Pawn == shepard) {
        Log("release: nothing to release (pc->Pawn=%s)", FullName(pc->Pawn).c_str());
        return true;
    }

    if (pc->Pawn && pc->Pawn != shepard)
        if (char const* closed = net::CloseOurMenu("the companion's release"))
            Log("release: our %s closed by the game's own exit before the release", closed);
    if (companion) grenades::BeforeRelease(companion);
    if (companion) cover::BeforeRelease(companion);
    playeraim::BeforeRelease(companion);
    AController* ai = companion ? net::FreeAi(companion) : nullptr;
    g_possess = {companion, ai, shepard};
    LogPossession("before release");

    alignas(16) unsigned char parms[256] = {};
    if (pc->Pawn != shepard) {
        CallFunction(pc, L"UnPossess", parms);
        PossessKeepingInputIgnores(pc, shepard);
        ViewTargetNow(pc, shepard);
    }
    if (companion && companion->Controller == pc) {
        Log("release: clearing stale Controller on %s", FullName(companion).c_str());
        companion->Controller = nullptr;
    }
    LogPossession("after PC back to Shepard");

    if (companion && !HasBioAi(companion)) {
        if (ai) {
            memset(parms, 0, sizeof parms);
            auto* a = reinterpret_cast<AController_eventPossess_Parms*>(parms);
            a->inPawn = companion;
            CallFunction(ai, L"Possess", parms);
        } else {
            Log("release: no free BioAI_Henchman: %s gets its default AI", FullName(companion).c_str());
            net::SpawnDefaultAi(companion);
        }
    }
    LogPossession("after AI Possess");
    g_possess = {};
    bool ok = pc->Pawn == shepard && (!companion || HasBioAi(companion));
    if (!ok)
        Log("release: WARNING not the game's picture after the release: our controller's pawn %s, %s with controller %s", FullName(pc->Pawn).c_str(),
            FullName(companion).c_str(), FullName(companion ? companion->Controller : nullptr).c_str());
    return ok;
}

void CmdRelease() {
    ReleaseCompanion(nullptr);
}

void CmdSyncItems() {
    FILE* f = OpenDump(L"sync-items.txt");
    if (!f) return;
    unsigned n = 0;
    net::SyncItems([&](std::string const& line) { fprintf(f, "%s\n", line.c_str()), ++n; });
    fclose(f);
    Log("sync items: %u lines -> dumps\\sync-items.txt", n);
}

struct {
    ULONGLONG since = 0, until = 0;
    unsigned frames = 0;
} g_logHold;

void LogHoldFrame() {
    if (!g_logHold.until) return;
    ULONGLONG const now = GetTickCount64();
    if (now < g_logHold.until) return Log("log: held frame %u, %llu ms into the hold", ++g_logHold.frames, now - g_logHold.since);
    Log("log: the hold's end: %u frames during it", g_logHold.frames);
    g_logHold.until = 0;
}

struct {
    uint64_t lastEndUs = 0, nextLineUs = 0;
    std::vector<float> frameMs, oursMs;
} g_frameTimes;

float FrameTimesPercentile(std::vector<float>& v, double p) {
    if (v.empty()) return 0.0f;
    size_t const n = static_cast<size_t>(p * (v.size() - 1) + 0.5);
    std::nth_element(v.begin(), v.begin() + n, v.end());
    return v[n];
}

void FrameTimesLine(bool minute) {
    auto& f = g_frameTimes.frameMs;
    auto& o = g_frameTimes.oursMs;
    size_t const slow = std::count_if(f.begin(), f.end(), [](float ms) { return ms > 25.0f; });
    float const fMax = f.empty() ? 0.0f : *std::max_element(f.begin(), f.end());
    float const oMax = o.empty() ? 0.0f : *std::max_element(o.begin(), o.end());
    float const f50 = FrameTimesPercentile(f, 0.5), f99 = FrameTimesPercentile(f, 0.99);
    float const o50 = FrameTimesPercentile(o, 0.5), o99 = FrameTimesPercentile(o, 0.99);
    if (minute)
        Log("frames: the last minute: %zu frames, frame time p50 %.1f ms, p99 %.1f, max %.1f, %zu over 25 ms; our frame start p50 %.2f ms, "
            "p99 %.2f, max %.2f",
            f.size(), f50, f99, fMax, slow, o50, o99, oMax);
    else
        Log("frames: since the last line: %zu frames, frame time p50 %.1f ms, p99 %.1f, max %.1f, %zu over 25 ms; our frame start p50 "
            "%.2f ms, p99 %.2f, max %.2f",
            f.size(), f50, f99, fMax, slow, o50, o99, oMax);
    f.clear();
    o.clear();
    g_frameTimes.nextLineUs = rec::ClockUs64() + 60'000'000;
}

void FrameTimesEnd() {
    uint64_t const now = rec::ClockUs64();
    if (g_frameTimes.lastEndUs) g_frameTimes.frameMs.push_back(static_cast<float>(now - g_frameTimes.lastEndUs) / 1000.0f);
    g_frameTimes.lastEndUs = now;
    if (!g_frameTimes.nextLineUs) g_frameTimes.nextLineUs = now + 60'000'000;
    if (now >= g_frameTimes.nextLineUs) FrameTimesLine(true);
}

void LogFileLine(char const* name, MECoopLogFile* file) {
    MECoopLogStats s{};
    s.size = sizeof s;
    if (!LogStats(file, &s)) return Log("log: %s: no writer", name);
    Log("log: %s: %llu bytes queued since its open, %llu written, %u queued now (peak %u, limit %u of %u), %llu lines, %llu dropped, "
        "%llu notes, a hold's %u ms left, %u failed writes, crash %d, writing %d",
        name, static_cast<unsigned long long>(s.queued), static_cast<unsigned long long>(s.written), s.queuedNow, s.peak, s.limit, s.capacity,
        static_cast<unsigned long long>(s.lines), static_cast<unsigned long long>(s.dropped), static_cast<unsigned long long>(s.notes),
        s.holdLeftMs, s.writeFailures, s.crash, s.inFlight);
}

void CmdLog(std::string const& arg) {
    MECoopLogFile* const dump = LogOwnFile();
    MECoopLogFile* const loader = LogFileAt(DataDir() + L"loader.log");
    unsigned value = 0;
    if (arg.empty() || arg == "status") {
        LogFileLine("dump.log", dump);
        LogFileLine("loader.log", loader);
    } else if (arg == "hold off") {
        LogHold(nullptr, 0, false);
        Log("log: hold off");
    } else if (arg.rfind("hold ", 0) == 0) {
        std::istringstream words(arg.substr(5));
        long long ms = 0;
        words >> ms;
        bool bad = ms <= 0 || ms > 600000, named = false, inside = false;
        MECoopLogFile* file = nullptr;
        char const* name = "dump.log's and loader.log";
        for (std::string word; words >> word;) {
            if (word == "dump") file = dump, name = "dump.log", named = true;
            else if (word == "loader") file = loader, name = "loader.log", named = true;
            else if (word == "inside") inside = true;
            else bad = true;
        }
        if (bad || (named && !file)) return Log("log: hold <ms> [dump|loader] [inside] (ms up to 600000)");
        Log("log: holding %s's writer for %lld ms%s; each frame start logs a numbered line meanwhile", name, ms,
            inside ? " inside its next write (a write the disk doesn't complete)" : "");
        LogHold(file, static_cast<uint32_t>(ms), inside);
        g_logHold.since = GetTickCount64(), g_logHold.until = g_logHold.since + static_cast<ULONGLONG>(ms), g_logHold.frames = 0;
    } else if (arg == "test cap off") {
        LogLimit(nullptr, 0);
        Log("log: the queues' whole size in use again");
    } else if (sscanf(arg.c_str(), "test cap %u", &value) == 1 && value > 0) {
        LogLimit(nullptr, value);
        Log("log: the queues' size in use now %u bytes (tests: lines past it dropped)", value);
    } else {
        Log("log: status | hold <ms> [dump|loader] [inside] | hold off | test cap <bytes>|off");
    }
}

bool RunCommand(std::string const& line) {
    std::string verb = line.substr(0, line.find(' '));
    std::string arg = line.size() > verb.size() ? line.substr(verb.size() + 1) : std::string{};
    if (verb == "version") Log("MECoopMod %s build %s", mecoop::kModVersion, mecoop::BuildIdText());
    else if (verb == "log") CmdLog(arg);
    else if (verb == "frames") FrameTimesLine(false);
    else if (!EngineReady()) return Log("engine not ready yet"), true;
    else if (verb == "net") CmdNet(arg);
    else if (verb == "possess") CmdPossess(arg);
    else if (verb == "release") CmdRelease();
    else if (verb == "power") CmdPower(arg);
    else if (verb == "input") CmdInput(arg);
    else if (verb == "teleport") CmdTeleport(arg, false);
    else if (verb == "calls" && (arg == "classonly on" || arg == "classonly off")) {
        SetClassOnlyCalls(arg == "classonly on");
        Log("calls: by name, %s", arg == "classonly on" ? "the class alone (test)" : "the object's state first, then its class");
    }
    else if (verb == "summon") CmdTeleport(arg, true);
    else if (verb == "overlay") overlay::Command(arg);
    else if (verb == "notice") notice::Command(arg);
    else if (verb == "text") text::Command(arg);
    else if (verb == "menu") lobby::StatusCommand(arg);
    else if (verb == "code") lobby::CodeCommand(arg);
    else if (verb == "ui") notice::UiCommand(arg);
    else if (verb == "camera" && arg == "reset") { if (!conversation::RepairCamera(true)) Log("camera: already in the game mode's camera"); }
    else if (verb == "focuspause") gameoverlay::FocusPause(arg);
    else if (verb == "gameoverlay") gameoverlay::Command(arg);
    else if (verb == "kismet") kismet::ReachCommand(arg) ? void() : kismet::Command(arg);
    else if (verb == "plot" && arg.rfind("audit", 0) == 0) net::PlotAudit(arg.size() > 6 ? arg.substr(6) : "stats");
    else if (verb == "plot" && arg.rfind("get ", 0) == 0) net::PlotGet(arg.substr(4));
    else if (verb == "sync" && arg == "items") CmdSyncItems();
    else if (verb == "exists") net::ExistsCommand(arg);
    else if (verb == "hotbar") hotbar::Command(arg);
    else if (verb == "name") names::Command(arg);
    else if (verb == "findbytag") rec::FindByTagCommand(arg);
    else if (verb == "save" && arg == "state") {
        std::string busy = net::SaveSystemBusy();
        Log("save: %s", busy.empty() ? "idle" : ("running: " + busy).c_str());
    }
    else if (verb == "scene") Log("scene %d", net::InScene() ? 1 : 0);
    else if (verb == "rec") rec::Command(arg);
    else if (verb == "lockstep") lockstep::Command(arg);
    else if (verb == "matinee") matinee::Command(arg);
    else if (verb == "counters") counters::Command(arg);
    else if (verb == "knockwatch") arg == "may" ? knockrecord::LogMay() : knockwatch::LogStats();
    else if (verb == "counted") counters::Events(arg);
    else if (verb == "pointing") pointing::Command(arg);
    else if (verb == "minigame") minigame::Command(arg);
    else if (verb == "hackwatch") hackwatch::Command(arg);
    else if (verb == "screens") screens::Command(arg);
    else if (verb == "menusound") menusound::Command(arg);
    else if (verb == "soundprobe") soundprobe::Command(arg);
    else if (verb == "aicosmetics") aicosmetics::Command(arg);
    else if (verb == "spec") specialization::Command(arg);
    else if (verb == "loot") loot::Command(arg);
    else if (verb == "hacks") hacks::Command(arg);
    else if (verb == "controls") net::ControlsNow("on demand");
    else if (verb == "agree") agree::Command(arg);
    else if (verb == "partyselect") partyselect::Command(arg);
    else if (verb == "galaxy") galaxy::Command(arg);
    else if (verb == "journal") journal::Command(arg);
    else if (verb == "codex") codex::Command(arg);
    else if (verb == "areamap") areamap::Command(arg);
    else if (verb == "kismetbox") kismetbox::Command(arg);
    else if (verb == "tutorial") tutorial::Command(arg);
    else if (verb == "profile") profileread::Command(arg);
    else if (verb == "squadheal") medigel::Command(arg);
    else if (verb == "hud") hud_slots::Command(arg);
    else if (verb == "partnerstatus") partnerstatus::Command(arg);
    else if (verb == "casts") casts::Command(arg);
    else if (verb == "shots") shots::Command(arg);
    else if (verb == "statuses") statuses::Command(arg);
    else if (verb == "grenades") grenades::Command(arg);
    else if (verb == "cover") cover::Command(arg);
    else if (verb == "aim") playeraim::Command(arg);
    else if (verb == "mako") mako::Command(arg);
    else if (verb == "physobj") physobj::Command(arg);
    else if (verb == "doors") doorfollow::Command(arg);
    else return false;
    return true;
}

std::string InstallHooks() {
    static bool installed = false;
    static std::string missing;
    if (installed) return missing;
    if (!EngineReady()) return "all (the engine isn't ready)";
    installed = true;
    auto need = [](bool ok, char const* what) {
        if (!ok) missing += std::string(missing.empty() ? "" : ", ") + what;
    };
    need(conversation::Install(), "conversations");
    need(placeable::Install(), "placeables");
    need(doorfollow::Install(), "the doors that open for Shepard alone");
    need(ownsteps::Install(), "a mine field and a timed task for every player");
    need(hud_slots::Install(), "the HUD's roles and pages");
    need(hotbar::Install(), "the power bar's drop");
    need(progression::Install(), "player 2's own talent, resource, item and gear writers off");
    need(matinee::Install(), "matinees");
    need(travel::Install(), "travel");
    need(uilock::Install(), "the host's UI on player 2");
    need(focus::Install(), "the GUI focus watch on player 2's shared screens");
    need(galaxy::Install(), "the galaxy map's commands");
    need(journal::Install(), "the journal's commands");
    need(codex::Install(), "the codex's commands");
    need(areamap::Install(), "the area map's commands");
    need(tutorialbox::Install(), "the tutorial box's answer");
    need(mako::Install(), "the Mako's seat changes and gunner");
    need(crouchcam::Install(), "player 2's camera over its companion's crouch (the camera mode's actor hook)");
    need(animbranch::InstallStormChoice(), "a sprint's pose (the posture switches' Storm choice)");
    need(movie::Install(), "the movie skip");
    need(companion_input::Install(), "player 2's input");
    need(menukey::Install(), "the menu key while another player holds us (BioPlayerInput.InputKey)");
    need(savescan::Install(), "the save list's scan over a finished character (the memory reader's Serialize)");
    need(casts::Install(), "the powers' slots (an active power's end, cancel and release, a power's impact picture)");
    need(medigel::Install(), "player 2's medi-gel (the orders' apply)");
    probes::Install();
    need(knockwatch::Install(), "who is knocked down (BioPawn's InitRagdoll, BioPawnBehavior.GetCanBePhysicsImpacted)");
    need(shots::Install(), "the other side's shots from the shooter's start (BioWeaponRanged's per-shot trace, vtable +0x918)");
    soundprobe::Install();
    need(aicosmetics::Install(), "the host AI's barks and look-at targets on player 2's puppets (BioPawn's chatter, BioPawn.SetLookAtTarget)");
    need(grenades::Install(), "the host's grenades shown (the throw's notifies, launch, stick, blast, HasGrenades)");
    need(playeraim::Install(), "player 2's aim (BioPawn.OnWeaponFired)");
    need(cover::Install(), "player 2's cover (BioPawn.PlayerAcquiredCover, SFXPawn_Player's default cover module)");
    need(mirror::Install(), "the career's menus");
    need(kismetbox::Install(), "the boxes a pass opens");
    gameoverlay::Install();
    overlay::Install();
    need(partyselect::Install(), "the squad screen's accept and answer");
    need(screens::Install(), "the host's character screen on player 2");
    need(optionspage::Install(), "player 2's options page (the host's rows greyed)");
    need(inventory::Install(), "the host's inventory on player 2");
    need(loot::Install(), "the personal loot screen");
    need(hacks::Install(), "personal hacks");
    need(shop::Install(), "the host's shop on player 2");
    need(menusound::Install(), "the shared menus' sounds");
    need(specialization::Install(), "the class specialization screen shared");
    need(slotcatch::Install(), "player 2's clicks on a shared screen");
    need(minigame::Install(), "the story minigames watched (the designer handler's slots)");
    need(impact::Install(), "a weapon impact's property events (the item's and the behaviour's OnGPEvent slots)");
    need(agree::Install(), "conversation agreement");
    if (std::string const net = net::Install(); !net.empty()) missing += std::string(missing.empty() ? "" : ", ") + net;
    need(rec::Install(), "the recorder's queues and the bark's chance");
    g_getPrimaryWeaponIndex = UObject::FindObject<UFunction>(L"Function SFXGame.SFXGameModeDefault.GetPrimaryWeaponIndex");
    need(wrap::Wrap(g_activateWeapon, &ActivateWeaponWrapper) && !wrap::IndexMissed(g_activateWeapon) && g_getPrimaryWeaponIndex,
         "the weapon's activation");
    return missing;
}

}

MECOOP_MODULE_EXPORT bool MECoopModCommand(char const* line) {
    bool busy = g_busy;
    g_busy = true;
    bool known = RunCommand(line ? line : "");
    g_busy = busy;
    return known;
}

MECOOP_MODULE_EXPORT void MECoopModGetStatus(MECoopModStatus* status) {
    if (status) net::Status(*status);
}

MECOOP_MODULE_EXPORT void MECoopModuleProcessEvent(UObject* self, UFunction* function, void* parms, void*) {
    rec::OnProcessEvent(self);
    kismetbox::OnProcessEvent(self, function, parms);
    overlay::OnProcessEvent(self, function);
    mirror::OnProcessEvent(self, function, parms);
    galaxy::OnProcessEvent(self, function, parms);
    partyselect::OnProcessEvent(self, function, parms);
    screens::OnProcessEvent(self, function, parms);
    tutorialbox::OnProcessEvent(self, function, parms);
    areamap::OnProcessEvent(self, function, parms);
    focus::OnProcessEvent(self, function);
    net::OnProcessEvent(self, function);
    cover::OnProcessEvent(self, function);
    playeraim::OnProcessEvent(self, function, parms);
    if (g_busy) return;
    g_busy = true;
    InstallHooks();
    net::Tick();
    kismet::Tick();
    g_busy = false;
}

MECOOP_MODULE_EXPORT void MECoopModuleClientTick(float, bool after) {
    rec::ClientTick(after);
    if (after) lockstep::FrameMark();
    if (after || g_busy) return;
    LogHoldFrame();
    g_busy = true;
    uint64_t const frameStartUs = rec::ClockUs64();
    menusound::FrameScope sounds;
    loot::FrameStart();
    hacks::FrameStart();
    kismetbox::FrameStart();
    screens::FrameStart();
    tutorialbox::FrameStart();
    areamap::BoxFrameStart();
    crash::NoteGameThread();
    blockbox::FrameStart();
    shots::FrameStart();
    galaxy::Observe();
    hud_slots::FrameStart();
    collect::FrameStart();
    gameoverlay::FrameStart();
    net::FrameStart();
    cover::FrameStart();
    playeraim::FrameStart();
    crouchcam::FrameStart();
    mako::FrameStart();
    ownsteps::FrameStart();
    doorfollow::FrameStart();
    physobj::FrameStart();
    aicosmetics::FrameStart();
    menusound::FrameStart();
    statuses::FrameStart();
    knockwatch::FrameStart();
    probes::FrameStart();
    soundprobe::FrameStart();
    medigel::FrameStart();
    owncolour::FrameStart();
    agree::FrameStart();
    progression::FrameStart();
    gear::FrameStart();
    hotbar::FrameStart();
    companion_input::FrameStart();
    menu_lock::FrameStart();
    useprompt::FrameStart();
    travel::FrameStart();
    uilock::FrameStart();
    galaxy::FrameStart();
    hackwatch::FrameStart();
    partnerstatus::FrameStart();
    pointing::FrameStart();
    overlay::FrameStart();
    minigame::FrameStart();
    movie::FrameStart();
    menu::FrameStart();
    heldleave::FrameStart();
    notice::PlayOwedSounds();
    notice::FrameStart();
    mirror::FrameStart();
    loadscreen::FrameStart();
    focus::FrameStart();
    uint64_t const frameStartEndUs = rec::ClockUs64();
    g_frameTimes.oursMs.push_back(static_cast<float>(frameStartEndUs - frameStartUs) / 1000.0f);
    if (!g_frameTimes.nextLineUs) g_frameTimes.nextLineUs = frameStartEndUs + 60'000'000;
    if (frameStartEndUs >= g_frameTimes.nextLineUs) FrameTimesLine(true);
    g_busy = false;
}

MECOOP_MODULE_EXPORT void MECoopModuleFrameEnd(float) {
    FrameTimesEnd();
    rec::FrameEnd();
    matinee::FrameEnd();
    net::OnFrameEnd();
    screens::FrameEnd();
}

MECOOP_MODULE_EXPORT void MECoopModuleClipEvent(uint32_t eventId, bool after) {
    menusound::OnClipEvent(eventId, after);
    mirror::OnClipEvent(eventId, after);
}

MECOOP_MODULE_EXPORT bool MECoopModuleMovieEvent(void* movie, void const* event) {
    return mirror::OnMovieEvent(movie, event) && uilock::OnMovieEvent(movie, event) && loot::OnMovieEvent(movie, event);
}

MECOOP_MODULE_EXPORT void MECoopModuleLoadGame(wchar_t const* file, int) {
    casts::OnLoadGame();
    grenades::OnLoadGame();
    medigel::OnLoadGame();
    net::OnLoadGame(file);
}

MECOOP_MODULE_EXPORT void MECoopModuleLoadGameReturn(wchar_t const* file, int result) {
    casts::OnLoadGameReturn(result);
    grenades::OnLoadGameReturn(result);
    medigel::OnLoadGameReturn(result);
    net::OnLoadGameReturn(file, result);
}

MECOOP_MODULE_EXPORT void MECoopModuleMapLoad(FURL const* url, bool after, bool loaded) {
    if (!after) statuses::OnMapLoadEntry();
    if (!after) casts::OnMapLoadEntry();
    if (!after) grenades::OnMapLoadEntry();
    if (!after) aicosmetics::OnMapLoadEntry();
    if (!after) probes::OnMapLoadEntry();
    if (!after) soundprobe::OnMapLoadEntry();
    if (!after) hud_slots::OnMapLoadEntry();
    if (!after) partnerstatus::OnMapLoadEntry();
    if (!after) medigel::OnMapLoadEntry();
    if (!after) loot::OnMapLoad();
    if (!after) movie::OnMapLoadEntry();
    if (!after) mako::OnMapLoadEntry();
    if (!after) net::OnMapLoadEntry(url);
    rec::OnMapLoad(after, loaded);
    net::OnMapLoad(url, after, loaded);
    if (!after) net::FlushNow();
}

MECOOP_MODULE_EXPORT void MECoopModuleLevelVisibility(UObject* world, UObject* streamingLevel, bool add, bool after) {
    rec::OnLevelVisibility(world, streamingLevel, add, after);
    if (!add && after) casts::OnLevelDetached(streamingLevel);
}

MECOOP_MODULE_EXPORT bool MECoopModuleProfileSave(int argument) {
    return net::OnProfileSave(argument);
}

MECOOP_MODULE_EXPORT void MECoopModuleGameStopped(char const* why) {
    net::GameStopped(why);
}

MECOOP_MODULE_EXPORT void MECoopModuleGameExit() {
    net::GameExit();
}

MECOOP_MODULE_EXPORT void MECoopModuleGarbageCollect(uintptr_t callerRva, bool fullPurge, bool after) {
    if (!after) blockbox::BeforeCollection();
    if (!after) casts::BeforeCollection();
    else levelstate::OnCollection();
    rec::OnGarbageCollect(callerRva, fullPurge, after);
}

MECOOP_MODULE_EXPORT bool MECoopModuleAllowCollect(uintptr_t callerRva, bool fullPurge) {
    return collect::Allow(callerRva, fullPurge);
}

MECOOP_MODULE_EXPORT void MECoopModuleInPlaceLoad(wchar_t const* package, bool after) {
    levelstate::OnInPlaceLoad(package, after);
}

MECOOP_MODULE_EXPORT void MECoopModuleResurrect(UObject* pawn) {
    net::OnResurrect(pawn);
}

MECOOP_MODULE_EXPORT bool MECoopModuleConversationTest(UObject* conversation, int32_t isEntry, int32_t index, uint32_t own, uint32_t* answer) {
    return rec::OnConversationTest(conversation, isEntry, index, own, answer);
}

MECOOP_MODULE_EXPORT bool MECoopModuleStartCheck(UObject* behavior, bool before, uint32_t* answer) {
    return rec::OnStartCheck(behavior, before, answer);
}

MECOOP_MODULE_EXPORT UObject* MECoopModulePortArmsLeader(UObject* pawn, UObject* leader) {
    return net::PortArmsLeader(pawn, leader);
}

MECOOP_MODULE_EXPORT void MECoopModuleActorHidden(UObject* actor, bool hidden) {
    net::OnActorHidden(actor, hidden);
}

MECOOP_MODULE_EXPORT bool MECoopModuleAllowResurrect(UObject* pawn, uintptr_t callerRva) {
    return net::AllowResurrect(pawn, callerRva);
}

MECOOP_MODULE_EXPORT void MECoopModuleSquadLoop(MECoopSquadLoop loop, UObject* conversation, bool before) {
    net::OnSquadLoop(loop, conversation, before);
}

MECOOP_MODULE_EXPORT void MECoopModuleLoadingMovie(UObject* manager, uintptr_t callerRva, bool after, bool started) {
    loadscreen::OnLoadingMovie(manager, callerRva, after, started);
}

MECOOP_MODULE_EXPORT void MECoopModuleProcessInternal(UObject* self, FFrame* stack) {
    rec::OnScriptCall(self, stack);
    companion_input::OnScriptCall(self, stack);
    conversation::OnScriptCall(self, stack);
    net::OnScriptCall(self, stack);
    casts::OnScriptCall(self, stack);
    grenades::OnScriptCall(self, stack);
    mirror::OnScriptCall(self, stack);
    progression::OnScriptCall(self, stack);
    gear::OnScriptCall(self, stack);
    screens::OnScriptCall(self, stack);
    loot::OnScriptCall(self, stack);
    hacks::OnScriptCall(self, stack);
    focus::OnScriptCall(self, stack);
    knockwatch::OnScriptCall(self, stack);
    probes::OnScriptCall(self, stack);
    soundprobe::OnScriptCall(self, stack);
    aicosmetics::OnScriptCall(self, stack);
    mako::OnScriptCall(self, stack);
}

MECOOP_MODULE_EXPORT void MECoopModuleProcessInternalEnd(UObject* self, FFrame* stack) {
    rec::OnScriptReturn(self, stack);
    medigel::OnScriptReturn(self, stack);
    casts::OnScriptReturn(self, stack);
    grenades::OnScriptReturn(self, stack);
    mako::OnScriptReturn(self, stack);
    hotbar::OnScriptReturn(self, stack);
    progression::OnScriptReturn(self, stack);
    gear::OnScriptReturn(self, stack);
    mirror::OnScriptReturn(self, stack);
    screens::OnScriptReturn(self, stack);
    loot::OnScriptReturn(self, stack);
    hacks::OnScriptReturn(self, stack);
    knockwatch::OnScriptReturn(self, stack);
    net::OnScriptReturn(self, stack);
}

void CrashLines() {
    blockbox::LogForCrash();
    lockstep::LogForCrash();
    uint32_t kismetWorld = 0, pass = 0;
    bool inPass = false;
    if (rec::Position(&kismetWorld, &pass, &inPass)) Log("CRASH: the host's records: Kismet world %u, pass %u, in it %d", kismetWorld, pass, inPass ? 1 : 0);
    matinee::LogForCrash();
}

MECOOP_MODULE_EXPORT bool MECoopModuleLoad(ISharedProxyInterface* spi) {
    if (!LogHasWriter()) return false;
    LogOpen(DataDir() + L"dump.log");
    SYSTEMTIME local;
    GetLocalTime(&local);
    Log("MECoopMod %s build %s loaded, pid=%lu, %04u-%02u-%02u (this log's times are this PC's local clock)", mecoop::kModVersion, mecoop::BuildIdText(),
        GetCurrentProcessId(),
        local.wYear, local.wMonth, local.wDay);
    if (!text::Ready() || !names::Ready()) {
        LogClose();
        return false;
    }
    if (!ResolveEngine(spi)) {
        Log("engine resolve failed");
        LogClose();
        return false;
    }
    if (!engine::SyncTableHolds()) {
        LogClose();
        return false;
    }
    if (!flash::GfxSet() || !pointers::Ready() || !padicon::Ready() || !notice::Ready() || !lobby::Ready()) {
        LogClose();
        return false;
    }
    net::SetPossession(PossessPawn, ReleaseCompanion);
    net::SetHookInstaller(InstallHooks);
    crash::Install(CrashLines, net::GameCrashed);
    return true;
}

MECOOP_MODULE_EXPORT bool MECoopModuleActivateEvent(UObject* event, UObject* originator, UObject* instigator,
                                                     void const* activateIndices, bool pushTop, bool fromQueued) {
    bool allowed = kismet::OnActivateEvent(event, instigator, activateIndices, pushTop, fromQueued);
    rec::OnActivateEvent(event, originator, instigator, activateIndices, pushTop, fromQueued, allowed);
    if (allowed) conversation::OnEvent(event);
    return allowed;
}

MECOOP_MODULE_EXPORT bool MECoopModuleConversation(UObject*  , UObject* conversation, UObject* owner,
                                                   UObject* target, MECoopConversationPhase phase) {
    if (conversation::HoldsEnd(phase)) return false;
    bool const started = phase == MECoopConversationPhase::AfterStart && conversation::TakeStart(conversation);
    bool allowed = net::OnConversation(conversation, owner, target, phase, started);
    conversation::OnPhase(phase, allowed, started);
    rec::OnConversation(conversation, owner, target, phase, allowed);
    return allowed;
}

MECOOP_MODULE_EXPORT UObject* MECoopModuleConversationTarget(UObject*  , UObject* conversation, UObject* owner,
                                                             UObject* target) {
    return net::ConversationTarget(conversation, owner, target);
}

MECOOP_MODULE_EXPORT UObject* MECoopModulePlayerVariable(UObject* variable, UObject* value) {
    return net::OnPlayerVariable(variable, value);
}

MECOOP_MODULE_EXPORT bool MECoopModuleSequenceUpdate(UObject* sequence, float deltaSeconds, uint32_t depth, MECoopSequenceUpdateFn* original,
                                                     uint32_t* done) {
    steps::Admit(sequence);
    if (lockstep::Drives(sequence, depth)) return lockstep::OnWorldKismet(sequence, deltaSeconds, original, done), true;
    rec::SequenceUpdate scope(sequence, deltaSeconds, depth);
    if (!net::OnSequenceUpdate(sequence, deltaSeconds, depth, original, done)) *done = original(sequence, deltaSeconds);
    return true;
}

MECOOP_MODULE_EXPORT bool MECoopModuleRand(uintptr_t callSiteRva, int* value) {
    return rec::OnRand(callSiteRva, value);
}

MECOOP_MODULE_EXPORT bool MECoopModuleFindByTag(UObject* variable, int index, UObject*** answer) {
    return rec::OnFindByTag(variable, index, answer);
}

MECOOP_MODULE_EXPORT void MECoopModuleRandomVariable(UObject* variable, void* value) {
    rec::OnRandomVariable(variable, value);
}

MECOOP_MODULE_EXPORT void MECoopModuleAimNode(UObject* node, bool after) {
    net::AimNode(node, after);
}

MECOOP_MODULE_EXPORT bool MECoopModuleScriptOverride(UObject* self, FFrame* stack, void* result) {
    casts::NoteResult(stack, result);
    return loot::ScriptOverride(self, stack, result) || casts::ScriptOverride(self, stack, result) || grenades::ScriptOverride(self, stack, result) || aicosmetics::ScriptOverride(self, stack, result) || ScriptOverride(self, stack, result) || net::ScriptOverride(self, stack, result) ||
           progression::ScriptOverride(self, stack, result) || mirror::ScriptOverride(self, stack, result) ||
           mako::ScriptOverride(self, stack, result) || companion_input::ScriptOverride(self, stack, result) || screens::ScriptOverride(self, stack, result) ||
           agree::ScriptOverride(self, stack, result) || overlay::ScriptOverride(self, stack, result);
}

MECOOP_MODULE_EXPORT bool MECoopModuleGrenadeTarget(UObject* active, float* point, float distance) {
    return grenades::Target(active, point, distance);
}

MECOOP_MODULE_EXPORT bool MECoopModulePropertyAdd(UObject* manager, UObject* property, UObject* target, uintptr_t callerRva, bool before, bool remove) {
    return remove ? statuses::OnPropertyRemove(manager, property, target, callerRva, before) : statuses::OnPropertyAdd(manager, property, target, callerRva, before);
}

MECOOP_MODULE_EXPORT bool MECoopModuleAllowDestroy(UObject* actor, uintptr_t callerRva) {
    return net::AllowDestroy(actor, callerRva);
}

MECOOP_MODULE_EXPORT void MECoopModuleUnload() {
    crash::Uninstall();
    tutorial::Uninstall();
    profileread::Uninstall();
    medigel::Uninstall();
    cover::Uninstall();
    playeraim::Uninstall();
    grenades::Uninstall();
    shots::Uninstall();
    heldleave::Uninstall();
    savescan::Uninstall();
    menukey::Uninstall();
    casts::Uninstall();
    net::Stop();
    knockwatch::Uninstall();
    loot::Uninstall();
    hacks::Uninstall();
    gameoverlay::Uninstall();
    conversation::Uninstall();
    progression::Uninstall();
    screens::Uninstall();
    inventory::Uninstall();
    partnerhover::Uninstall();
    owncolour::Unload();
    shop::Uninstall();
    soundprobe::Uninstall();
    aicosmetics::Uninstall();
    menusound::Uninstall();
    specialization::Uninstall();
    partyselect::Uninstall();
    mirror::Uninstall();
    slotcatch::Uninstall();
    minigame::Uninstall();
    impact::Uninstall();
    hackwatch::Uninstall();
    useprompt::Uninstall();
    menu_lock::Uninstall();
    hud_slots::Uninstall();
    partnerstatus::Uninstall();
    doorfollow::Uninstall();
    placeable::Uninstall();
    matinee::Uninstall();
    travel::Uninstall();
    uilock::Uninstall();
    focus::Uninstall();
    galaxy::Uninstall();
    journal::Uninstall();
    codex::Uninstall();
    areamap::Uninstall();
    mako::Uninstall();
    crouchcam::Uninstall();
    animbranch::UninstallStormChoice();
    movie::Uninstall();
    rec::Uninstall();
    net::Uninstall();
    menu::Uninstall();
    notice::Uninstall();
    wheellook::Remove();
    boxlook::Remove();
    loadscreen::Uninstall();
    wrap::Unwrap(g_activateWeapon);
    Log("MECoopMod unloading");
    LogClose();
}
