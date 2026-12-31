// Copyright © 2026 Konstantin Köppe and Dominik König (Mellow Fellows) and contributors (see CONTRIBUTORS)
// SPDX-License-Identifier: LicenseRef-MellowFellows-Noncommercial-1.0
// See LICENSE.md.
#include "seal.hpp"

#include "core/base/log.hpp"
#include "core/net/datagram.hpp"
#include "core/net/live_peer.hpp"

#include <winsock2.h>
#include <windows.h>

#include <enet/enet.h>
#include <sodium.h>

#include <cstring>
#include <utility>
#include <vector>

using namespace mecoop;

namespace seal {

namespace {

constexpr uint8_t kSealed = 0xC5;
constexpr uint8_t kHello = 0xC6;
constexpr uint8_t kHelloReply = 0xC7;
constexpr uint8_t kNoKeys = 0xC8;
constexpr uint8_t kSuite = 2;
constexpr size_t kHelloTag = 16;
constexpr size_t kHeader = 8;
constexpr size_t kTag = crypto_aead_chacha20poly1305_ietf_ABYTES;
constexpr size_t kHelloSize = 2 + crypto_kx_PUBLICKEYBYTES + kHelloTag;
constexpr uint64_t kCounterEnd = uint64_t{1} << 56;
constexpr size_t kMaxLinks = 16;
static_assert(kHeader + kTag == mecoop::datagram::kSealOverhead, "datagram.hpp's overhead is the seal's");
static_assert(mecoop::datagram::kEnetMtu >= ENET_PROTOCOL_MINIMUM_MTU && mecoop::datagram::kEnetMtu <= ENET_PROTOCOL_MAXIMUM_MTU, "ENet's MTU range");
static_assert(crypto_kx_SESSIONKEYBYTES == crypto_aead_chacha20poly1305_ietf_KEYBYTES, "a crypto_kx key is the AEAD's key");

struct Keys {
    uint8_t rx[crypto_kx_SESSIONKEYBYTES] = {};
    uint8_t tx[crypto_kx_SESSIONKEYBYTES] = {};
    uint64_t next = 0;
    uint64_t top = 0;
    uint64_t seen = 0;
    bool any = false;
    bool server = false;
};

struct Link {
    ENetAddress address{};
    int tag = -1;
    int nextTag = -1;
    enet_uint32 lastMs = 0;
    bool opened = false;
    uint32_t datagramsOut = 0, datagramsIn = 0;
    bool keyed = false;
    Keys keys;
    bool started = false;
    bool asked = false;
    uint8_t ourPublic[crypto_kx_PUBLICKEYBYTES] = {};
    uint8_t ourSecret[crypto_kx_SECRETKEYBYTES] = {};
    std::vector<uint8_t> held;
    uint8_t theirHello[crypto_kx_PUBLICKEYBYTES] = {};
    uint8_t ourAnswer[crypto_kx_PUBLICKEYBYTES] = {};
    bool pending = false;
    Keys next;
    uint8_t nextHello[crypto_kx_PUBLICKEYBYTES] = {};
    uint8_t nextAnswer[crypto_kx_PUBLICKEYBYTES] = {};
};

struct Counts {
    uint64_t sealed = 0, sealedBytes = 0, sealTicks = 0;
    uint64_t opened = 0, openTicks = 0;
    uint64_t hellos = 0, dropped = 0;
    size_t largest = 0;
};

struct Host {
    ENetHost* host = nullptr;
    ENetSocket socket = ENET_SOCKET_NULL;
    std::vector<Psk> keys;
    std::vector<Link> links;
    Counts counts;
    unsigned dropLines = 0;
    unsigned keyLines = 0;
};

std::vector<Host> g_hosts;
uint8_t g_out[ENET_PROTOCOL_MAXIMUM_MTU + mecoop::datagram::kSealOverhead];
uint8_t g_in[ENET_PROTOCOL_MAXIMUM_MTU];

Host* HostOf(ENetSocket socket) {
    for (Host& h : g_hosts)
        if (h.socket == socket) return &h;
    return nullptr;
}
Host* HostOf(ENetHost* host) {
    for (Host& h : g_hosts)
        if (h.host == host) return &h;
    return nullptr;
}
Link* LinkOf(Host& h, ENetAddress const& a) {
    for (Link& l : h.links)
        if (l.address.host == a.host && l.address.port == a.port) return &l;
    return nullptr;
}
void Wipe(Link& l) {
    sodium_memzero(&l.keys, sizeof l.keys);
    sodium_memzero(&l.next, sizeof l.next);
    sodium_memzero(l.ourSecret, sizeof l.ourSecret);
}
Link* NewLink(Host& h, ENetAddress const& a) {
    if (h.links.size() >= kMaxLinks) {
        Link* oldest = nullptr;
        for (Link& l : h.links)
            if (!mecoop::link::LivePeer(h.host, l.address) && (!oldest || static_cast<int32_t>(l.lastMs - oldest->lastMs) < 0)) oldest = &l;
        if (!oldest) return nullptr;
        Wipe(*oldest);
        if (oldest != &h.links.back()) *oldest = std::move(h.links.back()), Wipe(h.links.back());
        h.links.pop_back();
    }
    Link& l = h.links.emplace_back();
    l.address = a;
    l.lastMs = enet_time_get();
    return &l;
}

struct Ip {
    char text[64] = "?";
    explicit Ip(ENetAddress const& a) { enet_address_get_host_ip(&a, text, sizeof text); }
};

uint64_t Ticks() {
    LARGE_INTEGER t;
    QueryPerformanceCounter(&t);
    return static_cast<uint64_t>(t.QuadPart);
}

void Nonce(uint64_t counter, uint8_t (&nonce)[crypto_aead_chacha20poly1305_ietf_NPUBBYTES]) {
    std::memset(nonce, 0, sizeof nonce);
    for (int i = 0; i < 8; ++i) nonce[4 + i] = static_cast<uint8_t>(counter >> (8 * i));
}

void HelloTag(Psk const& psk, uint8_t const* hello, uint8_t const* answers, uint8_t (&tag)[kHelloTag]) {
    crypto_generichash_state st;
    crypto_generichash_init(&st, psk.key, sizeof psk.key, sizeof tag);
    crypto_generichash_update(&st, hello, 2 + crypto_kx_PUBLICKEYBYTES);
    if (answers) crypto_generichash_update(&st, answers, crypto_kx_PUBLICKEYBYTES);
    crypto_generichash_final(&st, tag, sizeof tag);
}

void Mix(Keys& k, Psk const& psk) {
    uint8_t out[crypto_kx_SESSIONKEYBYTES];
    crypto_generichash(out, sizeof out, k.rx, sizeof k.rx, psk.key, sizeof psk.key), std::memcpy(k.rx, out, sizeof out);
    crypto_generichash(out, sizeof out, k.tx, sizeof k.tx, psk.key, sizeof psk.key), std::memcpy(k.tx, out, sizeof out);
    sodium_memzero(out, sizeof out);
}

int SendSealed(Host& h, Link& l, ENetBuffer const* buffers, size_t count) {
    uint64_t const start = Ticks();
    size_t length = 0;
    for (size_t i = 0; i < count; ++i) {
        if (kHeader + length + buffers[i].dataLength + kTag > sizeof g_out) return Log("seal: a datagram over ENet's maximum, not sent"), 0;
        std::memcpy(g_out + kHeader + length, buffers[i].data, buffers[i].dataLength);
        length += buffers[i].dataLength;
    }
    if (l.keys.next >= kCounterEnd) return Log("seal: a link's counter ran out, nothing more sent on it"), 0;
    uint64_t const counter = l.keys.next++;
    g_out[0] = kSealed;
    for (int i = 0; i < 7; ++i) g_out[1 + i] = static_cast<uint8_t>(counter >> (8 * i));
    uint8_t nonce[crypto_aead_chacha20poly1305_ietf_NPUBBYTES];
    Nonce(counter, nonce);
    crypto_aead_chacha20poly1305_ietf_encrypt_detached(g_out + kHeader, g_out + kHeader + length, nullptr, g_out + kHeader, length, g_out,
                                                       kHeader, nullptr, nonce, l.keys.tx);
    size_t const total = kHeader + length + kTag;
    h.counts.sealTicks += Ticks() - start;
    ++h.counts.sealed, h.counts.sealedBytes += total;
    if (total > h.counts.largest) h.counts.largest = total;
    ENetBuffer out{};
    out.data = g_out, out.dataLength = total;
    return enet_socket_send(h.socket, &l.address, &out, 1);
}

void SendHello(Host& h, ENetAddress const& to, uint8_t type, uint8_t const (&key)[crypto_kx_PUBLICKEYBYTES], Psk const& psk,
               uint8_t const* answers = nullptr) {
    uint8_t hello[kHelloSize];
    hello[0] = type, hello[1] = kSuite;
    std::memcpy(hello + 2, key, sizeof key);
    uint8_t tag[kHelloTag];
    HelloTag(psk, hello, answers, tag);
    std::memcpy(hello + 2 + crypto_kx_PUBLICKEYBYTES, tag, sizeof tag);
    ENetBuffer out{};
    out.data = hello, out.dataLength = sizeof hello;
    if (enet_socket_send(h.socket, &to, &out, 1) < 0) Log("seal: a hello to %s not sent (%d)", Ip(to).text, WSAGetLastError());
}

void Dropped(Host& h, ENetAddress const& from, char const* why, size_t length, uint8_t first) {
    ++h.counts.dropped;
    if (h.dropLines < 8) ++h.dropLines, Log("seal: a datagram from %s:%u dropped: %s (%u bytes, first byte 0x%02x)", Ip(from).text, from.port, why,
                                            static_cast<unsigned>(length), first);
}

bool OpenWith(Keys& k, uint8_t const* data, size_t length) {
    uint64_t counter = 0;
    for (int i = 0; i < 7; ++i) counter |= uint64_t{data[1 + i]} << (8 * i);
    if (k.any && counter <= k.top && (k.top - counter >= 64 || (k.seen >> (k.top - counter) & 1))) return false;
    uint8_t nonce[crypto_aead_chacha20poly1305_ietf_NPUBBYTES];
    Nonce(counter, nonce);
    size_t const plain = length - kHeader - kTag;
    if (crypto_aead_chacha20poly1305_ietf_decrypt_detached(g_in, nullptr, data + kHeader, plain, data + kHeader + plain, data, kHeader,
                                                           nonce, k.rx) != 0)
        return false;
    if (!k.any || counter > k.top) {
        uint64_t const shift = k.any ? counter - k.top : 64;
        k.seen = shift >= 64 ? 1 : (k.seen << shift | 1);
        k.top = counter, k.any = true;
    } else {
        k.seen |= uint64_t{1} << (k.top - counter);
    }
    return true;
}

void OnHello(Host& h, ENetAddress const& from, uint8_t const* hello) {
    uint8_t const* theirs = hello + 2;
    Psk const* psk = nullptr;
    for (Psk const& k : h.keys) {
        uint8_t tag[kHelloTag];
        HelloTag(k, hello, nullptr, tag);
        if (sodium_memcmp(tag, hello + 2 + crypto_kx_PUBLICKEYBYTES, kHelloTag) == 0) {
            psk = &k;
            break;
        }
    }
    if (!psk) return Dropped(h, from, "a hello under no key of ours", kHelloSize, kHello);
    Link* l = LinkOf(h, from);
    if (l && l->keyed && std::memcmp(theirs, l->theirHello, sizeof l->theirHello) == 0) return SendHello(h, from, kHelloReply, l->ourAnswer, *psk, theirs);
    if (l && l->pending && std::memcmp(theirs, l->nextHello, sizeof l->nextHello) == 0) return SendHello(h, from, kHelloReply, l->nextAnswer, *psk, theirs);
    if (l && l->started && !l->keyed && std::memcmp(l->ourPublic, theirs, sizeof l->ourPublic) <= 0) return;
    uint8_t ourPublic[crypto_kx_PUBLICKEYBYTES], ourSecret[crypto_kx_SECRETKEYBYTES];
    crypto_kx_keypair(ourPublic, ourSecret);
    Keys k;
    k.server = true;
    int const ok = crypto_kx_server_session_keys(k.rx, k.tx, ourPublic, ourSecret, theirs);
    sodium_memzero(ourSecret, sizeof ourSecret);
    if (ok != 0) return sodium_memzero(&k, sizeof k), Dropped(h, from, "a hello with an invalid key", kHelloSize, kHello);
    Mix(k, *psk);
    if (!l && !(l = NewLink(h, from))) return sodium_memzero(&k, sizeof k), Dropped(h, from, "a hello, every link in use", kHelloSize, kHello);
    ++h.counts.hellos;
    l->lastMs = enet_time_get();
    if (l->keyed) {
        l->pending = true, l->next = k, l->nextTag = psk->tag;
        std::memcpy(l->nextHello, theirs, sizeof l->nextHello), std::memcpy(l->nextAnswer, ourPublic, sizeof l->nextAnswer);
        if (h.keyLines < 16) ++h.keyLines, Log("seal: %s:%u sent a new hello on a keyed link: its keys wait for a datagram they open", Ip(from).text, from.port);
    } else {
        l->keyed = true, l->keys = k, l->tag = psk->tag, l->started = false, l->asked = false, l->held.clear();
        sodium_memzero(l->ourSecret, sizeof l->ourSecret);
        std::memcpy(l->theirHello, theirs, sizeof l->theirHello), std::memcpy(l->ourAnswer, ourPublic, sizeof l->ourAnswer);
        if (h.keyLines < 16) ++h.keyLines, Log("seal: the link from %s:%u keyed (they sent the hello) under key %d", Ip(from).text, from.port, psk->tag);
    }
    sodium_memzero(&k, sizeof k);
    SendHello(h, from, kHelloReply, ourPublic, *psk, theirs);
}

void OnHelloReply(Host& h, ENetAddress const& from, uint8_t const* answer) {
    uint8_t const* theirs = answer + 2;
    Link* l = LinkOf(h, from);
    if (!l || !l->started || l->keyed) return Dropped(h, from, "an answer to no hello of ours", kHelloSize, kHelloReply);
    Psk const* psk = h.keys.empty() ? nullptr : &h.keys.front();
    uint8_t tag[kHelloTag];
    if (psk) HelloTag(*psk, answer, l->ourPublic, tag);
    if (!psk || sodium_memcmp(tag, answer + 2 + crypto_kx_PUBLICKEYBYTES, kHelloTag) != 0)
        return Dropped(h, from, "an answer under no key of ours", kHelloSize, kHelloReply);
    int const ok = crypto_kx_client_session_keys(l->keys.rx, l->keys.tx, l->ourPublic, l->ourSecret, theirs);
    if (ok != 0) return Dropped(h, from, "an answer with an invalid key", kHelloSize, kHelloReply);
    Mix(l->keys, *psk);
    l->tag = psk->tag;
    sodium_memzero(l->ourSecret, sizeof l->ourSecret);
    l->keyed = true, l->started = false, l->lastMs = enet_time_get();
    l->keys.server = false;
    if (h.keyLines < 16) ++h.keyLines, Log("seal: the link to %s:%u keyed (we sent the hello) under key %d", Ip(from).text, from.port, l->tag);
    if (l->held.empty()) return;
    ENetBuffer held{};
    held.data = l->held.data(), held.dataLength = l->held.size();
    if (SendSealed(h, *l, &held, 1) < 0) Log("seal: the held datagram to %s not sent (%d)", Ip(from).text, WSAGetLastError());
    l->held.clear();
}

void OnNoKeys(Host& h, ENetAddress const& from) {
    Link* l = LinkOf(h, from);
    if (!l || !l->keyed || !l->asked || l->opened) return Dropped(h, from, "a no-keys answer to no link of ours waiting", 2, kNoKeys);
    sodium_memzero(&l->keys, sizeof l->keys);
    l->keys = Keys{}, l->keyed = false, l->started = true;
    crypto_kx_keypair(l->ourPublic, l->ourSecret);
    if (h.keyLines < 16) ++h.keyLines, Log("seal: %s:%u has no keys for us: a new hello", Ip(from).text, from.port);
    ++h.counts.hellos;
    if (!h.keys.empty()) SendHello(h, from, kHello, l->ourPublic, h.keys.front());
}

}

bool Attach(ENetHost* host) {
    if (sodium_init() < 0) return Log("seal: libsodium didn't start: no link without its seal"), false;
    host->mtu = static_cast<enet_uint32>(mecoop::datagram::kEnetMtu);
    if (Host* stale = HostOf(host->socket)) {
        for (Link& l : stale->links) Wipe(l);
        *stale = Host{};
    }
    Host* h = HostOf(ENET_SOCKET_NULL);
    if (!h) h = &g_hosts.emplace_back();
    h->host = host, h->socket = host->socket;
    h->keys = {Psk{}};
    h->links.reserve(kMaxLinks);
    return true;
}

void Detach(ENetHost* host) {
    Host* h = HostOf(host);
    if (!h) return;
    Counts const& c = h->counts;
    LARGE_INTEGER f;
    QueryPerformanceFrequency(&f);
    double const usPerTick = 1e6 / static_cast<double>(f.QuadPart);
    Log("seal: a host closed: %llu datagrams sealed (%.1f bytes each, the largest %u, %.2f us to seal one), %llu opened (%.2f us each), "
        "%llu hellos sent or answered, %llu dropped",
        static_cast<unsigned long long>(c.sealed), c.sealed ? double(c.sealedBytes) / double(c.sealed) : 0.0, static_cast<unsigned>(c.largest),
        c.sealed ? double(c.sealTicks) * usPerTick / double(c.sealed) : 0.0, static_cast<unsigned long long>(c.opened),
        c.opened ? double(c.openTicks) * usPerTick / double(c.opened) : 0.0, static_cast<unsigned long long>(c.hellos),
        static_cast<unsigned long long>(c.dropped));
    for (Link& l : h->links) Wipe(l);
    for (Psk& k : h->keys) sodium_memzero(k.key, sizeof k.key);
    *h = Host{};
}

void SetKeys(ENetHost* host, std::vector<Psk> const& keys) {
    Host* h = HostOf(host);
    if (!h) return;
    for (Psk& k : h->keys) sodium_memzero(k.key, sizeof k.key);
    h->keys = keys;
}

bool Datagrams(ENetHost* host, ENetAddress const& address, uint32_t* out, uint32_t* in) {
    Host* h = HostOf(host);
    Link* l = h ? LinkOf(*h, address) : nullptr;
    if (!l) return *out = *in = 0, false;
    *out = l->datagramsOut, *in = l->datagramsIn;
    return true;
}

int KeyTagOf(ENetHost* host, ENetAddress const& address) {
    Host* h = HostOf(host);
    Link* l = h ? LinkOf(*h, address) : nullptr;
    return l && l->keyed && l->opened ? l->tag : -1;
}

bool PairSecret(ENetHost* host, ENetAddress const& address, uint8_t (&out)[32]) {
    Host* h = HostOf(host);
    Link* l = h ? LinkOf(*h, address) : nullptr;
    if (!l || !l->keyed || !l->opened) return false;
    uint8_t both[2 * crypto_kx_SESSIONKEYBYTES];
    uint8_t const* c2s = l->keys.server ? l->keys.rx : l->keys.tx;
    uint8_t const* s2c = l->keys.server ? l->keys.tx : l->keys.rx;
    std::memcpy(both, c2s, crypto_kx_SESSIONKEYBYTES), std::memcpy(both + crypto_kx_SESSIONKEYBYTES, s2c, crypto_kx_SESSIONKEYBYTES);
    static constexpr uint8_t kLabel[] = "ME-Coop friend key v1 (ADR 0201)";
    crypto_generichash(out, sizeof out, both, sizeof both, kLabel, sizeof kLabel - 1);
    sodium_memzero(both, sizeof both);
    return true;
}

bool SignKeys(ENetHost* host, ENetAddress const& address, uint32_t connectId, uint8_t (&tx)[32], uint8_t (&rx)[32]) {
    Host* h = HostOf(host);
    Link* l = h ? LinkOf(*h, address) : nullptr;
    if (!l || !l->keyed || !l->opened) return false;
    static constexpr uint8_t kLabel[] = "ME-Coop sign of life v1";
    uint8_t const id[4] = {static_cast<uint8_t>(connectId), static_cast<uint8_t>(connectId >> 8), static_cast<uint8_t>(connectId >> 16),
                           static_cast<uint8_t>(connectId >> 24)};
    auto const derive = [&](uint8_t const (&from)[crypto_kx_SESSIONKEYBYTES], uint8_t (&to)[32]) {
        crypto_generichash_state st;
        crypto_generichash_init(&st, kLabel, sizeof kLabel - 1, sizeof to);
        crypto_generichash_update(&st, from, sizeof from);
        crypto_generichash_update(&st, id, sizeof id);
        crypto_generichash_final(&st, to, sizeof to);
        sodium_memzero(&st, sizeof st);
    };
    derive(l->keys.tx, tx), derive(l->keys.rx, rx);
    return true;
}

void SignTag(uint8_t const (&key)[32], uint8_t const* bytes, size_t size, uint8_t* tag) {
    crypto_generichash(tag, kSignTag, bytes, size, key, sizeof key);
}

bool SignTagFits(uint8_t const (&key)[32], uint8_t const* bytes, size_t size, uint8_t const* tag) {
    uint8_t ours[kSignTag];
    SignTag(key, bytes, size, ours);
    return sodium_memcmp(ours, tag, kSignTag) == 0;
}

int Open(ENetHost* host) {
    Host* h = HostOf(host);
    uint8_t* const data = host->receivedData;
    size_t const length = host->receivedDataLength;
    ENetAddress const from = host->receivedAddress;
    if (!h) return 1;
    if (length == kHelloSize && (data[0] == kHello || data[0] == kHelloReply)) {
        if (data[1] != kSuite) return Dropped(*h, from, "a hello of another suite (another release?)", length, data[0]), 1;
        if (data[0] == kHello) OnHello(*h, from, data);
        else OnHelloReply(*h, from, data);
        return 1;
    }
    if (length == 2 + crypto_kx_PUBLICKEYBYTES && (data[0] == kHello || data[0] == kHelloReply))
        return Dropped(*h, from, "a hello of an older suite (an older release)", length, data[0]), 1;
    if (length == 2 && data[0] == kNoKeys && data[1] == kSuite) return OnNoKeys(*h, from), 1;
    if (data[0] != kSealed || length <= kHeader + kTag) return Dropped(*h, from, "not sealed (an older release, or not ours)", length, data[0]), 1;
    Link* l = LinkOf(*h, from);
    if (!l) {
        Dropped(*h, from, "sealed, from an address with no keys: told so", length, data[0]);
        uint8_t const noKeys[2] = {kNoKeys, kSuite};
        ENetBuffer out{};
        out.data = const_cast<uint8_t*>(noKeys), out.dataLength = sizeof noKeys;
        enet_socket_send(h->socket, &from, &out, 1);
        return 1;
    }
    uint64_t const start = Ticks();
    bool opened = l->keyed && OpenWith(l->keys, data, length);
    if (!opened && l->pending && OpenWith(l->next, data, length)) {
        l->keys = l->next, l->tag = l->nextTag, l->pending = false;
        std::memcpy(l->theirHello, l->nextHello, sizeof l->theirHello), std::memcpy(l->ourAnswer, l->nextAnswer, sizeof l->ourAnswer);
        sodium_memzero(&l->next, sizeof l->next);
        Log("seal: the link from %s:%u keyed again (its new hello's keys opened a datagram)", Ip(from).text, from.port);
        opened = true;
    }
    if (!opened) return Dropped(*h, from, "not authentic, or a repeat", length, data[0]), 1;
    h->counts.openTicks += Ticks() - start;
    ++h->counts.opened, ++l->datagramsIn;
    l->opened = true, l->lastMs = enet_time_get();
    host->receivedData = g_in;
    host->receivedDataLength = length - kHeader - kTag;
    return 0;
}

}

extern "C" int mecoop_enet_socket_send(ENetSocket socket, ENetAddress const* address, ENetBuffer const* buffers, size_t bufferCount) {
    using namespace seal;
    Host* h = HostOf(socket);
    if (!h || socket == ENET_SOCKET_NULL) return Log("seal: a send on a socket not attached: not sent"), 0;
    Link* l = LinkOf(*h, *address);
    if (l && l->keyed) return ++l->datagramsOut, SendSealed(*h, *l, buffers, bufferCount);
    if (!l && !(l = NewLink(*h, *address))) return Log("seal: no link free for a hello to %s", Ip(*address).text), 0;
    ++l->datagramsOut;
    if (!l->started) crypto_kx_keypair(l->ourPublic, l->ourSecret), l->started = true, l->asked = true;
    size_t length = 0;
    for (size_t i = 0; i < bufferCount; ++i) length += buffers[i].dataLength;
    l->held.resize(length);
    length = 0;
    for (size_t i = 0; i < bufferCount; ++i) std::memcpy(l->held.data() + length, buffers[i].data, buffers[i].dataLength), length += buffers[i].dataLength;
    ++h->counts.hellos;
    if (!h->keys.empty()) SendHello(*h, *address, kHello, l->ourPublic, h->keys.front());
    return static_cast<int>(length);
}
