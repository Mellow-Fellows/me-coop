// Copyright © 2026 Konstantin Köppe and Dominik König (Mellow Fellows) and contributors (see CONTRIBUTORS)
// SPDX-License-Identifier: LicenseRef-MellowFellows-Noncommercial-1.0
// See LICENSE.md.
#pragma once

#include <cstdint>
#include <string>
#include <vector>

class UBioSFPanel;

namespace boxlook {

enum class TabState : uint8_t {
    NotYet,
    Ready,
    CatchingUp,
    OutOfSync,
};

char const* TabText(TabState state);
std::wstring ShownTabText(TabState state);

struct Look {
    UBioSFPanel* panel = nullptr;
    uint8_t shepard = 0;
    uint8_t players[2] = {};
    struct TabSlot {
        std::wstring name;
        uint8_t slot = 0;
        TabState state = TabState::NotYet;
    };
    bool tab = false;
    std::vector<TabSlot> slots;
};
std::string TabWords(Look const& look, char const* separator);

void Apply(Look const& look);

std::string TabStatus();

std::string Status();

void Remove();

}
