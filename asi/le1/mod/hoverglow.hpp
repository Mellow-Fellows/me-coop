// Copyright © 2026 Konstantin Köppe and Dominik König (Mellow Fellows) and contributors (see CONTRIBUTORS)
// SPDX-License-Identifier: LicenseRef-MellowFellows-Noncommercial-1.0
// See LICENSE.md.
#pragma once

#include <cstddef>
#include <cstdint>
#include <string>

class UBioSFPanel;

namespace hoverglow {

struct Look {
    std::string holder;
    std::string element;
    char const* symbol = nullptr;
    char const* frame = nullptr;
    char const* play = nullptr;
    char const* sub = nullptr;
    char const* subFrame = nullptr;
    char const* const* hide = nullptr;
    size_t hides = 0;
    char const* text = nullptr;
    bool atY = false;
    double y = 0;
};

constexpr int kChannels = 2;
void Show(UBioSFPanel* panel, Look const* look, uint32_t rgb, int channel);
void Remove(UBioSFPanel* panel);
void Remove(UBioSFPanel* panel, int channel);

}
