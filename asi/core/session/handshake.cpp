// Copyright © 2026 Konstantin Köppe and Dominik König (Mellow Fellows) and contributors (see CONTRIBUTORS)
// SPDX-License-Identifier: LicenseRef-MellowFellows-Noncommercial-1.0
// See LICENSE.md.
#include "core/session/handshake.hpp"

#include <iterator>
#include <map>
#include <set>
#include <utility>

#include "core/base/log.hpp"
#include "core/net/reach.hpp"
#include "core/session/game_build.hpp"
#include "core/session/outbox.hpp"

namespace mecoop::handshake {

namespace {

Game* g_game = nullptr;

std::set<link::Conn> g_refused;
struct PeerIntro {
    bool known = false, dropped = false;
    bool unheard = false;
    proto::Intro intro;
};
std::map<link::Conn, PeerIntro> g_intros;
std::set<link::Conn> g_ourDisconnects;
struct HostSide {
    bool known = false;
    bool ours = false;
    bool dropped = false;
    std::vector<std::vector<uint8_t>> earlyBulk;
    proto::Intro intro;
};
HostSide g_host;

proto::Intro OurIntro() { return g_game->OurIntro(); }
void Drop(link::Conn conn, proto::DisconnectReason why, bool later = false) { g_game->Drop(conn, why, later); }

std::string ReleaseText(std::string const& version, uint64_t build, std::string const& otherVersion) {
    if (version != otherVersion || !build) return "ME-Coop " + version;
    char id[32];
    snprintf(id, sizeof id, "%012llx%s", static_cast<unsigned long long>(build & 0xffffffffffffull), (build >> 62) & 1 ? "-dirty" : "");
    return "ME-Coop " + version + " (build " + id + ")";
}

int CompareReleases(std::string const& a, std::string const& b) {
    struct Parsed {
        unsigned long long n[3] = {};
        std::vector<std::string> pre;
        bool ok = false;
    };
    auto parse = [](std::string const& text) {
        Parsed p;
        std::string core = text, pre;
        if (size_t const dash = text.find('-'); dash != std::string::npos) core = text.substr(0, dash), pre = text.substr(dash + 1);
        if (size_t const plus = pre.find('+'); plus != std::string::npos) pre.resize(plus);
        int part = 0;
        size_t i = 0;
        while (part < 3) {
            size_t j = i;
            while (j < core.size() && core[j] >= '0' && core[j] <= '9') ++j;
            if (j == i || j - i > 9) return p;
            p.n[part++] = std::stoull(core.substr(i, j - i));
            if (part < 3) {
                if (j >= core.size() || core[j] != '.') return p;
                i = j + 1;
            } else if (j != core.size()) {
                return p;
            }
        }
        for (size_t at = 0; !pre.empty() && at <= pre.size();) {
            size_t const dot = pre.find('.', at);
            p.pre.push_back(pre.substr(at, dot == std::string::npos ? std::string::npos : dot - at));
            if (dot == std::string::npos) break;
            at = dot + 1;
        }
        for (std::string const& id : p.pre)
            if (id.empty() || id == "dev") return p;
        p.ok = true;
        return p;
    };
    Parsed const x = parse(a), y = parse(b);
    if (!x.ok || !y.ok) return 0;
    for (int i = 0; i < 3; ++i)
        if (x.n[i] != y.n[i]) return x.n[i] < y.n[i] ? -1 : 1;
    if (x.pre.empty() || y.pre.empty()) return x.pre.empty() == y.pre.empty() ? 0 : x.pre.empty() ? 1 : -1;
    auto const numeric = [](std::string const& id) { return id.size() <= 9 && id.find_first_not_of("0123456789") == std::string::npos; };
    for (size_t i = 0; i < x.pre.size() && i < y.pre.size(); ++i) {
        std::string const &p = x.pre[i], &q = y.pre[i];
        if (p == q) continue;
        bool const pn = numeric(p), qn = numeric(q);
        if (pn && qn) return std::stoull(p) < std::stoull(q) ? -1 : 1;
        if (pn != qn) return pn ? -1 : 1;
        return p < q ? -1 : 1;
    }
    return x.pre.size() == y.pre.size() ? 0 : x.pre.size() < y.pre.size() ? -1 : 1;
}

constexpr char const* kGameTitles[] = {"Mass Effect", "Mass Effect 2", "Mass Effect 3"};
std::string GameTitle(uint8_t game) {
    return game >= 1 && game <= std::size(kGameTitles) ? kGameTitles[game - 1] : "game " + std::to_string(game);
}

RefusedJoin OtherGameRefusal(proto::Intro const& theirs) {
    RefusedJoin r;
    r.kind = RefusedJoin::Kind::OtherGame;
    r.theirs = GameTitle(theirs.game), r.ours = GameTitle(OurIntro().game);
    return r;
}

void SendIntro(link::Conn peer) {
    proto::Intro const ours = OurIntro();
    std::vector<uint8_t> const bytes = proto::EncodeIntro(ours);
    if (!outbox::Send(peer, proto::Channel::Ordered, bytes, g_game->NowMs())) return Log("net: WARNING our intro wasn't queued: the other side refuses what follows");
    Log("net: our intro sent (protocol v%u, game %u protocol v%u, ME-Coop %s, build %s)", static_cast<unsigned>(ours.protocol),
        static_cast<unsigned>(ours.game), static_cast<unsigned>(ours.gameProtocol), ours.release.c_str(), g_game->BuildText());
}

}

RefusedJoin GameBuildRefusal(game_build::Mismatch what, uint64_t theirVersion) {
    using M = game_build::Mismatch;
    RefusedJoin r;
    r.kind = what == M::Version ? RefusedJoin::Kind::GameVersion : what == M::Unread ? RefusedJoin::Kind::GameFileUnread : RefusedJoin::Kind::GameFile;
    r.theirs = game_build::VersionText(theirVersion), r.ours = game_build::VersionText(game_build::Current().version);
    return r;
}

RefusedJoin ReleaseRefusal(proto::Intro const* theirs, uint16_t theirProtocol) {
    RefusedJoin r;
    r.kind = RefusedJoin::Kind::Release;
    proto::Intro const us = OurIntro();
    std::string const ourRelease = us.release;
    if (theirs) {
        r.theirs = ReleaseText(theirs->release, theirs->buildId, ourRelease);
        r.theirVersion = theirs->release;
    }
    r.ours = ReleaseText(ourRelease, us.buildId, theirs ? theirs->release : std::string());
    r.theirsOlder = !theirs && theirProtocol < proto::kFirstIntroProtocol;
    r.order = r.theirsOlder ? -1 : theirs ? CompareReleases(theirs->release, ourRelease) : 0;
    return r;
}

namespace {

void HostOnIntro(link::Conn peer, proto::Intro const& intro) {
    PeerIntro& known = g_intros[peer];
    if (known.known) return;
    known.known = true, known.intro = intro;
    Log("net host: the client's intro: protocol v%u, ME-Coop %s (build %012llx), game %u protocol v%u", static_cast<unsigned>(intro.protocol),
        intro.release.c_str(), static_cast<unsigned long long>(intro.buildId & 0xffffffffffffull), static_cast<unsigned>(intro.game),
        static_cast<unsigned>(intro.gameProtocol));
    proto::IntroVerdict const verdict = proto::CompareIntros(intro, OurIntro());
    if (!g_refused.count(peer)) {
        if (verdict == proto::IntroVerdict::OtherProtocol) {
            Log("net host: WARNING the client's intro names protocol v%u, its connect ours (v%u): disconnecting, the builds disagree",
                static_cast<unsigned>(intro.protocol), static_cast<unsigned>(proto::kCoreVersion));
            return Drop(peer, proto::DisconnectReason::Format);
        }
        if (verdict == proto::IntroVerdict::Ours) return;
        g_refused.insert(peer);
        if (verdict == proto::IntroVerdict::OtherGame) {
            RefusedJoin const r = OtherGameRefusal(intro);
            Log("net host: REFUSED a client of another game: it plays %s (game %u), we play %s (game %u)", r.theirs.c_str(),
                static_cast<unsigned>(intro.game), r.ours.c_str(), static_cast<unsigned>(OurIntro().game));
            g_game->HostRefused(r);
            return Drop(peer, proto::DisconnectReason::Protocol, true);
        }
        RefusedJoin const r = ReleaseRefusal(&intro, intro.protocol);
        Log("net host: REFUSED a client of another game protocol: it runs %s (game protocol v%u), we run %s (game protocol v%u)", r.theirs.c_str(),
            static_cast<unsigned>(intro.gameProtocol), r.ours.c_str(), static_cast<unsigned>(OurIntro().gameProtocol));
        g_game->HostRefused(r);
        return Drop(peer, proto::DisconnectReason::Protocol, true);
    }
    RefusedJoin const r = ReleaseRefusal(&intro, intro.protocol);
    Log("net host: REFUSED a client of another protocol: it runs %s (protocol v%u), we run %s (protocol v%u)", r.theirs.c_str(),
        static_cast<unsigned>(intro.protocol), r.ours.c_str(), static_cast<unsigned>(proto::kCoreVersion));
    g_game->HostRefused(r);
    Drop(peer, proto::DisconnectReason::Protocol, true);
}

void ClientOnIntro(proto::Intro const& intro) {
    if (g_host.known) return;
    g_host.known = true, g_host.intro = intro;
    Log("net client: the host's intro: protocol v%u, ME-Coop %s (build %012llx), game %u protocol v%u", static_cast<unsigned>(intro.protocol),
        intro.release.c_str(), static_cast<unsigned long long>(intro.buildId & 0xffffffffffffull), static_cast<unsigned>(intro.game),
        static_cast<unsigned>(intro.gameProtocol));
    proto::Intro const ours = OurIntro();
    proto::IntroVerdict const verdict = proto::CompareIntros(intro, ours);
    g_host.ours = verdict == proto::IntroVerdict::Ours;
    if (g_host.ours) return;
    if (verdict == proto::IntroVerdict::OtherGame) {
        RefusedJoin const r = OtherGameRefusal(intro);
        Log("net client: REFUSED: the host plays %s (game %u), we play %s (game %u)", r.theirs.c_str(), static_cast<unsigned>(intro.game),
            r.ours.c_str(), static_cast<unsigned>(ours.game));
        return g_game->WeAreRefused(r);
    }
    RefusedJoin const r = ReleaseRefusal(&intro, intro.protocol);
    if (verdict == proto::IntroVerdict::OtherGameProtocol)
        Log("net client: REFUSED: the host runs %s (game protocol v%u), we run %s (game protocol v%u)", r.theirs.c_str(),
            static_cast<unsigned>(intro.gameProtocol), r.ours.c_str(), static_cast<unsigned>(ours.gameProtocol));
    else
        Log("net client: REFUSED: the host runs %s (protocol v%u), we run %s (protocol v%u)", r.theirs.c_str(), static_cast<unsigned>(intro.protocol),
            r.ours.c_str(), static_cast<unsigned>(OurIntro().protocol));
    g_game->WeAreRefused(r);
}

void Read(link::Conn peer, uint8_t channel, uint8_t const* data, size_t size, bool host, double now) {
    char const* from = host ? "client" : "host";
    if (proto::IsIntro(data, size)) {
        proto::Intro intro;
        if (!proto::DecodeIntro(data, size, intro)) {
            Log("net: WARNING the %s's intro is shorter than its layout (%zu bytes): disconnecting, the builds disagree", from, size);
            return Drop(peer, proto::DisconnectReason::Format);
        }
        return host ? HostOnIntro(peer, intro) : ClientOnIntro(intro);
    }
    if (!host && !g_host.known && channel == static_cast<uint8_t>(proto::Channel::Bulk)) {
        g_host.earlyBulk.emplace_back(data, data + size);
        g_game->Count("net client: the host's bulk packet before its intro, read after it");
        Log("net client: the host's bulk packet came before its intro (%zu bytes): read after it", size);
        return;
    }
    bool& dropped = host ? g_intros[peer].dropped : g_host.dropped;
    if (!(host ? g_intros[peer].known : (g_host.known && g_host.ours))) {
        if (!dropped)
            Log("net: a packet of the %s's before its intro or of another protocol dropped (%zu bytes, channel %u)", from, size,
                static_cast<unsigned>(channel));
        dropped = true;
        return;
    }
    proto::EnvelopeReader envelope(data, size);
    if (!envelope.HeaderOk()) {
        Log("net: WARNING a packet of envelope version %u from the %s (%zu bytes; ours %u): dropped; disconnecting, the builds disagree",
            envelope.Version(), from, size, proto::kEnvelopeVersion);
        return Drop(peer, proto::DisconnectReason::Format);
    }
    Inbound in{peer, host, envelope.World(), now, size};
    for (;;) {
        uint8_t kind = 0;
        uint8_t const* payload = nullptr;
        size_t length = 0;
        proto::EnvelopeReader::Next next = envelope.Read(kind, payload, length);
        if (next == proto::EnvelopeReader::Next::End) return;
        if (next == proto::EnvelopeReader::Next::Broken)
            return Log("net: WARNING a message from the %s runs past its packet's end (%zu bytes): the rest dropped", from, size);
        std::optional<Kind> const row = g_game->KindOf(kind);
        if (!row) {
            Log("net: WARNING a message of kind %u from the %s isn't in our table: the packet dropped; disconnecting, the builds disagree",
                static_cast<unsigned>(kind), from);
            return Drop(peer, proto::DisconnectReason::Format);
        }
        if (static_cast<uint8_t>(row->channel) != channel) {
            Log("net: WARNING %s from the %s on channel %u, its row's is %u: dropped", row->name, from, static_cast<unsigned>(channel),
                static_cast<unsigned>(row->channel));
            continue;
        }
        if (host ? row->dir == proto::Direction::HostToClient : row->dir == proto::Direction::ClientToHost) {
            Log("net: WARNING %s from the %s, the wrong side: dropped", row->name, from);
            continue;
        }
        g_game->Dispatch(kind, payload, length, in);
    }
}

}

void SetGame(Game* game) { g_game = game; }

bool HostConnect(link::Conn conn, uint32_t connectData) {
    g_intros.erase(conn);
    if (!reach::Admits(link::AddressOf(conn).host, link::AddressOf(conn).port)) {
        Log("net host: REFUSED a connect from %s: not on this PC's networks and its link not under the pair's key",
            link::FormatAddress(link::AddressOf(conn)).c_str());
        g_refused.insert(conn);
        g_intros[conn].unheard = true;
        Drop(conn, proto::DisconnectReason::End);
        return false;
    }
    if (link::KeyTag(conn) == 0)
        Log("net host: WARNING the partner joined by address: its link is encrypted but not authenticated (a join by code is both)");
    bool const introduces = proto::IntroExpected(connectData);
    if (introduces) SendIntro(conn);
    if (!proto::OurConnect(connectData)) {
        g_refused.insert(conn);
        if (introduces)
            return Log("net host: a client of another protocol (connect data 0x%08x: v%u, ours v%u): refused once its intro names its release",
                       connectData, connectData & 0xffff, proto::kCoreVersion),
                   false;
        if (connectData >> 16 == proto::kConnectMagic)
            Log("net host: REFUSED a client of another protocol (connect data 0x%08x: v%u, ours v%u; from before the intro: its release unknown)",
                connectData, connectData & 0xffff, proto::kCoreVersion);
        else
            Log("net host: REFUSED a client of another protocol (connect data 0x%08x: a build before v70, ours v%u)", connectData, proto::kCoreVersion);
        g_intros[conn].unheard = true;
        g_game->HostRefused(ReleaseRefusal(nullptr, connectData >> 16 == proto::kConnectMagic ? static_cast<uint16_t>(connectData & 0xffff) : 0));
        Drop(conn, proto::DisconnectReason::Protocol);
        return false;
    }
    g_ourDisconnects.erase(conn);
    link::AnswerOnceDropped(conn, proto::DisconnectData(proto::DisconnectReason::Dropped));
    return true;
}

void HostPacket(link::Conn conn, uint8_t channel, uint8_t const* data, size_t size, double now) {
    if (g_refused.count(conn) && (!proto::IsIntro(data, size) || g_intros[conn].unheard))
        return Log("net host: a packet of the refused client dropped unread (%zu bytes)", size);
    Read(conn, channel, data, size, true, now);
}

HostEnd HostDisconnect(link::Conn conn) {
    HostEnd end;
    end.ours = TakeOurDisconnect(conn);
    g_intros.erase(conn);
    end.refused = g_refused.erase(conn) > 0;
    return end;
}

proto::Intro const* IntroOf(link::Conn conn) {
    auto const it = g_intros.find(conn);
    return it != g_intros.end() && it->second.known ? &it->second.intro : nullptr;
}

Verdict Judge(link::Conn conn, proto::Hello const& hello, bool gameRefuses) {
    proto::Intro const* const intro = IntroOf(conn);
    if (!intro) Log("net host: WARNING the client's hello came without its intro: refused as another release");
    proto::Intro const ours = OurIntro();
    bool const otherRelease =
        !intro || intro->release != ours.release || (intro->buildId && ours.buildId && intro->buildId != ours.buildId);
    Verdict v;
    v.place = session::PlaceFor(conn, hello.player);
    v.refusal = gameRefuses       ? proto::Refusal::Game
                : otherRelease    ? proto::Refusal::ModRelease
                : !v.place.slot   ? proto::Refusal::SessionFull
                                  : proto::Refusal::None;
    return v;
}

void PlayerConnect(link::Conn conn) {
    g_ourDisconnects.erase(conn);
    link::AnswerOnceDropped(conn, proto::DisconnectData(proto::DisconnectReason::Dropped));
    g_host = {};
    if (OurIntro().protocol >= proto::kFirstIntroProtocol) SendIntro(conn);
}

void PlayerPacket(link::Conn conn, uint8_t channel, uint8_t const* data, size_t size, double now) { Read(conn, channel, data, size, false, now); }

void ReadEarlyBulk(link::Conn peer, double now) {
    if (g_host.known && !g_host.earlyBulk.empty()) {
        std::vector<std::vector<uint8_t>> early = std::move(g_host.earlyBulk);
        g_host.earlyBulk.clear();
        if (!g_host.ours) {
            Log("net client: %zu bulk packets of the host's from before its intro dropped: its protocol or game isn't ours", early.size());
        } else {
            for (std::vector<uint8_t> const& bytes : early) {
                Log("net client: the host's bulk packet from before its intro read now (%zu bytes)", bytes.size());
                Read(peer, static_cast<uint8_t>(proto::Channel::Bulk), bytes.data(), bytes.size(), false, now);
            }
        }
    }
}

proto::Intro const* HostIntro() { return g_host.known ? &g_host.intro : nullptr; }
bool HostIntroRefusedUs() { return g_host.known && !g_host.ours; }

bool OurDisconnect(link::Conn conn) { return g_ourDisconnects.insert(conn).second; }
bool TakeOurDisconnect(link::Conn conn) { return g_ourDisconnects.erase(conn) > 0; }
void Forget(link::Conn conn) { g_intros.erase(conn), g_ourDisconnects.erase(conn); }

void Reset() { g_refused.clear(), g_intros.clear(), g_ourDisconnects.clear(), g_host = {}; }

}
