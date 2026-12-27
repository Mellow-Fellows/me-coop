// Copyright © 2026 Konstantin Köppe and Dominik König (Mellow Fellows) and contributors (see CONTRIBUTORS)
// SPDX-License-Identifier: LicenseRef-MellowFellows-Noncommercial-1.0
// See LICENSE.md.
#pragma once

#include <functional>
#include <string>
#include <vector>

#include "core/net/link.hpp"
#include "core/session/protocol.hpp"

namespace mecoop::roster {

void Send(std::vector<proto::RosterPlayer> players, std::function<std::string(int slot)> const& text,
          std::function<bool(link::Conn, proto::Roster const&)> const& send);

bool SlotsOk(proto::Roster const& roster);

struct Left {
    int slot = 0;
    std::string name;
    proto::LeaveReason reason = proto::LeaveReason::Left;
};
struct Changes {
    std::vector<Left> left;
    std::vector<int> joined;
};
Changes Compare(std::vector<proto::RosterPlayer> const& was, proto::Roster const& now, int ownSlot);

}
