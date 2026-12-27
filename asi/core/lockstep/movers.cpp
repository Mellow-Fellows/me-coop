// Copyright © 2026 Konstantin Köppe and Dominik König (Mellow Fellows) and contributors (see CONTRIBUTORS)
// SPDX-License-Identifier: LicenseRef-MellowFellows-Noncommercial-1.0
// See LICENSE.md.
#include "core/lockstep/movers.hpp"

#include <windows.h>

#include <algorithm>
#include <cstdio>

#include "LESDK/Headers.hpp"
#include "core/base/log.hpp"
#include "core/lockstep/game.hpp"
#include "core/lockstep/kismet.hpp"
#include "core/session/protocol.hpp"

using namespace mecoop;

namespace movers {
namespace {
Index g_index;
size_t g_filled = ~size_t{0};
}

Index const& All() { return g_index; }

void NewWorld() { g_index.byKey.clear(), g_index.keyOf.clear(), g_index.collided.clear(); }

void AddLevel(UObject* levelObject, ULevelStreaming* streaming, std::function<void(uint32_t)> const& each) {
    if (!levelObject || !levelObject->IsA(ULevel::StaticClass())) return;
    double const start = net::ClockMs();
    auto const& actors = static_cast<ULevel*>(levelObject)->Actors;
    unsigned named = 0;
    for (unsigned i = 0; i < actors.Count(); ++i) {
        AActor* const a = actors.GetData()[i];
        if (!a || !a->IsA(AInterpActor::StaticClass()) || a->bStatic || a->bDeleteMe || !kismet::IsLoadedActor(a) || !Named(static_cast<AInterpActor*>(a))) continue;
        uint32_t const key = KeyOfActor(a);
        if (g_index.collided.count(key)) continue;
        auto const [it, added] = g_index.byKey.try_emplace(key);
        if (key == 0 || (!added && !it->second.actor.Is(a))) {
            Log("net movers: WARNING the name %08x of %s is taken or empty: no mover by it is named", key, kismet::PathOf(a).c_str());
            g_index.collided.insert(key);
            if (!added) g_index.keyOf.erase(it->second.actor.Raw());
            g_index.byKey.erase(it);
            continue;
        }
        it->second.actor = a, it->second.level = streaming;
        g_index.keyOf[a] = key;
        if (each) each(key);
        ++named;
    }
    double const ms = net::ClockMs() - start;
    g_index.longestMs = std::max(g_index.longestMs, ms);
    ++g_index.levels;
    if (named) Log("net movers: %s: %u of %u actors named in %.2f ms (%zu in all)", kismet::PathOf(levelObject).c_str(), named, actors.Count(), ms, g_index.byKey.size());
}

void RemoveLevel(void const* streaming, std::function<void(uint32_t)> const& each) {
    unsigned gone = 0;
    for (auto it = g_index.byKey.begin(); it != g_index.byKey.end();) {
        if (it->second.level.Raw() != streaming) {
            ++it;
            continue;
        }
        if (each) each(it->first);
        g_index.keyOf.erase(it->second.actor.Raw());
        it = g_index.byKey.erase(it);
        ++gone;
    }
    if (gone) Log("net movers: %u named no more, a level hidden or gone (%zu in all)", gone, g_index.byKey.size());
}

AActor* Here(uint32_t key) {
    auto const it = key ? g_index.byKey.find(key) : g_index.byKey.end();
    if (it == g_index.byKey.end()) return nullptr;
    AActor* const mover = it->second.actor.Get();
    if (!mover || IsPendingKill(mover)) return nullptr;
    if (it->second.level.Raw()) {
        ULevelStreaming* const level = it->second.level.Get();
        if (!level || !level->bIsVisible) return nullptr;
    }
    return mover;
}

uint32_t KeyOf(AActor* actor) {
    auto const known = actor ? g_index.keyOf.find(actor) : g_index.keyOf.end();
    return known != g_index.keyOf.end() && Here(known->second) == actor ? known->second : 0;
}

std::unordered_set<AActor*> MatineeMoved() {
    std::unordered_set<AActor*> moved;
    kismet::ForEachLoadedOp([&](USequenceOp* op) {
        if (!op->IsA(USeqAct_Interp::StaticClass())) return true;
        auto* m = static_cast<USeqAct_Interp*>(op);
        if (!m->bActive || m->bPaused) return true;
        for (unsigned i = 0; i < m->GroupInst.Count(); ++i)
            if (UInterpGroupInst* inst = m->GroupInst.GetData()[i]; inst && inst->GroupActor) moved.insert(inst->GroupActor);
        return true;
    });
    return moved;
}

bool MovedByPhysics(AActor const* mover) {
    constexpr unsigned char kNone = 0, kInterpolating = 7;
    return mover->Physics != kNone && mover->Physics != kInterpolating;
}

bool Compared(AActor* mover, std::function<bool(AActor*)> const& leftOut) {
    if (leftOut(mover) || MovedByPhysics(mover)) return false;
    AActor* const base = mover->Base;
    return !base || base->bStatic || base->bWorldGeometry;
}

void Fill(std::vector<proto::MoverPlace>* out) {
    double const start = net::ClockMs();
    std::unordered_set<AActor*> const moved = MatineeMoved();
    std::function<bool(AActor*)> const leftOut = LeftOut();
    size_t atRest = 0;
    for (auto const& [key, entry] : g_index.byKey) {
        AActor* const a = Here(key);
        if (!a || !Compared(a, leftOut)) continue;
        proto::MoverPlace& m = out->emplace_back();
        m.key = key;
        m.place[0] = a->Location.X, m.place[1] = a->Location.Y, m.place[2] = a->Location.Z;
        m.rotation[0] = a->Rotation.Pitch, m.rotation[1] = a->Rotation.Yaw, m.rotation[2] = a->Rotation.Roll;
        m.atRest = moved.count(a) ? 0 : 1;
        atRest += m.atRest;
        if (out->size() >= proto::kMaxList) break;
    }
    if (out->size() != g_filled)
        g_filled = out->size(), Log("net: the placement's movers: %zu named here and compared, %zu at rest, %.0f us", out->size(), atRest,
                                    (net::ClockMs() - start) * 1000);
}

Counts Compare(std::vector<proto::MoverPlace> const& hosts, std::function<void(Difference const&)> const& differs,
               std::function<void(uint32_t, AActor*)> const& judged) {
    using What = Difference::What;
    Counts counts;
    std::unordered_set<AActor*> const moved = MatineeMoved();
    std::function<bool(AActor*)> const leftOut = LeftOut();
    std::unordered_set<uint32_t> named;
    for (proto::MoverPlace const& h : hosts) {
        named.insert(h.key);
        AActor* const a = Here(h.key);
        if (!a || !Compared(a, leftOut)) {
            differs({What::OnlyHosts, h.key, a, &h});
            continue;
        }
        bool const atRest = !moved.count(a);
        if (atRest != (h.atRest != 0)) {
            differs({What::Rest, h.key, a, &h});
            continue;
        }
        if (!atRest) {
            ++counts.moving;
            continue;
        }
        ++counts.judged;
        if (judged) judged(h.key, a);
        float const dx = a->Location.X - h.place[0], dy = a->Location.Y - h.place[1], dz = a->Location.Z - h.place[2];
        if (dx * dx + dy * dy + dz * dz > kRoundingUnits * kRoundingUnits || a->Rotation.Pitch != h.rotation[0] || a->Rotation.Yaw != h.rotation[1] ||
            a->Rotation.Roll != h.rotation[2])
            differs({What::Place, h.key, a, &h});
    }
    for (auto const& [key, entry] : g_index.byKey)
        if (!named.contains(key))
            if (AActor* const a = Here(key); a && Compared(a, leftOut)) differs({What::OnlyHere, key, a, nullptr});
    return counts;
}

std::string Text(Difference const& d) {
    using What = Difference::What;
    std::string const path = d.here ? kismet::PathOf(d.here) : "";
    char text[320];
    switch (d.what) {
        case What::Rest:
            snprintf(text, sizeof text, "%s here, %s on the host", d.host->atRest ? "moving" : "at rest", d.host->atRest ? "at rest" : "moving");
            break;
        case What::Place:
            snprintf(text, sizeof text, "at rest at (%.1f, %.1f, %.1f) rotation (%d, %d, %d) here, (%.1f, %.1f, %.1f) rotation (%d, %d, %d) on the host",
                     d.here->Location.X, d.here->Location.Y, d.here->Location.Z, d.here->Rotation.Pitch, d.here->Rotation.Yaw, d.here->Rotation.Roll,
                     d.host->place[0], d.host->place[1], d.host->place[2], d.host->rotation[0], d.host->rotation[1], d.host->rotation[2]);
            break;
        case What::OnlyHosts:
            snprintf(text, sizeof text, "%s", !d.here ? "on the host, not here" : MovedByPhysics(d.here) ? "moved by its physics here, not on the host" : "attached to a movable base here, on its own on the host");
            break;
        case What::OnlyHere: snprintf(text, sizeof text, "%s", "here, the host doesn't name it (not there, or attached or moved by its physics there)"); break;
    }
    char key[32];
    snprintf(key, sizeof key, "mover %08x", d.key);
    return std::string(key) + (path.empty() ? "" : " (" + path + ")") + " " + text;
}

}
