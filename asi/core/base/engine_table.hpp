// Copyright © 2026 Konstantin Köppe and Dominik König (Mellow Fellows) and contributors (see CONTRIBUTORS)
// SPDX-License-Identifier: LicenseRef-MellowFellows-Noncommercial-1.0
// See LICENSE.md.
#pragma once

#include <cstddef>
#include <cstdint>
#include <span>

namespace mecoop::engine {

void AMissingEngineValue();

template <class Tag, class T = uintptr_t>
struct Value {
    T value;
    consteval Value(T v) : value(v) {
        if (v == 0) AMissingEngineValue();
    }
    constexpr operator T() const { return value; }
};

using Code = Value<struct CodeTag>;
using Leaf = Value<struct LeafTag>;
using Return = Value<struct ReturnTag>;
using Data = Value<struct DataTag>;
using Vtable = Value<struct VtableTag>;
using Offset = Value<struct OffsetTag, size_t>;
using Mask = Value<struct MaskTag, uint64_t>;

struct NotInThisGame {};
inline constexpr NotInThisGame kNotInThisGame{};
struct SomeGamesReturn {
    uintptr_t value;
    consteval SomeGamesReturn(uintptr_t v) : value(Return(v)) {}
    consteval SomeGamesReturn(NotInThisGame) : value(0) {}
    constexpr bool Is(uintptr_t rva) const { return value && rva == value; }
};

struct Flag {
    bool value;
    consteval Flag(bool v) : value(v) {}
    constexpr operator bool() const { return value; }
};

struct Slot {
    size_t offset;
    consteval Slot(size_t bytes) : offset(bytes) {
        if (bytes == 0 || bytes % sizeof(uint64_t) != 0) AMissingEngineValue();
    }
    constexpr size_t Index() const { return offset / sizeof(uint64_t); }
};

struct Method {
    Slot slot;
    Vtable vtable;
    Code function;
};
struct LeafMethod {
    Slot slot;
    Vtable vtable;
    Leaf function;
};

struct Call {
    Code in;
    Return at;
};

struct Global {
    enum class Find : uint8_t {
        RipRelative,
        PostHook,
        Fixed
    };
    Find find;
    char const* pattern;
    Value<struct GlobalTag> rva;
    consteval Global(Find how, char const* bytes, uintptr_t at) : find(how), pattern(bytes), rva(at) {
        if ((how == Find::Fixed) != (bytes == nullptr) || (bytes && !*bytes)) AMissingEngineValue();
    }
};

struct Globals {
    Global objects, namePools, nameInit, malloc, engine, world, processEvent, processInternal, natives;
    Flag rvaMustMatch;
    Flag callsSeeState;
};

struct Sync {
    Return worldTickReturn;
    Data newKismetTicking;
    Data streamingGate;
    Data randomSeed;
    Data objectLoaderDepth;
    Data textureStreaming;
    Slot textureStreamingBusy;

    Vtable sequence, prefabSequence, prefabSequenceContainer, sequenceReference;
    Method updateOp, activated, deActivated;
    Method activateEvent;
    Method checkActivate;
    Method queueSequenceOp, queueDelayed;
    LeafMethod receivedImpulse;
    Return delayedImpulseReturn;
    Flag followsUses;
    Method setVars;
    Method spawned;
    Code spawnedOther;
    Code storyFloatPublish, storyIntPublish;
    Return conversationEndUpdateReturn;

    Method stepInterp, updateInterp;
    Return preloadQueueReturn;
    SomeGamesReturn trackStepQueueReturn;
    Return restartJumpReturn;
    Return restartPlayReturn;
    Return playJumpReturn;
    Flag skippedNodeRunsToEnd;
    Method findInterpMoveTrack, performPhysics;

    Data asyncQueue;
    Offset asyncEntrySize, asyncEntryName;
    Data pendingUnloads;
    Offset worldPersistentLevel;
    Offset worldPendingLevel;
    Flag collectWaitsForAttach;
    Offset levelActors;
    Offset levelGameSequences;
    Offset levelKismetAttached;
    Mask loadedFromPackage;
    Code collectGarbage;
    Mask collectKeep;
    Return periodicCollectReturn;
    Return blockStepCollectReturn;
};

inline constexpr Offset kUnread = SIZE_MAX;

struct LevelRaw {
    Offset stages[9];
    Offset worldGate;
    Offset blockLists[2];
};

constexpr size_t kArrayCount = sizeof(void*);

struct CallOf {
    Code function;
    Return at;
};

struct StoryHooks {
    Method randomInt, randomFloat;
    Code addToWorld, removeFromWorld;
    Return addToWorldReturns[2], removeFromWorldReturns[2];
    Code getTimeSeconds;
    Call kismetClock[6];
    Method startConversation, endConversation;
    Code conversationTest;
    Method releaseActive;
    Call startCheck;
    Method playerVariable, findByTag, findByTagList;
    Code destroyActor;
    std::span<Return const> conversationTestReturns;
    std::span<Method const> conversationTransitions;
    std::span<Return const> destroyActorReturns;
    std::span<CallOf const> startReady;
};

struct Conversation {
    Method update, start;
    Method interrupt;
    Method skipNode;
    Code nodeSkip;
    Offset flags;
};

}
