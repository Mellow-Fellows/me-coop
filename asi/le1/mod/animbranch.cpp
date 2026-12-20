// Copyright © 2026 Konstantin Köppe and Dominik König (Mellow Fellows) and contributors (see CONTRIBUTORS)
// SPDX-License-Identifier: LicenseRef-MellowFellows-Noncommercial-1.0
// See LICENSE.md.
#include "animbranch.hpp"

#include <cstdio>
#include <cstring>
#include <map>
#include <unordered_map>
#include <utility>
#include <vector>

#include "LESDK/Headers.hpp"
#include "common/makename.hpp"
#include "common/engine.hpp"
#include "common/log.hpp"
#include "common/objref.hpp"
#include "counters.hpp"

using namespace mecoop;

namespace animbranch {

namespace {

struct Found {
    ObjRef<APawn> pawn;
    ObjRef<UAnimNode> root;
    ObjRef<UAnimNode> node;
    ObjRef<UAnimNode> explore;
    ObjRef<UAnimNode> combat;
};
std::unordered_map<APawn*, Found> g_found;
std::map<uint32_t, Inputs> g_last;
unsigned g_lines = 0;
constexpr unsigned kLinesPerWorld = 400;

constexpr size_t kCurrentAnimNode = 0x4E8;

constexpr int8_t kStateToAction[] = {kPosture, kDying, kDead, kMatinee, kGetUp, kGestures};

int ChildOf(ObjRef<UAnimNode> const& kept, bool action) {
    UAnimNode* const node = kept.Held();
    if (!node) return -1;
    if (node->IsA(UBioAnimNodeBlendByAction::StaticClass())) return *(reinterpret_cast<uint8_t const*>(node) + kCurrentAnimNode);
    if (node->IsA(UBioAnimNodeBlendState::StaticClass())) {
        int const c = static_cast<UBioAnimNodeBlendState*>(static_cast<UObject*>(node))->m_nActiveChild;
        if (!action) return c;
        return c >= 0 && c < static_cast<int>(std::size(kStateToAction)) ? kStateToAction[c] : -1;
    }
    if (node->IsA(UAnimNodeBlendList::StaticClass())) return static_cast<UAnimNodeBlendList*>(static_cast<UObject*>(node))->ActiveChildIndex;
    return -1;
}

UAnimNode* Lookup(USkeletalMeshComponent* mesh, char const* node) {
    static UFunction* find = nullptr;
    if (!find) find = FindFunction(mesh, L"FindAnimNode");
    if (!find) return nullptr;
    struct {
        SFXName name;
        UAnimNode* result;
    } parms{MakeName(node), nullptr};
    ProcessEventAny(mesh, find, &parms);
    UAnimNode* const r = parms.result;
    return r && (r->IsA(UBioAnimNodeBlendByAction::StaticClass()) || r->IsA(UBioAnimNodeBlendState::StaticClass()) ||
                 r->IsA(UAnimNodeBlendList::StaticClass())) ? r : nullptr;
}

}

bool Read(APawn* pawn, Inputs* out, bool lookup) {
    *out = {};
    if (!pawn || pawn->bDeleteMe || !pawn->IsA(ABioPawn::StaticClass())) return false;
    auto* const p = static_cast<ABioPawn*>(pawn);
    USkeletalMeshComponent* const mesh = p->Mesh;
    if (!mesh) return false;
    UAnimNode* const root = mesh->Animations;
    auto it = g_found.find(pawn);
    if (it != g_found.end() && (!it->second.pawn.Is(pawn) || !it->second.root.Is(root))) g_found.erase(it), it = g_found.end();
    if (it == g_found.end() && lookup && root)
        it = g_found.emplace(pawn, Found{pawn, root, Lookup(mesh, "Actions"), Lookup(mesh, "EX_Posture"), Lookup(mesh, "CB_Posture")}).first;
    if (it != g_found.end()) {
        out->child = static_cast<int8_t>(ChildOf(it->second.node, true));
        out->explorePosture = static_cast<int8_t>(ChildOf(it->second.explore, false));
        out->combatPosture = static_cast<int8_t>(ChildOf(it->second.combat, false));
    }
    if (UBioPawnBehavior* const b = p->m_oBehavior) out->matinee = b->m_bInMatinee, out->playDie = b->m_bPlayDieAnimation;
    out->gestures = p->m_bInGestures;
    out->gesturePriority = p->m_eGesturePriority;
    out->recover = p->m_eRagdollRecoverState;
    out->physics = p->Physics;
    out->crouched = p->bIsCrouched;
    return true;
}

char const* ChildName(int child) {
    static char const* const kNames[] = {"Posture", "Mount", "Hesitate", "Fall", "Biotic", "Dead", "Dying", "Tech", "Matinee", "GetUp", "Gestures"};
    return child >= 0 && child < static_cast<int>(std::size(kNames)) ? kNames[child] : child == kNone ? "none" : "?";
}

std::string Describe(Inputs const& in) {
    char text[200];
    snprintf(text, sizeof text, "child %d %s, matinee %u, gestures %u (prio %u), die %u, recover %u, physics %u, crouched %u, posture %d/%d", in.child,
             ChildName(in.child), in.matinee, in.gestures, in.gesturePriority, in.playDie, in.recover, in.physics, in.crouched, in.explorePosture,
             in.combatPosture);
    return text;
}

void Watch(char const* who, uint32_t id, APawn* pawn) {
    Inputs now;
    if (!Read(pawn, &now, true)) return;
    auto [it, fresh] = g_last.try_emplace(id, now);
    Inputs same = now;
    same.physics = it->second.physics;
    if (!fresh && it->second == same) return;
    Inputs const was = it->second;
    it->second = now;
    if (g_lines >= kLinesPerWorld) return;
    if (++g_lines == kLinesPerWorld) Log("anim: the anim branch lines' budget for this world is spent (%u)", kLinesPerWorld);
    if (fresh) Log("anim: %s id %u (%s): %s", who, id, FullName(pawn).c_str(), Describe(now).c_str());
    else
        Log("anim: %s id %u (%s): %s (was child %d, matinee %u, gestures %u, recover %u)", who, id, FullName(pawn).c_str(), Describe(now).c_str(),
            was.child, was.matinee, was.gestures, was.recover);
}

namespace {

struct PowerWatch {
    ObjRef<APawn> pawn;
    char const* why;
    bool ours;
    int left;
    bool armedNow;
};
std::vector<PowerWatch> g_powerWatch;
std::vector<PowerWatch> g_ownWatch;
ObjRef<APawn> g_sceneStartPawn;
int g_sceneStartSets = -1;
unsigned g_powerLines = 0;
constexpr unsigned kPowerLines = 1500;

constexpr size_t kActiveBits = 0x11c;

void AddSequence(std::string& text, UAnimNode* child) {
    if (!child || !child->IsA(UAnimNodeSequence::StaticClass())) return;
    auto* const q = static_cast<UAnimNodeSequence*>(child);
    char const* const name = q->AnimSeqName.GetName();
    char part[160];
    snprintf(part, sizeof part, " %s anim %s%s", name ? name : "None", q->AnimSeq ? "set" : "NONE", q->bPlaying ? " playing" : "");
    text += part;
}

}

void Reset() {
    g_found.clear();
    g_last.clear();
    g_lines = 0;
    g_powerWatch.clear();
    g_ownWatch.clear();
    g_sceneStartPawn = nullptr, g_sceneStartSets = -1;
}

bool ReadPower(APawn* pawn, PowerNodes* out) {
    *out = {};
    if (!pawn || pawn->bDeleteMe || !pawn->IsA(ABioPawn::StaticClass())) return false;
    auto* const p = static_cast<ABioPawn*>(pawn);
    USkeletalMeshComponent* const mesh = p->Mesh;
    if (!mesh) return false;
    char part[200];
    UBioActive* const modal = p->m_oBehavior ? p->m_oBehavior->m_oCurrentModalActive : nullptr;
    out->powerActive = modal && modal->IsA(UBioActivePower::StaticClass());
    if (out->powerActive) {
        auto* const a = static_cast<UBioActivePower*>(static_cast<UObject*>(modal));
        snprintf(part, sizeof part, "modal %s state %u bits 0x%x", FullName(a).c_str(), a->m_ePowerState,
                 *reinterpret_cast<uint32_t const*>(reinterpret_cast<uint8_t const*>(a) + kActiveBits));
    } else {
        snprintf(part, sizeof part, "modal %s", modal ? FullName(modal).c_str() : "None");
    }
    out->text = part;
    snprintf(part, sizeof part, ", %u anim sets, mesh tick %d", mesh->AnimSets.Count(), mesh->TickTag);
    out->text += part;
    for (unsigned i = 0; i < mesh->AnimTickArray.Count(); ++i) {
        UAnimNode* const node = mesh->AnimTickArray.GetData()[i].Node;
        if (!node) continue;
        if (node->IsA(UBioAnimNodeBlendByPower::StaticClass())) {
            auto* const n = static_cast<UBioAnimNodeBlendByPower*>(static_cast<UObject*>(node));
            ++out->count;
            bool const off = n->m_eCurrentAnimNode != 0 || n->ActiveChildIndex != 0;
            if (off) ++out->offIdle;
            char const* const name = n->NodeName.GetName();
            snprintf(part, sizeof part, "; power '%s' node %u active %d weight %.2f tick %d relevant %u, children", name ? name : "", n->m_eCurrentAnimNode,
                     n->ActiveChildIndex, n->NodeTotalWeight, n->NodeTickTag, n->bRelevant);
            out->text += part;
            bool bare = false;
            for (unsigned c = 0; c < n->Children.Count(); ++c) {
                FAnimBlendChild const& ch = n->Children.GetData()[c];
                snprintf(part, sizeof part, " %u=%.2f", c, ch.Weight);
                out->text += part;
                if (ch.Weight > 0.01f && ch.Anim && ch.Anim->IsA(UAnimNodeSequence::StaticClass()) && !static_cast<UAnimNodeSequence*>(ch.Anim)->AnimSeq)
                    bare = true;
            }
            if (bare) ++out->bare;
            out->text += ", sequence";
            if (n->m_oAnimNodeSequence) AddSequence(out->text, n->m_oAnimNodeSequence);
            else out->text += " None";
        } else if (node->IsA(UBioAnimNodeBlendAdditivePower::StaticClass())) {
            auto* const n = static_cast<UBioAnimNodeBlendAdditivePower*>(static_cast<UObject*>(node));
            ++out->additives;
            if (n->m_eCurrentAnimNode != 0) ++out->additiveOff;
            char const* const name = n->NodeName.GetName();
            snprintf(part, sizeof part, "; additive '%s' node %u target %d weight %.2f tick %d, children", name ? name : "", n->m_eCurrentAnimNode,
                     n->m_nTargetChild, n->NodeTotalWeight, n->NodeTickTag);
            out->text += part;
            for (unsigned c = 0; c < n->Children.Count(); ++c) {
                snprintf(part, sizeof part, " %u=%.2f", c, n->Children.GetData()[c].Weight);
                out->text += part;
            }
        }
    }
    return true;
}

int ResetPowerNodes(APawn* pawn) {
    if (!pawn || pawn->bDeleteMe || !pawn->IsA(ABioPawn::StaticClass())) return 0;
    USkeletalMeshComponent* const mesh = static_cast<ABioPawn*>(pawn)->Mesh;
    if (!mesh) return 0;
    int reset = 0;
    for (unsigned i = 0; i < mesh->AnimTickArray.Count(); ++i) {
        UAnimNode* const node = mesh->AnimTickArray.GetData()[i].Node;
        if (!node || !node->IsA(UBioAnimNodeBlendByPower::StaticClass())) continue;
        auto* const n = static_cast<UBioAnimNodeBlendByPower*>(static_cast<UObject*>(node));
        bool off = n->m_eCurrentAnimNode != 0 || n->ActiveChildIndex != 0;
        for (unsigned c = 1; c < n->Children.Count() && !off; ++c) off = n->Children.GetData()[c].Weight > 0.01f;
        if (!off) continue;
        UBioAnimNodeBlendByPower_execReset_Parms parms;
        CallFunction(n, L"Reset", &parms, true);
        ++reset;
    }
    return reset;
}

void WatchPowerAfter(char const* why, APawn* pawn, bool ours) {
    PowerNodes now;
    if (!ReadPower(pawn, &now) || now.count == 0) return;
    for (PowerWatch& w : g_powerWatch)
        if (w.pawn.Is(pawn)) {
            w.why = why, w.ours = ours, w.left = 3, w.armedNow = true;
            return;
        }
    g_powerWatch.push_back({pawn, why, ours, 3, true});
}

void PowerWatchTick() {
    for (PowerWatch& w : g_powerWatch) {
        APawn* const p = w.pawn.Get();
        PowerNodes now;
        if (std::exchange(w.armedNow, false)) continue;
        if (!p || !ReadPower(p, &now)) {
            w.left = 0;
            continue;
        }
        if (--w.left > 0) continue;
        counters::Add("anim: power nodes after a free", w.why, "%s: %s", FullName(p).c_str(), now.text.c_str());
        if (!now.Stuck()) {
            if (g_powerLines++ < kPowerLines) Log("anim: power nodes of %s, 3 frames after %s: idle or a power's own (%s)", FullName(p).c_str(), w.why, now.text.c_str());
            continue;
        }
        counters::Add("anim: power node left on a power child", w.why, "%s: %s", FullName(p).c_str(), now.text.c_str());
        if (w.ours)
            Log("anim: WARNING %s's power node left on a power child with no power active, 3 frames after %s (%d of %d nodes off idle, %d with no animation): %s",
                FullName(p).c_str(), w.why, now.offIdle, now.count, now.bare, now.text.c_str());
        else
            Log("anim: power node of %s left on a power child with no power active, 3 frames after %s (%d of %d nodes off idle, %d with no animation): %s",
                FullName(p).c_str(), w.why, now.offIdle, now.count, now.bare, now.text.c_str());
    }
    std::erase_if(g_powerWatch, [](PowerWatch const& w) { return w.left <= 0; });

    for (PowerWatch& w : g_ownWatch) {
        if (std::exchange(w.armedNow, false)) continue;
        APawn* const p = w.pawn.Get();
        if (!p || p->bDeleteMe) {
            w.left = 0;
            continue;
        }
        if (--w.left > 0) continue;
        PowerNodes power;
        Inputs in;
        if (!ReadPower(p, &power) || !Read(p, &in, true)) continue;
        unsigned const sets = static_cast<ABioPawn*>(p)->Mesh->AnimSets.Count();
        int const before = g_sceneStartPawn.Is(p) ? g_sceneStartSets : -1;
        char const* const stuck = power.Stuck()                         ? "a power node left on a power child with no power active"
                                  : sets == 0                           ? "no anim sets on the mesh"
                                  : in.child == kMatinee || in.matinee ? "the top switch or its flag left on Matinee"
                                                                        : nullptr;
        counters::Add("anim: own companion's pose after a handover", w.why, "%s: %s", FullName(p).c_str(), stuck ? stuck : "fine");
        if (stuck) counters::Add("anim: own companion's pose stuck after a handover", w.why, "%s: %s", FullName(p).c_str(), stuck);
        if (!stuck)
            Log("anim: own companion %s, 3 frames after %s: pose fine (anim sets %u, %d at the scene's start; %s; power nodes %d, %d off idle, %d with no animation)",
                FullName(p).c_str(), w.why, sets, before, Describe(in).c_str(), power.count, power.offIdle, power.bare);
        else
            Log("anim: WARNING own companion %s, 3 frames after %s: pose stuck, %s (anim sets %u, %d at the scene's start; %s; power nodes %d, %d off idle, %d with no animation): %s",
                FullName(p).c_str(), w.why, stuck, sets, before, Describe(in).c_str(), power.count, power.offIdle, power.bare, power.text.c_str());
        if (before >= 0) g_sceneStartPawn = nullptr, g_sceneStartSets = -1;
    }
    std::erase_if(g_ownWatch, [](PowerWatch const& w) { return w.left <= 0; });
}

void CancelOwnWatch() { g_ownWatch.clear(); }

void NoteSceneStart(APawn* pawn) {
    CancelOwnWatch();
    g_sceneStartPawn = nullptr, g_sceneStartSets = -1;
    if (!pawn || pawn->bDeleteMe || !pawn->IsA(ABioPawn::StaticClass())) return;
    USkeletalMeshComponent* const mesh = static_cast<ABioPawn*>(pawn)->Mesh;
    if (!mesh) return;
    g_sceneStartPawn = pawn, g_sceneStartSets = static_cast<int>(mesh->AnimSets.Count());
}

void WatchOwnAfter(char const* why, APawn* pawn) {
    if (!pawn || pawn->bDeleteMe || !pawn->IsA(ABioPawn::StaticClass()) || !static_cast<ABioPawn*>(pawn)->Mesh) return;
    for (PowerWatch& w : g_ownWatch)
        if (w.pawn.Is(pawn)) {
            w.why = why, w.left = 3, w.armedNow = true;
            return;
        }
    g_ownWatch.push_back({pawn, why, false, 3, true});
}

}
