// Copyright © 2026 Konstantin Köppe and Dominik König (Mellow Fellows) and contributors (see CONTRIBUTORS)
// SPDX-License-Identifier: LicenseRef-MellowFellows-Noncommercial-1.0
// See LICENSE.md.
#pragma once

#include <array>
#include <cstddef>
#include <string>

class UBioSFPanel;

namespace padicon {

enum class Button { A, B, X, Y, LB, RB, LT, RT, LS, RS, DPad, DPadUp, DPadDown, DPadLeft, DPadRight, Start, Back, Count };

struct Icon {
    char const* texture;
    int px;
};

using Textures = std::array<Icon, static_cast<size_t>(Button::Count)>;
void SetTextures(Textures const& textures);
bool Ready();

bool Pad(UBioSFPanel const* panel);

char const* Texture(Button b);

std::string Html(Button b, double size);

std::wstring Marker(Button b);

}
