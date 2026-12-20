// Copyright © 2026 Konstantin Köppe and Dominik König (Mellow Fellows) and contributors (see CONTRIBUTORS)
// SPDX-License-Identifier: LicenseRef-MellowFellows-Noncommercial-1.0
// See LICENSE.md.
#pragma once

#include <cstdint>
#include <functional>
#include <string>

class UBioSFPanel;
class UBioSFHandler_MessageBox;
class UObject;

namespace msgbox {

enum : uint8_t { kA = 1, kB = 2, kNoAnswer = 3, kY = 4 };
bool IsButton(uint8_t command);

UBioSFHandler_MessageBox* HandlerOf(UBioSFPanel* panel);

bool DelegateOf(UBioSFHandler_MessageBox const* handler, UObject** object, char const** function);

bool OnItsOwnClock(UBioSFHandler_MessageBox const* handler);

struct Box {
    UBioSFPanel* panel = nullptr;
    UBioSFHandler_MessageBox* handler = nullptr;
    UObject* object = nullptr;
};
using Match = std::function<bool(UObject* object, char const* function)>;
bool Find(Match const& match, Box* out);
bool FindTop(Match const& match, Box* out);

UBioSFPanel* AnyUp();

std::string BoxesText();

void Press(UBioSFHandler_MessageBox* handler, uint8_t button);

void Dismiss(UBioSFPanel* panel, char const* over);

}
