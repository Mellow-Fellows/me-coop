// Copyright © 2026 Konstantin Köppe and Dominik König (Mellow Fellows) and contributors (see CONTRIBUTORS)
// SPDX-License-Identifier: LicenseRef-MellowFellows-Noncommercial-1.0
// See LICENSE.md.
#pragma once

#include <cstdint>

namespace ui {

struct Rgb {
    uint32_t value;
    consteval Rgb(uint32_t rgb) : value(rgb) {}
    constexpr operator uint32_t() const { return value; }
};

struct Percent {
    int value;
    consteval Percent(int percent) : value(percent) {}
    constexpr operator int() const { return value; }
};

struct Palette {
    Rgb title;
    Rgb sub;
    Rgb label;
    Rgb value;
    Rgb address;
    Rgb dim;
    Rgb hint;
    Rgb foot;
    Rgb hair;
    Rgb edge;
    Rgb fill;
    Percent fillAlpha;
    Rgb shade;
    Rgb tagEdge;
    Rgb topLine;
    Rgb editFill;
    Rgb barTop;
    Rgb barBottom;
    Rgb barLine;
    Rgb chip;
    Rgb noticeAccent;
    Rgb noticeHeading;
    Rgb noticeLine;
    Rgb noticeHint;
    Rgb choosing;
    Rgb tabFill;
    Rgb tabEdge;
    Rgb tabReadyText;
    Rgb tabWaitText;
    Rgb tabTick;
};

}
