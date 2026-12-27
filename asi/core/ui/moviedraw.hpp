// Copyright © 2026 Konstantin Köppe and Dominik König (Mellow Fellows) and contributors (see CONTRIBUTORS)
// SPDX-License-Identifier: LicenseRef-MellowFellows-Noncommercial-1.0
// See LICENSE.md.
#pragma once

#include <cstdint>
#include <string>

namespace flash {
class Movie;
}

namespace moviedraw {

std::string Html(std::wstring const& text);

void NoHit(flash::Movie const& m, std::string const& path);

void TextIn(flash::Movie const& m, std::string const& clip, char const* name, int depth, std::string const& html, double* w, double* h);

void Rect(flash::Movie const& m, std::string const& clip, double x, double y, double w, double h, double line, uint32_t lineRgb, double lineAlpha,
          uint32_t fillRgb, double fillAlpha);

void Line(flash::Movie const& m, std::string const& clip, double x0, double y0, double x1, double y1, double width, uint32_t rgb, double alpha);

}
