// Copyright © 2026 Konstantin Köppe and Dominik König (Mellow Fellows) and contributors (see CONTRIBUTORS)
// SPDX-License-Identifier: LicenseRef-MellowFellows-Noncommercial-1.0
// See LICENSE.md.
#pragma once

#include <cstddef>
#include <cstdint>
#include <vector>

#include "core/net/link.hpp"
#include "core/session/protocol.hpp"

namespace mecoop::outbox {

size_t Send(link::Conn conn, proto::Channel channel, std::vector<uint8_t> const& packet, double now);

}
