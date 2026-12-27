// Copyright © 2026 Konstantin Köppe and Dominik König (Mellow Fellows) and contributors (see CONTRIBUTORS)
// SPDX-License-Identifier: LicenseRef-MellowFellows-Noncommercial-1.0
// See LICENSE.md.
#include "aicosmetics.hpp"

#include <algorithm>
#include <cstdint>
#include <cstdlib>
#include <unordered_map>
#include <vector>

#include "LESDK/Headers.hpp"
#include "common/engine.hpp"
#include "core/base/log.hpp"
#include "core/base/objref.hpp"
#include "common/protocol.hpp"
#include "core/base/reflect.hpp"
#include "core/base/counters.hpp"
#include "core/lockstep/kismet.hpp"
#include "net.hpp"

using namespace mecoop;

namespace aicosmetics {

namespace {

#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Winvalid-offsetof"
static_assert(offsetof(ABioPawn, m_ePendingChatter) == 0xa52, "BioPawn.m_ePendingChatter isn't the game's");
#pragma clang diagnostic pop

UFunction* g_fnChatterPlayed = nullptr;
UFunction* g_fnHandleChatter = nullptr;
UFunction* g_fnSetLookAt = nullptr;
bool g_found = false;
bool g_testOff = false;

struct Seen {
    proto::AiOutputKind kind;
    ObjRef<AActor> pawn;
    int32_t value;
};
struct LookSent {
    ObjRef<APawn> pawn;
    uint32_t target;
    int32_t rank;
    uint32_t read;
    std::string targetRef;
};
std::unordered_map<uint32_t, LookSent> g_lookSent;
constexpr uint32_t kUnnamed = UINT32_MAX;
uint32_t g_lookRead = 0;
constexpr size_t kQueueCap = 512;
std::vector<Seen> g_seen;
std::vector<proto::AiOutput> g_arrived;
struct Made {
    ObjRef<AActor> pawn;
    ObjRef<AActor> target;
    bool changed = false;
};
std::unordered_map<uint32_t, Made> g_made;
unsigned g_watchLines = 0;
constexpr unsigned kWatchLines = 20;

AActor* LookTargetOf(ABioPawn const* bio) {
    UBioLookAt const* const data = bio->m_oLookAtData;
    return data ? data->m_oTarget : nullptr;
}
unsigned g_lines = 0;
constexpr unsigned kLines = 80;

char const* KindText(proto::AiOutputKind k) {
    return k == proto::AiOutputKind::Bark ? "bark" : "look-at";
}

std::string NameOf(AActor const* a) {
    if (!a) return "None";
    char const* n = a->Name.GetName();
    return n ? n : "?";
}

void HostQueue(proto::AiOutputKind kind, AActor* pawn, int32_t value) {
    if (!net::IsHost() || !net::HostWithPartner()) return;
    if (g_seen.size() >= kQueueCap) return counters::Add("aicosmetics: the host's queue full, an output dropped", KindText(kind));
    g_seen.push_back({kind, pawn, value});
}

void Line(proto::AiOutput const& o, char const* name) {
    if (g_lines >= kLines) return;
    ++g_lines;
    Log("aicosmetics: the host's %s for %s (id %u): value %d, target %u", KindText(o.kind), name, o.pawn, o.value, o.target);
}

void HostLookAts(std::vector<proto::AiOutput>& out) {
    uint32_t const read = ++g_lookRead;
    net::HostForEachSyncedPawn([&](uint32_t id, APawn* pawn) {
        if (!pawn->IsA(ABioPawn::StaticClass())) return;
        UBioLookAt const* const data = static_cast<ABioPawn*>(pawn)->m_oLookAtData;
        AActor* const t = data ? data->m_oTarget : nullptr;
        uint32_t const target = t ? net::QuietActorId(t) : 0;
        int32_t const rank = data ? data->m_nRank : 0;
        auto const it = g_lookSent.find(id);
        bool const known = it != g_lookSent.end() && it->second.pawn.Is(pawn);
        if (known) it->second.read = read;
        std::string const ref = t && !target ? kismet::ExactActorRef(t) : std::string();
        if (t && !target && ref.empty()) {
            if (!known || it->second.target != kUnnamed)
                counters::Add("aicosmetics: WARNING a look-at at an actor of no exact name, not sent", {}, "%s at %s", NameOf(pawn).c_str(), NameOf(t).c_str());
            g_lookSent[id] = {pawn, kUnnamed, rank, read, {}};
            return;
        }
        if (known && it->second.target == target && it->second.targetRef == ref && ((!target && ref.empty()) || it->second.rank == rank)) return;
        g_lookSent[id] = {pawn, target, rank, read, ref};
        proto::AiOutput o{proto::AiOutputKind::LookAt, id, target, rank};
        o.targetRef = ref;
        out.push_back(o);
        counters::Add("aicosmetics: sent", "look-at", "%s (%u) value %d target %u", NameOf(pawn).c_str(), id, rank, target);
        Line(o, NameOf(pawn).c_str());
    });
    std::erase_if(g_lookSent, [read](auto const& e) { return e.second.read != read; });
}

void HostSend() {
    std::vector<Seen> seen;
    seen.swap(g_seen);
    if (!net::IsHost()) return;
    if (!net::PartnerTakesAiOutputs()) {
        g_lookSent.clear();
        if (!seen.empty()) counters::Add("aicosmetics: not sent, the partner takes none now", {}, "%zu outputs", seen.size());
        return;
    }
    std::vector<proto::AiOutput> out;
    for (Seen const& s : seen) {
        AActor* const pawn = s.pawn.Held();
        uint32_t const id = pawn ? net::QuietActorId(pawn) : 0;
        if (!id) {
            counters::Add("aicosmetics: not sent, its pawn has no id", KindText(s.kind), "%s", NameOf(pawn).c_str());
            continue;
        }
        proto::AiOutput const o{s.kind, id, 0, s.value};
        out.push_back(o);
        counters::Add("aicosmetics: sent", KindText(s.kind), "%s (%u) value %d target %u", NameOf(pawn).c_str(), id, s.value, 0u);
        Line(o, NameOf(pawn).c_str());
    }
    HostLookAts(out);
    proto::AiOutputs m;
    for (size_t i = 0; i < out.size(); i += proto::kMaxAiOutputs) {
        m.items.assign(out.begin() + static_cast<std::ptrdiff_t>(i), out.begin() + static_cast<std::ptrdiff_t>(std::min(out.size(), i + proto::kMaxAiOutputs)));
        if (!net::SendAiOutputs(m)) counters::Add("aicosmetics: a message not sent", {}, "%zu outputs", m.items.size());
    }
}

void ClientMake() {
    if (g_arrived.empty()) return;
    std::vector<proto::AiOutput> arrived;
    arrived.swap(g_arrived);
    if (g_testOff) return counters::Add("aicosmetics: test off, the host's outputs not made", {}, "%zu outputs", arrived.size());
    APawn* const ours = net::ClientGrantedCompanion();
    for (proto::AiOutput const& o : arrived) {
        char const* const kind = KindText(o.kind);
        AActor* const pawn = net::ClientSyncedActor(o.pawn);
        if (!pawn || !pawn->IsA(ABioPawn::StaticClass())) {
            counters::Add("aicosmetics: not made, its pawn isn't here", kind, "id %u", o.pawn);
            continue;
        }
        if (pawn == ours) {
            counters::Add("aicosmetics: not made, our own companion's", kind);
            continue;
        }
        auto* const bio = static_cast<ABioPawn*>(pawn);
        if (o.kind == proto::AiOutputKind::Bark) {
            bio->m_ePendingChatter = static_cast<uint8_t>(o.value);
            counters::Add("aicosmetics: made", kind, "%s (%u) set %d", NameOf(pawn).c_str(), o.pawn, o.value);
        } else {
            bio->m_bAutoLookAtPlayer = 0;
            bio->m_bDisableLookAtNotice = 1;
            AActor* target = nullptr;
            if (o.target) {
                target = net::ClientSyncedActor(o.target);
                if (!target) {
                    counters::Add("aicosmetics: not made, its target isn't here", kind, "%s at id %u", NameOf(pawn).c_str(), o.target);
                    continue;
                }
            } else if (!o.targetRef.empty()) {
                target = kismet::ResolveActorRef(o.targetRef);
                if (!target) {
                    counters::Add("aicosmetics: not made, its target isn't here", kind, "%s at %s", NameOf(pawn).c_str(), o.targetRef.c_str());
                    continue;
                }
            }
            ABioPawn_execSetLookAtTarget_Parms p{};
            p.oTarget = target;
            p.a_eTransition = 0;
            p.nRank = o.value;
            ProcessEventAny(bio, g_fnSetLookAt, &p);
            if (LookTargetOf(bio) != target)
                counters::Add("aicosmetics: the host's look-at not taken by SetLookAtTarget", {}, "%s (%u) at %s, holds %s", NameOf(pawn).c_str(),
                              o.pawn, NameOf(target).c_str(), NameOf(LookTargetOf(bio)).c_str());
            g_made[o.pawn] = {pawn, target, false};
            counters::Add("aicosmetics: made", kind, "%s (%u) at %s (%u) rank %d", NameOf(pawn).c_str(), o.pawn, NameOf(target).c_str(), o.target, o.value);
        }
        if (g_lines < kLines) {
            ++g_lines;
            Log("aicosmetics: the host's %s made on %s (id %u): value %d, target %u", kind, NameOf(pawn).c_str(), o.pawn, o.value, o.target);
        }
    }
}

}

bool Install() {
    if (g_found) return g_fnChatterPlayed && g_fnHandleChatter && g_fnSetLookAt;
    g_fnChatterPlayed = UObject::FindObject<UFunction>(L"Function SFXGame.BioPawn.OnChatterLinePlayed");
    g_fnHandleChatter = UObject::FindObject<UFunction>(L"Function SFXGame.BioPawn.HandleChatterEvent");
    g_fnSetLookAt = UObject::FindObject<UFunction>(L"Function SFXGame.BioPawn.SetLookAtTarget");
    g_found = true;
    Log("aicosmetics: functions found: line played %d, bark ask %d, set look-at %d", g_fnChatterPlayed ? 1 : 0, g_fnHandleChatter ? 1 : 0,
        g_fnSetLookAt ? 1 : 0);
    return g_fnChatterPlayed && g_fnHandleChatter && g_fnSetLookAt;
}

void OnScriptCall(UObject* self, FFrame* stack) {
    if (!stack || !stack->Node) return;
    UFunction* const fn = static_cast<UFunction*>(stack->Node);
    if (fn != g_fnChatterPlayed || !stack->Locals || !self) return;
    uint8_t const set = reinterpret_cast<ABioPawn_eventOnChatterLinePlayed_Parms const*>(stack->Locals)->SoundSet;
    HostQueue(proto::AiOutputKind::Bark, static_cast<AActor*>(self), set);
}

bool ScriptOverride(UObject* self, FFrame* stack, void*) {
    if (!stack || stack->Node != g_fnHandleChatter || !g_fnHandleChatter) return false;
    if (net::IsHost() || g_testOff || !net::ClientSettled()) return false;
    if (self == net::ClientGrantedCompanion()) return false;
    counters::Add("aicosmetics: our own bark ask refused, the host's line comes");
    return true;
}

void OnHost(proto::AiOutputs const& m) {
    if (g_arrived.size() + m.items.size() > kQueueCap) return counters::Add("aicosmetics: player 2's queue full, outputs dropped", {}, "%zu outputs", m.items.size());
    g_arrived.insert(g_arrived.end(), m.items.begin(), m.items.end());
}

void ClientWatch() {
    for (auto it = g_made.begin(); it != g_made.end();) {
        AActor* const pawn = it->second.pawn.Held();
        if (!pawn) {
            it = g_made.erase(it);
            continue;
        }
        AActor* const now = LookTargetOf(static_cast<ABioPawn*>(pawn));
        AActor* const host = it->second.target.Held();
        if (now != host && !it->second.changed) {
            it->second.changed = true;
            counters::Add("aicosmetics: a puppet's look-at changed here, not by the host", {}, "%s to %s (the host's %s)", NameOf(pawn).c_str(),
                          NameOf(now).c_str(), NameOf(host).c_str());
            if (g_watchLines < kWatchLines) {
                ++g_watchLines;
                Log("aicosmetics: %s (id %u) looks at %s here, the host's look-at is %s", NameOf(pawn).c_str(), it->first, NameOf(now).c_str(),
                    NameOf(host).c_str());
            }
        }
        ++it;
    }
}

void FrameStart() {
    HostSend();
    if (!net::IsHost()) ClientWatch();
    ClientMake();
}

void OnMapLoadEntry() {
    g_seen.clear();
    g_lookSent.clear();
    g_arrived.clear();
    g_made.clear();
}

void Command(std::string const& arg) {
    if (arg == "test off" || arg == "test on") {
        g_testOff = arg == "test off";
        Log("aicosmetics: test %s: the host's outputs %s here, our own bark asks %s", g_testOff ? "off" : "on", g_testOff ? "not made" : "made",
            g_testOff ? "made" : "refused for the host's pawns");
        return;
    }
    if (arg.rfind("lookat ", 0) == 0) {
        std::string const what = arg.substr(7);
        AActor* pawn = nullptr;
        uint32_t id = 0;
        if (!what.empty() && what.find_first_not_of("0123456789") == std::string::npos) {
            id = static_cast<uint32_t>(strtoul(what.c_str(), nullptr, 10));
            pawn = net::IsHost() ? net::HostCarById(id) : net::ClientSyncedActor(id);
        } else if (UObject* const o = EngineFindObject(what); o && o->IsA(AActor::StaticClass())) {
            pawn = static_cast<AActor*>(o);
            id = net::QuietActorId(pawn);
        }
        if (!pawn || !pawn->IsA(ABioPawn::StaticClass())) return Log("aicosmetics: look-at of %s: no pawn here", what.c_str());
        UBioLookAt const* const data = static_cast<ABioPawn*>(pawn)->m_oLookAtData;
        AActor* const target = data ? data->m_oTarget : nullptr;
        uint32_t const targetId = target ? net::QuietActorId(target) : 0;
        Log("aicosmetics: look-at of %s (id %u): %s (id %u) rank %d", NameOf(pawn).c_str(), id, NameOf(target).c_str(), targetId,
            data ? data->m_nRank : -1);
        return;
    }
    Log("aicosmetics: status: %s, test %s, %zu queued, %zu arrived; counts: MECoopMod counters aicosmetics", net::IsHost() ? "host" : "player 2",
        g_testOff ? "off" : "on", g_seen.size(), g_arrived.size());
}

void Uninstall() {
    g_seen.clear();
    g_lookSent.clear();
    g_arrived.clear();
    g_made.clear();
}

}
