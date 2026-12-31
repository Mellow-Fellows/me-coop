// Copyright © 2026 Konstantin Köppe and Dominik König (Mellow Fellows) and contributors (see CONTRIBUTORS)
// SPDX-License-Identifier: LicenseRef-MellowFellows-Noncommercial-1.0
// See LICENSE.md.
#include "core/net/signs.hpp"

#include <enet/enet.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstring>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include "core/base/log.hpp"
#include "core/net/link.hpp"
#include "core/net/seal.hpp"

namespace mecoop::signs {
namespace {

constexpr size_t kHead = 8, kTag = seal::kSignTag, kSize = kHead + kTag;

int64_t NowMs() {
    return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
}

void Wipe(uint8_t (&key)[32]) {
    for (uint8_t volatile& b : key) b = 0;
}

struct Out {
    ENetPeer const* peer = nullptr;
    ENetHost const* host = nullptr;
    ENetSocket socket = ENET_SOCKET_NULL;
    ENetAddress address{};
    uint8_t key[32] = {};
    uint64_t next = 0;
};

struct Sent {
    unsigned signs = 0, failed = 0;
    int64_t longestMs = 0;
};

struct Shared {
    std::mutex lock;
    std::condition_variable wake;
    std::vector<Out> outs;
    bool loading = false, off = false, stop = false;
    int64_t limitMs = 0;
    Sent sent;
    std::thread thread;
};
Shared* g_shared = nullptr;
std::atomic<int64_t> g_servedMs{0};
std::atomic<int64_t> g_stoodMs{0};
std::atomic<int64_t> g_arrivedMs{0};
std::atomic<bool> g_hushed{false};

void SendRound(Shared& s) {
    for (Out& o : s.outs) {
        uint8_t bytes[kSize];
        uint64_t const counter = ++o.next;
        bytes[0] = kKind;
        for (int i = 0; i < 7; ++i) bytes[1 + i] = static_cast<uint8_t>(counter >> (8 * i));
        seal::SignTag(o.key, bytes, kHead, bytes + kHead);
        ENetBuffer buffer{};
        buffer.data = bytes, buffer.dataLength = sizeof bytes;
        if (enet_socket_send(o.socket, &o.address, &buffer, 1) > 0) ++s.sent.signs;
        else ++s.sent.failed;
    }
}

void Run(Shared* shared) {
    Shared& s = *shared;
    std::unique_lock lock(s.lock);
    int64_t lastMs = 0, stand = 0;
    while (!s.stop) {
        if (!s.loading || s.off || s.outs.empty() || g_hushed) {
            s.wake.wait(lock);
            continue;
        }
        int64_t const now = NowMs(), served = g_servedMs;
        int64_t const arrived = g_arrivedMs, limit = arrived ? std::min(arrived, s.limitMs) : s.limitMs;
        if (g_stoodMs + (now - served) >= limit) {
            if (limit) Log("signs: our load has left the link alone for %lld s: no more signs of it", static_cast<long long>(limit / 1000));
            s.wake.wait(lock);
            continue;
        }
        bool const same = lastMs && stand == served;
        int64_t const due = same ? std::max(served + kUnservedMs, lastMs + kEveryMs) : served + kUnservedMs;
        if (now < due) {
            s.wake.wait_for(lock, std::chrono::milliseconds(due - now));
            continue;
        }
        s.sent.longestMs = std::max(s.sent.longestMs, now - (same ? lastMs : served));
        SendRound(s);
        lastMs = now, stand = served;
    }
}

Shared& State() {
    if (!g_shared) g_shared = new Shared;
    return *g_shared;
}

template <class Which>
void Drop(Which which) {
    if (!g_shared) return;
    std::lock_guard lock(g_shared->lock);
    std::vector<Out>& outs = g_shared->outs;
    for (size_t i = outs.size(); i-- > 0;)
        if (which(outs[i])) {
            if (i + 1 != outs.size()) outs[i] = outs.back();
            Wipe(outs.back().key), outs.pop_back();
        }
}

struct Load {
    bool on = false;
    int64_t sinceMs = 0, unservedMs = 0, longestMs = 0;
    unsigned due = 0;
};
Load g_load;

struct Burst {
    bool on = false;
    int64_t firstMs = 0, lastMs = 0;
    int64_t lastClock = 0;
    uint64_t firstCounter = 0;
    unsigned signs = 0;
    int64_t longestMs = 0, longestClock = 0;
};

struct In {
    ENetPeer const* peer = nullptr;
    ENetHost const* host = nullptr;
    ENetAddress address{};
    uint8_t key[32] = {};
    uint64_t top = 0;
    int64_t clock = 0, servedMs = 0;
    int64_t heardMs = 0, heardClock = 0;
    int64_t gameClock = 0;
    Burst burst;
};
std::vector<In> g_ins;
constexpr int64_t kStepMs = 500;
constexpr int64_t kOverMs = 5000;

In* InOf(ENetHost const* host) {
    for (In& in : g_ins)
        if (in.host == host && in.address.host == host->receivedAddress.host && in.address.port == host->receivedAddress.port) return &in;
    return nullptr;
}

void Word(In& in, int64_t now) {
    if (in.burst.on) {
        in.burst.longestMs = std::max(in.burst.longestMs, now - in.heardMs);
        in.burst.longestClock = std::max(in.burst.longestClock, in.clock - in.heardClock);
    }
    in.heardMs = now, in.heardClock = in.clock;
}

void EndBurst(In& in, char const* how) {
    Burst& b = in.burst;
    if (!b.on) return;
    double const seconds = static_cast<double>(b.lastMs - b.firstMs) / 1000;
    uint64_t const meant = in.top - b.firstCounter + 1;
    Log("signs: %s loaded: %u signs in %.1f s (%.2f a second), %llu lost, at most %.2f s without a word of it (%.2f s in which we listened), %s",
        link::FormatAddress({in.address.host, in.address.port}).c_str(), b.signs, seconds, seconds > 0 ? (b.signs - 1) / seconds : 0.0,
        static_cast<unsigned long long>(meant - b.signs), static_cast<double>(b.longestMs) / 1000, static_cast<double>(b.longestClock) / 1000, how);
    b = {};
}

template <class Which>
void DropIn(Which which, char const* how) {
    for (size_t i = g_ins.size(); i-- > 0;)
        if (which(g_ins[i])) {
            Word(g_ins[i], NowMs());
            EndBurst(g_ins[i], how);
            if (i + 1 != g_ins.size()) g_ins[i] = g_ins.back();
            Wipe(g_ins.back().key), g_ins.pop_back();
        }
}

}

void Connected(ENetPeer const* peer) {
    auto const old = [peer](auto const& c) {
        return c.peer == peer || (c.host == peer->host && c.address.host == peer->address.host && c.address.port == peer->address.port);
    };
    Drop(old), DropIn(old, "then its connection was replaced");
    g_hushed = false;
    Out out;
    In in;
    out.peer = in.peer = peer, out.host = in.host = peer->host, out.address = in.address = peer->address, out.socket = peer->host->socket;
    if (!seal::SignKeys(peer->host, peer->address, peer->connectID, out.key, in.key)) {
        Log("signs: WARNING no keys for %s: it hears nothing of our loads", link::FormatAddress({peer->address.host, peer->address.port}).c_str());
        return;
    }
    in.servedMs = in.heardMs = NowMs();
    g_ins.push_back(in);
    Shared& s = State();
    {
        std::lock_guard lock(s.lock);
        s.outs.push_back(out);
        s.loading = g_load.on;
        if (g_load.on && !s.thread.joinable()) s.thread = std::thread(Run, &s);
    }
    s.wake.notify_one();
    Wipe(out.key), Wipe(in.key);
}

void Ended(ENetPeer const* peer) {
    auto const its = [peer](auto const& c) { return c.peer == peer; };
    Drop(its), DropIn(its, "then its connection ended");
}

void Closed(ENetHost const* host) {
    auto const its = [host](auto const& c) { return c.host == host; };
    Drop(its), DropIn(its, "then we closed the link");
}

void Served(ENetHost const* host) {
    int64_t const now = NowMs(), before = g_servedMs.exchange(now);
    if (int64_t const stood = now - before; g_load.on && before && stood >= kUnservedMs) {
        g_stoodMs += stood;
        g_load.unservedMs += stood, g_load.longestMs = std::max(g_load.longestMs, stood);
        g_load.due += static_cast<unsigned>((stood - kUnservedMs) / kEveryMs) + 1;
    }
    for (In& in : g_ins) {
        if (in.host != host) continue;
        in.clock += std::min(kStepMs, now - in.servedMs), in.servedMs = now;
        if (in.burst.on && in.clock - in.burst.lastClock >= kOverMs && in.clock - in.gameClock < 1000) EndBurst(in, "then its game spoke again");
    }
}

bool Take(ENetHost const* host, ENetPeer const*& of) {
    uint8_t const* const data = host->receivedData;
    if (host->receivedDataLength < 1 || data[0] != kKind) return false;
    if (g_hushed || host->receivedDataLength != kSize) return true;
    In* const in = InOf(host);
    if (!in) return true;
    uint64_t counter = 0;
    for (int i = 0; i < 7; ++i) counter |= uint64_t{data[1 + i]} << (8 * i);
    if (counter <= in->top || !seal::SignTagFits(in->key, data, kHead, data + kHead)) return true;
    in->top = counter, of = in->peer;
    int64_t const now = NowMs();
    Burst& b = in->burst;
    if (!b.on) b.on = true, b.firstMs = now, b.firstCounter = counter;
    Word(*in, now);
    ++b.signs, b.lastMs = now, b.lastClock = in->clock;
    return true;
}

void Heard(ENetHost const* host) {
    if (g_hushed) return;
    if (In* const in = InOf(host)) Word(*in, NowMs()), in->gameClock = in->clock;
}

void SetLoading(bool on) {
    int64_t const now = NowMs();
    if (on) g_stoodMs = 0, g_arrivedMs = 0;
    if (on == g_load.on) {
        if (!on || !g_shared) return;
        { std::lock_guard lock(g_shared->lock); }
        g_shared->wake.notify_one();
        return;
    }
    bool const was = g_load.on;
    Load const load = g_load;
    g_load = {}, g_load.on = on, g_load.sinceMs = now;
    if (!g_shared) return;
    Shared& s = *g_shared;
    Sent sent;
    {
        std::lock_guard lock(s.lock);
        s.loading = on;
        sent = s.sent, s.sent = {};
        if (on && !s.outs.empty() && !s.thread.joinable()) s.thread = std::thread(Run, &s);
    }
    s.wake.notify_one();
    if (was && load.unservedMs)
        Log("signs: our load of %.1f s left the link alone for %.1f s, at most %.1f s at once: %u signs sent, %u not sent, %u due to each, at most %lld ms without one",
            static_cast<double>(now - load.sinceMs) / 1000, static_cast<double>(load.unservedMs) / 1000, static_cast<double>(load.longestMs) / 1000, sent.signs,
            sent.failed, load.due, static_cast<long long>(sent.longestMs));
}

void Hush() {
    g_hushed = true;
}

void Arrived(uint32_t limitMs) {
    g_stoodMs = 0, g_arrivedMs = limitMs;
    if (!g_shared) return;
    { std::lock_guard lock(g_shared->lock); }
    g_shared->wake.notify_one();
}

void SetLimit(uint32_t limitMs) {
    Shared& s = State();
    {
        std::lock_guard lock(s.lock);
        s.limitMs = limitMs;
    }
    s.wake.notify_one();
}

void SetTestOff(bool off) {
    Shared& s = State();
    {
        std::lock_guard lock(s.lock);
        s.off = off;
    }
    s.wake.notify_one();
}

void Uninstall() {
    if (!g_shared) return;
    {
        std::lock_guard lock(g_shared->lock);
        g_shared->stop = true;
    }
    g_shared->wake.notify_one();
    if (g_shared->thread.joinable()) g_shared->thread.join();
    for (Out& o : g_shared->outs) Wipe(o.key);
    delete g_shared;
    g_shared = nullptr;
    for (In& in : g_ins) Wipe(in.key);
    g_ins.clear();
    g_load = {};
}

}
