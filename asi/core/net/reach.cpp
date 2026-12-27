// Copyright © 2026 Konstantin Köppe and Dominik König (Mellow Fellows) and contributors (see CONTRIBUTORS)
// SPDX-License-Identifier: LicenseRef-MellowFellows-Noncommercial-1.0
// See LICENSE.md.
#include "core/net/reach.hpp"

#include <winsock2.h>
#include <ws2tcpip.h>
#include <iphlpapi.h>
#include <windows.h>
#include <bcrypt.h>

#include <enet/enet.h>
#include <miniupnpc.h>
#include <sodium.h>
#include <upnpcommands.h>
#include <upnperrors.h>

#include <algorithm>
#include <chrono>
#include <condition_variable>
#include <cstring>
#include <cwctype>
#include <deque>
#include <mutex>
#include <thread>

#include "core/base/log.hpp"
#include "core/net/joincode.hpp"
#include "core/net/link.hpp"
#include "core/net/partner.hpp"
#include "core/net/seal.hpp"
#include "core/session/names.hpp"
#include "core/session/protocol.hpp"
#include "core/ui/text.hpp"

using namespace mecoop;

namespace reach {
namespace {

Game g_game;

ENetHost* OpenJoinSocket(uint16_t port = 0) {
    link::SetFirstLook(OnDatagram);
    return link::OpenJoinHost(port, proto::kChannelCount);
}

struct Server {
    char const* name;
    char const* port;
};
constexpr Server kServers[] = {{"stun.l.google.com", "19302"}, {"stun.cloudflare.com", "3478"}};
constexpr size_t kServerCount = sizeof kServers / sizeof kServers[0];

constexpr uint32_t kMagicCookie = 0x2112A442;
constexpr uint16_t kBindingRequest = 0x0001, kBindingSuccess = 0x0101;
constexpr uint16_t kAttrMappedAddress = 0x0001, kAttrXorMappedAddress = 0x0020;
constexpr int kResendMs[] = {0, 500, 1500};
constexpr int kAnswerDeadlineMs = 3500;

struct Pending {
    uint8_t id[12] = {};
    bool answered = false;
    uint32_t address = 0;
    uint16_t port = 0;
};

enum class Method { None, Upnp, NatPmp };
struct Mapping {
    Method method = Method::None;
    uint16_t internal = 0, external = 0;
    uint32_t lease = 0;
    uint32_t gateway = 0;
    std::string control, service;
    std::string client;
};
constexpr char kDescription[] = "ME-Coop";
constexpr uint32_t kLeaseS = 3600;
constexpr int kUpnpDiscoverMs = 2000;
constexpr int kNatPmpWaitMs[] = {250, 500, 1000, 2000};

enum class JobKind { Discover, Unmap };
struct Job {
    JobKind kind;
    uint64_t generation;
    uint16_t port;
    Mapping mapping;
};

std::mutex g_mutex;
std::condition_variable g_wake;
std::deque<Job> g_jobs;
std::thread* g_worker = nullptr;
bool g_quit = false;
uint64_t g_generation = 0;
ENetHost* g_host = nullptr;
ENetSocket g_socket = ENET_SOCKET_NULL;
Pending g_pending[kServerCount];
View g_view;
Mapping g_mapping;

uint16_t Be16(uint8_t const* p) {
    return static_cast<uint16_t>(p[0] << 8 | p[1]);
}
uint32_t Be32(uint8_t const* p) {
    return static_cast<uint32_t>(p[0]) << 24 | static_cast<uint32_t>(p[1]) << 16 | static_cast<uint32_t>(p[2]) << 8 | p[3];
}

std::string Dotted(uint32_t a) {
    char text[16];
    snprintf(text, sizeof text, "%u.%u.%u.%u", a >> 24 & 255, a >> 16 & 255, a >> 8 & 255, a & 255);
    return text;
}

void LogIpv6() {
    ULONG size = 16 * 1024;
    for (int attempt = 0; attempt < 2; ++attempt) {
        std::string buffer(size, '\0');
        auto* list = reinterpret_cast<IP_ADAPTER_ADDRESSES*>(buffer.data());
        ULONG r = GetAdaptersAddresses(AF_INET6, GAA_FLAG_SKIP_ANYCAST | GAA_FLAG_SKIP_MULTICAST | GAA_FLAG_SKIP_DNS_SERVER, nullptr, list, &size);
        if (r == ERROR_BUFFER_OVERFLOW) continue;
        if (r != NO_ERROR) return Log("reach: IPv6: this PC's addresses unreadable (GetAdaptersAddresses %lu)", r);
        for (auto* a = list; a; a = a->Next) {
            if (a->OperStatus != IfOperStatusUp || a->IfType == IF_TYPE_SOFTWARE_LOOPBACK) continue;
            for (auto* u = a->FirstUnicastAddress; u; u = u->Next) {
                auto const* in6 = reinterpret_cast<sockaddr_in6 const*>(u->Address.lpSockaddr);
                uint8_t const* b = in6->sin6_addr.s6_addr;
                if ((b[0] & 0xE0) != 0x20) continue;
                char text[64] = {};
                inet_ntop(AF_INET6, &in6->sin6_addr, text, sizeof text);
                return Log("reach: IPv6: this PC has a global address (%s)", text);
            }
        }
        break;
    }
    Log("reach: IPv6: this PC has no global address");
}

bool Stale(Job const& job) {
    return g_quit || job.generation != g_generation || !g_host;
}

bool LookUp(Job const& job) {
    LogIpv6();
    ENetAddress to[kServerCount] = {};
    bool resolved[kServerCount] = {};
    for (size_t i = 0; i < kServerCount; ++i) {
        addrinfo hints{}, *found = nullptr;
        hints.ai_family = AF_INET, hints.ai_socktype = SOCK_DGRAM;
        if (int r = getaddrinfo(kServers[i].name, kServers[i].port, &hints, &found); r != 0 || !found) {
            Log("reach: STUN server %s not found (getaddrinfo %d)", kServers[i].name, r);
            continue;
        }
        auto const* in = reinterpret_cast<sockaddr_in const*>(found->ai_addr);
        to[i].host = in->sin_addr.s_addr;
        to[i].port = ntohs(in->sin_port);
        resolved[i] = true;
        freeaddrinfo(found);
    }
    auto const start = std::chrono::steady_clock::now();
    uint8_t request[kServerCount][20] = {};
    {
        std::lock_guard lock(g_mutex);
        if (Stale(job)) return false;
        for (size_t i = 0; i < kServerCount; ++i) {
            g_pending[i] = {};
            if (BCryptGenRandom(nullptr, g_pending[i].id, sizeof g_pending[i].id, BCRYPT_USE_SYSTEM_PREFERRED_RNG) != 0)
                return g_view.pub = View::Public::NotFound, g_view.fwd = View::Forward::NotAvailable, Log("reach: no random transaction id (BCryptGenRandom failed): no lookup"), false;
            uint8_t* m = request[i];
            m[0] = kBindingRequest >> 8, m[1] = kBindingRequest & 255;
            m[4] = kMagicCookie >> 24, m[5] = kMagicCookie >> 16 & 255, m[6] = kMagicCookie >> 8 & 255, m[7] = kMagicCookie & 255;
            memcpy(m + 8, g_pending[i].id, 12);
        }
    }
    auto const allAnswered = [&] {
        for (size_t i = 0; i < kServerCount; ++i)
            if (resolved[i] && !g_pending[i].answered) return false;
        return true;
    };
    {
        std::unique_lock lock(g_mutex);
        for (int sendAt : kResendMs) {
            if (!g_wake.wait_until(lock, start + std::chrono::milliseconds(sendAt), [&] { return Stale(job) || allAnswered(); })) {
                for (size_t i = 0; i < kServerCount; ++i) {
                    if (!resolved[i] || g_pending[i].answered) continue;
                    ENetBuffer buffer{};
                    buffer.data = request[i], buffer.dataLength = sizeof request[i];
                    if (enet_socket_send(g_socket, &to[i], &buffer, 1) < 0) Log("reach: STUN request to %s not sent (%d)", kServers[i].name, WSAGetLastError());
                }
            }
            if (Stale(job)) return false;
            if (allAnswered()) break;
        }
        g_wake.wait_until(lock, start + std::chrono::milliseconds(kAnswerDeadlineMs), [&] { return Stale(job) || allAnswered(); });
        if (Stale(job)) return false;
    }
    long long const ms = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - start).count();
    Pending answers[kServerCount];
    {
        std::lock_guard lock(g_mutex);
        for (size_t i = 0; i < kServerCount; ++i) answers[i] = g_pending[i];
    }
    int first = -1;
    for (size_t i = 0; i < kServerCount; ++i) {
        if (answers[i].answered) {
            Log("reach: STUN %s:%s answered: we are %s:%u to it", kServers[i].name, kServers[i].port, Dotted(answers[i].address).c_str(), answers[i].port);
            if (first < 0) first = static_cast<int>(i);
        } else if (resolved[i]) Log("reach: STUN %s:%s didn't answer in %d ms", kServers[i].name, kServers[i].port, kAnswerDeadlineMs);
    }
    View view;
    if (first < 0) {
        view.pub = View::Public::NotFound;
        Log("reach: no public address found: no STUN server answered (%lld ms)", ms);
    } else {
        view.pub = View::Public::Found, view.address = Dotted(answers[first].address), view.port = answers[first].port;
        Log("reach: public address %s:%u (our UDP port %u; %lld ms)", view.address.c_str(), view.port, job.port, ms);
        if (answers[0].answered && answers[1].answered) {
            if (answers[0].address == answers[1].address && answers[0].port == answers[1].port)
                Log("reach: mapping: endpoint-independent (both servers saw %s:%u)", view.address.c_str(), view.port);
            else
                Log("reach: mapping: endpoint-dependent (the servers saw %s:%u and %s:%u)", Dotted(answers[0].address).c_str(), answers[0].port,
                    Dotted(answers[1].address).c_str(), answers[1].port);
        } else Log("reach: mapping: unknown (one server answered)");
        if (view.port == job.port) Log("reach: the router kept our port %u", job.port);
        else Log("reach: the router maps our port %u to another (%u)", job.port, view.port);
    }
    std::lock_guard lock(g_mutex);
    if (Stale(job)) return false;
    view.fwd = View::Forward::Asking;
    g_view = view;
    return true;
}

bool BehindAnotherNat(uint32_t a) {
    return (a >> 24) == 10 || (a >> 20) == (172u << 4 | 1) || (a >> 16) == (192u << 8 | 168) || (a >> 22) == (100u << 2 | 1);
}

uint32_t ParseDotted(char const* text) {
    unsigned b[4];
    char end;
    if (sscanf(text, "%u.%u.%u.%u%c", &b[0], &b[1], &b[2], &b[3], &end) != 4 || b[0] > 255 || b[1] > 255 || b[2] > 255 || b[3] > 255) return 0;
    return b[0] << 24 | b[1] << 16 | b[2] << 8 | b[3];
}

struct Found {
    enum class Is { NotAvailable, Mapped, Hand, DoubleNat } is = Is::NotAvailable;
    Mapping mapping;
    uint32_t outside = 0;
};

bool InFrontOfRouter(uint32_t outside, uint32_t seen) {
    return BehindAnotherNat(outside) || (seen && outside && outside != seen);
}

bool UpnpMap(uint16_t port, uint32_t seen, Found* out) {
    int error = 0;
    UPNPDev* devices = upnpDiscover(kUpnpDiscoverMs, nullptr, nullptr, UPNP_LOCAL_PORT_ANY, 0, 2, &error);
    if (!devices) return Log("reach: port mapping: no UPnP device answered (%d)", error), false;
    UPNPUrls urls{};
    IGDdatas data{};
    char lan[64] = {}, wan[64] = {};
    int const igd = UPNP_GetValidIGD(devices, &urls, &data, lan, sizeof lan, wan, sizeof wan);
    freeUPNPDevlist(devices);
    if (igd != UPNP_CONNECTED_IGD && igd != UPNP_PRIVATEIP_IGD) {
        if (igd != UPNP_NO_IGD) FreeUPNPUrls(&urls);
        Log("reach: port mapping: no connected UPnP gateway (%d)", igd);
        return false;
    }
    out->outside = ParseDotted(wan);
    if (igd == UPNP_PRIVATEIP_IGD || InFrontOfRouter(out->outside, seen)) {
        Log("reach: port mapping: the UPnP gateway's outside address %s isn't where the internet sees us (%s): another NAT is in front of it, nothing mapped",
            wan, seen ? Dotted(seen).c_str() : "unknown");
        out->is = Found::Is::DoubleNat;
        FreeUPNPUrls(&urls);
        return true;
    }
    char const* control = urls.controlURL;
    char const* service = data.first.servicetype;
    char portText[8];
    snprintf(portText, sizeof portText, "%u", port);
    char client[16] = {}, inPort[6] = {}, desc[80] = {}, enabled[4] = {}, lease[16] = {};
    if (UPNP_GetSpecificPortMappingEntry(control, service, portText, "UDP", nullptr, client, inPort, desc, enabled, lease) == UPNPCOMMAND_SUCCESS) {
        if (!strcmp(desc, kDescription) && !strcmp(client, lan)) {
            int const r = UPNP_DeletePortMapping(control, service, portText, "UDP", nullptr);
            Log("reach: port mapping: a left-over mapping of ours on UDP %u (to %s:%s) removed (%d)", port, client, inPort, r);
        } else if (!strcmp(client, lan) && atoi(inPort) == port) {
            Log("reach: port mapping: UDP %u is forwarded to this PC already (\"%s\", not ours: left as it is)", port, desc);
            out->is = Found::Is::Hand;
            FreeUPNPUrls(&urls);
            return true;
        } else {
            Log("reach: port mapping: UDP %u is forwarded to another device (%s:%s, \"%s\"): not mapped", port, client, inPort, desc);
            FreeUPNPUrls(&urls);
            return true;
        }
    }
    char leaseText[16];
    snprintf(leaseText, sizeof leaseText, "%u", kLeaseS);
    uint32_t granted = kLeaseS;
    int r = UPNP_AddPortMapping(control, service, portText, portText, lan, kDescription, "UDP", nullptr, leaseText);
    if (r == 725) {
        granted = 0;
        r = UPNP_AddPortMapping(control, service, portText, portText, lan, kDescription, "UDP", nullptr, "0");
    }
    if (r != UPNPCOMMAND_SUCCESS) {
        Log("reach: port mapping: the UPnP gateway refused UDP %u (%d, %s)", port, r, strupnperror(r));
    } else {
        out->is = Found::Is::Mapped;
        out->mapping = {Method::Upnp, port, port, granted, 0, control, service, lan};
        Log("reach: port mapping: UPnP: UDP %u forwarded to %s:%u, lease %u s (outside address %s)", port, lan, port, granted, wan);
    }
    FreeUPNPUrls(&urls);
    return true;
}

uint32_t Gateway() {
    MIB_IPFORWARDROW row{};
    if (GetBestRoute(htonl(0x08080808), 0, &row) != NO_ERROR) return 0;
    return row.dwForwardNextHop;
}

bool NatPmpAsk(uint32_t gateway, uint8_t const* request, int length, uint8_t* answer, int answerLength, uint8_t op) {
    SOCKET s = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    if (s == INVALID_SOCKET) return false;
    sockaddr_in to{};
    to.sin_family = AF_INET, to.sin_port = htons(5351), to.sin_addr.s_addr = gateway;
    bool got = false;
    for (int waitMs : kNatPmpWaitMs) {
        if (sendto(s, reinterpret_cast<char const*>(request), length, 0, reinterpret_cast<sockaddr*>(&to), sizeof to) < 0) break;
        DWORD timeout = static_cast<DWORD>(waitMs);
        setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, reinterpret_cast<char const*>(&timeout), sizeof timeout);
        sockaddr_in from{};
        int fromLength = sizeof from;
        int const n = recvfrom(s, reinterpret_cast<char*>(answer), answerLength, 0, reinterpret_cast<sockaddr*>(&from), &fromLength);
        if (n >= answerLength && from.sin_addr.s_addr == gateway && answer[0] == 0 && answer[1] == (128 | op)) {
            got = true;
            break;
        }
    }
    closesocket(s);
    return got;
}

int NatPmpMap(uint32_t gateway, uint16_t internal, uint16_t external, uint32_t lease, uint16_t* mapped, uint32_t* granted) {
    uint8_t q[12] = {0, 1, 0, 0, static_cast<uint8_t>(internal >> 8), static_cast<uint8_t>(internal), static_cast<uint8_t>(external >> 8),
                     static_cast<uint8_t>(external), static_cast<uint8_t>(lease >> 24), static_cast<uint8_t>(lease >> 16),
                     static_cast<uint8_t>(lease >> 8), static_cast<uint8_t>(lease)};
    uint8_t a[16] = {};
    if (!NatPmpAsk(gateway, q, sizeof q, a, sizeof a, 1)) return -1;
    *mapped = Be16(a + 10), *granted = Be32(a + 12);
    return Be16(a + 2);
}

void NatPmpTry(uint16_t port, uint32_t seen, Found* out) {
    uint32_t const gateway = Gateway();
    if (!gateway) return Log("reach: port mapping: no router found (no default route)");
    std::string const router = Dotted(ntohl(gateway));
    uint8_t q[2] = {0, 0}, a[12] = {};
    if (!NatPmpAsk(gateway, q, sizeof q, a, sizeof a, 0)) return Log("reach: port mapping: no NAT-PMP answer from the router %s", router.c_str());
    if (Be16(a + 2) != 0) return Log("reach: port mapping: the router %s's NAT-PMP refused its outside address (%u)", router.c_str(), Be16(a + 2));
    out->outside = Be32(a + 8);
    if (InFrontOfRouter(out->outside, seen)) {
        out->is = Found::Is::DoubleNat;
        return Log("reach: port mapping: the router %s's outside address %s isn't where the internet sees us (%s): another NAT is in front of it, nothing mapped",
                   router.c_str(), Dotted(out->outside).c_str(), seen ? Dotted(seen).c_str() : "unknown");
    }
    uint16_t mapped = 0;
    uint32_t granted = 0;
    int const r = NatPmpMap(gateway, port, port, kLeaseS, &mapped, &granted);
    if (r != 0) return Log("reach: port mapping: the router %s's NAT-PMP refused UDP %u (%d)", router.c_str(), port, r);
    out->is = Found::Is::Mapped;
    out->mapping = {Method::NatPmp, port, mapped, granted, gateway, {}, {}, {}};
    Log("reach: port mapping: NAT-PMP: UDP %u forwarded from outside port %u, lease %u s (router %s, outside address %s)", port, mapped, granted,
        router.c_str(), Dotted(out->outside).c_str());
}

void Unmap(Mapping const& m) {
    if (m.method == Method::Upnp) {
        char portText[8];
        snprintf(portText, sizeof portText, "%u", m.external);
        int const r = UPNP_DeletePortMapping(m.control.c_str(), m.service.c_str(), portText, "UDP", nullptr);
        if (r == UPNPCOMMAND_SUCCESS) Log("reach: port mapping: removed (UPnP, UDP %u)", m.external);
        else Log("reach: port mapping: the UPnP gateway didn't remove UDP %u (%d, %s): its lease ends it", m.external, r, strupnperror(r));
    } else if (m.method == Method::NatPmp) {
        uint16_t mapped = 0;
        uint32_t granted = 0;
        int const r = NatPmpMap(m.gateway, m.internal, 0, 0, &mapped, &granted);
        if (r == 0) Log("reach: port mapping: removed (NAT-PMP, UDP %u)", m.internal);
        else Log("reach: port mapping: the router didn't remove UDP %u (NAT-PMP %d): its lease ends it", m.internal, r);
    }
}

void Keep(Job const& job, Mapping m) {
    while (m.method != Method::None && m.lease) {
        {
            std::unique_lock lock(g_mutex);
            if (g_wake.wait_for(lock, std::chrono::seconds(std::max<uint32_t>(m.lease / 2, 10)), [&] { return Stale(job); })) return;
        }
        if (m.method == Method::Upnp) {
            char portText[8], leaseText[16];
            snprintf(portText, sizeof portText, "%u", m.external);
            snprintf(leaseText, sizeof leaseText, "%u", m.lease);
            int const r = UPNP_AddPortMapping(m.control.c_str(), m.service.c_str(), portText, portText, m.client.c_str(), kDescription, "UDP", nullptr, leaseText);
            if (r == UPNPCOMMAND_SUCCESS) Log("reach: port mapping: renewed (UPnP, UDP %u, %u s)", m.external, m.lease);
            else Log("reach: port mapping: the UPnP gateway refused the renewal of UDP %u (%d, %s)", m.external, r, strupnperror(r));
        } else {
            uint16_t mapped = 0;
            uint32_t granted = 0;
            int const r = NatPmpMap(m.gateway, m.internal, m.external, kLeaseS, &mapped, &granted);
            if (r == 0) {
                Log("reach: port mapping: renewed (NAT-PMP, UDP %u from outside %u, %u s)", m.internal, mapped, granted);
                m.lease = granted;
                if (mapped != m.external) {
                    m.external = mapped;
                    std::lock_guard lock(g_mutex);
                    if (!Stale(job)) g_mapping.external = mapped, g_view.port = mapped;
                }
            }
            else Log("reach: port mapping: the router refused the renewal of UDP %u (NAT-PMP %d)", m.internal, r);
        }
    }
}

struct Lan {
    std::vector<uint32_t> addresses;
    std::vector<bool> vpn;
    std::vector<std::pair<uint32_t, int>> subnets;
};
void HostCodeReady(Lan const& lan);
Lan ReadLan();

void Discover(Job const& job) {
    if (!LookUp(job)) return;
    uint32_t seen = 0;
    {
        std::lock_guard lock(g_mutex);
        if (g_view.pub == View::Public::Found) seen = ParseDotted(g_view.address.c_str());
    }
    Found found;
    if (!UpnpMap(job.port, seen, &found)) NatPmpTry(job.port, seen, &found);
    Lan const lan = ReadLan();
    bool stale = true;
    {
        std::lock_guard lock(g_mutex);
        if (!Stale(job)) {
            g_mapping = found.mapping;
            View& v = g_view;
            v.fwd = found.is == Found::Is::Mapped      ? View::Forward::Mapped
                    : found.is == Found::Is::Hand      ? View::Forward::Mapped
                    : found.is == Found::Is::DoubleNat ? View::Forward::DoubleNat
                                                       : View::Forward::NotAvailable;
            v.how = found.mapping.method == Method::Upnp ? "UPnP" : found.mapping.method == Method::NatPmp ? "NAT-PMP" : "by hand";
            if (found.is == Found::Is::Mapped) v.port = found.mapping.external;
            if (v.pub != View::Public::Found && found.outside && !BehindAnotherNat(found.outside) &&
                (found.is == Found::Is::Mapped || found.is == Found::Is::Hand))
                v.pub = View::Public::Found, v.address = Dotted(found.outside);
            if (found.is == Found::Is::Hand) v.port = job.port;
            if (found.is == Found::Is::NotAvailable) Log("reach: port mapping: not available");
            stale = false;
            HostCodeReady(lan);
        }
    }
    if (stale) return Unmap(found.mapping);
    Keep(job, found.mapping);
}

void Work() {
    for (;;) {
        Job job;
        {
            std::unique_lock lock(g_mutex);
            g_wake.wait(lock, [] { return g_quit || !g_jobs.empty(); });
            if (g_jobs.empty()) return;
            job = g_jobs.front();
            g_jobs.pop_front();
        }
        switch (job.kind) {
            case JobKind::Discover: Discover(job); break;
            case JobKind::Unmap: Unmap(job.mapping); break;
        }
    }
}

using joincode::Candidate;

constexpr uint8_t kPunchMagic[7] = {0xFF, 'M', 'E', 'P', 'U', 'N', 'C'};
constexpr uint8_t kPing = 1, kPong = 2;
constexpr size_t kPunchSize = 7 + 1 + 8 + 16;
constexpr int kPunchEveryMs = 250;
constexpr int kRefreshMs = 15000;
constexpr double kGiveUpMs = 20000, kWaitForHostMs = 180000;

struct Addr {
    uint32_t host = 0;
    uint16_t port = 0;
    bool operator==(Addr const& o) const { return host == o.host && port == o.port; }
};

std::string AddrText(Addr a) {
    return Dotted(ntohl(a.host)) + ":" + std::to_string(a.port);
}

struct Key {
    enum class Kind : uint8_t { Session = 1, Friend = 2 } kind = Kind::Session;
    int tag = 1;
    std::array<uint8_t, 32> punch{};
    std::array<uint8_t, 32> psk{};
};
constexpr int kFirstFriendTag = 2;
constexpr size_t kMaxFriends = 2;
Key MakeKey(Key::Kind kind, uint8_t const* secret, size_t n, int tag) {
    Key k;
    k.kind = kind, k.tag = tag;
    uint8_t base[32];
    static constexpr uint8_t kSession[] = "ME-Coop session token v1 (ADR 0201)", kFriend[] = "ME-Coop friend key v1 (ADR 0201)!";
    if (kind == Key::Kind::Session) crypto_generichash(base, sizeof base, secret, n, kSession, sizeof kSession - 1);
    else crypto_generichash(base, sizeof base, secret, n, kFriend, sizeof kFriend - 1);
    static constexpr uint8_t kPunchLabel[] = "punch", kSealLabel[] = "seal";
    crypto_generichash(k.punch.data(), k.punch.size(), kPunchLabel, sizeof kPunchLabel - 1, base, sizeof base);
    crypto_generichash(k.psk.data(), k.psk.size(), kSealLabel, sizeof kSealLabel - 1, base, sizeof base);
    sodium_memzero(base, sizeof base);
    return k;
}
char const* KeyName(Key::Kind k) {
    return k == Key::Kind::Session ? "the code's" : "the friend key's";
}

struct Target {
    Addr addr;
    Candidate::Kind kind = Candidate::Kind::Public;
    uint8_t key = 0;
};
struct Verified {
    Addr addr;
    uint8_t key = 0;
};

struct Best {
    bool set = false;
    Addr addr;
    int rank = 0;
    int answers = 0;
    double firstMs = 0;
    uint8_t key = 0;
    uint32_t round = 0;
};
constexpr int kBestWaitRounds = 4;
constexpr size_t kSentKept = 256;

enum class Role { None, Host, Join };
struct Friend {
    partner::Entry entry;
    uint8_t key = 0;
    std::vector<Target> targets;
};
struct Punch {
    Role role = Role::None;
    uint64_t generation = 0;
    std::array<uint8_t, 16> token{};
    std::vector<Key> keys;
    joincode::Code own;
    CodeView view;
    std::vector<Target> peer;
    double pastedMs = 0;
    double heardMs = 0;
    double nextPunchMs = 0, nextRefreshMs = 0;
    std::vector<Verified> verified;
    std::vector<Target> reply;
    std::vector<Friend> friends;
    std::vector<uint64_t> in;
    bool full = false;
    int nextFriendTag = kFirstFriendTag;
    bool remembered = false;
    struct Owed {
        Addr to;
        uint8_t key = 0;
        uint8_t nonce[8] = {};
    };
    std::deque<Owed> pongs;
    struct Sent {
        Addr to;
        uint32_t round = 0;
        uint8_t nonce[8] = {};
    };
    std::deque<Sent> sent;
    uint32_t round = 0;
    ENetHost* joinHost = nullptr;
    uint16_t ourPort = 0;
    bool found = false, handed = false;
    Addr path;
    Best best;
    Pending stun[kServerCount];
    double stunStartMs = 0;
    size_t stunSent = 0;
    Pending refresh;
};
Punch g_punch;

Target const* PeerAt(Addr a) {
    for (Target const& t : g_punch.peer)
        if (t.addr == a) return &t;
    return nullptr;
}
std::thread* g_puncher = nullptr;
bool g_restricted = false;
bool g_testPublicLoop = false;
bool g_testMaking = false, g_testNoCode = false;
bool g_testWrongKey = false;
std::vector<std::pair<uint32_t, int>> g_subnets;
ENetAddress g_stunAddress[kServerCount] = {};
bool g_stunResolved[kServerCount] = {}, g_stunLooked = false;

double NowMs() {
    return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now().time_since_epoch()).count();
}

bool IsVpnAdapter(IP_ADAPTER_ADDRESSES const* a, uint32_t address) {
    if (a->IfType == IF_TYPE_PPP || a->IfType == IF_TYPE_TUNNEL || a->IfType == IF_TYPE_PROP_VIRTUAL) return true;
    if ((address & 0xFFC00000u) == 0x64400000u || (address >> 24) == 25) return true;
    std::wstring name = a->FriendlyName ? a->FriendlyName : L"";
    name += L" ";
    name += a->Description ? a->Description : L"";
    for (wchar_t& c : name) c = static_cast<wchar_t>(towlower(c));
    for (wchar_t const* word : {L"vpn", L"tap-", L"tap ", L"tun", L"wireguard", L"wg", L"tailscale", L"zerotier", L"hamachi", L"wintun", L"openvpn"})
        if (name.find(word) != std::wstring::npos) return true;
    return false;
}

std::vector<uint32_t> LanAddresses(std::vector<std::pair<uint32_t, int>>* subnets, std::vector<bool>* vpn = nullptr) {
    std::vector<uint32_t> out;
    ULONG size = 16 * 1024;
    for (int attempt = 0; attempt < 2; ++attempt) {
        std::string buffer(size, '\0');
        auto* list = reinterpret_cast<IP_ADAPTER_ADDRESSES*>(buffer.data());
        ULONG r = GetAdaptersAddresses(AF_INET, GAA_FLAG_SKIP_ANYCAST | GAA_FLAG_SKIP_MULTICAST | GAA_FLAG_SKIP_DNS_SERVER, nullptr, list, &size);
        if (r == ERROR_BUFFER_OVERFLOW) continue;
        if (r != NO_ERROR) return Log("reach: this PC's addresses unreadable (GetAdaptersAddresses %lu)", r), out;
        for (auto* a = list; a; a = a->Next) {
            if (a->OperStatus != IfOperStatusUp || a->IfType == IF_TYPE_SOFTWARE_LOOPBACK) continue;
            for (auto* u = a->FirstUnicastAddress; u; u = u->Next) {
                uint32_t const v = ntohl(reinterpret_cast<sockaddr_in const*>(u->Address.lpSockaddr)->sin_addr.s_addr);
                if ((v >> 24) == 127 || (v >> 16) == (169u << 8 | 254)) continue;
                if (std::find(out.begin(), out.end(), v) == out.end()) {
                    out.push_back(v);
                    if (vpn) vpn->push_back(IsVpnAdapter(a, v));
                }
                if (subnets) subnets->push_back({v, std::min<int>(u->OnLinkPrefixLength, 32)});
            }
        }
        break;
    }
    return out;
}

Lan ReadLan() {
    Lan lan;
    lan.addresses = LanAddresses(&lan.subnets, &lan.vpn);
    return lan;
}

void ResolveStun() {
    if (g_stunLooked) return;
    g_stunLooked = true;
    for (size_t i = 0; i < kServerCount; ++i) {
        addrinfo hints{}, *found = nullptr;
        hints.ai_family = AF_INET, hints.ai_socktype = SOCK_DGRAM;
        if (int r = getaddrinfo(kServers[i].name, kServers[i].port, &hints, &found); r != 0 || !found) {
            Log("reach: STUN server %s not found (getaddrinfo %d)", kServers[i].name, r);
            continue;
        }
        auto const* in = reinterpret_cast<sockaddr_in const*>(found->ai_addr);
        g_stunAddress[i].host = in->sin_addr.s_addr, g_stunAddress[i].port = ntohs(in->sin_port);
        g_stunResolved[i] = true;
        freeaddrinfo(found);
    }
}

ENetSocket PunchSocket() {
    if (g_punch.role == Role::Host) return g_socket;
    if (g_punch.role == Role::Join && g_punch.joinHost && !g_punch.handed) return g_punch.joinHost->socket;
    return ENET_SOCKET_NULL;
}

void SendTo(ENetSocket s, Addr to, uint8_t const* data, size_t n) {
    ENetAddress a{};
    a.host = to.host, a.port = to.port;
    ENetBuffer b{};
    b.data = const_cast<uint8_t*>(data), b.dataLength = n;
    enet_socket_send(s, &a, &b, 1);
}

void PunchTag(Key const& k, uint8_t const* sixteen, Role sender, uint8_t (&tag)[16]) {
    uint8_t m[17];
    memcpy(m, sixteen, 16);
    m[16] = sender == Role::Host ? 'H' : 'J';
    crypto_generichash(tag, sizeof tag, m, sizeof m, k.punch.data(), k.punch.size());
}

void SendPunch(ENetSocket s, Addr to, uint8_t type, uint8_t key, uint8_t const* nonce = nullptr) {
    if (key >= g_punch.keys.size()) return;
    uint8_t m[kPunchSize];
    memcpy(m, kPunchMagic, 7);
    m[7] = type;
    if (nonce) memcpy(m + 8, nonce, 8);
    else {
        randombytes_buf(m + 8, 8);
        Punch::Sent sent{to, g_punch.round, {}};
        memcpy(sent.nonce, m + 8, 8);
        g_punch.sent.push_back(sent);
        while (g_punch.sent.size() > kSentKept) g_punch.sent.pop_front();
    }
    uint8_t tag[16];
    PunchTag(g_punch.keys[key], m, g_punch.role, tag);
    memcpy(m + 16, tag, 16);
    SendTo(s, to, m, sizeof m);
}

int PunchKey(uint8_t const* d) {
    Role const sender = g_punch.role == Role::Host ? Role::Join : Role::Host;
    for (size_t i = 0; i < g_punch.keys.size(); ++i) {
        uint8_t tag[16];
        PunchTag(g_punch.keys[i], d, sender, tag);
        if (sodium_memcmp(tag, d + 16, 16) == 0) return static_cast<int>(i);
    }
    return -1;
}

bool StunRequest(ENetSocket s, size_t server, Pending* p) {
    if (!g_stunResolved[server]) return false;
    *p = {};
    if (BCryptGenRandom(nullptr, p->id, sizeof p->id, BCRYPT_USE_SYSTEM_PREFERRED_RNG) != 0) return false;
    uint8_t m[20] = {kBindingRequest >> 8, kBindingRequest & 255, 0, 0, kMagicCookie >> 24, kMagicCookie >> 16 & 255, kMagicCookie >> 8 & 255,
                     kMagicCookie & 255};
    memcpy(m + 8, p->id, 12);
    SendTo(s, {g_stunAddress[server].host, g_stunAddress[server].port}, m, sizeof m);
    return true;
}

void CodeMade(char const* what) {
    g_punch.view.code = joincode::Encode(g_punch.own);
    g_punch.view.own = CodeView::Own::Ready;
    for (Candidate const& c : g_punch.own.candidates) Log("reach: %s's candidate %s", what, joincode::Describe(c).c_str());
    Log("reach: %s: %s", what, g_punch.view.code.c_str());
}

void AddCandidate(Candidate::Kind kind, uint32_t address, uint16_t port) {
    Candidate const c{kind, address, port};
    auto& list = g_punch.own.candidates;
    if (address && port && std::find(list.begin(), list.end(), c) == list.end() && list.size() < joincode::kMaxCandidates) list.push_back(c);
}

void AddLanCandidates(Lan const& lan) {
    for (size_t i = 0; i < lan.addresses.size(); ++i)
        AddCandidate(i < lan.vpn.size() && lan.vpn[i] ? Candidate::Kind::Vpn : Candidate::Kind::Lan, lan.addresses[i], g_punch.ourPort);
}

void HostCodeReady(Lan const& lan) {
    if (g_punch.role != Role::Host || g_punch.generation != g_generation) return;
    if (g_testPublicLoop) AddCandidate(Candidate::Kind::Public, 0x7F000001u, g_punch.ourPort);
    if (g_view.pub == View::Public::Found) {
        uint32_t const pub = ParseDotted(g_view.address.c_str());
        for (Pending const& p : g_pending)
            if (p.answered) AddCandidate(Candidate::Kind::Public, p.address, p.port);
        if (g_mapping.method != Method::None) AddCandidate(Candidate::Kind::Mapped, pub, g_mapping.external);
        else if (g_view.fwd == View::Forward::Mapped) AddCandidate(Candidate::Kind::Mapped, pub, g_view.port);
    }
    AddLanCandidates(lan);
    g_subnets = lan.subnets;
    CodeMade("our code");
    g_punch.nextRefreshMs = NowMs() + kRefreshMs;
}

void ReplyCodeReady(Lan const& lan) {
    for (size_t i = 0; i < kServerCount; ++i) {
        Pending const& p = g_punch.stun[i];
        if (p.answered) Log("reach: STUN %s:%s answered: we are %s:%u to it", kServers[i].name, kServers[i].port, Dotted(p.address).c_str(), p.port);
        if (p.answered) AddCandidate(Candidate::Kind::Public, p.address, p.port);
    }
    AddLanCandidates(lan);
    g_subnets = lan.subnets;
    if (!g_punch.stun[0].answered && !g_punch.stun[1].answered) Log("reach: no public address found for the reply code: no STUN server answered");
    CodeMade("our reply code");
    g_punch.nextRefreshMs = NowMs() + kRefreshMs;
}

std::vector<ENetHost*> g_toClose;
void CloseJoinHost(char const* why) {
    if (g_punch.joinHost && !g_punch.handed) g_toClose.push_back(g_punch.joinHost), Log("reach: our join socket closed (%s)", why);
    g_punch.joinHost = nullptr;
}
void DrainClosed() {
    std::vector<ENetHost*> closing;
    {
        std::lock_guard lock(g_mutex);
        closing.swap(g_toClose);
    }
    for (ENetHost* h : closing) link::CloseJoinHost(h);
}

void HostRetarget();

void GiveUp(char const* why) {
    g_punch.view.link = CodeView::Link::Failed;
    Log("reach: punch: GAVE UP (%s): no direct path between the two games; the card points to a VPN", why);
    if (g_punch.role == Role::Join)
        CloseJoinHost("given up"), g_punch.role = Role::None, g_punch.view.own = CodeView::Own::Off, g_punch.view.code.clear();
    else g_punch.reply.clear(), g_punch.pastedMs = 0, HostRetarget();
}

void Choose(char const* why) {
    Best const& b = g_punch.best;
    g_punch.found = true, g_punch.path = b.addr;
    Target const* t = PeerAt(b.addr);
    Log("reach: punch: the host answered from %s: player 2 connects there (%s, %s)", AddrText(b.addr).c_str(),
        joincode::KindName(t ? t->kind : Candidate::Kind::Public), why);
}

void NoteAnswer(Addr source, uint8_t key, uint32_t round) {
    Target const* t = PeerAt(source);
    Candidate::Kind const kind = t ? t->kind : Candidate::Kind::Public;
    int const rank = joincode::Rank(kind);
    Best& b = g_punch.best;
    if (!b.set || rank < b.rank) {
        if (b.set) Log("reach: punch: a better path answered: %s (%s) over %s", AddrText(source).c_str(), joincode::KindName(kind), AddrText(b.addr).c_str());
        b = {true, source, rank, 1, NowMs(), key, round};
    } else if (source == b.addr && round != b.round) {
        ++b.answers, b.round = round;
    }
    int bestPossible = 2;
    for (Target const& p : g_punch.peer) bestPossible = std::min(bestPossible, joincode::Rank(p.kind));
    if (b.rank <= bestPossible) return Choose("the best kind among the host's candidates");
    if (b.answers >= 2) return Choose("no better kind answered within a round more");
}

bool TakePunch(Role from, Addr source, uint8_t const* d, size_t n) {
    if (n != kPunchSize || memcmp(d, kPunchMagic, 7) != 0) return false;
    if (g_punch.role != from || from == Role::None) return true;
    int const key = PunchKey(d);
    if (key < 0) {
        static unsigned logged = 0;
        if (logged++ < 5) Log("reach: punch: a datagram from %s under no key of ours: dropped", AddrText(source).c_str());
        return true;
    }
    bool const ping = d[7] == kPing;
    uint32_t round = 0;
    if (!ping) {
        auto const it = std::find_if(g_punch.sent.begin(), g_punch.sent.end(),
                                     [&](Punch::Sent const& x) { return x.to == source && memcmp(x.nonce, d + 8, 8) == 0; });
        if (it == g_punch.sent.end()) {
            static unsigned logged = 0;
            if (logged++ < 5) Log("reach: punch: a pong from %s answering no recent ping of ours: dropped", AddrText(source).c_str());
            return true;
        }
        round = it->round;
    }
    if (from == Role::Host && g_restricted && !PeerAt(source)) {
        static unsigned logged = 0;
        if (logged++ < 3) Log("reach: punch (test restricted): a %s from %s dropped: none of ours went there yet", ping ? "ping" : "pong", AddrText(source).c_str());
        return true;
    }
    if (std::none_of(g_punch.verified.begin(), g_punch.verified.end(), [&](Verified const& v) { return v.addr == source && v.key == key; })) {
        g_punch.verified.push_back({source, static_cast<uint8_t>(key)});
        Log("reach: punch: a %s under %s key from %s", ping ? "ping" : "pong", KeyName(g_punch.keys[key].kind), AddrText(source).c_str());
    }
    if (!g_punch.heardMs) {
        g_punch.heardMs = NowMs();
        if (from == Role::Join && ping) {
            g_punch.view.link = CodeView::Link::Trying;
            Log("reach: punch: the host punches toward us (it took our reply code): trying the other way");
        }
        if (from == Role::Host && g_punch.view.link == CodeView::Link::Trying) g_punch.view.link = CodeView::Link::Connecting;
    }
    if (ping) {
        Punch::Owed o{source, static_cast<uint8_t>(key)};
        memcpy(o.nonce, d + 8, 8);
        g_punch.pongs.push_back(o);
    }
    if (from == Role::Join && ping && !PeerAt(source)) {
        g_punch.peer.push_back({source, Candidate::Kind::Public, static_cast<uint8_t>(key)});
        Log("reach: punch: the host's ping came from %s, not in its code: punching there too", AddrText(source).c_str());
    }
    if (from == Role::Join && !ping && !g_punch.found) NoteAnswer(source, static_cast<uint8_t>(key), round);
    g_wake.notify_all();
    return true;
}

bool TakeStun(uint8_t const* d, size_t n, Pending* const* slots, size_t count) {
    for (size_t k = 0; k < count; ++k) {
        Pending& p = *slots[k];
        static uint8_t const kNone[12] = {};
        if (p.answered || !memcmp(p.id, kNone, 12) || memcmp(d + 8, p.id, 12) != 0) continue;
        size_t const length = Be16(d + 2);
        for (size_t at = 20; at + 4 <= 20 + length && 20 + length <= n;) {
            uint16_t const type = Be16(d + at), size = Be16(d + at + 2);
            uint8_t const* v = d + at + 4;
            if (at + 4 + size > 20 + length) break;
            if ((type == kAttrXorMappedAddress || type == kAttrMappedAddress) && size >= 8 && v[1] == 1) {
                bool const xored = type == kAttrXorMappedAddress;
                p.port = Be16(v + 2) ^ (xored ? kMagicCookie >> 16 : 0), p.address = Be32(v + 4) ^ (xored ? kMagicCookie : 0);
                p.answered = true;
                if (xored) break;
            }
            at += 4 + ((size + 3u) & ~3u);
        }
        return true;
    }
    return false;
}

void RefreshAnswered() {
    Pending& r = g_punch.refresh;
    if (!r.answered) return;
    bool moved = true;
    for (Candidate const& c : g_punch.own.candidates)
        if (c.kind == Candidate::Kind::Public && c.address == r.address && c.port == r.port) moved = false;
    if (moved) Log("reach: keep-alive: STUN now sees us at %s:%u, not as in our code: a code made now would differ", Dotted(r.address).c_str(), r.port);
    r = {};
}

void ReadJoinSocket() {
    ENetSocket const s = PunchSocket();
    if (g_punch.role != Role::Join || s == ENET_SOCKET_NULL) return;
    for (int i = 0; i < 64; ++i) {
        uint8_t d[1500];
        ENetBuffer b{};
        b.data = d, b.dataLength = sizeof d;
        ENetAddress from{};
        int const n = enet_socket_receive(s, &from, &b, 1);
        if (n <= 0) return;
        Addr const source{from.host, from.port};
        if (TakePunch(Role::Join, source, d, static_cast<size_t>(n))) continue;
        if (n >= 20 && (d[0] & 0xC0) == 0 && Be32(d + 4) == kMagicCookie && Be16(d) == kBindingSuccess) {
            Pending* slots[] = {&g_punch.stun[0], &g_punch.stun[1], &g_punch.refresh};
            TakeStun(d, static_cast<size_t>(n), slots, 3);
            RefreshAnswered();
        }
    }
}

void PunchWork() {
    ResolveStun();
    std::unique_lock lock(g_mutex);
    while (!g_quit) {
        ENetSocket const s = PunchSocket();
        if (g_punch.role == Role::Join && s != ENET_SOCKET_NULL) {
            lock.unlock();
            enet_uint32 condition = ENET_SOCKET_WAIT_RECEIVE;
            enet_socket_wait(s, &condition, 50);
            lock.lock();
            ReadJoinSocket();
        } else {
            g_wake.wait_for(lock, std::chrono::milliseconds(g_punch.role == Role::None ? 500 : 50));
        }
        if (g_quit) break;
        ENetSocket const out = PunchSocket();
        if (out == ENET_SOCKET_NULL) continue;
        double const now = NowMs();
        while (!g_punch.pongs.empty()) SendPunch(out, g_punch.pongs.front().to, kPong, g_punch.pongs.front().key, g_punch.pongs.front().nonce), g_punch.pongs.pop_front();
        if (g_punch.role == Role::Join && !g_punch.found && g_punch.best.set && now - g_punch.best.firstMs >= kBestWaitRounds * kPunchEveryMs)
            Choose("the better kinds' answers didn't come");
        bool const done = (g_punch.role == Role::Host && g_punch.full) || (g_punch.role == Role::Join && (g_punch.found || g_punch.view.link == CodeView::Link::Failed));
        if (!done && !g_punch.peer.empty() && now >= g_punch.nextPunchMs) {
            ++g_punch.round;
            for (Target const& t : g_punch.peer) SendPunch(out, t.addr, kPing, t.key);
            g_punch.nextPunchMs = now + kPunchEveryMs;
        }
        if (g_punch.role == Role::Join && g_punch.view.own == CodeView::Own::Making) {
            double const t = now - g_punch.stunStartMs;
            if (g_punch.stunSent < std::size(kResendMs) && t >= kResendMs[g_punch.stunSent]) {
                for (size_t i = 0; i < kServerCount; ++i) {
                    if (g_punch.stun[i].answered) continue;
                    uint8_t keep[12];
                    memcpy(keep, g_punch.stun[i].id, 12);
                    if (g_punch.stunSent == 0) StunRequest(out, i, &g_punch.stun[i]);
                    else {
                        uint8_t m[20] = {kBindingRequest >> 8, kBindingRequest & 255, 0, 0, kMagicCookie >> 24, kMagicCookie >> 16 & 255,
                                         kMagicCookie >> 8 & 255, kMagicCookie & 255};
                        memcpy(m + 8, keep, 12);
                        if (g_stunResolved[i]) SendTo(out, {g_stunAddress[i].host, g_stunAddress[i].port}, m, sizeof m);
                    }
                }
                ++g_punch.stunSent;
            }
            bool const all = (!g_stunResolved[0] || g_punch.stun[0].answered) && (!g_stunResolved[1] || g_punch.stun[1].answered);
            if (all || t >= kAnswerDeadlineMs) {
                ENetHost* const was = g_punch.joinHost;
                lock.unlock();
                Lan const lan = ReadLan();
                lock.lock();
                if (g_punch.role == Role::Join && g_punch.joinHost == was && g_punch.view.own == CodeView::Own::Making) ReplyCodeReady(lan);
                continue;
            }
        }
        if (!done && g_punch.view.own == CodeView::Own::Ready && g_punch.nextRefreshMs && now >= g_punch.nextRefreshMs) {
            static uint8_t const kNone[12] = {};
            if (memcmp(g_punch.refresh.id, kNone, 12) != 0) Log("reach: keep-alive: STUN didn't answer the last refresh");
            StunRequest(out, 0, &g_punch.refresh) || StunRequest(out, 1, &g_punch.refresh);
            g_punch.nextRefreshMs = now + kRefreshMs;
        }
        if (!done && g_punch.pastedMs) {
            if (g_punch.role == Role::Join && g_punch.heardMs && now - g_punch.heardMs >= kGiveUpMs) GiveUp("the host's punches came, ours got no answer");
            else if (g_punch.role == Role::Join && !g_punch.heardMs && now - g_punch.pastedMs >= kWaitForHostMs) GiveUp("nothing from the host");
            else if (g_punch.role == Role::Host && now - g_punch.pastedMs >= kGiveUpMs) GiveUp("player 2 didn't connect after its reply code");
        }
    }
}

void StartPuncher() {
    if (!g_puncher) g_puncher = new std::thread(PunchWork);
}

bool SameSubnet(uint32_t a) {
    for (auto const& [ours, prefix] : g_subnets) {
        if (prefix <= 0) continue;
        uint32_t const mask = prefix >= 32 ? 0xFFFFFFFFu : ~(0xFFFFFFFFu >> prefix);
        if ((a & mask) == (ours & mask)) return true;
    }
    return false;
}

Refusal Check(std::string const& text, joincode::Kind want, joincode::Code* code) {
    joincode::Error const e = joincode::Decode(text, code);
    if (e == joincode::Error::Empty) return {Refused::NothingToPaste};
    if (e != joincode::Error::None) return {Refused::IncompleteCode};
    if (code->kind != want)
        return {want == joincode::Kind::Reply ? Refused::HostsCode : Refused::ReplyCode};
    std::string const ours = g_game.release().substr(0, joincode::kMaxRelease);
    if (code->protocol != g_game.protocol() || code->release != ours)
        return {Refused::OtherRelease, code->release, ours};
    return {};
}

std::vector<Target> PeerAddresses(std::vector<Candidate> const& candidates, uint8_t key, bool log = true) {
    std::vector<Target> out;
    for (Candidate const& c : candidates) {
        Addr const a{htonl(c.address), c.port};
        if (std::none_of(out.begin(), out.end(), [&](Target const& t) { return t.addr == a; })) out.push_back({a, c.kind, key});
        if (log) Log("reach: their candidate %s", joincode::Describe(c).c_str());
    }
    return out;
}

void ApplyHostKeys() {
    if (!g_host) return;
    std::vector<seal::Psk> keys(1);
    for (Key const& k : g_punch.keys) {
        seal::Psk p;
        p.tag = k.tag;
        memcpy(p.key, k.psk.data(), sizeof p.key);
        keys.push_back(p);
    }
    seal::SetKeys(g_host, keys);
    for (seal::Psk& p : keys) sodium_memzero(p.key, sizeof p.key);
}

void HostRetarget() {
    g_punch.peer.clear();
    g_punch.view.waiting.clear();
    if (g_punch.full) return;
    g_punch.peer = g_punch.reply;
    for (Friend const& f : g_punch.friends) {
        if (f.entry.player && std::find(g_punch.in.begin(), g_punch.in.end(), f.entry.player) != g_punch.in.end()) continue;
        for (Target const& t : f.targets)
            if (!PeerAt(t.addr)) g_punch.peer.push_back(t);
        g_punch.view.waiting.push_back(partner::Shown(f.entry));
    }
}

void HostRemember(std::vector<partner::Entry> const& entries) {
    std::vector<std::pair<std::array<uint8_t, 32>, int>> had;
    for (Friend const& f : g_punch.friends) had.push_back({f.entry.key, g_punch.keys[f.key].tag});
    std::vector<std::pair<partner::Entry const*, int>> chosen;
    for (partner::Entry const& e : entries) {
        if (e.role != partner::Entry::Role::Host || chosen.size() >= kMaxFriends) continue;
        int tag = 0;
        for (auto const& [key, t] : had)
            if (key == e.key) tag = t;
        chosen.push_back({&e, tag});
    }
    for (auto& [e, tag] : chosen)
        if (!tag) tag = g_punch.nextFriendTag++;
    g_punch.keys.resize(1);
    g_punch.friends.clear();
    for (auto const& [e, tag] : chosen) {
        uint8_t const index = static_cast<uint8_t>(g_punch.keys.size());
        g_punch.keys.push_back(MakeKey(Key::Kind::Friend, e->key.data(), e->key.size(), tag));
        g_punch.friends.push_back({*e, index, PeerAddresses(e->candidates, index, false)});
    }
    HostRetarget();
    ApplyHostKeys();
}

Friend const* FriendOfTag(int tag) {
    for (Friend const& f : g_punch.friends)
        if (g_punch.keys[f.key].tag == tag) return &f;
    return nullptr;
}

struct Handed {
    bool active = false;
    Key::Kind key = Key::Kind::Session;
    std::array<uint8_t, 16> token{};
    uint16_t ourPort = 0;
    Addr path;
    std::vector<Target> targets;
};
Handed g_handed;

std::string InEnglish(Refusal const& r) {
    switch (r.why) {
        case Refused::None: return "not refused";
        case Refused::NothingToPaste: return "Nothing to paste";
        case Refused::IncompleteCode: return "That isn't a complete co-op code";
        case Refused::HostsCode: return "That's a host's code, not a reply";
        case Refused::ReplyCode: return "That's a reply code, not a host's";
        case Refused::OtherRelease: return "That code comes from ME-Coop " + r.theirs + ", you run " + r.ours;
        case Refused::EarlierCode: return "That reply code answers an earlier code of yours";
        case Refused::LobbyFull: return "the lobby is full";
        case Refused::NoSocket: return "no socket for the join";
        case Refused::NoHostToRejoin: return "no remembered host to join";
    }
    return "?";
}

}

void SetGame(Game const& game) { g_game = game; }

std::string Words(Refusal const& r) {
    switch (r.why) {
        case Refused::None: return {};
        case Refused::NothingToPaste: return text::U(text::Id::NothingToPaste);
        case Refused::IncompleteCode: return text::U(text::Id::IncompleteCode);
        case Refused::HostsCode: return text::U(text::Id::ThatsHostCode);
        case Refused::ReplyCode: return text::U(text::Id::ThatsReplyCode);
        case Refused::OtherRelease: return text::U(text::Id::CodeFromOtherRelease, {r.theirs, r.ours});
        case Refused::EarlierCode: return text::U(text::Id::ReplyToEarlierCode);
        case Refused::LobbyFull: return text::U(text::Id::LobbyFullNoJoin);
        case Refused::NoSocket: return text::U(text::Id::CodeNoSocket);
        case Refused::NoHostToRejoin: return text::U(text::Id::NoHostToRejoin);
    }
    return {};
}

std::string View::Key() const {
    return std::to_string(static_cast<int>(pub)) + ":" + address + ":" + std::to_string(port) + ":" + std::to_string(static_cast<int>(fwd)) + how;
}

void HostStarted(ENetHost* host, uint16_t port) {
    std::vector<partner::Entry> const entries = partner::Load();
    std::lock_guard lock(g_mutex);
    ++g_generation;
    g_host = host, g_socket = host->socket;
    g_view = {};
    g_view.pub = View::Public::Finding;
    g_jobs.push_back({JobKind::Discover, g_generation, port, {}});
    if (!g_worker) g_quit = false, g_worker = new std::thread(Work);
    CloseJoinHost("we host");
    g_punch = {};
    g_punch.role = Role::Host, g_punch.generation = g_generation, g_punch.ourPort = port;
    g_punch.own.kind = joincode::Kind::Host, g_punch.own.protocol = g_game.protocol(), g_punch.own.release = g_game.release();
    if (BCryptGenRandom(nullptr, g_punch.token.data(), 16, BCRYPT_USE_SYSTEM_PREFERRED_RNG) != 0) {
        Log("reach: no random session token (BCryptGenRandom failed): no code");
        g_punch.role = Role::None;
    } else {
        g_punch.own.token = g_punch.token;
        g_punch.keys = {MakeKey(Key::Kind::Session, g_punch.token.data(), g_punch.token.size(), 1)};
        ApplyHostKeys();
        HostRemember(entries);
        for (Friend const& f : g_punch.friends)
            Log("reach: hosting for our remembered partner too (%zu candidates): no codes needed while their address holds", f.targets.size());
        g_punch.view.own = CodeView::Own::Making;
        StartPuncher();
    }
    g_wake.notify_all();
    Log("reach: looking up our public address (STUN through the host's UDP port %u)", port);
}

void HostStopping(ENetHost* host) {
    std::lock_guard lock(g_mutex);
    if (!host || host != g_host) return;
    ++g_generation;
    g_host = nullptr, g_socket = ENET_SOCKET_NULL;
    g_view = {};
    if (g_punch.role == Role::Host) g_punch = {};
    if (g_mapping.method != Method::None) g_jobs.push_back({JobKind::Unmap, g_generation, g_mapping.internal, g_mapping}), g_mapping = {};
    g_wake.notify_all();
}

bool OnDatagram(ENetHost* host) {
    size_t const n = host->receivedDataLength;
    uint8_t const* d = host->receivedData;
    if (n == kPunchSize && d[0] == kPunchMagic[0] && memcmp(d, kPunchMagic, 7) == 0) {
        std::lock_guard lock(g_mutex);
        TakePunch(host == g_host && g_punch.role == Role::Host ? Role::Host : Role::None, {host->receivedAddress.host, host->receivedAddress.port}, d, n);
        return true;
    }
    if (n < 20 || (d[0] & 0xC0) != 0 || Be32(d + 4) != kMagicCookie) return false;
    if (Be16(d) != kBindingSuccess) return false;
    size_t const length = Be16(d + 2);
    if (20 + length > n) return false;
    std::lock_guard lock(g_mutex);
    if (host != g_host) return false;
    if (g_punch.role == Role::Host) {
        Pending* slots[] = {&g_punch.refresh};
        if (TakeStun(d, n, slots, 1)) return RefreshAnswered(), true;
    }
    for (Pending& p : g_pending) {
        if (p.answered || memcmp(d + 8, p.id, 12) != 0) continue;
        bool got = false;
        for (size_t at = 20; at + 4 <= 20 + length;) {
            uint16_t const type = Be16(d + at), size = Be16(d + at + 2);
            uint8_t const* v = d + at + 4;
            if (at + 4 + size > 20 + length) break;
            if ((type == kAttrXorMappedAddress || (type == kAttrMappedAddress && !got)) && size >= 8 && v[1] == 1) {
                bool const xored = type == kAttrXorMappedAddress;
                p.port = Be16(v + 2) ^ (xored ? kMagicCookie >> 16 : 0);
                p.address = Be32(v + 4) ^ (xored ? kMagicCookie : 0);
                got = true;
                if (xored) break;
            }
            at += 4 + ((size + 3u) & ~3u);
        }
        p.answered = got;
        g_wake.notify_all();
        return true;
    }
    return false;
}

View Current() {
    std::lock_guard lock(g_mutex);
    return g_view;
}

void Uninstall() {
    {
        std::lock_guard lock(g_mutex);
        g_quit = true;
        ++g_generation;
        g_host = nullptr, g_socket = ENET_SOCKET_NULL;
        std::erase_if(g_jobs, [](Job const& j) { return j.kind == JobKind::Discover; });
        g_wake.notify_all();
    }
    if (g_worker) g_worker->join(), delete g_worker, g_worker = nullptr;
    if (g_puncher) g_puncher->join(), delete g_puncher, g_puncher = nullptr;
    {
        std::lock_guard lock(g_mutex);
        CloseJoinHost("the module unloads");
        g_punch = {};
    }
    DrainClosed();
}

std::string CodeView::Key() const {
    return std::to_string(static_cast<int>(own)) + ":" + code + ":" + std::to_string(static_cast<int>(link)) + (pasted ? "p" : "") +
           (remembered ? "r" : "") + friendName + [this] {
               std::string w;
               for (std::string const& n : waiting) w += "|" + n;
               return w;
           }();
}

CodeView Codes() {
    std::lock_guard lock(g_mutex);
    CodeView view = g_punch.view;
    if ((g_testMaking || g_testNoCode) && view.own != CodeView::Own::Off) view.own = g_testNoCode ? CodeView::Own::Off : CodeView::Own::Making;
    return view;
}

Refusal PasteHostCode(std::string const& text) {
    joincode::Code code;
    Refusal const refused = Check(text, joincode::Kind::Host, &code);
    if (refused) return Log("reach: a pasted host's code refused: %s", InEnglish(refused).c_str()), refused;
    ENetHost* host = OpenJoinSocket();
    if (!host) return Log("reach: a pasted host's code: no socket for the join"), Refusal{Refused::NoSocket};
    std::lock_guard lock(g_mutex);
    CloseJoinHost("a new host's code");
    g_punch = {};
    g_punch.role = Role::Join;
    g_punch.token = code.token;
    g_punch.keys = {MakeKey(Key::Kind::Session, code.token.data(), code.token.size(), 1)};
    g_punch.joinHost = host, g_punch.ourPort = host->address.port;
    g_punch.own.kind = joincode::Kind::Reply, g_punch.own.protocol = g_game.protocol(), g_punch.own.release = g_game.release();
    g_punch.own.token = code.token;
    g_punch.view.own = CodeView::Own::Making, g_punch.view.pasted = true, g_punch.view.link = CodeView::Link::Connecting;
    g_punch.peer = PeerAddresses(code.candidates, 0);
    g_punch.pastedMs = g_punch.stunStartMs = NowMs();
    Log("reach: the host's code taken (%zu candidates): punching from our UDP port %u, our reply code once STUN answers", g_punch.peer.size(),
        g_punch.ourPort);
    StartPuncher();
    g_wake.notify_all();
    return {};
}

Refusal PasteReply(std::string const& text) {
    joincode::Code code;
    Refusal refused = Check(text, joincode::Kind::Reply, &code);
    std::lock_guard lock(g_mutex);
    if (!refused && (g_punch.role != Role::Host || code.token != g_punch.token))
        refused = {Refused::EarlierCode};
    if (refused) return Log("reach: a pasted reply code refused: %s", InEnglish(refused).c_str()), refused;
    if (g_punch.full) return Log("reach: a pasted reply code refused: the lobby is full"), Refusal{Refused::LobbyFull};
    g_punch.reply = PeerAddresses(code.candidates, 0);
    HostRetarget();
    g_punch.pastedMs = NowMs(), g_punch.nextPunchMs = 0, g_punch.heardMs = 0;
    g_punch.view.pasted = true;
    g_punch.view.link = CodeView::Link::Trying;
    Log("reach: player 2's reply code taken (%zu candidates): punching toward it", g_punch.reply.size());
    g_wake.notify_all();
    return {};
}

bool TakeJoinPath(ENetHost** host, std::string* address, uint16_t* port) {
    DrainClosed();
    std::lock_guard lock(g_mutex);
    if (g_punch.role != Role::Join || !g_punch.found || g_punch.handed || !g_punch.joinHost) return false;
    g_punch.handed = true;
    *host = g_punch.joinHost, *address = Dotted(ntohl(g_punch.path.host)), *port = g_punch.path.port;
    Key const& via = g_punch.keys[g_punch.best.key];
    g_handed = {true, via.kind, g_punch.token, g_punch.ourPort, g_punch.path, g_punch.peer};
    seal::Psk psk;
    psk.tag = static_cast<int>(via.kind);
    memcpy(psk.key, via.psk.data(), sizeof psk.key);
    if (g_testWrongKey) randombytes_buf(psk.key, sizeof psk.key), Log("reach: test wrongkey: this join seals under a random key");
    seal::SetKeys(*host, {psk});
    sodium_memzero(psk.key, sizeof psk.key);
    g_punch.joinHost = nullptr, g_punch.role = Role::None, g_punch.view = {};
    Log("reach: the punched path handed to the join: %s:%u", address->c_str(), *port);
    return true;
}

void JoinCancel() {
    std::lock_guard lock(g_mutex);
    g_handed = {};
    if (g_punch.role == Role::Host) return;
    CloseJoinHost("left Join Co-Op");
    g_punch = {};
}

bool Admits(uint32_t addressNetworkOrder, uint16_t port) {
    uint32_t const a = ntohl(addressNetworkOrder);
    if ((a >> 24) == 127 || BehindAnotherNat(a) || (a >> 16) == (169u << 8 | 254)) return true;
    std::lock_guard lock(g_mutex);
    if (SameSubnet(a)) return true;
    ENetAddress from{};
    from.host = addressNetworkOrder, from.port = port;
    return g_punch.role == Role::Host && g_host && seal::KeyTagOf(g_host, from) > 0;
}

void InviteOver() {
    g_punch.reply.clear(), g_punch.pastedMs = g_punch.heardMs = 0;
    g_punch.view.pasted = false, g_punch.view.link = CodeView::Link::Idle;
}

void HostPlayerGone(uint64_t player, int freeSlots) {
    std::lock_guard lock(g_mutex);
    if (g_punch.role != Role::Host) return;
    std::erase(g_punch.in, player);
    bool const wasFull = g_punch.full;
    g_punch.full = freeSlots <= 0;
    HostRetarget();
    for (Friend const& f : g_punch.friends)
        if (player && f.entry.player == player && !g_punch.full)
            Log("reach: punch: a player left: punching its last addresses again (%zu) for its rejoin", f.targets.size());
    if (wasFull && !g_punch.full) InviteOver(), g_punch.nextRefreshMs = g_punch.view.own == CodeView::Own::Ready ? NowMs() + kRefreshMs : 0;
    g_wake.notify_all();
}

Refusal JoinRemembered() {
    std::vector<partner::Entry> const entries = partner::Load();
    auto const it = std::find_if(entries.begin(), entries.end(), [](partner::Entry const& x) { return x.role == partner::Entry::Role::Join && x.hasToken; });
    if (it == entries.end()) return Log("reach: no remembered host to join"), Refusal{Refused::NoHostToRejoin};
    partner::Entry const& e = *it;
    {
        std::lock_guard lock(g_mutex);
        CloseJoinHost("we join the remembered host");
        g_punch = {};
    }
    DrainClosed();
    ENetHost* host = e.ourPort ? OpenJoinSocket(e.ourPort) : nullptr;
    if (!host && e.ourPort) Log("reach: our last UDP port %u isn't free: a new one (the host's punches back can't reach it)", e.ourPort);
    if (!host) host = OpenJoinSocket();
    if (!host) return Log("reach: the remembered host: no socket for the join"), Refusal{Refused::NoSocket};
    std::lock_guard lock(g_mutex);
    CloseJoinHost("we join the remembered host");
    g_punch = {};
    g_punch.role = Role::Join;
    g_punch.remembered = true;
    g_punch.token = e.token;
    g_punch.keys = {MakeKey(Key::Kind::Session, e.token.data(), e.token.size(), 1),
                    MakeKey(Key::Kind::Friend, e.key.data(), e.key.size(), kFirstFriendTag)};
    g_punch.joinHost = host, g_punch.ourPort = host->address.port;
    g_punch.own.kind = joincode::Kind::Reply, g_punch.own.protocol = g_game.protocol(), g_punch.own.release = g_game.release();
    g_punch.own.token = e.token;
    g_punch.view.own = CodeView::Own::Making, g_punch.view.remembered = true, g_punch.view.link = CodeView::Link::Connecting;
    g_punch.view.friendName = partner::Shown(e);
    g_punch.peer = PeerAddresses(e.candidates, 0, false);
    for (Target t : PeerAddresses(e.candidates, 1, false)) g_punch.peer.push_back(t);
    g_punch.pastedMs = g_punch.stunStartMs = NowMs();
    Log("reach: joining our remembered host (%zu candidates, both keys): punching from our UDP port %u", e.candidates.size(), g_punch.ourPort);
    StartPuncher();
    g_wake.notify_all();
    return {};
}

Remembered RememberedPartner() {
    Remembered r;
    for (partner::Entry const& e : partner::Load()) {
        r.any = true, r.host = e.role == partner::Entry::Role::Host, r.thisRun = r.thisRun || e.process == GetCurrentProcessId();
        r.name += (r.name.empty() ? "" : " and ") + partner::Shown(e);
    }
    return r;
}

void ForgetPartner() {
    partner::Forget();
    std::lock_guard lock(g_mutex);
    if (g_punch.role == Role::Host) g_punch.keys.resize(1), g_punch.friends.clear(), HostRetarget(), ApplyHostKeys();
}

namespace {

bool Remember(partner::Entry& e, ENetHost* enetHost, Addr from, std::array<uint8_t, 32> const* kept, std::vector<Target> const& targets,
              std::vector<Candidate> const& oldCandidates, int keep) {
    if (kept) e.key = *kept;
    else {
        uint8_t made[32];
        ENetAddress a{};
        a.host = from.host, a.port = from.port;
        if (!seal::PairSecret(enetHost, a, made)) return Log("reach: the partner joined through the codes, but its link has no keys yet: not remembered"), false;
        std::memcpy(e.key.data(), made, sizeof made);
        sodium_memzero(made, sizeof made);
    }
    e.process = GetCurrentProcessId();
    auto add = [&](Candidate const& c) {
        if (std::none_of(e.candidates.begin(), e.candidates.end(), [&](Candidate const& o) { return o == c; }) && e.candidates.size() < joincode::kMaxCandidates)
            e.candidates.push_back(c);
    };
    Candidate::Kind kind = Candidate::Kind::Public;
    for (Target const& t : targets)
        if (t.addr == from) kind = t.kind;
    for (Candidate const& c : oldCandidates)
        if (c.address == ntohl(from.host) && c.port == from.port) kind = c.kind;
    add({kind, ntohl(from.host), from.port});
    for (Target const& t : targets) add({t.kind, ntohl(t.addr.host), t.addr.port});
    if (targets.empty())
        for (Candidate const& c : oldCandidates) add(c);
    if (!partner::Remember(e, keep)) return false;
    Log("reach: our partner remembered (%s, %zu candidates; %s)", e.role == partner::Entry::Role::Host ? "we host them" : "we join them", e.candidates.size(),
        kept ? "the friend key kept" : "a new friend key from this join");
    return true;
}

}

void HostPlayerIn(ENetHost* enetHost, uint32_t addressNetworkOrder, uint16_t port, uint64_t player, std::wstring const& name, int freeSlots, int admitted) {
    Addr const from{addressNetworkOrder, port};
    partner::Entry e;
    e.role = partner::Entry::Role::Host, e.player = player, e.name = name;
    std::array<uint8_t, 32> kept{};
    bool keptKey = false;
    std::vector<Target> targets;
    std::vector<Candidate> oldCandidates;
    {
        std::lock_guard lock(g_mutex);
        if (g_punch.role != Role::Host) return;
        if (player && std::find(g_punch.in.begin(), g_punch.in.end(), player) == g_punch.in.end()) g_punch.in.push_back(player);
        bool const wasFull = g_punch.full;
        g_punch.full = freeSlots <= 0;
        ENetAddress a{};
        a.host = addressNetworkOrder, a.port = port;
        int const tag = seal::KeyTagOf(enetHost, a);
        Friend const* const known = tag >= kFirstFriendTag ? FriendOfTag(tag) : nullptr;
        bool const isFriend = std::any_of(g_punch.friends.begin(), g_punch.friends.end(), [&](Friend const& f) { return player && f.entry.player == player; });
        bool const fromReply = std::any_of(g_punch.reply.begin(), g_punch.reply.end(), [&](Target const& t) { return t.addr == from; });
        if (tag > 0 && (fromReply || (tag == 1 && !isFriend))) targets = g_punch.reply, InviteOver();
        if (g_punch.full) {
            InviteOver();
            if (!wasFull) Log("reach: punch: the lobby is full: punching and keep-alives end");
        }
        HostRetarget();
        g_wake.notify_all();
        if (tag <= 0) return;
        if (known) kept = known->entry.key, keptKey = true;
        for (Friend const& f : g_punch.friends)
            if (&f == known || (!known && player && f.entry.player == player)) oldCandidates = f.entry.candidates;
    }
    if (!Remember(e, enetHost, from, keptKey ? &kept : nullptr, targets, oldCandidates, admitted)) return;
    std::vector<partner::Entry> const entries = partner::Load();
    std::lock_guard lock(g_mutex);
    if (g_punch.role == Role::Host) HostRemember(entries);
}

void JoinedHost(ENetHost* enetHost, uint32_t addressNetworkOrder, uint16_t port) {
    Addr const from{addressNetworkOrder, port};
    std::vector<partner::Entry> const old = partner::Load();
    partner::Entry e;
    e.role = partner::Entry::Role::Join, e.name = names::PartnerName();
    Key::Kind via;
    std::vector<Target> targets;
    {
        std::lock_guard lock(g_mutex);
        if (!g_handed.active || !(g_handed.path == from)) return;
        via = g_handed.key;
        e.token = g_handed.token, e.hasToken = true, e.ourPort = g_handed.ourPort;
        targets = g_handed.targets;
        g_handed = {};
    }
    auto const was = std::find_if(old.begin(), old.end(), [](partner::Entry const& x) { return x.role == partner::Entry::Role::Join; });
    bool const hadOld = was != old.end();
    Remember(e, enetHost, from, via == Key::Kind::Friend && hadOld ? &was->key : nullptr, targets, hadOld ? was->candidates : std::vector<Candidate>{}, 1);
}

void TestKnob(std::string const& name, bool on) {
    std::lock_guard lock(g_mutex);
    if (name == "publicloop") g_testPublicLoop = on;
    else if (name == "wrongkey") g_testWrongKey = on;
    else if (name == "making") g_testMaking = on;
    else if (name == "nocode") g_testNoCode = on;
    else return Log("reach: no test knob %s", name.c_str());
    Log("reach: test %s %s", name.c_str(), on ? "on" : "off");
}

void TestRestricted(bool on) {
    std::lock_guard lock(g_mutex);
    g_restricted = on;
    Log("reach: test restricted %s", on ? "on: the host drops a ping from an address its punches haven't gone to" : "off");
}

}
