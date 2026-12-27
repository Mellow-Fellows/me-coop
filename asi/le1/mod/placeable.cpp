// Copyright © 2026 Konstantin Köppe and Dominik König (Mellow Fellows) and contributors (see CONTRIBUTORS)
// SPDX-License-Identifier: LicenseRef-MellowFellows-Noncommercial-1.0
// See LICENSE.md.
#include "placeable.hpp"

#include <windows.h>

#include <map>
#include <set>
#include <string>
#include <utility>
#include <vector>

#include "LESDK/Headers.hpp"
#include "core/base/makename.hpp"
#include "common/engine.hpp"
#include "core/base/loader_guard.hpp"
#include "core/base/log.hpp"
#include "core/base/objref.hpp"
#include "core/base/reflect.hpp"
#include "doorfollow.hpp"
#include "core/lockstep/kismet.hpp"
#include "core/lockstep/lockstep.hpp"
#include "net.hpp"
#include "recorder_items.hpp"
#include "core/base/wrap.hpp"

using namespace mecoop;

namespace placeable {

namespace {

constexpr uintptr_t kFsmVtableRva = 0x12e90e0, kTransitionCompleteRva = 0xcabfe0;
constexpr size_t kTransitionCompleteSlot = 0x2c0 / 8;
constexpr uintptr_t kBehaviorVtableRvas[] = {0x12e33f0, 0x130e578};
constexpr uintptr_t kSetStateRva = 0xc2fc10;
constexpr size_t kSetStateSlot = 0x610 / 8;
constexpr uintptr_t kTickSlotRvas[] = {0x12e1d18, 0x12e2630, 0x12e2f48};
constexpr uintptr_t kTickRva = 0xc306c0;
using TickFn = uint32_t (*)(AActor* self, float deltaTime, int tickType);
TickFn g_tick = nullptr;
std::vector<void**> g_tickSlots;

uint32_t TickHook(AActor* self, float deltaTime, int tickType) {
    loaderguard::Frame frame;
    bool const before = self && self->bDeleteMe;
    float const keep = self && lockstep::Driven() ? self->LifeSpan : 0;
    if (keep != 0) self->LifeSpan = 0;
    uint32_t result = g_tick(self, deltaTime, tickType);
    if (keep != 0) self->LifeSpan = keep;
    if (self && !before && self->bDeleteMe) net::HostActorRemoved(self);
    return result;
}

constexpr uintptr_t kAnimEndReturnRva = 0xc04eb0, kNodeTickReturnRva = 0xc0174a;

using CompleteFn = void (*)(UBioFSMComponent* fsm);
using SetStateFn = uint32_t (*)(UBioArtPlaceableBehavior* self, SFXName to, SFXName named, uint32_t ignoreTransition, uint32_t rightNow,
                                uint32_t applyVfx);

uintptr_t g_base = 0;
void** g_fsmVtable = nullptr;
CompleteFn g_complete = nullptr;
std::vector<void**> g_behaviorVtables;
SetStateFn g_setState = nullptr;
int g_inSetState = 0;
wrap::Wrapped g_setUp{L"Function SFXGame.BioArtPlaceableBehavior.InitializeRunTimeOnlyTransients"};
int g_inSetUp = 0;

void SetUpWrapper(UObject* self, FFrame* stack, void* result) {
    loaderguard::Frame frame;
    ++g_inSetUp;
    g_setUp.original(self, stack, result);
    --g_inSetUp;
}
bool g_applying = false;

std::map<UObject*, mecoop::ObjRef<>> g_held;
std::set<UBioFSMComponent*> g_completedAhead;
std::set<UBioFSMComponent*> g_hostPerformed;
UBioFSMComponent* g_dropInCall = nullptr;
unsigned g_inPassTaken = 0, g_inPassCompletedNow = 0, g_inPassDropped = 0, g_inPassHeld = 0, g_inPassMissing = 0;

std::map<std::pair<UObject*, int>, unsigned> g_lines;
uint32_t g_linesWorld = 0;
bool LineDue(UObject* p, int kind) {
    if (uint32_t world = rec::KismetWorld(); world != g_linesWorld) g_lines.clear(), g_linesWorld = world;
    unsigned n = g_lines[{p, kind}]++;
    return n < 3 || n % 100 == 0;
}
enum : int { kLineSentChange, kLineSentCompletion, kLineDropped, kLineBlocked, kLineNativeEnd };

bool WriteSlot(void** slot, void* fn) {
    DWORD old;
    if (!VirtualProtect(slot, sizeof(void*), PAGE_READWRITE, &old)) return false;
    *slot = fn;
    VirtualProtect(slot, sizeof(void*), old, &old);
    return true;
}

std::string NameOf(SFXName const& n) {
    char const* text = n.GetName();
    std::string s = text ? text : "None";
    if (n.Number > 0) s += "_" + std::to_string(n.Number - 1);
    return s;
}
SFXName NameFrom(std::string const& text) {
    return MakeName(text, 0, true);
}

std::string StateName(UBioState* s) {
    return s ? NameOf(s->StateName) : "None";
}

ABioArtPlaceable* PlaceableOf(UBioFSMComponent* fsm) {
    UObject* outer = fsm ? fsm->Outer : nullptr;
    if (!outer || !outer->IsA(ABioArtPlaceable::StaticClass())) return nullptr;
    auto* p = static_cast<ABioArtPlaceable*>(outer);
    return p->FSM == fsm ? p : nullptr;
}

bool OursToDrop() {
    return !g_applying && lockstep::Driven() && !lockstep::InUnit();
}

void Record(ABioArtPlaceable* p, proto::PlaceableChange change, std::string from, std::string state, std::string named, uint8_t flags) {
    uint32_t world = 0, pass = 0;
    bool inPass = false;
    if (!p || !rec::Position(&world, &pass, &inPass) || inPass) return;
    proto::PlaceableState m;
    m.path = kismet::IsLoadedActor(p) ? kismet::PathOf(p) : kismet::ActorRef(p);
    m.change = change, m.from = std::move(from), m.state = std::move(state), m.transition = std::move(named), m.flags = flags;
    if (net::HostPlaceableState(m) && LineDue(p, change == proto::PlaceableChange::Complete ? kLineSentCompletion : kLineSentChange))
        Log("placeable: %s: our %s %s -> %s outside a pass, for the client (gap %u)", m.path.c_str(),
            change == proto::PlaceableChange::Complete ? "completion" : "change", m.from.c_str(), m.state.c_str(), pass + 1);
}

void CompleteHook(UBioFSMComponent* fsm) {
    loaderguard::Frame frame;
    uintptr_t ret = reinterpret_cast<uintptr_t>(__builtin_return_address(0)) - g_base;
    bool pending = fsm && fsm->PendingStateChange && fsm->PendingState;
    if (ret == kAnimEndReturnRva && !pending && g_completedAhead.erase(fsm)) {
        if (ABioArtPlaceable* late = lockstep::Driven() ? PlaceableOf(fsm) : nullptr; late && LineDue(late, kLineDropped))
            Log("placeable: %s: our completion at its transition's end dropped: the host's came first (%s now)", kismet::PathOf(late).c_str(),
                StateName(fsm->CurrentState).c_str());
        return;
    }
    if (ret == kAnimEndReturnRva && !pending && fsm)
        if (ABioArtPlaceable* own = PlaceableOf(fsm); own && LineDue(own, kLineNativeEnd))
            Log("placeable: %s: its animation's end with nothing pending, not one we made ahead: the game's call goes through (%s now)",
                kismet::PathOf(own).c_str(), StateName(fsm->CurrentState).c_str());
    if (g_inSetState && fsm && fsm == g_dropInCall && pending) {
        ++g_inPassDropped;
        if (ABioArtPlaceable* held = PlaceableOf(fsm); held && LineDue(held, kLineDropped))
            Log("placeable: %s: our completion %s -> %s inside its change in the pass dropped: the host's didn't complete in its call (its "
                "Complete item comes)",
                kismet::PathOf(held).c_str(), StateName(fsm->CurrentState).c_str(), StateName(fsm->PendingState).c_str());
        return;
    }
    bool timed = !g_inSetState && (ret == kAnimEndReturnRva || ret == kNodeTickReturnRva);
    ABioArtPlaceable* p = timed ? PlaceableOf(fsm) : nullptr;
    if (p && OursToDrop() && (ret == kAnimEndReturnRva || (ret == kNodeTickReturnRva && g_hostPerformed.count(fsm)))) {
        g_held[p] = p;
        if (LineDue(p, kLineDropped))
            Log("placeable: %s: our completion %s -> %s at its %s dropped: the host's comes at its place", kismet::PathOf(p).c_str(),
                StateName(fsm->CurrentState).c_str(), StateName(fsm->PendingState).c_str(),
                ret == kAnimEndReturnRva ? "transition's end" : "node tick");
        return;
    }
    bool record = p && pending && !g_inSetUp && !lockstep::Driven();
    std::string from = record ? StateName(fsm->CurrentState) : std::string(), to = record ? StateName(fsm->PendingState) : std::string();
    g_complete(fsm);
    if (record) Record(p, proto::PlaceableChange::Complete, from, to, {}, 0);
}

void CompleteNow(ABioArtPlaceable* p, char const* why);

void TakeInPass(ABioArtPlaceable* p, rec::HostAnswer answer, mecoop::record::PlaceableSet const& host, bool taken, std::string const& to) {
    std::string const path = kismet::PathOf(p);
    if (answer == rec::HostAnswer::None) {
        ++g_inPassMissing;
        Log("placeable: WARNING %s: our change to %s in the pass (%s) has no host change at its place", path.c_str(), to.c_str(), taken ? "taken" : "refused");
        return net::Diverged("a placeable's change in a pass the host's didn't make");
    }
    ++g_inPassTaken;
    if (taken != host.taken) {
        Log("placeable: WARNING %s: the host's change to %s in its pass %s there, %s here", path.c_str(), to.c_str(), host.taken ? "taken" : "refused",
            taken ? "taken" : "refused");
        return net::Diverged("a placeable's change in a pass taken otherwise than on the host");
    }
    if (!taken) return;
    UBioFSMComponent* fsm = p->FSM;
    bool const oursPending = fsm && fsm->PendingStateChange && fsm->PendingState;
    if (host.completed && oursPending) {
        ++g_inPassCompletedNow;
        CompleteNow(p, "at the host's change in its pass: completed in its call there");
    } else if (!host.completed && oursPending) {
        ++g_inPassHeld;
        g_hostPerformed.insert(fsm);
    } else if (!host.completed) {
        Log("placeable: WARNING %s: the host's change to %s in its pass pending there, completed here", path.c_str(), to.c_str());
        net::Diverged("a placeable's change in a pass completed here, not on the host");
    }
}

uint32_t SetStateHook(UBioArtPlaceableBehavior* self, SFXName to, SFXName named, uint32_t ignoreTransition, uint32_t rightNow, uint32_t applyVfx) {
    loaderguard::Frame frame;
    AActor* owner = self ? self->Owner : nullptr;
    auto* p = owner && owner->IsA(ABioArtPlaceable::StaticClass()) ? static_cast<ABioArtPlaceable*>(owner) : nullptr;
    bool set = p && p->FSM && !g_inSetUp;
    std::string from = set ? StateName(p->FSM->CurrentState) : std::string();
    if (set && OursToDrop()) {
        if (LineDue(p, kLineBlocked))
            Log("placeable: %s: our change %s -> %s outside the host's passes blocked (caller rva 0x%llx): the host's comes at its place",
                kismet::PathOf(p).c_str(), from.c_str(), NameOf(to).c_str(),
                static_cast<unsigned long long>(reinterpret_cast<uintptr_t>(__builtin_return_address(0)) - g_base));
        return 1;
    }
    rec::CallPlace const at = set && !lockstep::Driven() ? rec::PlaceForCall() : rec::CallPlace{};
    mecoop::record::PlaceableSet host;
    rec::HostAnswer const answer = set && !g_applying && lockstep::InUnit() ? rec::TakeHostPlaceableSet(p, &host) : rec::HostAnswer::NotAsked;
    UBioFSMComponent* const outerDrop = g_dropInCall;
    g_dropInCall = answer == rec::HostAnswer::Found && host.taken && !host.completed ? p->FSM : nullptr;
    ++g_inSetState;
    uint32_t taken = g_setState(self, to, named, ignoreTransition, rightNow, applyVfx);
    --g_inSetState;
    g_dropInCall = outerDrop;
    bool const completed = taken && p && p->FSM && !(p->FSM->PendingStateChange && p->FSM->PendingState);
    if (at.ok) rec::RecordPlaceableSet(at, p, !!taken, completed), doorfollow::ScriptedChange(p);
    else if (set && !lockstep::Driven())
        Record(p, proto::PlaceableChange::Set, from, NameOf(to), NameOf(named),
               static_cast<uint8_t>((ignoreTransition ? 1 : 0) | (rightNow ? 2 : 0) | (applyVfx ? 4 : 0) | (taken ? 8 : 0) | (completed ? 16 : 0)));
    if (answer != rec::HostAnswer::NotAsked) TakeInPass(p, answer, host, !!taken, NameOf(to));
    return taken;
}

UBioArtPlaceableBlendByTransition* BlendNode(UAnimNode* node, int depth = 0) {
    if (!node || depth > 8) return nullptr;
    if (node->IsA(UBioArtPlaceableBlendByTransition::StaticClass())) return static_cast<UBioArtPlaceableBlendByTransition*>(node);
    if (!node->IsA(UAnimNodeBlendBase::StaticClass())) return nullptr;
    auto& children = static_cast<UAnimNodeBlendBase*>(node)->Children;
    for (unsigned k = 0; k < children.Count(); ++k)
        if (auto* found = BlendNode(children.GetData()[k].Anim, depth + 1)) return found;
    return nullptr;
}

UAnimNodeSequence* ChildSequence(UBioArtPlaceableBlendByTransition* node, unsigned k) {
    auto& children = node->Children;
    UAnimNode* a = k < children.Count() ? children.GetData()[k].Anim : nullptr;
    return a && a->IsA(UAnimNodeSequence::StaticClass()) ? static_cast<UAnimNodeSequence*>(a) : nullptr;
}

void SetAnim(UAnimNodeSequence* s, SFXName name) {
    UAnimNodeSequence_execSetAnim_Parms parms;
    parms.Sequence = name;
    CallFunction(s, L"SetAnim", &parms, true);
}

void CompleteNow(ABioArtPlaceable* p, char const* why) {
    UBioFSMComponent* fsm = p->FSM;
    UBioState* to = fsm->PendingState;
    bool const played = g_held.erase(p) != 0;
    if (fsm->PendingStateChange == 2) {
        if (!played) g_completedAhead.insert(fsm);
        return g_complete(fsm);
    }
    UAnimNode* tree = p->PlaceableMesh && p->PlaceableMesh->IsA(USkeletalMeshComponent::StaticClass())
                          ? static_cast<USkeletalMeshComponent*>(p->PlaceableMesh)->Animations
                          : nullptr;
    UBioArtPlaceableBlendByTransition* node = BlendNode(tree);
    UAnimNodeSequence *transition = node ? ChildSequence(node, 0) : nullptr, *state = node ? ChildSequence(node, 1) : nullptr;
    if (!node || !transition || !state) {
        Log("placeable: WARNING %s: its change to %s completed %s without its animation's switch (blend node %s, sequences %s/%s)",
            kismet::PathOf(p).c_str(), StateName(to).c_str(), why, node ? "found" : "missing", transition ? "found" : "missing",
            state ? "found" : "missing");
    } else {
        SetAnim(transition, SFXName("None", 0));
        SetAnim(state, to->AnimationName);
        node->bTransitioning = 0;
        UAnimNodeSequence_execStopAnim_Parms stop;
        CallFunction(transition, L"StopAnim", &stop, true);
        UAnimNodeSequence_execPlayAnim_Parms play;
        play.bLoop = 1, play.InRate = 1.0f, play.StartTime = 0;
        CallFunction(state, L"PlayAnim", &play, true);
        node->bTransitionAllowed = !to->bFinishAnimationBeforeTransition;
        Log("placeable: %s: its change to %s not started here, snapped to it %s", kismet::PathOf(p).c_str(), StateName(to).c_str(), why);
    }
    fsm->PendingStateChange = 2;
    g_complete(fsm);
}

}

void ApplyHost(proto::PlaceableState const& m) {
    bool complete = m.change == proto::PlaceableChange::Complete;
    bool const named = m.path.rfind("key:", 0) == 0 || m.path.rfind("spawned:", 0) == 0;
    UObject* o = named ? kismet::ResolveActorRef(m.path) : EngineFindObject(m.path);
    if (!o || !o->IsA(ABioArtPlaceable::StaticClass()) || !static_cast<ABioArtPlaceable*>(o)->FSM)
        return Log("placeable: WARNING the host's %s of %s to %s: no such placeable here", complete ? "completion" : "change", m.path.c_str(),
                   m.state.c_str()),
               net::Diverged("the host's placeable change has no placeable here");
    auto* p = static_cast<ABioArtPlaceable*>(o);
    UBioFSMComponent* fsm = p->FSM;
    bool pending = fsm->PendingStateChange && fsm->PendingState;
    std::string current = StateName(fsm->CurrentState), next = pending ? StateName(fsm->PendingState) : "None";
    if (current == m.state && !pending) {
        if (complete && g_hostPerformed.erase(fsm)) {
            Log("placeable: WARNING %s: the host's completion %s -> %s found ours done already", m.path.c_str(), m.from.c_str(), m.state.c_str());
            net::Diverged("a placeable's completion made here before the host's");
        }
        return;
    }
    g_applying = true;
    if (complete && pending && current == m.from && next == m.state) {
        g_hostPerformed.erase(fsm);
        CompleteNow(p, "at the host's completion");
    } else if (!complete && !pending && current == m.from && p->m_oBehavior) {
        uint32_t taken = SetStateHook(p->m_oBehavior, NameFrom(m.state), NameFrom(m.transition), m.flags & 1, (m.flags & 2) >> 1, (m.flags & 4) >> 2);
        if (!!taken != !!(m.flags & 8)) {
            Log("placeable: WARNING %s: the host's change %s -> %s %s there, %s here", m.path.c_str(), m.from.c_str(), m.state.c_str(),
                (m.flags & 8) ? "taken" : "refused", taken ? "taken" : "refused");
            net::Diverged("a placeable's change taken otherwise than on the host");
        }
        bool const oursPending = fsm->PendingStateChange && fsm->PendingState;
        if (taken && (m.flags & 16) && oursPending) CompleteNow(p, "at the host's change: completed in its call there");
        else if (taken && !(m.flags & 16) && oursPending) g_hostPerformed.insert(fsm);
        else if (taken && !(m.flags & 16) && !oursPending) {
            Log("placeable: WARNING %s: the host's change %s -> %s completed in its call here, not there", m.path.c_str(), m.from.c_str(), m.state.c_str());
            net::Diverged("a placeable's change completed in its call here, not on the host");
        }
    } else if (!(!complete && pending && next == m.state)) {
        Log("placeable: WARNING %s: the host's %s %s -> %s, ours is %s (pending %s)", m.path.c_str(), complete ? "completion" : "change",
            m.from.c_str(), m.state.c_str(), current.c_str(), next.c_str());
        net::Diverged("a placeable's state before the host's change isn't the host's");
    }
    g_applying = false;
}

void NewWorld() {
    if (g_inPassTaken || g_inPassMissing)
        Log("placeable: the last world's changes in the passes: the host's taken here %u (completed at the host's %u, held for its "
            "completion %u, our in-call completions dropped %u), ours without the host's %u",
            g_inPassTaken, g_inPassCompletedNow, g_inPassHeld, g_inPassDropped, g_inPassMissing);
    g_inPassTaken = g_inPassCompletedNow = g_inPassHeld = g_inPassDropped = g_inPassMissing = 0;
    g_hostPerformed.clear();
    g_held.clear();
    g_completedAhead.clear();
}

void OnDrivenEnd() {
    std::map<UObject*, mecoop::ObjRef<>> held;
    held.swap(g_held);
    for (auto const& [o, ref] : held) {
        if (!ref.Get()) continue;
        auto* p = static_cast<ABioArtPlaceable*>(o);
        if (p->FSM && p->FSM->PendingStateChange && p->FSM->PendingState) CompleteNow(p, "as our world runs on its own again");
    }
}

bool Install() {
    g_base = reinterpret_cast<uintptr_t>(GetModuleHandleW(nullptr));
    if (!loaderguard::Available())
        return Log("placeable: WARNING the loader has no MECoopLoaderEnter/Leave (older loader): placeables not hooked"), false;
    auto** fsm = reinterpret_cast<void**>(g_base + kFsmVtableRva);
    if (reinterpret_cast<uintptr_t>(fsm[kTransitionCompleteSlot]) != g_base + kTransitionCompleteRva)
        return Log("placeable: WARNING BioFSMComponent +0x2c0 isn't the supported build's TransitionComplete: placeables not hooked"), false;
    for (uintptr_t rva : kBehaviorVtableRvas)
        if (reinterpret_cast<uintptr_t>(reinterpret_cast<void**>(g_base + rva)[kSetStateSlot]) != g_base + kSetStateRva)
            return Log("placeable: WARNING a placeable behaviour's +0x610 (vtable rva 0x%llx) isn't the supported build's SetState: placeables not hooked",
                       static_cast<unsigned long long>(rva)),
                   false;
    if (!wrap::Wrap(g_setUp, &SetUpWrapper))
        return Log("placeable: WARNING BioArtPlaceableBehavior.InitializeRunTimeOnlyTransients not found: placeables not hooked"), false;
    g_complete = reinterpret_cast<CompleteFn>(fsm[kTransitionCompleteSlot]);
    g_setState = reinterpret_cast<SetStateFn>(g_base + kSetStateRva);
    WriteSlot(&fsm[kTransitionCompleteSlot], reinterpret_cast<void*>(&CompleteHook));
    g_fsmVtable = fsm;
    for (uintptr_t rva : kBehaviorVtableRvas) {
        auto** vtable = reinterpret_cast<void**>(g_base + rva);
        WriteSlot(&vtable[kSetStateSlot], reinterpret_cast<void*>(&SetStateHook));
        g_behaviorVtables.push_back(vtable);
    }
    for (uintptr_t rva : kTickSlotRvas)
        if (reinterpret_cast<uintptr_t>(*reinterpret_cast<void**>(g_base + rva)) != g_base + kTickRva)
            return Log("placeable: WARNING a placeable table's tick slot (rva 0x%llx) isn't the supported build's: placeables' removals not hooked",
                       static_cast<unsigned long long>(rva)),
                   false;
    g_tick = reinterpret_cast<TickFn>(g_base + kTickRva);
    for (uintptr_t rva : kTickSlotRvas) {
        auto** slot = reinterpret_cast<void**>(g_base + rva);
        WriteSlot(slot, reinterpret_cast<void*>(&TickHook));
        g_tickSlots.push_back(slot);
    }
    Log("placeable: TransitionComplete, %zu behaviours' SetState and %zu tables' tick hooked, set-ups marked", g_behaviorVtables.size(),
        g_tickSlots.size());
    return true;
}

void Uninstall() {
    if (g_fsmVtable) WriteSlot(&g_fsmVtable[kTransitionCompleteSlot], reinterpret_cast<void*>(g_complete));
    for (void** vtable : g_behaviorVtables) WriteSlot(&vtable[kSetStateSlot], reinterpret_cast<void*>(g_setState));
    for (void** slot : g_tickSlots) WriteSlot(slot, reinterpret_cast<void*>(g_tick));
    g_tickSlots.clear();
    g_fsmVtable = nullptr;
    g_behaviorVtables.clear();
    wrap::Unwrap(g_setUp);
}

}
