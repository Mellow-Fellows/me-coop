// Copyright © 2026 Konstantin Köppe and Dominik König (Mellow Fellows) and contributors (see CONTRIBUTORS)
// SPDX-License-Identifier: LicenseRef-MellowFellows-Noncommercial-1.0
// See LICENSE.md.
#include "core/net/link.hpp"

#include <algorithm>
#include <chrono>
#include <cstddef>
#include <cstring>

#include "core/base/log.hpp"
#include "core/net/live_peer.hpp"
#include "core/net/seal.hpp"
#include "core/net/signs.hpp"

extern "C" int mecoop_enet_socket_send(ENetSocket socket, ENetAddress const* address, ENetBuffer const* buffers, size_t bufferCount);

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
bool g_loseParting = false;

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

struct Deadline {
    ENetPeer* peer = nullptr;
    enet_uint32 connectId = 0;
    uint32_t limitMs = 0;
    double servedMs = 0;
    double silentMs = 0;
    double heardMs = 0;
    double heldUntilMs = 0;
    enet_uint32 calmMs = 0, calmVarianceMs = 0;
};
std::vector<Deadline> g_deadlines;
constexpr double kStepMs = 500;
constexpr enet_uint32 kNeverMs = 80000000;

void Alive(ENetPeer const* peer) {
    for (Deadline& d : g_deadlines)
        if (d.peer == peer) d.silentMs = 0;
}

ENetPeer const* SenderOf(ENetHost const* host) {
    enet_uint16 raw = 0;
    if (host->receivedDataLength < sizeof raw) return nullptr;
    std::memcpy(&raw, host->receivedData, sizeof raw);
    raw = ENET_NET_TO_HOST_16(raw);
    enet_uint16 const id = raw & ~(ENET_PROTOCOL_HEADER_FLAG_MASK | ENET_PROTOCOL_HEADER_SESSION_MASK);
    if (id >= host->peerCount) return nullptr;
    ENetPeer const& peer = host->peers[id];
    bool const its = peer.address.host == host->receivedAddress.host && peer.address.port == host->receivedAddress.port &&
                     peer.incomingSessionID == (raw & ENET_PROTOCOL_HEADER_SESSION_MASK) >> ENET_PROTOCOL_HEADER_SESSION_SHIFT;
    return its ? &peer : nullptr;
}

void AddSilence(ENetHost const* host) {
    std::erase_if(g_deadlines, [](Deadline const& d) { return d.peer->state == ENET_PEER_STATE_DISCONNECTED || d.peer->connectID != d.connectId; });
    double const now = NowMs();
    for (Deadline& d : g_deadlines)
        if (d.peer->host == host) d.silentMs += std::min(kStepMs, now - d.servedMs), d.servedMs = now;
}

ENetPeer* Overdue(ENetHost* host) {
    for (Deadline const& d : g_deadlines) {
        if (d.peer->host != host || d.silentMs < d.limitMs) continue;
        ENetPeer* const peer = d.peer;
        Log("net: nothing from %s for %.0f ms: its connection ends", FormatAddress({peer->address.host, peer->address.port}).c_str(), d.silentMs);
        host->recalculateBandwidthLimits = 1;
        enet_peer_reset(peer);
        return peer;
    }
    return nullptr;
}

constexpr double kStandMs = 1000;
constexpr double kHoldMs = 1000;

void Stood(ENetPeer const* peer) {
    double const now = NowMs();
    for (Deadline& d : g_deadlines) {
        if (d.peer != peer) continue;
        if (now - d.heardMs > kStandMs) {
            if (now >= d.heldUntilMs) d.calmMs = peer->roundTripTime, d.calmVarianceMs = peer->roundTripTimeVariance;
            d.heldUntilMs = now + kHoldMs;
        }
        d.heardMs = now;
    }
}

void HoldRoundTrip(ENetHost const* host) {
    double const now = NowMs();
    for (Deadline const& d : g_deadlines) {
        ENetPeer* const peer = d.peer;
        if (peer->host != host || peer->connectID != d.connectId || now >= d.heldUntilMs || peer->roundTripTime <= d.calmMs) continue;
        peer->roundTripTime = d.calmMs, peer->roundTripTimeVariance = d.calmVarianceMs;
        enet_uint32 const timeout = d.calmMs + 4 * d.calmVarianceMs;
        for (ENetListIterator it = enet_list_begin(&peer->sentReliableCommands); it != enet_list_end(&peer->sentReliableCommands); it = enet_list_next(it)) {
            auto* const c = reinterpret_cast<ENetOutgoingCommand*>(it);
            if (c->sendAttempts != 1 || c->roundTripTimeout <= timeout) continue;
            c->roundTripTimeout = timeout;
            if (static_cast<int32_t>(c->sentTime + timeout - peer->nextTimeout) < 0) peer->nextTimeout = c->sentTime + timeout;
        }
    }
}

struct Known {
    ENetHost* host = nullptr;
    ENetPeer const* peer = nullptr;
    ENetAddress address{};
    enet_uint32 data = 0;
    enet_uint16 theirId = 0, ourId = 0;
    enet_uint8 theirSession = 0, ourSession = 0;
    bool answered = false;
    enet_uint32 answeredMs = 0;
};
std::vector<Known> g_known;
constexpr size_t kMaxDropped = 8;
constexpr enet_uint32 kAnswerEveryMs = 250;

template <class Which>
void Forget(Which which) {
    g_known.erase(std::remove_if(g_known.begin(), g_known.end(), which), g_known.end());
}
void ForgetPeer(ENetPeer const* peer) {
    Forget([=](Known const& k) { return k.peer == peer; });
}

bool SendDropped(Known const& k) {
    enet_uint8 bytes[offsetof(ENetProtocolHeader, sentTime) + sizeof(ENetProtocolDisconnect)];
    enet_uint16 const id = ENET_HOST_TO_NET_16(static_cast<enet_uint16>(k.theirId | k.theirSession << ENET_PROTOCOL_HEADER_SESSION_SHIFT));
    ENetProtocolDisconnect end{};
    end.header.command = static_cast<enet_uint8>(int{ENET_PROTOCOL_COMMAND_DISCONNECT} | int{ENET_PROTOCOL_COMMAND_FLAG_UNSEQUENCED});
    end.header.channelID = 0xFF;
    end.header.reliableSequenceNumber = ENET_HOST_TO_NET_16(1);
    end.data = ENET_HOST_TO_NET_32(k.data);
    std::memcpy(bytes, &id, sizeof id);
    std::memcpy(bytes + sizeof id, &end, sizeof end);
    ENetBuffer buffer{};
    buffer.data = bytes, buffer.dataLength = sizeof bytes;
    return mecoop_enet_socket_send(k.host->socket, &k.address, &buffer, 1) > 0;
}

void EndNow(ENetPeer* peer, uint32_t data) {
    signs::Ended(peer);
    if (LivePeer(peer->host, peer->address, peer)) {
        Log("net: an old connection of %s ended without a word: it has a new one", FormatAddress({peer->address.host, peer->address.port}).c_str());
        enet_peer_reset(peer);
    } else {
        enet_peer_disconnect_now(peer, data);
    }
}

void MarkDropped(Known k) {
    ForgetPeer(k.peer);
    k.peer = nullptr;
    g_known.push_back(k);
    auto const dropped = [](Known const& d) { return !d.peer; };
    if (static_cast<size_t>(std::count_if(g_known.begin(), g_known.end(), dropped)) > kMaxDropped)
        g_known.erase(std::find_if(g_known.begin(), g_known.end(), dropped));
}

bool AnswerDropped(ENetHost* host) {
    if (g_known.empty() || host->receivedDataLength < offsetof(ENetProtocolHeader, sentTime)) return false;
    enet_uint16 raw = 0;
    std::memcpy(&raw, host->receivedData, sizeof raw);
    raw = ENET_NET_TO_HOST_16(raw);
    enet_uint16 const id = raw & ~(ENET_PROTOCOL_HEADER_FLAG_MASK | ENET_PROTOCOL_HEADER_SESSION_MASK);
    enet_uint8 const session = (raw & ENET_PROTOCOL_HEADER_SESSION_MASK) >> ENET_PROTOCOL_HEADER_SESSION_SHIFT;
    if (id >= ENET_PROTOCOL_MAXIMUM_PEER_ID) return false;
    auto const k = std::find_if(g_known.begin(), g_known.end(), [&](Known const& d) {
        return !d.peer && d.host == host && d.address.host == host->receivedAddress.host && d.address.port == host->receivedAddress.port &&
               d.ourId == id && d.ourSession == session;
    });
    if (k == g_known.end() || LivePeer(host, host->receivedAddress)) return false;
    size_t const first = raw & ENET_PROTOCOL_HEADER_FLAG_SENT_TIME ? sizeof(ENetProtocolHeader) : offsetof(ENetProtocolHeader, sentTime);
    if (host->receivedDataLength > first && (host->receivedData[first] & ENET_PROTOCOL_COMMAND_MASK) == ENET_PROTOCOL_COMMAND_DISCONNECT) return false;
    enet_uint32 const now = enet_time_get();
    if (k->answered && now - k->answeredMs < kAnswerEveryMs) return true;
    bool const sent = SendDropped(*k);
    if (!k->answered)
        Log("net: %s still sends on a connection we dropped: told so%s", FormatAddress({k->address.host, k->address.port}).c_str(),
            sent ? "" : " (WARNING the answer didn't go out)");
    k->answered = true, k->answeredMs = now;
    return true;
}

int ENET_CALLBACK Intercept(ENetHost* host, ENetEvent*) {
    if (g_firstLook && g_firstLook(host)) return 1;
    if (g_cut) return 1;
    if (ENetPeer const* of = nullptr; signs::Take(host, of)) {
        Alive(of);
        return 1;
    }
    if (seal::Open(host)) return 1;
    if (AnswerDropped(host)) return 1;
    NoteHeard(host);
    if (ENetPeer const* const peer = SenderOf(host)) Alive(peer), Stood(peer);
    signs::Heard(host);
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
    signs::Closed(h);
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
    signs::Hush();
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
    Forget([=](Known const& k) { return k.host == host; });
    std::erase_if(g_deadlines, [=](Deadline const& d) { return d.peer->host == host; });
    signs::Closed(host);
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

void SetLoseParting(bool on) {
    g_loseParting = on;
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
    signs::Ended(peer);
    ForgetPeer(peer);
    switch (when) {
        case When::Now: EndNow(peer, data); break;
        case When::Queued: enet_peer_disconnect(peer, data); break;
        case When::Later: enet_peer_disconnect_later(peer, data); break;
    }
}

void AnswerOnceDropped(Conn conn, uint32_t data) {
    ENetPeer const* const peer = Access::Peer(conn);
    if (!peer || peer->state != ENET_PEER_STATE_CONNECTED) return;
    Forget([=](Known const& k) {
        return k.peer == peer || (!k.peer && k.host == peer->host && k.address.host == peer->address.host && k.address.port == peer->address.port);
    });
    Known k;
    k.host = peer->host, k.peer = peer, k.address = peer->address, k.data = data;
    k.theirId = peer->outgoingPeerID, k.theirSession = peer->outgoingSessionID;
    k.ourId = peer->incomingPeerID, k.ourSession = peer->incomingSessionID;
    g_known.push_back(k);
}

void DropSilent(Conn conn, uint32_t data) {
    ENetPeer* const peer = Access::Peer(conn);
    if (!peer) return;
    auto const k = std::find_if(g_known.begin(), g_known.end(), [=](Known const& c) { return c.peer == peer; });
    if (k != g_known.end()) MarkDropped(*k);
    EndNow(peer, data);
}

void SetDeadline(Conn conn, uint32_t limitMs) {
    ENetPeer* const peer = Access::Peer(conn);
    if (!peer || peer->state == ENET_PEER_STATE_DISCONNECTED) return;
    enet_peer_timeout(peer, 0, kNeverMs, kNeverMs);
    auto const its = std::find_if(g_deadlines.begin(), g_deadlines.end(), [=](Deadline const& d) { return d.peer == peer; });
    Deadline& d = its != g_deadlines.end() ? *its : g_deadlines.emplace_back();
    if (d.peer != peer || d.connectId != peer->connectID) d = {.peer = peer, .connectId = peer->connectID, .servedMs = NowMs(), .heardMs = NowMs()};
    d.limitMs = limitMs;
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
    signs::Served(host);
    AddSilence(host);
    int got = enet_host_service(host, &e, waitMs);
    HoldRoundTrip(host);
    if (got < 0) return got;
    if (!got) {
        ENetPeer* const over = Overdue(host);
        if (!over) return 0;
        e = {}, e.type = ENET_EVENT_TYPE_DISCONNECT, e.peer = over, got = 1;
    }
    out.peer = Access::MakeConn(e.peer);
    out.channelID = e.channelID;
    out.data = e.data;
    switch (e.type) {
        case ENET_EVENT_TYPE_CONNECT: out.type = EventType::Connect, signs::Connected(e.peer); break;
        case ENET_EVENT_TYPE_RECEIVE: out.type = EventType::Receive, Access::Raw(out.packet) = e.packet; break;
        case ENET_EVENT_TYPE_DISCONNECT:
            out.type = EventType::Disconnect;
            signs::Ended(e.peer);
            if (auto const k = std::find_if(g_known.begin(), g_known.end(), [&](Known const& c) { return c.peer == e.peer; });
                !e.data && k != g_known.end()) {
                Known const dropped = *k;
                MarkDropped(dropped);
                if (!g_cut && !g_loseParting && !LivePeer(dropped.host, dropped.address) && SendDropped(dropped)) Log("net: the deadline dropped %s: told so once", FormatAddress({dropped.address.host, dropped.address.port}).c_str());
            }
            ForgetPeer(e.peer);
            break;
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
