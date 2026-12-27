// Copyright © 2026 Konstantin Köppe and Dominik König (Mellow Fellows) and contributors (see CONTRIBUTORS)
// SPDX-License-Identifier: LicenseRef-MellowFellows-Noncommercial-1.0
// See LICENSE.md.
#pragma once

#include <string>
#include <vector>

#include "core/session/handshake.hpp"

namespace mecoop::session {

enum class StartError : unsigned char {
    None,
    LoaderOld,
    UnsupportedBuild,
    HooksMissing,
    BadAddress,
    NoSocket,
};

struct LobbyInfo {
    bool hosting = false, joining = false;
    bool partner = false;
    int players = 0;
    int admitted = 1;
    bool waitingForLoad = false;
    bool waitingForSave = false;
    int pingMs = -1;
    struct Player {
        int slot = 0;
        std::wstring name;
        int pingMs = -1;
    };
    std::vector<Player> others;
    unsigned short port = 0;
    enum class Link { Connecting, Connected, Accepted, Refused, NoAnswer, Lost } link = Link::Connecting;
    handshake::RefusedJoin refused;
    std::string address;
    bool byCode = false;
};

}
