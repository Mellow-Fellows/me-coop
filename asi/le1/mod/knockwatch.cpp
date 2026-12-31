// Copyright © 2026 Konstantin Köppe and Dominik König (Mellow Fellows) and contributors (see CONTRIBUTORS)
// SPDX-License-Identifier: LicenseRef-MellowFellows-Noncommercial-1.0
// See LICENSE.md.
#include "knockwatch.hpp"

#include <windows.h>

#include <cmath>
#include <cstdarg>
#include <cstdint>
#include <cstdio>
#include <map>
#include <memory>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

#include "LESDK/Headers.hpp"
#include "common/engine.hpp"
#include "core/base/loader_guard.hpp"
#include "core/base/log.hpp"
#include "core/base/objref.hpp"
#include "core/lockstep/kismet.hpp"
#include "core/lockstep/lockstep.hpp"
#include "core/lockstep/recorder.hpp"
#include "knockrecord.hpp"
#include "net.hpp"
#include "recorder_items.hpp"

using namespace mecoop;

namespace knockwatch {

namespace {

constexpr uintptr_t kTable = 0x12ebca8;
constexpr uintptr_t kDoorSlot = 0x8c8, kDoor = 0xa9bbf0;
constexpr uintptr_t kPhysicsSlot = 0x4d0, kPhysics = 0xaa5730;
constexpr uintptr_t kMaySlot = 0xbc8;

constexpr uintptr_t kBetween[] = {
    0x4b9560,
    0x362690,
    0x362840,
    0x632d00,
    0xaa0a90,
    0x2baa90,
};

constexpr uintptr_t kScript = 0x12ae40;

constexpr uint8_t kRecoverStarted = 1;

std::string Fmt(char const* fmt, ...) {
    char text[512];
    va_list args;
    va_start(args, fmt);
    vsnprintf(text, sizeof(text), fmt, args);
    va_end(args);
    return text;
}

using DoorFn = uint32_t(ABioPawn* pawn);
using PhysicsFn = void(ABioPawn* pawn, uint8_t physics, AActor* floor, FVector* normal);

struct Cap {
    unsigned const most;
    unsigned lines = 0;
    bool Take() { return lines < most && ++lines; }
};

struct Counts {
    unsigned doors = 0, dead = 0, unsynced = 0, inPass = 0, yes = 0, cannot = 0, busy = 0, busyInPass = 0, retries = 0, base = 0;
    unsigned script = 0, scriptThrough = 0, scriptNative = 0, doorOutsideScript = 0;
    unsigned pastDoor = 0, pastSlot = 0;
    unsigned left = 0, leftInState1 = 0, stranded = 0;
    uint64_t frames = 0, pawns = 0, ticks = 0;
    unsigned zeroHits = 0, zeroOver = 0, zeroInPass = 0, zeroDoors = 0;
};

struct Note {
    ObjRef<ABioPawn> pawn;
    uint8_t from, to;
    std::string who, caller, calls, where;
};

struct Seen {
    ObjRef<APawn> pawn;
    bool ragdoll = false;
    uint32_t round = 0;
};

struct Session {
    Counts n;
    Cap door{100}, deadDoor{15}, script{20}, pastDoor{20}, pastSlot{20}, stranded{40}, zero{40};
    std::map<std::string, unsigned> leavers;
    std::map<std::string, unsigned> strandedBy;
};

Session g_s;
bool g_on = false;
std::vector<Note> g_notes;
std::unordered_map<APawn*, Seen> g_seen;
uint32_t g_round = 0;

struct DoorCall {
    ABioPawn* pawn;
    bool cleared = false;
};
std::vector<DoorCall> g_doors;
struct ScriptCall {
    FFrame* stack;
    ABioPawn* pawn;
    uint8_t physics;
    bool through;
};
std::vector<ScriptCall> g_scripts;
struct ZeroHit {
    FFrame* stack;
    AActor* pawn;
};
std::vector<ZeroHit> g_zeros;

UFunction* g_initRagdoll = nullptr;
bool g_installed = false;
DWORD g_thread = 0;
char const* g_siteName = nullptr;
int g_siteLine = 0;

struct Range {
    uintptr_t base = 0, end = 0;
    bool Has(uintptr_t a) const { return a >= base && a < end; }
};
Range RangeOf(HMODULE module) {
    if (!module) return {};
    auto const base = reinterpret_cast<uintptr_t>(module);
    auto const* dos = reinterpret_cast<IMAGE_DOS_HEADER const*>(base);
    auto const* nt = reinterpret_cast<IMAGE_NT_HEADERS const*>(base + dos->e_lfanew);
    return {base, base + nt->OptionalHeader.SizeOfImage};
}
Range g_exe, g_mod;
uintptr_t g_processEvent = 0;

bool Ragdoll(uint8_t physics) { return physics == 10 || physics == 11; }
bool Dead(APawn* pawn) { return net::PawnIsDead(pawn); }

uintptr_t FunctionOf(uintptr_t address) {
    DWORD64 image = 0;
    PRUNTIME_FUNCTION f = RtlLookupFunctionEntry(address, &image, nullptr);
    if (!f || image != g_exe.base) return 0;
    for (int hops = 0; hops < 16; ++hops) {
        auto const* info = reinterpret_cast<uint8_t const*>(image + f->UnwindData);
        if (!((info[0] >> 3) & UNW_FLAG_CHAININFO)) break;
        f = reinterpret_cast<PRUNTIME_FUNCTION>(const_cast<uint8_t*>(info) + 4 + 2 * ((info[2] + 1u) & ~1u));
    }
    return f->BeginAddress;
}

std::string Caller() {
    void* frames[32];
    USHORT const n = RtlCaptureStackBackTrace(1, 32, frames, nullptr);
    std::string const ours = !g_siteName ? "our own code, unnamed" : Fmt("our %s (line %d)", g_siteName, g_siteLine);
    bool game = false;
    for (USHORT i = 0; i < n; ++i) {
        auto const a = reinterpret_cast<uintptr_t>(frames[i]);
        if (g_mod.Has(a)) {
            if (game) return ours;
            continue;
        }
        if (!g_exe.Has(a)) continue;
        game = true;
        uintptr_t const function = FunctionOf(a);
        bool between = function == g_processEvent;
        for (uintptr_t const b : kBetween) between |= function == b;
        if (between) continue;
        if (function == kScript) return "the script";
        return Fmt("0x%llx in 0x%llx%s%s", static_cast<unsigned long long>(a - g_exe.base), static_cast<unsigned long long>(function),
                   g_siteName ? " under " : "", g_siteName ? ours.c_str() : "");
    }
    return "unknown";
}

bool InPassNow() { return net::IsHost() ? rec::Recording() : lockstep::InPass(); }

}

std::string Calls() {
    std::string text = rec::ScriptCalls(6);
    return text.empty() ? "no script" : text;
}
std::string Where() {
    uint32_t pass = 0;
    if (net::IsHost()) {
        uint32_t world = 0;
        bool in = false;
        rec::Position(&world, &pass, &in);
        return Fmt("%s pass %u", rec::Recording() ? "in" : "after", pass);
    }
    uint8_t world = 0;
    lockstep::ReplayedPass(&world, &pass);
    return Fmt("%s pass %u", lockstep::InPass() ? "in the replay of" : rec::InReplayedUnit() ? "in a replayed call after" : "after", pass);
}
std::string Who(APawn* pawn) {
    uint32_t const id = net::QuietActorId(pawn);
    return id ? Fmt("%s (id %u)", kismet::PathOf(pawn).c_str(), id) : kismet::PathOf(pawn) + " (not synced)";
}
bool May(ABioPawn* pawn) { return reinterpret_cast<DoorFn*>((*reinterpret_cast<uintptr_t* const*>(pawn))[kMaySlot / 8])(pawn) != 0; }
bool Watching() { return g_on; }

bool ClearInDoor(APawn* shepard, bool isPlayer) {
    if (!g_on) return false;
    for (size_t i = g_doors.size(); i-- > 0;) {
        if (g_doors[i].pawn != shepard) continue;
        if (!net::IsHost()) return true;
        if (!rec::PlaceForCall().ok) return false;
        g_doors[i].cleared |= isPlayer;
        return true;
    }
    return false;
}

namespace {

uint32_t Door(ABioPawn* pawn) {
    auto* const own = reinterpret_cast<DoorFn*>(g_exe.base + kDoor);
    if (GetCurrentThreadId() != g_thread || !pawn) return own(pawn);
    loaderguard::Frame guard;
    if (!g_on) return own(pawn);
    Counts& n = g_s.n;
    bool const dead = Dead(pawn), retry = pawn->m_bRetryInitRagdoll, inPass = InPassNow();
    uint8_t const physics = pawn->Physics, state = pawn->m_eRagdollRecoverState;
    bool const may = May(pawn);
    bool script = false;
    for (ScriptCall& c : g_scripts)
        if (c.pawn == pawn) c.through = script = true;
    bool zero = false;
    for (ZeroHit const& z : g_zeros) zero |= z.pawn == pawn;

    bool const client = !net::IsHost();
    if (client && !knockrecord::MayFall(pawn, script)) {
        pawn->m_bRetryInitRagdoll = false;
        return 0;
    }
    g_doors.push_back({pawn});
    uint32_t answer = 0;
    if (client && !dead && knockrecord::TestBusy()) pawn->m_bRetryInitRagdoll = true;
    else answer = own(pawn);
    bool cleared = false;
    if (!g_doors.empty()) cleared = g_doors.back().cleared, g_doors.pop_back();

    bool const busy = !answer && may && pawn->m_bRetryInitRagdoll;
    ++n.doors, n.dead += dead, n.inPass += inPass, n.retries += retry, n.doorOutsideScript += !script, n.zeroDoors += zero;
    if (answer) ++n.yes;
    else if (!may) ++n.cannot;
    else if (busy) ++n.busy, n.busyInPass += inPass;
    else ++n.base;
    uint32_t const id = net::QuietActorId(pawn);
    if (!id) ++n.unsynced;
    if (client) {
        knockrecord::Answered(pawn, answer != 0, busy);
    } else {
        if (answer) knockrecord::Down(pawn, &cleared);
        if (cleared) knockrecord::ClearLeft(pawn);
    }
    if (retry && !answer) return answer;
    if (!(dead ? g_s.deadDoor : g_s.door).Take()) return answer;
    Log("knockwatch: a knockdown of %s, %s: %s%s%s; physics %u -> %u, recover state %u -> %u; %s, asked by %s; script: %s", Who(pawn).c_str(),
        dead ? "dead" : "living", answer ? "yes" : !may ? "no (it can't be a ragdoll)" : busy ? "no (busy: the game asks again)" : "no (the engine's own part refused)",
        retry ? ", a retry" : "", zero ? ", by a hit of 0 damage" : "", physics, pawn->Physics, state, pawn->m_eRagdollRecoverState, Where().c_str(),
        Caller().c_str(), Calls().c_str());
    return answer;
}

void Physics(ABioPawn* pawn, uint8_t physics, AActor* floor, FVector* normal) {
    auto* const own = reinterpret_cast<PhysicsFn*>(g_exe.base + kPhysics);
    if (GetCurrentThreadId() != g_thread || !pawn) return own(pawn, physics, floor, normal);
    loaderguard::Frame guard;
    if (!g_on || Ragdoll(pawn->Physics) == Ragdoll(physics)) return own(pawn, physics, floor, normal);
    uint8_t const was = pawn->Physics, state = pawn->m_eRagdollRecoverState;
    own(pawn, physics, floor, normal);
    uint8_t const now = pawn->Physics;
    if (auto const it = g_seen.find(pawn); it != g_seen.end()) it->second.ragdoll = Ragdoll(now);
    if (Ragdoll(was) == Ragdoll(now) || Dead(pawn)) return;
    Counts& n = g_s.n;
    if (Ragdoll(now)) {
        for (DoorCall const& d : g_doors)
            if (d.pawn == pawn) return;
        uint32_t const id = net::QuietActorId(pawn);
        if (!id) return;
        ++n.pastDoor;
        if (!pawn->bTickIsDisabled) knockrecord::PastDoor(id);
        if (g_s.pastDoor.Take())
            Log("knockwatch: %s is a ragdoll with no InitRagdoll: physics %u -> %u, recover state %u, its tick %s; %s, set by %s; script: %s", Who(pawn).c_str(), was,
                now, state, pawn->bTickIsDisabled ? "off" : "on", Where().c_str(), Caller().c_str(), Calls().c_str());
        return;
    }
    ++n.left;
    if (state != kRecoverStarted) return;
    ++n.leftInState1;
    Note note{pawn, was, now, Who(pawn), Caller(), Calls(), Where()};
    ++g_s.leavers[note.caller];
    g_notes.push_back(std::move(note));
}

}

bool Stranded(ABioPawn* pawn) { return pawn->m_eRagdollRecoverState == kRecoverStarted && !Ragdoll(pawn->Physics) && !Dead(pawn); }

namespace {

void Settle() {
    for (Note const& note : g_notes) {
        ABioPawn* const pawn = note.pawn.Get();
        if (!pawn || !Stranded(pawn)) continue;
        ++g_s.n.stranded;
        ++g_s.strandedBy[note.caller];
        if (g_s.stranded.Take())
            Log("knockwatch: %s left its ragdoll and stays in recover state 1: physics %u -> %u, now %u; %s, set by %s; script: %s", note.who.c_str(), note.from,
                note.to, pawn->Physics, note.where.c_str(), note.caller.c_str(), note.calls.c_str());
    }
    g_notes.clear();
}

void Compare() {
    ++g_round;
    net::ForEachSyncedPawn([](uint32_t id, APawn* pawn) {
        if (!pawn->IsA(ABioPawn::StaticClass()) || Dead(pawn)) return;
        Seen& s = g_seen[pawn];
        bool const now = Ragdoll(pawn->Physics), known = s.pawn.Is(pawn);
        if (known && now != s.ragdoll) {
            ++g_s.n.pastSlot;
            if (g_s.pastSlot.Take())
                Log("knockwatch: %s (id %u) %s with no setPhysics call: physics %u, recover state %u; seen %s", kismet::PathOf(pawn).c_str(), id,
                    now ? "became a ragdoll" : "left its ragdoll", pawn->Physics, static_cast<ABioPawn*>(pawn)->m_eRagdollRecoverState, Where().c_str());
        }
        if (!known) s.pawn = pawn;
        s.ragdoll = now, s.round = g_round;
    });
    std::erase_if(g_seen, [](auto const& e) { return e.second.round != g_round; });
}

void Clear() { g_notes.clear(), g_seen.clear(), g_doors.clear(), g_scripts.clear(), g_zeros.clear(); }

void** Slot(uintptr_t slot) { return reinterpret_cast<void**>(g_exe.base + kTable + slot); }
bool Write(uintptr_t slot, void* value) {
    DWORD old = 0;
    if (!VirtualProtect(Slot(slot), sizeof(void*), PAGE_READWRITE, &old)) return false;
    *Slot(slot) = value;
    VirtualProtect(Slot(slot), sizeof(void*), old, &old);
    return true;
}
void GiveBack(uintptr_t slot, void* ours, uintptr_t function) {
    if (*Slot(slot) == reinterpret_cast<void*>(g_exe.base + function)) return;
    if (*Slot(slot) != ours) return Log("knockwatch: WARNING BioPawn's slot 0x%llx isn't ours any more: left as it is", static_cast<unsigned long long>(slot));
    if (!Write(slot, reinterpret_cast<void*>(g_exe.base + function))) Log("knockwatch: WARNING BioPawn's slot 0x%llx can't be given back", static_cast<unsigned long long>(slot));
}

void LogCallers(char const* what, std::map<std::string, unsigned> const& callers) {
    unsigned lines = 0;
    for (auto const& [caller, count] : callers) {
        if (lines++ == 12) return Log("knockwatch: %s: %zu more", what, callers.size() - 12);
        Log("knockwatch: %s: %u by %s", what, count, caller.c_str());
    }
}

}

Site::Site(char const* name, int line) : wasName_(std::exchange(g_siteName, name)), wasLine_(std::exchange(g_siteLine, line)) {}
Site::~Site() { g_siteName = wasName_, g_siteLine = wasLine_; }

bool Install() {
    if (g_installed) return true;
    g_exe = RangeOf(GetModuleHandleW(nullptr));
    HMODULE self = nullptr;
    GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT, reinterpret_cast<LPCWSTR>(&Caller), &self);
    g_mod = RangeOf(self);
    g_processEvent = reinterpret_cast<uintptr_t>(ProcessEventTarget()) - g_exe.base;
    UObject* const pawn = ABioPawn::StaticClass() ? ABioPawn::StaticClass()->ClassDefaultObject : nullptr;
    UObject* const behavior = UBioPawnBehavior::StaticClass() ? UBioPawnBehavior::StaticClass()->ClassDefaultObject : nullptr;
    g_initRagdoll = behavior ? FindFunction(behavior, L"InitRagdoll") : nullptr;
    if (!g_initRagdoll) return Log("knockwatch: WARNING BioPawnBehavior.InitRagdoll not found"), false;
    uintptr_t const table = pawn ? *reinterpret_cast<uintptr_t const*>(pawn) - g_exe.base : 0;
    uintptr_t const door = reinterpret_cast<uintptr_t>(*Slot(kDoorSlot)) - g_exe.base, physics = reinterpret_cast<uintptr_t>(*Slot(kPhysicsSlot)) - g_exe.base;
    if (table != kTable || door != kDoor || physics != kPhysics)
        return Log("knockwatch: WARNING not watching: BioPawn's table is at 0x%llx, its InitRagdoll 0x%llx, its setPhysics 0x%llx, not this build's",
                   static_cast<unsigned long long>(table), static_cast<unsigned long long>(door), static_cast<unsigned long long>(physics)),
               false;
    if (!loaderguard::Available()) return Log("knockwatch: WARNING not watching: the loader has no guard"), false;
    g_thread = GetCurrentThreadId();
    if (!Write(kDoorSlot, reinterpret_cast<void*>(&Door)) || !Write(kPhysicsSlot, reinterpret_cast<void*>(&Physics))) {
        GiveBack(kDoorSlot, reinterpret_cast<void*>(&Door), kDoor), GiveBack(kPhysicsSlot, reinterpret_cast<void*>(&Physics), kPhysics);
        return Log("knockwatch: WARNING not watching: BioPawn's slots can't be written"), false;
    }
    g_installed = true;
    if (!knockrecord::Install()) return Uninstall(), false;
    Log("knockwatch: BioPawn's InitRagdoll and setPhysics wrapped");
    return true;
}

void Uninstall() {
    if (!std::exchange(g_installed, false)) return;
    g_on = false;
    knockrecord::Uninstall();
    GiveBack(kDoorSlot, reinterpret_cast<void*>(&Door), kDoor), GiveBack(kPhysicsSlot, reinterpret_cast<void*>(&Physics), kPhysics);
}

void FrameStart() {
    bool const on = g_installed && (net::ClientInSession() || net::HostWithPartner());
    if (!on) {
        if (std::exchange(g_on, false)) Settle(), Clear();
        return;
    }
    g_on = true;
    knockrecord::FrameStart();
    LARGE_INTEGER from, to;
    QueryPerformanceCounter(&from);
    Settle();
    Compare();
    QueryPerformanceCounter(&to);
    ++g_s.n.frames, g_s.n.pawns += g_seen.size(), g_s.n.ticks += static_cast<uint64_t>(to.QuadPart - from.QuadPart);
}

void OnScriptCall(UObject* self, FFrame* stack) {
    if (stack->Node != g_initRagdoll || !g_on || !self) return;
    AActor* const owner = static_cast<UBioPawnBehavior*>(self)->Owner;
    if (!owner || !owner->IsA(ABioPawn::StaticClass())) return;
    auto* const pawn = static_cast<ABioPawn*>(owner);
    g_scripts.push_back({stack, pawn, pawn->Physics, false});
    knockrecord::ScriptStarts(pawn, stack);
}

void OnScriptReturn(UObject*, FFrame* stack) {
    knockrecord::ScriptReturns(stack);
    if (g_scripts.empty() && g_zeros.empty()) return;
    for (size_t i = g_zeros.size(); i-- > 0;)
        if (g_zeros[i].stack == stack) {
            g_zeros.resize(i);
            break;
        }
    for (size_t i = g_scripts.size(); i-- > 0;) {
        if (g_scripts[i].stack != stack) continue;
        ScriptCall const c = g_scripts[i];
        g_scripts.erase(g_scripts.begin() + static_cast<ptrdiff_t>(i), g_scripts.end());
        FFrame const* const from = stack->PreviousFrame;
        ++g_s.n.script, g_s.n.scriptThrough += c.through, g_s.n.scriptNative += !from;
        if (!c.through && g_s.script.Take())
            Log("knockwatch: BioPawnBehavior.InitRagdoll of %s, called by %s: physics %u -> %u, InitRagdoll not asked; %s", Who(c.pawn).c_str(),
                from && from->Node ? from->Node->Name.GetName() : "native", c.physics, c.pawn->Physics, Where().c_str());
        return;
    }
}

void OnZeroHit(AActor* self, FFrame* stack, AActor_eventTakeDamage_Parms const& hit) {
    if (!g_on || !self || !self->IsA(ABioPawn::StaticClass())) return;
    float const impulse = std::sqrt(hit.Momentum.X * hit.Momentum.X + hit.Momentum.Y * hit.Momentum.Y + hit.Momentum.Z * hit.Momentum.Z);
    auto* const pawn = static_cast<ABioPawn*>(self);
    if (impulse <= 0 || Dead(pawn)) return;
    UBioPawnBehavior* const b = pawn->m_oBehavior;
    auto* const type = b && b->m_oActorType && b->m_oActorType->IsA(UBioPawnType::StaticClass()) ? static_cast<UBioPawnType*>(b->m_oActorType) : nullptr;
    float const threshold = type ? type->m_fPhysicsThreshold : -1, sum = b ? b->m_fPhysicsForceIncurred : -1;
    g_zeros.push_back({stack, pawn});
    ++g_s.n.zeroHits, g_s.n.zeroOver += type && sum + impulse >= threshold, g_s.n.zeroInPass += InPassNow();
    if (g_s.zero.Take())
        Log("knockwatch: a hit of 0 damage on %s: impulse %.1f, incurred before it %.1f, its threshold %.1f, damage object %s; %s; script: %s", Who(pawn).c_str(),
            impulse, sum, threshold, hit.pDamage ? kismet::PathOf(hit.pDamage).c_str() : "none", Where().c_str(), Calls().c_str());
}

void LogStats() {
    if (!g_installed) return Log("knockwatch: not watching");
    Settle();
    Counts const& n = g_s.n;
    Log("knockwatch: InitRagdoll %u times (of dead pawns %u, of unsynced ones %u, in a pass %u, not under BioPawnBehavior.InitRagdoll %u): yes %u; no: can't %u, "
        "busy %u (in a pass %u), the engine's part %u; retries %u",
        n.doors, n.dead, n.unsynced, n.inPass, n.doorOutsideScript, n.yes, n.cannot, n.busy, n.busyInPass, n.base, n.retries);
    Log("knockwatch: BioPawnBehavior.InitRagdoll %u times (InitRagdoll called in it %u, called by native code %u)", n.script, n.scriptThrough, n.scriptNative);
    Log("knockwatch: living synced pawns made a ragdoll without InitRagdoll %u, a ragdoll's start or end without setPhysics %u", n.pastDoor, n.pastSlot);
    Log("knockwatch: living pawns out of a ragdoll %u, at recover state 1 %u, of them left in it %u", n.left, n.leftInState1, n.stranded);
    Log("knockwatch: hits of 0 damage with an impulse %u (over the threshold with it %u, in a pass %u, InitRagdoll called in one %u)", n.zeroHits, n.zeroOver,
        n.zeroInPass, n.zeroDoors);
    LARGE_INTEGER second;
    QueryPerformanceFrequency(&second);
    double const frames = n.frames ? static_cast<double>(n.frames) : 1.0;
    Log("knockwatch: its frame start over %llu frames: %.1f pawns and %.2f microseconds a frame", static_cast<unsigned long long>(n.frames),
        static_cast<double>(n.pawns) / frames, static_cast<double>(n.ticks) * 1e6 / static_cast<double>(second.QuadPart) / frames);
    LogCallers("out of a ragdoll at recover state 1", g_s.leavers);
    LogCallers("left in recover state 1", g_s.strandedBy);
    knockrecord::LogStats();
    if (!net::IsHost() && !net::ClientInSession()) return Log("knockwatch: who is in recover state 1 now isn't counted: no session any more");
    unsigned now = 0;
    net::ForEachSyncedPawn([&now](uint32_t id, APawn* pawn) {
        if (!pawn->IsA(ABioPawn::StaticClass()) || !Stranded(static_cast<ABioPawn*>(pawn))) return;
        if (now++ < 8) Log("knockwatch: now in recover state 1 and no ragdoll: %s (id %u)", kismet::PathOf(pawn).c_str(), id);
    });
    Log("knockwatch: synced living pawns now in recover state 1 and no ragdoll: %u", now);
}

void NewSession() {
    g_on = false;
    Clear();
    knockrecord::NewSession();
    std::destroy_at(&g_s), std::construct_at(&g_s);
}

}
