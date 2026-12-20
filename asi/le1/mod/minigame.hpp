// Copyright © 2026 Konstantin Köppe and Dominik König (Mellow Fellows) and contributors (see CONTRIBUTORS)
// SPDX-License-Identifier: LicenseRef-MellowFellows-Noncommercial-1.0
// See LICENSE.md.
#pragma once

#include <cstdint>
#include <string>

class UBioSFPanel;

namespace minigame {

bool Install();
void Uninstall();

struct HostView {
    uint8_t layout = 0;
    uint32_t labelRef = 0;
};
UBioSFPanel* HostPanel(HostView* out);
UBioSFPanel* OurPanel();
void FollowLabel(uint8_t hostLayout, uint32_t hostLabelRef);
void FrameStart();
void Command(std::string const& arg);

}
