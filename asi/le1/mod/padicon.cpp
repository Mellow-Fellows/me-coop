// Copyright © 2026 Konstantin Köppe and Dominik König (Mellow Fellows) and contributors (see CONTRIBUTORS)
// SPDX-License-Identifier: LicenseRef-MellowFellows-Noncommercial-1.0
// See LICENSE.md.
#include "padicon.hpp"

#include <cstdio>

#include "LESDK/Headers.hpp"

namespace padicon {

bool Pad(UBioSFPanel const* panel) {
    return panel && panel->bUsingGamepad;
}

char const* Texture(Button b) {
    switch (b) {
        case Button::A: return "GUI_SF_SharedAssets.XBox_ControllerIcons_I4";
        case Button::B: return "GUI_SF_SharedAssets.XBox_ControllerIcons_I1";
        case Button::X: return "GUI_SF_SharedAssets.XBox_ControllerIcons_IC";
        case Button::Y: return "GUI_SF_SharedAssets.XBox_ControllerIcons_I9";
        case Button::LB: return "GUI_SF_SharedAssets.XBox_ControllerIcons_I21";
        case Button::RB: return "GUI_SF_SharedAssets.XBox_ControllerIcons_I24";
        case Button::LT: return "GUI_SF_SharedAssets.XBox_ControllerIcons_I27";
        case Button::RT: return "GUI_SF_SharedAssets.XBox_ControllerIcons_I2A";
        case Button::LS: return "GUI_SF_SharedAssets.XBox_ControllerIcons_I1B";
        case Button::RS: return "GUI_SF_SharedAssets.XBox_ControllerIcons_I1E";
        case Button::DPad: return "GUI_SF_SharedAssets.XBox_ControllerIcons_I3C";
        case Button::DPadUp: return "GUI_SF_SharedAssets.XBox_ControllerIcons_I3F";
        case Button::DPadDown: return "GUI_SF_SharedAssets.XBox_ControllerIcons_I33";
        case Button::DPadLeft: return "GUI_SF_SharedAssets.XBox_ControllerIcons_I39";
        case Button::DPadRight: return "GUI_SF_SharedAssets.XBox_ControllerIcons_I36";
        case Button::Start: return "GUI_SF_SharedAssets.XBox_ControllerIcons_I42";
        case Button::Back: return "GUI_SF_SharedAssets.XBox_ControllerIcons_I45";
    }
    return "";
}

std::string Html(Button b, double size) {
    char html[192];
    snprintf(html, sizeof html, "<img src='img://%s' width='%.0f' height='%.0f' vspace='0' valign='middle'/>", Texture(b), size, size);
    return html;
}

std::wstring Marker(Button b) {
    std::wstring out(1, L'\x05');
    for (char const* c = Texture(b); *c; ++c) out += static_cast<wchar_t>(*c);
    out += L'\x06';
    return out;
}

}
