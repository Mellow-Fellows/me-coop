// Copyright © 2026 Konstantin Köppe and Dominik König (Mellow Fellows) and contributors (see CONTRIBUTORS)
// SPDX-License-Identifier: LicenseRef-MellowFellows-Noncommercial-1.0
// See LICENSE.md.
#pragma once

#include <bit>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <span>
#include <string>
#include <string_view>
#include <type_traits>
#include <vector>

namespace mecoop::wire {

enum class Fail : uint8_t {
    None = 0,
    PastEnd,
    LeftOver,
    BadBool,
    BadEnum,
    BadFlags,
    BadVarint,
    OverMax,
    OverRemaining,
    BadRef,
    OverCapacity,
    BadKind,
    BadValue,
};

inline char const* FailText(Fail f) {
    switch (f) {
        case Fail::None: return "no failure";
        case Fail::PastEnd: return "a read past the end";
        case Fail::LeftOver: return "bytes left over after the last field";
        case Fail::BadBool: return "a bool not 0 or 1";
        case Fail::BadEnum: return "an enum value out of its range";
        case Fail::BadFlags: return "an undefined flag bit";
        case Fail::BadVarint: return "a malformed varint";
        case Fail::OverMax: return "a length or count over its maximum";
        case Fail::OverRemaining: return "a length or count over what is left";
        case Fail::BadRef: return "a reference past the dictionary";
        case Fail::OverCapacity: return "over the packet's budget";
        case Fail::BadKind: return "an item kind not allowed there";
        case Fail::BadValue: return "a number the field can't have";
    }
    return "an unknown failure";
}

constexpr bool IsSpeed(uint32_t bits) { return bits != 0 && bits < 0x7F800000u; }

struct Failure {
    Fail cause = Fail::None;
    char const* field = "";
    size_t offset = 0;
    unsigned item = 0;
};

class Writer;
class Reader;

class RefEncoder {
public:
    virtual ~RefEncoder() = default;
    virtual void Ref(Writer& w, uint8_t dictionary, uint32_t ref, char const* field) = 0;
    virtual void World(Writer& w, uint8_t world) = 0;
};
class RefDecoder {
public:
    virtual ~RefDecoder() = default;
    virtual void Ref(Reader& r, uint8_t dictionary, uint32_t& ref, char const* field) = 0;
    virtual void World(Reader& r, uint8_t world) = 0;
};

struct EnumBounds {
    uint8_t lo, hi;
};
#define MECOOP_WIRE_ENUM(E, first, last)                                                    \
    constexpr ::mecoop::wire::EnumBounds WireRange(E) {                                     \
        return {static_cast<uint8_t>(E::first), static_cast<uint8_t>(E::last)};             \
    }

constexpr size_t kNoCapacity = SIZE_MAX;

constexpr uint64_t PathHash(std::string_view path) {
    uint64_t h = 0xcbf29ce484222325ull;
    for (char c : path) h = (h ^ static_cast<uint8_t>(c)) * 0x100000001b3ull;
    return h;
}

constexpr size_t VarintSize(uint64_t v) {
    size_t n = 1;
    while (v >>= 7) ++n;
    return n;
}

template <class IO, class T>
void Element(IO& io, T& v, char const* field) {
    if constexpr (std::is_same_v<T, float>) io.F32(v, field);
    else if constexpr (std::is_same_v<T, bool>) io.Bool(v, field);
    else if constexpr (std::is_enum_v<T>) io.Enum(v, field);
    else if constexpr (std::is_same_v<T, uint8_t>) io.U8(v, field);
    else if constexpr (std::is_same_v<T, uint16_t>) io.U16(v, field);
    else if constexpr (std::is_same_v<T, uint32_t>) io.U32(v, field);
    else if constexpr (std::is_same_v<T, uint64_t>) io.U64(v, field);
    else if constexpr (std::is_same_v<T, int8_t>) io.I8(v, field);
    else if constexpr (std::is_same_v<T, int16_t>) io.I16(v, field);
    else if constexpr (std::is_same_v<T, int32_t>) io.I32(v, field);
    else {
        static_assert(std::is_class_v<T>, "an array element is a number, a bool, a wire enum or a struct with Fields");
        Fields(io, v);
    }
}

class Sizer {
public:
    static constexpr bool kDecodes = false;
    size_t size() const { return n_; }
    void Varint32(uint32_t const& v, char const*) { n_ += VarintSize(v); }
    template <class D>
    void Ref(D, uint32_t const& v, char const*) {
        n_ += VarintSize(v);
    }
    void Flags(uint8_t const&, uint8_t, char const*) { n_ += 1; }
    void Flags16(uint16_t const&, uint16_t, char const*) { n_ += 2; }
    void World(uint8_t const&, char const*) { n_ += 1; }
    void Count(size_t const& n, size_t, size_t, char const*) { n_ += VarintSize(n); }
    void Kind(uint8_t const&, std::span<uint8_t const>, char const*) { n_ += 1; }
    template <class F>
    void Framed(F&& body, char const*) {
        Sizer inner;
        body(inner);
        n_ += VarintSize(inner.size()) + inner.size();
    }
    void U8(uint8_t const&, char const*) { n_ += 1; }
    void U16(uint16_t const&, char const*) { n_ += 2; }
    void U32(uint32_t const&, char const*) { n_ += 4; }
    void U64(uint64_t const&, char const*) { n_ += 8; }
    void I8(int8_t const&, char const*) { n_ += 1; }
    void I16(int16_t const&, char const*) { n_ += 2; }
    void I32(int32_t const&, char const*) { n_ += 4; }
    void F32(float const&, char const*) { n_ += 4; }
    void SpeedBits(uint32_t const&, char const*) { n_ += 4; }
    void Finite(float const&, char const*) { n_ += 4; }
    void Bool(bool const&, char const*) { n_ += 1; }
    template <class E>
    void Enum(E const&, char const*) {
        static_assert(std::is_enum_v<E> && sizeof(E) == 1, "a wire enum is one byte");
        n_ += 1;
    }
    void Varint(uint64_t const& v, char const*) { n_ += VarintSize(v); }
    void Str(std::string const& s, size_t, char const*) { n_ += VarintSize(s.size()) + s.size(); }
    template <size_t N>
    void Bytes(uint8_t const (&)[N], char const*) {
        n_ += N;
    }
    void Blob(std::vector<uint8_t> const& b, size_t, char const*) { n_ += VarintSize(b.size()) + b.size(); }
    template <class T>
    void Array(std::vector<T> const& v, size_t, char const* field) {
        n_ += VarintSize(v.size());
        for (T const& e : v) Element(*this, const_cast<T&>(e), field);
    }

private:
    size_t n_ = 0;
};

template <class T>
size_t MinWireSize() {
    if constexpr (std::is_arithmetic_v<T> || std::is_enum_v<T>) {
        return sizeof(T);
    } else {
        static size_t const n = [] {
            Sizer s;
            T t{};
            Fields(s, t);
            return s.size();
        }();
        return n;
    }
}

class Writer {
public:
    static constexpr bool kDecodes = false;
    explicit Writer(size_t capacity = kNoCapacity) : capacity_(capacity) {}

    bool ok() const { return failure_.cause == Fail::None; }
    Failure const& failure() const { return failure_; }
    std::vector<uint8_t>& bytes() { return out_; }
    size_t size() const { return out_.size(); }
    void reserve(size_t n) { out_.reserve(n < capacity_ ? n : capacity_); }
    void SetRefs(RefEncoder* refs) { refs_ = refs; }
    void Reject(Fail cause, char const* f) { Fault(cause, f); }

    void Varint32(uint32_t const& v, char const* f) { Varint(v, f); }
    template <class D>
    void Ref(D dictionary, uint32_t const& v, char const* f) {
        if (!refs_) return Varint32(v, f);
        if (ok()) refs_->Ref(*this, static_cast<uint8_t>(dictionary), v, f);
    }
    void Flags(uint8_t const& v, uint8_t defined, char const* f) {
        if (v & ~defined) return Fault(Fail::BadFlags, f);
        PutLE(v, f);
    }
    void Flags16(uint16_t const& v, uint16_t defined, char const* f) {
        if (v & ~defined) return Fault(Fail::BadFlags, f);
        PutLE(v, f);
    }
    void World(uint8_t const& v, char const* f) {
        PutLE(v, f);
        if (refs_ && ok()) refs_->World(*this, v);
    }
    void Count(size_t const& n, size_t max, size_t, char const* f) {
        if (!ok()) return;
        if (n > max) return Fault(Fail::OverMax, f);
        Varint(n, f);
    }
    void Kind(uint8_t const& id, std::span<uint8_t const> allowed, char const* f) {
        ++items_;
        for (uint8_t a : allowed)
            if (a == id) return PutLE(id, f);
        Fault(Fail::BadKind, f);
    }
    template <class F>
    void Framed(F&& body, char const* f) {
        if (!ok()) return;
        Writer inner(capacity_ == kNoCapacity ? kNoCapacity : capacity_ - out_.size());
        inner.refs_ = refs_;
        body(inner);
        if (!inner.ok()) {
            failure_ = inner.failure_;
            failure_.offset += out_.size();
            failure_.item = items_;
            return;
        }
        Varint(inner.size(), f);
        Raw(inner.out_.data(), inner.out_.size(), f);
    }

    void U8(uint8_t const& v, char const* f) { PutLE(v, f); }
    void U16(uint16_t const& v, char const* f) { PutLE(v, f); }
    void U32(uint32_t const& v, char const* f) { PutLE(v, f); }
    void U64(uint64_t const& v, char const* f) { PutLE(v, f); }
    void I8(int8_t const& v, char const* f) { PutLE(v, f); }
    void I16(int16_t const& v, char const* f) { PutLE(v, f); }
    void I32(int32_t const& v, char const* f) { PutLE(v, f); }
    void F32(float const& v, char const* f) { PutLE(std::bit_cast<uint32_t>(v), f); }
    void SpeedBits(uint32_t const& v, char const* f) { PutLE(v, f); }
    void Finite(float const& v, char const* f) { F32(v, f); }
    void Bool(bool const& v, char const* f) { PutLE(static_cast<uint8_t>(v ? 1 : 0), f); }
    template <class E>
    void Enum(E const& v, char const* f) {
        static_assert(std::is_enum_v<E> && sizeof(E) == 1, "a wire enum is one byte");
        constexpr EnumBounds range = WireRange(E{});
        uint8_t b = static_cast<uint8_t>(v);
        if (b < range.lo || b > range.hi) return Fault(Fail::BadEnum, f);
        PutLE(b, f);
    }
    void Varint(uint64_t const& v, char const* f) {
        uint8_t b[10];
        size_t n = 0;
        uint64_t x = v;
        do {
            uint8_t byte = static_cast<uint8_t>(x & 0x7f);
            x >>= 7;
            if (x) byte |= 0x80;
            b[n++] = byte;
        } while (x);
        Raw(b, n, f);
    }
    void Str(std::string const& s, size_t max, char const* f) {
        if (!ok()) return;
        if (s.size() > max) return Fault(Fail::OverMax, f);
        Varint(s.size(), f);
        Raw(reinterpret_cast<uint8_t const*>(s.data()), s.size(), f);
    }
    template <size_t N>
    void Bytes(uint8_t const (&b)[N], char const* f) {
        Raw(b, N, f);
    }
    void Blob(std::vector<uint8_t> const& b, size_t max, char const* f) {
        if (!ok()) return;
        if (b.size() > max) return Fault(Fail::OverMax, f);
        Varint(b.size(), f);
        Raw(b.data(), b.size(), f);
    }
    template <class T>
    void Array(std::vector<T> const& v, size_t max, char const* f) {
        if (!ok()) return;
        if (v.size() > max) return Fault(Fail::OverMax, f);
        Varint(v.size(), f);
        for (T const& e : v) Element(*this, const_cast<T&>(e), f);
    }
    void Raw(uint8_t const* p, size_t n, char const* f) {
        if (!ok()) return;
        if (n > capacity_ || out_.size() > capacity_ - n) return Fault(Fail::OverCapacity, f);
        if (n) out_.insert(out_.end(), p, p + n);
    }

private:
    template <class T>
    void PutLE(T v, char const* f) {
        using U = std::make_unsigned_t<T>;
        U u = static_cast<U>(v);
        uint8_t b[sizeof(T)];
        for (size_t i = 0; i < sizeof(T); ++i) b[i] = static_cast<uint8_t>(static_cast<uint64_t>(u) >> (8 * i));
        Raw(b, sizeof b, f);
    }
    void Fault(Fail cause, char const* f) {
        if (ok()) failure_ = {cause, f, out_.size(), items_};
    }

    std::vector<uint8_t> out_;
    size_t capacity_;
    unsigned items_ = 0;
    Failure failure_;
    RefEncoder* refs_ = nullptr;
};

class Reader {
public:
    static constexpr bool kDecodes = true;
    Reader(uint8_t const* data, size_t size) : data_(data), size_(size) {}

    bool ok() const { return failure_.cause == Fail::None; }
    Failure const& failure() const { return failure_; }
    size_t offset() const { return pos_; }
    size_t remaining() const { return size_ - pos_; }
    bool Finish() {
        if (ok() && pos_ != size_) failure_ = {Fail::LeftOver, "(end)", pos_};
        return ok();
    }
    void SetRefs(RefDecoder* refs) { refs_ = refs; }
    void Reject(Fail cause, char const* f, size_t at) { Fault(cause, f, at); }

    void Varint32(uint32_t& v, char const* f) {
        size_t at = pos_;
        uint64_t x = 0;
        Varint(x, f);
        if (ok() && x > UINT32_MAX) Fault(Fail::BadVarint, f, at);
        v = ok() ? static_cast<uint32_t>(x) : 0;
    }
    template <class D>
    void Ref(D dictionary, uint32_t& v, char const* f) {
        if (!refs_) return Varint32(v, f);
        v = 0;
        if (ok()) refs_->Ref(*this, static_cast<uint8_t>(dictionary), v, f);
    }
    void Flags(uint8_t& v, uint8_t defined, char const* f) {
        size_t at = pos_;
        GetLE(v, f);
        if (ok() && (v & ~defined)) Fault(Fail::BadFlags, f, at);
        if (!ok()) v = 0;
    }
    void Flags16(uint16_t& v, uint16_t defined, char const* f) {
        size_t at = pos_;
        GetLE(v, f);
        if (ok() && (v & ~defined)) Fault(Fail::BadFlags, f, at);
        if (!ok()) v = 0;
    }
    void World(uint8_t& v, char const* f) {
        GetLE(v, f);
        if (refs_ && ok()) refs_->World(*this, v);
    }
    void Count(size_t& n, size_t max, size_t each, char const* f) { n = Length(max, each, f); }
    void Kind(uint8_t& id, std::span<uint8_t const> allowed, char const* f) {
        size_t at = pos_;
        GetLE(id, f);
        if (!ok()) return;
        for (uint8_t a : allowed)
            if (a == id) return;
        Fault(Fail::BadKind, f, at);
        id = 0;
    }
    template <class F>
    void Framed(F&& body, char const* f) {
        size_t n = Length(SIZE_MAX, 1, f);
        if (!ok()) return;
        Reader inner(data_ + pos_, n);
        inner.refs_ = refs_;
        body(inner);
        inner.Finish();
        if (!inner.ok()) {
            failure_ = inner.failure_;
            failure_.offset += pos_;
            return;
        }
        pos_ += n;
    }

    void U8(uint8_t& v, char const* f) { GetLE(v, f); }
    void U16(uint16_t& v, char const* f) { GetLE(v, f); }
    void U32(uint32_t& v, char const* f) { GetLE(v, f); }
    void U64(uint64_t& v, char const* f) { GetLE(v, f); }
    void I8(int8_t& v, char const* f) { GetLE(v, f); }
    void I16(int16_t& v, char const* f) { GetLE(v, f); }
    void I32(int32_t& v, char const* f) { GetLE(v, f); }
    void F32(float& v, char const* f) {
        uint32_t bits = 0;
        GetLE(bits, f);
        v = std::bit_cast<float>(bits);
    }
    void Finite(float& v, char const* f) {
        size_t const at = pos_;
        F32(v, f);
        if (ok() && !std::isfinite(v)) Fault(Fail::BadValue, f, at), v = 0;
    }
    void SpeedBits(uint32_t& v, char const* f) {
        size_t const at = pos_;
        GetLE(v, f);
        if (ok() && !IsSpeed(v)) Fault(Fail::BadValue, f, at);
    }
    void Bool(bool& v, char const* f) {
        size_t at = pos_;
        uint8_t b = 0;
        GetLE(b, f);
        if (b > 1) Fault(Fail::BadBool, f, at), b = 0;
        v = b != 0;
    }
    template <class E>
    void Enum(E& v, char const* f) {
        static_assert(std::is_enum_v<E> && sizeof(E) == 1, "a wire enum is one byte");
        constexpr EnumBounds range = WireRange(E{});
        size_t at = pos_;
        uint8_t b = 0;
        GetLE(b, f);
        if (ok() && (b < range.lo || b > range.hi)) Fault(Fail::BadEnum, f, at);
        v = ok() ? static_cast<E>(b) : E{};
    }
    void Varint(uint64_t& v, char const* f) {
        v = 0;
        if (!ok()) return;
        size_t at = pos_;
        uint64_t x = 0;
        for (unsigned i = 0;; ++i) {
            if (pos_ >= size_) return Fault(Fail::PastEnd, f, at);
            uint8_t b = data_[pos_++];
            if (i == 9 && b > 1) return Fault(Fail::BadVarint, f, at);
            x |= static_cast<uint64_t>(b & 0x7f) << (7 * i);
            if (!(b & 0x80)) {
                if (i > 0 && b == 0) return Fault(Fail::BadVarint, f, at);
                v = x;
                return;
            }
        }
    }
    void Str(std::string& s, size_t max, char const* f) {
        s.clear();
        size_t n = Length(max, 1, f);
        if (!ok()) return;
        s.assign(reinterpret_cast<char const*>(data_ + pos_), n);
        pos_ += n;
    }
    template <size_t N>
    void Bytes(uint8_t (&b)[N], char const* f) {
        if (!Need(N, f)) return void(memset(b, 0, N));
        memcpy(b, data_ + pos_, N);
        pos_ += N;
    }
    void Blob(std::vector<uint8_t>& b, size_t max, char const* f) {
        b.clear();
        size_t n = Length(max, 1, f);
        if (!ok()) return;
        b.assign(data_ + pos_, data_ + pos_ + n);
        pos_ += n;
    }
    template <class T>
    void Array(std::vector<T>& v, size_t max, char const* f) {
        v.clear();
        size_t n = Length(max, MinWireSize<T>(), f);
        if (!ok()) return;
        v.assign(n, T{});
        for (T& e : v) Element(*this, e, f);
    }

private:
    template <class T>
    void GetLE(T& v, char const* f) {
        using U = std::make_unsigned_t<T>;
        if (!Need(sizeof(T), f)) return void(v = T{});
        uint64_t u = 0;
        for (size_t i = 0; i < sizeof(T); ++i) u |= static_cast<uint64_t>(data_[pos_ + i]) << (8 * i);
        pos_ += sizeof(T);
        v = static_cast<T>(static_cast<U>(u));
    }
    bool Need(size_t n, char const* f) {
        if (!ok()) return false;
        if (n > size_ - pos_) return Fault(Fail::PastEnd, f, pos_), false;
        return true;
    }
    size_t Length(size_t max, size_t each, char const* f) {
        size_t at = pos_;
        uint64_t n = 0;
        Varint(n, f);
        if (!ok()) return 0;
        if (n > max) return Fault(Fail::OverMax, f, at), 0;
        if (each && n > (size_ - pos_) / each) return Fault(Fail::OverRemaining, f, at), 0;
        return static_cast<size_t>(n);
    }
    void Fault(Fail cause, char const* f, size_t at) {
        if (ok()) failure_ = {cause, f, at};
    }

    uint8_t const* data_;
    size_t size_;
    size_t pos_ = 0;
    Failure failure_;
    RefDecoder* refs_ = nullptr;
};

}
