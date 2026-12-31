// Copyright © 2026 Konstantin Köppe and Dominik König (Mellow Fellows) and contributors (see CONTRIBUTORS)
// SPDX-License-Identifier: LicenseRef-MellowFellows-Noncommercial-1.0
// See LICENSE.md.
#include "stepgame.hpp"

#include <windows.h>

#include <cmath>
#include <cstring>
#include <string>
#include <unordered_map>
#include <utility>

#include "LESDK/Headers.hpp"
#include "common/engine.hpp"
#include "common/protocol.hpp"
#include "core/base/counters.hpp"
#include "core/base/loader_guard.hpp"
#include "core/base/log.hpp"
#include "core/base/reflect.hpp"
#include "core/lockstep/game.hpp"
#include "core/net/link.hpp"
#include "core/lockstep/kismet.hpp"
#include "kismetbox.hpp"
#include "core/lockstep/lockstep.hpp"
#include "core/lockstep/matinee.hpp"
#include "mako.hpp"
#include "msgbox.hpp"
#include "net.hpp"
#include "ownsteps.hpp"
#include "recorder_items.hpp"

using namespace mecoop;

namespace storygame {

using kismet::PathOf;
using net::Diverged;

namespace {

bool HostRole() {
    return link::CurrentRole() == link::Role::Host;
}

APawn* Shepard() {
    return net::StoryPlayer();
}

static_assert(sizeof(FBioDUITimerDetails) == 0x14, "the designer timer's layout (SDK, LE1)");
constexpr size_t kTimerFlags = 0x10;

FBioDUITimerDetails* DesignerTimerOf(UBioSeqAct_DUITimer* op) {
    APlayerController* const pc = LocalPlayerController();
    UBioSFManager* const manager = pc ? pc->m_oCachedScaleFormManager : nullptr;
    if (!manager || !manager->IsA(UMassEffectGuiManager::StaticClass())) return nullptr;
    UBioSFHandler_DesignerUI* const h = static_cast<UMassEffectGuiManager*>(manager)->m_oDUIHandler;
    if (!h) return nullptr;
    return op->bModalTimer ? &h->stModalTimer : &h->stPassiveTimer;
}

struct {
    uint32_t loggedWorld = 0;
    unsigned logged = 0, warned = 0;
} g_timerClock;

void TimerClock(UBioSeqAct_DUITimer* op) {
    FBioDUITimerDetails* const t = DesignerTimerOf(op);
    uint32_t flags = record::kTimerClockNoHandler;
    record::Value clock;
    clock.kind = record::ValueKind::Vector;
    if (t) {
        memcpy(&flags, reinterpret_cast<char const*>(t) + kTimerFlags, sizeof flags);
        memcpy(&clock.vec[0], &t->fCurTime, 4), memcpy(&clock.vec[1], &t->fEndTime, 4), memcpy(&clock.vec[2], &t->fNextInterval, 4);
    }
    float const ourTime = t ? t->fCurTime : 0;
    if (rec::OnTimerClock(op, &flags, &clock) != rec::TimerClockAsk::Answered) return;
    if (g_timerClock.loggedWorld != rec::KismetWorld()) g_timerClock.loggedWorld = rec::KismetWorld(), g_timerClock.logged = 0, g_timerClock.warned = 0;
    if ((flags & record::kTimerClockNoHandler) || !t) {
        if (!(flags & record::kTimerClockNoHandler) || t) {
            if (g_timerClock.warned++ < 20)
                Log("net join: WARNING the designer timer of %s: %s", PathOf(op).c_str(),
                    t ? "the host's update found no designer handler, ours has one" : "the host's update read its designer handler's timer, we have none");
            Diverged("a designer timer read on one game only");
        }
        return;
    }
    float host = 0, end = 0, next = 0;
    memcpy(&host, &clock.vec[0], 4), memcpy(&end, &clock.vec[1], 4), memcpy(&next, &clock.vec[2], 4);
    t->fCurTime = host, t->fEndTime = end, t->fNextInterval = next;
    memcpy(reinterpret_cast<char*>(t) + kTimerFlags, &flags, sizeof flags);
    if (g_timerClock.logged < 20 && (g_timerClock.logged == 0 || std::fabs(host - ourTime) >= 0.1f)) {
        ++g_timerClock.logged;
        Log("net join: the designer timer of %s set to the host's: time %.3f (ours %.3f), flags 0x%x", PathOf(op).c_str(), host, ourTime, flags);
    }
}

bool g_creditsClose = false;

}

void CreditsCloseTick() {
    if (std::exchange(g_creditsClose, false) && !HostRole()) kismetbox::CloseCredits();
}

bool HostsOutcomeOnly(USequenceOp* op) {
    return op->IsA(UBioSequenceLatentStateAction::StaticClass()) || op->IsA(UBioSeqAct_FireWeaponAt::StaticClass()) ||
           op->IsA(UBioSeqAct_UsePowerOn::StaticClass()) || op->IsA(UBioSeqAct_RandomWalk::StaticClass()) ||
           op->IsA(UBioSeqAct_TurnTowards::StaticClass()) || op->IsA(UBioSeqAct_AutoSave::StaticClass());
}

void BeforeStepUpdate(USequenceOp* op) {
    if (op->IsA(UBioSeqAct_DUITimer::StaticClass())) TimerClock(static_cast<UBioSeqAct_DUITimer*>(op));
}
void AfterStepUpdate(USequenceOp*) {}

char const* RefuseOwnEnd(USequenceOp* op) {
    if (!op->IsA(UBioSeqAct_Delay::StaticClass()) && !(op->IsA(USeqAct_Interp::StaticClass()) && matinee::AbortIsOurs(op))) return nullptr;
    auto* const d = static_cast<USeqAct_Latent*>(op);
    if (!d->bAborted && !d->bCancelled) return nullptr;
    char const* const what = d->bAborted ? "abort" : "cancel";
    d->bAborted = 0, d->bCancelled = 0;
    return what;
}

bool EndAtHosts(USequenceOp* op, StepUpdate original, float deltaTime, record::OutputBits const& hostOutputs) {
    if (op->IsA(UBioSeqAct_ActionStation::StaticClass())) {
        auto* a = static_cast<UBioSeqAct_ActionStation*>(op);
        int exit = 0;
        for (unsigned i = 0; i < 32 && !exit; ++i)
            if (hostOutputs.Test(i)) exit = static_cast<int>(i) + 1;
        if (a->m_oPawn && a->m_oPawn->m_oBehavior && a->m_bStartedSuccessfully && exit) {
            a->m_bActionStationComplete = 1;
            a->m_fDelayBeforeTwitch = 0;
            a->m_nExitCondition = static_cast<unsigned char>(exit);
            if (original(op, deltaTime)) return true;
            lockstep::Undecided(op, "its update after the forced exit didn't release it: forced through the runner");
            return true;
        }
        lockstep::Undecided(op, "not started here (no pawn or behavior): forced through the runner");
        return true;
    }
    if (op->IsA(UBioSeqAct_Delay::StaticClass())) {
        auto* d = static_cast<UBioSeqAct_Delay*>(op);
        if (hostOutputs.Test(1)) d->bAborted = 1;
        else if (hostOutputs.Test(2)) d->bCancelled = 1;
        else if (hostOutputs.Test(0)) d->RemainingTime = 0, d->bDelayActive = 1;
        else return lockstep::Undecided(op, "a delay's host end with none of its three outputs: forced through the runner"), true;
        if (original(op, deltaTime)) return true;
        lockstep::Undecided(op, "its update after the host's end bit didn't end it: forced through the runner");
        return true;
    }
    if (op->IsA(UBioSeqAct_MovieBink::StaticClass())) {
        if (net::LoadingMovieUp()) {
            Log("net latent: %s: the host's end while our loading movie plays: not stopped (ours ends with the load)", PathOf(op).c_str());
        } else if (UObject* engine = EngineFindObject("Engine.Default__Engine")) {
            UEngine_execStopMovie_Parms stop;
            stop.bDelayStopUntilGameHasRendered = 0;
            CallFunction(engine, L"StopMovie", &stop, true);
            Log("net latent: %s: our movie stopped at the host's end", PathOf(op).c_str());
        } else {
            Log("net latent: WARNING %s: no Engine object, our movie not stopped at the host's end", PathOf(op).c_str());
        }
        return true;
    }
    if (op->IsA(UBioSeqAct_BlackScreen::StaticClass())) return true;
    if (op->IsA(UBioSeqAct_ShowIntroText::StaticClass())) return true;
    if (op->IsA(UBioSeqAct_SkillGame::StaticClass())) {
        counters::Add("net latent: a mission hack's step ended at the host's end through the runner");
        return true;
    }
    if (op->IsA(UBioSeqAct_ShowCredits::StaticClass())) {
        g_creditsClose = true;
        Log("net latent: %s: the host's credits ended: ours close at our next frame start", PathOf(op).c_str());
        return true;
    }
    if (HostsOutcomeOnly(op)) return true;
    if (op->IsA(UBioSeqAct_BlockForTextureStreaming::StaticClass())) {
        lockstep::Undecided(op, "our texture streaming was done before the pass, in flight again at its end there: forced through the runner");
        return true;
    }
    if (op->IsA(UBioSeqAct_ShowMessage::StaticClass())) {
        if (hostOutputs.Test(1) || hostOutputs.Test(2)) {
            uint8_t const button = hostOutputs.Test(1) ? msgbox::kA : msgbox::kB;
            if (!kismetbox::OnForcedEnd(op, button)) {
                Log("net latent: WARNING the host's message step %s ended with its button %u, and no box of it is up here (%s)", PathOf(op).c_str(), button,
                    msgbox::BoxesText().c_str());
                Diverged("the host's message step ended with its button, and no box of it is up here");
            }
        } else if (hostOutputs.Test(0)) {
            kismetbox::OnTimedEnd(op);
        }
        return true;
    }
    lockstep::Undecided(op, "forced through the runner (its DeActivated native, its outputs the host's)");
    return true;
}

namespace {

class StepPlayerController {
public:
    explicit StepPlayerController(USequenceOp* op) {
        if (!net::ClientInSession() || !rec::InReplayedUnit() || !op->IsA(UBioSeqAct_OpenShop::StaticClass())) return;
        APlayerController* pc = LocalPlayerController();
        APawn* shepard = Shepard();
        if (!pc || !shepard || shepard->bDeleteMe) return;
        if (shepard->Controller) {
            if (lines_++ < 20)
                Log("net join: %s: Shepard's controller %s already (our controller's pawn %s): as it is", PathOf(op).c_str(), FullName(shepard->Controller).c_str(),
                    PathOf(pc->Pawn).c_str());
            return;
        }
        shepard->Controller = pc;
        shepard_ = shepard, pc_ = pc;
        if (lines_++ < 20)
            Log("net join: %s: Shepard has no controller (a puppet): ours for the step's call (our controller's pawn %s)", PathOf(op).c_str(),
                PathOf(pc->Pawn).c_str());
    }
    ~StepPlayerController() {
        if (!shepard_) return;
        if (shepard_->Controller == pc_) {
            shepard_->Controller = nullptr;
            return;
        }
        Log("net join: WARNING Shepard's controller became %s during the step's call: kept", FullName(shepard_->Controller).c_str());
        Diverged("Shepard's controller changed during a step's call with ours standing in");
    }
    StepPlayerController(StepPlayerController const&) = delete;
    StepPlayerController& operator=(StepPlayerController const&) = delete;

private:
    APawn* shepard_ = nullptr;
    APlayerController* pc_ = nullptr;
    static inline unsigned lines_ = 0;
};

}

void StartStep(USequenceOp* op, StepStart original) {
    net::HostStepStarts(op);
    {
        StepPlayerController controller(op);
        if (op->IsA(UBioSeqAct_EnterVehicle::StaticClass())) mako::EnterOpActivated(op, original);
        else original(op);
    }
    net::HostStepStarted(op);
    ownsteps::StepStarted(op);
}

namespace {

using CreateActorFn = AActor* (*)(UActorFactory* factory, FVector const* at, FRotator const* facing, USeqAct_ActorFactory const* op);
constexpr size_t kCreateActorSlot = 0x2c0 / 8;
constexpr uintptr_t kBioCreateActorRva = 0xbf5020;
std::unordered_map<void**, CreateActorFn> g_createActorVtables;

bool PatchCreateActorSlot(void** vtable, void* fn) {
    DWORD old;
    if (!VirtualProtect(vtable + kCreateActorSlot, sizeof(void*), PAGE_READWRITE, &old)) return false;
    vtable[kCreateActorSlot] = fn;
    VirtualProtect(vtable + kCreateActorSlot, sizeof(void*), old, &old);
    return true;
}

struct {
    uint32_t world = 0;
    unsigned logged = 0;
} g_factoryTries;
bool FactoryTryLine() {
    if (g_factoryTries.world != rec::KismetWorld()) g_factoryTries = {rec::KismetWorld(), 0};
    return g_factoryTries.logged++ < 40;
}

AActor* CreateActorHook(UActorFactory* factory, FVector const* at, FRotator const* facing, USeqAct_ActorFactory const* fromOp) {
    loaderguard::Frame frame;
    auto vt = g_createActorVtables.find(*reinterpret_cast<void***>(factory));
    if (vt == g_createActorVtables.end()) return nullptr;
    auto const original = vt->second;
    UObject* op = nullptr;
    rec::Slot slot = rec::Slot::Update;
    uint32_t j = 0;
    if (!rec::CurrentCall(&op, &slot, &j) || slot != rec::Slot::Update || !op->IsA(USeqAct_ActorFactory::StaticClass()) ||
        static_cast<USeqAct_ActorFactory*>(op)->Factory != factory)
        return original(factory, at, facing, fromOp);
    rec::FactoryTry t;
    rec::FactoryTryAsk const ask = rec::OnFactoryTry(op, &t);
    if (ask == rec::FactoryTryAsk::Record) {
        AActor* const actor = original(factory, at, facing, fromOp);
        rec::FactoryTried(op, t, actor != nullptr);
        counters::Add(actor ? "rec: an actor factory's try made its actor" : "rec: an actor factory's try refused by the world");
        if (FactoryTryLine())
            Log("rec: the actor factory %s's try (call %u, n %u) %s, recorded", PathOf(op).c_str(), j, t.n, actor ? "made its actor" : "refused by the world");
        return actor;
    }
    if (ask != rec::FactoryTryAsk::Answered) return original(factory, at, facing, fromOp);
    if (!t.made) {
        rec::FactoryTried(op, t, false);
        counters::Add("net join: the host's refusal of an actor factory's try taken");
        if (FactoryTryLine()) Log("net join: the actor factory %s's try (call %u, n %u): the host's refusal taken", PathOf(op).c_str(), j, t.n);
        return nullptr;
    }
    bool const was = factory->m_bNoCollisionFail;
    factory->m_bNoCollisionFail = 1;
    AActor* const actor = original(factory, at, facing, fromOp);
    factory->m_bNoCollisionFail = was;
    rec::FactoryTried(op, t, actor != nullptr);
    counters::Add("net join: the host's spawn of an actor factory's try taken");
    if (FactoryTryLine()) Log("net join: the actor factory %s's try (call %u, n %u): the host's spawn taken", PathOf(op).c_str(), j, t.n);
    if (!actor) {
        Log("net join: WARNING the actor factory %s's try (call %u, n %u): the host's made an actor, ours none", PathOf(op).c_str(), j, t.n);
        Diverged("an actor factory's spawn the host made and ours didn't");
    }
    return actor;
}

void HookFactoryOf(USeqAct_ActorFactory* op) {
    if (!op->Factory) return;
    void** vtable = *reinterpret_cast<void***>(op->Factory);
    if (g_createActorVtables.count(vtable)) return;
    auto original = reinterpret_cast<CreateActorFn>(vtable[kCreateActorSlot]);
    uintptr_t const rva = reinterpret_cast<uintptr_t>(original) - reinterpret_cast<uintptr_t>(GetModuleHandleW(nullptr));
    if (rva != kBioCreateActorRva) {
        static unsigned warned = 0;
        if (warned++ < 5)
            Log("net: WARNING %s's factory (%s) has rva 0x%llx as its CreateActor, not BioActorFactory's: its tries aren't the host's", PathOf(op).c_str(),
                kismet::ClassShortName(op->Factory).c_str(), static_cast<unsigned long long>(rva));
    } else if (PatchCreateActorSlot(vtable, reinterpret_cast<void*>(&CreateActorHook))) {
        g_createActorVtables[vtable] = original;
        Log("net: an actor factory's tries hooked (%s), first in %s", kismet::ClassShortName(op->Factory).c_str(), PathOf(op).c_str());
    }
}

}

bool OnlyHostRuns(USequenceOp*) { return false; }
bool FoldsNames() { return mecoop::proto::kFoldsNames; }
bool LooksByItsGroup(UInterpTrackMove*) { return false; }
AActor* GesturesOf(UInterpTrackInst* inst) { return static_cast<UBioEvtSysTrackGestureInst*>(inst)->m_pPawn; }
bool NamesSpawnsOf(USequenceOp*) { return false; }
bool MakesNothing(USequenceOp*) { return false; }
LevelWait WaitsForOurLevels(USequenceOp*) { return LevelWait::None; }

void HookStepsOwn(USequenceOp* op) {
    if (op->IsA(USeqAct_ActorFactory::StaticClass())) HookFactoryOf(static_cast<USeqAct_ActorFactory*>(op));
}

void UnhookStepsOwn() {
    for (auto const& [vtable, original] : g_createActorVtables) PatchCreateActorSlot(vtable, reinterpret_cast<void*>(original));
    g_createActorVtables.clear();
}

}
