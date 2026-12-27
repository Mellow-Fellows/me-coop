// Copyright © 2026 Konstantin Köppe and Dominik König (Mellow Fellows) and contributors (see CONTRIBUTORS)
// SPDX-License-Identifier: LicenseRef-MellowFellows-Noncommercial-1.0
// See LICENSE.md.
#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

#include "game/engine_table.hpp"

class ULevelStreaming;

namespace collect {

constexpr uintptr_t kBlockStepRva = mecoop::engine::kSync.blockStepCollectReturn;

void Run(bool fullPurge, char const* why);

bool Allow(uintptr_t callerRva, bool fullPurge);

void AtHostItem(bool fullPurge);

uint32_t EngineUnloads();

void PendingUnloads(std::vector<ULevelStreaming*>* out);
bool OnPendingList(ULevelStreaming const* level);
bool PendingIs(std::vector<ULevelStreaming*> const& set);
void PlantFlip(std::vector<std::string> levels, unsigned ms, bool show);

void ArmPurge(std::vector<ULevelStreaming*> set);
bool Armed();
struct OwnRun {
    uint32_t levels = 0;
    uint32_t callerRva = 0;
    bool fullPurge = false;
};
bool TakeRun(OwnRun* out);
bool RunWaiting();
void Disarm();

unsigned Calls();

void HostCollected();

void PlantNext(bool fullPurge);
void FrameStart();

}
