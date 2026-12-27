// Copyright © 2026 Konstantin Köppe and Dominik König (Mellow Fellows) and contributors (see CONTRIBUTORS)
// SPDX-License-Identifier: LicenseRef-MellowFellows-Noncommercial-1.0
// See LICENSE.md.
#include "core/session/copies.hpp"

#include <algorithm>
#include <deque>
#include <map>
#include <unordered_map>
#include <utility>

#include "core/base/log.hpp"
#include "core/session/loss.hpp"
#include "core/session/players.hpp"

namespace mecoop::copies {

namespace {

constexpr unsigned kCopiesEach = 2;
constexpr double kCopyGapMs = 8;

struct Out {
    struct Recent {
        uint32_t number = 0;
        std::vector<uint8_t> packet;
        double lastMs = 0;
        unsigned copies = 0;
    };
    uint32_t connectId = 0;
    uint32_t next = 0;
    std::deque<Recent> recent;
};
struct In {
    uint32_t fromEnet = 0;
    uint32_t next = 0;
    std::map<uint32_t, std::vector<uint8_t>> ahead;
    struct Taken {
        uint32_t number;
        uint64_t hash;
        double ms;
    };
    std::deque<Taken> taken;
    bool off = false;
    unsigned received = 0, takenCount = 0, takenTotal = 0, stale = 0, held = 0;
    double gainedSum = 0, gainedMax = 0;
    unsigned gained = 0;
};

std::unordered_map<link::Conn, Out> g_out;
In g_in;
int g_forced = -1;
unsigned g_sent = 0, g_packets = 0;
uint64_t g_bytes = 0;

uint64_t PacketHash(uint8_t const* data, size_t size) {
    uint64_t h = 1469598103934665603ull;
    for (size_t i = 0; i < size; ++i) h = (h ^ data[i]) * 1099511628211ull;
    return h;
}

}

void Note(link::Conn conn, std::vector<uint8_t> const& bytes, double now) {
    Out& c = g_out[conn];
    if (c.connectId != link::ConnectId(conn)) c = {}, c.connectId = link::ConnectId(conn);
    uint32_t const number = c.next++;
    if (bytes.size() <= proto::kMaxCopiedPacket) c.recent.push_back({number, bytes, now, 0});
}

uint32_t SentTo(link::Conn conn) {
    auto const it = g_out.find(conn);
    return it != g_out.end() && it->second.connectId == link::ConnectId(conn) ? it->second.next : 0;
}

void SendDue(double now, std::function<size_t(link::Conn, proto::Copies const&)> const& send) {
    for (auto it = g_out.begin(); it != g_out.end();) {
        link::Conn const conn = it->first;
        Out& c = it->second;
        if (!link::Connected(conn) || link::ConnectId(conn) != c.connectId) {
            it = g_out.erase(it);
            continue;
        }
        session::Player const* const player = session::Holding(conn);
        if (g_forced == 0 || (g_forced < 0 && !(player && loss::Copying(player->slot)))) {
            c.recent.clear();
            ++it;
            continue;
        }
        proto::Copies m;
        size_t bytes = 16;
        for (Out::Recent& r : c.recent) {
            if (r.copies >= kCopiesEach || now - r.lastMs < kCopyGapMs) continue;
            size_t const cost = r.packet.size() + 8;
            if (m.packets.size() == proto::kMaxCopies || bytes + cost > proto::kUnreliableBudget) break;
            m.packets.push_back({r.number, r.packet}), bytes += cost;
            ++r.copies, r.lastMs = now;
        }
        while (!c.recent.empty() && c.recent.front().copies >= kCopiesEach) c.recent.pop_front();
        if (!m.packets.empty())
            if (size_t const sent = send(conn, m)) ++g_sent, g_packets += static_cast<unsigned>(m.packets.size()), g_bytes += sent;
        ++it;
    }
}

void Force(int forced) {
    g_forced = forced;
    Log("net copies: %s", forced < 0 ? "as the loss measure decides" : forced ? "on (forced, for measuring)" : "off (forced, for measuring)");
}

void Start() { g_in = {}; }

void Take(proto::Copies const& m) {
    ++g_in.received;
    for (proto::CopiedPacket const& p : m.packets) {
        if (p.number < g_in.next || g_in.ahead.count(p.number)) {
            ++g_in.stale;
            continue;
        }
        if (g_in.ahead.size() < 1024) g_in.ahead.emplace(p.number, p.packet);
    }
}

void Refuse() { ++g_in.held; }
void DropKept() { g_in.ahead.clear(); }

Arrived Original(uint8_t const* data, size_t size, double now) {
    In& c = g_in;
    Arrived out;
    uint32_t const number = c.fromEnet++;
    if (number >= c.next) {
        if (number > c.next) {
            Log("net client: WARNING channel 1's packet %u came with %u next: the copies' numbers disagree; copies not taken any more", number,
                c.next);
            c.off = true;
            out.diverged = "the host's copies' numbers disagree with ENet's order";
        }
        c.next = number + 1;
        c.ahead.erase(c.ahead.begin(), c.ahead.upper_bound(number));
        return out;
    }
    out.handle = false;
    while (!c.taken.empty() && c.taken.front().number < number) c.taken.pop_front();
    if (!c.taken.empty() && c.taken.front().number == number) {
        double const gained = now - c.taken.front().ms;
        c.gainedSum += gained, c.gainedMax = std::max(c.gainedMax, gained), ++c.gained;
        if (c.taken.front().hash != PacketHash(data, size) && !c.off) {
            Log("net client: WARNING channel 1's packet %u differs from its copy: the copies' numbers disagree; copies not taken any more", number);
            c.off = true;
            out.diverged = "a copy of the host's packet we applied differs from ENet's original";
        }
        c.taken.pop_front();
    }
    return out;
}

bool Next(std::vector<uint8_t>& packet, double now) {
    In& c = g_in;
    if (c.off || c.ahead.empty() || c.ahead.begin()->first != c.next) return false;
    packet = std::move(c.ahead.begin()->second);
    c.ahead.erase(c.ahead.begin());
    c.taken.push_back({c.next, PacketHash(packet.data(), packet.size()), now});
    if (c.taken.size() > 4096) c.taken.pop_front();
    ++c.next, ++c.takenCount, ++c.takenTotal;
    return true;
}

uint32_t Handled() { return g_in.next; }

void LogHostLine() {
    if (g_sent) Log("net copies (the host's): %u copy packets with %u copies (%.1f KB)", g_sent, g_packets, g_bytes / 1024.0);
    g_sent = g_packets = 0, g_bytes = 0;
}

void LogClientLine() {
    In& c = g_in;
    if (!c.received && !c.takenCount) return;
    Log("net copies (the client's): %u copy packets, %u packets taken ahead of ENet (%u in all; its original came %.0f ms later on "
        "average, at most %.0f), %u copies stale, %u dropped for a test hold%s",
        c.received, c.takenCount, c.takenTotal, c.gained ? c.gainedSum / c.gained : 0.0, c.gainedMax, c.stale, c.held,
        c.off ? "; copies off (their numbers disagreed)" : "");
    c.received = c.takenCount = c.stale = c.held = c.gained = 0, c.gainedSum = c.gainedMax = 0;
}

void Reset() { g_out.clear(), g_in = {}; }

}
