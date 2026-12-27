// Copyright © 2026 Konstantin Köppe and Dominik König (Mellow Fellows) and contributors (see CONTRIBUTORS)
// SPDX-License-Identifier: LicenseRef-MellowFellows-Noncommercial-1.0
// See LICENSE.md.
#pragma once

#include "core/base/engine_table.hpp"

namespace mecoop::engine {

inline constexpr Return kConversationTestReturns[] = {0xc86e28, 0xc7f3b5, 0xc7c8c7, 0xc7d254};

inline constexpr Return kDestroyActorReturns[] = {0x503f89, 0xb488cc, 0xb584d6};

inline constexpr StoryHooks kStoryHooks{
    .randomInt = {0x400, 0x1128358, 0x528fa0},
    .randomFloat = {0x400, 0x1127b28, 0x528f50},
    .addToWorld = 0x611a40,
    .removeFromWorld = 0x61c5b0,
    .addToWorldReturns = {0x621c59, 0x621c81},
    .removeFromWorldReturns = {0x6217d4, 0x621f8c},
    .getTimeSeconds = 0x617b40,
    .kismetClock = {{0x510f30, 0x510f68}, {0x51acc0, 0x51adb2}, {0x516e50, 0x516e74}, {0x5477a0, 0x5477c7}, {0x521760, 0x521798}, {0x521760, 0x5217c1}},
    .startConversation = {0x9d8, 0x12969b0, 0xb65a50},
    .endConversation = {0x9e0, 0x12969b0, 0xb58790},
    .conversationTest = 0xc7d830,
    .releaseActive = {0x410, 0x1252b90, 0xbfbca0},
    .startCheck = {0xc969b0, 0xc96bbd},
    .playerVariable = {0x3b8, 0x112a3a8, 0x521a80},
    .findByTag = {0x3b8, 0x127b968, 0xaf2100},
    .findByTagList = {0x3b8, 0x127bd70, 0xaf25a0},
    .destroyActor = 0x3facd0,
    .conversationTestReturns = kConversationTestReturns,
    .conversationTransitions = {},
    .destroyActorReturns = kDestroyActorReturns,
    .startReady = {},
};

}
