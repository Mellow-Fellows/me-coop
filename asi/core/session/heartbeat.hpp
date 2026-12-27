// Copyright © 2026 Konstantin Köppe and Dominik König (Mellow Fellows) and contributors (see CONTRIBUTORS)
// SPDX-License-Identifier: LicenseRef-MellowFellows-Noncommercial-1.0
// See LICENSE.md.
#pragma once

#include <cstdint>

#include "core/net/link.hpp"
#include "core/session/protocol.hpp"

namespace mecoop::heartbeat {

bool Due(int slot, double now);
void Fill(int slot, bool hosting, uint64_t nowUs, float fps, unsigned pingMs, proto::Heartbeat& m);
void Flushed(int slot, link::Conn conn, bool hosting, uint64_t sentUs);

struct Receipt {
    uint64_t atUs = 0;
    uint32_t datagramsIn = 0, simulatedLost = 0;
    double now = 0;
};
void Came(int slot, bool hosting, proto::Heartbeat const& m, Receipt const& receipt);
void MeasureLoss(int slot, link::Conn conn, proto::Heartbeat const& m, Receipt const& receipt);
bool PairClocks(int slot, proto::Heartbeat const& m, Receipt const& receipt);

struct Clock {
    bool known = false;
    int64_t offsetUs = 0, errorUs = 0;
};
Clock HostClock(int slot);
uint16_t FpsTenths(int slot);
unsigned HostPingMs(int slot);
double HostLoss(int slot);

void Restart(int slot);
void Reset();

}
