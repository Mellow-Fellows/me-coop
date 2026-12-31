// Copyright © 2026 Konstantin Köppe and Dominik König (Mellow Fellows) and contributors (see CONTRIBUTORS)
// SPDX-License-Identifier: LicenseRef-MellowFellows-Noncommercial-1.0
// See LICENSE.md.
#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <utility>
#include <vector>

#include "core/base/wire.hpp"
#include "core/net/datagram.hpp"

namespace mecoop::proto {

constexpr uint16_t kCoreVersion = 267;
static_assert(kCoreVersion > 264, "every release from the split on is newer than every release before it");

constexpr uint16_t kDefaultPort = 27960;
constexpr uint8_t kFirstGameKind = 16;

constexpr size_t kMaxString = 0xFFFF, kMaxList = 0xFFFF;
constexpr size_t kMaxSaveFile = size_t{16} << 20;
constexpr size_t kMaxPlayerName = 64;
constexpr size_t kMaxRosterPlayers = 2;
constexpr size_t kMaxGameTail = 2048;

constexpr size_t kDatagramMax = datagram::kMax;
constexpr size_t kSealOverhead = datagram::kSealOverhead;
constexpr size_t kEnetMtu = datagram::kEnetMtu;
constexpr size_t kUnreliableBudget = kEnetMtu - 4 - 24;
static_assert(kUnreliableBudget == 1340, "the budget before the seal");
constexpr size_t kReliableCapacity = size_t{32} << 20;

enum class Direction : uint8_t { HostToClient = 1, ClientToHost = 2, Both = 3 };
enum class Channel : uint8_t {
    State = 0,
    Ordered = 1,
    Bulk = 2,
    Copies = 3,
};
constexpr uint8_t kChannelCount = 4;
constexpr bool Reliable(Channel c) {
    return c == Channel::Ordered || c == Channel::Bulk;
}

template <class T> bool EncodeTail(T const& fields, std::vector<uint8_t>& out, wire::Failure& why) {
    wire::Writer w(kMaxGameTail);
    Fields(w, const_cast<T&>(fields));
    if (!w.ok()) return why = w.failure(), false;
    out = std::move(w.bytes());
    return true;
}

struct Hello {
    std::string name;
    uint64_t player = 0;
    std::vector<uint8_t> game;
};

struct PlayerName {
    std::string name;
};

enum class Refusal : uint8_t {
    None = 0,
    ModRelease = 1,
    SessionFull = 2,
    Game = 3,
};
MECOOP_WIRE_ENUM(Refusal, None, Game)

struct Welcome {
    bool accepted = false;
    uint32_t hostTimeMs = 0;
    Refusal refusal = Refusal::None;
    uint8_t gameRefusal = 0;
    std::string name;
    uint8_t slot = 0;
    std::vector<uint8_t> game;
};

struct SaveFile {
    uint32_t sequence = 0;
    std::string name;
    std::vector<uint8_t> file;
    uint32_t orderedBefore = 0;
    std::vector<uint8_t> game;
};

struct SaveLoading {
    uint32_t sequence = 0;
};

struct CopiedPacket {
    uint32_t number = 0;
    std::vector<uint8_t> packet;
};
struct Copies {
    std::vector<CopiedPacket> packets;
};
constexpr size_t kMaxCopiedPacket = 1300;
constexpr size_t kMaxCopies = 3;

struct Heartbeat {
    uint64_t sentUs = 0;
    uint64_t echoUs = 0;
    uint64_t echoReceivedUs = 0;
    uint16_t fpsTenths = 0;
    uint32_t datagramsIn = 0;
    uint32_t simulatedLost = 0;
    static constexpr uint16_t kNoLoss = 0xFFFF;
    uint64_t prevSentUs = 0;
    uint32_t prevDatagramsOut = 0;
    uint16_t linkPingMs = 0;
    uint16_t lossTenths = kNoLoss;
    std::vector<uint8_t> game;
};

enum class RosterLink : uint8_t {
    Joining = 0,
    InWorld = 1,
    Silent = 2,
};
MECOOP_WIRE_ENUM(RosterLink, Joining, Silent)
struct RosterPlayer {
    uint8_t slot = 0;
    std::string name;
    RosterLink link = RosterLink::Joining;
    uint32_t join = 0;
    std::vector<uint8_t> game;
};
enum class LeaveReason : uint8_t {
    Left = 0,
    LostConnection = 1,
    Crashed = 2,
};
MECOOP_WIRE_ENUM(LeaveReason, Left, Crashed)
struct RosterLeave {
    uint8_t slot = 0;
    LeaveReason reason = LeaveReason::Left;
};
struct Roster {
    std::vector<RosterPlayer> players;
    std::vector<RosterLeave> left;
};

struct HostLoading {
    std::vector<uint8_t> game;
};

constexpr size_t kMaxRedItems = 32768;
constexpr size_t kMaxRedNames = 30;
struct RedItem {
    uint32_t id = 0, value = 0;
};
struct RedItems {
    uint32_t check = 0;
    std::vector<RedItem> items;
};
struct RedName {
    uint32_t id = 0;
    bool here = false;
    std::string name, what, text;
};
struct RedNames {
    uint32_t check = 0;
    uint8_t slot = 0;
    bool kept = false;
    uint32_t differ = 0;
    std::vector<RedName> names;
};

template <class IO> void Fields(IO& io, Hello& m) {
    io.Str(m.name, kMaxPlayerName, "name");
    io.U64(m.player, "player");
    io.Blob(m.game, kMaxGameTail, "game");
}
template <class IO> void Fields(IO& io, PlayerName& m) {
    io.Str(m.name, kMaxPlayerName, "name");
}
template <class IO> void Fields(IO& io, Welcome& m) {
    io.Bool(m.accepted, "accepted");
    io.U32(m.hostTimeMs, "hostTimeMs");
    io.Enum(m.refusal, "refusal");
    io.U8(m.gameRefusal, "gameRefusal");
    io.Str(m.name, kMaxPlayerName, "name");
    io.U8(m.slot, "slot");
    io.Blob(m.game, kMaxGameTail, "game");
}
template <class IO> void Fields(IO& io, SaveFile& m) {
    io.U32(m.sequence, "sequence");
    io.Str(m.name, kMaxString, "name");
    io.Blob(m.file, kMaxSaveFile, "file");
    io.U32(m.orderedBefore, "orderedBefore");
    io.Blob(m.game, kMaxGameTail, "game");
}
template <class IO> void Fields(IO& io, SaveLoading& m) {
    io.U32(m.sequence, "sequence");
}
template <class IO> void Fields(IO& io, CopiedPacket& m) {
    io.U32(m.number, "number");
    io.Blob(m.packet, kMaxCopiedPacket, "packet");
}
template <class IO> void Fields(IO& io, Copies& m) {
    io.Array(m.packets, kMaxCopies, "packets");
}
template <class IO> void Fields(IO& io, Heartbeat& m) {
    io.U64(m.sentUs, "sentUs");
    io.U64(m.echoUs, "echoUs");
    io.U64(m.echoReceivedUs, "echoReceivedUs");
    io.U16(m.fpsTenths, "fpsTenths");
    io.U32(m.datagramsIn, "datagramsIn");
    io.U32(m.simulatedLost, "simulatedLost");
    io.U64(m.prevSentUs, "prevSentUs");
    io.U32(m.prevDatagramsOut, "prevDatagramsOut");
    io.U16(m.linkPingMs, "linkPingMs");
    io.U16(m.lossTenths, "lossTenths");
    io.Blob(m.game, kMaxGameTail, "game");
}
template <class IO> void Fields(IO& io, RosterPlayer& m) {
    io.U8(m.slot, "slot");
    io.Str(m.name, kMaxPlayerName, "name");
    io.Enum(m.link, "link");
    io.Varint32(m.join, "join");
    io.Blob(m.game, kMaxGameTail, "game");
}
template <class IO> void Fields(IO& io, RosterLeave& m) {
    io.U8(m.slot, "slot");
    io.Enum(m.reason, "reason");
}
template <class IO> void Fields(IO& io, Roster& m) {
    io.Array(m.players, kMaxRosterPlayers, "players");
    io.Array(m.left, kMaxRosterPlayers, "left");
}
template <class IO> void Fields(IO& io, HostLoading& m) {
    io.Blob(m.game, kMaxGameTail, "game");
}
template <class IO> void Fields(IO& io, RedItem& m) {
    io.U32(m.id, "id");
    io.U32(m.value, "value");
}
template <class IO> void Fields(IO& io, RedItems& m) {
    io.U32(m.check, "check");
    io.Array(m.items, kMaxRedItems, "items");
}
template <class IO> void Fields(IO& io, RedName& m) {
    io.U32(m.id, "id");
    io.Bool(m.here, "here");
    io.Str(m.name, kMaxString, "name");
    io.Str(m.what, kMaxString, "what");
    io.Str(m.text, kMaxString, "text");
}
template <class IO> void Fields(IO& io, RedNames& m) {
    io.U32(m.check, "check");
    io.U8(m.slot, "slot");
    io.Bool(m.kept, "kept");
    io.U32(m.differ, "differ");
    io.Array(m.names, kMaxRedNames, "names");
}

template <class M> struct KindOf;
#define MECOOP_KIND_OF(kind, idv, chan)                     \
    template <> struct KindOf<kind> {                       \
        static constexpr uint8_t id = idv;                  \
        static constexpr Channel channel = Channel::chan;   \
        static constexpr char const* name = #kind;          \
    };

#define MECOOP_CORE_MESSAGES(X)                           \
    X(Hello,        1, ClientToHost, Ordered,  1)         \
    X(Welcome,      2, HostToClient, Ordered,  1)         \
    X(SaveFile,     3, HostToClient, Bulk,    35)         \
    X(SaveLoading,  4, ClientToHost, Ordered, 35)         \
    X(Copies,       5, HostToClient, Copies,  75)         \
    X(Heartbeat,    6, Both,         State,   78)         \
    X(PlayerName,   7, Both,         Ordered, 204)        \
    X(Roster,       8, HostToClient, Ordered, 229)        \
    X(HostLoading,  9, HostToClient, Ordered, 236)        \
    X(RedItems,    10, ClientToHost, Bulk,    266)        \
    X(RedNames,    11, HostToClient, Ordered, 266)

#define MECOOP_CORE_KIND_OF(kind, id, dir, channel, since) MECOOP_KIND_OF(kind, id, channel)
MECOOP_CORE_MESSAGES(MECOOP_CORE_KIND_OF)
#undef MECOOP_CORE_KIND_OF

struct CoreRow {
    uint8_t id;
    char const* name;
    Direction dir;
    Channel channel;
    uint16_t since;
};
inline constexpr CoreRow kCoreRows[] = {
#define MECOOP_CORE_ROW(kind, id, dir, channel, since) {id, #kind, Direction::dir, Channel::channel, since},
    MECOOP_CORE_MESSAGES(MECOOP_CORE_ROW)
#undef MECOOP_CORE_ROW
};
constexpr size_t kCoreKinds = sizeof kCoreRows / sizeof kCoreRows[0];

constexpr CoreRow const* CoreRowOf(uint8_t id) {
    for (CoreRow const& r : kCoreRows)
        if (r.id == id) return &r;
    return nullptr;
}

consteval bool CoreIdsValid() {
    bool seen[kFirstGameKind] = {};
    for (CoreRow const& r : kCoreRows) {
        if (r.id == 0 || r.id >= kFirstGameKind || seen[r.id]) return false;
        seen[r.id] = true;
    }
    return true;
}
consteval bool CoreSinceValid() {
    for (CoreRow const& r : kCoreRows)
        if (r.since == 0 || r.since > kCoreVersion) return false;
    return true;
}
static_assert(CoreIdsValid(), "the core's ids are 1-15 and unique");
static_assert(CoreSinceValid(), "a core kind's since is a protocol version up to kCoreVersion");

constexpr uint8_t kEnvelopeVersion = 1;
constexpr size_t kEnvelopeHeader = 2;

template <class M> bool Decode(uint8_t const* p, size_t n, M& m, wire::Failure& why, wire::RefDecoder* refs = nullptr) {
    wire::Reader r(p, n);
    r.SetRefs(refs);
    Fields(r, m);
    if (r.Finish()) return true;
    why = r.failure();
    return false;
}
template <class M> bool Decode(std::vector<uint8_t> const& bytes, M& m, wire::Failure& why) {
    return Decode(bytes.data(), bytes.size(), m, why);
}

template <class M> bool EncodePacket(M const& m, uint8_t world, std::vector<uint8_t>& out, wire::Failure& why, wire::RefEncoder* refs = nullptr) {
    M& fields = const_cast<M&>(m);
    size_t capacity = Reliable(KindOf<M>::channel) ? kReliableCapacity : kUnreliableBudget;
    if (refs) {
        wire::Writer payload(capacity);
        payload.SetRefs(refs);
        Fields(payload, fields);
        if (!payload.ok()) return why = payload.failure(), false;
        wire::Writer w(capacity);
        w.reserve(kEnvelopeHeader + 1 + wire::VarintSize(payload.size()) + payload.size());
        w.U8(kEnvelopeVersion, "envelope version");
        w.U8(world, "world");
        w.U8(KindOf<M>::id, "kind");
        w.Varint(payload.size(), "length");
        w.Raw(payload.bytes().data(), payload.size(), "payload");
        if (!w.ok()) return why = w.failure(), false;
        out = std::move(w.bytes());
        return true;
    }
    wire::Sizer sizer;
    Fields(sizer, fields);
    wire::Writer w(capacity);
    w.reserve(kEnvelopeHeader + 1 + wire::VarintSize(sizer.size()) + sizer.size());
    w.U8(kEnvelopeVersion, "envelope version");
    w.U8(world, "world");
    w.U8(KindOf<M>::id, "kind");
    w.Varint(sizer.size(), "length");
    size_t start = w.size();
    Fields(w, fields);
    if (w.ok() && w.size() - start != sizer.size()) {
        why = {wire::Fail::LeftOver, "length", 0};
        return false;
    }
    if (!w.ok()) {
        why = w.failure();
        if (why.offset >= start) why.offset -= start;
        return false;
    }
    out = std::move(w.bytes());
    return true;
}

class EnvelopeReader {
public:
    EnvelopeReader(uint8_t const* data, size_t size) : data_(data), size_(size), pos_(kEnvelopeHeader) {}
    bool HeaderOk() const { return size_ >= kEnvelopeHeader && data_[0] == kEnvelopeVersion; }
    uint8_t Version() const { return size_ ? data_[0] : 0; }
    uint8_t World() const { return size_ >= kEnvelopeHeader ? data_[1] : 0; }
    enum class Next { Message, End, Broken };
    Next Read(uint8_t& kind, uint8_t const*& payload, size_t& length) {
        if (!HeaderOk() || pos_ >= size_) return Next::End;
        kind = data_[pos_];
        wire::Reader r(data_ + pos_ + 1, size_ - pos_ - 1);
        uint64_t n = 0;
        r.Varint(n, "length");
        if (!r.ok() || n > r.remaining()) {
            pos_ = size_;
            return Next::Broken;
        }
        payload = data_ + pos_ + 1 + r.offset();
        length = static_cast<size_t>(n);
        pos_ += 1 + r.offset() + length;
        return Next::Message;
    }
    size_t Offset() const { return pos_; }

private:
    uint8_t const* data_;
    size_t size_;
    size_t pos_;
};

constexpr uint16_t kConnectMagic = 0x4D43;
constexpr uint32_t ConnectData() {
    return uint32_t{kConnectMagic} << 16 | kCoreVersion;
}
constexpr bool OurConnect(uint32_t data) {
    return data == ConnectData();
}
enum class DisconnectReason : uint16_t {
    End = 0,
    Protocol = 1,
    Format = 2,
    Resync = 3,
    HostLoad = 4,
    Repeat = 5,
    GameStopped = 6,
    Crashed = 7,
    Dropped = 8,
    StoryEnd = 9,
};
constexpr uint32_t DisconnectData(DisconnectReason r) {
    return uint32_t(r) << 16 | kCoreVersion;
}
constexpr uint32_t ConnectDataOf(uint16_t protocol) {
    return uint32_t{kConnectMagic} << 16 | protocol;
}

constexpr uint16_t kFirstIntroProtocol = 174;
constexpr uint8_t kIntroMarker = 0xFF;
constexpr size_t kIntroHeader = 12;
constexpr size_t kIntroGameBytes = 3;
constexpr uint8_t kGameBeforeTheSplit = 1;
static_assert(kEnvelopeVersion != kIntroMarker, "an envelope's version byte never reads as the intro's marker");
static_assert(kCoreVersion >= kFirstIntroProtocol, "this release sends and reads the intro");

struct Intro {
    uint16_t protocol = 0;
    uint64_t buildId = 0;
    std::string release;
    uint8_t game = kGameBeforeTheSplit;
    uint16_t gameProtocol = 0;
};

constexpr bool IntroExpected(uint32_t connectData) {
    return connectData >> 16 == kConnectMagic && (connectData & 0xffff) >= kFirstIntroProtocol;
}

inline bool IsIntro(uint8_t const* data, size_t size) {
    return size >= 1 && data[0] == kIntroMarker;
}

inline std::vector<uint8_t> EncodeIntro(Intro const& in) {
    size_t const n = in.release.size() < 255 ? in.release.size() : 255;
    std::vector<uint8_t> out(kIntroHeader + n + kIntroGameBytes);
    out[0] = kIntroMarker;
    for (unsigned i = 0; i < 2; ++i) out[1 + i] = static_cast<uint8_t>(in.protocol >> (8 * i));
    for (unsigned i = 0; i < 8; ++i) out[3 + i] = static_cast<uint8_t>(in.buildId >> (8 * i));
    out[11] = static_cast<uint8_t>(n);
    for (size_t i = 0; i < n; ++i) out[kIntroHeader + i] = static_cast<uint8_t>(in.release[i]);
    out[kIntroHeader + n] = in.game;
    for (unsigned i = 0; i < 2; ++i) out[kIntroHeader + n + 1 + i] = static_cast<uint8_t>(in.gameProtocol >> (8 * i));
    return out;
}

inline bool DecodeIntro(uint8_t const* data, size_t size, Intro& out) {
    if (!IsIntro(data, size) || size < kIntroHeader || size < kIntroHeader + data[11]) return false;
    out.protocol = static_cast<uint16_t>(data[1] | data[2] << 8);
    out.buildId = 0;
    for (unsigned i = 0; i < 8; ++i) out.buildId |= uint64_t{data[3 + i]} << (8 * i);
    out.release.assign(reinterpret_cast<char const*>(data + kIntroHeader), data[11]);
    size_t const game = kIntroHeader + data[11];
    if (size >= game + kIntroGameBytes) {
        out.game = data[game];
        out.gameProtocol = static_cast<uint16_t>(data[game + 1] | data[game + 2] << 8);
    } else {
        out.game = kGameBeforeTheSplit, out.gameProtocol = out.protocol;
    }
    return true;
}

enum class IntroVerdict : uint8_t { Ours, OtherProtocol, OtherGame, OtherGameProtocol };
inline IntroVerdict CompareIntros(Intro const& theirs, Intro const& ours) {
    if (theirs.protocol != ours.protocol) return IntroVerdict::OtherProtocol;
    if (theirs.game != ours.game) return IntroVerdict::OtherGame;
    if (theirs.gameProtocol != ours.gameProtocol) return IntroVerdict::OtherGameProtocol;
    return IntroVerdict::Ours;
}

}
