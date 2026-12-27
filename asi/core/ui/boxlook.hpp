// Copyright © 2026 Konstantin Köppe and Dominik König (Mellow Fellows) and contributors (see CONTRIBUTORS)
// SPDX-License-Identifier: LicenseRef-MellowFellows-Noncommercial-1.0
// See LICENSE.md.
#pragma once

#include <cstdint>
#include <span>
#include <string>
#include <vector>

class UBioSFPanel;
namespace flash {
class Movie;
}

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
constexpr double kTabHeight = 36;
double MakeTab(flash::Movie const& m, std::string const& parent, std::string const& face, std::vector<Look::TabSlot> const& slots);
bool RemoveTab(flash::Movie const& m, std::string const& parent);
std::string TabPath(std::string const& parent);
std::string TabWords(Look const& look, char const* separator);

void Apply(Look const& look);

std::string TabStatus();

std::string Status();

void Remove();

namespace game {
struct Skin {
    std::string lines, tab;
};
std::span<Skin const> Skins();
Skin const& SkinOf(flash::Movie const& movie);
struct Label {
    char const* layout = nullptr;
    bool centred = false;
    std::vector<std::string> path;
};
bool LabelOf(flash::Movie const& movie, Skin const& skin, int button, Label* label);
struct Plate {
    double left = 0, right = 0, bottom = 0;
};
bool PlateOf(flash::Movie const& movie, Skin const& skin, Plate* plate);
std::string Font(flash::Movie const& movie, Skin const& skin);
std::string StatusHead(flash::Movie const& movie);
}

}
