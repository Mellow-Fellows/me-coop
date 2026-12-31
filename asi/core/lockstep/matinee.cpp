// Copyright © 2026 Konstantin Köppe and Dominik König (Mellow Fellows) and contributors (see CONTRIBUTORS)
// SPDX-License-Identifier: LicenseRef-MellowFellows-Noncommercial-1.0
// See LICENSE.md.
#include "core/lockstep/matinee.hpp"

#include <windows.h>

#include <algorithm>
#include <array>
#include <cfloat>
#include <cmath>
#include <cstdlib>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

#include "LESDK/Headers.hpp"
#include "core/base/objref.hpp"
#include "core/lockstep/record.hpp"
#include "game/engine_table.hpp"
#include "core/base/engine.hpp"
#include "core/base/loader_guard.hpp"
#include "core/base/log.hpp"
#include "core/base/counters.hpp"
#include "core/lockstep/conversation.hpp"
#include "core/lockstep/kismet.hpp"
#include "core/lockstep/lockstep.hpp"
#include "core/lockstep/picture_rule.hpp"
#include "core/lockstep/game.hpp"
#include "core/lockstep/recorder.hpp"
#include "core/lockstep/staged.hpp"
#include "core/lockstep/tick_rule.hpp"

using namespace mecoop;

namespace matinee {

namespace {

constexpr engine::Method kStepInterp = engine::kSync.stepInterp, kUpdateInterp = engine::kSync.updateInterp;
constexpr uintptr_t kInterpVtableRva = kStepInterp.vtable, kStepInterpRva = kStepInterp.function, kUpdateInterpRva = kUpdateInterp.function;
constexpr size_t kStepInterpSlot = kStepInterp.slot.Index(), kUpdateInterpSlot = kUpdateInterp.slot.Index();

using StepInterpFn = void (*)(USeqAct_Interp* op, float deltaTime, uint32_t preview);
using UpdateInterpFn = void (*)(USeqAct_Interp* op, float position, uint32_t preview, uint32_t jump);
constexpr int kNodeSkipped = 0x400;

uintptr_t g_base = 0;
void** g_vtable = nullptr;
StepInterpFn g_step = nullptr;
UpdateInterpFn g_updateInterp = nullptr;

struct Body {
    unsigned group = 0, track = 0;
    std::vector<float> keys;
    mecoop::ObjRef<AActor> actor;
    picturerule::Stand<std::array<float, 3>> stand;
    double placed = -1;
    double owed = 0;
};

struct Track {
    mecoop::ObjRef<> self;
    int activation = -1;
    bool done = false;
    bool skipped = false;
    bool voElements = false;
    float control = 0, picture = 0;
    float updateFrom = 0;
    tickrule::HostTicks host;
    bool replayLogged = false;
    int64_t controlLoops = 0, pictureLoops = 0;
    bool reverse = false;
    bool dry = false;
    mecoop::ObjRef<> level;
    bool outside = false;
    bool taken = false;
    bool takenLogged = false;
    bool waited = false;
    std::vector<Body> bodies;
    std::vector<float> keys;
    double stopped = -1;
    std::string path;
    uint32_t steps = 0, corrections = 0, holds = 0, jumps = 0, foreign = 0, natives = 0, restartsSkipped = 0;
};
std::unordered_map<UObject*, Track> g_tracks;

struct Control {
    USeqAct_Interp* op = nullptr;
    Track* track = nullptr;
    float before = 0;
    bool stepped = false, jumped = false, ended = false;
    float jumpTo = 0;
    int wraps = 0;
};
Control* g_control = nullptr;
USeqAct_Interp* g_picture = nullptr;

Stats g_counts;
unsigned g_hostLines = 0;
unsigned g_dryLines = 0;
unsigned g_waitLines = 0;

bool WriteSlot(void** slot, void* fn) {
    DWORD old;
    if (!VirtualProtect(slot, sizeof(void*), PAGE_READWRITE, &old)) return false;
    *slot = fn;
    VirtualProtect(slot, sizeof(void*), old, &old);
    return true;
}

bool Splits(USeqAct_Interp* op) {
    return op->InterpData && op->InterpData->InterpLength > 0;
}

void OwesNothing(Track& t) {
    t.stopped = -1;
    for (Body& b : t.bodies) b.owed = 0, b.placed = -1;
    staged::RunOver(t.self.Raw());
}

void Level(Track& t, USeqAct_Interp* op, float position) {
    OwesNothing(t);
    t.control = t.picture = position;
    t.controlLoops = t.pictureLoops = 0;
    t.reverse = op->bReversePlayback;
}

bool Current(Track const& t, USeqAct_Interp* op) {
    return t.self.Is(op) && t.activation == op->ActivateCount;
}

bool HasVOElements(USeqAct_Interp* op) {
    for (unsigned g = 0; g < op->GroupInst.Count(); ++g) {
        UInterpGroupInst* inst = op->GroupInst.GetData()[g];
        UInterpGroup* group = inst ? inst->Group : nullptr;
        if (!group) continue;
        for (unsigned k = 0; k < group->InterpTracks.Count() && k < inst->TrackInst.Count(); ++k)
            if (UInterpTrack* track = group->InterpTracks.GetData()[k]; track && track->IsA(UBioEvtSysTrackVOElements::StaticClass())) return true;
    }
    return false;
}

void FindBodies(USeqAct_Interp* op, Track& t) {
    for (unsigned g = 0; g < op->GroupInst.Count(); ++g) {
        UInterpGroupInst* inst = op->GroupInst.GetData()[g];
        UInterpGroup* group = inst ? inst->Group : nullptr;
        if (!group) continue;
        std::vector<float> keys;
        size_t const first = t.bodies.size();
        for (unsigned k = 0; k < group->InterpTracks.Count() && k < inst->TrackInst.Count(); ++k) {
            UInterpTrack* track = group->InterpTracks.GetData()[k];
            bool const gestures = track && track->IsA(UBioEvtSysTrackGesture::StaticClass());
            if (!gestures && !(track && track->IsA(UBioEvtSysTrackSetFacing::StaticClass()))) continue;
            for (FBioTrackKey const& key : static_cast<UBioInterpTrack*>(track)->m_aTrackKeys) keys.push_back(key.fTime);
            if (gestures) t.bodies.push_back({.group = g, .track = k});
        }
        if (t.bodies.size() == first) continue;
        for (size_t i = first; i < t.bodies.size(); ++i) t.bodies[i].keys = keys;
        t.keys.insert(t.keys.end(), keys.begin(), keys.end());
    }
}

UObject* LevelOf(UObject* op) {
    for (UObject* o = op ? op->Outer : nullptr; o; o = o->Outer)
        if (o->IsA(ULevel::StaticClass())) return o;
    return nullptr;
}

Track& TrackOf(USeqAct_Interp* op) {
    Track& t = g_tracks[op];
    if (!Current(t, op)) {
        staged::RunOver(op);
        t = Track{};
        t.self = op, t.activation = op->ActivateCount;
        t.path = kismet::PathOf(op), t.voElements = HasVOElements(op);
        FindBodies(op, t);
        t.level = LevelOf(op);
        Level(t, op, op->Position);
        t.host.Begin(op->Position);
    }
    return t;
}

void AttachedLevels(USequence* root, std::vector<UObject*>& levels) {
    levels.clear();
    if (!root) return;
    if (UObject* level = LevelOf(root)) levels.push_back(level);
    for (unsigned k = 0; k < root->NestedSequences.Count(); ++k)
        if (UObject* level = LevelOf(root->NestedSequences.GetData()[k]);
            level && std::find(levels.begin(), levels.end(), level) == levels.end())
            levels.push_back(level);
}

bool InWorld(Track const& t, std::vector<UObject*> const& attached) {
    if (!t.level.Kept()) return true;
    return t.level.Held() && std::find(attached.begin(), attached.end(), t.level.Raw()) != attached.end();
}

std::vector<USequence*> g_hostNested;
std::vector<UObject*> g_hostLevels;

bool HostHas(UObject* level) {
    return std::find(g_hostLevels.begin(), g_hostLevels.end(), level) != g_hostLevels.end();
}

bool UnderReference(UObject* op) {
    for (UObject* o = op->Outer; o && !o->IsA(ULevel::StaticClass()); o = o->Outer)
        if (o->IsA(USequenceReference::StaticClass())) return true;
    return false;
}

void HostsLevels(USequence* root, std::vector<USequence*> const& hosts) {
    if (hosts == g_hostNested) return;
    std::vector<UObject*> now;
    auto const add = [&](UObject* level) {
        if (level && std::find(now.begin(), now.end(), level) == now.end()) now.push_back(level);
    };
    add(LevelOf(root));
    for (USequence* s : hosts) add(LevelOf(s));
    for (auto& [op, t] : g_tracks) {
        if (!t.level.Held() || !t.self.Held()) continue;
        UObject* const level = t.level.Raw();
        bool const named = std::find(now.begin(), now.end(), level) != now.end();
        if (named) t.taken = t.takenLogged = false;
        else if (HostHas(level) && !UnderReference(op)) t.taken = true;
    }
    g_hostNested = hosts, g_hostLevels = std::move(now);
}

void HostsDryRun(USeqAct_Interp* op, Track const& t) {
    op->m_bBioIsUnderLoadingScreen = t.dry;
}

double Progress(float position, int64_t loops, float length, bool reverse) {
    return static_cast<double>(loops) * length + (reverse ? static_cast<double>(length) - position : position);
}

unsigned g_trackDepth = 0;
TrackWork g_trackWork;

class InTrack {
public:
    explicit InTrack(USeqAct_Interp* op) : on_(SplitOnPlayerTwo(op)) {
        if (!on_) return;
        outer_ = std::exchange(g_trackWork, TrackWork{op, rec::ScriptDepth()});
        ++g_trackDepth;
    }
    ~InTrack() {
        if (on_) --g_trackDepth, g_trackWork = outer_;
    }
    InTrack(InTrack const&) = delete;
    InTrack& operator=(InTrack const&) = delete;

private:
    bool on_;
    TrackWork outer_;
};

void NativeStep(USeqAct_Interp* op, float deltaTime, uint32_t preview) {
    InTrack work(op);
    g_step(op, deltaTime, preview);
}

struct Kept {
    std::vector<uint8_t> impulses;
    bool aborted = false, skipToEnd = false;
    AWorldInfo* world = nullptr;
    float dilation = 1;
    net::InputKept input;
};

Kept Keep(USeqAct_Interp* op) {
    Kept k;
    auto& links = op->OutputLinks;
    k.impulses.resize(links.Count());
    for (unsigned i = 0; i < links.Count(); ++i) k.impulses[i] = links.GetData()[i].bHasImpulse;
    k.aborted = op->bAborted, k.skipToEnd = op->m_bBioSkipToEnd;
    APlayerController* pc = LocalPlayerController();
    if ((k.world = pc ? pc->WorldInfo : nullptr)) k.dilation = k.world->TimeDilation;
    k.input = net::KeepInput();
    return k;
}

void PutBack(USeqAct_Interp* op, Kept const& k) {
    auto& links = op->OutputLinks;
    for (unsigned i = 0; i < links.Count() && i < k.impulses.size(); ++i) links.GetData()[i].bHasImpulse = k.impulses[i];
    op->bAborted = k.aborted, op->m_bBioSkipToEnd = k.skipToEnd;
    if (k.world && k.world->TimeDilation != k.dilation) k.world->TimeDilation = k.dilation;
    net::PutBackInput(k.input);
}

void PictureStep(USeqAct_Interp* op, float deltaTime) {
    Kept k = Keep(op);
    USeqAct_Interp* const outer = std::exchange(g_picture, op);
    NativeStep(op, deltaTime, 0);
    g_picture = outer;
    PutBack(op, k);
    ++g_counts.pictureSteps;
}

void PictureJump(USeqAct_Interp* op, float to, bool jump = true) {
    Kept k = Keep(op);
    USeqAct_Interp* const outer = std::exchange(g_picture, op);
    {
        InTrack work(op);
        g_updateInterp(op, to, 0, jump ? 1 : 0);
    }
    g_picture = outer;
    PutBack(op, k);
    ++(jump ? g_counts.jumps : g_counts.pictureSteps);
}

void SkippedNodeRule(USeqAct_Interp* op, Track& t) {
    if (!t.voElements || RunsDry(op)) return;
    UBioConversation* const conversation = ::conversation::Running();
    if (!conversation || !(conversation->m_nNodeStateFlags & kNodeSkipped)) return;
    t.skipped = true;
    if (engine::kSync.skippedNodeRunsToEnd ? op->m_bBioSkipToEnd : op->bAborted) return;
    if (engine::kSync.skippedNodeRunsToEnd) op->m_bBioSkipToEnd = 1;
    else op->bAborted = 1;
    static unsigned lines = 0;
    uint8_t world = 0;
    uint32_t pass = 0, items = 0;
    bool const replayed = lockstep::ReplayPlace(&world, &pass, &items);
    if (lines++ < 20) Log("matinee: %s %s: its conversation's node was skipped (flags 0x%x%s%s)", t.path.c_str(),
                          engine::kSync.skippedNodeRunsToEnd ? "goes to its end" : "aborted", conversation->m_nNodeStateFlags,
                          replayed ? ", in the host's pass " : "", replayed ? std::to_string(pass).c_str() : "");
}

void ControlStep(Control& c, float deltaTime, uint32_t preview) {
    USeqAct_Interp* op = c.op;
    if (!op->bIsPlaying || op->bPaused || !op->InterpData) return NativeStep(op, deltaTime, preview);
    if (op->bClientSideOnly && op->bSkipUpdateIfNotVisible) {
        NativeStep(op, deltaTime, preview);
        Level(*c.track, op, op->Position);
        c.before = op->Position, c.stepped = true;
        return;
    }
    float position = op->Position;
    if (position != c.before && !c.jumped) c.jumped = true, c.jumpTo = position;
    float length = op->InterpData->InterpLength;
    int wraps = 0;
    bool ended = false;
    float n = picturerule::Advance(position, deltaTime, op->PlayRate, length, op->bReversePlayback, op->bLooping, &wraps, &ended);
    c.stepped = true;
    ++g_counts.controlSteps;
    Track& t = *c.track;
    if (ended) {
        op->Position = c.jumped ? c.jumpTo : t.picture;
        PictureStep(op, (length + std::fabs(op->Position) + 1) / op->PlayRate);
        c.ended = true;
        SkippedNodeRule(op, t);
        return;
    }
    op->Position = n;
    c.wraps += wraps;
    SkippedNodeRule(op, t);
}

constexpr uintptr_t kRestartCallReturnRva = engine::kSync.restartJumpReturn;
constexpr uintptr_t kPlayJumpReturnRva = engine::kSync.playJumpReturn;
constexpr uintptr_t kRestartPlayReturnRva = engine::kSync.restartPlayReturn;

bool OwnRestartJump(USeqAct_Interp* op, uintptr_t caller) {
    if (caller != kRestartCallReturnRva && caller != kPlayJumpReturnRva) return false;
    auto it = g_tracks.find(op);
    if (it == g_tracks.end() || !Current(it->second, op) || !lockstep::Driven()) return false;
    if (caller == kPlayJumpReturnRva) {
        void* frames[6];
        uintptr_t const exe = reinterpret_cast<uintptr_t>(GetModuleHandleW(nullptr));
        USHORT const n = RtlCaptureStackBackTrace(0, 6, frames, nullptr);
        USHORT play = 0;
        while (play < n && reinterpret_cast<uintptr_t>(frames[play]) - exe != kPlayJumpReturnRva) ++play;
        if (play + 1 >= n || reinterpret_cast<uintptr_t>(frames[play + 1]) - exe != kRestartPlayReturnRva) return false;
    }
    if (it->second.restartsSkipped++ == 0)
        Log("matinee: B's own loading screen's restart of %s skipped (its %s): the host's comes as its item", it->second.path.c_str(),
            caller == kRestartCallReturnRva ? "jump to the start" : "play's rewind");
    return true;
}

void UpdateInterpHook(USeqAct_Interp* op, float position, uint32_t preview, uint32_t jump) {
    loaderguard::Frame frame;
    uintptr_t const caller = reinterpret_cast<uintptr_t>(__builtin_return_address(0)) - reinterpret_cast<uintptr_t>(GetModuleHandleW(nullptr));
    if (OwnRestartJump(op, caller)) return;
    if (jump && !g_picture && !g_control && lockstep::Driven() && !lockstep::InUnit() && kismet::IsLevelKismet(op)) {
        static unsigned lines = 0;
        if (lines++ < 40)
            Log("matinee: %s jumps from %.4f to %.4f outside the host's passes (caller rva 0x%llx, playing %d)", kismet::PathOf(op).c_str(), op->Position, position,
                static_cast<unsigned long long>(caller), op->bIsPlaying ? 1 : 0);
    }
    g_updateInterp(op, position, preview, jump);
    if (caller == kRestartCallReturnRva) rec::OnMatineeRestart(op);
    if (g_control && g_control->op == op && g_picture != op) g_control->jumped = true, g_control->jumpTo = op->Position;
}

void StepHook(USeqAct_Interp* op, float deltaTime, uint32_t preview) {
    loaderguard::Frame frame;
    if (g_control && g_control->op == op) return ControlStep(*g_control, deltaTime, preview);
    NativeStep(op, deltaTime, preview);
    if (g_picture == op) return;
    if (auto it = g_tracks.find(op); it != g_tracks.end() && Current(it->second, op))
        Level(it->second, op, op->Position), ++it->second.natives, ++g_counts.natives;
}

struct Hurried {
    mecoop::ObjRef<USkeletalMeshComponent> mesh;
    float was = 1, now = 1;
    int tick = 0;
    double owed = 0;
};
std::vector<Hurried> g_hurried;
uint64_t g_passesOf = 1;
unsigned g_walkLines = 0;

USkeletalMeshComponent* MeshOf(AActor* actor) {
    if (!actor) return nullptr;
    if (actor->IsA(APawn::StaticClass())) return static_cast<APawn*>(actor)->Mesh;
    if (actor->IsA(ASkeletalMeshActor::StaticClass())) return static_cast<ASkeletalMeshActor*>(actor)->SkeletalMeshComponent;
    return nullptr;
}

void ActorsOf(USeqAct_Interp* op, Track& t) {
    for (Body& b : t.bodies) {
        UInterpGroupInst* group = b.group < op->GroupInst.Count() ? op->GroupInst.GetData()[b.group] : nullptr;
        UInterpTrackInst* inst = group && b.track < group->TrackInst.Count() ? group->TrackInst.GetData()[b.track] : nullptr;
        AActor* const actor = inst && inst->IsA(UBioEvtSysTrackGestureInst::StaticClass()) ? storygame::GesturesOf(inst) : nullptr;
        if (!b.actor.Is(actor)) b.actor = actor, b.owed = 0, b.placed = -1, b.stand = {};
    }
}

void LookAtBodies(Track& t) {
    for (Body& b : t.bodies) {
        AActor* const actor = b.actor.Get();
        if (!actor) continue;
        FVector const& at = actor->Location;
        USkeletalMeshComponent const* const mesh = MeshOf(actor);
        if (b.stand.Placed({at.X, at.Y, at.Z}, g_passesOf, mesh && picturerule::MovesActor(static_cast<int>(mesh->RootMotionMode)))) {
            auto* op = static_cast<USeqAct_Interp*>(t.self.Held());
            if (op && op->InterpData) b.placed = Progress(t.control, t.controlLoops, op->InterpData->InterpLength, t.reverse);
        }
    }
}

void HurryBodies(float deltaSeconds) {
    if (!(deltaSeconds > 0)) return;
    for (auto& [op, t] : g_tracks)
        for (Body& b : t.bodies) {
            if (b.owed == 0) continue;
            USkeletalMeshComponent* const mesh = MeshOf(b.actor.Get());
            if (!mesh) {
                b.owed = 0;
                continue;
            }
            auto it = std::find_if(g_hurried.begin(), g_hurried.end(), [&](Hurried const& h) { return h.mesh.Is(mesh); });
            if (it == g_hurried.end()) g_hurried.push_back({mesh, mesh->GlobalAnimRateScale, 1, mesh->TickTag, b.owed});
            else it->owed = std::max(it->owed, b.owed);
        }
    for (Hurried& h : g_hurried) {
        USkeletalMeshComponent* const mesh = h.mesh.Raw();
        h.now = static_cast<float>(h.was * picturerule::Scale(h.owed, deltaSeconds));
        mesh->GlobalAnimRateScale = h.now;
    }
}

void PayBodies() {
    for (Hurried& h : g_hurried) {
        USkeletalMeshComponent* const mesh = h.mesh.Held();
        if (!mesh) continue;
        if (mesh->GlobalAnimRateScale == h.now) mesh->GlobalAnimRateScale = h.was;
        if (mesh->TickTag == h.tick) continue;
        for (auto& [op, t] : g_tracks)
            for (Body& b : t.bodies) {
                if (b.owed == 0 || MeshOf(b.actor.Get()) != mesh) continue;
                counters::Add("matinee: a body's animation caught up with the picture:", t.path);
                if (b.owed >= 0.1 && g_walkLines++ < 40)
                    Log("matinee: %s: %s's animation caught up %.3f s with the picture (at %.4f)", t.path.c_str(), kismet::PathOf(b.actor.Raw()).c_str(), b.owed, t.picture);
                b.owed = 0;
            }
    }
    g_hurried.clear();
}

void StepPicture(USeqAct_Interp* op, Track& t, float deltaSeconds) {
    HostsDryRun(op, t);
    float length = op->InterpData->InterpLength, rate = op->PlayRate;
    bool reverse = op->bReversePlayback, looping = op->bLooping;
    if (op->Position != t.picture || reverse != t.reverse) {
        ++t.foreign, ++g_counts.foreign;
        if (t.foreign <= 3)
            Log("matinee: %s moved outside its control and picture (%.3f, ours %.3f): back to the control's %.3f", t.path.c_str(), op->Position,
                t.picture, t.control);
        PictureJump(op, t.control);
        Level(t, op, op->Position);
        return;
    }
    if (!(rate > 0)) {
        if (t.picture != t.control) PictureJump(op, t.control, t.pictureLoops != t.controlLoops);
        Level(t, op, op->Position);
        return;
    }
    float arg = 0;
    int wraps = 0;
    bool ended = false, corrected = false, held = false;
    double const from = Progress(t.picture, t.pictureLoops, length, reverse), own = from + static_cast<double>(deltaSeconds * rate);
    double const loop = looping ? length : 0;
    bool const walks = !t.bodies.empty() && !reverse && !RunsDry(op);
    double const stop = walks ? picturerule::StopBefore(from, own, Progress(t.control, t.controlLoops, length, reverse), t.stopped, t.keys, loop) : -1;
    if (stop >= 0) t.stopped = stop;
    if (!looping) {
        float hold = reverse ? FLT_MIN : std::nextafter(length, 0.0f);
        if (stop >= 0) hold = std::min(hold, std::nextafter(static_cast<float>(stop), 0.0f));
        double d = static_cast<double>(deltaSeconds * rate);
        double target = reverse ? t.picture - d : t.picture + d;
        if (reverse ? t.control < target : t.control > target) target = t.control, corrected = true;
        if (reverse ? target < hold : target > hold) target = hold, held = true;
        double step = reverse ? t.picture - target : target - t.picture;
        if (step <= 0) {
            if (held) ++t.holds, ++g_counts.holds;
            return;
        }
        arg = static_cast<float>(step / rate);
        while (arg > 0) {
            float n = picturerule::Advance(t.picture, arg, rate, length, reverse, false, &wraps, &ended);
            if (!ended && (reverse ? n >= hold : n <= hold)) break;
            arg = std::nextafter(arg, 0.0f);
        }
        if (!(arg > 0)) return;
    } else {
        double c = Progress(t.control, t.controlLoops, length, reverse), want = own;
        if (c > want) want = c, corrected = true;
        if (stop >= 0) want = stop;
        arg = static_cast<float>((want - from) / rate);
        while (arg > 0) {
            float n = picturerule::Advance(t.picture, arg, rate, length, reverse, true, &wraps, &ended);
            if (stop < 0 || Progress(n, t.pictureLoops + wraps, length, reverse) < stop) break;
            arg = std::nextafter(arg, 0.0f);
        }
        if (!(arg > 0)) return;
    }
    PictureStep(op, arg);
    ++t.steps;
    if (corrected) ++t.corrections, ++g_counts.corrections;
    t.picture = op->Position, t.pictureLoops += wraps;
    if (walks) {
        double const to = Progress(t.picture, t.pictureLoops, length, reverse);
        ActorsOf(op, t);
        for (Body& b : t.bodies) {
            bool const passed = picturerule::FirstKey(from, to, b.keys, loop) >= 0;
            if (corrected) b.owed = picturerule::Owed(b.owed, from, stop >= 0 ? to : std::max(to, own), b.placed, rate, deltaSeconds, passed);
            else if (passed || b.placed >= 0) b.owed = 0;
        }
    }
    for (Body& b : t.bodies) b.placed = -1;
    int64_t level = std::min(t.pictureLoops, t.controlLoops);
    t.pictureLoops -= level, t.controlLoops -= level;
    if (t.stopped >= 0) t.stopped -= static_cast<double>(level) * length;
    if (level) staged::Rebase(op, static_cast<double>(level) * length);
}

}

bool RunsDry(UObject const* matinee) {
    auto const* op = static_cast<USeqAct_Interp const*>(matinee);
    return op->m_bBioIsUnderLoadingScreen && op->bBioDryRunRequired;
}

Track* TakenRun(USeqAct_Interp* op) {
    auto const it = g_tracks.find(op);
    return it != g_tracks.end() && it->second.taken && Current(it->second, op) ? &it->second : nullptr;
}

bool SplitOnPlayerTwo(UObject* o) {
    if (!o || !o->IsA(USeqAct_Interp::StaticClass()) || !kismet::IsLevelKismet(o)) return false;
    return Splits(static_cast<USeqAct_Interp*>(o));
}

TrackWork const* InTrackWork() {
    return g_trackDepth ? &g_trackWork : nullptr;
}

uint32_t ControlUpdate(USequenceOp* o, float deltaTime, UpdateFn original) {
    auto* op = static_cast<USeqAct_Interp*>(o);
    if (Track* t = TakenRun(op)) {
        if (op->InterpData && !std::exchange(t->takenLogged, true))
            Log("matinee: %s: its level has left the host's world: no step of it from %.4f on", t->path.c_str(), t->control);
        t->updateFrom = op->Position = t->control;
        staged::RunOver(op);
        UInterpData* const data = std::exchange(op->InterpData, nullptr);
        uint32_t const done = original(o, deltaTime);
        op->InterpData = data;
        Level(*t, op, op->Position);
        t->done = done != 0;
        return done;
    }
    if (!SplitOnPlayerTwo(op)) {
        auto it = g_tracks.find(op);
        if (it == g_tracks.end() || !Current(it->second, op)) return original(o, deltaTime);
        op->Position = it->second.control;
        Log("matinee: %s isn't split any more (its data is gone or has no length): native from the control's position", it->second.path.c_str());
        g_tracks.erase(it);
        staged::RunOver(op);
        return original(o, deltaTime);
    }
    Track& t = TrackOf(op);
    HostsDryRun(op, t);
    float picture = op->Position;
    Control c;
    c.op = op, c.track = &t, c.before = t.control;
    t.updateFrom = t.control;
    op->Position = t.control;
    Control* outer = g_control;
    g_control = &c;
    uint32_t done = original(o, deltaTime);
    g_control = outer;
    HostsDryRun(op, t);
    float after = op->Position;
    t.done = done != 0;
    if (c.ended) {
        Level(t, op, after);
        ++g_counts.ends;
        return done;
    }
    if (!c.stepped && after != c.before) c.jumped = true, c.jumpTo = after;
    bool turned = op->bReversePlayback != t.reverse;
    bool halted = done || !op->bIsPlaying || op->bPaused;
    t.control = after, t.controlLoops += c.wraps;
    if (c.jumped) {
        t.picture = c.jumpTo, t.pictureLoops = 0, t.controlLoops = c.wraps, t.reverse = op->bReversePlayback;
        OwesNothing(t);
        ++t.jumps;
        op->Position = t.picture;
        if (!c.stepped && !op->bIsPlaying) t.host.Jump(after);
    } else if (halted || turned) {
        if (picture != t.control) {
            op->Position = picture;
            PictureJump(op, t.control);
            ++t.jumps;
        }
        Level(t, op, t.control);
        op->Position = t.control;
    } else {
        op->Position = picture;
    }
    staged::Control(op, Progress(t.control, t.controlLoops, op->InterpData->InterpLength, t.reverse));
    return done;
}

USeqAct_Interp* g_stepping = nullptr;

void StepPictures(float deltaSeconds, UObject* root) {
    PayBodies();
    if (g_tracks.empty()) return;
    for (auto& [op, t] : g_tracks) LookAtBodies(t);
    ++g_passesOf;
    staged::At last;
    lockstep::ReplayedPass(&last.world, &last.pass);
    staged::Pictures(last);
    static std::vector<UObject*> attached;
    AttachedLevels(static_cast<USequence*>(root), attached);
    for (auto it = g_tracks.begin(); it != g_tracks.end();) {
        auto* op = static_cast<USeqAct_Interp*>(it->first);
        Track& t = it->second;
        if (!t.self.Held()) {
            staged::RunOver(it->first);
            it = g_tracks.erase(it);
            continue;
        }
        t.outside = t.taken || !InWorld(t, attached);
        if (t.outside) {
            staged::RunOver(op);
            if (!t.waited && t.level.Held() && op->bActive && op->bIsPlaying && !op->bPaused) {
                t.waited = true;
                if (g_waitLines++ < 20) Log("matinee: %s: its level's Kismet isn't in the world: its picture waits (as the game's own update)", t.path.c_str());
            }
            ++it;
            continue;
        }
        if (op->bActive && op->bIsPlaying && !op->bPaused && !t.done && Splits(op) && Current(t, op)) {
            g_stepping = op;
            staged::BeforePicture();
            StepPicture(op, t, deltaSeconds);
            float const length = op->InterpData->InterpLength;
            staged::AfterPicture(op, Progress(t.picture, t.pictureLoops, length, t.reverse), Progress(t.control, t.controlLoops, length, t.reverse));
            g_stepping = nullptr;
        } else if (!op->bPaused) {
            OwesNothing(t);
        }
        ++it;
    }
    HurryBodies(deltaSeconds);
}

void FrameEnd() {
    if (!g_hurried.empty()) PayBodies();
}

UObject* InPicture() {
    return g_picture;
}

bool Split(UObject* op) {
    auto it = op ? g_tracks.find(op) : g_tracks.end();
    return it != g_tracks.end() && Current(it->second, static_cast<USeqAct_Interp*>(op));
}

bool AbortIsOurs(UObject* op) {
    return SplitOnPlayerTwo(op) && !(Split(op) && g_tracks.at(op).skipped);
}

float ControlPosition(UObject* op, float native) {
    auto it = g_tracks.find(op);
    auto* m = static_cast<USeqAct_Interp*>(op);
    return it == g_tracks.end() || !Current(it->second, m) ? native : it->second.control;
}

double PictureAhead(UObject* op) {
    auto it = g_tracks.find(op);
    auto* m = static_cast<USeqAct_Interp*>(op);
    if (it == g_tracks.end() || it->second.outside || !Current(it->second, m) || !m->InterpData) return 0;
    Track const& t = it->second;
    float const length = m->InterpData->InterpLength;
    return Progress(t.picture, t.pictureLoops, length, t.reverse) - Progress(t.control, t.controlLoops, length, t.reverse);
}

bool ControlDry(UObject* op) {
    auto* m = static_cast<USeqAct_Interp*>(op);
    if (!m->bActive || !Splits(m)) return false;
    auto it = g_tracks.find(op);
    return it == g_tracks.end() || !Current(it->second, m) ? RunsDry(m) : it->second.dry;
}

void LogForCrash() {
    if (g_stepping) Log("CRASH: stepping a matinee's picture: 0x%llx", reinterpret_cast<unsigned long long>(g_stepping));
    else Log("CRASH: no matinee's picture being stepped (%zu tracked)", g_tracks.size());
}

constexpr engine::Method kFindInterpMoveTrack = engine::kSync.findInterpMoveTrack, kPerformPhysics = engine::kSync.performPhysics;
constexpr size_t kFindInterpMoveTrackSlot = kFindInterpMoveTrack.slot.Index(), kPerformPhysicsSlot = kPerformPhysics.slot.Index();
constexpr uintptr_t kActorFindInterpMoveTrackRva = kFindInterpMoveTrack.function, kActorPerformPhysicsRva = kPerformPhysics.function;
constexpr unsigned char kPhysInterpolating = 7;
using FindInterpMoveTrackFn = uint32_t (*)(AActor* actor, UObject** track, UObject** inst, USeqAct_Interp** seq);
using PerformPhysicsFn = void (*)(AActor* actor, float deltaSeconds);

float g_unitDelta = 0;
bool g_unitBetweenPasses = false;
unsigned g_replayLines = 0, g_slotWarned = 0, g_pawnLines = 0;

bool LooksAtAnother(UObject* track) {
    if (!track || !track->IsA(UInterpTrackMove::StaticClass())) return false;
    constexpr unsigned char kLookAtGroup = 1;
    auto* move = static_cast<UInterpTrackMove*>(track);
    return (move->RotMode == kLookAtGroup && move->LookAtGroupName != SFXName()) || storygame::LooksByItsGroup(move);
}

void ReplayHostTick(USeqAct_Interp* op, Track& t) {
    if (op->bLooping && op->bNoResetOnRewind) {
        Log("matinee: WARNING %s loops with bNoResetOnRewind: its movers aren't replayed at its deactivation", t.path.c_str());
        net::Diverged("a looping matinee with bNoResetOnRewind deactivated here: its movers' rest isn't the host's");
        return;
    }
    float const keep = op->Position;
    for (unsigned i = 0; i < op->LatentActors.Count(); ++i) {
        AActor* a = op->LatentActors.GetData()[i];
        if (!a || a->bDeleteMe || a->Physics != kPhysInterpolating) continue;
        if (!a->IsA(AInterpActor::StaticClass())) {
            if (g_pawnLines++ < 10) Log("matinee: %s's mover %s isn't an InterpActor: not replayed at its deactivation", t.path.c_str(), FullName(a).c_str());
            continue;
        }
        void** vtable = *reinterpret_cast<void***>(a);
        if (reinterpret_cast<uintptr_t>(vtable[kFindInterpMoveTrackSlot]) != g_base + kActorFindInterpMoveTrackRva ||
            reinterpret_cast<uintptr_t>(vtable[kPerformPhysicsSlot]) != g_base + kActorPerformPhysicsRva) {
            if (g_slotWarned++ < 5)
                Log("matinee: WARNING %s's vtable doesn't hold the supported build's FindInterpMoveTrack/performPhysics: not replayed", FullName(a).c_str());
            continue;
        }
        UObject *track = nullptr, *inst = nullptr;
        USeqAct_Interp* seq = nullptr;
        if (!reinterpret_cast<FindInterpMoveTrackFn>(vtable[kFindInterpMoveTrackSlot])(a, &track, &inst, &seq) || seq != op) continue;
        FVector const before = a->Location, velocity = a->Velocity, angular = a->AngularVelocity;
        bool const moving = a->bIsMoving;
        tickrule::Replay const replay = tickrule::ForMover(t.host, LooksAtAnother(track), g_unitBetweenPasses);
        auto const tick = [&](float position) {
            op->Position = position;
            reinterpret_cast<PerformPhysicsFn>(vtable[kPerformPhysicsSlot])(a, g_unitDelta);
        };
        auto const settle = [&] { a->Velocity = velocity, a->AngularVelocity = angular, a->bIsMoving = moving; };
        if (replay.before) tick(t.host.before), settle();
        if (replay.last) tick(t.host.last);
        op->Position = keep;
        settle();
        if (replay.last && !t.replayLogged && g_replayLines++ < 40)
            Log("matinee: %s deactivates: its mover %s replayed at the host's last tick (%.4f%s): (%.1f, %.1f, %.1f) -> (%.1f, %.1f, %.1f)",
                t.path.c_str(), kismet::PathOf(a).c_str(), t.host.last, g_unitBetweenPasses ? ", in a sub-pass between passes, at the pass's start: exact for a conversation's end, not proven for its other callers" : "",
                before.X, before.Y, before.Z, a->Location.X, a->Location.Y, a->Location.Z);
    }
    t.replayLogged = true;
}

void BeginUnit(float hostLastDelta, USequence* root, std::vector<USequence*> const& hosts) {
    HostsLevels(root, hosts);
    g_unitDelta = hostLastDelta, g_unitBetweenPasses = false;
    for (auto& [op, t] : g_tracks) t.host.Unit(t.control), LookAtBodies(t);
}

void BetweenPasses() {
    g_unitBetweenPasses = true;
}

bool BeforeDeActivated(UObject* o) {
    if (!o->IsA(USeqAct_Interp::StaticClass())) return true;
    auto* op = static_cast<USeqAct_Interp*>(o);
    if (TakenRun(op)) return false;
    auto it = g_tracks.find(op);
    if (it == g_tracks.end() || !Current(it->second, op) || !Splits(op)) return true;
    ReplayHostTick(op, it->second);
    return true;
}

struct Spared {
    USequence* sequence;
    unsigned at;
    USequenceObject* op;
};
std::vector<Spared> g_spared;

void BeforeLevelLeaves(UObject* level) {
    AfterLevelLeft();
    if (!level || g_hostLevels.empty() || HostHas(level)) return;
    for (auto& [o, t] : g_tracks) {
        if (!t.self.Held() || !t.level.Is(level) || t.taken) continue;
        auto* op = static_cast<USeqAct_Interp*>(o);
        USequence* const parent = op->ParentSequence;
        if (!parent || !op->bIsPlaying || !Current(t, op) || UnderReference(op)) continue;
        auto& objects = parent->SequenceObjects;
        for (unsigned k = 0; k < objects.Count(); ++k)
            if (objects.GetData()[k] == op) {
                objects.GetData()[k] = nullptr;
                g_spared.push_back({parent, k, op});
                Log("matinee: %s: begun after its level left the host's world: keeps its data as its level leaves ours (at %.4f)", t.path.c_str(), t.control);
            }
    }
}

void AfterLevelLeft() {
    for (Spared const& s : g_spared) s.sequence->SequenceObjects.GetData()[s.at] = s.op;
    g_spared.clear();
}

void Reset(char const* why) {
    if (!g_tracks.empty())
        Log("matinee: %zu pictures are their matinees' own again (%s): %llu control steps, %llu picture steps (%llu corrections, %llu held, "
            "%llu jumps, %llu moved outside, %llu native, %llu ends)",
            g_tracks.size(), why, static_cast<unsigned long long>(g_counts.controlSteps), static_cast<unsigned long long>(g_counts.pictureSteps),
            static_cast<unsigned long long>(g_counts.corrections), static_cast<unsigned long long>(g_counts.holds),
            static_cast<unsigned long long>(g_counts.jumps), static_cast<unsigned long long>(g_counts.foreign),
            static_cast<unsigned long long>(g_counts.natives), static_cast<unsigned long long>(g_counts.ends));
    PayBodies();
    g_tracks.clear(), g_hostNested.clear(), g_hostLevels.clear();
    staged::Reset();
    g_counts = {}, g_walkLines = 0, g_hostLines = 0, g_dryLines = 0, g_waitLines = 0;
}

bool ForceEnd(UObject* o) {
    auto* op = static_cast<USeqAct_Interp*>(o);
    auto it = g_tracks.find(op);
    if (it == g_tracks.end() || !Current(it->second, op) || !Splits(op)) return false;
    Track& t = it->second;
    if (op->Position != t.updateFrom) PictureJump(op, t.updateFrom);
    Level(t, op, op->Position);
    return true;
}

void ApplyHost(UObject* o, float position, uint8_t flags, uint32_t pass, bool inPass) {
    auto* op = static_cast<USeqAct_Interp*>(o);
    bool playing = flags & record::kMatineePlaying, paused = flags & record::kMatineePaused, reverse = flags & record::kMatineeReverse;
    bool bits = op->bIsPlaying != playing || op->bPaused != paused || op->bReversePlayback != reverse;
    if (bits) {
        Log("matinee: WARNING %s: the host's flags 0x%x %s pass %u, ours playing %d paused %d reverse %d (active %d, activated %d times, at %.4f of %.4f): the host's",
            kismet::PathOf(op).c_str(), flags, inPass ? "inside" : "before", pass, op->bIsPlaying ? 1 : 0, op->bPaused ? 1 : 0, op->bReversePlayback ? 1 : 0,
            op->bActive ? 1 : 0, op->ActivateCount, op->Position, op->InterpData ? op->InterpData->InterpLength : 0.f);
        net::Diverged("a matinee's play state differs from the host's at its item");
    }
    op->bIsPlaying = playing, op->bPaused = paused, op->bReversePlayback = reverse;
    bool const dry = flags & record::kMatineeDry;
    if (!Splits(op)) {
        op->Position = position, op->m_bBioIsUnderLoadingScreen = dry;
        return;
    }
    Track& t = TrackOf(op);
    bool const was = std::exchange(t.dry, dry);
    HostsDryRun(op, t);
    if (was != dry) {
        counters::Add(dry ? "matinee: dry as the host's:" : "matinee: dry no more, as the host's:", t.path);
        if (g_dryLines++ < 20)
            Log("matinee: %s: %s from %.4f %s pass %u, as the host's", t.path.c_str(), dry ? "its tracks wait for the loading movie's end" : "its tracks run", position,
                inPass ? "inside" : "before", pass);
    }
    if (t.control == position && !bits && (was == dry || t.picture == position)) return;
    counters::Add("matinee: the host's control applied, the picture jumps there:", t.path, "%.4f", position);
    if (g_hostLines++ < 20)
        Log("matinee: %s: the host's control %.4f %s pass %u (ours %.4f, picture %.4f): the picture jumps there", t.path.c_str(), position,
            inPass ? "inside" : "before", pass, t.control, t.picture);
    op->Position = t.picture;
    op->m_bBioIsUnderLoadingScreen = was || dry;
    PictureJump(op, position);
    HostsDryRun(op, t);
    Level(t, op, position);
    if (inPass) t.updateFrom = position, t.host.Jump(position);
}

Stats Totals() {
    return g_counts;
}

bool Install() {
    g_base = reinterpret_cast<uintptr_t>(GetModuleHandleW(nullptr));
    if (!loaderguard::Available())
        return Log("matinee: WARNING the loader has no MECoopLoaderEnter/Leave (older loader): matinees not split"), false;
    auto** vtable = reinterpret_cast<void**>(g_base + kInterpVtableRva);
    if (reinterpret_cast<uintptr_t>(vtable[kStepInterpSlot]) != g_base + kStepInterpRva ||
        reinterpret_cast<uintptr_t>(vtable[kUpdateInterpSlot]) != g_base + kUpdateInterpRva)
        return Log("matinee: WARNING SeqAct_Interp's two step slots aren't the supported build's StepInterp/UpdateInterp: matinees not split"), false;
    g_step = reinterpret_cast<StepInterpFn>(vtable[kStepInterpSlot]);
    g_updateInterp = reinterpret_cast<UpdateInterpFn>(vtable[kUpdateInterpSlot]);
    WriteSlot(&vtable[kStepInterpSlot], reinterpret_cast<void*>(&StepHook));
    WriteSlot(&vtable[kUpdateInterpSlot], reinterpret_cast<void*>(&UpdateInterpHook));
    g_vtable = vtable;
    Log("matinee: StepInterp and UpdateInterp hooked");
    return true;
}

void Uninstall() {
    if (g_vtable) {
        WriteSlot(&g_vtable[kStepInterpSlot], reinterpret_cast<void*>(g_step));
        WriteSlot(&g_vtable[kUpdateInterpSlot], reinterpret_cast<void*>(g_updateInterp));
    }
    g_vtable = nullptr;
    g_step = nullptr;
    PayBodies();
    g_tracks.clear(), g_hostNested.clear(), g_hostLevels.clear();
}

void Command(std::string const&  ) {
    Log("matinee: %zu pictures; %llu control steps, %llu picture steps (%llu corrections, %llu held, %llu jumps, %llu moved outside, %llu "
        "native, %llu ends)",
        g_tracks.size(), static_cast<unsigned long long>(g_counts.controlSteps), static_cast<unsigned long long>(g_counts.pictureSteps),
        static_cast<unsigned long long>(g_counts.corrections), static_cast<unsigned long long>(g_counts.holds),
        static_cast<unsigned long long>(g_counts.jumps), static_cast<unsigned long long>(g_counts.foreign),
        static_cast<unsigned long long>(g_counts.natives), static_cast<unsigned long long>(g_counts.ends));
    for (auto const& [o, t] : g_tracks) {
        auto* op = static_cast<USeqAct_Interp*>(o);
        if (!t.self.Held()) continue;
        Log("matinee:   %s: control %.4f (loops %lld), picture %.4f (loops %lld)%s%s%s; %u steps, %u corrections, %u held, %u jumps", t.path.c_str(),
            t.control, static_cast<long long>(t.controlLoops), t.picture, static_cast<long long>(t.pictureLoops),
            op->bIsPlaying ? "" : ", stopped", op->bLooping ? ", looping" : "", op->bReversePlayback ? ", reverse" : "", t.steps, t.corrections,
            t.holds, t.jumps);
    }
}

}
