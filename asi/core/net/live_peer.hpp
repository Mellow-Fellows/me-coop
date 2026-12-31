// Copyright © 2026 Konstantin Köppe and Dominik König (Mellow Fellows) and contributors (see CONTRIBUTORS)
// SPDX-License-Identifier: LicenseRef-MellowFellows-Noncommercial-1.0
// See LICENSE.md.
#pragma once

#include <enet/enet.h>

#include <cstddef>

namespace mecoop::link {

inline bool LivePeer(ENetHost const* host, ENetAddress const& a, ENetPeer const* except = nullptr) {
    for (size_t i = 0; i < host->peerCount; ++i) {
        ENetPeer const& p = host->peers[i];
        if (&p != except && p.state != ENET_PEER_STATE_DISCONNECTED && p.address.host == a.host && p.address.port == a.port) return true;
    }
    return false;
}

}
