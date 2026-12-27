// Copyright © 2026 Konstantin Köppe and Dominik König (Mellow Fellows) and contributors (see CONTRIBUTORS)
// SPDX-License-Identifier: LicenseRef-MellowFellows-Noncommercial-1.0
// See LICENSE.md.
#include "core/ui/moviedraw.hpp"

#include "LESDK/Headers.hpp"
#include "core/base/log.hpp"
#include "core/ui/gfx.hpp"

using namespace mecoop;

namespace moviedraw {

std::string Html(std::wstring const& text) {
    std::string out;
    for (char c : ToUtf8(text)) {
        switch (c) {
            case '&': out += "&amp;"; break;
            case '<': out += "&lt;"; break;
            case '>': out += "&gt;"; break;
            case '\'': out += "&apos;"; break;
            case '"': out += "&quot;"; break;
            default: out += c;
        }
    }
    return out;
}

void NoHit(flash::Movie const& m, std::string const& path) {
    bool const extensions = m.Bool("_global.gfxExtensions");
    if (!extensions) m.Set("_global.gfxExtensions", flash::Value(true));
    m.Set((path + ".hitTestDisable").c_str(), flash::Value(true));
    if (!extensions) m.Set("_global.gfxExtensions", flash::Value());
}

void TextIn(flash::Movie const& m, std::string const& clip, char const* name, int depth, std::string const& html, double* w, double* h) {
    flash::Value args[6] = {flash::Value(name), flash::Value(depth), flash::Value(0.0), flash::Value(0.0), flash::Value(4000.0), flash::Value(400.0)};
    m.Invoke((clip + ".createTextField").c_str(), nullptr, args, 6);
    std::string const field = clip + "." + name;
    m.Set((field + ".embedFonts").c_str(), flash::Value(true));
    m.Set((field + ".html").c_str(), flash::Value(true));
    m.Set((field + ".selectable").c_str(), flash::Value(false));
    m.Set((field + ".htmlText").c_str(), flash::Value(html.c_str()));
    *w = m.Number((field + ".textWidth").c_str()), *h = m.Number((field + ".textHeight").c_str());
    m.Set((field + "._width").c_str(), flash::Value(*w + 6)), m.Set((field + "._height").c_str(), flash::Value(*h + 6));
}

void Rect(flash::Movie const& m, std::string const& clip, double x, double y, double w, double h, double line, uint32_t lineRgb, double lineAlpha,
          uint32_t fillRgb, double fillAlpha) {
    if (line > 0) {
        flash::Value style[3] = {flash::Value(line), flash::Value(static_cast<double>(lineRgb)), flash::Value(lineAlpha)};
        m.Invoke((clip + ".lineStyle").c_str(), nullptr, style, 3);
    } else {
        m.Invoke((clip + ".lineStyle").c_str(), nullptr);
    }
    flash::Value fill[2] = {flash::Value(static_cast<double>(fillRgb)), flash::Value(fillAlpha)};
    m.Invoke((clip + ".beginFill").c_str(), nullptr, fill, 2);
    double const corners[5][2] = {{x, y}, {x + w, y}, {x + w, y + h}, {x, y + h}, {x, y}};
    for (int i = 0; i < 5; ++i) {
        flash::Value xy[2] = {flash::Value(corners[i][0]), flash::Value(corners[i][1])};
        m.Invoke((clip + (i ? ".lineTo" : ".moveTo")).c_str(), nullptr, xy, 2);
    }
    m.Invoke((clip + ".endFill").c_str(), nullptr);
}

void Line(flash::Movie const& m, std::string const& clip, double x0, double y0, double x1, double y1, double width, uint32_t rgb, double alpha) {
    flash::Value style[3] = {flash::Value(width), flash::Value(static_cast<double>(rgb)), flash::Value(alpha)};
    m.Invoke((clip + ".lineStyle").c_str(), nullptr, style, 3);
    flash::Value from[2] = {flash::Value(x0), flash::Value(y0)}, to[2] = {flash::Value(x1), flash::Value(y1)};
    m.Invoke((clip + ".moveTo").c_str(), nullptr, from, 2);
    m.Invoke((clip + ".lineTo").c_str(), nullptr, to, 2);
}

}
