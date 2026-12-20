// Copyright © 2026 Konstantin Köppe and Dominik König (Mellow Fellows) and contributors (see CONTRIBUTORS)
// SPDX-License-Identifier: LicenseRef-MellowFellows-Noncommercial-1.0
// See LICENSE.md.
#pragma once

#include <string>

#include "LESDK/Headers.hpp"
#include "common/protocol.hpp"

namespace gear {

bool Install();

void Read(ABioPawn* pawn, mecoop::proto::ProgressionMember* member);
bool Same(mecoop::proto::ProgressionMember const& a, mecoop::proto::ProgressionMember const& b);
uint32_t Fold(uint32_t h, mecoop::proto::ProgressionMember const& m);
std::string Text(mecoop::proto::ProgressionMember const& m);

struct Done {
    unsigned kept = 0, flags = 0, swapped = 0, made = 0, cleared = 0, helmet = 0;
    bool bagTouched = false;
    double us = 0;
};
std::string Apply(ABioPawn* pawn, mecoop::proto::ProgressionMember const& host, Done* done);

bool StatsFromItem(ABioWeaponRanged* weapon);
void OnScriptCall(UObject* self, FFrame* stack);
void OnScriptReturn(UObject* self, FFrame* stack);
void FrameStart();

}
