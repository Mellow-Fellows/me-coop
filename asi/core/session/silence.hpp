// Copyright © 2026 Konstantin Köppe and Dominik König (Mellow Fellows) and contributors (see CONTRIBUTORS)
// SPDX-License-Identifier: LicenseRef-MellowFellows-Noncommercial-1.0
// See LICENSE.md.
#pragma once

#include <cstdint>
#include <functional>
#include <string>

#include "core/net/link.hpp"

namespace mecoop::silence {

struct Watch {
    bool watching = false;
    bool held = false;
    double heldSinceMs = 0;
    double deadlineMs = 0;
    uint64_t deadlineTickMs = 0;
    double liveSinceMs = 0;
    unsigned holds = 0;
};
Watch const& Of(int slot);
void Clear(int slot);

bool Tick(int slot, link::Conn conn, char const* who, char const* notWatching, double now, std::function<std::string()> const& where);

uint32_t SilentMs(link::Conn conn);
unsigned SilentSeconds(link::Conn conn);

uint32_t LinkTimeoutMs();

bool SetTestCountdown(unsigned seconds);

void Reset();

}
