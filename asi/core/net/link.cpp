// Copyright © 2026 Konstantin Köppe and Dominik König (Mellow Fellows) and contributors (see CONTRIBUTORS)
// SPDX-License-Identifier: LicenseRef-MellowFellows-Noncommercial-1.0
// See LICENSE.md.
#include "core/net/link.hpp"

#include <algorithm>
#include <chrono>

#include "core/base/log.hpp"
#include "core/net/seal.hpp"

namespace mecoop::link {

struct Access {
    static ENetPeer* Peer(Conn c) { return c.peer_; }
    static Conn MakeConn(ENetPeer* p) {
        Conn c;
        c.peer_ = p;
        return c;
    }
    static ENetHost* Of(Host h) { return h.host_; }
    static Host AsHost(ENetHost* p) {
        Host h;
        h.host_ = p;
        return h;
    }
    static ENetPacket*& Raw(Packet& p) { return p.packet_; }
    static ENetPacket* Raw(Packet const& p) { return p.packet_; }
};

namespace {

double NowMs() {
    return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now().time_since_epoch()).count();
}

FirstLook g_firstLook = nullptr;
bool g_cut = false;

struct Heard {
    ENetHost const* host = nullptr;
    enet_uint32 address = 0;
    enet_uint16 port = 0;
    enet_uint32 atMs = 0;
};
Heard g_heard[8];

void NoteHeard(ENetHost* host) {
    Heard* slot = nullptr;
    for (Heard& h : g_heard)
        if (h.host == host && h.address == host->receivedAddress.host && h.port == host->receivedAddress.port) slot = &h;
    if (!slot)
        for (Heard& h : g_heard)
            if (!slot || h.atMs < slot->atMs || !h.host) slot = &h;
    *slot = {host, host->receivedAddress.host, host->receivedAddress.port, enet_time_get()};
}

int ENET_CALLBACK Intercept(ENetHost* host, ENetEvent*) {
    if (g_firstLook && g_firstLook(host)) return 1;
    if (g_cut) return 1;
    if (seal::Open(host)) return 1;
    NoteHeard(host);
    return 0;
}

Role g_role = Role::None;
ENetHost* g_listening = nullptr;
ENetHost* g_connecting = nullptr;
ENetPeer* g_toHost = nullptr;

struct ClosingHost {
    ENetHost* host = nullptr;
    char const* role = "";
    double sinceMs = 0;
};
std::vector<ClosingHost> g_closing;
constexpr double kClosingMs = 1000;

unsigned OpenPeers(ENetHost const* h) {
    unsigned n = 0;
    for (size_t i = 0; i < h->peerCount; ++i) n += h->peers[i].state != ENET_PEER_STATE_DISCONNECTED ? 1 : 0;
    return n;
}

ENetHost* MakeHost(ENetAddress const* address, size_t peers, size_t channels);
void DestroyHost(ENetHost* host);

}

bool Initialize() {
    static bool initialized = false;
    if (!initialized) {
        if (enet_initialize() != 0) return Log("net: enet_initialize failed"), false;
        initialized = true;
    }
    return true;
}

Role CurrentRole() {
    return g_role;
}

void Reset() {
    g_role = Role::None;
    g_listening = g_connecting = nullptr;
    g_toHost = nullptr;
}

bool Listen(uint16_t port, bool anyInterface, size_t peers, size_t channels) {
    if (!Initialize()) return false;
    ENetAddress address{};
    address.host = ENET_HOST_ANY;
    if (!anyInterface) enet_address_set_host(&address, "127.0.0.1");
    address.port = port;
    ENetHost* const host = MakeHost(&address, peers, channels);
    if (!host) return false;
    g_listening = host;
    g_role = Role::Host;
    return true;
}

ConnectResult Connect(std::string const& address, uint16_t port, size_t channels, uint32_t data, ENetHost* via) {
    if (!Initialize()) return (via ? DestroyHost(via) : void()), ConnectResult::NoSocket;
    ENetHost* const client = via ? via : MakeHost(nullptr, 1, channels);
    if (!client) return ConnectResult::NoSocket;
    ENetAddress to{};
    if (enet_address_set_host(&to, address.c_str()) != 0) return DestroyHost(client), ConnectResult::BadAddress;
    to.port = port;
    ENetPeer* const toHost = enet_host_connect(client, &to, channels, data);
    if (!toHost) return DestroyHost(client), ConnectResult::NoConnection;
    enet_peer_timeout(toHost, 0, 5000, 8000);
    g_connecting = client;
    g_toHost = toHost;
    g_role = Role::Player;
    return ConnectResult::Ok;
}

Host Listening() {
    return Access::AsHost(g_listening);
}

Host Connecting() {
    return Access::AsHost(g_connecting);
}

Conn ToHost() {
    return Access::MakeConn(g_toHost);
}

void Close(Host handle, char const* role, uint32_t data, bool silent) {
    ENetHost* const h = Access::Of(handle);
    if (!h) return;
    if (h == g_listening) g_listening = nullptr;
    if (h == g_connecting) g_connecting = nullptr, g_toHost = nullptr;
    if (silent) return DestroyHost(h);
    enet_host_flush(h);
    for (size_t i = 0; i < h->peerCount; ++i) {
        ENetPeer* peer = &h->peers[i];
        switch (peer->state) {
            case ENET_PEER_STATE_CONNECTED:
            case ENET_PEER_STATE_CONNECTION_SUCCEEDED:
            case ENET_PEER_STATE_CONNECTION_PENDING:
            case ENET_PEER_STATE_ACKNOWLEDGING_CONNECT:
                enet_peer_disconnect(peer, data);
                break;
            case ENET_PEER_STATE_DISCONNECTED:
            case ENET_PEER_STATE_DISCONNECT_LATER:
            case ENET_PEER_STATE_DISCONNECTING:
            case ENET_PEER_STATE_ACKNOWLEDGING_DISCONNECT: break;
            default: enet_peer_reset(peer);
        }
    }
    if (!OpenPeers(h)) return DestroyHost(h);
    enet_host_flush(h);
    g_closing.push_back({h, role, NowMs()});
}

void ServiceClosing(bool now, uint32_t retryData) {
    for (auto it = g_closing.begin(); it != g_closing.end();) {
        ENetEvent e{};
        if (now) enet_host_flush(it->host);
        else
            while (enet_host_service(it->host, &e, 0) > 0)
                if (e.type == ENET_EVENT_TYPE_RECEIVE) enet_packet_destroy(e.packet);
                else if (e.type == ENET_EVENT_TYPE_CONNECT)
                    enet_peer_disconnect_now(e.peer, retryData);
        double ms = NowMs() - it->sinceMs;
        unsigned open = OpenPeers(it->host);
        if (open && !now && ms < kClosingMs) {
            ++it;
            continue;
        }
        if (!open) Log("net: our disconnect reached the %s's partner (acknowledged after %.0f ms)", it->role, ms);
        else if (now) Log("net: our disconnect sent once to the %s's partner, not waited for (%.0f ms; the module unloads or a session starts)", it->role, ms);
        else Log("net: the %s's partner didn't acknowledge our disconnect in %.0f ms: it sees us leave by its timeout", it->role, ms);
        DestroyHost(it->host);
        it = g_closing.erase(it);
    }
}

bool Closing() {
    return !g_closing.empty();
}

void TellEnd(Host handle, uint32_t data, double waitMs, char const* what) {
    ENetHost* const h = Access::Of(handle);
    if (!h) return;
    enet_host_flush(h);
    for (size_t i = 0; i < h->peerCount; ++i)
        if (h->peers[i].state == ENET_PEER_STATE_CONNECTED) enet_peer_disconnect(&h->peers[i], data);
    enet_host_flush(h);
    double const since = NowMs();
    ENetEvent e{};
    while (OpenPeers(h) && NowMs() - since < waitMs)
        if (enet_host_service(h, &e, 50) > 0 && e.type == ENET_EVENT_TYPE_RECEIVE) enet_packet_destroy(e.packet);
    if (OpenPeers(h)) Log("net: our partner didn't acknowledge the %s in %.0f ms: it may see a lost connection instead", what, NowMs() - since);
    else Log("net: our partner acknowledged the %s after %.0f ms", what, NowMs() - since);
}

namespace {

ENetHost* MakeHost(ENetAddress const* address, size_t peers, size_t channels) {
    if (!Initialize()) return nullptr;
    ENetHost* host = enet_host_create(address, peers, channels, 0, 0);
    if (!host) return nullptr;
    if (!seal::Attach(host)) return enet_host_destroy(host), nullptr;
    host->intercept = Intercept;
    return host;
}

void DestroyHost(ENetHost* host) {
    seal::Detach(host);
    enet_host_destroy(host);
}

}

ENetHost* OpenJoinHost(uint16_t port, size_t channels) {
    ENetAddress any{};
    any.host = ENET_HOST_ANY, any.port = port;
    return MakeHost(&any, 1, channels);
}

void CloseJoinHost(ENetHost* host) {
    if (host) DestroyHost(host);
}

ENetHost* RawHost(Host host) {
    return Access::Of(host);
}

void SetFirstLook(FirstLook look) {
    g_firstLook = look;
}

bool SetCut(bool on) {
    if (on == g_cut) return false;
    g_cut = on;
    return true;
}

bool Cut() {
    return g_cut;
}

bool Send(Conn conn, uint8_t channel, Delivery delivery, uint8_t const* data, size_t size) {
    ENetPeer* const peer = Access::Peer(conn);
    if (!peer) return false;
    enet_uint32 const flags = delivery == Delivery::Reliable      ? ENET_PACKET_FLAG_RELIABLE
                              : delivery == Delivery::Unsequenced ? ENET_PACKET_FLAG_UNSEQUENCED
                                                                  : 0;
    ENetPacket* packet = enet_packet_create(data, size, flags);
    if (!packet) return false;
    if (enet_peer_send(peer, channel, packet) < 0) {
        enet_packet_destroy(packet);
        return false;
    }
    return true;
}

void Flush(Host host) {
    if (ENetHost* const h = Access::Of(host)) enet_host_flush(h);
}

void Disconnect(Conn conn, uint32_t data, When when) {
    ENetPeer* const peer = Access::Peer(conn);
    if (!peer) return;
    switch (when) {
        case When::Now: enet_peer_disconnect_now(peer, data); break;
        case When::Queued: enet_peer_disconnect(peer, data); break;
        case When::Later: enet_peer_disconnect_later(peer, data); break;
    }
}

void SetTimeout(Conn conn, uint32_t limit, uint32_t minimumMs, uint32_t maximumMs) {
    if (ENetPeer* const peer = Access::Peer(conn)) enet_peer_timeout(peer, limit, minimumMs, maximumMs);
}

void SetThrottleDeceleration(Conn conn, uint32_t deceleration) {
    if (ENetPeer* const peer = Access::Peer(conn))
        enet_peer_throttle_configure(peer, ENET_PEER_PACKET_THROTTLE_INTERVAL, ENET_PEER_PACKET_THROTTLE_ACCELERATION, deceleration);
}

Packet::~Packet() {
    if (packet_) enet_packet_destroy(packet_);
}

Packet::Packet(Packet&& other) noexcept : packet_(other.packet_) {
    other.packet_ = nullptr;
}

Packet& Packet::operator=(Packet&& other) noexcept {
    if (this != &other) {
        if (packet_) enet_packet_destroy(packet_);
        packet_ = other.packet_;
        other.packet_ = nullptr;
    }
    return *this;
}

uint8_t const* Packet::data() const {
    return packet_ ? packet_->data : nullptr;
}

size_t Packet::size() const {
    return packet_ ? packet_->dataLength : 0;
}

int Service(Host handle, Event& out, uint32_t waitMs) {
    out = Event{};
    ENetHost* const host = Access::Of(handle);
    if (!host) return 0;
    ENetEvent e{};
    int const got = enet_host_service(host, &e, waitMs);
    if (got <= 0) return got;
    out.peer = Access::MakeConn(e.peer);
    out.channelID = e.channelID;
    out.data = e.data;
    switch (e.type) {
        case ENET_EVENT_TYPE_CONNECT: out.type = EventType::Connect; break;
        case ENET_EVENT_TYPE_RECEIVE: out.type = EventType::Receive, Access::Raw(out.packet) = e.packet; break;
        case ENET_EVENT_TYPE_DISCONNECT: out.type = EventType::Disconnect; break;
        default: out.type = EventType::None; break;
    }
    return got;
}

static_assert(kThrottleScale == ENET_PEER_PACKET_THROTTLE_SCALE);
static_assert(kMaxPacket == ENET_HOST_DEFAULT_MAXIMUM_PACKET_SIZE);

std::string FormatAddress(Address address) {
    ENetAddress a{};
    a.host = address.host, a.port = address.port;
    char text[64] = "-";
    if (enet_address_get_host_ip(&a, text, sizeof text) != 0) return "-";
    return std::string(text) + ":" + std::to_string(address.port);
}

bool Connected(Conn conn) {
    ENetPeer const* const peer = Access::Peer(conn);
    return peer && peer->state == ENET_PEER_STATE_CONNECTED;
}

uint32_t ConnectId(Conn conn) {
    ENetPeer const* const peer = Access::Peer(conn);
    return peer ? peer->connectID : 0;
}

Address AddressOf(Conn conn) {
    ENetPeer const* const peer = Access::Peer(conn);
    return peer ? Address{peer->address.host, peer->address.port} : Address{};
}

Host HostOf(Conn conn) {
    ENetPeer const* const peer = Access::Peer(conn);
    return Access::AsHost(peer ? peer->host : nullptr);
}

uint32_t RoundTripMs(Conn conn) {
    ENetPeer const* const peer = Access::Peer(conn);
    return peer ? peer->roundTripTime : 0;
}

RoundTrip RoundTripOf(Conn conn) {
    ENetPeer const* const peer = Access::Peer(conn);
    return peer ? RoundTrip{peer->roundTripTime, peer->roundTripTimeVariance} : RoundTrip{};
}

void SetRoundTrip(Conn conn, RoundTrip const& trip) {
    if (ENetPeer* const peer = Access::Peer(conn)) peer->roundTripTime = trip.ms, peer->roundTripTimeVariance = trip.varianceMs;
}

uint32_t Throttle(Conn conn) {
    ENetPeer const* const peer = Access::Peer(conn);
    return peer ? peer->packetThrottle : 0;
}

size_t QueuedReliable(Conn conn) {
    ENetPeer* const peer = Access::Peer(conn);
    return peer ? enet_list_size(&peer->outgoingSendReliableCommands) : 0;
}

size_t FragmentLength(Conn conn) {
    ENetPeer const* const peer = Access::Peer(conn);
    if (!peer) return 0;
    return peer->mtu - sizeof(ENetProtocolHeader) - sizeof(ENetProtocolSendFragment) - (peer->host->checksum ? sizeof(enet_uint32) : 0);
}

std::vector<Conn> Peers(Host handle) {
    std::vector<Conn> out;
    ENetHost* const h = Access::Of(handle);
    if (!h) return out;
    for (size_t i = 0; i < h->peerCount; ++i)
        if (h->peers[i].state != ENET_PEER_STATE_DISCONNECTED) out.push_back(Access::MakeConn(&h->peers[i]));
    return out;
}

size_t ConnectedCount(Host handle) {
    ENetHost const* const h = Access::Of(handle);
    return h ? h->connectedPeers : 0;
}

PeerStats StatsOf(Conn conn) {
    PeerStats s;
    ENetPeer* const peer = Access::Peer(conn);
    if (!peer) return s;
    s.rttMs = peer->roundTripTime, s.rttVarianceMs = peer->roundTripTimeVariance, s.throttle = peer->packetThrottle;
    s.lossEpoch = peer->packetLossEpoch, s.packetsSent = peer->packetsSent, s.packetsLost = peer->packetsLost;
    s.lossPercent = 100.0 * peer->packetLoss / static_cast<double>(ENET_PEER_PACKET_LOSS_SCALE);
    s.inFlightBytes = peer->reliableDataInTransit;
    s.windowBytes = std::max(peer->packetThrottle * peer->windowSize / ENET_PEER_PACKET_THROTTLE_SCALE, peer->mtu);
    s.inFlightCommands = enet_list_size(&peer->sentReliableCommands);
    s.queuedReliable = enet_list_size(&peer->outgoingSendReliableCommands);
    s.queuedOther = enet_list_size(&peer->outgoingCommands);
    return s;
}

HostStats StatsOf(Host handle) {
    HostStats s;
    ENetHost const* const h = Access::Of(handle);
    if (!h) return s;
    s.datagramsOut = h->totalSentPackets, s.datagramsIn = h->totalReceivedPackets;
    s.bytesOut = h->totalSentData, s.bytesIn = h->totalReceivedData;
    return s;
}

uint32_t DatagramsOut(Conn conn) {
    ENetPeer const* const peer = Access::Peer(conn);
    uint32_t out = 0, in = 0;
    if (peer) seal::Datagrams(peer->host, peer->address, &out, &in);
    return out;
}

uint32_t DatagramsIn(Conn conn) {
    ENetPeer const* const peer = Access::Peer(conn);
    uint32_t out = 0, in = 0;
    if (peer) seal::Datagrams(peer->host, peer->address, &out, &in);
    return in;
}

int KeyTag(Conn conn) {
    ENetPeer const* const peer = Access::Peer(conn);
    return peer ? seal::KeyTagOf(peer->host, peer->address) : 0;
}

uint32_t HeardSilentMs(Conn conn) {
    ENetPeer const* const peer = Access::Peer(conn);
    if (!peer) return 0;
    for (Heard const& h : g_heard)
        if (h.host == peer->host && h.address == peer->address.host && h.port == peer->address.port) {
            uint32_t const silent = enet_time_get() - h.atMs;
            return silent >= 86400000 ? 0 : silent;
        }
    return 0;
}

}
