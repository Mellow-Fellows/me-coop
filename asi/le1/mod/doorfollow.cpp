// Copyright © 2026 Konstantin Köppe and Dominik König (Mellow Fellows) and contributors (see CONTRIBUTORS)
// SPDX-License-Identifier: LicenseRef-MellowFellows-Noncommercial-1.0
// See LICENSE.md.
#include "doorfollow.hpp"

#include <windows.h>

#include <cmath>
#include <map>

#include "LESDK/Headers.hpp"
#include "common/engine.hpp"
#include "core/base/loader_guard.hpp"
#include "core/base/log.hpp"
#include "core/base/objref.hpp"
#include "core/base/counters.hpp"
#include "core/lockstep/kismet.hpp"
#include "net.hpp"

using namespace mecoop;

namespace doorfollow {

namespace {

constexpr uintptr_t kDoorVtableRva = 0x12e2ad0, kCheckRva = 0xc231f0;
constexpr size_t kCheckSlot = 0x888 / 8;
constexpr uintptr_t kRadiusRva = 0xbf74b0, kGWorldRva = 0x1783b48, kMemStackRva = 0x16c8a00;
constexpr size_t kHashOffset = 0x188, kRadiusQuerySlot = 0x30 / 8, kMatrixSlot = 0x420 / 8;
constexpr uint8_t kUseProximity = 5;
constexpr uint8_t kUseProximityExit = 7;

using CheckFn = uint32_t (*)(ABioDoor* door);
using RadiusFn = float (*)(UBioArtPlaceableBehavior* behaviour);
struct QueryHit {
    QueryHit* next;
    AActor* actor;
};
using RadiusQueryFn = QueryHit* (*)(void* hash, void* memStack, FVector const* location, float radius, uint32_t flags);
using MatrixFn = float* (*)(ABioDoor* door, float* out);

uintptr_t g_base = 0;
void** g_slot = nullptr;
CheckFn g_check = nullptr;
bool g_testOff = false;
uintptr_t g_levels = 0;

struct Door {
    ObjRef<ABioDoor> self;
    ULevel* level = nullptr;
    int side = 0;
    bool marked = false;
    int markSide = 0;
    uint8_t useCase = 0;
    bool playerOnly = false;
    bool counting = false;
    bool open = false;
};
std::map<ABioDoor*, Door> g_doors;
unsigned g_lines = 0;

constexpr unsigned kLineBudget = 400;
bool LineDue() { return g_lines++ < kLineBudget; }

UBioArtPlaceableType* TypeOf(UBioArtPlaceableBehavior* b) {
    UBioActorType* t = b->m_oActorType;
    return t && !b->m_bUseCaseOverride && t->IsA(UBioArtPlaceableType::StaticClass()) ? static_cast<UBioArtPlaceableType*>(t) : nullptr;
}
uint8_t UseCaseOf(UBioArtPlaceableBehavior* b) {
    UBioArtPlaceableType* t = TypeOf(b);
    return t ? t->m_eUseCase : b->m_eUseCase;
}
bool PlayerOnlyOf(UBioArtPlaceableBehavior* b) {
    UBioArtPlaceableType* t = TypeOf(b);
    return t ? t->bPlayerOnly : b->m_bPlayerOnly;
}
SFXName OpenStateOf(UBioArtPlaceableBehavior* b) {
    UBioArtPlaceableType* t = TypeOf(b);
    return t ? t->OnUseSucceed : b->m_State0;
}
bool OpenNow(ABioDoor* door, UBioArtPlaceableBehavior* b) {
    UBioFSMComponent* fsm = door->FSM;
    return fsm && fsm->CurrentState && fsm->CurrentState->StateName == OpenStateOf(b);
}
bool StandsOpen(ABioDoor* door, UBioArtPlaceableBehavior* b) {
    UBioFSMComponent* fsm = door->FSM;
    if (!fsm) return false;
    SFXName const open = OpenStateOf(b);
    if (fsm->PendingStateChange && fsm->PendingState) return fsm->PendingState->StateName == open;
    return fsm->CurrentState && fsm->CurrentState->StateName == open;
}

bool InRange(ABioDoor* door, UBioArtPlaceableBehavior* b, APawn* pawn) {
    if (pawn->bDeleteMe) return false;
    char* world = *reinterpret_cast<char**>(g_base + kGWorldRva);
    void* hash = world ? *reinterpret_cast<void**>(world + kHashOffset) : nullptr;
    if (!hash) return false;
    auto query = reinterpret_cast<RadiusQueryFn>((*reinterpret_cast<void***>(hash))[kRadiusQuerySlot]);
    float const radius = reinterpret_cast<RadiusFn>(g_base + kRadiusRva)(b);
    for (QueryHit* h = query(hash, reinterpret_cast<void*>(g_base + kMemStackRva), &door->Location, radius, 0); h; h = h->next)
        if (h->actor == pawn) return true;
    return false;
}

void Drop(ABioDoor* door, Door& d, char const* why) {
    if (!d.marked) return;
    d.marked = false;
    counters::Add("doors: mark dropped", why);
    if (LineDue()) Log("doors: %s: its mark for player 2 dropped: %s", kismet::PathOf(door).c_str(), why);
}

uint32_t CheckHook(ABioDoor* door) {
    loaderguard::Frame frame;
    UBioArtPlaceableBehavior* b = door ? door->m_oBehavior : nullptr;
    if (!b || !net::HostWithPartner()) return g_check(door);
    auto it = g_doors.find(door);
    if (it != g_doors.end() && !it->second.self.Is(door)) it = g_doors.erase(it), it = g_doors.end();
    uint8_t const useCase = UseCaseOf(b);
    bool const playerOnly = PlayerOnlyOf(b);
    if (it != g_doors.end() && it->second.marked && (useCase != it->second.useCase || playerOnly != it->second.playerOnly))
        Drop(door, it->second, "its use case or player-only flag changed");
    bool const exitDoor = useCase == kUseProximityExit;
    if ((!(useCase == kUseProximity && playerOnly) && !exitDoor) || b->m_bMonitorDoor) {
        if (it != g_doors.end() && !it->second.marked) g_doors.erase(it);
        return g_check(door);
    }

    bool const marked = it != g_doors.end() && it->second.marked;
    bool const open = OpenNow(door, b);
    auto behind = [&](APawn* c) {
        float unused = 0;
        return PlaneSide(door, c->Location, &unused) == -it->second.markSide;
    };
    APawn* copy = nullptr;
    bool anyPlayed = false;
    for (int slot = 1; slot <= net::kPlayerSlots && !copy; ++slot) {
        APawn* const c = net::PartnerDrivenPawn(slot);
        if (!c) continue;
        anyPlayed = true;
        bool const wanted = exitDoor ? (open ? playerOnly : marked && behind(c)) : (open || marked);
        if (wanted && InRange(door, b, c)) copy = c;
    }
    bool const count = copy && !g_testOff;
    bool const asAutomatic = count && exitDoor && !open;
    UBioArtPlaceableType* type = TypeOf(b);
    uint32_t const flagWas = type ? type->bPlayerOnly : b->m_bPlayerOnly;
    uint8_t& useCaseField = type ? type->m_eUseCase : b->m_eUseCase;
    if (count) {
        if (type) type->bPlayerOnly = 0;
        else b->m_bPlayerOnly = 0;
    }
    if (asAutomatic) useCaseField = kUseProximity;
    APawn* const before = door->m_oPlayerWithinDoorProximity;
    uint32_t const result = g_check(door);
    if (asAutomatic && useCaseField == kUseProximity) useCaseField = useCase;
    if (count) {
        if (type) type->bPlayerOnly = flagWas;
        else b->m_bPlayerOnly = flagWas;
    }
    APawn* const shepard = door->m_oPlayerWithinDoorProximity;

    if (it == g_doors.end() && (shepard || count)) {
        it = g_doors.try_emplace(door).first;
        it->second.self = door, it->second.level = static_cast<ULevel*>(door->Outer);
    }
    if (it == g_doors.end()) return result;
    Door& d = it->second;
    if (count != d.counting || (count && open != d.open)) {
        if (count) counters::Add(open ? "doors: held open for player 2" : "doors: opened for player 2", kismet::PathOf(door));
        if (count && LineDue()) {
            APawn* host = shepard ? shepard : before;
            Log("doors: %s: its check counts player 2 (the door %s%s)", kismet::PathOf(door).c_str(), open ? "open" : "shut, Shepard through it",
                host ? ", Shepard recorded" : "");
        } else if (!count && d.counting && LineDue())
            Log("doors: %s: its check no longer counts player 2 (%s)", kismet::PathOf(door).c_str(),
                !anyPlayed ? "no player plays its companion" : g_testOff ? "the test's off" : "out of its range, or the door shut and not marked");
        d.counting = count, d.open = open;
    }
    if (shepard) {
        float distance = 0;
        int const side = PlaneSide(door, shepard->Location, &distance);
        if (!before && LineDue())
            Log("doors: %s: Shepard recorded by its check at side %d (%.0f units from its plane, the door %s)", kismet::PathOf(door).c_str(), side,
                distance, StandsOpen(door, b) ? "open" : "shut");
        if (side != 0 && d.side != 0 && side != d.side && StandsOpen(door, b) && (!d.marked || (exitDoor && side != d.markSide))) {
            d.marked = true, d.markSide = side, d.useCase = useCase, d.playerOnly = playerOnly;
            counters::Add("doors: marked", kismet::PathOf(door), "side %d to %d", d.side, side);
            if (LineDue())
                Log("doors: %s: Shepard went through it (side %d to %d): it opens for player 2 behind him (use case %u, player-only by %s)",
                    kismet::PathOf(door).c_str(), d.side, side, useCase, type ? "its type" : "its behaviour");
        }
        if (side != 0) d.side = side;
    } else {
        if (before && LineDue()) Log("doors: %s: Shepard no longer recorded by its check (side %d)", kismet::PathOf(door).c_str(), d.side);
        d.side = 0;
    }
    if (!d.marked && !d.side && !d.counting) g_doors.erase(it);
    return result;
}

bool WriteSlot(void** slot, void* fn) {
    DWORD old;
    if (!VirtualProtect(slot, sizeof(void*), PAGE_READWRITE, &old)) return false;
    *slot = fn;
    VirtualProtect(slot, sizeof(void*), old, &old);
    return true;
}

}

void NewWorld() {
    for (auto const& [door, d] : g_doors)
        if (d.marked) counters::Add("doors: mark dropped", "a new world");
    g_doors.clear();
    g_levels = 0;
}

void FrameStart() {
    if (g_doors.empty()) return;
    uintptr_t const levels = kismet::LevelsSignature();
    if (levels == g_levels) return;
    g_levels = levels;
    APlayerController* pc = LocalPlayerController();
    AWorldInfo* info = pc ? pc->WorldInfo : nullptr;
    auto loaded = [info](ULevel* level) {
        if (!info) return false;
        if (level == info->Outer) return true;
        for (unsigned i = 0; i < info->StreamingLevels.Count(); ++i)
            if (ULevelStreaming* s = info->StreamingLevels.GetData()[i]; s && s->LoadedLevel == level) return true;
        return false;
    };
    for (auto it = g_doors.begin(); it != g_doors.end();) {
        if (loaded(it->second.level) && it->second.self.Get()) {
            ++it;
            continue;
        }
        if (it->second.marked) {
            counters::Add("doors: mark dropped", "its level went");
            if (LineDue()) Log("doors: a door's mark for player 2 dropped: its level went");
        }
        it = g_doors.erase(it);
    }
}

void ScriptedChange(AActor* placeable) {
    auto it = g_doors.find(static_cast<ABioDoor*>(placeable));
    if (it == g_doors.end() || !it->second.self.Is(placeable)) return;
    Drop(it->first, it->second, "a scripted state change (Kismet in a pass)");
}

void Command(std::string const& arg) {
    if (arg == "test off" || arg == "test on") {
        g_testOff = arg == "test off";
        return Log("doors: test: player 2 %s", g_testOff ? "never counted by a door's check (the red half)" : "counted as usual");
    }
    if (!arg.empty() && arg != "status") return Log("usage: doors [status] | test off|on");
    Log("doors: status: %zu doors followed, the test %s, player 2 %s", g_doors.size(), g_testOff ? "off" : "on",
        net::PartnerDrivenPawn(1) || net::PartnerDrivenPawn(2) ? "plays its companion" : "doesn't play its companion");
    for (auto const& [door, d] : g_doors)
        if (ABioDoor* live = d.self.Get())
            Log("doors: status: %s: %s, Shepard %s, player 2 %s", kismet::PathOf(live).c_str(), d.marked ? "marked" : "not marked",
                d.side ? (d.side > 0 ? "recorded at side 1" : "recorded at side -1") : "not recorded", d.counting ? "counted" : "not counted");
}

bool Install() {
    g_base = reinterpret_cast<uintptr_t>(GetModuleHandleW(nullptr));
    auto** vtable = reinterpret_cast<void**>(g_base + kDoorVtableRva);
    if (reinterpret_cast<uintptr_t>(vtable[kCheckSlot]) != g_base + kCheckRva)
        return Log("doors: WARNING BioDoor +0x888 isn't the supported build's proximity check: doors not followed"), false;
    g_check = reinterpret_cast<CheckFn>(vtable[kCheckSlot]);
    if (!WriteSlot(&vtable[kCheckSlot], reinterpret_cast<void*>(&CheckHook)))
        return Log("doors: WARNING BioDoor +0x888 not writable: doors not followed"), false;
    g_slot = &vtable[kCheckSlot];
    Log("doors: the proximity check hooked");
    return true;
}

void Uninstall() {
    if (g_slot) WriteSlot(g_slot, reinterpret_cast<void*>(g_check));
    g_slot = nullptr;
    g_doors.clear();
}

int PlaneSide(ABioDoor* door, FVector const& p, float* distance) {
    alignas(16) float m[16] = {};
    auto matrix = reinterpret_cast<MatrixFn>((*reinterpret_cast<void***>(door))[kMatrixSlot]);
    float const* n = matrix(door, m);
    float const len = std::sqrt(n[0] * n[0] + n[1] * n[1] + n[2] * n[2]);
    float const d = len > 0 ? (n[0] * (p.X - door->Location.X) + n[1] * (p.Y - door->Location.Y) + n[2] * (p.Z - door->Location.Z)) / len : 0;
    *distance = d;
    return d > 0 ? 1 : d < 0 ? -1 : 0;
}

}
