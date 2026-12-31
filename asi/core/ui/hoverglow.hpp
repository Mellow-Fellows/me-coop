// Copyright © 2026 Konstantin Köppe and Dominik König (Mellow Fellows) and contributors (see CONTRIBUTORS)
// SPDX-License-Identifier: LicenseRef-MellowFellows-Noncommercial-1.0
// See LICENSE.md.
#pragma once

#include <cstddef>
#include <cstdint>
#include <span>
#include <string>

#include "core/ui/gfx.hpp"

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
    char const* label = nullptr;
    bool matrix = false;
    bool off = false;
    bool inPlace = false;
    uint32_t light = 0;
    char const* keep = nullptr;
};

constexpr int kChannels = 2;
constexpr int kOwn = kChannels;
void Show(UBioSFPanel* panel, Look const* look, uint32_t rgb, int channel);
void Remove(UBioSFPanel* panel);
void Remove(UBioSFPanel* panel, int channel);
void Turn(int channel, UBioSFPanel* panel);
void Uninstall();

bool Visible(flash::Movie const& m, std::string const& path);
bool Hit(flash::Movie const& m, std::string const& path, float x, float y);

struct Screen {
    char const* panel;
    bool (*under)(flash::Movie const& m, float x, float y, Look* look);
};
void ShowUnder(int channel, UBioSFPanel* panel, float x, float y, uint32_t rgb, std::span<Screen const> screens);
std::string const& Over(int channel);

}
