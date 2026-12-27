// Copyright © 2026 Konstantin Köppe and Dominik König (Mellow Fellows) and contributors (see CONTRIBUTORS)
// SPDX-License-Identifier: LicenseRef-MellowFellows-Noncommercial-1.0
// See LICENSE.md.
#include "mako.hpp"

#include <windows.h>

#include <intrin.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <string>
#include <vector>

#include "common/engine.hpp"
#include "core/base/loader_guard.hpp"
#include "core/base/log.hpp"
#include "core/session/names.hpp"
#include "core/base/objref.hpp"
#include "common/protocol.hpp"
#include "core/base/reflect.hpp"
#include "core/base/counters.hpp"
#include "core/ui/biosf.hpp"
#include "menusound.hpp"
#include "text.hpp"
#include "net.hpp"
#include "shots.hpp"
#include "core/lockstep/stephooks.hpp"
#include "notice.hpp"
#include "recorder_items.hpp"
#include "core/lockstep/record.hpp"
#include "core/ui/moviedraw.hpp"
#include "core/ui/padicon.hpp"

using namespace mecoop;

#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Winvalid-offsetof"
static_assert(offsetof(ASVehicle, VState) == 0x6d0 && offsetof(ASVehicle, Wheels) == 0x730 && sizeof(ASVehicle) == 0x810, "SVehicle's layout isn't the game's (the overlay's VState pad)");
static_assert(offsetof(ABioVehicleBase, m_oBehavior) == 0x820, "BioVehicleBase.m_oBehavior isn't at the game's 0x820");
static_assert(offsetof(AVehicle, Driver) == 0x680 && offsetof(AVehicle, ExitPositions) == 0x650, "Vehicle's fields aren't the game's");
static_assert(sizeof(FRigidBodyState) == 0x40 && offsetof(FVehicleState, ServerViewPitch) == 0x40 && offsetof(FVehicleState, ServerRise) == 0x50,
              "FVehicleState's layout isn't the game's (the overlay's RigidBodyState pad)");
static_assert(offsetof(AKActor, RBState) == 0x2d0 && offsetof(AKActor, ImpactEffectInfo) == 0x310, "KActor's fields after its RBState aren't the game's");
#pragma clang diagnostic pop

namespace mako {

namespace {

constexpr uintptr_t kEnterSlotRva = 0x131e458, kEnterRva = 0xc724f0;
constexpr uintptr_t kExitSlotRva = 0x131e460, kExitRva = 0xc72720;
constexpr uintptr_t kEnterFromOp = 0xb3ef06, kEnterFromExec = 0xbad68c, kExitFromOp = 0xb3f1df, kExitFromExec = 0xbad733;
enum : uint32_t { kEnter = 1, kExit = 2 };
constexpr uint32_t kPartnerDrives = 4;
constexpr uint32_t kLeaveFailed = 8;
constexpr uint32_t kDriverSlot2 = 16;
constexpr uint32_t kGunnerShift = 5;
constexpr uint32_t kPlaceResultShift = 8, kMostPlaceResults = 8;
constexpr uintptr_t kCanExitSlotRvas[] = {0x128e5b8, 0x128f218};
constexpr uintptr_t kCanExitRva = 0xb2f970;
using CanExitFn = uint32_t (*)(UObject* vehicle);
CanExitFn g_canExit = nullptr;
void** g_canExitSlots[2] = {};

using EnterFn = uint32_t (*)(UObject* controller, UObject* vehicle);
using ExitFn = uint32_t (*)(UObject* controller, uint32_t forceExit);
EnterFn g_enter = nullptr;
ExitFn g_exit = nullptr;
void** g_enterSlot = nullptr;
void** g_exitSlot = nullptr;

ObjRef<APawn> g_seated;
ObjRef<APawn> g_partnerDrives;
int g_driverSlot = 0;
int g_gunnerSlot = 0;
std::vector<std::pair<uint8_t, uint32_t>> g_seatsDue;
struct {
    std::vector<ObjRef<UObject>> ops;
    uint32_t car = 0;
    uint32_t world = 0, pass = 0;
    int slot = 0;
} g_handlerEntry;
void DropHandlerEntry(char const* why, mecoop::proto::UseRefusal reason = mecoop::proto::UseRefusal::Busy) {
    if (g_handlerEntry.ops.empty()) return;
    g_handlerEntry.ops.clear();
    net::SendCarUseAnswer({g_handlerEntry.car, mecoop::proto::CarAction::Enter, reason}, g_handlerEntry.slot);
    counters::Add("mako: player 2's handler entry dropped:", why);
    Log("mako: player 2's entry through the car's Kismet handler dropped unrun: %s", why);
}
struct {
    std::vector<std::pair<mecoop::proto::CarUse, int>> queue;
    int slot = 0;
    bool running = false;
    mecoop::proto::CarAction action = mecoop::proto::CarAction::Enter;
    bool exitRan = false;
    uint32_t exitResult = 0;
} g_useRun;
constexpr size_t kUseQueue = 8;
bool g_enterAsked = false, g_exitAsked = false;
unsigned g_lines = 0;
unsigned g_unrecorded = 0;
unsigned g_slotDepth = 0;
struct {
    bool active = false;
    uint32_t kind = 0, value = 0;
    std::vector<float> places;
} g_gapSeat;
struct {
    bool open = false;
    bool answering = false;
    bool hostResult = false;
    bool leaveRan = false;
    bool hasCentre = false;
    uint32_t placeResults = 0;
    std::vector<float> places;
    FFrame* placeFrame = nullptr;
    void* placeResult = nullptr;
} g_exitCall;

constexpr uintptr_t kAimRva = 0xb4c420;
constexpr uintptr_t kAimSlotRvas[] = {0x12914c8, 0x1291d58};
using AimFn = FRotator* (*)(UObject* behavior, FRotator* out, int32_t turret, FVector const* target);
AimFn g_aim = nullptr;
void** g_aimSlots[2] = {};

struct Gunner {
    bool open = false;
    Role role = Role::None;
    FFrame* viewFrame = nullptr;
    std::vector<UFunction*> viewFunctions;
    FRotator view{};
    bool viewNew = false;
    bool buttonsSent = false, fireSent = false, cannonSent = false;
    bool haveView = false;
    FRotator remoteView{};
    mecoop::proto::ShotAim remoteShot, shotSent;
    double aimSentMs = 0;
    bool remoteFire = false, remoteCannon = false;
    bool wroteButtons = false;
    bool tookFire = false, tookCannon = false;
    Role role0 = Role::None;
    unsigned lines = 0;
} g_gun;

uintptr_t Base() {
    return reinterpret_cast<uintptr_t>(GetModuleHandleW(nullptr));
}

std::string PathOf(UObject* o) {
    if (!o) return "none";
    std::string const full = FullName(o);
    return full.substr(full.find(' ') + 1);
}

char const* Caller(uintptr_t rva) {
    switch (rva) {
    case kEnterFromOp: return "BioSeqAct_EnterVehicle";
    case kExitFromOp: return "BioSeqAct_ExitVehicle";
    case kEnterFromExec: return "the exec BioEnterVehicle";
    case kExitFromExec: return "the exec BioExitVehicle";
    default: return "another caller";
    }
}

bool Ours(UObject* controller) {
    return controller && controller == LocalPlayerController();
}

bool InSession() {
    return net::ClientInSession() || net::HostWithPartner();
}

APawn* AsCar(UObject* o) {
    return o && o->IsA(ABioVehicleBase::StaticClass()) ? static_cast<APawn*>(o) : nullptr;
}

uint32_t HostCall(uint32_t kind, uint32_t result, uint32_t force, APawn* car, uintptr_t rva, int driverSlot = 0, int gunnerSlot = 0) {
    uint32_t value = (result ? 1u : 0u) | (force ? 2u : 0u) | (driverSlot ? kPartnerDrives : 0u) | (driverSlot == 2 ? kDriverSlot2 : 0u) |
                     (kind == kEnter ? static_cast<uint32_t>(gunnerSlot & 3) << kGunnerShift : 0u);
    bool const hasCentre = kind == kExit && g_exitCall.hasCentre;
    if (kind == kExit && !result && g_exitCall.leaveRan) value |= kLeaveFailed;
    if (kind == kExit) value |= g_exitCall.placeResults << kPlaceResultShift;
    if (kind == kExit && result && !hasCentre && net::HostWithPartner()) {
        Log("mako: WARNING the host's seat exit of %s placed no squad centre (FindAutoExit's branch?): player 2 can't take our placement",
            PathOf(car).c_str());
        net::DivergedHere("the host's seat exit with no squad centre");
    }
    rec::SeatAsk const ask = rec::OnSeat(kind, false, &value, car, kind == kExit ? &g_exitCall.places : nullptr);
    if (ask == rec::SeatAsk::NoPlace && net::HostWithPartner()) {
        if (g_unrecorded++ < 20)
            Log("mako: WARNING the host's seat %s (from %s) of %s where no item records it (inside a pass with no op frame, or the map load): "
                "player 2 can't follow it",
                kind == kEnter ? "enter" : "exit", Caller(rva), PathOf(car).c_str());
        net::DivergedHere("the host's seat change where no item records it");
    }
    return result;
}

constexpr uintptr_t kSprintUpdateRva = 0xc7a460;
using SprintUpdateFn = void (*)(ABioPlayerController* pc, float deltaTime);
unsigned g_sprintLines = 0;

void EndSprintForSeat(UObject* controller) {
    if (!controller->IsA(ABioPlayerController::StaticClass())) return;
    auto* const pc = static_cast<ABioPlayerController*>(controller);
    pc->bWantsToStorm = 0;
    if (!pc->bStorming) return;
    reinterpret_cast<SprintUpdateFn>(Base() + kSprintUpdateRva)(pc, 0.0f);
    counters::Add("mako: our sprint ended for the seat:", pc->bStorming ? "still on" : "off");
    if (g_sprintLines++ < 20) Log("mako: our sprint ended for the seat%s", pc->bStorming ? ": WARNING still on, no reticle in the car" : "");
}

uint32_t EnterHook(UObject* controller, UObject* vehicle) {
    loaderguard::Frame frame;
    uintptr_t const rva = reinterpret_cast<uintptr_t>(_ReturnAddress()) - Base();
    if (!Ours(controller)) return g_enter(controller, vehicle);
    APawn* const car = AsCar(vehicle);
    uint32_t result = 0;
    if (net::ClientInSession()) {
        uint32_t host = 0;
        bool const gap = g_gapSeat.active && g_gapSeat.kind == kEnter;
        rec::SeatAsk const ask = gap ? (host = g_gapSeat.value, rec::SeatAsk::Answered) : rec::OnSeat(kEnter, true, &host);
        g_gapSeat.active = false;
        if (ask == rec::SeatAsk::Answered && !(host & 1u)) {
            if (g_lines++ < 200) Log("mako: seat enter (from %s) into %s: the host's failed, ours too (the game's call not run)", Caller(rva), PathOf(car).c_str());
            return 0;
        }
        if (ask == rec::SeatAsk::NoPlace) {
            Log("mako: WARNING our own seat enter (from %s, rva 0x%llx) into %s, outside our replay of the host's passes", Caller(rva),
                static_cast<unsigned long long>(rva), PathOf(car).c_str());
            net::Diverged("a seat change of our own (enter), not the host's");
        }
        EndSprintForSeat(controller);
        net::HandOverForSeat();
        ++g_slotDepth;
        result = g_enter(controller, vehicle);
        --g_slotDepth;
        if (result) {
            bool const playerDrives = ask == rec::SeatAsk::Answered && (host & kPartnerDrives);
            g_seated = car, g_partnerDrives = playerDrives ? car : nullptr, g_driverSlot = playerDrives ? ((host & kDriverSlot2) ? 2 : 1) : 0;
            g_gunnerSlot = ask == rec::SeatAsk::Answered ? static_cast<int>((host >> kGunnerShift) & 3u) : 0;
        }
        g_enterAsked = false;
        if (ask == rec::SeatAsk::Answered && !result) {
            Log("mako: WARNING seat enter (from %s) into %s: the host's succeeded, ours failed (our pawn %s)", Caller(rva), PathOf(car).c_str(),
                PathOf(static_cast<AController*>(controller)->Pawn).c_str());
            net::Diverged("our seat enter failed where the host's succeeded");
        }
        char const* const how = gap                             ? "the host's between its passes"
                                : ask == rec::SeatAsk::Answered ? "the host's answer"
                                : ask == rec::SeatAsk::NoAnswer ? "no host's answer: diverged"
                                                                : "our own";
        counters::Add("mako: seat enter:", std::string(Caller(rva)) + ", " + how + ": " + std::to_string(result));
        if (g_lines++ < 200)
            Log("mako: seat enter (from %s, %s) into %s: %u; our controller's pawn %s", Caller(rva), how, PathOf(car).c_str(), result,
                PathOf(static_cast<AController*>(controller)->Pawn).c_str());
        return result;
    }
    bool const partner = g_useRun.running && g_useRun.action == mecoop::proto::CarAction::Enter;
    EndSprintForSeat(controller);
    ++g_slotDepth;
    result = g_enter(controller, vehicle);
    --g_slotDepth;
    int const gunner = partner ? 0 : net::FirstPlayerSlot();
    if (result) g_seated = car, g_partnerDrives = partner ? car : nullptr, g_driverSlot = partner ? g_useRun.slot : 0, g_gunnerSlot = gunner;
    if (result && !partner) DropHandlerEntry("another seat while it was pending: the host's own");
    if (g_lines++ < 200)
        Log("mako: seat enter (from %s, %s a pass) into %s: %u%s", Caller(rva), rec::Recording() ? "inside" : "outside", PathOf(car).c_str(), result,
            partner ? ", player 2 drives" : "");
    return HostCall(kEnter, result, 0, car, rva, partner ? g_useRun.slot : 0, gunner);
}

uint32_t ExitHook(UObject* controller, uint32_t force) {
    loaderguard::Frame frame;
    uintptr_t const rva = reinterpret_cast<uintptr_t>(_ReturnAddress()) - Base();
    if (!Ours(controller)) return g_exit(controller, force);
    APawn* const car = static_cast<AController*>(controller)->Pawn;
    uint32_t result = 0;
    if (net::ClientInSession()) {
        uint32_t host = 0;
        bool const gap = g_gapSeat.active && g_gapSeat.kind == kExit;
        std::vector<float> places;
        rec::SeatAsk const ask = gap ? (host = g_gapSeat.value, rec::SeatAsk::Answered) : rec::OnSeat(kExit, true, &host, nullptr, &places);
        if (gap) places = g_gapSeat.places;
        g_gapSeat.active = false;
        bool const leaveFailed = ask == rec::SeatAsk::Answered && !(host & 1u) && (host & kLeaveFailed);
        if (ask == rec::SeatAsk::Answered && !(host & 1u) && !leaveFailed) {
            if (g_lines++ < 200) Log("mako: seat exit (from %s) of %s: the host's failed, ours too (the game's call not run)", Caller(rva), PathOf(car).c_str());
            return 0;
        }
        if (ask == rec::SeatAsk::NoPlace) {
            Log("mako: WARNING our own seat exit (from %s, rva 0x%llx, bForceExit %u) of %s, outside our replay of the host's passes", Caller(rva),
                static_cast<unsigned long long>(rva), force, PathOf(car).c_str());
            net::Diverged("a seat change of our own (exit), not the host's");
        }
        uint32_t const kind = ask == rec::SeatAsk::Answered ? (host >> 1) & 1u : force;
        bool const answering = ask == rec::SeatAsk::Answered && ((host & 1u) || leaveFailed);
        size_t const n = places.size() / 3;
        if (answering && kind && n && car && car->IsA(ABioVehicleBase::StaticClass()))
            if (UBioVehicleBehaviorBase* b = static_cast<ABioVehicleBase*>(car)->m_oBehavior)
                b->m_vForceExitLocation = {places[3 * n - 3], places[3 * n - 2], places[3 * n - 1]};
        if (answering && (host & 1u) && !n)
            Log("mako: WARNING the host's seat exit of %s came with no squad centre: our own placement decides here", PathOf(car).c_str());
        g_exitCall = {};
        g_exitCall.open = true, g_exitCall.answering = answering, g_exitCall.hostResult = (host & 1u) != 0;
        g_exitCall.placeResults = (host >> kPlaceResultShift) & ((1u << kMostPlaceResults) - 1);
        g_exitCall.places = std::move(places);
        ++g_slotDepth;
        result = g_exit(controller, kind);
        --g_slotDepth;
        g_exitCall.open = g_exitCall.answering = false;
        if (result) g_seated = nullptr, g_partnerDrives = nullptr, g_driverSlot = 0, g_gunnerSlot = 0;
        g_exitAsked = false;
        if (ask == rec::SeatAsk::Answered && !leaveFailed && !result) {
            Log("mako: WARNING seat exit (from %s, bForceExit %u) of %s: the host's succeeded, ours failed", Caller(rva), kind, PathOf(car).c_str());
            net::Diverged("our seat exit failed where the host's succeeded");
        }
        if (leaveFailed && result) {
            Log("mako: WARNING seat exit (from %s, bForceExit %u) of %s: the host's failed after its DriverLeave, ours succeeded", Caller(rva), kind,
                PathOf(car).c_str());
            net::Diverged("our seat exit succeeded where the host's failed");
        }
        if (leaveFailed && !result) {
            counters::Add("mako: the host's failed exit made here");
            if (g_lines++ < 200)
                Log("mako: seat exit (from %s, bForceExit %u) of %s: the host's failed after its DriverLeave, ours made and failed with it (%zu placements)",
                    Caller(rva), kind, PathOf(car).c_str(), g_exitCall.places.size() / 3);
        }
        char const* const how = gap                             ? "the host's between its passes"
                                : ask == rec::SeatAsk::Answered ? "the host's answer"
                                : ask == rec::SeatAsk::NoAnswer ? "no host's answer: diverged"
                                                                : "our own";
        counters::Add("mako: seat exit:", std::string(Caller(rva)) + ", " + how + ", bForceExit " + std::to_string(kind) + ": " + std::to_string(result));
        if (g_lines++ < 200)
            Log("mako: seat exit (from %s, %s, bForceExit %u) of %s: %u; our controller's pawn %s", Caller(rva), how, kind, PathOf(car).c_str(), result,
                PathOf(static_cast<AController*>(controller)->Pawn).c_str());
        return result;
    }
    g_exitCall = {};
    g_exitCall.open = true;
    ++g_slotDepth;
    result = g_exit(controller, force);
    --g_slotDepth;
    g_exitCall.open = false;
    if (g_useRun.running && g_useRun.action == mecoop::proto::CarAction::Exit) g_useRun.exitRan = true, g_useRun.exitResult = result;
    if (result) g_seated = nullptr, g_partnerDrives = nullptr, g_driverSlot = 0, g_gunnerSlot = 0;
    if (g_lines++ < 200)
        Log("mako: seat exit (from %s, %s a pass, bForceExit %u) of %s: %u; the squad's centre %s (%.1f, %.1f, %.1f); DriverLeave ran %u, "
            "%zu placements",
            Caller(rva), rec::Recording() ? "inside" : "outside", force, PathOf(car).c_str(), result, g_exitCall.hasCentre ? "at" : "none",
            g_exitCall.places.size() >= 3 ? g_exitCall.places[g_exitCall.places.size() - 3] : 0.0f,
            g_exitCall.places.size() >= 3 ? g_exitCall.places[g_exitCall.places.size() - 2] : 0.0f,
            g_exitCall.places.size() >= 3 ? g_exitCall.places.back() : 0.0f, g_exitCall.leaveRan ? 1u : 0u, g_exitCall.places.size() / 3);
    return HostCall(kExit, result, force, car, rva);
}

}

void EnterOpActivated(USequenceOp* op, void (*activated)(USequenceOp* op)) {
    if (net::ClientInSession()) {
        uint32_t host = 0;
        if (rec::SeatAnswerAt(op, kEnter, &host) && (host & 1u)) {
            net::HandOverForSeat();
            counters::Add("mako: EnterVehicle op with the host's seat there: handed over before its controller lookup");
            if (g_lines++ < 200)
                Log("mako: %s with the host's seat answer there (player 2 drives %u): our controller onto Shepard before its own lookup", PathOf(op).c_str(),
                    (host & kPartnerDrives) ? 1u : 0u);
        }
        return activated(op);
    }
    bool partner = false;
    for (ObjRef<UObject> const& o : g_handlerEntry.ops)
        if (o.Get() == op) partner = true;
    if (!partner) return activated(op);
    uint32_t const id = g_handlerEntry.car;
    g_handlerEntry.ops.clear();
    g_useRun.running = true, g_useRun.action = mecoop::proto::CarAction::Enter, g_useRun.slot = g_handlerEntry.slot;
    activated(op);
    g_useRun.running = false;
    APawn* const car = OurCar();
    if (!car) {
        net::SendCarUseAnswer({id, mecoop::proto::CarAction::Enter, mecoop::proto::UseRefusal::NotUsable}, g_useRun.slot);
        counters::Add("mako: player 2's use of the car refused:", "enter: its handler's EnterVehicle seated nobody");
        if (g_lines++ < 200) Log("mako: player 2's use of the car through %s seated nobody: refused", PathOf(op).c_str());
        return;
    }
    net::SendCarUseAnswer({id, mecoop::proto::CarAction::Enter, mecoop::proto::UseRefusal::None}, g_useRun.slot);
    counters::Add("mako: player 2's use of the car run: player 2 drives");
    if (g_lines++ < 200) Log("mako: player 2's use of the car %s run through its Kismet handler's %s: player 2 drives", PathOf(car).c_str(), PathOf(op).c_str());
}

namespace {

enum class Path : uint8_t {
    None, LoadVehicle, DriverEnter, DriverLeave, OnPossess, DriverDied, CleanupPawn, Reset, Key, KeyBool, GunKey, Fire, Enter, Drive, Buttons, PlaceExit,
    SquadPlace
};
struct Watched {
    char const* path;
    Path kind;
    UFunction* function = nullptr;
};
Watched g_watched[] = {
    {"SFXGame.SFXSaveGame.LoadVehicle", Path::LoadVehicle},
    {"Engine.Vehicle.DriverEnter", Path::DriverEnter},
    {"SFXGame.BioVehicleBase.DriverEnter", Path::DriverEnter},
    {"SFXGame.BioVehicleWheeled.DriverEnter", Path::DriverEnter},
    {"Engine.Vehicle.DriverLeave", Path::DriverLeave},
    {"SFXGame.BioVehicleBase.DriverLeave", Path::DriverLeave},
    {"SFXGame.BioVehicleWheeled.DriverLeave", Path::DriverLeave},
    {"Engine.Controller.OnPossess", Path::OnPossess},
    {"Engine.Vehicle.DriverDied", Path::DriverDied},
    {"Engine.PlayerController.CleanupPawn", Path::CleanupPawn},
    {"Engine.PlayerController.Reset", Path::Reset},
    {"SFXGame.BioVehicleBase.PlaceExitingDriver", Path::PlaceExit},
    {"SFXGame.BioVehicleBase.SetExitingSquadLocation", Path::SquadPlace},
    {"SFXGame.SFXGameModeVehicle.FireCannon", Path::GunKey},
    {"SFXGame.SFXGameModeVehicle.StopFiringCannon", Path::GunKey},
    {"SFXGame.SFXGameModeVehicle.TryExitVehicle", Path::Key},
    {"SFXGame.SFXGameModeVehicle.LeaveWorld", Path::Key},
    {"SFXGame.SFXGameModeVehicle.RepairVehicle", Path::Key},
    {"SFXGame.SFXGameModeVehicle.TryUprightVehicle", Path::KeyBool},
    {"SFXGame.SFXGameModeVehicle.ToggleVehicleAim", Path::GunKey},
    {"SFXGame.SFXGameModeVehicle.ChangeMagnification", Path::GunKey},
    {"SFXGame.SFXGameModeVehicle.VehicleTightAim", Path::GunKey},
    {"SFXGame.SFXGameModeVehicle.StopVehicleTightAim", Path::GunKey},
    {"SFXGame.SFXGameModeBase.FireWeapon", Path::Fire},
    {"SFXGame.SFXGameModeDefault.TryEnterVehicle", Path::Enter},
    {"Engine.PlayerController.PlayerDriving.ProcessDrive", Path::Drive},
    {"SFXGame.BioVehicleWheeled.Tick", Path::Buttons},
    {"SFXGame.BioVehicleBase.Tick", Path::Buttons},
};
char const* const kViewFunctions[] = {"Engine.Controller.GetPlayerViewPoint", "Engine.PlayerController.GetPlayerViewPoint",
                                      "Engine.AIController.GetPlayerViewPoint", "SFXGame.BioAiController.GetPlayerViewPoint"};
unsigned g_keyLines = 0;
double g_noteShownMs = -1e9;
bool g_buttonsHeld = false, g_driveHeld = false;

void KeyBlocked(UFunction* f, char const* why, std::wstring const& heading = {}, std::wstring const& line = {}) {
    char const* const name = f && f->Name.GetName() ? f->Name.GetName() : "?";
    counters::Add("mako: our key blocked:", name);
    if (g_keyLines++ < 40) Log("mako: our key %s blocked: %s", name, why);
    if (heading.empty()) return notice::HeardRefusal(notice::GameNo::Silent, "our car key: co-op's refusal");
    double const now = static_cast<double>(GetTickCount64());
    if (now - g_noteShownMs > notice::kShortMs) g_noteShownMs = now, notice::Answer(heading, line, notice::kShortMs, {}, "mako");
}

constexpr char kGunsKey[] = "G";
constexpr char kGunsPadKey[] = "XboxTypeS_DPad_Up";

std::wstring SeatName(int slot) {
    return net::SlotName(slot);
}

int RiderSlot() {
    if (!OurCar()) return -1;
    int const driver = DriverSlot(), gunner = GunnerSlot();
    for (int s = 0; s <= 2; ++s) {
        if (s == driver || s == gunner) continue;
        if (s == 0 || net::SlotInHostWorld(s)) return s;
    }
    return -1;
}

std::wstring DrivingHeading() {
    return text::W(text::GameId::DrivingHeading, {SeatName(DriverSlot())});
}
std::wstring GunsHeading() {
    return text::W(text::GameId::PlayerHasTheGuns, {SeatName(GunnerSlot())});
}
std::wstring OurLine() {
    Role const role = OurRole();
    return text::W(role == Role::Driver ? text::GameId::YoureDriving : role == Role::Gunner ? text::GameId::OnTheGuns : text::GameId::RidingAlong);
}

void RecordSeats();

void SetSeats(APawn* car, int driver, int gunner, bool handover, int from, char const* why) {
    g_partnerDrives = driver ? car : nullptr, g_driverSlot = driver, g_gunnerSlot = gunner;
    uint32_t const id = net::CarId(car);
    g_seatsDue.push_back({mecoop::record::CarSeatsValue(driver, gunner, handover, from), id});
    counters::Add("mako: seats: the host's change:", why);
    if (g_lines++ < 200) Log("mako: seats: %s: driver slot %d, gunner slot %d (the car id %u)", why, driver, gunner, id);
    if (handover && gunner == 0) notice::Info(text::W(text::GameId::HandedYouTheGuns, {SeatName(from)}), text::W(text::GameId::OnTheGuns), notice::kShortMs, {}, "mako", true);
    RecordSeats();
}

void RecordSeats() {
    if (g_seatsDue.empty() || rec::CurrentUnit()) return;
    auto due = std::move(g_seatsDue);
    g_seatsDue.clear();
    for (auto const& [value, id] : due) {
        mecoop::record::ScreenCommand item;
        item.screen = mecoop::record::Screen::CharacterRecord, item.call = mecoop::record::MenuCall::CarSeats, item.command = value, item.interaction = id;
        rec::ItemPlace const place = rec::OnScreenCommand(item);
        if (g_lines++ < 200)
            Log("mako: seats: the CarSeats item (value 0x%x, the car id %u) %s", value, id,
                place.recorded ? ("in gap " + std::to_string(place.gap)).c_str() : "not recorded (no records: a player's own load takes the seat)");
    }
}

void HostSeatsLeft() {
    APawn* const car = OurCar();
    if (net::ClientInSession() || !car || g_seated.Get() != car) return;
    int const driver = DriverSlot(), gunner = g_gunnerSlot;
    bool const driverGone = driver && !net::SlotConnected(driver), gunnerGone = gunner && !net::SlotConnected(gunner);
    if (!driverGone && !gunnerGone) return;
    int const nd = driverGone ? 0 : driver;
    int const ng = gunnerGone || (driverGone && gunner == 0) ? (nd ? 0 : net::FirstPlayerSlot()) : gunner;
    SetSeats(car, nd, ng, false, 0, driverGone ? "the driver left the session" : "the gunner left the session");
}

template <class Refuse>
void HandGuns(int from, uint32_t id, Refuse const& refuse) {
    using R = mecoop::proto::UseRefusal;
    APawn* const car = OurCar();
    if (!car || g_seated.Get() != car || net::CarId(car) != id) return refuse(R::Busy, "not our car (a seat change under way)");
    if (g_exitCall.open || !g_handlerEntry.ops.empty() || !g_seatsDue.empty()) return refuse(R::Busy, "a seat change is under way");
    if (GunnerSlot() != from) return refuse(R::Busy, "the requester doesn't gun our car");
    int const rider = RiderSlot();
    if (rider < 0) return refuse(R::Busy, "no rider aboard");
    SetSeats(car, DriverSlot(), rider, true, from, "the gunner handed the guns to the rider");
    refuse(R::None, "run");
}

bool g_gunsAsked = false;
bool g_gunsKeyHeld = false;

void PressGunsKey(char const* why) {
    APawn* const car = OurCar();
    uint32_t const id = car ? net::CarId(car) : 0;
    if (OurRole() != Role::Gunner || RiderSlot() < 0 || !id) {
        counters::Add("mako: guns: our handover key with no rider or not gunning");
        return void(Log("mako: guns: our handover key (%s) does nothing: role %d, rider slot %d", why, static_cast<int>(OurRole()), RiderSlot()));
    }
    if (!net::ClientInSession()) {
        HandGuns(0, id, [](mecoop::proto::UseRefusal reason, char const* text) {
            if (reason == mecoop::proto::UseRefusal::None) return;
            Log("mako: guns: our own handover refused: %s", text);
            notice::HeardRefusal(notice::GameNo::Silent, "our handover of the guns: refused");
        });
        return;
    }
    if (g_gunsAsked) return counters::Add("mako: guns: our handover key while our request is in flight");
    if (!net::SendCarUse({id, mecoop::proto::CarAction::Guns})) return void(Log("mako: guns: our handover request couldn't be sent"));
    g_gunsAsked = true;
    counters::Add("mako: guns: our handover sent to the host");
    Log("mako: guns: our handover of the guns sent to the host (%s; the car id %u, the rider slot %d)", why, id, RiderSlot());
}

void GunsKey(APawn*) {
    APlayerController* const pc = LocalPlayerController();
    UPlayerInput* const input = pc ? pc->PlayerInput : nullptr;
    bool held = false;
    for (unsigned i = 0; input && i < input->PressedKeys.Count(); ++i)
        if (char const* n = input->PressedKeys.GetData()[i].GetName(); n && (_stricmp(n, kGunsKey) == 0 || _stricmp(n, kGunsPadKey) == 0)) held = true;
    if (held && !g_gunsKeyHeld) PressGunsKey("its key");
    g_gunsKeyHeld = held;
}

constexpr char kGunsHintName[] = "mecoopGunsHint";
constexpr char kGunsHint[] = "_root.mecoopGunsHint";
constexpr double kHintKey = 20, kHintKeyGap = 9, kHintFont = 13, kHintKeyFont = 11, kHintY = 600;
struct {
    UBioSFPanel* panel = nullptr;
    std::wstring name;
    bool pad = false;
    bool shown = false;
    unsigned lines = 0;
} g_prompt;

bool MakeGunsHint(flash::Movie const& m, std::wstring const& name, bool pad) {
    if (m.Defined(kGunsHint)) m.Invoke((std::string(kGunsHint) + ".removeMovieClip").c_str(), nullptr);
    flash::Value args[2] = {flash::Value(kGunsHintName), flash::Value(1000)};
    m.Invoke("_root.createEmptyMovieClip", nullptr, args, 2);
    if (!m.Defined(kGunsHint)) return false;
    std::string const hint = kGunsHint;
    char html[128];
    double kw = 0, kh = 0, w = 0, h = 0;
    if (pad) {
        moviedraw::TextIn(m, hint, "k", 2, padicon::Html(padicon::Button::DPadUp, kHintKey), &kw, &kh);
    } else {
        snprintf(html, sizeof html, "<font face='$AeroLight' size='%.0f' color='#EAF7FC'>%s</font>", kHintKeyFont, kGunsKey);
        moviedraw::TextIn(m, hint, "k", 2, html, &kw, &kh);
    }
    snprintf(html, sizeof html, "<font face='$AeroLight' size='%.0f' color='#CFE8F2'>", kHintFont);
    moviedraw::TextIn(m, hint, "t", 3, std::string(html) + moviedraw::Html(text::W(text::GameId::HandGunsTo, {names::Strip(name)})) + "</font>", &w, &h);
    if (!pad) moviedraw::Rect(m, hint, 0, 0, kHintKey, kHintKey, 1, 0x6FB8DC, 100, 0x143C55, 85);
    m.Set((hint + ".k._x").c_str(), flash::Value((kHintKey - kw) / 2 - 2)), m.Set((hint + ".k._y").c_str(), flash::Value((kHintKey - kh) / 2 - 2));
    m.Set((hint + ".t._x").c_str(), flash::Value(kHintKey + kHintKeyGap - 2)), m.Set((hint + ".t._y").c_str(), flash::Value((kHintKey - h) / 2 - 2));
    m.Set((hint + "._x").c_str(), flash::Value(640 - (kHintKey + kHintKeyGap + w) / 2));
    m.Set((hint + "._y").c_str(), flash::Value(kHintY - kHintKey / 2));
    moviedraw::NoHit(m, hint);
    return true;
}

void GunsPrompt(Role role) {
    int const rider = role == Role::Gunner ? RiderSlot() : -1;
    bool const want = rider >= 0;
    if (!want && !g_prompt.shown) return;
    UBioSFPanel* const panel = flash::FindPanel("Reticule");
    flash::Movie const movie = flash::Movie::Of(panel);
    if (!movie) return void(g_prompt = {});
    std::wstring const name = want ? SeatName(rider) : std::wstring();
    bool const pad = padicon::Pad(panel);
    if (want && (panel != g_prompt.panel || name != g_prompt.name || pad != g_prompt.pad || !movie.Defined(kGunsHint))) {
        if (!MakeGunsHint(movie, name, pad)) return;
        g_prompt.panel = panel, g_prompt.name = name, g_prompt.pad = pad;
        counters::Add("mako: guns: the handover prompt made", pad ? "pad" : "keyboard");
        std::string const key = movie.Text((std::string(kGunsHint) + ".k.htmlText").c_str());
        if (g_prompt.lines++ < 20)
            Log("mako: guns: the handover prompt made for the rider %s, on the %s (its key's field: %s)", names::Plain(name).c_str(), pad ? "pad" : "keyboard",
                key.c_str());
    }
    if (want == g_prompt.shown && panel == g_prompt.panel) return;
    if (movie.Defined(kGunsHint)) movie.Set((std::string(kGunsHint) + "._visible").c_str(), flash::Value(want));
    g_prompt.shown = want;
    counters::Add("mako: guns: the handover prompt", want ? "shown" : "hidden");
    if (g_prompt.lines++ < 20) Log("mako: guns: the handover prompt %s", want ? "shown" : "hidden");
}

unsigned g_pathLines = 0;

Path KindOf(UStruct const* node) {
    if (!node) return Path::None;
    for (Watched const& w : g_watched)
        if (w.function == node) return w.kind;
    return Path::None;
}

bool InCar(AController* c) {
    return c && c->Pawn && c->Pawn->IsA(ABioVehicleBase::StaticClass());
}

void PastTheSlots(char const* what, UObject* self) {
    if (g_pathLines++ < 40)
        Log("mako: WARNING %s on %s outside our seat slots' calls, in a session: a seat change past the slots", what,
            PathOf(self).c_str());
    if (net::ClientInSession()) net::Diverged("a seat change past the seat slots");
    else net::DivergedHere("a seat change past the seat slots");
}

uint32_t CanExitHook(UObject* car) {
    loaderguard::Frame frame;
    if (g_exitCall.open && g_exitCall.answering && net::ClientInSession()) {
        counters::Add("mako: BioCanExitVehicle inside the host's exit: the host's yes");
        if (g_lines++ < 200) Log("mako: BioCanExitVehicle of %s inside the host's exit: the host's yes", PathOf(car).c_str());
        return 1;
    }
    uint32_t const answer = g_canExit(car);
    if (g_exitCall.open && g_lines++ < 200) Log("mako: BioCanExitVehicle of %s inside our exit: %u (our game's)", PathOf(car).c_str(), answer);
    return answer;
}

FRotator* AimHook(UObject* behavior, FRotator* out, int32_t turret, FVector const* target) {
    loaderguard::Frame frame;
    APawn* const car = OurCar();
    Role const role = car && static_cast<ABioVehicleBase*>(car)->m_oBehavior == behavior ? OurRole() : Role::None;
    bool const open = g_gun.open;
    Role const outerRole = g_gun.role;
    FFrame* const outerView = g_gun.viewFrame;
    g_gun.open = role != Role::None, g_gun.role = role, g_gun.viewFrame = nullptr;
    FRotator* const r = g_aim(behavior, out, turret, target);
    g_gun.open = open, g_gun.role = outerRole, g_gun.viewFrame = outerView;
    return r;
}

bool Committed(void const* p, size_t n) {
    MEMORY_BASIC_INFORMATION mbi{};
    if (!p || !VirtualQuery(p, &mbi, sizeof mbi) || mbi.State != MEM_COMMIT || (mbi.Protect & (PAGE_NOACCESS | PAGE_GUARD))) return false;
    return reinterpret_cast<uintptr_t>(p) + n <= reinterpret_cast<uintptr_t>(mbi.BaseAddress) + mbi.RegionSize;
}

FRotator* OutRotation(FFrame* stack) {
    int n = 0;
    for (FFrame::FOutParmRec* r = stack->OutParms; r && n < 2 && Committed(r, sizeof *r); r = r->NextOutParm, ++n)
        if (r->Property && Committed(r->Property, sizeof(UProperty)) && r->PropAddr && r->Property->Name.GetName() &&
            !strcmp(r->Property->Name.GetName(), "out_Rotation"))
            return reinterpret_cast<FRotator*>(r->PropAddr);
    return nullptr;
}

void TakePartnerButtons(ABioPlayerController* pc) {
    pc->bFire = g_gun.remoteFire ? 1 : 0;
    pc->bFireCannon = g_gun.remoteCannon ? 1 : 0;
    g_gun.wroteButtons = true;
    if (g_gun.remoteFire != g_gun.tookFire || g_gun.remoteCannon != g_gun.tookCannon) {
        counters::Add("mako: gunner: player 2's buttons in our car's Tick:", g_gun.remoteFire || g_gun.remoteCannon ? "firing" : "released");
        if (g_gun.lines++ < 60)
            Log("mako: gunner: player 2's buttons in our car's Tick: machine gun %u, cannon %u", g_gun.remoteFire ? 1u : 0u, g_gun.remoteCannon ? 1u : 0u);
        g_gun.tookFire = g_gun.remoteFire, g_gun.tookCannon = g_gun.remoteCannon;
    }
}

constexpr uintptr_t kGetRbRva = 0x629750, kApplyRbRva = 0x6268e0;
using GetRbFn = uint32_t (*)(AActor* actor, FRigidBodyState* out);
using ApplyRbFn = void (*)(AActor* actor, FRigidBodyState const* state, float* angErrorAccumulator, FVector* outDelta);
constexpr uint8_t kRigidBody = 10;
constexpr unsigned kCoastMissedTicks = 15;
bool g_testNoCoast = false;

double QpcMs() {
    static LARGE_INTEGER const f = [] {
        LARGE_INTEGER v;
        QueryPerformanceFrequency(&v);
        return v;
    }();
    LARGE_INTEGER c;
    QueryPerformanceCounter(&c);
    return static_cast<double>(c.QuadPart) * 1000.0 / static_cast<double>(f.QuadPart);
}

struct Watcher {
    double nextSendMs = 0;
    unsigned sent = 0;
    bool have = false, fresh = false;
    bool coasting = false;
    bool fuelsNew = false;
    double freshMs = 0;
    mecoop::proto::CarDrive newest{};
    unsigned received = 0, older = 0, otherCar = 0, applied = 0, notRigid = 0, noBody = 0, drives = 0, buttons = 0;
    double sumErr = 0, maxErr = 0, sumZ = 0, maxZ = 0, sumTurn = 0, maxTurn = 0, sumAge = 0, maxAge = 0, sumOneWay = 0;
    unsigned over100 = 0, over500 = 0, late100 = 0;
    unsigned coastTimes = 0, coastFrames = 0;
    double maxWaitMs = 0;
    unsigned lines = 0;
    bool physicsLined = false;
} g_watch;

void ResetWatchMeasure() {
    unsigned const lines = g_watch.lines;
    bool const have = g_watch.have, fresh = g_watch.fresh, coasting = g_watch.coasting, fuelsNew = g_watch.fuelsNew;
    mecoop::proto::CarDrive const newest = g_watch.newest;
    double const next = g_watch.nextSendMs, freshMs = g_watch.freshMs;
    unsigned const sent = g_watch.sent;
    g_watch = {};
    g_watch.lines = lines, g_watch.have = have, g_watch.fresh = fresh, g_watch.coasting = coasting, g_watch.fuelsNew = fuelsNew,
    g_watch.newest = newest, g_watch.nextSendMs = next, g_watch.freshMs = freshMs, g_watch.sent = sent;
}

void TakeDriverDrive(APlayerController_execProcessDrive_Parms* p) {
    p->InJump = 0;
    if (!g_watch.have || g_watch.coasting) {
        p->InForward = p->InStrafe = p->InUp = 0;
        return;
    }
    p->InForward = g_watch.newest.throttle, p->InStrafe = -g_watch.newest.steering, p->InUp = g_watch.newest.rise;
    ++g_watch.drives;
}

void TakeDriverButtons(APawn* car, ABioPlayerController* pc) {
    if (!g_watch.have || g_watch.coasting) {
        pc->bJumpJetsOn = pc->bBoostersOn = 0;
        return;
    }
    pc->bJumpJetsOn = g_watch.newest.jets ? 1 : 0;
    pc->bBoostersOn = g_watch.newest.boost ? 1 : 0;
    if (g_watch.fuelsNew && car->IsA(ABioVehicleWheeled::StaticClass())) {
        g_watch.fuelsNew = false;
        auto* w = static_cast<ABioVehicleWheeled*>(car);
        w->CurrentJumpFuel = g_watch.newest.jumpFuel, w->CurrentBoostFuel = g_watch.newest.boostFuel;
        w->bRanOutOfJumpFuel = g_watch.newest.ranOutJump ? 1 : 0, w->bRanOutOfBoostFuel = g_watch.newest.ranOutBoost ? 1 : 0;
    }
    ++g_watch.buttons;
}

double TurnBetweenDeg(FQuat const& a, FQuat const& b) {
    double const dot = std::fabs(static_cast<double>(a.X) * b.X + static_cast<double>(a.Y) * b.Y + static_cast<double>(a.Z) * b.Z +
                                 static_cast<double>(a.W) * b.W);
    return 2.0 * std::acos(std::min(1.0, dot)) * 180.0 / 3.14159265358979323846;
}

struct Attitude {
    double yaw, pitch, roll, tilt;
};

Attitude AttitudeOf(FQuat const& q) {
    double const x = q.X, y = q.Y, z = q.Z, w = q.W, k = 180.0 / 3.14159265358979323846;
    double const fx = 1 - 2 * (y * y + z * z), fy = 2 * (x * y + w * z), fz = 2 * (x * z - w * y);
    double const ry = 2 * (y * z + w * x), uz = 1 - 2 * (x * x + y * y);
    return {std::atan2(fy, fx) * k, std::asin(std::clamp(fz, -1.0, 1.0)) * k, std::atan2(ry, uz) * k, std::acos(std::clamp(uz, -1.0, 1.0)) * k};
}

double YawStepDeg(Attitude const& a, Attitude const& b) {
    double d = std::fmod(b.yaw - a.yaw + 540.0, 360.0) - 180.0;
    return std::fabs(d);
}

bool FlipStep(Attitude const& a, Attitude const& b) {
    bool const level = std::fabs(a.pitch) < 72.0 && std::fabs(b.pitch) < 72.0;
    return (level && YawStepDeg(a, b) > 90.0) || (a.tilt <= 90.0) != (b.tilt <= 90.0);
}

struct FlipSent {
    bool have = false;
    FQuat q{};
    double ms = 0;
} g_flipSent;
unsigned g_flipLines = 0;
bool g_testFlip = false;
double g_testFlipDeg = 180;

bool FlipLine(char const* counter) {
    counters::Add(counter);
    return g_flipLines < 40 && ++g_flipLines;
}

bool WriteSlot(void** slot, void* fn) {
    DWORD old;
    if (!VirtualProtect(slot, sizeof(void*), PAGE_READWRITE, &old)) return false;
    *slot = fn;
    VirtualProtect(slot, sizeof(void*), old, &old);
    return true;
}

bool Wrap(uintptr_t slotRva, uintptr_t gameRva, void* hook, void*** kept, char const* what) {
    auto** slot = reinterpret_cast<void**>(Base() + slotRva);
    if (reinterpret_cast<uintptr_t>(*slot) != Base() + gameRva)
        return Log("mako: WARNING %s's slot holds rva 0x%llx, not the supported build's 0x%llx (another module's wrap?): not wrapped", what,
                   static_cast<unsigned long long>(reinterpret_cast<uintptr_t>(*slot) - Base()), static_cast<unsigned long long>(gameRva)),
               false;
    if (!WriteSlot(slot, hook)) return Log("mako: WARNING %s's slot couldn't be written", what), false;
    *kept = slot;
    return true;
}

bool g_crosshairHidden = false;
unsigned g_crosshairLines = 0;

void ShowReticleAgain() {
    flash::Movie const movie = flash::Movie::Of(flash::FindPanel("Reticule"));
    if (!movie) return;
    if (!movie.Bool("_root._visible")) movie.Set("_root._visible", flash::Value(true));
    g_crosshairHidden = false;
}

UFunction* g_effectHeal = nullptr;
UFunction* g_repairImpact = nullptr;

}

bool Install() {
    unsigned found = 0;
    for (Watched& w : g_watched) {
        UObject* o = EngineFindObject(w.path);
        w.function = o && o->IsA(UFunction::StaticClass()) ? static_cast<UFunction*>(o) : nullptr;
        if (w.function) ++found;
        else Log("mako: WARNING %s not found: not watched", w.path);
    }
    Log("mako: %u of %zu seat paths and keys watched (LoadVehicle, DriverEnter, DriverLeave, OnPossess, DriverDied, CleanupPawn, Reset; the "
        "vehicle mode's keys, its fire, the use key's entry, the drive's input)",
        found, std::size(g_watched));
    if (!loaderguard::Available())
        return Log("mako: WARNING the loader has no MECoopLoaderEnter/Leave (older loader): the seat slots not wrapped"), false;
    g_enter = reinterpret_cast<EnterFn>(Base() + kEnterRva), g_exit = reinterpret_cast<ExitFn>(Base() + kExitRva);
    bool const enter = Wrap(kEnterSlotRva, kEnterRva, reinterpret_cast<void*>(&EnterHook), &g_enterSlot, "BioEnterVehicle (+0xb88)");
    bool const exit = Wrap(kExitSlotRva, kExitRva, reinterpret_cast<void*>(&ExitHook), &g_exitSlot, "BioExitVehicle (+0xb90)");
    g_canExit = reinterpret_cast<CanExitFn>(Base() + kCanExitRva);
    bool const canExit = Wrap(kCanExitSlotRvas[0], kCanExitRva, reinterpret_cast<void*>(&CanExitHook), &g_canExitSlots[0], "BioVehicleBase's BioCanExitVehicle (+0xc20)") &&
                         Wrap(kCanExitSlotRvas[1], kCanExitRva, reinterpret_cast<void*>(&CanExitHook), &g_canExitSlots[1], "BioVehicleWheeled's BioCanExitVehicle (+0xc20)");
    if (enter && exit) Log("mako: the seat slots wrapped (BioPlayerController +0xb88 at rva 0x%llx, +0xb90 at 0x%llx)",
                           static_cast<unsigned long long>(kEnterSlotRva), static_cast<unsigned long long>(kExitSlotRva));
    g_aim = reinterpret_cast<AimFn>(Base() + kAimRva);
    bool const aim = Wrap(kAimSlotRvas[0], kAimRva, reinterpret_cast<void*>(&AimHook), &g_aimSlots[0], "BioVehicleBehaviorBase's turret aim (+0x7d0)") &&
                     Wrap(kAimSlotRvas[1], kAimRva, reinterpret_cast<void*>(&AimHook), &g_aimSlots[1], "BioVehicleBehaviorWheeled's turret aim (+0x7d0)");
    g_gun.viewFunctions.clear();
    for (char const* path : kViewFunctions)
        if (UObject* f = EngineFindObject(path); f && f->IsA(UFunction::StaticClass())) g_gun.viewFunctions.push_back(static_cast<UFunction*>(f));
        else Log("mako: WARNING %s not found: the gunner's view not read there", path);
    auto function = [](char const* path) {
        UObject* const o = EngineFindObject(path);
        return o && o->IsA(UFunction::StaticClass()) ? static_cast<UFunction*>(o) : nullptr;
    };
    g_effectHeal = function("SFXGameContent_Powers.BioPowerScriptDesign.EffectHeal");
    g_repairImpact = function("SFXGameContent_Powers.BioRepairScript.OnImpact");
    if (!g_effectHeal || !g_repairImpact) {
        Log("mako: WARNING the repair's EffectHeal (%s) or OnImpact (%s) not found: player 2 hears no repair", g_effectHeal ? "found" : "missing",
            g_repairImpact ? "found" : "missing");
        g_effectHeal = nullptr;
    }
    if (aim) Log("mako: the turret aim slots wrapped (rva 0x%llx, 0x%llx): the gunner's view, %zu view functions", static_cast<unsigned long long>(kAimSlotRvas[0]),
                 static_cast<unsigned long long>(kAimSlotRvas[1]), g_gun.viewFunctions.size());
    return enter && exit && canExit && aim;
}

void Uninstall() {
    if (g_enterSlot) WriteSlot(g_enterSlot, reinterpret_cast<void*>(g_enter)), g_enterSlot = nullptr;
    if (g_exitSlot) WriteSlot(g_exitSlot, reinterpret_cast<void*>(g_exit)), g_exitSlot = nullptr;
    for (void**& slot : g_canExitSlots)
        if (slot) WriteSlot(slot, reinterpret_cast<void*>(g_canExit)), slot = nullptr;
    for (void**& slot : g_aimSlots)
        if (slot) WriteSlot(slot, reinterpret_cast<void*>(g_aim)), slot = nullptr;
    if (g_gun.wroteButtons)
        if (auto* pc = LocalPlayerController(); pc && pc->IsA(ABioPlayerController::StaticClass()))
            static_cast<ABioPlayerController*>(pc)->bFire = static_cast<ABioPlayerController*>(pc)->bFireCannon = 0;
    if (g_crosshairHidden) ShowReticleAgain();
}

bool SeatedByGame(APawn* car) {
    return car && g_seated.Get() == car;
}

void OnScriptReturn(UObject*, FFrame* stack) {
    if (g_gun.viewFrame && stack == g_gun.viewFrame) {
        g_gun.viewFrame = nullptr;
        FRotator* const rot = OutRotation(stack);
        if (!rot) {
            counters::Add("mako: gunner: no out_Rotation in the aim call's GetPlayerViewPoint");
            return;
        }
        if (g_gun.role == Role::Gunner) {
            g_gun.view = *rot, g_gun.viewNew = true;
        } else if ((g_gun.role == Role::Driver || g_gun.role == Role::Rider) && g_gun.haveView) {
            *rot = g_gun.remoteView;
            counters::Add("mako: gunner: our turret answered with player 2's view");
        }
        return;
    }
    if (!g_exitCall.placeFrame || stack != g_exitCall.placeFrame) return;
    bool const placed = g_exitCall.placeResult && *static_cast<uint32_t*>(g_exitCall.placeResult);
    if (placed) g_exitCall.hasCentre = true;
    size_t const call = g_exitCall.places.size() / 3 - 1;
    if (call >= kMostPlaceResults) {
        Log("mako: WARNING the host's exit made placement call %zu: past the record's %u results", call + 1, kMostPlaceResults);
        net::DivergedHere("an exit's placement past the record's results");
    } else if (placed) {
        g_exitCall.placeResults |= 1u << call;
    }
    g_exitCall.placeFrame = nullptr, g_exitCall.placeResult = nullptr;
}

void OnHostSeat(uint32_t kind, uint32_t value, UObject* vehicle, std::vector<float> const& places, uint32_t gap) {
    char const* const what = kind == kEnter ? "enter" : "exit";
    auto* pc = LocalPlayerController();
    APawn* const car = AsCar(vehicle);
    bool const leaveFailed = kind == kExit && !(value & 1u) && (value & kLeaveFailed);
    if (!(value & 1u) && !leaveFailed) {
        if (g_lines++ < 200) Log("mako: the host's seat %s at gap %u failed there: nothing to make here", what, gap);
        return;
    }
    if (!pc || !pc->IsA(ABioPlayerController::StaticClass()) || (kind == kEnter && !car) || (kind == kExit && (!InCar(pc) || (car && pc->Pawn != car)))) {
        Log("mako: WARNING the host's seat %s at gap %u: %s (our controller's pawn %s, the host's car %s)", what, gap,
            !pc ? "no player controller here"
            : kind == kEnter && !car ? "its car isn't here"
            : kind == kExit ? "our controller isn't in that car"
                            : "no player controller here",
            PathOf(pc ? pc->Pawn : nullptr).c_str(), PathOf(vehicle).c_str());
        net::Diverged("the host's seat change between passes can't be made here");
        return;
    }
    g_gapSeat.active = true, g_gapSeat.kind = kind, g_gapSeat.value = value, g_gapSeat.places = places;
    uint32_t result = 0;
    if (kind == kEnter) {
        ABioPlayerController_execBioEnterVehicle_Parms p;
        p.oVehicle = static_cast<ABioVehicleBase*>(car);
        CallFunction(pc, L"BioEnterVehicle", &p, true);
        result = p.ReturnValue;
    } else {
        ABioPlayerController_execBioExitVehicle_Parms p;
        p.bForceExit = (value >> 1) & 1u;
        CallFunction(pc, L"BioExitVehicle", &p, true);
        result = p.ReturnValue;
    }
    bool const reached = !g_gapSeat.active;
    g_gapSeat.active = false;
    if (leaveFailed && reached) return;
    if (!reached || !result) {
        Log("mako: WARNING the host's seat %s at gap %u: ours %s (our controller's pawn %s)", what, gap, reached ? "failed" : "didn't reach the slot",
            PathOf(pc->Pawn).c_str());
        if (!reached) net::Diverged("the host's seat change between passes didn't reach our seat slot");
        return;
    }
    counters::Add("mako: the host's seat made here:", what);
    if (g_lines++ < 200) Log("mako: the host's seat %s at gap %u made here: our controller's pawn %s", what, gap, PathOf(pc->Pawn).c_str());
}

bool ScriptOverride(UObject* self, FFrame* stack, void* result) {
    Path const kind = KindOf(stack->Node);
    if (kind == Path::None) return false;
    switch (kind) {
    case Path::SquadPlace:
        if (!g_exitCall.open || g_exitCall.answering || !stack->Locals || !result) return false;
        {
            auto const* p = reinterpret_cast<ABioVehicleBase_execSetExitingSquadLocation_Parms const*>(stack->Locals);
            g_exitCall.placeFrame = stack, g_exitCall.placeResult = result;
            g_exitCall.places.insert(g_exitCall.places.end(), {p->vExitCenterLocation.X, p->vExitCenterLocation.Y, p->vExitCenterLocation.Z});
        }
        return false;
    case Path::PlaceExit: {
        if (!net::ClientInSession() || !g_exitCall.open || !g_exitCall.answering || !result) return false;
        if (g_exitCall.hostResult && g_exitCall.places.size() < 3) return false;
        auto* car = static_cast<AVehicle*>(self);
        APawn* driver = stack->Locals ? reinterpret_cast<ABioVehicleBase_execPlaceExitingDriver_Parms*>(stack->Locals)->ExitingDriver : nullptr;
        if (!driver) driver = car->Driver;
        if (!driver) return false;
        APawn_execGetCollisionRadius_Parms radius;
        CallFunction(driver, L"GetCollisionRadius", &radius, true);
        uint32_t last = 0;
        size_t const n = g_exitCall.places.size() / 3;
        for (size_t i = 0; i < n; ++i) {
            ABioVehicleBase_execSetExitingSquadLocation_Parms place;
            place.vExitCenterLocation = {g_exitCall.places[3 * i], g_exitCall.places[3 * i + 1], g_exitCall.places[3 * i + 2]};
            place.fPlacementOffset = 4.0f * radius.ReturnValue;
            CallFunction(car, L"SetExitingSquadLocation", &place, true);
            last = place.ReturnValue;
            bool const hostPlaced = i < kMostPlaceResults && ((g_exitCall.placeResults >> i) & 1u);
            if (!g_exitCall.hostResult && (i >= kMostPlaceResults || (place.ReturnValue != 0) != hostPlaced)) {
                Log("mako: WARNING PlaceExitingDriver of %s: placement %zu of %zu ours %u, the host's %u", PathOf(car).c_str(), i + 1, n, place.ReturnValue,
                    hostPlaced ? 1u : 0u);
                net::Diverged("an exit's squad placement went otherwise here");
            }
            if (g_lines++ < 200)
                Log("mako: PlaceExitingDriver of %s: the host's placement %zu of %zu at (%.1f, %.1f, %.1f), offset %.1f: ours %u", PathOf(car).c_str(), i + 1,
                    n, place.vExitCenterLocation.X, place.vExitCenterLocation.Y, place.vExitCenterLocation.Z, place.fPlacementOffset, place.ReturnValue);
        }
        uint32_t const answer = g_exitCall.hostResult ? last : 0;
        *static_cast<uint32_t*>(result) = answer;
        counters::Add("mako: PlaceExitingDriver answered around the host's centre:", std::to_string(answer));
        return true;
    }
    case Path::Key: {
        if (!net::ClientInSession()) return false;
        auto* f = static_cast<UFunction*>(stack->Node);
        char const* const name = f->Name.GetName() ? f->Name.GetName() : "";
        using A = mecoop::proto::CarAction;
        A const action = !strcmp(name, "TryExitVehicle") ? A::Exit : !strcmp(name, "LeaveWorld") ? A::LeaveWorld : A::Repair;
        APawn* const car = OurCar();
        uint32_t const id = car ? net::CarId(car) : 0;
        if (action == A::Exit && g_exitAsked) return counters::Add("mako: our exit key while our request is in flight"), true;
        if (!id || !net::SendCarUse({id, action})) {
            KeyBlocked(f, "the car has no host's id, or our request couldn't be sent");
            return true;
        }
        if (action == A::Exit) g_exitAsked = true;
        counters::Add("mako: our car key sent to the host:", name);
        if (g_keyLines++ < 40) Log("mako: our car key %s sent to the host (the car id %u): the host runs it", name, id);
        return true;
    }
    case Path::KeyBool:
        if (OurRole() != Role::Gunner && OurRole() != Role::Rider) return false;
        if (result) *static_cast<uint32_t*>(result) = 0;
        KeyBlocked(static_cast<UFunction*>(stack->Node), "the other player drives", DrivingHeading(), OurLine());
        return true;
    case Path::GunKey:
        if (OurRole() != Role::Driver && OurRole() != Role::Rider) return false;
        KeyBlocked(static_cast<UFunction*>(stack->Node), "another player has the car's guns", GunsHeading(), OurLine());
        return true;
    case Path::Buttons: {
        auto* car = static_cast<APawn*>(self);
        if (!Ours(car->Controller) || !car->Controller->IsA(ABioPlayerController::StaticClass())) return false;
        auto* pc = static_cast<ABioPlayerController*>(car->Controller);
        Role const role = OurRole();
        if (role == Role::Driver) return TakePartnerButtons(pc), false;
        if (role == Role::Rider) TakePartnerButtons(pc);
        else if (role != Role::Gunner) return false;
        bool const held = pc->bJumpJetsOn || pc->bBoostersOn;
        if (held && !g_buttonsHeld) counters::Add("mako: our jump jets and boosters replaced by the driver's");
        if (held && !g_buttonsHeld && g_keyLines++ < 40)
            Log("mako: our jump jets %u and boosters %u replaced by the driver's: the other player drives", pc->bJumpJetsOn, pc->bBoostersOn);
        g_buttonsHeld = held;
        TakeDriverButtons(car, pc);
        return false;
    }
    case Path::Fire:
        if ((OurRole() != Role::Driver && OurRole() != Role::Rider) || !self->IsA(USFXGameModeVehicle::StaticClass())) return false;
        KeyBlocked(static_cast<UFunction*>(stack->Node), "another player has the car's guns", GunsHeading(), OurLine());
        return true;
    case Path::Enter: {
        if (!net::ClientInSession() && g_handlerEntry.ops.empty()) return false;
        UObject* const outer = self->Outer;
        if (!outer || !outer->IsA(ABioPlayerController::StaticClass())) return false;
        auto* pc = static_cast<ABioPlayerController*>(outer);
        AActor* const selection = pc->m_oPlayerSelection ? pc->m_oPlayerSelection->m_oCurrentSelectionTarget : nullptr;
        if (!selection || !selection->IsA(ABioVehicleBase::StaticClass()) || !pc->Pawn) return false;
        UBioVehicleBehaviorBase* const behavior = static_cast<ABioVehicleBase*>(selection)->m_oBehavior;
        if (!behavior) return false;
        UBioActorBehavior_execIsWithinUseRange_Parms range;
        range.vRefLocation = pc->Pawn->Location;
        CallFunction(behavior, L"IsWithinUseRange", &range, true);
        if (!range.ReturnValue) return false;
        if (!net::ClientInSession()) {
            DropHandlerEntry("our own entry past its car and range test while it was pending: the entry is ours");
            return false;
        }
        if (result) *static_cast<uint32_t*>(result) = 0;
        uint32_t const id = net::CarId(selection);
        if (g_enterAsked) return counters::Add("mako: our use of the car while our request is in flight"), true;
        if (!id || !net::SendCarUse({id, mecoop::proto::CarAction::Enter})) {
            KeyBlocked(static_cast<UFunction*>(stack->Node), "the car has no host's id, or our request couldn't be sent");
            return true;
        }
        g_enterAsked = true;
        counters::Add("mako: our use of the car sent to the host");
        if (g_keyLines++ < 40) Log("mako: our use of the car %s (id %u) sent to the host: player 2 asks to drive", PathOf(selection).c_str(), id);
        return true;
    }
    case Path::Drive:
        if ((OurRole() != Role::Gunner && OurRole() != Role::Rider) || !Ours(self) || !stack->Locals) return false;
        {
            auto* p = reinterpret_cast<APlayerController_execProcessDrive_Parms*>(stack->Locals);
            bool const held = p->InForward != 0 || p->InStrafe != 0 || p->InUp != 0 || p->InJump;
            if (held && !g_driveHeld) counters::Add("mako: our drive input replaced by the driver's");
            if (held && !g_driveHeld && g_keyLines++ < 40)
                Log("mako: our drive input replaced by the driver's (forward %.2f, strafe %.2f, up %.2f, jump %u): the other player drives",
                    p->InForward, p->InStrafe, p->InUp, p->InJump);
            g_driveHeld = held;
            TakeDriverDrive(p);
        }
        return false;
    case Path::LoadVehicle:
        if (!net::ClientInSession()) return false;
        counters::Add("mako: our own LoadVehicle blocked");
        if (g_pathLines++ < 40) Log("mako: our own LoadVehicle blocked (the seat at a load is the host's, its gap item)");
        return true;
    case Path::DriverEnter:
    case Path::DriverLeave: {
        if (stack->PreviousFrame && KindOf(stack->PreviousFrame->Node) == kind) return false;
        if (kind == Path::DriverLeave && g_slotDepth && g_exitCall.open) g_exitCall.leaveRan = true;
        if (!InSession() || g_slotDepth) return false;
        auto* car = static_cast<AVehicle*>(self);
        if (kind == Path::DriverEnter) {
            auto* p = stack->Locals ? *reinterpret_cast<APawn**>(stack->Locals) : nullptr;
            if (p && Ours(p->Controller)) PastTheSlots("DriverEnter", self);
            return false;
        }
        if (!Ours(car->Controller)) return false;
        if (stack->PreviousFrame && KindOf(stack->PreviousFrame->Node) == Path::CleanupPawn && rec::InMapLoad()) return false;
        PastTheSlots("DriverLeave", self);
        return false;
    }
    case Path::OnPossess: {
        if (!InSession() || !Ours(self) || !InCar(static_cast<AController*>(self))) return false;
        if (rec::Recording() || rec::InReplayedUnit()) {
            if (g_pathLines++ < 40)
                Log("mako: WARNING a SeqAct_Possess's OnPossess on our controller in the car %s inside a pass: the game's own on both games (R4)",
                    PathOf(static_cast<AController*>(self)->Pawn).c_str());
            return false;
        }
        PastTheSlots("OnPossess", self);
        return false;
    }
    case Path::DriverDied:
        if (InSession() && Ours(static_cast<AVehicle*>(self)->Controller)) PastTheSlots("DriverDied", self);
        return false;
    case Path::Reset:
        if (InSession() && Ours(self) && InCar(static_cast<AController*>(self))) PastTheSlots("PlayerController.Reset", self);
        return false;
    case Path::CleanupPawn:
        if (InSession() && Ours(self) && InCar(static_cast<AController*>(self)) && !rec::InMapLoad()) PastTheSlots("CleanupPawn", self);
        return false;
    case Path::None: break;
    }
    return false;
}

APawn* OurCar() {
    APlayerController* const pc = LocalPlayerController();
    return InCar(pc) ? pc->Pawn : nullptr;
}

Role OurRole() {
    APawn* const car = OurCar();
    if (!car) return Role::None;
    int own = 0;
    if (net::ClientInSession()) own = net::OwnSlot();
    else if (!net::HostPartnerInOurWorld()) return Role::None;
    if (DriverSlot() == own) return Role::Driver;
    return GunnerSlot() == own ? Role::Gunner : Role::Rider;
}

int DriverSlot() {
    APawn* const car = OurCar();
    return car && g_partnerDrives.Get() == car ? g_driverSlot : 0;
}

int GunnerSlot() {
    return OurCar() ? g_gunnerSlot : 0;
}

std::wstring GunnerName() {
    return SeatName(GunnerSlot());
}

namespace {

constexpr char const* kRepairSound = "StartVehicleRepair";
unsigned g_repairSoundsOwed = 0;
unsigned g_repairLines = 0;

void NoteRepair(UObject* self, FFrame* stack) {
    if (!net::HostPartnerInOurWorld() || !stack->Locals) return;
    FFrame const* const impact = stack->PreviousFrame;
    if (!impact || impact->Node != g_repairImpact || impact->Object != self || !impact->Locals) return;
    auto const* const heal = reinterpret_cast<UBioPowerScriptDesign_execEffectHeal_Parms const*>(stack->Locals);
    auto const* const on = reinterpret_cast<UBioPowerScript_eventOnImpact_Parms const*>(impact->Locals);
    APawn* const car = OurCar();
    if (!car || heal->oCaster != car || heal->oImpacted != car) return counters::Add("mako: repair: a repair not of our car (no sound sent)");
    if (on->nPreviouslyImpacted != 0) return counters::Add("mako: repair: a later impact of a repair (its sound is the first's)");
    if (!car->oBioComponent || !car->oBioComponent->IsA(UBioActorBehavior::StaticClass()))
        return counters::Add("mako: repair: its EffectHeal false (the car has no BioActorBehavior): no sound");
    ++g_repairSoundsOwed;
}

void SendRepairSounds() {
    for (; g_repairSoundsOwed; --g_repairSoundsOwed) {
        menusound::ToPartner(kRepairSound);
        counters::Add("mako: repair: its sound queued for player 2");
        if (g_repairLines++ < 50) Log("mako: repair: our car's repair started: its sound %s queued for player 2", kRepairSound);
    }
}

}

void OnScriptCall(UObject* self, FFrame* stack) {
    if (stack->Node && stack->Node == g_effectHeal) return NoteRepair(self, stack);
    if (!g_gun.open || g_gun.viewFrame || !stack->Node) return;
    APawn* const car = OurCar();
    if (!car || self != car->Controller) return;
    for (UFunction* f : g_gun.viewFunctions)
        if (stack->Node == f) return void(g_gun.viewFrame = stack);
}

bool SameShot(mecoop::proto::ShotAim const& a, mecoop::proto::ShotAim const& b) {
    if (a.target != b.target) return false;
    float const dx = a.point[0] - b.point[0], dy = a.point[1] - b.point[1], dz = a.point[2] - b.point[2];
    return dx * dx + dy * dy + dz * dz < 1;
}

bool PartnerShot(APawn* shooter, AActor* weapon, mecoop::proto::ShotAim* out) {
    if ((OurRole() != Role::Driver && OurRole() != Role::Rider) || !g_gun.haveView) return false;
    APawn* const car = OurCar();
    if (!car || shooter != car || net::WeaponPlaceOf(car, weapon) < 0) return false;
    *out = g_gun.remoteShot;
    return true;
}

void OnPartnerAim(mecoop::proto::CarAim const& m) {
    if (OurRole() != Role::Driver && OurRole() != Role::Rider) return counters::Add("mako: gunner: player 2's view while it doesn't gun here dropped");
    if (!g_gun.haveView && g_gun.lines++ < 60) Log("mako: gunner: player 2's first view for our car: pitch %d, yaw %d", m.pitch, m.yaw);
    g_gun.remoteView = {m.pitch, m.yaw, 0};
    g_gun.remoteShot = m.shot;
    g_gun.haveView = true;
    counters::Add("mako: gunner: player 2's view taken");
}

void OnPartnerUse(mecoop::proto::CarUse const& m, int slot) {
    if (g_useRun.queue.size() >= kUseQueue) {
        net::SendCarUseAnswer({m.car, m.action, mecoop::proto::UseRefusal::Busy}, slot);
        return counters::Add("mako: player 2's car key refused: a flood of requests in one frame");
    }
    g_useRun.queue.push_back({m, slot});
    counters::Add("mako: player 2's car key taken:", std::to_string(static_cast<int>(m.action)));
}

char const* ActionName(mecoop::proto::CarAction a) {
    using A = mecoop::proto::CarAction;
    return a == A::Enter ? "enter" : a == A::Exit ? "exit" : a == A::LeaveWorld ? "leave world" : a == A::Guns ? "hand the guns" : "repair";
}

void OnUseAnswer(mecoop::proto::CarUseAnswer const& m) {
    using A = mecoop::proto::CarAction;
    using R = mecoop::proto::UseRefusal;
    if (m.action == A::Exit) g_exitAsked = false;
    if (m.action == A::Guns) g_gunsAsked = false;
    if (m.reason == R::None) return counters::Add("mako: our car key run by the host:", ActionName(m.action));
    if (m.action == A::Enter) g_enterAsked = false;
    if (m.reason == R::NotUsable && m.action == A::Exit) notice::HeardRefusal(notice::GameNo::VehicleExitError, "our car exit: the host's game refused it");
    else if (m.reason == R::NotUsable && m.action == A::Enter) notice::HeardRefusal(notice::GameNo::Silent, "our car entry: the host's game refused it");
    else if (m.reason != R::Scene && m.reason != R::PlayerOnly && m.reason != R::NotUsable)
        notice::HeardRefusal(notice::GameNo::Silent, m.reason == R::Busy ? "our car key: the host's car is busy" : "our car key: co-op's refusal on the host");
    counters::Add("mako: our car key refused by the host:", std::string(ActionName(m.action)) + ", reason " + std::to_string(static_cast<int>(m.reason)));
    if (g_keyLines++ < 40)
        Log("mako: our car key %s (the car id %u) refused by the host: reason %d", ActionName(m.action), m.car, static_cast<int>(m.reason));
}

USFXGameModeBase* CurrentModeOf(APlayerController* pc, UClass* cls) {
    auto* bpc = static_cast<ABioPlayerController*>(pc);
    if (!bpc->GameModeManager) return nullptr;
    auto const& modes = bpc->GameModeManager->GameModes;
    int const current = bpc->GameModeManager->CurrentMode;
    if (current < 0 || static_cast<unsigned>(current) >= modes.Count()) return nullptr;
    USFXGameModeBase* const m = modes.GetData()[current];
    return m && m->IsA(cls) ? m : nullptr;
}

template <class Refuse>
void RunPartnerEnter(APlayerController* pc, uint32_t id, Refuse const& refuse) {
    using R = mecoop::proto::UseRefusal;
    if (InCar(pc)) return refuse(R::Busy, "we're in a car already");
    if (!CurrentModeOf(pc, USFXGameModeDefault::StaticClass())) return refuse(R::Scene, "our current mode isn't the default mode (a scene, a screen)");
    APawn* const car = AsCar(net::HostCarById(id));
    if (!car) return refuse(R::NotFound, "no car of that id here");
    APawn* const user = net::PartnersCompanion(g_useRun.slot);
    if (!user) return refuse(R::NotFound, "player 2's companion isn't ours to read");
    UBioVehicleBehaviorBase* const behavior = static_cast<ABioVehicleBase*>(car)->m_oBehavior;
    if (!behavior) return refuse(R::NotFound, "the car has no behavior");
    UBioActorBehavior_execIsWithinUseRange_Parms range;
    range.vRefLocation = user->Location;
    CallFunction(behavior, L"IsWithinUseRange", &range, true);
    if (!range.ReturnValue) return refuse(R::NotUsable, "player 2's companion out of the car's use range here");
    AActor_execTriggerEventClass_Parms test;
    test.InEventClass = UBioSeqEvt_VehicleEnter::StaticClass();
    test.InInstigator = pc->Pawn;
    test.ActivateIndex = -1;
    test.bTest = 1;
    CallFunction(car, L"TriggerEventClass", &test, true);
    bool const handled = test.ReturnValue != 0;
    std::vector<ObjRef<UObject>> ops;
    for (unsigned i = 0; i < test.ActivatedEvents.Count(); ++i)
        if (USequenceEvent* e = test.ActivatedEvents.GetData()[i])
            for (unsigned k = 0; k < e->OutputLinks.Count(); ++k)
                for (unsigned l = 0; l < e->OutputLinks.GetData()[k].Links.Count(); ++l)
                    if (USequenceOp* o = e->OutputLinks.GetData()[k].Links.GetData()[l].LinkedOp; o && o->IsA(UBioSeqAct_EnterVehicle::StaticClass()))
                        ops.push_back(ObjRef<UObject>(o));
    test.ActivatedEvents.~TArray();
    if (handled) {
        if (!g_handlerEntry.ops.empty()) return refuse(R::Busy, "an entry through the car's Kismet handler is in flight");
        if (ops.empty()) return refuse(R::PlayerOnly, "the car's Kismet handler reaches no EnterVehicle by its own output (not built: none in LE1)");
        for (ObjRef<UObject> const& o : ops)
            if (!steps::Cover(static_cast<USequenceObject*>(o.Get())))
                return refuse(R::PlayerOnly, "the EnterVehicle op's start isn't hooked (net's steps' starts)");
        AActor_execTriggerEventClass_Parms fire;
        fire.InEventClass = UBioSeqEvt_VehicleEnter::StaticClass();
        fire.InInstigator = pc->Pawn;
        fire.ActivateIndex = -1;
        CallFunction(car, L"TriggerEventClass", &fire, true);
        bool const fired = fire.ReturnValue != 0;
        fire.ActivatedEvents.~TArray();
        if (!fired) return refuse(R::NotUsable, "the car's Kismet handler didn't take the entry");
        bool inPass = false;
        if (!rec::Position(&g_handlerEntry.world, &g_handlerEntry.pass, &inPass))
            return refuse(R::NotFound, "the car's Kismet handler fired, but no records are made here to place its entry's end");
        g_handlerEntry.ops = std::move(ops), g_handlerEntry.car = id, g_handlerEntry.slot = g_useRun.slot;
        counters::Add("mako: player 2's use of the car fired through its Kismet handler");
        if (g_lines++ < 200)
            Log("mako: player 2's use of the car %s fired through its Kismet handler (%zu EnterVehicle ops): the seat there is player 2's",
                PathOf(car).c_str(), g_handlerEntry.ops.size());
        return;
    }
    ABioPlayerController_execBioEnterVehicle_Parms p;
    p.oVehicle = static_cast<ABioVehicleBase*>(car);
    g_useRun.running = true, g_useRun.action = mecoop::proto::CarAction::Enter;
    CallFunction(pc, L"BioEnterVehicle", &p, true);
    g_useRun.running = false;
    if (!p.ReturnValue) return refuse(R::NotUsable, "the game's own entry refused");
    refuse(R::None, "run");
    counters::Add("mako: player 2's use of the car run: player 2 drives");
    if (g_lines++ < 200) Log("mako: player 2's use of the car %s run with Shepard: player 2 drives", PathOf(car).c_str());
}

struct PartnerExitMute {
    menusound::MuteScope sound{"VehicleExitError"};
    ABioWorldInfo* world = nullptr;
    explicit PartnerExitMute(APlayerController* pc) {
        AWorldInfo* const w = pc->WorldInfo;
        if (w && w->IsA(ABioWorldInfo::StaticClass()) && !static_cast<ABioWorldInfo*>(w)->m_bForceDisableTutorials)
            world = static_cast<ABioWorldInfo*>(w), world->m_bForceDisableTutorials = 1;
    }
    ~PartnerExitMute() {
        if (world) world->m_bForceDisableTutorials = 0;
    }
    PartnerExitMute(PartnerExitMute const&) = delete;
    PartnerExitMute& operator=(PartnerExitMute const&) = delete;
};

template <class Refuse>
void RunPartnerKey(APlayerController* pc, uint32_t id, mecoop::proto::CarAction action, Refuse const& refuse) {
    using R = mecoop::proto::UseRefusal;
    using A = mecoop::proto::CarAction;
    APawn* const car = OurCar();
    if (!car) return refuse(R::Busy, "we're not in a car");
    if (net::CarId(car) != id) return refuse(R::NotFound, "we're in another car");
    USFXGameModeBase* const mode = CurrentModeOf(pc, USFXGameModeVehicle::StaticClass());
    if (!mode) return refuse(R::Scene, "our current mode isn't the vehicle mode (a scene, a box)");
    bool handled = false;
    if (action == A::Exit) {
        AActor_execTriggerEventClass_Parms test;
        test.InEventClass = UBioSeqEvt_VehicleExit::StaticClass();
        test.InInstigator = car;
        test.ActivateIndex = -1;
        test.bTest = 1;
        CallFunction(car, L"TriggerEventClass", &test, true);
        handled = test.ReturnValue != 0;
        test.ActivatedEvents.~TArray();
    }
    wchar_t const* const fn = action == A::Exit ? L"TryExitVehicle" : action == A::LeaveWorld ? L"LeaveWorld" : L"RepairVehicle";
    alignas(16) unsigned char parms[16] = {};
    g_useRun.running = true, g_useRun.action = action, g_useRun.exitRan = false, g_useRun.exitResult = 0;
    if (action == A::Exit) {
        PartnerExitMute mute(pc);
        CallFunction(mode, fn, parms, true);
    } else {
        CallFunction(mode, fn, parms, true);
    }
    g_useRun.running = false;
    if (action == A::Exit && !handled && !(g_useRun.exitRan && g_useRun.exitResult))
        return refuse(R::NotUsable, g_useRun.exitRan ? "the game's own exit refused (the car moving or tilted?); its sound and tutorial player 2's alone"
                                           : "the exit slot never ran; its sound and tutorial player 2's alone");
    refuse(R::None, "run");
    counters::Add("mako: player 2's car key run:", ActionName(action));
    if (g_lines++ < 200)
        Log("mako: player 2's car key %s run as ours on %s%s", ActionName(action), PathOf(car).c_str(), handled ? " (its Kismet handler takes the exit)" : "");
}

void RunPartnerUse() {
    std::vector<std::pair<mecoop::proto::CarUse, int>> queue;
    queue.swap(g_useRun.queue);
    for (auto const& [m, slot] : queue) {
        g_useRun.slot = slot;
        uint32_t const id = m.car;
        mecoop::proto::CarAction const action = m.action;
        auto refuse = [id, action, slot](mecoop::proto::UseRefusal reason, char const* why) {
            net::SendCarUseAnswer({id, action, reason}, slot);
            if (reason == mecoop::proto::UseRefusal::None) return;
            counters::Add("mako: player 2's car key refused:", std::string(ActionName(action)) + ": " + why);
            if (g_lines++ < 200) Log("mako: player 2's car key %s (the car id %u) refused: %s", ActionName(action), id, why);
        };
        using R = mecoop::proto::UseRefusal;
        if (!net::HostPartnerInOurWorld()) {
            refuse(R::Busy, "player 2 isn't in our world");
            continue;
        }
        APlayerController* const pc = LocalPlayerController();
        if (!pc || !pc->IsA(ABioPlayerController::StaticClass()) || !pc->Pawn) {
            refuse(R::NotFound, "no player controller or pawn here");
            continue;
        }
        if (action == mecoop::proto::CarAction::Enter) RunPartnerEnter(pc, id, refuse);
        else if (action == mecoop::proto::CarAction::Guns) HandGuns(slot, id, refuse);
        else RunPartnerKey(pc, id, action, refuse);
    }
}

void OnMapLoadEntry() {
    if (g_enterAsked || g_exitAsked || !g_useRun.queue.empty())
        Log("mako: our world ends: car keys in flight (enter %u, exit %u) and %zu queued requests dropped", g_enterAsked ? 1u : 0u, g_exitAsked ? 1u : 0u,
            g_useRun.queue.size());
    g_enterAsked = g_exitAsked = g_gunsAsked = false;
    g_seatsDue.clear();
    g_useRun.queue.clear();
    g_handlerEntry.ops.clear();
}

void OnPartnerFire(mecoop::proto::CarFire const& m) {
    if (OurRole() != Role::Driver && OurRole() != Role::Rider) return counters::Add("mako: gunner: player 2's buttons while it doesn't gun here dropped");
    g_gun.remoteFire = m.fire, g_gun.remoteCannon = m.cannon;
    counters::Add("mako: gunner: player 2's buttons taken:", m.fire || m.cannon ? "firing" : "released");
}

void SendDrive(APawn* car) {
    double const now = QpcMs();
    if (now < g_watch.nextSendMs) return;
    g_watch.nextSendMs = now + net::kSnapshotIntervalMs;
    uint32_t const id = net::CarId(car);
    if (!id) return counters::Add("mako: watcher: our car has no synced id: no body sent");
    uint32_t stamp = 0;
    if (!net::DriveClockMs(&stamp)) return counters::Add("mako: watcher: no host clock yet: no body sent");
    FRigidBodyState rb{};
    if (!reinterpret_cast<GetRbFn>(Base() + kGetRbRva)(car, &rb)) return counters::Add("mako: watcher: our car's body not read (not at rigid body)");
    mecoop::proto::CarDrive m;
    m.car = id, m.hostTimeMs = stamp;
    m.position[0] = rb.Position.X, m.position[1] = rb.Position.Y, m.position[2] = rb.Position.Z;
    m.quaternion[0] = rb.Quaternion.X, m.quaternion[1] = rb.Quaternion.Y, m.quaternion[2] = rb.Quaternion.Z, m.quaternion[3] = rb.Quaternion.W;
    m.linVel[0] = rb.LinVel.X, m.linVel[1] = rb.LinVel.Y, m.linVel[2] = rb.LinVel.Z;
    m.angVel[0] = rb.AngVel.X, m.angVel[1] = rb.AngVel.Y, m.angVel[2] = rb.AngVel.Z;
    m.flags = rb.bNewData;
    auto* v = static_cast<AVehicle*>(car);
    m.throttle = v->Throttle, m.steering = v->Steering, m.rise = v->Rise;
    if (car->Controller && car->Controller->IsA(ABioPlayerController::StaticClass())) {
        auto* pc = static_cast<ABioPlayerController*>(car->Controller);
        m.jets = pc->bJumpJetsOn != 0, m.boost = pc->bBoostersOn != 0;
    }
    if (car->IsA(ABioVehicleWheeled::StaticClass())) {
        auto const* w = static_cast<ABioVehicleWheeled*>(car);
        m.jumpFuel = w->CurrentJumpFuel, m.boostFuel = w->CurrentBoostFuel;
        m.ranOutJump = w->bRanOutOfJumpFuel != 0, m.ranOutBoost = w->bRanOutOfBoostFuel != 0;
    }
    if (!net::SendCarDrive(m)) return;
    if (g_flipSent.have && FlipStep(AttitudeOf(g_flipSent.q), AttitudeOf(rb.Quaternion)) &&
        FlipLine("mako: flip probe: our driven car turned or tipped past 90 degrees between two sends")) {
        Attitude const a = AttitudeOf(g_flipSent.q), b = AttitudeOf(rb.Quaternion);
        double const speed = std::sqrt(static_cast<double>(rb.LinVel.X) * rb.LinVel.X + static_cast<double>(rb.LinVel.Y) * rb.LinVel.Y +
                                       static_cast<double>(rb.LinVel.Z) * rb.LinVel.Z);
        Log("mako: flip probe: our driven car %s turned or tipped past 90 degrees between two sends (%s drives): yaw %.1f pitch %.1f roll %.1f "
            "tilt %.1f -> yaw %.1f pitch %.1f roll %.1f tilt %.1f (heading step %.1f) in %.0f ms; speed %.0f (the body's linear velocity)",
            PathOf(car).c_str(), net::ClientInSession() ? "player 2" : "the host", a.yaw, a.pitch, a.roll, a.tilt, b.yaw, b.pitch, b.roll, b.tilt,
            YawStepDeg(a, b), now - g_flipSent.ms, speed);
    }
    g_flipSent.have = true, g_flipSent.q = rb.Quaternion, g_flipSent.ms = now;
    if (g_watch.sent++ == 0 && g_watch.lines++ < 60)
        Log("mako: watcher: our car's body to player 2: place (%.1f, %.1f, %.1f), linear (%.1f, %.1f, %.1f), angular (%.1f, %.1f, %.1f), flags %u; "
            "throttle %.2f, steering %.2f",
            rb.Position.X, rb.Position.Y, rb.Position.Z, rb.LinVel.X, rb.LinVel.Y, rb.LinVel.Z, rb.AngVel.X, rb.AngVel.Y, rb.AngVel.Z,
            static_cast<unsigned>(rb.bNewData), m.throttle, m.steering);
    counters::Add("mako: watcher: our car's body sent");
}

void WatcherCoast() {
    double beyond = 0, oneWay = 0;
    bool const host = !net::ClientInSession();
    bool const coast = host && !g_testNoCoast && g_watch.have && net::PartnerBodyAge(g_watch.newest.hostTimeMs, &beyond, &oneWay) &&
                       beyond > kCoastMissedTicks * static_cast<double>(net::kSnapshotIntervalMs);
    if (coast && !g_watch.coasting) {
        ++g_watch.coastTimes;
        counters::Add("mako: watcher: player 2's bodies missed their ticks: our car coasts");
        if (g_watch.lines++ < 60)
            Log("mako: watcher: player 2's newest body is %.0f ms old by its stamp (%u of its send periods missed): our car coasts, no "
                "drive or buttons, until a newer one comes",
                beyond, kCoastMissedTicks);
    } else if (!coast && g_watch.coasting && g_watch.lines++ < 60) {
        Log("mako: watcher: a newer body of player 2's: our car takes its drive and buttons again (%u coasting frames since the measure's reset)",
            g_watch.coastFrames);
    }
    if (coast) ++g_watch.coastFrames;
    g_watch.coasting = coast;
}

constexpr double kGlideFromUnits = 223.6068;
constexpr double kGlideMs = 250;
constexpr double kShiftStepUnits = 40;
constexpr double kSlowSpeedSq = 0.3;

struct Glide {
    bool on = false;
    double startMs = 0;
    double offset[3] = {0, 0, 0};
    double done = 0;
    unsigned started = 0, frames = 0, calls = 0, off = 0, anchors = 0, restarts = 0, lines = 0;
    double largest = 0, maxShift = 0, maxMiss = 0, maxResidual = 0;
} g_glide;

double Smoothstep(double f) {
    f = std::clamp(f, 0.0, 1.0);
    return f * f * (3 - 2 * f);
}

double GlideLeft() { return g_glide.on ? 1.0 - g_glide.done : 0.0; }

void ShiftBody(APawn* car, FRigidBodyState const& ours, double const shift[3]) {
    double const v[3] = {ours.LinVel.X * 0.001, ours.LinVel.Y * 0.001, ours.LinVel.Z * 0.001};
    double const length = std::sqrt(shift[0] * shift[0] + shift[1] * shift[1] + shift[2] * shift[2]);
    bool const snaps = (ours.bNewData & 2) || v[0] * v[0] + v[1] * v[1] + v[2] * v[2] <= kSlowSpeedSq || length >= kGlideFromUnits;
    double const k = snaps ? 1.0 : 5.0;
    FRigidBodyState st = ours;
    st.Position.X = static_cast<float>(ours.Position.X + k * shift[0]);
    st.Position.Y = static_cast<float>(ours.Position.Y + k * shift[1]);
    st.Position.Z = static_cast<float>(ours.Position.Z + k * shift[2]);
    if (!snaps) {
        st.LinVel.X = static_cast<float>(ours.LinVel.X - 40.0 * shift[0]);
        st.LinVel.Y = static_cast<float>(ours.LinVel.Y - 40.0 * shift[1]);
        st.LinVel.Z = static_cast<float>(ours.LinVel.Z - 40.0 * shift[2]);
    }
    st.bNewData = static_cast<uint8_t>(ours.bNewData | 1u);
    FVector delta{0, 0, 0};
    reinterpret_cast<ApplyRbFn>(Base() + kApplyRbRva)(car, &st, &static_cast<ASVehicle*>(car)->AngErrorAccumulator, &delta);
    ++g_glide.calls;
    double const miss = std::sqrt((delta.X - shift[0]) * (delta.X - shift[0]) + (delta.Y - shift[1]) * (delta.Y - shift[1]) +
                                  (delta.Z - shift[2]) * (delta.Z - shift[2]));
    g_glide.maxMiss = std::max(g_glide.maxMiss, miss);
    if (miss > 1.0) {
        ++g_glide.off;
        counters::Add("mako: watcher: a glide's shift off the asked move by over a unit");
        if (g_glide.lines++ < 60)
            Log("mako: watcher: a glide's shift asked (%.1f, %.1f, %.1f) by %s, the body moved (%.1f, %.1f, %.1f); speed %.2f m/s, flags %u",
                shift[0], shift[1], shift[2], snaps ? "the snap" : "the blend", delta.X, delta.Y, delta.Z,
                std::sqrt(v[0] * v[0] + v[1] * v[1] + v[2] * v[2]), static_cast<unsigned>(ours.bNewData));
    }
}

void WatcherGlide(APawn* car) {
    if (!g_glide.on) return;
    if (car->Physics != kRigidBody) return void(g_glide.on = false);
    double const now = Smoothstep((QpcMs() - g_glide.startMs) / kGlideMs);
    double const share = now - g_glide.done;
    g_glide.done = now;
    if (now >= 1.0) g_glide.on = false;
    if (share <= 0) return;
    ++g_glide.frames;
    double total[3] = {-g_glide.offset[0] * share, -g_glide.offset[1] * share, -g_glide.offset[2] * share};
    double const length = std::sqrt(total[0] * total[0] + total[1] * total[1] + total[2] * total[2]);
    g_glide.maxShift = std::max(g_glide.maxShift, length);
    int const calls = length >= kGlideFromUnits ? 1 : std::max(1, static_cast<int>(std::ceil(length / kShiftStepUnits)));
    for (int i = 0; i < calls; ++i) {
        FRigidBodyState ours{};
        if (!reinterpret_cast<GetRbFn>(Base() + kGetRbRva)(car, &ours)) return void(g_glide.on = false);
        double const step[3] = {total[0] / calls, total[1] / calls, total[2] / calls};
        ShiftBody(car, ours, step);
    }
}

void StartGlide(FRigidBodyState const& ours, FRigidBodyState const& host, double err) {
    g_glide.on = true, g_glide.startMs = QpcMs(), g_glide.done = 0;
    g_glide.offset[0] = ours.Position.X - host.Position.X;
    g_glide.offset[1] = ours.Position.Y - host.Position.Y;
    g_glide.offset[2] = ours.Position.Z - host.Position.Z;
    ++g_glide.started, g_glide.largest = std::max(g_glide.largest, err);
    counters::Add("mako: watcher: a correction over the game's snap distance glides");
    if (g_glide.lines++ < 60)
        Log("mako: watcher: a correction of %.0f units (the game snaps at %.0f) glides over %.0f ms: offset (%.0f, %.0f, %.0f)", err, kGlideFromUnits,
            kGlideMs, g_glide.offset[0], g_glide.offset[1], g_glide.offset[2]);
}

void Reanchor(FRigidBodyState const& ours, FRigidBodyState const& host) {
    double const left = GlideLeft();
    double const want[3] = {ours.Position.X - host.Position.X, ours.Position.Y - host.Position.Y, ours.Position.Z - host.Position.Z};
    double const dx = want[0] - g_glide.offset[0] * left, dy = want[1] - g_glide.offset[1] * left, dz = want[2] - g_glide.offset[2] * left;
    double const residual = std::sqrt(dx * dx + dy * dy + dz * dz);
    double const gap = std::sqrt(want[0] * want[0] + want[1] * want[1] + want[2] * want[2]);
    g_glide.maxResidual = std::max(g_glide.maxResidual, residual);
    if (residual >= kGlideFromUnits || (left < 1e-3 && gap >= kGlideFromUnits)) {
        g_glide.startMs = QpcMs(), g_glide.done = 0;
        for (int i = 0; i < 3; ++i) g_glide.offset[i] = want[i];
        ++g_glide.restarts;
        counters::Add("mako: watcher: a glide restarted by a host body off its schedule by the game's snap distance");
        if (g_glide.lines++ < 60)
            Log("mako: watcher: a host body %.0f units off the glide's schedule with %.2f of it left: the glide restarts over %.0f ms from a gap of %.0f",
                residual, left, kGlideMs, gap);
        return;
    }
    if (left < 1e-3) return void(g_glide.on = false);
    for (int i = 0; i < 3; ++i) g_glide.offset[i] = want[i] / left;
    ++g_glide.anchors;
}

constexpr double kTurnOffDeg = 20;
struct TurnRun {
    bool on = false;
    unsigned applies = 0, lines = 0;
    double startMs = 0, lastMs = 0, most = 0;
    APawn* car = nullptr;
} g_turnRun;
void TurnAfterApply(APawn* car, FRigidBodyState const& before, FRigidBodyState const& body, FVector const& delta) {
    FRigidBodyState after{};
    if (!reinterpret_cast<GetRbFn>(Base() + kGetRbRva)(car, &after)) return;
    double const left = TurnBetweenDeg(after.Quaternion, body.Quaternion);
    double const now = QpcMs();
    if (g_turnRun.on && (g_turnRun.car != car || now - g_turnRun.lastMs > 1000)) {
        g_turnRun.on = false;
        if (g_turnRun.lines++ < 80)
            Log("mako: watcher: a run of %u applies over %.0f ms leaving our car 20 degrees or more off the driver's body ended with its ride (the most %.1f degrees off)",
                g_turnRun.applies, g_turnRun.lastMs - g_turnRun.startMs, g_turnRun.most);
    }
    g_turnRun.lastMs = now;
    if (left < kTurnOffDeg) {
        if (!g_turnRun.on) return;
        g_turnRun.on = false;
        if (g_turnRun.lines++ < 80)
            Log("mako: watcher: our car %s back within 20 degrees of the driver's body after a run of %u applies over %.0f ms (the most %.1f degrees off)",
                PathOf(car).c_str(), g_turnRun.applies, now - g_turnRun.startMs, g_turnRun.most);
        return;
    }
    counters::Add("mako: watcher: our car's rotation 20 degrees or more off the driver's body after its apply");
    if (g_turnRun.on) {
        ++g_turnRun.applies, g_turnRun.most = std::max(g_turnRun.most, left);
        return;
    }
    g_turnRun.on = true, g_turnRun.applies = 1, g_turnRun.startMs = now, g_turnRun.most = left, g_turnRun.car = car;
    counters::Add("mako: watcher: a run of applies leaving our car 20 degrees or more off the driver's body");
    if (g_turnRun.lines++ >= 80) return;
    Attitude const b = AttitudeOf(before.Quaternion), h = AttitudeOf(body.Quaternion), a = AttitudeOf(after.Quaternion);
    auto length = [](FVector const& v) {
        return std::sqrt(static_cast<double>(v.X) * v.X + static_cast<double>(v.Y) * v.Y + static_cast<double>(v.Z) * v.Z);
    };
    Log("mako: watcher: our car %s's rotation %.1f degrees off the driver's body after its apply (before %.1f), a run starts: ours before yaw %.1f "
        "pitch %.1f roll %.1f, the body yaw %.1f pitch %.1f roll %.1f, after yaw %.1f pitch %.1f roll %.1f, the actor's yaw %.1f; speed %.0f, ours "
        "%.0f before and %.0f after, our flags %u, the body's %u; the apply moved our place %.1f units; gliding %d",
        PathOf(car).c_str(), left, TurnBetweenDeg(before.Quaternion, body.Quaternion), b.yaw, b.pitch, b.roll, h.yaw, h.pitch, h.roll, a.yaw, a.pitch,
        a.roll, std::remainder(car->Rotation.Yaw * 360.0 / 65536.0, 360.0), length(body.LinVel), length(before.LinVel), length(after.LinVel),
        static_cast<unsigned>(before.bNewData), static_cast<unsigned>(body.bNewData), length(delta), GlideLeft() > 0 ? 1 : 0);
}

void WatcherApply(APawn* car) {
    if (!g_watch.fresh) return;
    g_watch.fresh = false;
    double const now = QpcMs();
    if (g_watch.freshMs) g_watch.maxWaitMs = std::max(g_watch.maxWaitMs, now - g_watch.freshMs);
    g_watch.freshMs = now;
    if (g_watch.newest.car != net::CarId(car)) return ++g_watch.otherCar, counters::Add("mako: watcher: a host body for another car dropped");
    if (car->Physics != kRigidBody) {
        ++g_watch.notRigid;
        counters::Add("mako: watcher: our car not at rigid body: the host's body not applied");
        if (!g_watch.physicsLined && g_watch.lines++ < 60)
            g_watch.physicsLined = true, Log("mako: watcher: our car %s at physics %u, not rigid body: the host's bodies not applied until it is",
                                             PathOf(car).c_str(), static_cast<unsigned>(car->Physics));
        return;
    }
    g_watch.physicsLined = false;
    mecoop::proto::CarDrive const& m = g_watch.newest;
    FRigidBodyState rb{};
    rb.Position = {m.position[0], m.position[1], m.position[2]};
    rb.Quaternion.X = m.quaternion[0], rb.Quaternion.Y = m.quaternion[1], rb.Quaternion.Z = m.quaternion[2], rb.Quaternion.W = m.quaternion[3];
    rb.LinVel = {m.linVel[0], m.linVel[1], m.linVel[2]};
    rb.AngVel = {m.angVel[0], m.angVel[1], m.angVel[2]};
    rb.bNewData = static_cast<uint8_t>(m.flags | 1u);
    if (g_testFlip && net::ClientInSession()) {
        FQuat const q = rb.Quaternion;
        double const half = g_testFlipDeg * 3.14159265358979323846 / 360.0, c = std::cos(half), s = std::sin(half);
        rb.Quaternion.X = static_cast<float>(c * q.X - s * q.Y), rb.Quaternion.Y = static_cast<float>(c * q.Y + s * q.X);
        rb.Quaternion.Z = static_cast<float>(c * q.Z + s * q.W), rb.Quaternion.W = static_cast<float>(c * q.W - s * q.Z);
        g_testFlip = false;
        Log("mako: test: this host body applied turned %.0f degrees (the flip probe's planted body)", g_testFlipDeg);
    }
    double beyond = 0, oneWay = 0;
    bool const aged = net::PartnerBodyAge(m.hostTimeMs, &beyond, &oneWay);
    FRigidBodyState ours{};
    bool flip = false;
    if (reinterpret_cast<GetRbFn>(Base() + kGetRbRva)(car, &ours)) {
        flip = FlipStep(AttitudeOf(ours.Quaternion), AttitudeOf(rb.Quaternion));
        double const dx = ours.Position.X - rb.Position.X, dy = ours.Position.Y - rb.Position.Y, dz = ours.Position.Z - rb.Position.Z;
        double const err = std::sqrt(dx * dx + dy * dy + dz * dz), turn = TurnBetweenDeg(ours.Quaternion, rb.Quaternion);
        g_watch.sumErr += err, g_watch.maxErr = std::max(g_watch.maxErr, err);
        g_watch.sumZ += std::fabs(dz), g_watch.maxZ = std::max(g_watch.maxZ, std::fabs(dz));
        g_watch.sumTurn += turn, g_watch.maxTurn = std::max(g_watch.maxTurn, turn);
        g_watch.over100 += err > 100, g_watch.over500 += err > 500;
        if (net::ClientInSession()) {
            if (GlideLeft() > 0) Reanchor(ours, rb);
            else if (err >= kGlideFromUnits) StartGlide(ours, rb, err);
        }
    } else {
        ++g_watch.noBody;
        g_glide.on = false;
    }
    if (double const left = GlideLeft(); left > 0) {
        rb.Position.X = static_cast<float>(rb.Position.X + g_glide.offset[0] * left);
        rb.Position.Y = static_cast<float>(rb.Position.Y + g_glide.offset[1] * left);
        rb.Position.Z = static_cast<float>(rb.Position.Z + g_glide.offset[2] * left);
    }
    if (aged) {
        g_watch.sumAge += beyond, g_watch.maxAge = std::max(g_watch.maxAge, beyond), g_watch.sumOneWay += oneWay;
        g_watch.late100 += beyond > 100;
    }
    FVector delta{0, 0, 0};
    reinterpret_cast<ApplyRbFn>(Base() + kApplyRbRva)(car, &rb, &static_cast<ASVehicle*>(car)->AngErrorAccumulator, &delta);
    TurnAfterApply(car, ours, rb, delta);
    if (flip && FlipLine("mako: flip probe: a host body turned or tipped our car past 90 degrees")) {
        FRigidBodyState after{};
        bool const read = reinterpret_cast<GetRbFn>(Base() + kGetRbRva)(car, &after) != 0;
        Attitude const a = AttitudeOf(ours.Quaternion), h = AttitudeOf(rb.Quaternion), n = AttitudeOf(read ? after.Quaternion : ours.Quaternion);
        double const speed = std::sqrt(static_cast<double>(rb.LinVel.X) * rb.LinVel.X + static_cast<double>(rb.LinVel.Y) * rb.LinVel.Y +
                                       static_cast<double>(rb.LinVel.Z) * rb.LinVel.Z);
        Log("mako: flip probe: a host body turned or tipped our car %s past 90 degrees (%s drives): ours before yaw %.1f pitch %.1f roll %.1f "
            "tilt %.1f; the body yaw %.1f pitch %.1f roll %.1f tilt %.1f; after the apply%s yaw %.1f pitch %.1f roll %.1f tilt %.1f; heading "
            "step %.1f; speed %.0f (the body's linear velocity); its age %.1f ms beyond the least-delayed packet (one way %.1f, aged %d); "
            "correction %.0f units; gliding %d",
            PathOf(car).c_str(), net::ClientInSession() ? "the host" : "player 2", a.yaw, a.pitch, a.roll, a.tilt, h.yaw, h.pitch, h.roll, h.tilt,
            read ? "" : " (not read)", n.yaw, n.pitch, n.roll, n.tilt, YawStepDeg(a, h), speed, beyond, oneWay, aged ? 1 : 0,
            std::sqrt(static_cast<double>(delta.X) * delta.X + static_cast<double>(delta.Y) * delta.Y + static_cast<double>(delta.Z) * delta.Z),
            GlideLeft() > 0 ? 1 : 0);
    }
    if (g_watch.applied++ == 0 && g_watch.lines++ < 60)
        Log("mako: watcher: the host's first body applied to our car %s: its place (%.1f, %.1f, %.1f), ours (%.1f, %.1f, %.1f), age %.1f ms beyond "
            "the least-delayed packet (one way %.1f), delta (%.1f, %.1f, %.1f)",
            PathOf(car).c_str(), rb.Position.X, rb.Position.Y, rb.Position.Z, ours.Position.X, ours.Position.Y, ours.Position.Z, beyond, oneWay,
            delta.X, delta.Y, delta.Z);
    counters::Add("mako: watcher: a host body applied to our car");
}

void HideIdleCrosshair(Role role) {
    bool const spectating = role == Role::None && net::Spectating();
    bool const hide = role == Role::Driver || spectating;
    if (!hide && !g_crosshairHidden) return;
    flash::Movie const movie = flash::Movie::Of(flash::FindPanel("Reticule"));
    if (!movie) return;
    bool const visible = movie.Bool("_root._visible");
    if (hide == !visible) {
        if (!hide) g_crosshairHidden = false;
        return;
    }
    movie.Set("_root._visible", flash::Value(!hide));
    g_crosshairHidden = hide;
    counters::Add("mako: crosshair:", spectating ? "the spectator's hidden" : hide ? "the driver's hidden" : "shown again");
    if (g_crosshairLines++ < 20)
        Log("mako: crosshair: %s (our role %s)",
            spectating ? "the spectator's reticle hidden: it aims nothing"
            : hide     ? "the driver's reticle hidden: the gunner aims the turret"
                       : "our reticle shown again",
            role == Role::Driver ? "the driver" : role == Role::Gunner ? "the gunner" : role == Role::Rider ? "the rider" : "none");
}

constexpr double kReticleLineMs = 1000;
double g_reticleDueMs = 0;
unsigned g_reticleLines = 0;

void NoteGunnersReticle() {
    if (!g_reticleDueMs || QpcMs() < g_reticleDueMs) return;
    g_reticleDueMs = 0;
    auto* pc = LocalPlayerController();
    if (!pc || !pc->IsA(ABioPlayerController::StaticClass())) return;
    auto* const bpc = static_cast<ABioPlayerController*>(pc);
    USFXGameModeManager* const modes = bpc->GameModeManager;
    auto const mode = [&](unsigned i) { return modes && i < modes->GameModes.Count() ? modes->GameModes.GetData()[i] : nullptr; };
    USFXGameModeBase* const vehicle = mode(1);
    USFXGameModeBase* const current = modes ? mode(modes->CurrentMode) : nullptr;
    UBioSFPanel* const panel = flash::FindPanel("Reticule");
    flash::Movie const movie = flash::Movie::Of(panel);
    UBioSFHandler* const h = panel ? panel->m_DefaultHandler : nullptr;
    auto* const reticle = h && h->IsA(UBioSFHandler_Reticule::StaticClass()) ? static_cast<UBioSFHandler_Reticule*>(h) : nullptr;
    unsigned const shape = reticle ? reticle->m_Reticule.m_eMode : 0;
    bool const visible = movie && movie.Bool("_root._visible");
    bool const drawn = visible && (shape == 6 || shape == 7);
    counters::Add("mako: the gunner's reticle at its start:", drawn ? "drawn" : "missing");
    if (g_reticleLines++ >= 30) return;
    Log("mako: gunner: our reticle a second after the seat: %s (movie %s, shape %s; vehicle controls %s, current controls %s, their reticle %s; "
        "sprinting %s, sprint key wanted %s; the reticle's car %s, its input %s)",
        drawn ? "drawn" : "MISSING", !movie ? "not found" : visible ? "visible" : "hidden",
        !reticle ? "unknown" : shape == 0 ? "off" : shape == 6 ? "the car's" : shape == 7 ? "the car's zoom" : "on foot",
        !vehicle ? "not found" : vehicle->bIsActive ? "active" : "not active", current ? current->Class->Name.GetName() : "none",
        !current ? "unknown" : current->bShowReticles && current->bShowHUD ? "on" : "off", bpc->bStorming ? "yes" : "no", bpc->bWantsToStorm ? "yes" : "no",
        reticle && reticle->m_oPlayerBehavior ? "set" : "empty", reticle && reticle->m_oPlayerInput ? "set" : "empty");
}

void FrameStart() {
    if (g_partnerDrives.Get() && !net::ClientInSession() && !net::HostPartnerInOurWorld()) {
        Log("mako: player 2 left our world while it drove %s: the host drives", PathOf(g_partnerDrives.Get()).c_str());
        g_partnerDrives = nullptr, g_driverSlot = 0;
    }
    HostSeatsLeft();
    RecordSeats();
    if (!net::ClientInSession()) g_enterAsked = g_exitAsked = false;
    if (!net::HostPartnerInOurWorld()) DropHandlerEntry("player 2 left our world");
    if (!g_handlerEntry.ops.empty()) {
        uint32_t world = 0, pass = 0;
        bool inPass = false;
        if (!rec::Position(&world, &pass, &inPass)) DropHandlerEntry("no records are made here any more");
        else if (world != g_handlerEntry.world || (pass > g_handlerEntry.pass && !inPass))
            DropHandlerEntry("the Kismet update after its fire ended without its EnterVehicle", mecoop::proto::UseRefusal::NotUsable);
    }
    RunPartnerUse();
    SendRepairSounds();
    Role const role = OurRole();
    APawn* const car = OurCar();
    if (role != g_gun.role0) {
        if ((g_gun.role0 == Role::Driver || g_gun.role0 == Role::Rider) && g_gun.wroteButtons)
            if (auto* pc = LocalPlayerController(); pc && pc->IsA(ABioPlayerController::StaticClass()))
                static_cast<ABioPlayerController*>(pc)->bFire = static_cast<ABioPlayerController*>(pc)->bFireCannon = 0;
        g_gun.haveView = g_gun.remoteFire = g_gun.remoteCannon = g_gun.wroteButtons = g_gun.tookFire = g_gun.tookCannon = false;
        g_gun.remoteShot = g_gun.shotSent = {};
        g_gun.aimSentMs = 0;
        g_gun.viewNew = g_gun.buttonsSent = false;
        g_watch.have = g_watch.fresh = g_watch.coasting = g_watch.fuelsNew = false, g_watch.nextSendMs = g_watch.freshMs = 0;
        g_glide.on = false;
        g_flipSent.have = false, g_testFlip = false;
        char const* const names[] = {"none", "the driver", "the gunner", "the rider"};
        counters::Add("mako: gunner: our role:", names[static_cast<int>(role)]);
        if (g_gun.lines++ < 60)
            Log("mako: gunner: our role %s -> %s (our car %s)", names[static_cast<int>(g_gun.role0)], names[static_cast<int>(role)], PathOf(car).c_str());
        g_gun.role0 = role;
        g_reticleDueMs = role == Role::Gunner ? QpcMs() + kReticleLineMs : 0;
    }
    HideIdleCrosshair(role);
    NoteGunnersReticle();
    GunsPrompt(role);
    if (role == Role::Driver && car) SendDrive(car);
    if ((role != Role::Gunner && role != Role::Rider) || !car) return;
    WatcherCoast();
    WatcherGlide(car);
    WatcherApply(car);
    if (role == Role::Rider) return;
    GunsKey(car);
    uint32_t const id = net::CarId(car);
    if (!id) return counters::Add("mako: gunner: our car has no host's id yet: nothing sent");
    mecoop::proto::ShotAim shot;
    net::ShotAimOf(car, &shot);
    bool const shotNew = !SameShot(shot, g_gun.shotSent);
    double const now = QpcMs();
    bool const resend = now - g_gun.aimSentMs >= 250;
    if ((g_gun.viewNew || shotNew || resend) && net::SendCarAim({id, g_gun.view.Pitch, g_gun.view.Yaw, shot})) {
        g_gun.viewNew = false;
        g_gun.shotSent = shot;
        g_gun.aimSentMs = now;
        counters::Add("mako: gunner: our view sent");
    }
    if (!car->Controller || !car->Controller->IsA(ABioPlayerController::StaticClass())) return;
    auto* pc = static_cast<ABioPlayerController*>(car->Controller);
    bool const fire = pc->bFire != 0, cannon = pc->bFireCannon != 0;
    if (g_gun.buttonsSent && fire == g_gun.fireSent && cannon == g_gun.cannonSent) return;
    mecoop::proto::CarFire m;
    m.car = id, m.fire = fire, m.cannon = cannon;
    if (!net::SendCarFire(m)) return;
    if (fire != g_gun.fireSent || !g_gun.buttonsSent) shots::FireEdge(net::ShotWeaponOfPawn(car), 0, 0, fire);
    g_gun.buttonsSent = true, g_gun.fireSent = fire, g_gun.cannonSent = cannon;
    counters::Add("mako: gunner: our buttons sent:", fire || cannon ? "firing" : "released");
    if (g_gun.lines++ < 60) Log("mako: gunner: our buttons sent: machine gun %u, cannon %u", fire ? 1u : 0u, cannon ? 1u : 0u);
}

void OnHostSeats(uint8_t value, uint32_t carId, uint32_t gap) {
    APawn* const car = OurCar();
    int const driver = value & 3, gunner = (value >> 2) & 3, from = (value >> 5) & 3;
    bool const handover = (value & mecoop::record::kCarSeatsHandover) != 0;
    if (!car || net::CarId(car) != carId) {
        Log("mako: WARNING the host's car seats (driver slot %d, gunner slot %d) at gap %u for the car id %u: we aren't in it (our car %s)", driver, gunner, gap,
            carId, PathOf(car).c_str());
        return net::Diverged("the host's car seats for a car we aren't in");
    }
    g_partnerDrives = driver ? car : nullptr, g_driverSlot = driver, g_gunnerSlot = gunner;
    g_gunsAsked = false;
    counters::Add("mako: seats: the host's change taken:", handover ? "a handover" : "a leave");
    if (g_lines++ < 200) Log("mako: seats: the host's at gap %u: driver slot %d, gunner slot %d%s", gap, driver, gunner, handover ? " (a handover)" : "");
    if (handover && gunner == net::OwnSlot())
        notice::Info(text::W(text::GameId::HandedYouTheGuns, {SeatName(from)}), text::W(text::GameId::OnTheGuns), notice::kShortMs, {}, "mako", true);
}

std::wstring DriverName() {
    return SeatName(DriverSlot());
}

void OnPartnerDrive(mecoop::proto::CarDrive const& m) {
    ++g_watch.received;
    if (g_watch.have && static_cast<int32_t>(m.hostTimeMs - g_watch.newest.hostTimeMs) <= 0) return void(++g_watch.older);
    if (OurRole() != Role::Gunner && OurRole() != Role::Rider) return counters::Add("mako: watcher: a driver's body while we don't watch dropped");
    if (!g_watch.have && g_gun.buttonsSent) {
        g_gun.buttonsSent = false;
        if (g_gun.lines++ < 60) Log("mako: gunner: the driver's first body: our buttons go again (machine gun %u, cannon %u sent before)",
                                    g_gun.fireSent ? 1u : 0u, g_gun.cannonSent ? 1u : 0u);
    }
    g_watch.newest = m, g_watch.have = g_watch.fresh = g_watch.fuelsNew = true;
}

void Command(std::string const& arg) {
    char const* const names[] = {"none", "the driver", "the gunner", "the rider"};
    if (arg == "role") {
        APawn* const car = OurCar();
        return void(Log("mako: role: %s (our car %s; player 2 drives it: %s; driver slot %d, gunner slot %d, rider slot %d)", names[static_cast<int>(OurRole())],
                        PathOf(car).c_str(), car && g_partnerDrives.Get() == car ? "yes" : "no", DriverSlot(), GunnerSlot(), RiderSlot()));
    }
    if (arg == "guns") return void(PressGunsKey("the command"));
    if (arg == "test role flip") {
        APawn* const car = OurCar();
        if (!net::ClientInSession() || !car) return void(Log("mako: test: role flip refused (%s)", car ? "not player 2 in a session" : "not in a car"));
        g_partnerDrives = g_partnerDrives.Get() == car ? nullptr : car;
        g_driverSlot = g_partnerDrives.Get() ? net::OwnSlot() : 0;
        return void(Log("mako: test: our role flipped on our own: %s now", names[static_cast<int>(OurRole())]));
    }
    if (arg == "test flip" || arg.rfind("test flip ", 0) == 0) {
        if (!net::ClientInSession() || OurRole() != Role::Gunner) return void(Log("mako: test: flip refused (not player 2 watching the host drive)"));
        double const deg = arg.size() > 10 ? std::atof(arg.c_str() + 10) : 180.0;
        if (!(deg > 0 && deg <= 180)) return void(Log("mako: test: flip refused: degrees past 0 to 180 ('%s')", arg.c_str() + 10));
        g_testFlip = true, g_testFlipDeg = deg;
        return void(Log("mako: test: the next host body applied is turned %.0f degrees", deg));
    }
    if (arg.rfind("test nocoast", 0) == 0) {
        std::string const word = arg.substr(std::string("test nocoast").size());
        if (word != " on" && word != " off") return void(Log("mako: test: usage: mako test nocoast on|off (refused: '%s')", word.c_str()));
        g_testNoCoast = word == " on";
        return void(Log("mako: test: the host's coast on player 2's missing bodies %s", g_testNoCoast ? "off (a red run)" : "on"));
    }
    unsigned const n = std::max(1u, g_watch.applied);
    unsigned const measured = std::max(1u, g_watch.applied - g_watch.noBody);
    double const waiting = g_watch.freshMs ? QpcMs() - g_watch.freshMs : 0;
    Log("mako: watch: %u host bodies received (%u older dropped, %u for another car), %u applied, %u not at rigid body; correction mean %.1f max %.1f, "
        "height mean %.1f max %.1f, turn mean %.2f° max %.2f°, %u over 100, %u over 500; age beyond the least-delayed packet mean %.1f max %.1f ms "
        "(%u over 100), one way %.1f ms; %u drive inputs and %u car ticks the host's; coasted %u times, %u frames; the longest wait for a newer body %.0f ms, now %.0f ms; sent %u",
        g_watch.received, g_watch.older, g_watch.otherCar, g_watch.applied, g_watch.notRigid, g_watch.sumErr / measured, g_watch.maxErr,
        g_watch.sumZ / measured, g_watch.maxZ, g_watch.sumTurn / measured, g_watch.maxTurn, g_watch.over100, g_watch.over500, g_watch.sumAge / n,
        g_watch.maxAge, g_watch.late100, g_watch.sumOneWay / n, g_watch.drives, g_watch.buttons, g_watch.coastTimes, g_watch.coastFrames, g_watch.maxWaitMs, waiting, g_watch.sent);
    Log("mako: watch: glides %u (the largest correction %.0f), %u frames gliding, the largest frame's share %.0f; %u shift calls, %u off the "
        "asked move (the largest miss %.2f); %u host bodies re-anchored, the largest difference from the schedule %.0f; %u restarted",
        g_glide.started, g_glide.largest, g_glide.frames, g_glide.maxShift, g_glide.calls, g_glide.off, g_glide.maxMiss, g_glide.anchors,
        g_glide.maxResidual, g_glide.restarts);
    if (arg.find("reset") != std::string::npos) {
        ResetWatchMeasure();
        g_glide.started = g_glide.frames = g_glide.calls = g_glide.off = g_glide.anchors = g_glide.restarts = g_glide.lines = 0;
        g_glide.largest = g_glide.maxShift = g_glide.maxMiss = g_glide.maxResidual = 0;
        Log("mako: watch: the measure reset");
    }
}

}
