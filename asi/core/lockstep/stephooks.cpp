// Copyright © 2026 Konstantin Köppe and Dominik König (Mellow Fellows) and contributors (see CONTRIBUTORS)
// SPDX-License-Identifier: LicenseRef-MellowFellows-Noncommercial-1.0
// See LICENSE.md.
#include "core/lockstep/stephooks.hpp"

#include <windows.h>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <map>
#include <set>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

#include "LESDK/Headers.hpp"
#include "core/base/engine.hpp"
#include "core/base/classkey.hpp"
#include "core/base/counters.hpp"
#include "core/base/loader_guard.hpp"
#include "core/base/log.hpp"
#include "core/base/objref.hpp"
#include "core/base/reflect.hpp"
#include "core/base/wrap.hpp"
#include "core/lockstep/game.hpp"
#include "core/net/link.hpp"
#include "game/engine_table.hpp"
#include "core/lockstep/kismet.hpp"
#include "core/lockstep/lockstep.hpp"
#include "core/lockstep/matinee.hpp"
#include "core/lockstep/recorder.hpp"
#include "core/lockstep/screens.hpp"
#include "core/lockstep/way.hpp"

using namespace mecoop;

namespace steps {

using kismet::PathOf;
using net::Diverged;
using net::DivergedHere;

namespace {

bool HostRole() {
    return link::CurrentRole() == link::Role::Host;
}

double NowMs() {
    static LARGE_INTEGER freq = [] {
        LARGE_INTEGER f;
        QueryPerformanceFrequency(&f);
        return f;
    }();
    LARGE_INTEGER t;
    QueryPerformanceCounter(&t);
    return static_cast<double>(t.QuadPart) * 1000.0 / static_cast<double>(freq.QuadPart);
}

}

namespace {

using LatentUpdateFn = uint32_t (*)(USequenceOp* op, float deltaTime);
using LatentDeActivatedFn = void (*)(USequenceOp* op);
constexpr size_t kUpdateOpSlot = engine::kSync.updateOp.slot.Index(), kDeActivatedSlot = engine::kSync.deActivated.slot.Index();

struct LatentVtable {
    LatentUpdateFn update;
    LatentDeActivatedFn deActivated;
};
std::unordered_map<void**, LatentVtable> g_latentVtables;
std::unordered_map<void**, LatentVtable> g_passVtables;
uintptr_t g_latentScannedLevels = 0;
struct LatentRun {
    ObjRef<> self;
    int32_t activation = 0;
    std::string path;
    double heldSinceMs = 0;
    bool finished = false;
    bool inputWarned = false;
    record::OutputBits ourOutputs;
    bool hostEnded = false;
    bool forced = false;
    lockstep::EndKind endKind = lockstep::EndKind::Native;
    record::OutputBits hostOutputs;
    std::vector<record::VarValue> hostVars;
};
std::unordered_map<USequenceOp*, LatentRun> g_latentRuns;
struct LatentStats {
    unsigned held = 0, released = 0, forced = 0, native = 0, outputsDiffered = 0, inputsWhileHeld = 0, ownReleased = 0, hostsUnplaced = 0;
    unsigned instantEnds = 0, instantDiffered = 0;
    unsigned kindDisagrees = 0, ownDelayEnds = 0;
} g_latentStats;
void LatentNewSession() { g_latentStats = {}; }

record::OutputBits OutputImpulses(USequenceOp* op) {
    record::OutputBits mask;
    for (unsigned i = 0; i < op->OutputLinks.Count() && i < record::OutputBits::kWidth; ++i)
        if (op->OutputLinks.GetData()[i].bHasImpulse) mask.Set(i);
    return mask;
}

void SetOutputImpulses(USequenceOp* op, record::OutputBits const& mask) {
    for (unsigned i = 0; i < op->OutputLinks.Count() && i < record::OutputBits::kWidth; ++i) op->OutputLinks.GetData()[i].bHasImpulse = mask.Test(i);
}

bool HasInputImpulse(USequenceOp* op) {
    for (unsigned i = 0; i < op->InputLinks.Count(); ++i)
        if (op->InputLinks.GetData()[i].bHasImpulse) return true;
    return false;
}

bool IsCurrentRun(LatentRun const& run, USequenceOp* op) {
    return run.self.Raw() == op && run.self.Get() && run.activation == op->ActivateCount;
}

LatentRun& RunOf(USequenceOp* op) {
    LatentRun& run = g_latentRuns[op];
    if (run.path.empty() || !IsCurrentRun(run, op)) {
        run = LatentRun{};
        run.self = op, run.activation = op->ActivateCount, run.path = PathOf(op);
    }
    return run;
}

uint32_t ForceEnd(USequenceOp* op, LatentUpdateFn original, float deltaTime, record::OutputBits const& hostOutputs) {
    if (op->IsA(USeqAct_Interp::StaticClass())) {
        auto* m = static_cast<USeqAct_Interp*>(op);
        if (!matinee::ForceEnd(op) && m->InterpData) m->SetPosition(m->InterpData->InterpLength, 1);
        return 1;
    }
    if (op->IsA(USeqAct_StreamInTextures::StaticClass())) {
        counters::Add("net latent: a texture streaming step ended at the host's end through the runner");
        return 1;
    }
    if (storygame::EndAtHosts(op, original, deltaTime, hostOutputs)) return 1;
    lockstep::Undecided(op, "forced through the runner (its DeActivated native, its outputs the host's)");
    Diverged("a timed step's host end, its class without a decision");
    return 1;
}

uint32_t LatentUpdateInner(USequenceOp* op, float deltaTime);
uint32_t UpdateOf(USequenceOp* op, float deltaTime, LatentUpdateFn original);

bool AskedByItsStart(USequenceOp* op) {
    UObject* callOp = nullptr;
    rec::Slot slot = rec::Slot::Update;
    uint32_t j = 0;
    return rec::CurrentCall(&callOp, &slot, &j) && callOp == op && slot == rec::Slot::Activated;
}

uint32_t LatentUpdateHook(USequenceOp* op, float deltaTime) {
    loaderguard::Frame frame;
    if (AskedByItsStart(op)) {
        void** const vtable = *reinterpret_cast<void***>(op);
        char const* const text = op->Class->Name.GetName();
        char const* const name = text ? text : "a step";
        counters::Add("net latent: an update asked by its step's own start", name);
        static std::set<void**> logged;
        if (logged.insert(vtable).second) Log("net latent: %s asks its own update from its start: part of the start, no end of the step (once a class)", name);
        if (auto pass = g_passVtables.find(vtable); pass != g_passVtables.end()) return pass->second.update(op, deltaTime);
        if (auto vt = g_latentVtables.find(vtable); vt != g_latentVtables.end()) return UpdateOf(op, deltaTime, vt->second.update);
    }
    way::Run const run(op, way::Part::Update);
    rec::OpCall call(op, rec::Slot::Update);
    stepscreens::BeforeUpdate(op);
    storygame::BeforeStepUpdate(op);
    auto const pass = g_passVtables.find(*reinterpret_cast<void***>(op));
    uint32_t const done = pass != g_passVtables.end() ? pass->second.update(op, deltaTime) : LatentUpdateInner(op, deltaTime);
    storygame::AfterStepUpdate(op);
    return call.Done(done);
}

uint32_t UpdateOf(USequenceOp* op, float deltaTime, LatentUpdateFn original) {
    if (lockstep::InUnit() && op->IsA(USeqAct_Interp::StaticClass())) return matinee::ControlUpdate(op, deltaTime, original);
    return original(op, deltaTime);
}

uint32_t LatentUpdateInner(USequenceOp* op, float deltaTime) {
    auto vt = g_latentVtables.find(*reinterpret_cast<void***>(op));
    if (vt == g_latentVtables.end()) return 1;
    LatentUpdateFn original = vt->second.update;
    if (!lockstep::HostBound()) {
        auto held = g_latentRuns.find(op);
        if (held == g_latentRuns.end() || !held->second.finished || !IsCurrentRun(held->second, op)) return UpdateOf(op, deltaTime, original);
        SetOutputImpulses(op, held->second.ourOutputs);
        if (g_latentStats.ownReleased++ < 20)
            Log("net join: timed step %s (run %d), held after its end, ends with its own outputs %s: our Kismet runs on its own again",
                held->second.path.c_str(), op->ActivateCount, record::HexOf(held->second.ourOutputs).c_str());
        return 1;
    }
    UObject* callOp = nullptr;
    rec::Slot slot = rec::Slot::Update;
    uint32_t j = 0;
    bool const hosts = storygame::OnlyHostRuns(op);
    if (!rec::CurrentCall(&callOp, &slot, &j) || callOp != op || slot != rec::Slot::Update) {
        if (!hosts) return UpdateOf(op, deltaTime, original);
        if (g_latentStats.hostsUnplaced++ < 5) Log("net latent: WARNING %s updates outside its recorded call: the host's part of it can't be taken", PathOf(op).c_str());
        Diverged("an update only the host runs, outside its recorded call");
        return 0;
    }
    record::TimedEnd const* end = lockstep::TakeHostEnd(op, rec::Slot::Update, j);
    if (end && !rec::StepEndsAtHosts(op)) {
        if (g_latentStats.kindDisagrees++ < 5)
            Log("net join: the host's timed end for %s, which our recorder classes clock-only: the classes disagree", PathOf(op).c_str());
        Diverged("a host's timed end for a step classed clock-only here");
    }
    record::Running const* running = !end ? lockstep::TakeHostRunning(op, j) : nullptr;
    LatentRun& run = RunOf(op);
    if (run.finished) {
        if (end) {
            run.hostEnded = true, run.hostOutputs = end->outputs, run.hostVars = end->vars;
            run.endKind = lockstep::EndKind::Held, ++g_latentStats.released;
            return 1;
        }
        if (running) SetOutputImpulses(op, running->outputs), lockstep::WriteVars(op, running->vars, false);
        if (HasInputImpulse(op) && !run.inputWarned) {
            run.inputWarned = true;
            if (g_latentStats.inputsWhileHeld++ < 20)
                Log("net join: timed step %s (run %d) got an input while held after its end (the host's still ran)", run.path.c_str(), op->ActivateCount);
        }
        return 0;
    }
    bool delay = op->IsA(USeqAct_Delay::StaticClass()), restarts = false;
    if (char const* const what = end ? nullptr : storygame::RefuseOwnEnd(op); what && g_latentStats.ownDelayEnds++ < 20)
        Log("net join: our own %s of %s refused: the host's end decides", what, PathOf(op).c_str());
    if (delay) lockstep::DelayBeforeUpdate(op, &restarts);
    record::OutputBits before = OutputImpulses(op);
    uint32_t done = hosts ? 0 : UpdateOf(op, deltaTime, original);
    if (delay) lockstep::DelayAfterUpdate(op, restarts);
    if (end) {
        run.hostEnded = true, run.hostOutputs = end->outputs, run.hostVars = end->vars;
        if (done) {
            run.endKind = lockstep::EndKind::Native, ++g_latentStats.native;
            return 1;
        }
        run.forced = true, run.endKind = lockstep::EndKind::Forced, ++g_latentStats.forced;
        return ForceEnd(op, original, deltaTime, end->outputs);
    }
    if (!done) {
        if (running) SetOutputImpulses(op, running->outputs), lockstep::WriteVars(op, running->vars, false);
        else if (rec::StepEndsAtHosts(op)) SetOutputImpulses(op, before);
        return 0;
    }
    if (!rec::StepEndsAtHosts(op)) return done;
    run.finished = true, run.ourOutputs = OutputImpulses(op);
    run.heldSinceMs = NowMs(), ++g_latentStats.held;
    if (running) SetOutputImpulses(op, running->outputs), lockstep::WriteVars(op, running->vars, false);
    else SetOutputImpulses(op, before);
    return 0;
}

void LatentDeActivatedInner(USequenceOp* op);

void LatentDeActivatedHook(USequenceOp* op) {
    loaderguard::Frame frame;
    way::Run const run(op, way::Part::End);
    rec::OpCall call(op, rec::Slot::DeActivated);
    LatentDeActivatedInner(op);
    if (lockstep::TestFlipsEnd(op)) {
        record::OutputBits now = OutputImpulses(op), flipped;
        for (unsigned i = 0; i < op->OutputLinks.Count() && i < record::OutputBits::kWidth; ++i)
            if (!now.Test(i)) flipped.Set(i);
        SetOutputImpulses(op, flipped);
    }
}

void SpoilBoundResults(USequenceOp* op) {
    for (unsigned l = 0; l < op->VariableLinks.Count(); ++l) {
        FSeqVarLink const& link = op->VariableLinks.GetData()[l];
        char const* name = link.PropertyName.GetName();
        if (!name || !link.LinkedVariables.Count() || std::string_view(name) == "None") continue;
        UProperty* p = FindProperty(op, name);
        if (!p) continue;
        std::string const kind = PropertyKind(p), was = FormatValue(op, p);
        std::string const spoiled = kind == "BoolProperty"  ? (was == "true" ? "false" : "true")
                                    : kind == "NameProperty" ? "MECoopSpoiled"
                                    : kind == "FloatProperty" ? "-7777"
                                    : kind == "IntProperty" || kind == "ByteProperty" ? (was == "7" ? "8" : "7")
                                                                                      : "";
        std::string error;
        if (spoiled.empty() || !SetValue(op, p, spoiled, &error)) continue;
        Log("lockstep: test: %s's %s (%s) spoiled before the publish: %s -> %s", PathOf(op).c_str(), name, kind.c_str(), was.c_str(), spoiled.c_str());
    }
}

void ClientTakeInstantEnd(USequenceOp* op) {
    UObject* callOp = nullptr;
    rec::Slot slot = rec::Slot::Update;
    uint32_t j = 0;
    if (!lockstep::HostBound() || !rec::CurrentCall(&callOp, &slot, &j) || callOp != op || slot != rec::Slot::DeActivated) return;
    if (lockstep::TestFlipsOwn(op)) {
        record::OutputBits now = OutputImpulses(op), flipped;
        for (unsigned i = 0; i < op->OutputLinks.Count() && i < record::OutputBits::kWidth; ++i)
            if (!now.Test(i)) flipped.Set(i);
        SetOutputImpulses(op, flipped);
    }
    record::TimedEnd const* end = lockstep::TakeHostEnd(op, rec::Slot::DeActivated, j);
    if (!end) return;
    record::OutputBits const ours = OutputImpulses(op);
    ++g_latentStats.instantEnds;
    if (ours != end->outputs && g_latentStats.instantDiffered++ < 20)
        Log("net join: %s ended with the host's outputs %s (ours %s): the host's answer", PathOf(op).c_str(), record::HexOf(end->outputs).c_str(),
            record::HexOf(ours).c_str());
    SetOutputImpulses(op, end->outputs);
    lockstep::WriteVars(op, end->vars, true);
    if (lockstep::TestSpoils(op)) SpoilBoundResults(op);
}

void LatentDeActivatedInner(USequenceOp* op) {
    if (auto pass = g_passVtables.find(*reinterpret_cast<void***>(op)); pass != g_passVtables.end()) {
        pass->second.deActivated(op);
        if (!HostRole() && rec::HostsEnd(op)) ClientTakeInstantEnd(op);
        return;
    }
    auto vt = g_latentVtables.find(*reinterpret_cast<void***>(op));
    bool const sets = HostRole() || !lockstep::Driven() || !rec::InReplayedUnit() || matinee::BeforeDeActivated(op);
    record::OutputBits const before = OutputImpulses(op);
    if (vt != g_latentVtables.end()) vt->second.deActivated(op);
    if (!sets) SetOutputImpulses(op, before);
    if (HostRole()) return;
    auto runIt = g_latentRuns.find(op);
    if (runIt == g_latentRuns.end()) return;
    LatentRun run = std::move(runIt->second);
    g_latentRuns.erase(runIt);
    if (!run.hostEnded || !IsCurrentRun(run, op)) return;
    record::OutputBits ours = run.finished ? run.ourOutputs | OutputImpulses(op) : OutputImpulses(op);
    lockstep::NoteEnd(op, run.endKind, ours, run.hostOutputs);
    if (!run.forced && ours != run.hostOutputs && !storygame::HostsOutcomeOnly(op) && g_latentStats.outputsDiffered++ < 20)
        Log("net join: WARNING timed step %s (run %d) ended with outputs %s here, %s on the host: the host's", run.path.c_str(),
            op->ActivateCount, record::HexOf(ours).c_str(), record::HexOf(run.hostOutputs).c_str());
    SetOutputImpulses(op, run.hostOutputs);
    lockstep::WriteVars(op, run.hostVars, true);
}

void LatentNewWorld() {
    g_latentRuns.clear();
}

bool PatchLatentSlots(void** vtable, LatentUpdateFn update, LatentDeActivatedFn deActivated) {
    DWORD old;
    void** first = vtable + kUpdateOpSlot;
    if (!VirtualProtect(first, (kDeActivatedSlot - kUpdateOpSlot + 1) * sizeof(void*), PAGE_READWRITE, &old)) return false;
    vtable[kUpdateOpSlot] = reinterpret_cast<void*>(update);
    vtable[kDeActivatedSlot] = reinterpret_cast<void*>(deActivated);
    VirtualProtect(first, (kDeActivatedSlot - kUpdateOpSlot + 1) * sizeof(void*), old, &old);
    return true;
}

using ActivatedFn = void (*)(USequenceOp* op);
constexpr size_t kActivatedSlot = engine::kSync.activated.slot.Index();
std::unordered_map<void**, ActivatedFn> g_activatedVtables;

struct HandlerRoutes {
    std::unordered_map<classkey::Key, std::wstring, classkey::Hash> names;
    std::map<std::pair<classkey::Key, classkey::Key>, bool> has;
    std::set<classkey::Key> logged;
    unsigned rewrites = 0, changed = 0;
} g_routes;

std::wstring const& HandlerNameOf(UClass* opClass) {
    classkey::Key const key = classkey::Of(opClass);
    auto it = g_routes.names.find(key);
    if (it != g_routes.names.end()) return it->second;
    std::wstring name;
    char const* text = opClass->Name.GetName();
    if (char const* under = text ? std::strchr(text, '_') : nullptr; under && under[1]) {
        name = L"On";
        for (char const* c = under + 1; *c; ++c) name += static_cast<wchar_t>(*c);
    }
    return g_routes.names.emplace(key, std::move(name)).first->second;
}

bool HasHandler(UObject* target, UClass* opClass) {
    auto key = std::make_pair(classkey::Of(target->Class), classkey::Of(opClass));
    auto it = g_routes.has.find(key);
    if (it != g_routes.has.end()) return it->second;
    std::wstring const& name = HandlerNameOf(opClass);
    bool const found = !name.empty() && FindFunction(target, name.c_str());
    g_routes.has.emplace(key, found);
    return found;
}

class RoutedTargets {
public:
    explicit RoutedTargets(USequenceOp* op) {
        if (!net::ClientInSession() || !rec::InReplayedUnit()) return;
        if (!op->IsA(USequenceAction::StaticClass())) return;
        auto* action = static_cast<USequenceAction*>(op);
        if (!action->bCallHandler || !action->Targets.Count()) return;
        APlayerController* pc = LocalPlayerController();
        APawn* shepard = net::StoryPlayer();
        if (!pc || !shepard || shepard->Controller == pc || net::StoryRides()) return;
        for (unsigned i = 0; i < action->Targets.Count(); ++i) {
            UObject*& target = action->Targets.GetData()[i];
            if (target != shepard || HasHandler(shepard, op->Class) || !HasHandler(pc, op->Class)) continue;
            target = pc;
            held_.push_back({i, shepard});
            ++g_routes.rewrites;
            if (g_routes.logged.insert(classkey::Of(op->Class)).second)
                Log("net join: %s on Shepard reaches our controller (its handler only a controller has; first of its class): %s",
                    ToUtf8(HandlerNameOf(op->Class)).c_str(), PathOf(op).c_str());
            if (!op->IsA(USeqAct_ToggleInput::StaticClass()) && !op->IsA(USeqAct_ToggleHUD::StaticClass()) &&
                !op->IsA(USeqAct_ForceFeedback::StaticClass()))
                DivergedHere("a step on Shepard outside the freeze's three classes reached our controller");
        }
        if (!held_.empty()) action_ = action, pc_ = pc;
    }
    ~RoutedTargets() {
        if (!action_) return;
        for (auto const& [i, was] : held_) {
            UObject** slot = i < action_->Targets.Count() ? &action_->Targets.GetData()[i] : nullptr;
            if (!slot || *slot != pc_) {
                if (g_routes.changed++ < 5)
                    Log("net join: WARNING %s's target %u changed during its call (now %s): not put back", PathOf(action_).c_str(), i,
                        slot ? FullName(*slot).c_str() : "gone");
                continue;
            }
            *slot = was;
        }
    }
    RoutedTargets(RoutedTargets const&) = delete;
    RoutedTargets& operator=(RoutedTargets const&) = delete;

private:
    USequenceAction* action_ = nullptr;
    APlayerController* pc_ = nullptr;
    std::vector<std::pair<unsigned, UObject*>> held_;
};

void ActivatedHook(USequenceOp* op) {
    loaderguard::Frame frame;
    auto vt = g_activatedVtables.find(*reinterpret_cast<void***>(op));
    if (vt == g_activatedVtables.end()) return;
    way::Run const run(op, way::Part::Start);
    rec::OpCall call(op, rec::Slot::Activated);
    if (lockstep::InPass() && (op->IsA(USeqAct_Delay::StaticClass()))) lockstep::DelayStarted(op);
    RoutedTargets routed(op);
    storygame::StartStep(op, vt->second);
}

bool PatchActivatedSlot(void** vtable, void* fn) {
    DWORD old;
    if (!VirtualProtect(vtable + kActivatedSlot, sizeof(void*), PAGE_READWRITE, &old)) return false;
    vtable[kActivatedSlot] = fn;
    VirtualProtect(vtable + kActivatedSlot, sizeof(void*), old, &old);
    return true;
}

using SpawnedFn = void (*)(USequenceOp* op, AActor* actor);
constexpr size_t kSpawnedSlot = engine::kSync.spawned.slot.Index();
constexpr uintptr_t kSpawnedRvas[] = {engine::kSync.spawned.function, engine::kSync.spawnedOther};
std::unordered_map<void**, SpawnedFn> g_spawnedVtables;

void SpawnedHook(USequenceOp* op, AActor* actor) {
    loaderguard::Frame frame;
    auto vt = g_spawnedVtables.find(*reinterpret_cast<void***>(op));
    if (vt == g_spawnedVtables.end()) return;
    vt->second(op, actor);
    rec::OnSpawned(op, actor);
}

bool PatchSpawnedSlot(void** vtable, void* fn) {
    DWORD old;
    if (!VirtualProtect(vtable + kSpawnedSlot, sizeof(void*), PAGE_READWRITE, &old)) return false;
    vtable[kSpawnedSlot] = fn;
    VirtualProtect(vtable + kSpawnedSlot, sizeof(void*), old, &old);
    return true;
}

using ReceivedImpulseFn = void (*)(USequenceOp* op, USequenceOp* by, int32_t input);
constexpr size_t kReceivedImpulseSlot = engine::kSync.receivedImpulse.slot.Index();
std::unordered_map<void**, ReceivedImpulseFn> g_impulseVtables;
std::unordered_map<void**, ActivatedFn> g_sequenceVtables;

void ReceivedImpulseHook(USequenceOp* op, USequenceOp* by, int32_t input) {
    loaderguard::Frame frame;
    if (uintptr_t const from = reinterpret_cast<uintptr_t>(__builtin_return_address(0)); !way::Quiet()) {
        bool const due = from - reinterpret_cast<uintptr_t>(GetModuleHandleW(nullptr)) == engine::kSync.delayedImpulseReturn.value;
        way::Impulse(op, by, input, due);
        static int said = 0;
        if (said < 10 && op && by && way::Of(by) && ++said)
            Log("way: use %u goes from %s to %s, input %d%s (the first 10 are logged)", way::Of(by), kismet::PathOf(by).c_str(), kismet::PathOf(op).c_str(), input, due ? ", after its delay" : "");
    }
    if (auto const it = g_impulseVtables.find(*reinterpret_cast<void***>(op)); it != g_impulseVtables.end()) it->second(op, by, input);
}
void SequenceStartHook(USequenceOp* sequence) {
    loaderguard::Frame frame;
    way::Run const run(sequence, way::Part::Sequence);
    if (auto const it = g_sequenceVtables.find(*reinterpret_cast<void***>(sequence)); it != g_sequenceVtables.end()) it->second(sequence);
}
bool PatchSlot(void** vtable, size_t slot, void* fn) {
    DWORD old;
    if (!VirtualProtect(vtable + slot, sizeof(void*), PAGE_READWRITE, &old)) return false;
    vtable[slot] = fn;
    VirtualProtect(vtable + slot, sizeof(void*), old, &old);
    return true;
}
void WaysUnpatchAll() {
    for (auto const& [vtable, original] : g_impulseVtables) PatchSlot(vtable, kReceivedImpulseSlot, reinterpret_cast<void*>(original));
    g_impulseVtables.clear();
    for (auto const& [vtable, original] : g_sequenceVtables) PatchSlot(vtable, kActivatedSlot, reinterpret_cast<void*>(original));
    g_sequenceVtables.clear();
}

void LatentUnpatchAll() {
    for (auto const& [op, run] : g_latentRuns)
        if (run.finished && IsCurrentRun(run, op))
            Log("net join: WARNING timed step %s (run %d) held after its end as the module unloads: the game updates it again",
                run.path.c_str(), run.activation);
    for (auto const& [vtable, original] : g_latentVtables) PatchLatentSlots(vtable, original.update, original.deActivated);
    g_latentVtables.clear();
    for (auto const& [vtable, original] : g_passVtables) PatchLatentSlots(vtable, original.update, original.deActivated);
    g_passVtables.clear();
    for (auto const& [vtable, original] : g_activatedVtables) PatchActivatedSlot(vtable, reinterpret_cast<void*>(original));
    g_activatedVtables.clear();
    for (auto const& [vtable, original] : g_spawnedVtables) PatchSpawnedSlot(vtable, reinterpret_cast<void*>(original));
    g_spawnedVtables.clear();
}

constexpr size_t kSetVarsSlot = engine::kSync.setVars.slot.Index(), kSetVarsSlots = 7;
enum class VarType : uint8_t { Bool = 0, Int = 1, Float = 2, String = 3, Object = 4, Name = 5, StringRef = 6 };
using SetBoolVarsFn = void (*)(USequenceOp*, FString const*, uint32_t);
using SetIntVarsFn = void (*)(USequenceOp*, FString const*, int32_t);
using SetFloatVarsFn = void (*)(USequenceOp*, FString const*, float);
using SetStringVarsFn = void (*)(USequenceOp*, FString const*, FString const*);
using SetObjectVarsFn = void (*)(USequenceOp*, FString const*, UObject*);
using SetNameVarsFn = void (*)(USequenceOp*, FString const*, SFXName);
struct SetVarsVtable {
    void* original[kSetVarsSlots];
};
std::unordered_map<void**, SetVarsVtable> g_setVarsVtables;
struct EventVarStats {
    unsigned ownBlocked = 0, direct = 0, directOff = 0;
} g_eventVarStats;

std::string FStringText(FString const* s) {
    return s && s->Length() ? ToUtf8(std::wstring_view(**s)) : std::string();
}

bool ClientBlocksOwnWrite(USequenceOp* op, FString const* link) {
    if (!net::FollowsHost() || !kismet::BlocksOwnEvent(op)) return false;
    if (g_eventVarStats.ownBlocked++ < 10)
        Log("net join: our own write of %s's \"%s\" blocked (the host's comes)", PathOf(op).c_str(), FStringText(link).c_str());
    return true;
}

void* SetVarsOriginal(USequenceOp* op, VarType type) {
    void** vtable = *reinterpret_cast<void***>(op);
    auto it = g_setVarsVtables.find(vtable);
    return it != g_setVarsVtables.end() ? it->second.original[static_cast<size_t>(type)] : vtable[kSetVarsSlot + static_cast<size_t>(type)];
}

void SetBoolVarsHook(USequenceOp* op, FString const* link, uint32_t value) {
    loaderguard::Frame frame;
    if (ClientBlocksOwnWrite(op, link)) return;
    reinterpret_cast<SetBoolVarsFn>(SetVarsOriginal(op, VarType::Bool))(op, link, value);
}
void SetIntVarsHook(USequenceOp* op, FString const* link, int32_t value) {
    loaderguard::Frame frame;
    if (ClientBlocksOwnWrite(op, link)) return;
    reinterpret_cast<SetIntVarsFn>(SetVarsOriginal(op, VarType::Int))(op, link, value);
}
void SetFloatVarsHook(USequenceOp* op, FString const* link, float value) {
    loaderguard::Frame frame;
    if (ClientBlocksOwnWrite(op, link)) return;
    reinterpret_cast<SetFloatVarsFn>(SetVarsOriginal(op, VarType::Float))(op, link, value);
}
void SetStringVarsHook(USequenceOp* op, FString const* link, FString const* value) {
    loaderguard::Frame frame;
    if (ClientBlocksOwnWrite(op, link)) return;
    reinterpret_cast<SetStringVarsFn>(SetVarsOriginal(op, VarType::String))(op, link, value);
}
void SetObjectVarsHook(USequenceOp* op, FString const* link, UObject* value) {
    loaderguard::Frame frame;
    if (ClientBlocksOwnWrite(op, link)) return;
    reinterpret_cast<SetObjectVarsFn>(SetVarsOriginal(op, VarType::Object))(op, link, value);
}
void SetNameVarsHook(USequenceOp* op, FString const* link, SFXName value) {
    loaderguard::Frame frame;
    if (ClientBlocksOwnWrite(op, link)) return;
    reinterpret_cast<SetNameVarsFn>(SetVarsOriginal(op, VarType::Name))(op, link, value);
}
void SetStringRefVarsHook(USequenceOp* op, FString const* link, int32_t value) {
    loaderguard::Frame frame;
    if (ClientBlocksOwnWrite(op, link)) return;
    reinterpret_cast<SetIntVarsFn>(SetVarsOriginal(op, VarType::StringRef))(op, link, value);
}

void* const kSetVarsHooks[kSetVarsSlots] = {reinterpret_cast<void*>(&SetBoolVarsHook),   reinterpret_cast<void*>(&SetIntVarsHook),
                                            reinterpret_cast<void*>(&SetFloatVarsHook),  reinterpret_cast<void*>(&SetStringVarsHook),
                                            reinterpret_cast<void*>(&SetObjectVarsHook), reinterpret_cast<void*>(&SetNameVarsHook),
                                            reinterpret_cast<void*>(&SetStringRefVarsHook)};

bool PatchSetVarsSlots(void** vtable, void* const* functions) {
    DWORD old;
    void** first = vtable + kSetVarsSlot;
    if (!VirtualProtect(first, kSetVarsSlots * sizeof(void*), PAGE_READWRITE, &old)) return false;
    for (size_t i = 0; i < kSetVarsSlots; ++i) first[i] = functions[i];
    VirtualProtect(first, kSetVarsSlots * sizeof(void*), old, &old);
    return true;
}

void SetVarsUnpatchAll() {
    for (auto const& [vtable, original] : g_setVarsVtables) PatchSetVarsSlots(vtable, original.original);
    g_setVarsVtables.clear();
}

constexpr size_t kCheckActivateSlot = engine::kSync.checkActivate.slot.Index();
using CheckActivateFn = uint32_t (*)(USequenceEvent*, AActor*, AActor*, uint32_t, void*, uint32_t);
std::unordered_map<void**, CheckActivateFn> g_directVtables;
bool g_directHooked = false;

void AfterDamage(USequenceEvent* event) {
    if (!event->IsA(USeqEvent_TakeDamage::StaticClass())) return;
    auto* const damage = static_cast<USeqEvent_TakeDamage*>(event);
    damage->CurrentDamage = damage->DamageThreshold <= 0.f ? 0.f : damage->CurrentDamage - damage->DamageThreshold;
}

uint32_t CheckActivateHook(USequenceEvent* event, AActor* originator, AActor* instigator, uint32_t test, void* outputs, uint32_t pushTop) {
    loaderguard::Frame frame;
    auto const it = g_directVtables.find(*reinterpret_cast<void***>(event));
    if (it == g_directVtables.end()) return 0;
    uint32_t const yes = it->second(event, originator, instigator, test, outputs, pushTop);
    if (!yes || test) return yes;
    if (!net::FollowsHost()) {
        if (event->bEnabled || !HostRole() || !kismet::IsLevelKismet(event)) return yes;
        if (g_eventVarStats.directOff++ < 10) Log("net host: a value for %s kept out of the level: it is switched off", PathOf(event).c_str());
        return 0;
    }
    if (!kismet::BlocksOwnEvent(event)) return yes;
    if (g_eventVarStats.direct++ < 10) Log("net join: our own values for %s kept out (the host's come)", PathOf(event).c_str());
    AfterDamage(event);
    return 0;
}

void DirectWritersUnpatchAll() {
    for (auto const& [vtable, original] : g_directVtables) PatchSlot(vtable, kCheckActivateSlot, reinterpret_cast<void*>(original));
    g_directVtables.clear();
}

void KismetHooksTick() {
    uintptr_t levels = kismet::LevelsSignature();
    if (levels == g_latentScannedLevels) return;
    g_latentScannedLevels = levels;
    std::erase_if(g_latentRuns, [](auto const& r) { return !IsCurrentRun(r.second, r.first); });
}

struct HookCounts {
    unsigned latent = 0, events = 0, starts = 0, passOnly = 0, spawns = 0;
};
unsigned g_foreignSlotLines = 0;
bool GameCodeInSlots(USequenceObject* o, void** vtable, size_t first, size_t count) {
    for (size_t i = first; i < first + count; ++i) {
        if (wrap::InGameImage(vtable[i])) continue;
        if (g_foreignSlotLines++ < 10)
            Log("net: WARNING %s's slot +0x%zx holds 0x%llx, not the game's code (another module's wrap?): its steps aren't hooked there",
                kismet::ClassShortName(o).c_str(), i * sizeof(void*), static_cast<unsigned long long>(reinterpret_cast<uintptr_t>(vtable[i])));
        return false;
    }
    return true;
}

void HookDirectWriter(UClass* cls) {
    auto* const event = cls ? static_cast<USequenceObject*>(cls->ClassDefaultObject) : nullptr;
    if (!event) return Log("net: WARNING an event class written past the setters has no default object: its values aren't kept out of the level");
    void** const vtable = *reinterpret_cast<void***>(event);
    if (g_directVtables.count(vtable) || !GameCodeInSlots(event, vtable, kCheckActivateSlot, 1)) return;
    g_directVtables[vtable] = reinterpret_cast<CheckActivateFn>(vtable[kCheckActivateSlot]);
    if (!PatchSlot(vtable, kCheckActivateSlot, reinterpret_cast<void*>(&CheckActivateHook))) g_directVtables.erase(vtable);
}

void HookWay(USequenceObject* o) {
    if constexpr (!engine::kSync.followsUses) return;
    if (!o->IsA(USequenceOp::StaticClass()) || o->IsA(USequenceEvent::StaticClass())) return;
    void** vtable = *reinterpret_cast<void***>(o);
    if (!g_impulseVtables.count(vtable) && GameCodeInSlots(o, vtable, kReceivedImpulseSlot, 1)) {
        g_impulseVtables[vtable] = reinterpret_cast<ReceivedImpulseFn>(vtable[kReceivedImpulseSlot]);
        if (!PatchSlot(vtable, kReceivedImpulseSlot, reinterpret_cast<void*>(&ReceivedImpulseHook))) g_impulseVtables.erase(vtable);
    }
    if (o->IsA(USequence::StaticClass()) && !g_sequenceVtables.count(vtable) && GameCodeInSlots(o, vtable, kActivatedSlot, 1)) {
        g_sequenceVtables[vtable] = reinterpret_cast<ActivatedFn>(vtable[kActivatedSlot]);
        if (!PatchSlot(vtable, kActivatedSlot, reinterpret_cast<void*>(&SequenceStartHook))) g_sequenceVtables.erase(vtable);
    }
}

void HookClassOf(USequenceObject* o, HookCounts& n) {
    void** vtable = *reinterpret_cast<void***>(o);
    HookWay(o);
    if (!o->IsA(USequenceOp::StaticClass()) || o->IsA(USequence::StaticClass())) return;
    bool event = o->IsA(USequenceEvent::StaticClass());
    if (event && !g_setVarsVtables.count(vtable)) {
        SetVarsVtable original;
        for (size_t i = 0; i < kSetVarsSlots; ++i) original.original[i] = vtable[kSetVarsSlot + i];
        if (GameCodeInSlots(o, vtable, kSetVarsSlot, kSetVarsSlots) && PatchSetVarsSlots(vtable, kSetVarsHooks))
            g_setVarsVtables[vtable] = original, ++n.events;
    }
    if (!event && !g_activatedVtables.count(vtable)) {
        auto original = reinterpret_cast<ActivatedFn>(vtable[kActivatedSlot]);
        if (GameCodeInSlots(o, vtable, kActivatedSlot, 1) && PatchActivatedSlot(vtable, reinterpret_cast<void*>(&ActivatedHook)))
            g_activatedVtables[vtable] = original, ++n.starts;
    }
    if (!event) storygame::HookStepsOwn(static_cast<USequenceOp*>(o));
    if (!event && o->IsA(USeqAct_ActorFactory::StaticClass()) && !g_spawnedVtables.count(vtable)) {
        auto original = reinterpret_cast<SpawnedFn>(vtable[kSpawnedSlot]);
        uintptr_t rva = reinterpret_cast<uintptr_t>(original) - reinterpret_cast<uintptr_t>(GetModuleHandleW(nullptr));
        if (std::find(std::begin(kSpawnedRvas), std::end(kSpawnedRvas), rva) == std::end(kSpawnedRvas)) {
            static unsigned warned = 0, empty = 0;
            auto* const step = static_cast<USequenceOp*>(o);
            if (storygame::MakesNothing(step)) {
                if (empty++ < 5) Log("net: the factory step %s names no factory: it makes nothing in any game", kismet::PathOf(o).c_str());
            } else if (!storygame::NamesSpawnsOf(step) && warned++ < 5) {
                Log("net: WARNING %s's spawn slot holds rva 0x%llx, not a factory's we know: its spawns aren't keyed (%s)", kismet::ClassShortName(o).c_str(),
                    static_cast<unsigned long long>(rva), kismet::PathOf(o).c_str());
            }
        } else if (PatchSpawnedSlot(vtable, reinterpret_cast<void*>(&SpawnedHook))) {
            g_spawnedVtables[vtable] = original, ++n.spawns;
        }
    }
    if (g_latentVtables.count(vtable)) return;
    auto pass = g_passVtables.find(vtable);
    if (!event && static_cast<USequenceOp*>(o)->bLatentExecution) {
        if (pass != g_passVtables.end()) {
            g_latentVtables[vtable] = pass->second;
            g_passVtables.erase(pass);
            ++n.latent;
            return;
        }
        LatentVtable original{reinterpret_cast<LatentUpdateFn>(vtable[kUpdateOpSlot]), reinterpret_cast<LatentDeActivatedFn>(vtable[kDeActivatedSlot])};
        if (!(GameCodeInSlots(o, vtable, kUpdateOpSlot, 1) && GameCodeInSlots(o, vtable, kDeActivatedSlot, 1)) ||
            !PatchLatentSlots(vtable, &LatentUpdateHook, &LatentDeActivatedHook))
            return;
        g_latentVtables[vtable] = original;
        ++n.latent;
        return;
    }
    if (pass != g_passVtables.end()) return;
    LatentVtable original{reinterpret_cast<LatentUpdateFn>(vtable[kUpdateOpSlot]), reinterpret_cast<LatentDeActivatedFn>(vtable[kDeActivatedSlot])};
    if (GameCodeInSlots(o, vtable, kUpdateOpSlot, 1) && GameCodeInSlots(o, vtable, kDeActivatedSlot, 1) &&
        PatchLatentSlots(vtable, &LatentUpdateHook, &LatentDeActivatedHook))
        g_passVtables[vtable] = original, ++n.passOnly;
}

std::unordered_map<UObject*, ObjRef<>> g_admitted;

}

void NewSession() {
    LatentNewSession();
}

void NewWorld() {
    g_admitted.clear();
    LatentNewWorld();
}

void Tick() {
    if (!g_directHooked && EngineReady() && loaderguard::Available()) {
        g_directHooked = true;
        HookDirectWriter(USeqEvent_RigidBodyCollision::StaticClass());
        HookDirectWriter(USeqEvent_TakeDamage::StaticClass());
    }
    KismetHooksTick();
}

void Uninstall() {
    WaysUnpatchAll();
    LatentUnpatchAll();
    storygame::UnhookStepsOwn();
    SetVarsUnpatchAll();
    DirectWritersUnpatchAll();
}

void Admit(UObject* sequence) {
    if (!sequence) return;
    auto it = g_admitted.find(sequence);
    if (it != g_admitted.end() && it->second.Is(sequence)) return;
    g_admitted[sequence] = sequence;
    if (!EngineReady() || sequence->IsA(UUISequence::StaticClass()) || !kismet::IsLevelKismet(sequence)) return;
    if (!loaderguard::Available()) {
        static bool logged = false;
        if (!logged) logged = true, Log("net: WARNING the loader has no MECoopLoaderEnter/Leave (older loader): no Kismet step is hooked");
        return;
    }
    HookCounts n;
    auto const& objects = static_cast<USequence*>(sequence)->SequenceObjects;
    HookWay(static_cast<USequence*>(sequence));
    for (unsigned k = 0; k < objects.Count(); ++k)
        if (USequenceObject* o = objects.GetData()[k]) HookClassOf(o, n);
    if (n.latent) Log("net: timed steps: %u more step classes hooked (%zu in all), first in %s", n.latent, g_latentVtables.size(), PathOf(sequence).c_str());
    if (n.passOnly)
        Log("net: the pass recorder: %u more step and event classes' updates and ends observed (%zu in all)", n.passOnly, g_passVtables.size());
    if (n.starts) Log("net: steps' starts: %u more step classes hooked (%zu in all)", n.starts, g_activatedVtables.size());
    if (n.spawns) Log("net: actor factories' spawns: %u more classes hooked (%zu in all), first in %s", n.spawns, g_spawnedVtables.size(), PathOf(sequence).c_str());
    if (n.events) Log("net: events' variables: %u more event classes' writes hooked (%zu in all)", n.events, g_setVarsVtables.size());
}

bool Cover(USequenceObject* object) {
    if (!object || !object->IsA(USequenceOp::StaticClass()) || object->IsA(USequence::StaticClass())) return true;
    void** vtable = *reinterpret_cast<void***>(object);
    bool slots = g_latentVtables.count(vtable) || g_passVtables.count(vtable);
    return slots && (object->IsA(USequenceEvent::StaticClass()) || g_activatedVtables.count(vtable));
}

bool Held(UObject* op) {
    auto it = g_latentRuns.find(static_cast<USequenceOp*>(op));
    return it != g_latentRuns.end() && it->second.finished && IsCurrentRun(it->second, it->first);
}

unsigned Routed() { return g_routes.rewrites; }
unsigned RoutedChanged() { return g_routes.changed; }

void LogStats() {
    Log("net events' variables: %zu classes hooked; our own blocked %u; of events written past the setters, %zu classes hooked, our own kept out %u, the host's of switched off ones %u", g_setVarsVtables.size(), g_eventVarStats.ownBlocked, g_directVtables.size(), g_eventVarStats.direct, g_eventVarStats.directOff);
    Log("net timed steps: %zu classes hooked; at the host's end: ours held then released %u, forced %u, native %u (held %u); "
        "outputs differed %u, inputs while held %u, released with their own outputs %u",
        g_latentVtables.size(), g_latentStats.released, g_latentStats.forced, g_latentStats.native, g_latentStats.held,
        g_latentStats.outputsDiffered, g_latentStats.inputsWhileHeld, g_latentStats.ownReleased);
}

void LogClasses() {
    auto base = reinterpret_cast<uintptr_t>(GetModuleHandleW(nullptr));
    std::map<void**, std::string> vtableClass;
    kismet::ForEachLoadedObject([&](USequenceObject* o) {
        vtableClass.emplace(*reinterpret_cast<void***>(o), kismet::ClassShortName(o));
        return true;
    });
    for (auto const& [vtable, original] : g_latentVtables)
        Log("net latent: %-40s vtable 0x%llx, UpdateOp 0x%llx, DeActivated 0x%llx", vtableClass.count(vtable) ? vtableClass[vtable].c_str() : "?",
            static_cast<unsigned long long>(reinterpret_cast<uintptr_t>(vtable) - base),
            static_cast<unsigned long long>(reinterpret_cast<uintptr_t>(original.update) - base),
            static_cast<unsigned long long>(reinterpret_cast<uintptr_t>(original.deActivated) - base));
    size_t held = 0;
    for (auto const& [op, run] : g_latentRuns) held += run.heldSinceMs ? 1 : 0;
    Log("net latent: %zu classes hooked, %zu of ours held", g_latentVtables.size(), held);
}

}
