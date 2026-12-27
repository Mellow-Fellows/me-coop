// Copyright © 2026 Konstantin Köppe and Dominik König (Mellow Fellows) and contributors (see CONTRIBUTORS)
// SPDX-License-Identifier: LicenseRef-MellowFellows-Noncommercial-1.0
// See LICENSE.md.
#pragma once

#include <cstddef>
#include <vector>

#include "core/ui/gfx.hpp"

class UBioSFManager;
class UBioSFPanel;

namespace flash {

UBioSFManager* Manager();
UBioSFPanel* FindPanel(char const* tag);
std::vector<UBioSFPanel*> Panels(char const* tag);
bool IsOpen(UBioSFPanel const* panel);
UBioSFPanel* Held(UBioSFPanel* held, char const* tag);
UBioSFPanel* FocusPanel();
bool WindowActive();
constexpr char const* kBoxPanel = "MessageBox";
bool BoxHasInput();

bool RegisterPanel(char const* tag, char const* name, unsigned char const* data, size_t size, int zOrder);

bool RegisterGamePanel(char const* tag, char const* moviePath, int zOrder);
UBioSFPanel* OpenBarePanel(char const* tag, bool shown);
bool SetRealTime(UBioSFPanel* panel);

UBioSFPanel* OpenPanel(char const* tag);
void ClosePanel(UBioSFPanel* panel);
void SetPanelInput(UBioSFPanel* panel, bool enabled);
void AllowEveryCharacter(UBioSFPanel* panel);

}
