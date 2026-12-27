// Copyright © 2026 Konstantin Köppe and Dominik König (Mellow Fellows) and contributors (see CONTRIBUTORS)
// SPDX-License-Identifier: LicenseRef-MellowFellows-Noncommercial-1.0
// See LICENSE.md.
#include "core/ui/boxlook.hpp"

#include <cstdio>

#include "LESDK/Headers.hpp"
#include "core/ui/gfx.hpp"

namespace boxlook::game {

namespace {

Skin const kSkin{"_root.windowMC.boxMC.Internal", "_root.windowMC.boxMC"};
constexpr char kButtons[2] = {'A', 'B'};

constexpr double kPlateLeft = -238.05, kPlateRight = 239.1, kPlateBottom = 75, kTabDrop = 2;

}

std::span<Skin const> Skins() { return {&kSkin, 1}; }
Skin const& SkinOf(flash::Movie const&) { return kSkin; }

bool LabelOf(flash::Movie const& m, Skin const& skin, int button, Label* label) {
    std::string const pc = std::string(1, kButtons[button]) + "Btn", pad = std::string(1, kButtons[button]) + "TextBox";
    if (m.Bool((skin.lines + "." + pc + "._visible").c_str())) return *label = {"pc", true, {pc, "textMC", "textBox"}}, true;
    if (m.Bool((skin.lines + "." + pad + "._visible").c_str())) return *label = {"pad", false, {pad}}, true;
    return false;
}

bool PlateOf(flash::Movie const& m, Skin const& skin, Plate* plate) {
    flash::Value fill, depth(-16383.0);
    std::string const& internal = skin.lines;
    bool const read = m.Invoke((internal + ".getInstanceAtDepth").c_str(), &fill, &depth, 1) && !fill.IsUndefined() && m.Set("_root.mecoopTabFill", fill);
    double sx = 0, sy = 0, ix = 0, iy = 0;
    if (read) {
        sx = m.Number("_root.mecoopTabFill._xscale", 0) / 100, sy = m.Number("_root.mecoopTabFill._yscale", 0) / 100;
        ix = m.Number((internal + "._x").c_str()) + m.Number("_root.mecoopTabFill._x"), iy = m.Number((internal + "._y").c_str()) + m.Number("_root.mecoopTabFill._y");
        m.Set("_root.mecoopTabFill", flash::Value());
    }
    if (!read || !(sx > 0) || !(sy > 0)) return false;
    *plate = {ix + sx * kPlateLeft, ix + sx * kPlateRight, iy + sy * kPlateBottom + kTabDrop};
    return true;
}

std::string Font(flash::Movie const&, Skin const&) { return "$AeroLight"; }

std::string StatusHead(flash::Movie const& m) {
    auto num = [&](std::string const& path) { return static_cast<int>(m.Number(path.c_str(), -1)); };
    char p[96];
    snprintf(p, sizeof p, " frame=%d/%d ids=%d/%d", num(kSkin.tab + "._currentframe"), num(kSkin.lines + "._currentframe"), num("_root.BUTTON_A"), num("_root.BUTTON_B"));
    return p;
}

}
