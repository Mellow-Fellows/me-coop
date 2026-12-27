// Copyright © 2026 Konstantin Köppe and Dominik König (Mellow Fellows) and contributors (see CONTRIBUTORS)
// SPDX-License-Identifier: LicenseRef-MellowFellows-Noncommercial-1.0
// See LICENSE.md.
#include "core/loader/story_hooks.hpp"

#include <atomic>
#include <iterator>
#include <map>
#include <type_traits>
#include <utility>

#include "LESDK/Headers.hpp"
#include "SPI.h"
#include "core/base/engine_image.hpp"
#include "core/base/log.hpp"
#include "core/base/module_api.hpp"
#include "core/loader/import_slot.hpp"
#include "game/engine_table.hpp"
#include "game/story_hooks.hpp"

namespace mecoop::story {
namespace {

using engine::kStoryHooks;
using engine::kSync;

Host g_host{};
uintptr_t g_base = 0;

struct Guard {
    Guard() { ++*g_host.depth; }
    ~Guard() { --*g_host.depth; }
};

template <class F>
void Each(F const& f) {
    for (size_t i = 0; Callbacks const* m = g_host.module(i); ++i) f(*m);
}

uintptr_t Caller(void* returnAddress) { return reinterpret_cast<uintptr_t>(returnAddress) - g_base; }

using ActivateEventFn = void(UObject* self, UObject* originator, UObject* instigator, void* indices, unsigned long pushTop, unsigned long fromQueued);
ActivateEventFn* g_activateEvent = nullptr;

void ActivateEventHook(UObject* self, UObject* originator, UObject* instigator, void* indices, unsigned long pushTop, unsigned long fromQueued) {
    Guard const guard;
    bool allow = true;
    Each([&](Callbacks const& m) {
        if (m.activateEvent && !m.activateEvent(self, originator, instigator, indices, pushTop != 0, fromQueued != 0)) allow = false;
    });
    if (allow) g_activateEvent(self, originator, instigator, indices, pushTop, fromQueued);
}

MECoopSequenceUpdateFn* g_sequenceUpdate = nullptr;
uint32_t g_sequenceDepth = 0;

uint32_t SequenceUpdateHook(UObject* self, float deltaSeconds) {
    Guard const guard;
    uint32_t const depth = g_sequenceDepth++;
    uint32_t done = 0;
    bool handled = false;
    for (size_t i = 0; !handled; ++i) {
        Callbacks const* const m = g_host.module(i);
        if (!m) break;
        handled = m->sequenceUpdate && m->sequenceUpdate(self, deltaSeconds, depth, g_sequenceUpdate, &done);
    }
    if (!handled) done = g_sequenceUpdate(self, deltaSeconds);
    --g_sequenceDepth;
    return done;
}

using AddToWorldFn = uintptr_t(uintptr_t world, uintptr_t level, uintptr_t offset, uintptr_t noTimeLimit, uintptr_t timeSpent);
using RemoveFromWorldFn = uintptr_t(uintptr_t world, uintptr_t level, uintptr_t a3, uintptr_t a4);
AddToWorldFn* g_addToWorld = nullptr;
RemoveFromWorldFn* g_removeFromWorld = nullptr;

void NotifyLevelVisibility(uintptr_t world, uintptr_t level, bool add, bool after) {
    if (!(*g_host.hooks & g_host.bits.levelVisibility)) return;
    Each([&](Callbacks const& m) {
        if (m.levelVisibility) m.levelVisibility(reinterpret_cast<UObject*>(world), reinterpret_cast<UObject*>(level), add, after);
    });
}
uintptr_t AddToWorldHook(uintptr_t world, uintptr_t level, uintptr_t offset, uintptr_t noTimeLimit, uintptr_t timeSpent) {
    Guard const guard;
    NotifyLevelVisibility(world, level, true, false);
    uintptr_t const r = g_addToWorld(world, level, offset, noTimeLimit, timeSpent);
    NotifyLevelVisibility(world, level, true, true);
    return r;
}
uintptr_t RemoveFromWorldHook(uintptr_t world, uintptr_t level, uintptr_t a3, uintptr_t a4) {
    Guard const guard;
    NotifyLevelVisibility(world, level, false, false);
    uintptr_t const r = g_removeFromWorld(world, level, a3, a4);
    NotifyLevelVisibility(world, level, false, true);
    return r;
}

using CollectGarbageFn = uintptr_t(uintptr_t keepFlags, uintptr_t fullPurge, uintptr_t a3, uintptr_t a4);
CollectGarbageFn* g_collectGarbage = nullptr;

uintptr_t CollectGarbageHook(uintptr_t keepFlags, uintptr_t fullPurge, uintptr_t a3, uintptr_t a4) {
    uintptr_t const caller = Caller(__builtin_return_address(0));
    bool const full = (fullPurge & 0xffffffff) != 0;
    Guard const guard;
    for (size_t i = 0; Callbacks const* m = g_host.module(i); ++i)
        if (m->allowCollect && !m->allowCollect(caller, full)) return 0;
    Each([&](Callbacks const& m) {
        if (m.garbageCollect) m.garbageCollect(caller, full, false);
    });
    uintptr_t const r = g_collectGarbage(keepFlags, fullPurge, a3, a4);
    Each([&](Callbacks const& m) {
        if (m.garbageCollect) m.garbageCollect(caller, full, true);
    });
    return r;
}

using RandomVariableFn = void*(UObject* self);
RandomVariableFn* g_randomInt = nullptr;
RandomVariableFn* g_randomFloat = nullptr;

void* RandomVariable(RandomVariableFn* original, UObject* self) {
    Guard const guard;
    void* const value = original(self);
    if (value)
        Each([&](Callbacks const& m) {
            if (m.randomVariable) m.randomVariable(self, value);
        });
    return value;
}
void* RandomIntHook(UObject* self) { return RandomVariable(g_randomInt, self); }
void* RandomFloatHook(UObject* self) { return RandomVariable(g_randomFloat, self); }

using RandFn = int (*)();
RandFn g_rand = nullptr;
DWORD g_gameThread = 0;

int RandHook() {
    if (GetCurrentThreadId() == g_gameThread) {
        uintptr_t const site = Caller(__builtin_return_address(0));
        Guard const guard;
        int value;
        for (size_t i = 0; Callbacks const* m = g_host.module(i); ++i)
            if (m->rand && m->rand(site, &value)) return value;
    }
    return g_rand();
}

void HookRand() {
    if (g_rand) return;
    void** const slot = loader::ImportSlot("MECoopLoader_Rand", L"ucrtbase.dll", "rand");
    if (!slot) return Log("MECoopLoader_Rand: WARNING no slot of rand found; not hooked");
    g_rand = reinterpret_cast<RandFn>(*slot);
    if (!loader::SetSlot(slot, reinterpret_cast<void*>(&RandHook))) {
        g_rand = nullptr;
        return Log("MECoopLoader_Rand: WARNING the import slot can't be written");
    }
    *g_host.hooks |= g_host.bits.rand;
    Log("MECoopLoader_Rand: the import slot answered by the modules on the game thread");
}

using GetTimeSecondsFn = float(UObject* world);
GetTimeSecondsFn* g_getTimeSeconds = nullptr;
uintptr_t g_clockSites[std::extent_v<decltype(engine::StoryHooks::kismetClock)>] = {};
std::atomic<bool> g_clockOn{false};
float g_clock = 0;

float GetTimeSecondsHook(UObject* world) {
    if (g_clockOn.load(std::memory_order_relaxed)) {
        auto const site = reinterpret_cast<uintptr_t>(__builtin_return_address(0));
        for (uintptr_t kismet : g_clockSites)
            if (site == kismet) return g_clock;
    }
    return g_getTimeSeconds(world);
}

template <class Fn>
bool Detour(char const* name, uintptr_t rva, Fn* hook, Fn** original);

using StartConversationFn = unsigned(UObject* self, UObject* conversation, UObject* owner, UObject* target);
using EndConversationFn = void(UObject* self);
StartConversationFn* g_startConversation = nullptr;
EndConversationFn* g_endConversation = nullptr;

bool NotifyConversation(UObject* world, UObject* conversation, UObject* owner, UObject* target, MECoopConversationPhase phase) {
    bool allow = true;
    Each([&](Callbacks const& m) {
        if (m.conversation && !m.conversation(world, conversation, owner, target, phase)) allow = false;
    });
    return allow;
}
unsigned StartConversationHook(UObject* self, UObject* conversation, UObject* owner, UObject* target) {
    Guard const guard;
    Each([&](Callbacks const& m) {
        if (m.conversationTarget) target = m.conversationTarget(self, conversation, owner, target);
    });
    if (!NotifyConversation(self, conversation, owner, target, MECoopConversationPhase::BeforeStart)) return 0;
    unsigned const started = g_startConversation(self, conversation, owner, target);
    NotifyConversation(self, conversation, owner, target, MECoopConversationPhase::AfterStart);
    return started;
}
void EndConversationHook(UObject* self) {
    Guard const guard;
    if (!NotifyConversation(self, nullptr, nullptr, nullptr, MECoopConversationPhase::BeforeEnd)) return;
    g_endConversation(self);
    NotifyConversation(self, nullptr, nullptr, nullptr, MECoopConversationPhase::AfterEnd);
}

using ConversationTestFn = uint32_t(UObject* conversation, int32_t isEntry, int32_t index);
ConversationTestFn* g_conversationTest = nullptr;
uint32_t ConversationTestHook(UObject* conversation, int32_t isEntry, int32_t index) {
    Guard const guard;
    uint32_t const own = g_conversationTest(conversation, isEntry, index) ? 1 : 0;
    uint32_t answer = own;
    bool replaced = false;
    Each([&](Callbacks const& m) {
        if (m.conversationTest && m.conversationTest(conversation, isEntry, index, own, &answer)) replaced = true;
    });
    return replaced ? (answer ? 1 : 0) : own;
}

using ReleaseActiveFn = uintptr_t(UObject* behavior);
ReleaseActiveFn* g_releaseActive = nullptr;
uintptr_t ReleaseActiveHook(UObject* behavior) {
    if (Caller(__builtin_return_address(0)) != kStoryHooks.startCheck.at) return g_releaseActive(behavior);
    Guard const guard;
    uint32_t answer = 0;
    for (size_t i = 0; Callbacks const* m = g_host.module(i); ++i)
        if (m->startCheck && m->startCheck(behavior, true, &answer)) return answer ? 1 : 0;
    uintptr_t const r = g_releaseActive(behavior);
    answer = static_cast<uint32_t>(r) ? 1 : 0;
    Each([&](Callbacks const& m) {
        if (m.startCheck) m.startCheck(behavior, false, &answer);
    });
    return r;
}

using StartReadyFn = uint32_t(UObject* conversation, UObject* owner, UObject* player, float delta);
StartReadyFn* g_startReady = nullptr;
uint32_t StartReadyHook(UObject* conversation, UObject* owner, UObject* player, float delta) {
    uintptr_t const at = Caller(__builtin_return_address(0));
    bool kept = false;
    {
        Guard const guard;
        uint32_t none = 0;
        Each([&](Callbacks const& m) {
            if (m.startReady && m.startReady(conversation, true, &none)) kept = true;
        });
    }
    uint32_t own = !kept && g_startReady(conversation, owner, player, delta) ? 1 : 0;
    bool asks = false;
    for (engine::CallOf const& c : kStoryHooks.startReady) asks = asks || at == c.at;
    if (!asks) return own;
    Guard const guard;
    uint32_t answer = own;
    bool replaced = false;
    Each([&](Callbacks const& m) {
        uint32_t theirs = own;
        if (m.startReady && m.startReady(conversation, false, &theirs)) answer = theirs, replaced = true;
    });
    if (!replaced || !answer) return replaced ? 0 : own;
    constexpr float kPastTheWait = 1000;
    for (int i = 0; !own && i < 2; ++i) own = g_startReady(conversation, owner, player, kPastTheWait) ? 1 : 0;
    return 1;
}

using Transition = MECoopConversationTransition;
using TransitionFn = uint32_t(UObject* conversation, int32_t arg);
constexpr size_t kTransitions = static_cast<size_t>(Transition::Count);
TransitionFn* g_transitions[kTransitions] = {};
template <size_t K>
uint32_t TransitionHook(UObject* conversation, int32_t arg) {
    constexpr auto kind = static_cast<Transition>(K);
    constexpr bool takesOne = kind == Transition::SelectReply || kind == Transition::QueueReply || kind == Transition::FinishEntryNode;
    if (!(*g_host.hooks & g_host.bits.conversationTransition)) return g_transitions[K](conversation, arg);
    Guard const guard;
    int32_t const shown = takesOne ? arg : -1;
    uint32_t result = 0;
    size_t asked = 0;
    bool run = true;
    for (; Callbacks const* const m = g_host.module(asked); ++asked) {
        result = 0;
        if (m->conversationTransition && !m->conversationTransition(conversation, kind, shown, false, &result)) {
            run = false;
            break;
        }
    }
    if (run) result = g_transitions[K](conversation, arg);
    for (size_t i = 0; i < asked; ++i) {
        Callbacks const* const m = g_host.module(i);
        uint32_t seen = result;
        if (m && m->conversationTransition) m->conversationTransition(conversation, kind, shown, true, &seen);
    }
    return result;
}
template <size_t... K>
bool HookTransitions(std::index_sequence<K...>) {
    static constexpr char const* kNames[] = {"MECoopLoader_SelectReply", "MECoopLoader_QueueReply",      "MECoopLoader_FinishSelectedReply",
                                             "MECoopLoader_SkipNode",    "MECoopLoader_FinishEntryNode", "MECoopLoader_SelectInterruption"};
    static_assert(std::size(kNames) == kTransitions);
    return (Detour(kNames[K], kStoryHooks.conversationTransitions[K].function, &TransitionHook<K>, &g_transitions[K]) & ...);
}

using ObjectRefFn = UObject**(UObject* self, int index);
ObjectRefFn* g_playerVariable = nullptr;
ObjectRefFn* g_findByTag = nullptr;
ObjectRefFn* g_findByTagList = nullptr;

std::map<std::pair<void const*, int>, UObject*> g_playerSlots;

UObject** PlayerVariableHook(UObject* self, int index) {
    Guard const guard;
    UObject** ref = g_playerVariable(self, index);
    if (!ref || !*ref) return ref;
    UObject* value = *ref;
    Each([&](Callbacks const& m) {
        if (m.playerVariable) value = m.playerVariable(self, value);
    });
    if (value == *ref) return ref;
    UObject*& slot = g_playerSlots[{self, index}];
    slot = value;
    return &slot;
}

UObject** ReadFindByTag(ObjectRefFn* original, UObject* self, int index) {
    Guard const guard;
    UObject** ref = nullptr;
    for (size_t i = 0; Callbacks const* m = g_host.module(i); ++i)
        if (m->findByTag && m->findByTag(self, index, &ref)) return ref;
    ref = original(self, index);
    Each([&](Callbacks const& m) {
        if (m.findByTag) m.findByTag(self, index, nullptr);
    });
    return ref;
}
UObject** FindByTagHook(UObject* self, int index) { return ReadFindByTag(g_findByTag, self, index); }
UObject** FindByTagListHook(UObject* self, int index) { return ReadFindByTag(g_findByTagList, self, index); }

using DestroyActorFn = uint32_t(void* world, UObject* actor, uint32_t netForce, uint32_t modifyLevel);
DestroyActorFn* g_destroyActor = nullptr;

uint32_t DestroyActorHook(void* world, UObject* actor, uint32_t netForce, uint32_t modifyLevel) {
    uintptr_t const caller = Caller(__builtin_return_address(0));
    Guard const guard;
    for (size_t i = 0; Callbacks const* m = g_host.module(i); ++i)
        if (m->allowDestroy && !m->allowDestroy(actor, caller)) return 0;
    return g_destroyActor(world, actor, netForce, modifyLevel);
}

bool Holds(engine::StoryHook hook, char const* name) {
    static engine::Image const image(reinterpret_cast<uint8_t const*>(g_base), g_base);
    if (engine::Holds(image, kSync, kStoryHooks, hook)) return true;
    Log("%s: WARNING the function, its slot or its calls aren't where expected (another build?): not hooked", name);
    return false;
}

template <class Fn>
bool Detour(char const* name, uintptr_t rva, Fn* hook, Fn** original) {
    bool const ok = g_host.spi->InstallHook(name, reinterpret_cast<void*>(g_base + rva), reinterpret_cast<void*>(hook), reinterpret_cast<void**>(original)) == SPIReturn::Success;
    Log("%s hook at rva 0x%llx: %s", name, static_cast<unsigned long long>(rva), ok ? "ok" : "WARNING FAILED");
    return ok;
}

template <class Fn>
void Hook(engine::StoryHook which, char const* name, uint32_t bit, uintptr_t function, Fn* hook, Fn** original) {
    if (Holds(which, name) && Detour(name, function, hook, original)) *g_host.hooks |= bit;
}

}

Callbacks Resolve(HMODULE module) {
    Callbacks c;
    auto const find = [&](char const* name, auto*& callback) {
        callback = reinterpret_cast<std::remove_reference_t<decltype(callback)>>(GetProcAddress(module, name));
    };
    find(MECOOP_MODULE_ACTIVATEEVENT, c.activateEvent);
    find(MECOOP_MODULE_SEQUENCEUPDATE, c.sequenceUpdate);
    find(MECOOP_MODULE_LEVELVISIBILITY, c.levelVisibility);
    find(MECOOP_MODULE_GARBAGECOLLECT, c.garbageCollect);
    find(MECOOP_MODULE_ALLOWCOLLECT, c.allowCollect);
    find(MECOOP_MODULE_ALLOWDESTROY, c.allowDestroy);
    find(MECOOP_MODULE_RANDOMVARIABLE, c.randomVariable);
    find(MECOOP_MODULE_RAND, c.rand);
    find(MECOOP_MODULE_CONVERSATION, c.conversation);
    find(MECOOP_MODULE_CONVERSATIONTARGET, c.conversationTarget);
    find(MECOOP_MODULE_CONVERSATIONTEST, c.conversationTest);
    find(MECOOP_MODULE_CONVERSATIONTRANSITION, c.conversationTransition);
    find(MECOOP_MODULE_STARTCHECK, c.startCheck);
    find(MECOOP_MODULE_STARTREADY, c.startReady);
    find(MECOOP_MODULE_PLAYERVARIABLE, c.playerVariable);
    find(MECOOP_MODULE_FINDBYTAG, c.findByTag);
    find(MECOOP_MODULE_PROCESSINTERNALEND, c.processInternalEnd);
    return c;
}

void BeforeUnload() { g_clockOn.store(false, std::memory_order_relaxed); }

void MapLoaded() { g_playerSlots.clear(); }

void Install(Host const& host) {
    g_host = host;
    g_base = reinterpret_cast<uintptr_t>(GetModuleHandleW(nullptr));
    g_gameThread = GetCurrentThreadId();
    Bits const& bits = host.bits;
    using enum engine::StoryHook;
    Hook(ActivateEvent, "MECoopLoader_ActivateEvent", bits.activateEvent, kSync.activateEvent.function, &ActivateEventHook, &g_activateEvent);
    Hook(SequenceUpdate, "MECoopLoader_SequenceUpdate", bits.sequenceUpdate, kSync.updateOp.function, &SequenceUpdateHook, &g_sequenceUpdate);
    Hook(RandomInt, "MECoopLoader_RandomInt", bits.randomInt, kStoryHooks.randomInt.function, &RandomIntHook, &g_randomInt);
    Hook(RandomFloat, "MECoopLoader_RandomFloat", bits.randomFloat, kStoryHooks.randomFloat.function, &RandomFloatHook, &g_randomFloat);
    for (size_t i = 0; i < std::size(g_clockSites); ++i) g_clockSites[i] = g_base + kStoryHooks.kismetClock[i].at;
    Hook(KismetClock, "MECoopLoader_KismetClock", bits.kismetClock, kStoryHooks.getTimeSeconds, &GetTimeSecondsHook, &g_getTimeSeconds);
    if (Holds(LevelVisibility, "MECoopLoader_LevelVisibility")) {
        bool const add = Detour("MECoopLoader_AddToWorld", kStoryHooks.addToWorld, &AddToWorldHook, &g_addToWorld);
        bool const remove = Detour("MECoopLoader_RemoveFromWorld", kStoryHooks.removeFromWorld, &RemoveFromWorldHook, &g_removeFromWorld);
        if (add && remove) *host.hooks |= bits.levelVisibility;
    }
    Hook(GarbageCollect, "MECoopLoader_GarbageCollect", bits.garbageCollect, kSync.collectGarbage, &CollectGarbageHook, &g_collectGarbage);
    Hook(DestroyActor, "MECoopLoader_DestroyActor", bits.destroyActor, kStoryHooks.destroyActor, &DestroyActorHook, &g_destroyActor);
    Hook(StartConversation, "MECoopLoader_StartConversation", bits.startConversation, kStoryHooks.startConversation.function, &StartConversationHook, &g_startConversation);
    Hook(EndConversation, "MECoopLoader_EndConversation", bits.endConversation, kStoryHooks.endConversation.function, &EndConversationHook, &g_endConversation);
    Hook(ConversationTest, "MECoopLoader_ConversationTest", bits.conversationTest, kStoryHooks.conversationTest, &ConversationTestHook, &g_conversationTest);
    Hook(StartCheck, "MECoopLoader_StartCheck", bits.startCheck, kStoryHooks.releaseActive.function, &ReleaseActiveHook, &g_releaseActive);
    Hook(PlayerVariable, "MECoopLoader_PlayerVariable", bits.playerVariable, kStoryHooks.playerVariable.function, &PlayerVariableHook, &g_playerVariable);
    Hook(FindByTag, "MECoopLoader_FindByTag", bits.findByTag, kStoryHooks.findByTag.function, &FindByTagHook, &g_findByTag);
    Hook(FindByTagList, "MECoopLoader_FindByTagList", bits.findByTagList, kStoryHooks.findByTagList.function, &FindByTagListHook, &g_findByTagList);
    if constexpr (!kStoryHooks.startReady.empty())
        Hook(StartReady, "MECoopLoader_StartReady", bits.startReady, kStoryHooks.startReady.front().function, &StartReadyHook, &g_startReady);
    static_assert(kStoryHooks.conversationTransitions.empty() || kStoryHooks.conversationTransitions.size() == kTransitions);
    if (!kStoryHooks.conversationTransitions.empty()) {
        if (Holds(ConversationTransitions, "MECoopLoader_ConversationTransitions") && HookTransitions(std::make_index_sequence<kTransitions>{}))
            *host.hooks |= bits.conversationTransition;
    }
    HookRand();
}

}

MECOOP_MODULE_EXPORT uint32_t MECoopLoaderCollectGate() { return 1; }
MECOOP_MODULE_EXPORT uint32_t MECoopLoaderDestroyGate() { return mecoop::story::g_destroyActor ? 1u : 0u; }
MECOOP_MODULE_EXPORT void MECoopLoaderSetKismetClock(bool on, float timeSeconds) {
    mecoop::story::g_clock = timeSeconds;
    mecoop::story::g_clockOn.store(on, std::memory_order_relaxed);
}
