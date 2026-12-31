// Copyright © 2026 Konstantin Köppe and Dominik König (Mellow Fellows) and contributors (see CONTRIBUTORS)
// SPDX-License-Identifier: LicenseRef-MellowFellows-Noncommercial-1.0
// See LICENSE.md.
#pragma once

#include "core/base/engine_table.hpp"

namespace mecoop::engine {

inline constexpr Globals kGlobals{
    .objects = {Global::Find::RipRelative, "48 8B 05 ?? ?? ?? ?? 4D 8B 0C ?? 4D 85 C9", 0x1770670},
    .namePools = {Global::Find::RipRelative, "4C 8D 25 ?? ?? ?? ?? 33 F6 49 8B E9", 0x16a2090},
    .nameInit = {Global::Find::PostHook, "54 41 55 41 56 41 57 48 81 EC 00 07 00 00", 0xdd800},
    .malloc = {Global::Find::RipRelative, "48 8B 0D ?? ?? ?? ?? 48 8B 01 44 8B C3 48 8B D7", 0x16b6700},
    .engine = {Global::Find::RipRelative, "48 8B 05 ?? ?? ?? ?? 83 A0 ?? ?? ?? ?? DF E8", 0x17813e8},
    .world = {Global::Find::RipRelative, "48 8B 0D ?? ?? ?? ?? E8 ?? ?? ?? ?? 85 C0 0F 84 ?? ?? ?? ?? 33 D2", 0x1783b48},
    .processEvent = {Global::Find::PostHook, "57 48 81 EC 90 00 00 00 48 8D 6C 24 ?? 48 C7 45 ?? FE FF FF FF", 0x12dd20},
    .processInternal = {Global::Find::PostHook, "48 81 EC 88 00 00 00 48 8B 05 ?? ?? ?? ?? 48 33 C4 48 89 44 24 ?? 48 8B 01", 0x12e060},
    .natives = {Global::Find::Fixed, nullptr, 0x16dd3c0},
    .rvaMustMatch = false,
    .callsSeeState = true,
};

inline constexpr Sync kSync{
    .worldTickReturn = 0x41b2be,
    .newKismetTicking = 0x167b770,
    .streamingGate = 0x16be7dc,
    .randomSeed = 0x16c895c,
    .objectLoaderDepth = 0x16f0590,
    .textureStreaming = 0x17933c8,
    .textureStreamingBusy = 0x28,

    .sequence = 0x10f76b0,
    .prefabSequence = 0x10f7bd0,
    .prefabSequenceContainer = 0x10f80f0,
    .sequenceReference = 0x1105de8,
    .updateOp = {0x400, 0x10f76b0, 0x547ac0},
    .activated = {0x408, 0x10f76b0, 0x518640},
    .deActivated = {0x410, 0x10bec20, 0x3d7f10},
    .activateEvent = {0x488, 0x105e390, 0x510f30},
    .checkActivate = {0x470, 0x105e390, 0x51acc0},
    .queueSequenceOp = {0x488, 0x10f76b0, 0x53e280},
    .queueDelayed = {0x490, 0x10f76b0, 0x53e160},
    .receivedImpulse = {0x420, 0x10f76b0, 0x538b60},
    .delayedImpulseReturn = 0x51caeb,
    .followsUses = false,
    .setVars = {0x3b8, 0x10f76b0, 0x53f1c0},
    .spawned = {0x478, 0x110c070, 0x53fa90},
    .spawnedOther = 0x53fb20,
    .storyFloatPublish = 0xabdfb0,
    .storyIntPublish = 0xabe1f0,
    .conversationEndUpdateReturn = 0xc7d3bd,

    .stepInterp = {0x498, 0x10bec20, 0x3eee60},
    .updateInterp = {0x4a0, 0x10bec20, 0x3f1eb0},
    .preloadQueueReturn = 0x3f200b,
    .trackStepQueueReturn = kNotInThisGame,
    .restartJumpReturn = 0xcb6dcf,
    .restartPlayReturn = 0xcb6dd7,
    .playJumpReturn = 0x3e9489,
    .skippedNodeRunsToEnd = false,
    .findInterpMoveTrack = {0x450, 0xfd3fd0, 0x3da200},
    .performPhysics = {0x4d8, 0xfd3fd0, 0x4ba110},

    .asyncQueue = 0x17706b0,
    .asyncEntrySize = 0x88,
    .asyncEntryName = 8,
    .pendingUnloads = 0x1783ba8,
    .worldPersistentLevel = 0x88,
    .worldPendingLevel = 0xa0,
    .collectWaitsForAttach = true,
    .levelActors = 0x60,
    .levelGameSequences = 0xe8,
    .levelKismetAttached = 0x328,
    .loadedFromPackage = 0x0007000000000000ull,
    .collectGarbage = 0x172820,
    .collectKeep = 0x0400000000000000ull,
    .periodicCollectReturn = 0x414e18,
    .blockStepCollectReturn = 0x3cab16,
};

}
