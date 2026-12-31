// Copyright © 2026 Konstantin Köppe and Dominik König (Mellow Fellows) and contributors (see CONTRIBUTORS)
// SPDX-License-Identifier: LicenseRef-MellowFellows-Noncommercial-1.0
// See LICENSE.md.
#pragma once

#include <type_traits>
#include <utility>

#include "core/lockstep/record_parts.hpp"
#include "game/record_items.hpp"

namespace mecoop::record {

struct Event {
    OpRef event = 0;
    ObjectName originator, instigator;
    bool allOutputs = true;
    std::vector<int32_t> outputs;
    bool pushTop = false;
    bool queues = false;
    std::vector<VarValue> vars;
    Exact exact{};
};
enum class PlotKind : uint8_t { Bool, Int, Float };
enum class Writer : uint8_t { Gap, KismetPlotOp, PlotVariable, OpCall, Load, Unknown };
struct Plot {
    PlotKind kind = PlotKind::Bool;
    int32_t index = 0;
    uint32_t raw = 0;
    bool evaluateAchievement = false;
    Writer writer = Writer::Unknown;
    uint32_t callerRva = 0;
    uint32_t callerFunctionRva = 0;
    Exact exact{};
    bool traced = false;
};
struct LevelState {
    LevelRef level = 0;
    uint16_t flags = 0;
    uint32_t generation = 0;
};
struct Levels {
    std::vector<LevelState> changed;
};
struct Trigger {
    ObjectName trigger;
    int32_t state = -1;
    Exact exact{};
};
struct Nested {
    std::vector<OpRef> sequences;
};
enum : uint8_t { kClockTimeSeconds = 1, kClockTimeDilation = 2 };
struct Clock {
    uint8_t has = 0;
    uint32_t timeSecondsBits = 0;
    uint32_t timeDilationBits = 0;
};
struct OutputBits {
    static constexpr unsigned kWidth = 128;
    uint64_t lo = 0, hi = 0;
    bool Test(unsigned i) const { return i < 64 ? ((lo >> i) & 1) != 0 : i < kWidth && ((hi >> (i - 64)) & 1) != 0; }
    void Set(unsigned i) {
        if (i < 64) lo |= 1ull << i;
        else if (i < kWidth) hi |= 1ull << (i - 64);
    }
    bool Any() const { return lo || hi; }
    OutputBits operator|(OutputBits const& o) const { return {lo | o.lo, hi | o.hi}; }
    friend bool operator==(OutputBits const&, OutputBits const&) = default;
};
inline std::string HexOf(OutputBits const& b) {
    char buf[40];
    if (b.hi) snprintf(buf, sizeof buf, "0x%llx%016llx", static_cast<unsigned long long>(b.hi), static_cast<unsigned long long>(b.lo));
    else snprintf(buf, sizeof buf, "0x%llx", static_cast<unsigned long long>(b.lo));
    return buf;
}

struct TimedEnd {
    OpRef op = 0;
    OutputBits outputs;
    std::vector<VarValue> vars;
};
struct Running {
    OpRef op = 0;
    OutputBits outputs;
    std::vector<VarValue> vars;
};
struct Preload {
    OpRef sequence = 0;
    OpRef op = 0;
    Exact exact{};
};
static_assert(static_cast<uint8_t>(DrawSource::NativeRand) == 0 && static_cast<uint8_t>(DrawSource::RandomInt) == 1 &&
              static_cast<uint8_t>(DrawSource::RandomFloat) == 2 && static_cast<uint8_t>(DrawSource::Seed) == 3 &&
              static_cast<uint8_t>(DrawSource::FindByTag) == 4);
static_assert(WireRange(DrawSource::NativeRand).lo == 0 && WireRange(DrawSource::NativeRand).hi + 1 == kDrawSources,
              "the game's DrawSource, its kDrawSources and its MECOOP_WIRE_ENUM end at different names");
struct Draw {
    DrawSource source = DrawSource::NativeRand;
    uint32_t siteRva = 0;
    OpRef variable = 0;
    uint32_t n = 0;
    uint32_t value = 0;
    Value answer;
};

struct Activation {
    OpRef op = 0;
    uint32_t inputs = 0;
    uint32_t varHash = 0;
    OutputBits outputs;
};
struct UpdateInput {
    OpRef op = 0;
    uint32_t inputs = 0;
};
struct End {
    OpRef op = 0;
    OutputBits outputs;
    uint32_t varHash = 0;
};
enum class EventKind : uint8_t { World, Replay, Internal };
struct Fired {
    OpRef event = 0;
    bool allOutputs = true;
    std::vector<int32_t> outputs;
    ObjectName instigator, originator;
    bool fromQueued = false;
    EventKind kind = EventKind::World;
    bool queues = false;
};
struct PlotWritten {
    PlotKind kind = PlotKind::Bool;
    int32_t index = 0;
    uint32_t raw = 0;
};
enum : uint16_t { kRequestLoaded = 1, kRequestVisible = 2 };
struct Request {
    LevelRef level = 0;
    uint16_t requested = 0;
};
struct Conversation {
    ObjectName conversation, owner, target;
    OpRef node = 0;
    bool activated = false;
};
struct Made {
    KeyRef key = 0;
    ObjectName made;
    std::string hostName;
};

enum : uint8_t { kMatineePlaying = 1, kMatineePaused = 2, kMatineeReverse = 4, kMatineeDry = 8 };
struct Matinee {
    OpRef op = 0;
    uint32_t positionBits = 0;
    uint8_t flags = 0;
    Exact exact{};
};

using Input = std::variant<Event, Plot, TimedEnd, Running, Draw, Preload, GameInput, Matinee, Trigger>;
struct Retouched {
    ObjectName trigger;
    int32_t state = -1;
};
struct Repeats {
    OpRef op = 0;
    uint32_t count = 0;
    uint64_t hash = 0;
};
using TraceItem = std::variant<Activation, UpdateInput, End, Fired, PlotWritten, Request, Conversation, Made, Retouched, Repeats>;
struct Placed {
    Place place;
    Input input;
};

struct SubPass {
    OpRef sequence = 0;
    uint32_t callerRva = 0;
    uint16_t ordinal = 0;
    uint32_t deltaBits = 0;
    std::vector<Placed> inputs;
    std::vector<TraceItem> trace;
};
struct Expect {
    TraceItem item;
};
struct Skip {
    bool on = false;
};
enum class TransitionKind : uint8_t { SelectReply, QueueReply, FinishSelectedReply, SkipNode, FinishEntryNode, End, Over, ForceReplies, NodeSkipped, SelectInterruption };
struct Transition {
    uint64_t conversation = 0;
    TransitionKind kind = TransitionKind::SelectReply;
    int32_t arg = -1;
    int32_t entry = -1;
    uint32_t result = 0;
    uint32_t inner = 0;
    uint32_t state = 0;
};
enum : uint32_t { kSkipRequested = 1, kSkipForceShowReplies = 2, kSkipProtectionDisabled = 4 };

enum class HeldUnit : uint8_t { Box, Screen, Menu };
struct UnitRuns {
    HeldUnit unit = HeldUnit::Box;
    uint32_t pass = 0;
    uint32_t opener = 0;
};

struct PurgedLevel {
    LevelRef level = 0;
};
struct Collect {
    bool fullPurge = false;
    uint32_t callerRva = 0;
    uint32_t collections = 1;
    std::vector<PurgedLevel> purged;
};

using GapItem = std::variant<Event, Plot, Levels, Trigger, Nested, Clock, SubPass, Expect, Skip, Transition, Preload, Matinee, Draw,
                             GameGapItem, UnitRuns, Collect>;
inline char const* GapItemName(GapItem const& g) {
    static char const* const names[] = {"Event", "Plot", "Levels",  "Trigger", "Nested", "Clock", "SubPass", "Expect",   "Skip",
                                        "Transition", "Preload", "Matinee", "Draw", "(the game's)", "UnitRuns", "Collect"};
    static_assert(std::size(names) == std::variant_size_v<GapItem>);
    if (auto const* game = std::get_if<GameGapItem>(&g)) return GameItemName(*game);
    return g.index() < std::size(names) ? names[g.index()] : "?";
}

enum : uint8_t { kHasGameTime = 1, kHasTimeSeconds = 2, kHasGapCount = 4, kHasItems = 8 };
struct PassHeader {
    uint32_t pass = 0;
    uint32_t deltaBits = 0;
    uint8_t flags = 0;
    uint32_t gameTimeBits = 0;
    uint32_t timeSecondsBits = 0;
    uint32_t gapCount = 0;
};
struct Record {
    uint32_t kismetWorld = 0;
    uint8_t d30World = 0;
    PassHeader header;
    std::vector<GapItem> gap;
    std::vector<Placed> inputs;
    std::vector<TraceItem> trace;
    uint64_t queueHash = 0;
};

inline void AppendU8(std::string& out, uint8_t v) {
    out.push_back(static_cast<char>(v));
}
inline void AppendU32(std::string& out, uint32_t v) {
    for (int i = 0; i < 4; ++i) out.push_back(static_cast<char>(v >> (8 * i)));
}
inline void AppendU64(std::string& out, uint64_t v) {
    for (int i = 0; i < 8; ++i) out.push_back(static_cast<char>(v >> (8 * i)));
}
inline void AppendVarint(std::string& out, uint64_t v) {
    do {
        uint8_t b = v & 0x7f;
        v >>= 7;
        out.push_back(static_cast<char>(v ? b | 0x80 : b));
    } while (v);
}
inline void AppendString(std::string& out, std::string_view s) {
    AppendVarint(out, s.size());
    out.append(s.data(), s.size());
}

inline void AppendObject(std::string& out, ObjectName const& o) {
    AppendU8(out, static_cast<uint8_t>(o.kind));
    if (o.kind == ObjectKind::Synced) AppendU32(out, o.ref);
    else if (o.kind != ObjectKind::None && o.kind != ObjectKind::Player) AppendU64(out, o.pathHash);
}

inline void AppendValue(std::string& out, Value const& v) {
    AppendU8(out, static_cast<uint8_t>(v.kind));
    switch (v.kind) {
        case ValueKind::Bool:
        case ValueKind::Int:
        case ValueKind::Float:
        case ValueKind::StrRef: AppendU32(out, v.bits); break;
        case ValueKind::String: AppendString(out, v.text); break;
        case ValueKind::Name:
            AppendString(out, v.text);
            AppendU32(out, static_cast<uint32_t>(v.number));
            break;
        case ValueKind::Object:
        case ValueKind::Unread: AppendObject(out, v.objects.empty() ? ObjectName{} : v.objects.front()); break;
        case ValueKind::ObjectList:
            AppendVarint(out, v.objects.size());
            for (ObjectName const& o : v.objects) AppendObject(out, o);
            break;
        case ValueKind::Vector:
            for (uint32_t b : v.vec) AppendU32(out, b);
            break;
        case ValueKind::VectorList:
            AppendVarint(out, v.vecs.size());
            for (uint32_t b : v.vecs) AppendU32(out, b);
            break;
    }
}

inline uint32_t VariableHash(std::string_view encodings) {
    return Fold(PathHash(encodings));
}

template <class T> inline constexpr bool kIsVariant = false;
template <class... T> inline constexpr bool kIsVariant<std::variant<T...>> = true;

template <class... V> struct Joined;
template <class... T> struct Joined<std::variant<T...>> {
    using type = std::variant<T...>;
};
template <class... A, class... B, class... Rest> struct Joined<std::variant<A...>, std::variant<B...>, Rest...> {
    using type = typename Joined<std::variant<A..., B...>, Rest...>::type;
};
template <class T> struct AsVariant {
    using type = std::variant<T>;
};
template <class... T> struct AsVariant<std::variant<T...>> {
    using type = std::variant<T...>;
};
template <class V> struct FlatOf;
template <class... T> struct FlatOf<std::variant<T...>> {
    using type = typename Joined<typename AsVariant<T>::type...>::type;
};
template <class V> using Flat = typename FlatOf<V>::type;

template <class T, class V> inline constexpr bool kHolds = false;
template <class T, class... A> inline constexpr bool kHolds<T, std::variant<A...>> = (std::is_same_v<T, A> || ...);

template <class F, class V> decltype(auto) Visit(F&& f, V&& v) {
    return std::visit(
        [&](auto&& x) -> decltype(auto) {
            if constexpr (kIsVariant<std::decay_t<decltype(x)>>) return std::visit(f, x);
            else return f(x);
        },
        v);
}
template <class T, class V> auto* GetIf(V* v) {
    using Item = std::remove_const_t<V>;
    using Found = std::conditional_t<std::is_const_v<V>, T const, T>;
    if constexpr (kHolds<T, Item>) {
        return std::get_if<T>(v);
    } else {
        static_assert(kHolds<T, Flat<Item>>, "no item of this kind");
        return std::visit(
            [](auto& x) -> Found* {
                using X = std::decay_t<decltype(x)>;
                if constexpr (kIsVariant<X>) {
                    if constexpr (kHolds<T, X>) return std::get_if<T>(&x);
                }
                return nullptr;
            },
            *v);
    }
}
template <class T, class V> bool Holds(V const& v) { return GetIf<T>(&v) != nullptr; }
template <class T, class V> T& Emplace(V& v) {
    static_assert(kHolds<T, Flat<V>>, "no item of this kind");
    T* made = nullptr;
    [&]<size_t... I>(std::index_sequence<I...>) {
        (void)([&] {
            using X = std::variant_alternative_t<I, V>;
            if constexpr (std::is_same_v<X, T>) {
                made = &v.template emplace<I>();
            } else if constexpr (kIsVariant<X>) {
                if constexpr (kHolds<T, X>) made = &v.template emplace<I>().template emplace<T>();
            }
            return made != nullptr;
        }() || ...);
    }(std::make_index_sequence<std::variant_size_v<V>>{});
    return *made;
}

MECOOP_WIRE_ENUM(PlotKind, Bool, Float)
MECOOP_WIRE_ENUM(Writer, Gap, Unknown)
MECOOP_WIRE_ENUM(EventKind, World, Internal)
constexpr ::mecoop::wire::EnumBounds WireRange(TransitionKind) {
    return {static_cast<uint8_t>(TransitionKind::SelectReply), kTransitionKinds - 1};
}
MECOOP_WIRE_ENUM(HeldUnit, Box, Menu)

template <class IO> void Fields(IO& io, Event& m) {
    io.Ref(Dict::Op, m.event, "event");
    Fields(io, m.originator);
    Fields(io, m.instigator);
    io.Bool(m.allOutputs, "allOutputs");
    if (!m.allOutputs) io.Array(m.outputs, kMaxOutputs, "outputs");
    io.Bool(m.pushTop, "pushTop");
    io.Bool(m.queues, "queues");
    io.Array(m.vars, kMaxList, "vars");
    Fields(io, m.exact);
}
template <class IO> void Fields(IO& io, Plot& m) {
    io.Enum(m.kind, "kind");
    io.I32(m.index, "index");
    io.U32(m.raw, "raw");
    io.Bool(m.evaluateAchievement, "evaluateAchievement");
    io.Enum(m.writer, "writer");
    Fields(io, m.exact);
    io.Bool(m.traced, "traced");
}
template <class IO> void Fields(IO& io, OutputBits& m) {
    io.Varint(m.lo, "outputsLo");
    io.Varint(m.hi, "outputsHi");
}
template <class IO> void Fields(IO& io, TimedEnd& m) {
    io.Ref(Dict::Op, m.op, "op");
    Fields(io, m.outputs);
    io.Array(m.vars, kMaxList, "vars");
}
template <class IO> void Fields(IO& io, Running& m) {
    io.Ref(Dict::Op, m.op, "op");
    Fields(io, m.outputs);
    io.Array(m.vars, kMaxList, "vars");
}
template <class IO> void Fields(IO& io, Preload& m) {
    io.Ref(Dict::Op, m.sequence, "sequence");
    io.Ref(Dict::Op, m.op, "op");
    Fields(io, m.exact);
}
template <class IO> void Fields(IO& io, Draw& m) {
    io.Enum(m.source, "source");
    if (m.source == DrawSource::NativeRand || GameDrawHasSite(m.source)) io.U32(m.siteRva, "siteRva");
    if (m.source == DrawSource::RandomInt || m.source == DrawSource::RandomFloat || m.source == DrawSource::FindByTag)
        io.Ref(Dict::Op, m.variable, "variable");
    io.Varint32(m.n, "n");
    if (m.source == DrawSource::FindByTag) Fields(io, m.answer);
    else io.U32(m.value, "value");
    if (GameDrawHasAnswer(m.source)) Fields(io, m.answer);
}

template <class IO> void Fields(IO& io, Activation& m) {
    io.Ref(Dict::Op, m.op, "op");
    io.U32(m.inputs, "inputs");
    io.U32(m.varHash, "varHash");
    Fields(io, m.outputs);
}
template <class IO> void Fields(IO& io, Repeats& m) {
    io.Ref(Dict::Op, m.op, "op");
    io.Varint32(m.count, "count");
    io.U64(m.hash, "hash");
}
template <class IO> void Fields(IO& io, UpdateInput& m) {
    io.Ref(Dict::Op, m.op, "op");
    io.U32(m.inputs, "inputs");
}
template <class IO> void Fields(IO& io, End& m) {
    io.Ref(Dict::Op, m.op, "op");
    Fields(io, m.outputs);
    io.U32(m.varHash, "varHash");
}
template <class IO> void Fields(IO& io, Fired& m) {
    io.Ref(Dict::Op, m.event, "event");
    io.Bool(m.allOutputs, "allOutputs");
    if (!m.allOutputs) io.Array(m.outputs, kMaxOutputs, "outputs");
    Fields(io, m.instigator);
    Fields(io, m.originator);
    io.Bool(m.fromQueued, "fromQueued");
    io.Enum(m.kind, "kind");
    io.Bool(m.queues, "queues");
}
template <class IO> void Fields(IO& io, PlotWritten& m) {
    io.Enum(m.kind, "kind");
    io.I32(m.index, "index");
    io.U32(m.raw, "raw");
}
template <class IO> void Fields(IO& io, Request& m) {
    io.Ref(Dict::Level, m.level, "level");
    io.U16(m.requested, "requested");
}
template <class IO> void Fields(IO& io, Conversation& m) {
    Fields(io, m.conversation);
    Fields(io, m.owner);
    Fields(io, m.target);
    io.Ref(Dict::Op, m.node, "node");
    io.Bool(m.activated, "activated");
}
template <class IO> void Fields(IO& io, Retouched& m) {
    Fields(io, m.trigger);
    io.I32(m.state, "state");
}
template <class IO> void Fields(IO& io, Made& m) {
    io.Ref(Dict::Key, m.key, "key");
    Fields(io, m.made);
    io.Str(m.hostName, kMaxText, "hostName");
}

template <class IO> void Fields(IO& io, LevelState& m) {
    io.Ref(Dict::Level, m.level, "level");
    io.U16(m.flags, "flags");
    io.Varint32(m.generation, "generation");
}
template <class IO> void Fields(IO& io, Levels& m) { io.Array(m.changed, kMaxList, "changed"); }
template <class IO> void Fields(IO& io, Trigger& m) {
    Fields(io, m.trigger);
    io.I32(m.state, "state");
    Fields(io, m.exact);
}
template <class IO> void Fields(IO& io, Skip& m) { io.Bool(m.on, "on"); }
template <class IO> void Fields(IO& io, PurgedLevel& m) { io.Ref(Dict::Level, m.level, "level"); }
template <class IO> void Fields(IO& io, Collect& m) {
    io.Bool(m.fullPurge, "fullPurge");
    io.U32(m.callerRva, "callerRva");
    io.U32(m.collections, "collections");
    io.Array(m.purged, kMaxList, "purged");
}
template <class IO> void Fields(IO& io, UnitRuns& m) {
    io.Enum(m.unit, "unit");
    io.U32(m.pass, "pass");
    if (m.unit == HeldUnit::Menu) io.U32(m.opener, "opener");
}
template <class IO> void Fields(IO& io, Matinee& m) {
    io.Ref(Dict::Op, m.op, "op");
    io.U32(m.positionBits, "positionBits");
    io.U8(m.flags, "flags");
    Fields(io, m.exact);
}
template <class IO> void Fields(IO& io, Transition& m) {
    io.U64(m.conversation, "conversation");
    io.Enum(m.kind, "kind");
    io.I32(m.arg, "arg");
    io.I32(m.entry, "entry");
    io.U32(m.result, "result");
    io.U32(m.inner, "inner");
    io.U32(m.state, "state");
}
template <class IO> void Fields(IO& io, Nested& m) {
    size_t n = m.sequences.size();
    io.Count(n, kMaxList, 1, "sequences");
    if constexpr (IO::kDecodes) m.sequences.assign(n, 0);
    for (OpRef& s : m.sequences) io.Ref(Dict::Op, s, "sequences");
}
template <class IO> void Fields(IO& io, Clock& m) {
    io.Flags(m.has, kClockTimeSeconds | kClockTimeDilation, "has");
    if (m.has & kClockTimeSeconds) io.U32(m.timeSecondsBits, "timeSeconds");
    if (m.has & kClockTimeDilation) io.SpeedBits(m.timeDilationBits, "timeDilation");
}

}
