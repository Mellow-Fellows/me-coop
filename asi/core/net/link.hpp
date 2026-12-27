// Copyright © 2026 Konstantin Köppe and Dominik König (Mellow Fellows) and contributors (see CONTRIBUTORS)
// SPDX-License-Identifier: LicenseRef-MellowFellows-Noncommercial-1.0
// See LICENSE.md.
#pragma once

#include <enet/enet.h>

#include <cstddef>
#include <cstdint>
#include <functional>
#include <string>
#include <vector>

namespace mecoop::link {

struct Access;

class Conn {
public:
    Conn() = default;
    Conn(std::nullptr_t) {}
    explicit operator bool() const { return peer_ != nullptr; }
    friend bool operator==(Conn a, Conn b) { return a.peer_ == b.peer_; }
    friend bool operator!=(Conn a, Conn b) { return a.peer_ != b.peer_; }
    friend bool operator<(Conn a, Conn b) { return std::less<ENetPeer const*>()(a.peer_, b.peer_); }
    void const* Key() const { return peer_; }

private:
    friend struct Access;
    ENetPeer* peer_ = nullptr;
};

class Host {
public:
    Host() = default;
    Host(std::nullptr_t) {}
    explicit operator bool() const { return host_ != nullptr; }
    friend bool operator==(Host a, Host b) { return a.host_ == b.host_; }
    friend bool operator!=(Host a, Host b) { return a.host_ != b.host_; }

private:
    friend struct Access;
    ENetHost* host_ = nullptr;
};

bool Initialize();

enum class Role : uint8_t { None, Host, Player };
Role CurrentRole();
void Reset();

bool Listen(uint16_t port, bool anyInterface, size_t peers, size_t channels);
enum class ConnectResult : uint8_t { Ok, NoSocket, BadAddress, NoConnection };
ConnectResult Connect(std::string const& address, uint16_t port, size_t channels, uint32_t data, ENetHost* via);
Host Listening();
Host Connecting();
Conn ToHost();

void Close(Host host, char const* role, uint32_t data, bool silent = false);
void ServiceClosing(bool now, uint32_t retryData);
bool Closing();
void TellEnd(Host host, uint32_t data, double waitMs, char const* what);

ENetHost* OpenJoinHost(uint16_t port, size_t channels);
void CloseJoinHost(ENetHost* host);
ENetHost* RawHost(Host host);

using FirstLook = bool (*)(ENetHost* host);
void SetFirstLook(FirstLook look);
bool SetCut(bool on);
bool Cut();

enum class Delivery : uint8_t { Reliable, Sequenced, Unsequenced };
constexpr size_t kMaxPacket = 32 * 1024 * 1024;
bool Send(Conn conn, uint8_t channel, Delivery delivery, uint8_t const* data, size_t size);
void Flush(Host host);
enum class When : uint8_t { Now, Queued, Later };
void Disconnect(Conn conn, uint32_t data, When when);
void SetTimeout(Conn conn, uint32_t limit, uint32_t minimumMs, uint32_t maximumMs);
void SetThrottleDeceleration(Conn conn, uint32_t deceleration);

class Packet {
public:
    Packet() = default;
    ~Packet();
    Packet(Packet&& other) noexcept;
    Packet& operator=(Packet&& other) noexcept;
    Packet(Packet const&) = delete;
    Packet& operator=(Packet const&) = delete;
    uint8_t const* data() const;
    size_t size() const;
    explicit operator bool() const { return packet_ != nullptr; }

private:
    friend struct Access;
    ENetPacket* packet_ = nullptr;
};
enum class EventType : uint8_t { None, Connect, Receive, Disconnect };
struct Event {
    EventType type = EventType::None;
    Conn peer;
    uint8_t channelID = 0;
    uint32_t data = 0;
    Packet packet;
};
int Service(Host host, Event& out, uint32_t waitMs = 0);

struct Address {
    uint32_t host = 0;
    uint16_t port = 0;
};
std::string FormatAddress(Address address);
bool Connected(Conn conn);
uint32_t ConnectId(Conn conn);
Address AddressOf(Conn conn);
Host HostOf(Conn conn);
uint32_t RoundTripMs(Conn conn);
struct RoundTrip {
    uint32_t ms = 0, varianceMs = 0;
};
RoundTrip RoundTripOf(Conn conn);
void SetRoundTrip(Conn conn, RoundTrip const& trip);
uint32_t Throttle(Conn conn);
constexpr uint32_t kThrottleScale = 32;
size_t QueuedReliable(Conn conn);
size_t FragmentLength(Conn conn);
std::vector<Conn> Peers(Host host);
size_t ConnectedCount(Host host);
struct PeerStats {
    uint32_t rttMs = 0, rttVarianceMs = 0, throttle = 0;
    uint32_t lossEpoch = 0, packetsSent = 0, packetsLost = 0;
    double lossPercent = 0;
    uint32_t inFlightBytes = 0, windowBytes = 0;
    size_t inFlightCommands = 0, queuedReliable = 0, queuedOther = 0;
};
PeerStats StatsOf(Conn conn);
struct HostStats {
    uint32_t datagramsOut = 0, datagramsIn = 0;
    uint32_t bytesOut = 0, bytesIn = 0;
};
HostStats StatsOf(Host host);
uint32_t DatagramsOut(Conn conn);
uint32_t DatagramsIn(Conn conn);
int KeyTag(Conn conn);

uint32_t HeardSilentMs(Conn conn);

}

template <>
struct std::hash<mecoop::link::Conn> {
    size_t operator()(mecoop::link::Conn c) const noexcept { return std::hash<void const*>()(c.Key()); }
};
