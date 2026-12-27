// Copyright © 2026 Konstantin Köppe and Dominik König (Mellow Fellows) and contributors (see CONTRIBUTORS)
// SPDX-License-Identifier: LicenseRef-MellowFellows-Noncommercial-1.0
// See LICENSE.md.
#include "core/session/outbox.hpp"

#include "core/session/copies.hpp"

namespace mecoop::outbox {

size_t Send(link::Conn conn, proto::Channel channel, std::vector<uint8_t> const& packet, double now) {
    if (!conn) return 0;
    link::Delivery const delivery = proto::Reliable(channel)            ? link::Delivery::Reliable
                                    : channel == proto::Channel::Copies ? link::Delivery::Unsequenced
                                                                        : link::Delivery::Sequenced;
    if (!link::Send(conn, static_cast<uint8_t>(channel), delivery, packet.data(), packet.size())) return 0;
    if (channel == proto::Channel::Ordered && link::CurrentRole() == link::Role::Host && link::HostOf(conn) == link::Listening())
        copies::Note(conn, packet, now);
    return packet.size();
}

}
