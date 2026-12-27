// Copyright © 2026 Konstantin Köppe and Dominik König (Mellow Fellows) and contributors (see CONTRIBUTORS)
// SPDX-License-Identifier: LicenseRef-MellowFellows-Noncommercial-1.0
// See LICENSE.md.
#include "medigel.hpp"

#include <windows.h>

#include <cstdint>
#include <cstring>
#include <sstream>
#include <string>
#include <vector>

#include "LESDK/Headers.hpp"
#include "common/engine.hpp"
#include "core/base/log.hpp"
#include "core/session/names.hpp"
#include "core/base/objref.hpp"
#include "core/base/reflect.hpp"
#include "casts.hpp"
#include "grenades.hpp"
#include "text.hpp"
#include "notice.hpp"
#include "net.hpp"
#include "core/base/wrap.hpp"

using namespace mecoop;

namespace medigel {
namespace {

constexpr uintptr_t kCurrentValueRva = 0xc35ed0;
constexpr unsigned char kCurrentValueBytes[] = {0x40, 0x53, 0x48, 0x83, 0xec, 0x30, 0x8b, 0x41, 0x64, 0x48, 0x8b, 0xd9, 0xa8, 0x02};
constexpr uint8_t kFinished = 4;
constexpr uint8_t kCombat = 1;

enum : unsigned { kRewrite = 1, kRule = 2, kPoll = 4, kOrders = 8, kBorrow = 16, kWait = 32 };
unsigned g_without = 0;
bool Without(unsigned piece) {
    return (g_without & piece) != 0;
}
unsigned g_testHoldMs = 0;

uintptr_t Base() {
    return reinterpret_cast<uintptr_t>(GetModuleHandleW(nullptr));
}

using CurrentValueFn = float (*)(void const*);
CurrentValueFn g_currentValue = nullptr;
float Current(FBioComplexFloatStructAttribute const& a) {
    return g_currentValue ? g_currentValue(&a) : -1.0f;
}

ABioWorldInfo* World() {
    APlayerController* pc = LocalPlayerController();
    return pc && pc->WorldInfo && pc->WorldInfo->IsA(ABioWorldInfo::StaticClass()) ? static_cast<ABioWorldInfo*>(pc->WorldInfo) : nullptr;
}

ABioPlayerSquad* Squad() {
    ABioWorldInfo* w = World();
    return w ? w->m_playerSquad : nullptr;
}

ABioPawn* Shepard() {
    ABioPlayerSquad* squad = Squad();
    for (unsigned i = 0; squad && i < squad->Members.Count(); ++i) {
        APawn* p = squad->Members.GetData()[i].SquadMember;
        if (p && p->IsA(ASFXPawn_Player::StaticClass()) && static_cast<ABioPawn*>(p)->m_oBehavior) return static_cast<ABioPawn*>(p);
    }
    return nullptr;
}

UBioPower* HealPowerOf(ABioPawn* pawn) {
    ABioWorldInfo* w = World();
    if (!pawn || !pawn->m_oBehavior || !w || !w->m_oPowerManager) return nullptr;
    static UClass* s_class = nullptr;
    static UFunction* s_function = nullptr;
    if (w->m_oPowerManager->Class != s_class)
        s_class = w->m_oPowerManager->Class, s_function = FindFunction(w->m_oPowerManager, L"GetCurrentHealPower");
    if (!s_function) return nullptr;
    UBioPowerManager_execGetCurrentHealPower_Parms p;
    p.oBehavior = pawn->m_oBehavior;
    p.nIndexInPowerArray = -1;
    ProcessEventAny(w->m_oPowerManager, s_function, &p);
    return p.ReturnValue ? p.oPower : nullptr;
}

FBioComplexFloatStructAttribute* MultiplierOf(UBioEpicPawnBehavior* b) {
    return b && b->m_PawnAttributes ? &b->m_PawnAttributes->m_PowerCooldownMultiplier : nullptr;
}

float Medigel() {
    ABioPlayerSquad* s = Squad();
    return s && s->m_Inventory ? s->m_Inventory->m_fResourceMedigel : -1.0f;
}

unsigned Bits(UBioActivePower const* a) {
    return *reinterpret_cast<unsigned const*>(reinterpret_cast<BYTE const*>(a) + 0x11c);
}

struct HealScript {
    ObjRef<UObject> cdo;
    UClass* cls = nullptr;
    UStruct* onImpact = nullptr;
    UStruct* adjustInventory = nullptr;
    UStruct* adjustCooldown = nullptr;
} g_script;

UObject* HealScriptDefault() {
    if (UObject* o = g_script.cdo.Get()) return o;
    g_script = {};
    UObject* o = EngineFindObject("SFXGameContent_Powers.Default__BioHealSquadScript");
    if (!o) return nullptr;
    g_script.cdo = o, g_script.cls = o->Class;
    g_script.onImpact = FindFunction(o, L"OnImpact");
    g_script.adjustInventory = FindFunction(o, L"AdjustInventoryResource");
    g_script.adjustCooldown = FindFunction(o, L"AdjustCooldown");
    return o;
}

bool NeedsHealing(AActor* actor, bool* ok) {
    UObject* cdo = HealScriptDefault();
    *ok = cdo != nullptr;
    if (!cdo) return false;
    UBioHealSquadScript_execDoesSquadNeedHealing_Parms p;
    p.oActor = actor;
    CallFunction(cdo, L"DoesSquadNeedHealing", &p, true);
    return p.ReturnValue != 0;
}

struct Borrow {
    bool on = false;
    bool look = false;
    bool shown = false;
    uint32_t key = 0;
    uint32_t casterId = 0;
    ObjRef<ABioPawn> caster;
    ObjRef<UBioPower> power;
    ObjRef<UBioActivePower> active;
    ObjRef<UBioPowerScript> script;
    UBioPower* entry = nullptr;
    int index = -1;
    bool suppressed = false;
    bool released = false;
    bool adjustedSeen = false;
    float adjusted = 0;
    ULONGLONG startMs = 0;
    char const* asker = "";
    ULONGLONG keyMs = 0;
} g_b;

struct {
    ObjRef<ABioPawn> caster;
    UBioPower* entry = nullptr;
    int index = -1, oldIndex = -1;
    uint32_t heldKey = 0;
    char const* held = nullptr;
} g_hostStart;

struct ClientHeal {
    bool pending = false;
    char const* entry = "";
    char const* waiting = nullptr;
    ULONGLONG sinceMs = 0;
} g_client;
bool g_ordered = false;
UBioPower* g_starting = nullptr;

struct Picture {
    bool owed = false;
    ObjRef<UBioPower> power;
    ObjRef<ABioPawn> caster;
} g_picture;

bool g_loadPending = false;
bool g_holdLogged = false;

bool LoadHolds() {
    return g_loadPending || net::ClientLoading();
}
bool Anything() {
    return g_b.on || g_client.pending || g_picture.owed;
}

struct {
    bool known = false, fresh = false;
    float remaining = 0, total = 0;
    float written = 0;
} g_hostCooldown;
struct {
    ObjRef<UBioPower> power;
    bool found = false;
} g_display;

bool WriteHostCooldown(UBioPower* p, char const* where) {
    if (!p || !g_hostCooldown.known) return false;
    bool const starts = g_hostCooldown.remaining > g_hostCooldown.written;
    g_hostCooldown.written = g_hostCooldown.remaining;
    p->m_fCooldownRemaining = g_hostCooldown.remaining, p->m_fTotalCooldownTime = g_hostCooldown.total;
    if (starts) Log("medigel: our copy of Shepard's heal power takes the host's cooldown (%s): %.4f of %.4f", where, g_hostCooldown.remaining, g_hostCooldown.total);
    return true;
}

void SavingNote() {
    notice::Answer(text::W(text::GameId::CantHealDuringSave), text::W(text::GameId::PlayerSavingGame, {names::Host()}), notice::kShortMs, text::W(text::GameId::TryAgainInAMoment));
    Log("medigel: note on our screen: the host is saving");
}

bool g_installed = false;

void Undo(char const* reason);

void NoteKey() {
    if (!g_b.on || !g_b.look || g_b.key) return;
    g_b.key = casts::OwnCastKey(g_b.script.Raw());
    if (g_b.key)
        Log("medigel: our heal (%s) is our cast %u, %.0f ms after the key", g_b.asker, g_b.key, static_cast<double>(GetTickCount64() - g_b.keyMs));
}

}

bool LookBorrows(UBioPower const* power) {
    return power && ((g_b.on && (g_b.look || g_b.shown) && g_b.power.Raw() == power) || g_starting == power);
}

bool NotedRelease(UBioActivePower* a) {
    return g_b.on && a && a == g_b.active.Raw() && a->m_oPowerScript == g_b.script.Raw();
}

void Released(UBioActivePower*, UBioPower* p) {
    g_b.released = true;
    NoteKey();
    float const wroteRemaining = p ? p->m_fCooldownRemaining : -1, wroteTotal = p ? p->m_fTotalCooldownTime : -1;
    if (g_b.shown) {
        bool const wrote = WriteHostCooldown(p, "the other player's heal's release");
        Log("medigel: the other player's heal %u shown here released; our puppet of Shepard's heal power's cooldown %s %.4f of %.4f (the skip wrote "
            "%.4f of %.4f)",
            g_b.key, wrote ? "the host's newest," : "left: no host value yet,", p ? p->m_fCooldownRemaining : -1.0f, p ? p->m_fTotalCooldownTime : -1.0f,
            wroteRemaining, wroteTotal);
    } else if (!g_b.look) {
        ABioPawn* shepard = Shepard();
        FBioComplexFloatStructAttribute* mul = shepard ? MultiplierOf(shepard->m_oBehavior) : nullptr;
        if (Without(kRewrite)) {
            Log("medigel: test: the cooldown's rewrite off: the game's %.4f of %.4f (the copy's multiplier) left", wroteRemaining, wroteTotal);
        } else if (!g_b.adjustedSeen || !mul || !p) {
            Log("medigel: WARNING player 2's heal %u: its cooldown not made Shepard's: AdjustCooldown's out %s, Shepard's multiplier %s (the game's %.4f left)",
                g_b.key, g_b.adjustedSeen ? "seen" : "not seen", mul ? "found" : "not found", wroteRemaining);
        } else {
            float const shepardValue = Current(*mul);
            float const value = g_b.adjusted * shepardValue;
            UBioPower_execSetCooldownRemaining_Parms sr;
            sr.fCooldownRemaining = value, sr.bFireCompletionEventIfZero = 1;
            CallFunction(p, L"SetCooldownRemaining", &sr, true);
            UBioPower_execSetTotalCooldownTime_Parms st;
            st.fTotalCooldown = value;
            CallFunction(p, L"SetTotalCooldownTime", &st, true);
            Log("medigel: player 2's heal %u released: its cooldown made Shepard's: %.4f x his multiplier %.4f = %.4f (the game wrote %.4f with the "
                "copy's); the medi-gel now %.0f",
                g_b.key, g_b.adjusted, shepardValue, p->m_fCooldownRemaining, wroteTotal, Medigel());
        }
    } else if (p) {
        bool const wrote = WriteHostCooldown(p, "our heal's release");
        Log("medigel: our look-cast of heal %u released (its OnImpact answered: casts' context 1); the puppet's power's cooldown %s %.4f of %.4f (the skip "
            "wrote %.4f of %.4f)",
            g_b.key, wrote ? "the host's newest," : "left: no host value yet,", p->m_fCooldownRemaining, p->m_fTotalCooldownTime, wroteRemaining, wroteTotal);
        g_picture.owed = true, g_picture.power = p, g_picture.caster = g_b.caster.Get();
    }
    Undo("its release (EndReleasePhase's wrap)");
}

namespace {

int TakeOut(UBioPawnBehavior* b, UBioPower* entry) {
    auto& powers = b->m_powers;
    for (unsigned i = 0; i < powers.Count(); ++i)
        if (powers.GetData()[i] == entry) {
            powers.Erase(i);
            return static_cast<int>(i);
        }
    return -1;
}

void Undo(char const* reason) {
    if (!g_b.on) return;
    NoteKey();
    if (g_b.look && g_b.released && !g_b.key) Log("medigel: WARNING our heal released without its key as our cast: the host never heard of it");
    ABioPawn* caster = g_b.caster.Held();
    UBioPawnBehavior* b = caster ? caster->m_oBehavior : nullptr;
    int removedAt = -1, indexBefore = -1;
    unsigned countBefore = 0;
    bool cleared = false;
    if (b) {
        countBefore = b->m_powers.Count(), indexBefore = b->m_nCurrentPowerIndex;
        removedAt = TakeOut(b, g_b.entry);
        if (b->m_nCurrentPowerIndex == g_b.index) {
            UBioEpicPawnBehavior_execClearCurrentPower_Parms cp;
            CallFunction(b, L"ClearCurrentPower", &cp, true);
            cleared = true;
        }
    }
    UBioPower* p = g_b.power.Held();
    if (g_b.suppressed && p) --p->m_nSuppressedCount;
    UBioActivePower* a = g_b.active.Held();
    Log("medigel: undo of %s %u (%s), %.0f ms after its start: the entry %s at %d of %u; the index %d -> %d%s; Shepard's power's suppressed count %d%s; "
        "the active %s state %d; the caster's powers now %u",
        g_b.look ? "our look-cast of heal" : g_b.shown ? "the other player's heal shown" : "player 2's heal", g_b.key, reason,
        static_cast<double>(GetTickCount64() - g_b.startMs),
        b ? (removedAt >= 0 ? "out" : "not there") : "(the caster gone)", removedAt, countBefore, indexBefore, b ? b->m_nCurrentPowerIndex : -1,
        cleared ? " (ClearCurrentPower)" : "", p ? p->m_nSuppressedCount : -99, g_b.suppressed ? (p ? " (lowered)" : " (the power gone: not lowered)") : "",
        a ? FullName(a).c_str() : "gone", a ? a->m_ePowerState : -1, b ? b->m_powers.Count() : 0u);
    g_b = {};
}

void Poll() {
    if (!g_b.on) return;
    UBioActivePower* a = g_b.active.Held();
    ABioPawn* c = g_b.caster.Held();
    char const* why = !a                                                         ? "the active is gone"
                      : !c || !c->m_oBehavior                                    ? "the caster or its behaviour is gone"
                      : c->m_oBehavior->m_oCurrentModalActive != a               ? "the active is no longer the caster's modal"
                      : a->m_ePowerState == kFinished                            ? "the active finished"
                      : a->m_oPowerScript != g_b.script.Raw()                    ? "the active's script changed"
                                                                                 : nullptr;
    if (!why) return;
    if (Without(kPoll)) {
        static unsigned lines = 0;
        if (lines++ < 5) Log("medigel: test: the poll off: %s, the borrow left in place", why);
        return;
    }
    Undo(why);
}

int Append(UBioPawnBehavior* b, UBioPower* power) {
    b->m_powers.Add(power);
    return static_cast<int>(b->m_powers.Count()) - 1;
}

void Noted(bool look, uint32_t key, uint32_t casterId, ABioPawn* caster, UBioPower* power, int index, UBioActivePower* active) {
    g_b = {};
    g_b.on = true, g_b.look = look, g_b.key = key, g_b.casterId = casterId, g_b.caster = caster, g_b.power = power, g_b.active = active;
    g_b.script = active->m_oPowerScript, g_b.entry = power, g_b.index = index, g_b.startMs = GetTickCount64();
}

void StartedLine(bool look, uint32_t key, ABioPawn* caster, UBioPower* power, int index, unsigned capacity, int oldIndex, UBioActivePower* active) {
    if (g_b.shown)
        Log("medigel: the other player's heal %u shown: %s (outer %s) into our puppet %s's powers at %d (count %u, capacity %u before), the index %d -> "
            "%d; AcquireActive -> %s (script %s), state %u",
            key, FullName(power).c_str(), FullName(power->Outer).c_str(), FullName(caster).c_str(), index, static_cast<unsigned>(index), capacity, oldIndex,
            index, FullName(active).c_str(), FullName(active->m_oPowerScript).c_str(), active->m_ePowerState);
    else if (look)
        Log("medigel: our look-cast of heal started: %s (outer %s) into %s's powers at %d (count %u, capacity %u before), the index %d -> %d; AcquireActive -> "
            "%s (script %s), state %u, bits 0x%x; the medi-gel %.0f",
            FullName(power).c_str(), FullName(power->Outer).c_str(), FullName(caster).c_str(), index, static_cast<unsigned>(index), capacity, oldIndex, index,
            FullName(active).c_str(), FullName(active->m_oPowerScript).c_str(), active->m_ePowerState, Bits(active), Medigel());
    else
        Log("medigel: player 2's heal %u started: %s (outer %s) into %s's powers at %d (count %u, capacity %u before), the index %d -> %d; AcquireActive -> %s "
            "(script %s), state %u, bits 0x%x; Shepard's power suppressed %d; the medi-gel %.0f",
            key, FullName(power).c_str(), FullName(power->Outer).c_str(), FullName(caster).c_str(), index, static_cast<unsigned>(index), capacity, oldIndex, index,
            FullName(active).c_str(), FullName(active->m_oPowerScript).c_str(), active->m_ePowerState, Bits(active), power->m_nSuppressedCount, Medigel());
}

char const* FreeSlot(UBioPawnBehavior* b) {
    UBioActive* modal = b->m_oCurrentModalActive;
    if (!modal) return nullptr;
    if (modal->m_bBeingShutdown) return "its shot is being shut down (in its cover lean delay)";
    auto* shot = static_cast<UBioActiveShoot*>(modal);
    float const lean = shot->m_fLeanDelayTimer;
    shot->bIgnoreEndingConditions = 1;
    UBioActorBehavior_execReleaseActive_Parms rel;
    CallFunction(b, L"ReleaseActive", &rel, true);
    Log("medigel: our companion's shot %s (lean delay %.3f) released as ActivatePower does: ReleaseActive %u, the slot now %s", FullName(modal).c_str(), lean,
        rel.ReturnValue, FullName(b->m_oCurrentModalActive).c_str());
    return b->m_oCurrentModalActive ? "its shot isn't released (in its cover lean delay)" : nullptr;
}

void HostHold(uint32_t key, char const* why) {
    if (g_hostStart.heldKey == key && g_hostStart.held == why) return;
    g_hostStart.heldKey = key, g_hostStart.held = why;
    Log("medigel: player 2's heal %u held: %s", key, why);
}

HealStart HostRefuse(uint32_t key, proto::CastRefusal* out, proto::CastRefusal why, char const* text, ABioPawn* copy = nullptr) {
    *out = why;
    if (why == proto::CastRefusal::HealCantAct && copy)
        Log("medigel: player 2's heal %u refused: the heal can't be cast (%s); the copy: %s", key, text, net::KnockdownState(copy).c_str());
    else
        Log("medigel: player 2's heal %u refused: %s", key, text);
    return HealStart::Refuse;
}

void HostBeforeApply() {
    if (!g_b.on || g_b.look || g_b.shown || Without(kOrders)) return;
    ABioPlayerSquad* squad = Squad();
    ABioWorldInfo* w = World();
    ABioPawn* shepard = Shepard();
    if (!squad || !w || !w->m_oPowerManager || !shepard) return;
    for (int i = 0; i < static_cast<int>(squad->Members.Count()); ++i) {
        FMemberData const& m = squad->Members.GetData()[i];
        if (m.SquadMember != shepard || !(m.nmPower == w->m_oPowerManager->m_nmHealPowerID)) continue;
        ABioBaseSquad_execClearTacticalOrders_Parms parms;
        parms.nIndex = i;
        CallFunction(squad, L"ClearTacticalOrders", &parms, true);
        Log("medigel: our heal order for Shepard refused while player 2's heal %u is in place: his slot %d cleared before ApplyTacticalOrders (his shot "
            "left alone)",
            g_b.key, i);
    }
}

ABioPawn* OurCompanion() {
    if (!net::PlayingOurCompanion()) return nullptr;
    APlayerController* pc = LocalPlayerController();
    APawn* p = pc ? pc->Pawn : nullptr;
    return p && p->IsA(ABioPawn::StaticClass()) && static_cast<ABioPawn*>(p)->m_oBehavior ? static_cast<ABioPawn*>(p) : nullptr;
}

void Ask(char const* entry) {
    if (g_client.pending || (g_b.on && g_b.look))
        return Log("medigel: our heal is under way: this one (%s) dropped, one at a time", entry);
    g_client = {};
    g_client.pending = true, g_client.entry = entry, g_client.sinceMs = GetTickCount64();
    Log("medigel: our heal (%s) noted: its start at our next frame start", entry);
}

void ClientAfterApply() {
    if (!std::exchange(g_ordered, false)) return;
    if (!OurCompanion()) return Log("medigel: our heal order applied while we don't play our companion: not asked");
    Ask("the power bar's medi-gel slot or the command menu's medi-gel button, at ApplyTacticalOrders");
}

void DropPending(char const* why) {
    Log("medigel: our heal (%s) dropped before its start: %s (%.0f ms after the key)", g_client.entry, why, static_cast<double>(GetTickCount64() - g_client.sinceMs));
    g_client = {};
}

void ClientTryStart() {
    if (!g_client.pending) return;
    if (g_testHoldMs && GetTickCount64() < g_client.sinceMs + g_testHoldMs) {
        if (!g_client.waiting) g_client.waiting = "test hold", Log("medigel: test: our heal (%s) held %u ms before its start", g_client.entry, g_testHoldMs);
        return;
    }
    ABioPawn* companion = OurCompanion();
    if (!companion) return DropPending("we don't play our companion (a scene, spectating, the car, the session's end)");
    if (g_b.on && g_b.shown) {
        char const* const why = "the other player's heal is shown here with the borrowed power (until its release or end)";
        if (g_client.waiting != why) g_client.waiting = why, Log("medigel: our heal (%s) waits before its start: %s", g_client.entry, why);
        return;
    }
    UBioPawnBehavior* b = companion->m_oBehavior;
    if (b->m_bIsDead) return DropPending("our companion is dead");
    UBioActive* modal = b->m_oCurrentModalActive;
    if (modal && !modal->IsA(UBioActiveShoot::StaticClass()) && !Without(kWait)) {
        char const* why = "our companion's modal slot holds another active (a power, a weapon switch, melee) until its END";
        if (g_client.waiting != why) g_client.waiting = why, Log("medigel: our heal (%s) waits before its start: %s (%s)", g_client.entry, why, FullName(modal).c_str());
        return;
    }
    if (b->m_eCurrentActionState != kCombat) {
        notice::GameRefusal(notice::GameNo::Silent, "our heal: our companion isn't in combat");
        return DropPending("our companion isn't in combat (its release would wait 5 s)");
    }
    if (char const* held = modal && modal->IsA(UBioActiveShoot::StaticClass()) ? FreeSlot(b) : nullptr) {
        if (g_client.waiting != held) g_client.waiting = held, Log("medigel: our heal (%s) waits before its start: %s", g_client.entry, held);
        return;
    }
    UBioPower* power = g_display.power.Get();
    if (!power) return DropPending("our puppet of Shepard has no heal power");
    if (!HealScriptDefault()) return DropPending("the heal script's default object isn't loaded");
    char const* const entry = g_client.entry;
    ULONGLONG const since = g_client.sinceMs;
    g_client = {};
    unsigned const capacity = b->m_powers.Capacity();
    int const oldIndex = b->m_nCurrentPowerIndex;
    int const index = Append(b, power);
    g_starting = power;
    UBioActivePower* const active = casts::AnsweredStart(companion, power, index);
    g_starting = nullptr;
    if (!active) {
        TakeOut(b, power);
        if (b->m_nCurrentPowerIndex == index) b->m_nCurrentPowerIndex = oldIndex;
        Log("medigel: our heal (%s) not started: AcquireActive gave None (the slot %s); the entry taken out again", entry,
            FullName(b->m_oCurrentModalActive).c_str());
        return;
    }
    Noted(true, 0, 0, companion, power, index, active);
    g_b.asker = entry, g_b.keyMs = since;
    casts::MarkActive(active, true, false);
    StartedLine(true, 0, companion, power, index, capacity, oldIndex, active);
}

void ClientEnds() {
    if (!(g_b.on && g_b.look)) return;
    ABioPawn* c = g_b.caster.Held();
    char const* why = !net::ClientInSession()                     ? "the session's end"
                      : !c || !c->m_oBehavior || OurCompanion() != c ? "our companion handed over (a scene, spectating, the car, a squad change)"
                      : c->m_oBehavior->m_bIsDead                    ? "its death"
                                                                  : nullptr;
    UBioActivePower* a = why ? g_b.active.Held() : nullptr;
    if (a && a->m_ePowerState != kFinished) {
        UBioActivePower_execCancelPower_Parms cp;
        cp.bOnlyCancelIfCasting = 0;
        CallFunction(a, L"CancelPower", &cp, true);
        Log("medigel: our look-cast of heal %u cancelled: %s (CancelPower(false), state now %u)", g_b.key, why, a->m_ePowerState);
    }
}

void ClientDisplay() {
    UBioPower* const power = net::ClientInSession() ? HealPowerOf(Shepard()) : nullptr;
    if ((power != nullptr) != g_display.found) {
        g_display.found = power != nullptr;
        if (power)
            Log("medigel: our medi-gel button follows %s (Shepard's copy's heal power; linked power '%s'), the host's cooldown %s", FullName(power).c_str(),
                power->m_nmLinkedPower.GetName() ? power->m_nmLinkedPower.GetName() : "", g_hostCooldown.known ? "known" : "not here yet");
        else
            Log("medigel: our medi-gel button has no heal power of Shepard's copy to follow (%s): the game's own no-power look",
                net::ClientInSession() ? "none found" : "no session");
    }
    g_display.power = power;
    if (!net::ClientInSession()) g_hostCooldown = {};
    if (power && std::exchange(g_hostCooldown.fresh, false)) WriteHostCooldown(power, "a snapshot");
    else if (power && g_hostCooldown.known && power->m_fCooldownRemaining < g_hostCooldown.written) WriteHostCooldown(power, "our count held at the host's");
}

void ClientPicture() {
    if (!std::exchange(g_picture.owed, false)) return;
    UBioPower* p = g_picture.power.Get();
    ABioPawn* c = g_picture.caster.Get();
    if (!p || !c) return;
    UBioPower_execDoImpactVFX_Parms v;
    v.oActor = c, v.vLocation = c->Location, v.vHitNormal = {0, 0, 1}, v.pPowerInstance = nullptr;
    CallFunction(p, L"DoImpactVFX", &v, true);
}

struct Caller {
    UStruct* fn = nullptr;
    int power = -1, pawn = -1;
};
Caller g_callers[2];

int LocalOffset(UStruct* fn, char const* name) {
    for (UField* f = fn ? fn->Children : nullptr; f; f = f->Next)
        if (f->IsA(UProperty::StaticClass()) && f->Name.GetName() && !strcmp(f->Name.GetName(), name)) return static_cast<UProperty*>(f)->Offset;
    return -1;
}

bool ResolveCallers() {
    char const* const paths[2] = {"SFXGame.BioSFHandler_HUD.doHotKey", "SFXGame.BioSFHandler_HUD.HandleEvent"};
    for (int i = 0; i < 2; ++i) {
        UObject* o = EngineFindObject(paths[i]);
        g_callers[i] = {};
        if (!o || !o->IsA(UFunction::StaticClass())) return Log("medigel: WARNING %s not found", paths[i]), false;
        g_callers[i].fn = static_cast<UStruct*>(o);
        g_callers[i].power = LocalOffset(g_callers[i].fn, "nmPower"), g_callers[i].pawn = LocalOffset(g_callers[i].fn, "oPlayer");
        if (g_callers[i].power < 0 || g_callers[i].pawn < 0) return Log("medigel: WARNING %s has no locals nmPower and oPlayer", paths[i]), false;
    }
    return true;
}

bool OrderOf(FFrame* stack, APawn** pawn, SFXName* power) {
    for (Caller const& c : g_callers) {
        if (!stack || !c.fn || stack->Node != c.fn || !stack->Locals) continue;
        *pawn = *reinterpret_cast<APawn**>(stack->Locals + c.pawn);
        if (power) memcpy(power, stack->Locals + c.power, sizeof *power);
        return true;
    }
    return false;
}

wrap::Wrapped g_apply{L"Function SFXGame.BioPlayerController.ApplyTacticalOrders"};
std::string OrderSlots() {
    std::string text;
    ABioPlayerSquad* squad = Squad();
    for (int i = 0; squad && i < static_cast<int>(squad->Members.Count()); ++i) {
        char const* power = squad->Members.GetData()[i].nmPower.GetName();
        text += std::string(i ? " " : "") + std::to_string(i) + ":" + (power && strcmp(power, "None") ? power : "-");
    }
    return text;
}

unsigned g_applyLines = 0;

void ApplyOrdersWrapper(UObject* self, FFrame* stack, void* result) {
    if (g_applyLines++ < 200) {
        char const* caller = stack && stack->Node ? stack->Node->Name.GetName() : nullptr;
        Log("medigel: ApplyTacticalOrders from %s, the order slots %s", caller ? caller : "?", OrderSlots().c_str());
    }
    HostBeforeApply();
    ABioPawn* const ours = OurCompanion();
    ABioPlayerSquad* const squad = ours ? Squad() : nullptr;
    SFXName ordered{};
    for (int i = 0; squad && i < static_cast<int>(squad->Members.Count()); ++i)
        if (squad->Members.GetData()[i].SquadMember == ours) ordered = squad->Members.GetData()[i].nmPower;
    g_apply.original(self, stack, result);
    ClientAfterApply();
    if (ours) casts::OrdersApplied(ours, ordered);
    if (ours) grenades::OrdersApplied();
}

}

bool Install() {
    if (g_installed) return true;
    if (memcmp(reinterpret_cast<void const*>(Base() + kCurrentValueRva), kCurrentValueBytes, sizeof kCurrentValueBytes))
        return Log("medigel: WARNING 0xc35ed0 isn't this build's attribute reader: not hooked"), false;
    if (!ResolveCallers()) return false;
    if (!wrap::Wrap(g_apply, &ApplyOrdersWrapper) || wrap::IndexMissed(g_apply)) {
        wrap::Unwrap(g_apply);
        return Log("medigel: WARNING ApplyTacticalOrders not wrapped"), false;
    }
    g_currentValue = reinterpret_cast<CurrentValueFn>(Base() + kCurrentValueRva);
    g_installed = true;
    Log("medigel: ApplyTacticalOrders wrapped (the release's handler is casts' +0x340 wrap)");
    return true;
}

void Uninstall() {
    if (g_b.on) Undo("the module's unload");
    g_installed = false;
    wrap::Unwrap(g_apply);
}

void FrameStart() {
    if (LoadHolds()) {
        g_display.power = nullptr;
        if (!g_holdLogged && Anything())
            g_holdLogged = true, Log("medigel: the record held untouched: %s", g_loadPending ? "a save's load under way" : "player 2 loading the host's save");
        return;
    }
    if (std::exchange(g_holdLogged, false) && Anything()) Log("medigel: the load didn't go ahead (no map load): the record back in play");
    ClientDisplay();
    NoteKey();
    ClientEnds();
    Poll();
    ClientTryStart();
    ClientPicture();
}

void OnLoadGame() {
    g_loadPending = true;
    if (Anything()) Log("medigel: a save's load begins: the record held untouched until its map load (dropped there) or its failure (back in play)");
}

void OnLoadGameReturn(int result) {
    if (result == 1 || !std::exchange(g_loadPending, false)) return;
    if (Anything()) Log("medigel: the save's load didn't start (result %d): the record back in play at our next frame start", result);
}

void OnMapLoadEntry() {
    g_loadPending = false;
    g_hostCooldown = {}, g_display.power = nullptr;
    g_hostStart = {};
    if (!Anything()) return;
    Log("medigel: a load's start (the engine's map load): dropped unread: the borrow %s, our noted heal %s",
        g_b.on ? (g_b.look ? "(our look-cast)" : g_b.shown ? "(the other player's heal shown)" : "(player 2's)") : "none",
        g_client.pending ? "dropped" : "none");
    g_b = {}, g_client = {}, g_picture = {}, g_ordered = false;
}

void OnOrderPower(FFrame* stack) {
    if (!net::ClientInSession()) return;
    APawn* pawn = nullptr;
    SFXName power{};
    ABioPawn* companion = OurCompanion();
    ABioWorldInfo* w = World();
    if (!companion || !w || !w->m_oPowerManager || !OrderOf(stack, &pawn, &power) || pawn != companion) return;
    grenades::OtherOrder();
    bool const heal = power == w->m_oPowerManager->m_nmHealPowerID;
    if (heal) g_ordered = true, Log("medigel: our order of the heal for our companion %s noted (applied at ApplyTacticalOrders)", FullName(companion).c_str());
    else if (std::exchange(g_ordered, false)) Log("medigel: our heal order replaced by another power's for our companion");
}

void OnOrderGrenade(FFrame* stack) {
    if (!net::ClientInSession()) return;
    APawn* pawn = nullptr;
    ABioPawn* companion = OurCompanion();
    if (companion && OrderOf(stack, &pawn, nullptr) && pawn == companion) grenades::OurOrder();
}

void OrderHealNow(APawn* companion) {
    if (!net::ClientInSession() || companion != OurCompanion()) return;
    g_ordered = false;
    Ask("V");
}

void OnHolster(APawn* companion) {
    if (g_client.pending && companion == OurCompanion()) DropPending("our holster");
}

bool IsHostHeal(std::string const& power) {
    if (!net::HostWithPartner() || Without(kBorrow)) return false;
    UBioPower* const p = HealPowerOf(Shepard());
    char const* const name = p ? p->m_nmPower.GetName() : nullptr;
    return name && power == name;
}

HealStart HostBeforeStart(ABioPawn* copy, int slot, uint32_t key, UBioPower** power, int* index, proto::CastRefusal* why) {
    *power = nullptr, *index = -1, *why = proto::CastRefusal::None;
    switch (net::PartnerActionBlock(slot)) {
        case net::PartnerBlock::NoCompanion: return HostRefuse(key, why, proto::CastRefusal::CopyGone, "no companion of player 2's to drive here");
        case net::PartnerBlock::Scene: return HostRefuse(key, why, proto::CastRefusal::CopyGivenBack, "our scene: its AI has the copy");
        case net::PartnerBlock::Saving: return HostRefuse(key, why, proto::CastRefusal::Saving, "our save for player 2's resync is being taken");
        case net::PartnerBlock::GameOver: return HostRefuse(key, why, proto::CastRefusal::GameOver, "the game is over or player 2's companion's death owes it");
        case net::PartnerBlock::None: break;
    }
    ABioPawn* const shepard = Shepard();
    UBioPower* const p = shepard ? HealPowerOf(shepard) : nullptr;
    if (!p) return HostRefuse(key, why, proto::CastRefusal::HealCantAct, "Shepard has no enabled heal power (GetCurrentHealPower)", copy);
    *power = p;
    Poll();
    if (g_b.on) {
        HostHold(key, g_b.look ? "a heal of ours is under way here" : "player 2's earlier heal's borrow is still in place (until its end)");
        return HealStart::Wait;
    }
    UBioActive* const shepModal = shepard->m_oBehavior->m_oCurrentModalActive;
    if (!Without(kRule) && shepModal && shepModal->IsA(UBioActivePower::StaticClass()) && static_cast<UBioActivePower*>(shepModal)->m_oPower == p &&
        static_cast<UBioActivePower*>(shepModal)->m_ePowerState != kFinished) {
        HostHold(key, "Shepard's own heal is under way (until his release)");
        return HealStart::Wait;
    }
    if (p->m_nEnabled <= 0) return HostRefuse(key, why, proto::CastRefusal::HealCantAct, "Shepard's heal power isn't enabled", copy);
    if (p->m_fCooldownRemaining > 0) {
        *why = proto::CastRefusal::HealCooling;
        Log("medigel: player 2's heal %u refused: cooling (Shepard's heal power cools, %.2f s left)", key, p->m_fCooldownRemaining);
        return HealStart::Refuse;
    }
    if (Medigel() < Current(p->m_RequiredResource)) return HostRefuse(key, why, proto::CastRefusal::HealNoMedigel, "no medi-gel (the squad's is below the power's need)");
    bool scriptThere = false;
    bool const need = NeedsHealing(copy, &scriptThere);
    if (!scriptThere) return HostRefuse(key, why, proto::CastRefusal::HealCantAct, "the heal script's default object isn't loaded", copy);
    if (!need) return HostRefuse(key, why, proto::CastRefusal::HealNobodyHurt, "nobody hurt (DoesSquadNeedHealing is false)");
    ABioPlayerSquad* const squad = Squad();
    if (!squad || !squad->m_bCombatEnabled) return HostRefuse(key, why, proto::CastRefusal::HealCantAct, "the squad's combat isn't enabled", copy);
    UBioPawnBehavior* const b = copy->m_oBehavior;
    g_hostStart.caster = copy, g_hostStart.entry = p, g_hostStart.oldIndex = b->m_nCurrentPowerIndex;
    g_hostStart.index = *index = Append(b, p);
    g_hostStart.heldKey = 0, g_hostStart.held = nullptr;
    return HealStart::Go;
}

void HostStartRefused(uint32_t key) {
    ABioPawn* const c = g_hostStart.caster.Held();
    UBioPawnBehavior* const b = c ? c->m_oBehavior : nullptr;
    if (b) {
        TakeOut(b, g_hostStart.entry);
        if (b->m_nCurrentPowerIndex == g_hostStart.index) b->m_nCurrentPowerIndex = g_hostStart.oldIndex;
    }
    Log("medigel: player 2's heal %u: the copy's start refused (AcquireActive gave None): the entry taken out again (powers %u); the medi-gel %.0f", key,
        b ? b->m_powers.Count() : 0u, Medigel());
    g_hostStart = {};
}

void HostStarted(uint32_t key, uint32_t casterId, UBioActivePower* active) {
    ABioPawn* const c = g_hostStart.caster.Held();
    UBioPower* const power = g_hostStart.entry;
    if (!c || !power || !active) return void(g_hostStart = {});
    unsigned const capacity = c->m_oBehavior->m_powers.Capacity();
    Noted(false, key, casterId, c, power, g_hostStart.index, active);
    if (!Without(kRule)) ++power->m_nSuppressedCount, g_b.suppressed = true;
    active->m_bPlayerOrderedPowerUse = 1;
    StartedLine(false, key, c, power, g_hostStart.index, capacity, g_hostStart.oldIndex, active);
    g_hostStart = {};
}

HealStart ShownBeforeStart(ABioPawn* puppet, uint32_t key, UBioPower** power, int* index) {
    *power = nullptr, *index = -1;
    UBioPower* const p = ShepardHealPowerNow();
    if (!p || !puppet || !puppet->m_oBehavior) {
        Log("medigel: the other player's heal %u not shown: %s", key, !p ? "our puppet of Shepard has no heal power now" : "our puppet of its caster is gone");
        return HealStart::Refuse;
    }
    *power = p;
    Poll();
    if (g_b.on) {
        char const* const why = g_b.look ? "our own heal's look-cast borrows the power (until its release or end)"
                                         : "an earlier borrow is still in place (until its end)";
        if (g_hostStart.heldKey != key || g_hostStart.held != why)
            g_hostStart.heldKey = key, g_hostStart.held = why, Log("medigel: the other player's heal %u shown: its start waits: %s", key, why);
        return HealStart::Wait;
    }
    UBioPawnBehavior* const b = puppet->m_oBehavior;
    g_hostStart.caster = puppet, g_hostStart.entry = p, g_hostStart.oldIndex = b->m_nCurrentPowerIndex;
    g_hostStart.index = *index = Append(b, p);
    g_hostStart.heldKey = 0, g_hostStart.held = nullptr;
    return HealStart::Go;
}

void ShownStartRefused(uint32_t key) {
    ABioPawn* const c = g_hostStart.caster.Held();
    UBioPawnBehavior* const b = c ? c->m_oBehavior : nullptr;
    if (b) {
        TakeOut(b, g_hostStart.entry);
        if (b->m_nCurrentPowerIndex == g_hostStart.index) b->m_nCurrentPowerIndex = g_hostStart.oldIndex;
    }
    Log("medigel: the other player's heal %u shown: our puppet's start refused (AcquireActive gave None): the entry taken out again (powers %u)", key,
        b ? b->m_powers.Count() : 0u);
    g_hostStart = {};
}

void ShownStarted(uint32_t key, UBioActivePower* active) {
    ABioPawn* const c = g_hostStart.caster.Held();
    UBioPower* const power = g_hostStart.entry;
    if (!c || !power || !active) return void(g_hostStart = {});
    unsigned const capacity = c->m_oBehavior->m_powers.Capacity();
    Noted(false, key, 0, c, power, g_hostStart.index, active);
    g_b.shown = true;
    StartedLine(false, key, c, power, g_hostStart.index, capacity, g_hostStart.oldIndex, active);
    g_hostStart = {};
}

void OurHealRefused(proto::CastRefusal why, float cooldown) {
    switch (why) {
        case proto::CastRefusal::HealCooling:
            return Log("medigel: our heal refused as cooling (%.2f s left): no note, our medi-gel button shows the cooldown", cooldown);
        case proto::CastRefusal::HealNoMedigel: return notice::GameRefusal(notice::GameNo::Silent, "our heal: no medi-gel left");
        case proto::CastRefusal::HealNobodyHurt: return notice::GameRefusal(notice::GameNo::UnableToStartPower, "our heal: nobody needs healing");
        case proto::CastRefusal::HealCantAct: return notice::GameRefusal(notice::GameNo::Silent, "our heal: the heal can't act here");
        case proto::CastRefusal::Saving: return SavingNote();
        default: return notice::HeardRefusal(notice::GameNo::Silent, "our heal: co-op's refusal on the host");
    }
}

bool BorrowedOn(APawn* pawn) {
    return g_b.on && pawn && g_b.caster.Raw() == pawn;
}

bool HostHealCooldown(float* remaining, float* total) {
    *remaining = -1, *total = -1;
    if (!net::HostWithPartner() || LoadHolds()) return false;
    UBioPower* const power = HealPowerOf(Shepard());
    if (!power) return false;
    *remaining = power->m_fCooldownRemaining, *total = power->m_fTotalCooldownTime;
    return true;
}

void OnHostHealCooldown(float remaining, float total) {
    if (remaining < 0) {
        g_hostCooldown = {};
        return;
    }
    g_hostCooldown.known = true, g_hostCooldown.fresh = true, g_hostCooldown.remaining = remaining, g_hostCooldown.total = total;
}

UBioPower* ShepardHealPowerNow() {
    return net::ClientInSession() ? HealPowerOf(Shepard()) : nullptr;
}

UBioPower* DisplayHealPower() {
    return net::ClientInSession() ? g_display.power.Get() : nullptr;
}

void OnScriptReturn(UObject* self, FFrame* stack) {
    if (!g_b.on || g_b.look || g_b.shown || !g_script.adjustCooldown || stack->Node != g_script.adjustCooldown || self != g_b.script.Raw()) return;
    for (FFrame::FOutParmRec* r = stack->OutParms; r; r = r->NextOutParm)
        if (r->Property && r->PropAddr && r->Property->Name.GetName() && !strcmp(r->Property->Name.GetName(), "fCoolDownTime")) {
            g_b.adjusted = *reinterpret_cast<float const*>(r->PropAddr), g_b.adjustedSeen = true;
            return;
        }
}

void Command(std::string const& arg) {
    std::istringstream in(arg);
    std::string verb, a1, a2;
    in >> verb >> a1 >> a2;
    if (verb == "test" && a1 == "off") {
        g_without = 0, g_testHoldMs = 0;
        return Log("squadheal: test: every piece on, no hold");
    }
    if (verb == "test" && a1 == "hold") {
        g_testHoldMs = static_cast<unsigned>(atoi(a2.c_str()));
        return Log("squadheal: test: our heals started %u ms after their key", g_testHoldMs);
    }
    if (verb == "test" && a1 == "without") {
        unsigned const piece = a2 == "rewrite" ? kRewrite : a2 == "rule" ? kRule : a2 == "poll" ? kPoll : a2 == "orders" ? kOrders : a2 == "borrow" ? kBorrow
                             : a2 == "wait"   ? kWait
                                              : 0;
        if (!piece) return Log("usage: squadheal test without rewrite|rule|poll|orders|borrow|wait | test hold <ms> | test off");
        g_without |= piece;
        return Log("squadheal: test: without %s (mask 0x%x)", a2.c_str(), g_without);
    }
    if (!verb.empty() && verb != "status") return Log("usage: squadheal [status] | test without rewrite|rule|poll|orders|borrow|wait | test hold <ms> | test off");
    UBioActivePower* a = g_b.on ? g_b.active.Held() : nullptr;
    ABioPawn* c = g_b.on ? g_b.caster.Held() : nullptr;
    Log("squadheal: status side=%s borrow=%s key=%u state=%d entries=%u client=%d without=0x%x", net::HostWithPartner() ? "host" : net::ClientInSession() ? "p2" : "none",
        !g_b.on ? "none" : g_b.look ? "look" : g_b.shown ? "shown" : "host", g_b.on ? g_b.key : 0u, a ? a->m_ePowerState : -1, c && c->m_oBehavior ? c->m_oBehavior->m_powers.Count() : 0u,
        g_client.pending ? 1 : 0, g_without);
}

}
