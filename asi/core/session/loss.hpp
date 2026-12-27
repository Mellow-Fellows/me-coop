// Copyright © 2026 Konstantin Köppe and Dominik König (Mellow Fellows) and contributors (see CONTRIBUTORS)
// SPDX-License-Identifier: LicenseRef-MellowFellows-Noncommercial-1.0
// See LICENSE.md.
#pragma once

#include <cstdint>

#include "core/net/link.hpp"

namespace mecoop::loss {

void Sent(int slot, link::Conn conn, uint64_t sentUs);
void Echoed(int slot, link::Conn conn, uint64_t echoUs, uint32_t received, double now);
void Came(int slot, uint64_t sentUs, uint32_t received);
void SentByThem(int slot, link::Conn conn, uint64_t prevSentUs, uint32_t sent, double now);

double Out(int slot);
double In(int slot);
double Worse(int slot);
bool Copying(int slot);

void Restart(int slot);
void Reset();

}
