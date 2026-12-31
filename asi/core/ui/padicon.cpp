// Copyright © 2026 Konstantin Köppe and Dominik König (Mellow Fellows) and contributors (see CONTRIBUTORS)
// SPDX-License-Identifier: LicenseRef-MellowFellows-Noncommercial-1.0
// See LICENSE.md.
#include "core/ui/padicon.hpp"

#include <cstdio>

#include "LESDK/Headers.hpp"
#include "core/base/log.hpp"

namespace padicon {

namespace {
Textures g_textures{};
}

bool Pad(UBioSFPanel const* panel) {
    return panel && panel->bUsingGamepad;
}

void SetTextures(Textures const& textures) {
    g_textures = textures;
}

bool Ready() {
    for (size_t i = 0; i < g_textures.size(); ++i)
        if (!g_textures[i].texture || g_textures[i].px <= 0) return mecoop::Log("padicon: ERROR the game's texture of pad button %zu isn't set (padicon::SetTextures)", i), false;
    return true;
}

char const* Texture(Button b) {
    return b < Button::Count ? g_textures[static_cast<size_t>(b)].texture : "";
}

std::string Html(Button b, double size) {
    char html[192];
    snprintf(html, sizeof html, "<img src='img://%s' width='%.0f' height='%.0f' vspace='0' valign='middle'/>", Texture(b), size, size);
    return html;
}

std::wstring Marker(Button b) {
    std::wstring out(1, L'\x05');
    for (char const* c = Texture(b); *c; ++c) out += static_cast<wchar_t>(*c);
    out += L' ' + std::to_wstring(b < Button::Count ? g_textures[static_cast<size_t>(b)].px : 0) + L'\x06';
    return out;
}

}
