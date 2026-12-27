// Copyright © 2026 Konstantin Köppe and Dominik König (Mellow Fellows) and contributors (see CONTRIBUTORS)
// SPDX-License-Identifier: LicenseRef-MellowFellows-Noncommercial-1.0
// See LICENSE.md.
#pragma once

#include <windows.h>

#include <cstddef>
#include <cstdint>

#include "core/base/story_api.hpp"

class ISharedProxyInterface;

namespace mecoop::story {

struct Callbacks {
    MECoopModuleActivateEventFn* activateEvent = nullptr;
    MECoopModuleSequenceUpdateFn* sequenceUpdate = nullptr;
    MECoopModuleLevelVisibilityFn* levelVisibility = nullptr;
    MECoopModuleGarbageCollectFn* garbageCollect = nullptr;
    MECoopModuleAllowCollectFn* allowCollect = nullptr;
    MECoopModuleAllowDestroyFn* allowDestroy = nullptr;
    MECoopModuleRandomVariableFn* randomVariable = nullptr;
    MECoopModuleRandFn* rand = nullptr;
    MECoopModuleConversationFn* conversation = nullptr;
    MECoopModuleConversationTargetFn* conversationTarget = nullptr;
    MECoopModuleConversationTestFn* conversationTest = nullptr;
    MECoopModuleConversationTransitionFn* conversationTransition = nullptr;
    MECoopModuleStartCheckFn* startCheck = nullptr;
    MECoopModuleStartReadyFn* startReady = nullptr;
    MECoopModulePlayerVariableFn* playerVariable = nullptr;
    MECoopModuleFindByTagFn* findByTag = nullptr;
    MECoopModuleProcessInternalEndFn* processInternalEnd = nullptr;
};
Callbacks Resolve(HMODULE module);

struct Bits {
    uint32_t activateEvent, sequenceUpdate, levelVisibility, garbageCollect, randomInt, randomFloat, rand, kismetClock;
    uint32_t startConversation, endConversation, conversationTest, startCheck, playerVariable, findByTag, findByTagList;
    uint32_t conversationTransition;
    uint32_t destroyActor;
    uint32_t startReady;
};
struct Host {
    ISharedProxyInterface* spi;
    Callbacks const* (*module)(size_t index);
    int* depth;
    uint32_t* hooks;
    Bits bits;
};
void Install(Host const& host);

void BeforeUnload();

void MapLoaded();

}
