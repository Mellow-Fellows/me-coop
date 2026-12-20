// Copyright © 2026 Konstantin Köppe and Dominik König (Mellow Fellows) and contributors (see CONTRIBUTORS)
// SPDX-License-Identifier: LicenseRef-MellowFellows-Noncommercial-1.0
// See LICENSE.md.
#include "matinee.hpp"

#include <windows.h>

#include <algorithm>
#include <cfloat>
#include <cmath>
#include <cstdlib>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

#include "LESDK/Headers.hpp"
#include "common/objref.hpp"
#include "common/record.hpp"
#include "common/engine.hpp"
#include "common/loader_guard.hpp"
#include "common/log.hpp"
#include "counters.hpp"
#include "kismet.hpp"
#include "lockstep.hpp"
#include "net.hpp"
#include "recorder.hpp"

using namespace mecoop;

namespace matinee {

namespace {

constexpr uintptr_t kInterpVtableRva = 0x10bec20, kStepInterpRva = 0x3eee60, kUpdateInterpRva = 0x3f1eb0;
constexpr size_t kStepInterpSlot = 0x498 / 8, kUpdateInterpSlot = 0x4a0 / 8;

using StepInterpFn = void (*)(USeqAct_Interp* op, float deltaTime, uint32_t preview);
using UpdateInterpFn = void (*)(USeqAct_Interp* op, float position, uint32_t preview, uint32_t jump);
constexpr int kNodeSkipped = 0x400;

uintptr_t g_base = 0;
void** g_vtable = nullptr;
StepInterpFn g_step = nullptr;
UpdateInterpFn g_updateInterp = nullptr;

struct Track {
    mecoop::ObjRef<> self;
    int activation = -1;
    bool voElements = false;
    float control = 0, picture = 0;
    float updateFrom = 0;
    float unitStart = 0;
    bool replayLogged = false;
    int64_t controlLoops = 0, pictureLoops = 0;
    bool reverse = false;
    mecoop::ObjRef<> level;
    bool waited = false;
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
unsigned g_waitLines = 0;

bool WriteSlot(void** slot, void* fn) {
    DWORD old;
    if (!VirtualProtect(slot, sizeof(void*), PAGE_READWRITE, &old)) return false;
    *slot = fn;
    VirtualProtect(slot, sizeof(void*), old, &old);
    return true;
}

bool Splits(USeqAct_Interp* op) {
    return op->InterpData && op->InterpData->InterpLength > 0 && op->PlayRate > 0;
}

void Level(Track& t, USeqAct_Interp* op, float position) {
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

UObject* LevelOf(UObject* op) {
    for (UObject* o = op ? op->Outer : nullptr; o; o = o->Outer)
        if (o->IsA(ULevel::StaticClass())) return o;
    return nullptr;
}

Track& TrackOf(USeqAct_Interp* op) {
    Track& t = g_tracks[op];
    if (!Current(t, op)) {
        t = Track{};
        t.self = op, t.activation = op->ActivateCount;
        t.path = kismet::PathOf(op), t.voElements = HasVOElements(op);
        t.level = LevelOf(op);
        Level(t, op, op->Position);
        t.unitStart = op->Position;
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

float Advance(float position, float deltaTime, float rate, float length, bool reverse, bool looping, int* wraps, bool* ended) {
    float d = deltaTime * rate;
    float n;
    *wraps = 0, *ended = false;
    if (!reverse) {
        n = d + position;
        if (n > length) {
            if (looping) {
                do n -= length, ++*wraps;
                while (n > length);
            } else {
                n = length, *ended = true;
            }
        }
    } else {
        n = position - d;
        if (!(n >= 0)) {
            if (looping) {
                do n += length, ++*wraps;
                while (n < 0);
            } else {
                n = 0, *ended = true;
            }
        }
    }
    return n;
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
    bool aborted = false;
    AWorldInfo* world = nullptr;
    float dilation = 1;
    net::InputKept input;
};

Kept Keep(USeqAct_Interp* op) {
    Kept k;
    auto& links = op->OutputLinks;
    k.impulses.resize(links.Count());
    for (unsigned i = 0; i < links.Count(); ++i) k.impulses[i] = links.GetData()[i].bHasImpulse;
    k.aborted = op->bAborted;
    APlayerController* pc = LocalPlayerController();
    if ((k.world = pc ? pc->WorldInfo : nullptr)) k.dilation = k.world->TimeDilation;
    k.input = net::KeepInput();
    return k;
}

void PutBack(USeqAct_Interp* op, Kept const& k) {
    auto& links = op->OutputLinks;
    for (unsigned i = 0; i < links.Count() && i < k.impulses.size(); ++i) links.GetData()[i].bHasImpulse = k.impulses[i];
    op->bAborted = k.aborted;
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

void PictureJump(USeqAct_Interp* op, float to) {
    Kept k = Keep(op);
    USeqAct_Interp* const outer = std::exchange(g_picture, op);
    {
        InTrack work(op);
        g_updateInterp(op, to, 0, 1);
    }
    g_picture = outer;
    PutBack(op, k);
    ++g_counts.jumps;
}

void AbortRule(USeqAct_Interp* op, Track const& t) {
    if (!t.voElements || (op->m_bBioIsUnderLoadingScreen && op->bBioDryRunRequired)) return;
    APlayerController* pc = LocalPlayerController();
    AWorldInfo* world = pc ? pc->WorldInfo : nullptr;
    if (!world || !world->IsA(ABioWorldInfo::StaticClass())) return;
    UBioConversation* conversation = static_cast<ABioWorldInfo*>(world)->m_oCurrentConversation;
    if (!conversation || !(conversation->m_nNodeStateFlags & kNodeSkipped) || op->bAborted) return;
    op->bAborted = 1;
    static unsigned lines = 0;
    if (lines++ < 20) Log("matinee: %s aborted: its conversation's node was skipped (flags 0x%x)", t.path.c_str(), conversation->m_nNodeStateFlags);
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
    float n = Advance(position, deltaTime, op->PlayRate, length, op->bReversePlayback, op->bLooping, &wraps, &ended);
    c.stepped = true;
    ++g_counts.controlSteps;
    Track& t = *c.track;
    if (ended) {
        op->Position = c.jumped ? c.jumpTo : t.picture;
        PictureStep(op, (length + std::fabs(op->Position) + 1) / op->PlayRate);
        c.ended = true;
        AbortRule(op, t);
        return;
    }
    op->Position = n;
    c.wraps += wraps;
    AbortRule(op, t);
}

constexpr uintptr_t kRestartCallReturnRva = 0xcb6dcf;
constexpr uintptr_t kPlayJumpReturnRva = 0x3e9489;
constexpr uintptr_t kRestartPlayReturnRva = 0xcb6dd7;

bool OwnRestartJump(USeqAct_Interp* op, uintptr_t caller) {
    if (caller != kRestartCallReturnRva && caller != kPlayJumpReturnRva) return false;
    auto it = g_tracks.find(op);
    if (it == g_tracks.end() || !Current(it->second, op) || !lockstep::Driven()) return false;
    if (caller == kPlayJumpReturnRva) {
        void* frames[3];
        uintptr_t const exe = reinterpret_cast<uintptr_t>(GetModuleHandleW(nullptr));
        if (RtlCaptureStackBackTrace(1, 2, frames, nullptr) < 2 || reinterpret_cast<uintptr_t>(frames[1]) - exe != kRestartPlayReturnRva) return false;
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

void StepPicture(USeqAct_Interp* op, Track& t, float deltaSeconds) {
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
    float arg = 0;
    int wraps = 0;
    bool ended = false, corrected = false, held = false;
    if (!looping) {
        float hold = reverse ? FLT_MIN : std::nextafter(length, 0.0f);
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
            float n = Advance(t.picture, arg, rate, length, reverse, false, &wraps, &ended);
            if (!ended && (reverse ? n >= hold : n <= hold)) break;
            arg = std::nextafter(arg, 0.0f);
        }
        if (!(arg > 0)) return;
    } else {
        double p = Progress(t.picture, t.pictureLoops, length, reverse), c = Progress(t.control, t.controlLoops, length, reverse);
        double want = p + static_cast<double>(deltaSeconds * rate);
        if (c > want) want = c, corrected = true;
        arg = static_cast<float>((want - p) / rate);
        if (!(arg > 0)) return;
        Advance(t.picture, arg, rate, length, reverse, true, &wraps, &ended);
    }
    PictureStep(op, arg);
    ++t.steps;
    if (corrected) ++t.corrections, ++g_counts.corrections;
    t.picture = op->Position, t.pictureLoops += wraps;
    int64_t level = std::min(t.pictureLoops, t.controlLoops);
    t.pictureLoops -= level, t.controlLoops -= level;
}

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
    if (!SplitOnPlayerTwo(op)) {
        auto it = g_tracks.find(op);
        if (it == g_tracks.end() || !Current(it->second, op)) return original(o, deltaTime);
        op->Position = it->second.control;
        Log("matinee: %s isn't split any more (rate %.3f): native from the control's position", it->second.path.c_str(), op->PlayRate);
        g_tracks.erase(it);
        return original(o, deltaTime);
    }
    Track& t = TrackOf(op);
    float picture = op->Position;
    Control c;
    c.op = op, c.track = &t, c.before = t.control;
    t.updateFrom = t.control;
    op->Position = t.control;
    Control* outer = g_control;
    g_control = &c;
    uint32_t done = original(o, deltaTime);
    g_control = outer;
    float after = op->Position;
    if (c.ended) {
        Level(t, op, after);
        ++g_counts.ends;
        return done;
    }
    if (!c.stepped && after != c.before) c.jumped = true, c.jumpTo = after;
    bool turned = op->bReversePlayback != t.reverse;
    bool halted = !op->bIsPlaying || op->bPaused;
    t.control = after, t.controlLoops += c.wraps;
    if (c.jumped) {
        t.picture = c.jumpTo, t.pictureLoops = 0, t.controlLoops = c.wraps, t.reverse = op->bReversePlayback;
        ++t.jumps;
        op->Position = t.picture;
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
    return done;
}

USeqAct_Interp* g_stepping = nullptr;

void StepPictures(float deltaSeconds, UObject* root) {
    if (g_tracks.empty()) return;
    static std::vector<UObject*> attached;
    AttachedLevels(static_cast<USequence*>(root), attached);
    for (auto it = g_tracks.begin(); it != g_tracks.end();) {
        auto* op = static_cast<USeqAct_Interp*>(it->first);
        Track& t = it->second;
        if (!t.self.Held()) {
            it = g_tracks.erase(it);
            continue;
        }
        if (!InWorld(t, attached)) {
            if (!t.waited && t.level.Held() && op->bActive && op->bIsPlaying && !op->bPaused) {
                t.waited = true;
                if (g_waitLines++ < 20) Log("matinee: %s: its level's Kismet isn't in the world: its picture waits (as the game's own update)", t.path.c_str());
            }
            ++it;
            continue;
        }
        if (op->bActive && op->bIsPlaying && !op->bPaused && Splits(op) && Current(t, op)) {
            g_stepping = op;
            StepPicture(op, t, deltaSeconds);
            g_stepping = nullptr;
        }
        ++it;
    }
}

UObject* InPicture() {
    return g_picture;
}

bool Split(UObject* op) {
    auto it = op ? g_tracks.find(op) : g_tracks.end();
    return it != g_tracks.end() && Current(it->second, static_cast<USeqAct_Interp*>(op));
}

float ControlPosition(UObject* op, float native) {
    auto it = g_tracks.find(op);
    auto* m = static_cast<USeqAct_Interp*>(op);
    return it == g_tracks.end() || !Current(it->second, m) ? native : it->second.control;
}

void LogForCrash() {
    if (g_stepping) Log("CRASH: stepping a matinee's picture: 0x%llx", reinterpret_cast<unsigned long long>(g_stepping));
    else Log("CRASH: no matinee's picture being stepped (%zu tracked)", g_tracks.size());
}

constexpr size_t kFindInterpMoveTrackSlot = 0x450 / 8, kPerformPhysicsSlot = 0x4d8 / 8;
constexpr uintptr_t kActorFindInterpMoveTrackRva = 0x3da200, kActorPerformPhysicsRva = 0x4ba110;
constexpr unsigned char kPhysInterpolating = 7;
using FindInterpMoveTrackFn = uint32_t (*)(AActor* actor, UObject** track, UObject** inst, USeqAct_Interp** seq);
using PerformPhysicsFn = void (*)(AActor* actor, float deltaSeconds);

float g_unitDelta = 0;
bool g_unitBetweenPasses = false;
unsigned g_replayLines = 0, g_slotWarned = 0, g_pawnLines = 0;

void ReplayHostTick(USeqAct_Interp* op, Track& t) {
    if (op->bLooping && op->bNoResetOnRewind) {
        Log("matinee: WARNING %s loops with bNoResetOnRewind: its movers aren't replayed at its deactivation", t.path.c_str());
        net::Diverged("a looping matinee with bNoResetOnRewind deactivated here: its movers' rest isn't the host's (matinee-stop-design.md)");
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
        op->Position = t.unitStart;
        reinterpret_cast<PerformPhysicsFn>(vtable[kPerformPhysicsSlot])(a, g_unitDelta);
        op->Position = keep;
        a->Velocity = velocity, a->AngularVelocity = angular, a->bIsMoving = moving;
        if (!t.replayLogged && g_replayLines++ < 40)
            Log("matinee: %s deactivates: its mover %s replayed at the host's last tick (%.4f%s): (%.1f, %.1f, %.1f) -> (%.1f, %.1f, %.1f)",
                t.path.c_str(), kismet::PathOf(a).c_str(), t.unitStart, g_unitBetweenPasses ? ", in a sub-pass between passes, at the pass's start: exact for a conversation's end, not proven for its other callers" : "",
                before.X, before.Y, before.Z, a->Location.X, a->Location.Y, a->Location.Z);
    }
    t.replayLogged = true;
}

void BeginUnit(float hostLastDelta) {
    g_unitDelta = hostLastDelta, g_unitBetweenPasses = false;
    for (auto& [op, t] : g_tracks) t.unitStart = t.control;
}

void BetweenPasses() {
    g_unitBetweenPasses = true;
}

void BeforeDeActivated(UObject* o) {
    if (!o->IsA(USeqAct_Interp::StaticClass())) return;
    auto* op = static_cast<USeqAct_Interp*>(o);
    auto it = g_tracks.find(op);
    if (it == g_tracks.end() || !Current(it->second, op) || !Splits(op)) return;
    ReplayHostTick(op, it->second);
}

void Reset(char const* why) {
    if (!g_tracks.empty())
        Log("matinee: %zu pictures are their matinees' own again (%s): %llu control steps, %llu picture steps (%llu corrections, %llu held, "
            "%llu jumps, %llu moved outside, %llu native, %llu ends)",
            g_tracks.size(), why, static_cast<unsigned long long>(g_counts.controlSteps), static_cast<unsigned long long>(g_counts.pictureSteps),
            static_cast<unsigned long long>(g_counts.corrections), static_cast<unsigned long long>(g_counts.holds),
            static_cast<unsigned long long>(g_counts.jumps), static_cast<unsigned long long>(g_counts.foreign),
            static_cast<unsigned long long>(g_counts.natives), static_cast<unsigned long long>(g_counts.ends));
    g_tracks.clear();
    g_counts = {}, g_hostLines = 0, g_waitLines = 0;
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
        Log("matinee: WARNING %s: the host's flags 0x%x %s pass %u, ours playing %d paused %d reverse %d: the host's", kismet::PathOf(op).c_str(),
            flags, inPass ? "inside" : "before", pass, op->bIsPlaying ? 1 : 0, op->bPaused ? 1 : 0, op->bReversePlayback ? 1 : 0);
        net::Diverged("a matinee's play state differs from the host's at its item");
    }
    op->bIsPlaying = playing, op->bPaused = paused, op->bReversePlayback = reverse;
    if (!Splits(op)) {
        op->Position = position;
        return;
    }
    Track& t = TrackOf(op);
    if (t.control == position && !bits) return;
    counters::Add("matinee: the host's control applied, the picture jumps there:", t.path, "%.4f", position);
    if (g_hostLines++ < 20)
        Log("matinee: %s: the host's control %.4f %s pass %u (ours %.4f, picture %.4f): the picture jumps there", t.path.c_str(), position,
            inPass ? "inside" : "before", pass, t.control, t.picture);
    op->Position = t.picture;
    PictureJump(op, position);
    Level(t, op, position);
    if (inPass) t.updateFrom = t.unitStart = position;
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
        return Log("matinee: WARNING SeqAct_Interp's +0x498/+0x4a0 aren't the supported build's StepInterp/UpdateInterp: matinees not split"), false;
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
    g_tracks.clear();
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
