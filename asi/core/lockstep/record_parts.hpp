// Copyright © 2026 Konstantin Köppe and Dominik König (Mellow Fellows) and contributors (see CONTRIBUTORS)
// SPDX-License-Identifier: LicenseRef-MellowFellows-Noncommercial-1.0
// See LICENSE.md.
#pragma once

#include <array>
#include <cstdint>
#include <cstdio>
#include <string>
#include <string_view>
#include <variant>
#include <vector>

#include "core/base/wire.hpp"

namespace mecoop::record {

using wire::PathHash;

inline uint32_t Fold(uint64_t h) {
    return static_cast<uint32_t>(h >> 32) ^ static_cast<uint32_t>(h);
}

inline uint64_t KeyIdentity(uint64_t makerPathHash, uint32_t pass, uint32_t n) {
    char bytes[16];
    for (int i = 0; i < 8; ++i) bytes[i] = static_cast<char>(makerPathHash >> (8 * i));
    for (int i = 0; i < 4; ++i) bytes[8 + i] = static_cast<char>(pass >> (8 * i)), bytes[12 + i] = static_cast<char>(n >> (8 * i));
    return PathHash(std::string_view(bytes, sizeof bytes));
}
inline uint64_t CopyIdentity(uint64_t counterFreePathHash, uint64_t keyIdentity) {
    char bytes[16];
    for (int i = 0; i < 8; ++i) bytes[i] = static_cast<char>(counterFreePathHash >> (8 * i)), bytes[8 + i] = static_cast<char>(keyIdentity >> (8 * i));
    return PathHash(std::string_view(bytes, sizeof bytes));
}
inline uint64_t MemberIdentity(uint8_t holderKind, uint64_t holderIdentity, std::string_view chain) {
    std::string bytes = "member ";
    bytes.append(chain);
    bytes.push_back(' ');
    bytes.push_back(static_cast<char>(holderKind));
    for (int i = 0; i < 8; ++i) bytes.push_back(static_cast<char>(holderIdentity >> (8 * i)));
    return PathHash(bytes);
}

enum class Dict : uint8_t { Level = 0, Op = 1, Actor = 2, Key = 3, Member = 4 };
constexpr unsigned kDictionaries = 5;
using LevelRef = uint32_t;
using OpRef = uint32_t;
using ActorRef = uint32_t;
using MemberRef = uint32_t;
using KeyRef = uint32_t;

struct LevelDef {
    std::string package;
};
enum class OpForm : uint8_t { Placed, Copy };
struct OpDef {
    OpForm form = OpForm::Placed;
    uint64_t pathHash = 0;
    LevelRef level = 0;
    KeyRef key = 0;
};
enum class ActorForm : uint8_t { Placed, Keyed };
struct ActorDef {
    ActorForm form = ActorForm::Placed;
    uint64_t pathHash = 0;
    LevelRef level = 0;
    KeyRef key = 0;
};
struct KeyDef {
    OpRef op = 0;
    uint32_t pass = 0;
    uint32_t n = 0;
};
struct MemberDef;
struct Dictionaries {
    std::vector<LevelDef> levels;
    std::vector<OpDef> ops;
    std::vector<ActorDef> actors;
    std::vector<KeyDef> keys;
    std::vector<MemberDef> members;
};
inline uint64_t OpHashIn(Dictionaries const& d, OpRef ref) {
    return ref && ref <= d.ops.size() ? d.ops[ref - 1].pathHash : 0;
}
inline uint64_t KeyIdentityIn(Dictionaries const& d, KeyRef ref) {
    if (!ref || ref > d.keys.size()) return 0;
    KeyDef const& k = d.keys[ref - 1];
    return KeyIdentity(OpHashIn(d, k.op), k.pass, k.n);
}
inline uint64_t OpIdentityIn(Dictionaries const& d, OpRef ref) {
    if (!ref || ref > d.ops.size()) return 0;
    OpDef const& op = d.ops[ref - 1];
    return op.form == OpForm::Copy && op.key ? CopyIdentity(op.pathHash, KeyIdentityIn(d, op.key)) : op.pathHash;
}

enum class ObjectKind : uint8_t { None, Synced, Actor, Object, Unnamed, Member, Player };
struct ObjectName {
    ObjectKind kind = ObjectKind::None;
    uint32_t ref = 0;
    uint64_t pathHash = 0;
    bool operator==(ObjectName const&) const = default;
};
struct MemberDef {
    ObjectName holder;
    std::string chain;
};

enum class ValueKind : uint8_t { Bool, Int, Float, String, Name, Object, ObjectList, Vector, StrRef, Unread, VectorList };
struct Value {
    ValueKind kind = ValueKind::Unread;
    uint32_t bits = 0;
    int32_t number = 0;
    std::string text;
    std::array<uint32_t, 3> vec{};
    std::vector<uint32_t> vecs;
    std::vector<ObjectName> objects;
};
struct VarValue {
    OpRef variable = 0;
    Value value;
};

enum : uint16_t {
    kLevelVisible = 0x1,
    kLevelLoaded = 0x2,
    kLevelLoadPending = 0x8,
    kLevelUnloadPending = 0x10,
    kLevelShouldBeLoaded = 0x200,
    kLevelShouldBeVisible = 0x400,
};

enum class Slot : uint8_t { Activated = 0, Update = 1, DeActivated = 2, Script = 3 };
struct Place {
    OpRef op = 0;
    Slot slot = Slot::Update;
    uint32_t call = 0;
    uint32_t queueCalls = 0;
};
struct Exact {
    bool after = false;
    uint32_t items = 0;
};

constexpr size_t kMaxPackage = 255;
constexpr size_t kMaxText = 0xFFFF;
constexpr size_t kMaxList = 0xFFFF;
constexpr size_t kMaxOutputs = 255;
constexpr size_t kMaxItems = 1u << 16;

MECOOP_WIRE_ENUM(OpForm, Placed, Copy)
MECOOP_WIRE_ENUM(ActorForm, Placed, Keyed)
MECOOP_WIRE_ENUM(ObjectKind, None, Player)
MECOOP_WIRE_ENUM(ValueKind, Bool, VectorList)
MECOOP_WIRE_ENUM(Slot, Activated, Script)

template <class IO> void Fields(IO& io, LevelDef& m) { io.Str(m.package, kMaxPackage, "package"); }
template <class IO> void Fields(IO& io, OpDef& m) {
    io.Enum(m.form, "form");
    io.U64(m.pathHash, "pathHash");
    if (m.form == OpForm::Placed) io.Ref(Dict::Level, m.level, "level");
    else io.Ref(Dict::Key, m.key, "key");
}
template <class IO> void Fields(IO& io, ActorDef& m) {
    io.Enum(m.form, "form");
    if (m.form == ActorForm::Placed) {
        io.U64(m.pathHash, "pathHash");
        io.Ref(Dict::Level, m.level, "level");
    } else {
        io.Ref(Dict::Key, m.key, "key");
    }
}
template <class IO> void Fields(IO& io, KeyDef& m) {
    io.Ref(Dict::Op, m.op, "op");
    io.U32(m.pass, "pass");
    io.Varint32(m.n, "n");
}

template <class IO> void Fields(IO& io, ObjectName& m) {
    io.Enum(m.kind, "kind");
    switch (m.kind) {
        case ObjectKind::Synced: io.U32(m.ref, "id"); break;
        case ObjectKind::Actor: io.Ref(Dict::Actor, m.ref, "actor"); break;
        case ObjectKind::Object:
            io.Ref(Dict::Member, m.ref, "path");
            io.U64(m.pathHash, "pathHash");
            break;
        case ObjectKind::Unnamed: io.U64(m.pathHash, "pathHash"); break;
        case ObjectKind::Member:
            io.Ref(Dict::Member, m.ref, "member");
            io.U64(m.pathHash, "pathHash");
            break;
        case ObjectKind::None:
        case ObjectKind::Player: break;
    }
}
template <class IO> void Fields(IO& io, MemberDef& m) {
    Fields(io, m.holder);
    io.Str(m.chain, kMaxText, "chain");
}

template <class IO> void Fields(IO& io, Value& m) {
    io.Enum(m.kind, "kind");
    switch (m.kind) {
        case ValueKind::Bool:
        case ValueKind::Int:
        case ValueKind::Float:
        case ValueKind::StrRef: io.U32(m.bits, "bits"); break;
        case ValueKind::String: io.Str(m.text, kMaxText, "text"); break;
        case ValueKind::Name:
            io.Str(m.text, kMaxText, "text");
            io.I32(m.number, "number");
            break;
        case ValueKind::Vector:
            for (uint32_t& b : m.vec) io.U32(b, "vec");
            break;
        case ValueKind::VectorList: io.Array(m.vecs, kMaxList, "vecs"); break;
        case ValueKind::ObjectList: io.Array(m.objects, kMaxList, "objects"); break;
        case ValueKind::Object:
        case ValueKind::Unread: {
            ObjectName o = m.objects.empty() ? ObjectName{} : m.objects.front();
            Fields(io, o);
            if constexpr (IO::kDecodes) {
                m.objects.clear();
                if (o.kind != ObjectKind::None) m.objects.push_back(o);
            }
            break;
        }
    }
}
template <class IO> void Fields(IO& io, VarValue& m) {
    io.Ref(Dict::Op, m.variable, "variable");
    Fields(io, m.value);
}

template <class IO> void Fields(IO& io, Place& m) {
    io.Ref(Dict::Op, m.op, "op");
    io.Enum(m.slot, "slot");
    io.Varint32(m.call, "call");
    io.Varint32(m.queueCalls, "queueCalls");
}
template <class IO> void Fields(IO& io, Exact& m) {
    io.Bool(m.after, "after");
    io.Varint32(m.items, "items");
}

}
