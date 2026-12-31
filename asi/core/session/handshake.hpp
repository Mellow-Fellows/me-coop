// Copyright © 2026 Konstantin Köppe and Dominik König (Mellow Fellows) and contributors (see CONTRIBUTORS)
// SPDX-License-Identifier: LicenseRef-MellowFellows-Noncommercial-1.0
// See LICENSE.md.
#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

#include "core/net/link.hpp"
#include "core/session/build_rule.hpp"
#include "core/session/players.hpp"
#include "core/session/protocol.hpp"

namespace mecoop::handshake {

struct RefusedJoin {
    enum class Kind : unsigned char { None, Release, GameVersion, GameFile, GameFileUnread, SessionFull, OtherGame } kind = Kind::None;
    std::string theirs, ours;
    std::string name;
    std::string theirVersion;
    bool theirsOlder = false;
    int order = 0;
};

struct Inbound {
    link::Conn peer = nullptr;
    bool host = false;
    uint8_t world = 0;
    double now = 0;
    size_t packet = 0;
};

struct Kind {
    char const* name;
    proto::Channel channel;
    proto::Direction dir;
};

class Game {
public:
    virtual proto::Intro OurIntro() = 0;
    virtual char const* BuildText() = 0;
    virtual double NowMs() = 0;
    virtual void Count(char const* what) = 0;
    virtual std::optional<Kind> KindOf(uint8_t id) = 0;
    virtual void Dispatch(uint8_t id, uint8_t const* payload, size_t size, Inbound const& in) = 0;
    virtual void Drop(link::Conn conn, proto::DisconnectReason why, bool later) = 0;
    virtual void HostRefused(RefusedJoin const& r) = 0;
    virtual void WeAreRefused(RefusedJoin const& r) = 0;

protected:
    ~Game() = default;
};
void SetGame(Game* game);

RefusedJoin GameBuildRefusal(game_build::Mismatch what, uint64_t theirVersion);

bool HostConnect(link::Conn conn, uint32_t connectData);
void HostPacket(link::Conn conn, uint8_t channel, uint8_t const* data, size_t size, double now);
struct HostEnd {
    bool ours = false, refused = false;
};
HostEnd HostDisconnect(link::Conn conn);
proto::Intro const* IntroOf(link::Conn conn);

struct Verdict {
    proto::Refusal refusal = proto::Refusal::None;
    session::Place place;
};
Verdict Judge(link::Conn conn, proto::Hello const& hello, bool gameRefuses);

void PlayerConnect(link::Conn conn);
void PlayerPacket(link::Conn conn, uint8_t channel, uint8_t const* data, size_t size, double now);
void ReadEarlyBulk(link::Conn conn, double now);
proto::Intro const* HostIntro();
bool HostIntroRefusedUs();

RefusedJoin ReleaseRefusal(proto::Intro const* theirs, uint16_t theirProtocol);
bool OurDisconnect(link::Conn conn);
bool TakeOurDisconnect(link::Conn conn);
void Forget(link::Conn conn);

void Reset();

}
