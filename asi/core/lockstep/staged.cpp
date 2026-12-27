// Copyright © 2026 Konstantin Köppe and Dominik König (Mellow Fellows) and contributors (see CONTRIBUTORS)
// SPDX-License-Identifier: LicenseRef-MellowFellows-Noncommercial-1.0
// See LICENSE.md.
#include "core/lockstep/staged.hpp"

#include <cmath>
#include <unordered_map>

#include "core/base/log.hpp"
#include "core/base/objref.hpp"
#include "core/lockstep/kismet.hpp"
#include "core/lockstep/lockstep.hpp"
#include "core/lockstep/riders.hpp"
#include "core/lockstep/staged_rule.hpp"

using namespace mecoop;

namespace staged {
namespace {

struct Body {
    ObjRef<AActor> actor;
    FVector at{};
    FRotator turn{};
    riders::Place place;
    stagedrule::Hold hold;
    bool said = false;
    double sinceMs = 0;
    double stepMs = 0;
    bool late = false, stuck = false;
};
std::unordered_map<AActor*, Body> g_bodies;
At g_now;
stagedrule::PassClock g_clock;
unsigned g_lines = 0;
bool g_waits = false;

constexpr float kMoved = 0.1f;
constexpr unsigned kLines = 300;
constexpr double kLateMs = 10000;

double NowMs() {
    static LARGE_INTEGER const freq = [] {
        LARGE_INTEGER f;
        QueryPerformanceFrequency(&f);
        return f;
    }();
    LARGE_INTEGER c;
    QueryPerformanceCounter(&c);
    return static_cast<double>(c.QuadPart) * 1000.0 / static_cast<double>(freq.QuadPart);
}

float Off(FVector const& a, FVector const& b) {
    float const x = a.X - b.X, y = a.Y - b.Y, z = a.Z - b.Z;
    return std::sqrt(x * x + y * y + z * z);
}
bool Same(Body const& b, AActor const* a) {
    return a->Location.X == b.at.X && a->Location.Y == b.at.Y && a->Location.Z == b.at.Z && a->Rotation.Yaw == b.turn.Yaw;
}
void Look(Body& b, AActor* a) { b.at = a->Location, b.turn = a->Rotation, b.place = riders::Now(a); }

void Before() {
    for (auto it = g_bodies.begin(); it != g_bodies.end();) {
        AActor* const a = it->second.actor.Get();
        if (!a) {
            it = g_bodies.erase(it);
            continue;
        }
        if (!Same(it->second, a)) Look(it->second, a);
        ++it;
    }
}

template <class F>
void After(F&& by) {
    for (auto& [key, b] : g_bodies) {
        AActor* const a = b.actor.Get();
        if (!a || Same(b, a)) continue;
        FVector now;
        bool const rode = b.place.baseKey && riders::In(a, b.place.baseKey, &now) && Off(now, b.place.place) <= kMoved;
        if (!rode && (Off(a->Location, b.at) > kMoved || a->Rotation.Yaw != b.turn.Yaw)) {
            bool const anew = !b.hold.Any();
            by(b.hold);
            b.stepMs = g_clock.Ms();
            if (anew) b.said = b.late = b.stuck = false, b.sinceMs = b.stepMs;
            g_waits |= b.hold.Waits();
            if (anew && g_lines++ < kLines)
                Log("staged: the scene put %s from (%.0f, %.0f, %.0f) yaw %d to (%.0f, %.0f, %.0f) yaw %d at pass %u of world %u: it stands there until the host's word is from that step or later",
                    kismet::PathOf(a).c_str(), b.at.X, b.at.Y, b.at.Z, b.turn.Yaw & 0xffff, a->Location.X, a->Location.Y, a->Location.Z, a->Rotation.Yaw & 0xffff, g_now.pass, g_now.world);
        }
        Look(b, a);
    }
}

template <class F>
void Waiting(F&& by) {
    if (!g_waits) return;
    g_waits = false;
    for (auto& [key, b] : g_bodies) by(b.hold), g_waits |= b.hold.Waits();
}

}

void Watch(AActor* body) {
    if (!body || !lockstep::Driven()) return;
    Body& b = g_bodies[body];
    if (b.actor.Is(body)) return;
    b = Body{};
    b.actor = body;
    Look(b, body);
}

bool Holds(AActor* body, At const& said, FVector const& place) {
    if (!body || !lockstep::Driven()) return false;
    Watch(body);
    Body& b = g_bodies[body];
    if (!b.hold.Any()) return false;
    bool const holds = b.hold.Against(said);
    if (holds) {
        double const now = g_clock.Ms();
        if (!b.stuck && now - b.stepMs > kLateMs) {
            b.stuck = b.late = true;
            Log("staged: WARNING %s has stood where the scene put it for %.0f s, held for %.0f s%s: the host's word is still of pass %u of world %u and has it %.0f units off", kismet::PathOf(body).c_str(),
                (now - b.stepMs) / 1000, (now - b.sinceMs) / 1000, b.hold.Waits() ? ", waiting for its matinee" : "", said.pass, said.world, Off(body->Location, place));
        } else if (!b.late && now - b.sinceMs > kLateMs) {
            b.late = true;
            Log("staged: %s has been the scene's for %.0f s, its last step %.1f s ago%s: the host's word, of pass %u of world %u, has it %.0f units off", kismet::PathOf(body).c_str(),
                (now - b.sinceMs) / 1000, (now - b.stepMs) / 1000, b.hold.Waits() ? ", waiting for its matinee" : "", said.pass, said.world, Off(body->Location, place));
        }
        if (b.said) return true;
    }
    b.said = holds;
    if (g_lines++ >= kLines) return holds;
    if (holds)
        Log("staged: %s stands where the scene put it: the host's word, of pass %u of world %u, is from before that and has it %.0f units off",
            kismet::PathOf(body).c_str(), said.pass, said.world, Off(body->Location, place));
    else
        Log("staged: %s is the host's word's again: it is of pass %u of world %u and has it %.0f units off", kismet::PathOf(body).c_str(), said.pass, said.world,
            Off(body->Location, place));
    return holds;
}

Steps::Steps(At const& counts) { g_now = counts, g_clock.Steps(counts, NowMs()), Before(); }
Steps::~Steps() {
    After([](stagedrule::Hold& h) { h.ByPass(g_now); });
}

void Pictures(At const& last) { g_now = last; }
void BeforePicture() { Before(); }
void AfterPicture(UObject const* matinee, double picture, double control) {
    After([&](stagedrule::Hold& h) { h.ByPicture(matinee, picture, control, g_now); });
}
void Control(UObject const* matinee, double control) {
    Waiting([&](stagedrule::Hold& h) { h.Control(matinee, control, g_now); });
}
void RunOver(UObject const* matinee) {
    Waiting([&](stagedrule::Hold& h) { h.RunOver(matinee, g_now); });
}
void Rebase(UObject const* matinee, double by) {
    Waiting([&](stagedrule::Hold& h) { h.Rebase(matinee, by); });
}
void Reset() { g_bodies.clear(), g_now = {}, g_clock = {}, g_lines = 0, g_waits = false; }

}
