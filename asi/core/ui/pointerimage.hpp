// Copyright © 2026 Konstantin Köppe and Dominik König (Mellow Fellows) and contributors (see CONTRIBUTORS)
// SPDX-License-Identifier: LicenseRef-MellowFellows-Noncommercial-1.0
// See LICENSE.md.
#pragma once

#include <cstdint>
#include <string>
#include <vector>

struct HICON__;

namespace pointerimage {

struct Rect {
    int16_t x = 0, y = 0, w = 0, h = 0;
    uint8_t r = 0, g = 0, b = 0, a = 0;
};
struct Image {
    int width = 0, height = 0;
    int hotX = 0, hotY = 0;
    std::vector<Rect> rects;
};

void FrameStart();
Image const* Tinted(uint32_t rgb);
HICON__* GameArrow();
HICON__* MakeCursor(uint32_t rgb);
void NoteDraw(double us, size_t tiles);
std::string Status();

}
