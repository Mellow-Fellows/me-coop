// Copyright © 2026 Konstantin Köppe and Dominik König (Mellow Fellows) and contributors (see CONTRIBUTORS)
// SPDX-License-Identifier: LicenseRef-MellowFellows-Noncommercial-1.0
// See LICENSE.md.
#include "pickline.hpp"

#include "LESDK/Headers.hpp"
#include "core/ui/gfx.hpp"

namespace pickline {

namespace {

std::string PathOf(std::string const& parent, std::string const& name) {
    return parent + "." + name;
}

}

bool TextSpan(flash::Movie const& m, std::string const& field, std::vector<std::string> const& chain, double* left, double* right, double* bottom) {
    auto num = [&](std::string const& path, double fallback) { return m.Number(path.c_str(), fallback); };
    double const fx = num(field + "._x", 0), fy = num(field + "._y", 0), fsx = num(field + "._xscale", 100) / 100, fsy = num(field + "._yscale", 100) / 100;
    double const fieldW = num(field + "._width", 0), textW = num(field + ".textWidth", 0), textH = num(field + ".textHeight", 0);
    if (fieldW <= 0 || textW <= 0 || textH <= 0) return false;
    std::string align;
    flash::Value format;
    if (m.Invoke((field + ".getTextFormat").c_str(), &format) && !format.IsUndefined() && m.Set("_root.mecoopLineFormat", format)) {
        align = m.Text("_root.mecoopLineFormat.align");
        m.Set("_root.mecoopLineFormat", flash::Value());
    }
    double const w = textW * fsx;
    double l = align == "center" ? fx + (fieldW - w) / 2 : align == "right" ? fx + fieldW - w : fx;
    double r = l + w, b = fy + textH * fsy;
    for (std::string const& clip : chain) {
        double const cx = num(clip + "._x", 0), cy = num(clip + "._y", 0), csx = num(clip + "._xscale", 100) / 100, csy = num(clip + "._yscale", 100) / 100;
        l = cx + csx * l, r = cx + csx * r, b = cy + csy * b;
    }
    *left = l, *right = r, *bottom = b;
    return true;
}

bool Make(flash::Movie const& m, std::string const& parent, std::string const& name, int depth, uint32_t rgb, bool* made) {
    if (made) *made = false;
    std::string const path = PathOf(parent, name);
    if (m.Defined(path.c_str())) return true;
    flash::Value args[2] = {flash::Value(name.c_str()), flash::Value(depth)};
    m.Invoke((parent + ".createEmptyMovieClip").c_str(), nullptr, args, 2);
    if (!m.Defined(path.c_str())) return false;
    m.Set((path + "._visible").c_str(), flash::Value(false));
    flash::Value fill[2] = {flash::Value(static_cast<double>(0xFFFFFF)), flash::Value(100)};
    m.Invoke((path + ".beginFill").c_str(), nullptr, fill, 2);
    static double const kCorners[5][2] = {{0, 0}, {100, 0}, {100, 10}, {0, 10}, {0, 0}};
    for (int i = 0; i < 5; ++i) {
        flash::Value xy[2] = {flash::Value(kCorners[i][0]), flash::Value(kCorners[i][1])};
        m.Invoke((path + (i ? ".lineTo" : ".moveTo")).c_str(), nullptr, xy, 2);
    }
    m.Invoke((path + ".endFill").c_str(), nullptr);
    flash::Value target, color;
    if (m.Get(path.c_str(), &target) && !target.IsUndefined()) {
        m.CreateObject(&color, "Color", &target, 1);
        if (!color.IsUndefined() && m.Set((path + "Color").c_str(), color)) {
            flash::Value tint(static_cast<double>(rgb));
            m.Invoke((path + "Color.setRGB").c_str(), nullptr, &tint, 1);
        }
    }
    if (made) *made = true;
    return true;
}

void Place(flash::Movie const& m, std::string const& parent, std::string const& name, double x, double y, double width) {
    std::string const path = PathOf(parent, name);
    m.Set((path + "._x").c_str(), flash::Value(x));
    m.Set((path + "._y").c_str(), flash::Value(y));
    m.Set((path + "._width").c_str(), flash::Value(width));
    m.Set((path + "._height").c_str(), flash::Value(kHeight));
    m.Set((path + "._visible").c_str(), flash::Value(true));
}

bool Remove(flash::Movie const& m, std::string const& parent, std::string const& name) {
    std::string const path = PathOf(parent, name);
    bool const was = m.Defined(path.c_str());
    if (was) m.Invoke((path + ".removeMovieClip").c_str(), nullptr);
    if (m.Defined((path + "Color").c_str())) m.Set((path + "Color").c_str(), flash::Value());
    return was;
}

bool Shown(flash::Movie const& m, std::string const& parent, std::string const& name) {
    std::string const path = PathOf(parent, name);
    return m.Defined(path.c_str()) && m.Bool((path + "._visible").c_str());
}

}
