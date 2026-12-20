// Copyright © 2026 Konstantin Köppe and Dominik König (Mellow Fellows) and contributors (see CONTRIBUTORS)
// SPDX-License-Identifier: LicenseRef-MellowFellows-Noncommercial-1.0
// See LICENSE.md.
#include "joincode.hpp"

#include <cstdio>

namespace joincode {
namespace {

constexpr char kAlphabet[] = "0123456789ABCDEFGHJKMNPQRSTVWXYZ";

uint32_t Crc32(uint8_t const* p, size_t n) {
    uint32_t c = 0xFFFFFFFFu;
    for (size_t i = 0; i < n; ++i) {
        c ^= p[i];
        for (int k = 0; k < 8; ++k) c = c & 1 ? (c >> 1) ^ 0xEDB88320u : c >> 1;
    }
    return ~c;
}

int Value(char ch) {
    if (ch == '-' || ch == ' ' || ch == '\t' || ch == '\r' || ch == '\n') return -2;
    if (ch >= 'a' && ch <= 'z') ch = static_cast<char>(ch - 'a' + 'A');
    if (ch == 'O') return 0;
    if (ch == 'I' || ch == 'L') return 1;
    for (int i = 0; i < 32; ++i)
        if (kAlphabet[i] == ch) return i;
    return -1;
}

}

char const* KindName(Candidate::Kind k) {
    return k == Candidate::Kind::Lan      ? "lan"
           : k == Candidate::Kind::Public ? "public"
           : k == Candidate::Kind::Mapped ? "mapped"
           : k == Candidate::Kind::Vpn    ? "vpn"
                                          : "?";
}

int Rank(Candidate::Kind k) {
    return k == Candidate::Kind::Lan ? 0 : k == Candidate::Kind::Vpn ? 1 : 2;
}

std::string Describe(Candidate const& c) {
    char text[48];
    snprintf(text, sizeof text, "%s %u.%u.%u.%u:%u", KindName(c.kind), c.address >> 24 & 255, c.address >> 16 & 255, c.address >> 8 & 255,
             c.address & 255, c.port);
    return text;
}

std::string Encode(Code const& code) {
    std::vector<uint8_t> b;
    b.push_back(static_cast<uint8_t>(kFormat << 4 | static_cast<uint8_t>(code.kind)));
    b.push_back(static_cast<uint8_t>(code.protocol & 255)), b.push_back(static_cast<uint8_t>(code.protocol >> 8));
    size_t const n = code.release.size() < kMaxRelease ? code.release.size() : kMaxRelease;
    b.push_back(static_cast<uint8_t>(n));
    b.insert(b.end(), code.release.begin(), code.release.begin() + static_cast<long>(n));
    b.insert(b.end(), code.token.begin(), code.token.end());
    size_t const count = code.candidates.size() < kMaxCandidates ? code.candidates.size() : kMaxCandidates;
    b.push_back(static_cast<uint8_t>(count));
    for (size_t i = 0; i < count; ++i) {
        Candidate const& c = code.candidates[i];
        b.push_back(static_cast<uint8_t>(c.kind));
        for (int s = 24; s >= 0; s -= 8) b.push_back(static_cast<uint8_t>(c.address >> s & 255));
        b.push_back(static_cast<uint8_t>(c.port >> 8)), b.push_back(static_cast<uint8_t>(c.port & 255));
    }
    uint32_t const crc = Crc32(b.data(), b.size());
    for (int s = 24; s >= 0; s -= 8) b.push_back(static_cast<uint8_t>(crc >> s & 255));
    std::string text;
    uint32_t buffer = 0;
    int bits = 0, written = 0;
    auto put = [&](int v) {
        if (written && written % 5 == 0) text += '-';
        text += kAlphabet[v];
        ++written;
    };
    for (uint8_t byte : b) {
        buffer = buffer << 8 | byte, bits += 8;
        while (bits >= 5) put(static_cast<int>(buffer >> (bits - 5) & 31)), bits -= 5;
    }
    if (bits) put(static_cast<int>(buffer << (5 - bits) & 31));
    return text;
}

Error Decode(std::string const& text, Code* out) {
    std::vector<uint8_t> b;
    uint32_t buffer = 0;
    int bits = 0;
    bool any = false;
    for (char ch : text) {
        int const v = Value(ch);
        if (v == -2) continue;
        if (v < 0) return Error::Malformed;
        any = true;
        buffer = (buffer << 5 | static_cast<uint32_t>(v)) & 0xFFFFF;
        bits += 5;
        if (bits >= 8) b.push_back(static_cast<uint8_t>(buffer >> (bits - 8) & 255)), bits -= 8;
    }
    if (!any) return Error::Empty;
    if (b.size() < 1 + 2 + 1 + 16 + 1 + 4) return Error::Malformed;
    uint32_t const crc = static_cast<uint32_t>(b[b.size() - 4]) << 24 | static_cast<uint32_t>(b[b.size() - 3]) << 16 |
                         static_cast<uint32_t>(b[b.size() - 2]) << 8 | b[b.size() - 1];
    if (Crc32(b.data(), b.size() - 4) != crc) return Error::Malformed;
    size_t const end = b.size() - 4;
    size_t at = 0;
    Code c;
    if (b[at] >> 4 != kFormat || (b[at] & 15) > 1) return Error::Malformed;
    c.kind = static_cast<Kind>(b[at] & 15), ++at;
    c.protocol = static_cast<uint16_t>(b[at] | b[at + 1] << 8), at += 2;
    size_t const n = b[at++];
    if (n > kMaxRelease || at + n + 16 + 1 > end) return Error::Malformed;
    c.release.assign(reinterpret_cast<char const*>(&b[at]), n), at += n;
    for (size_t i = 0; i < 16; ++i) c.token[i] = b[at++];
    size_t const count = b[at++];
    if (count > kMaxCandidates || at + count * 7 != end) return Error::Malformed;
    for (size_t i = 0; i < count; ++i) {
        Candidate k;
        if (b[at] > static_cast<uint8_t>(Candidate::Kind::Vpn)) return Error::Malformed;
        k.kind = static_cast<Candidate::Kind>(b[at++]);
        k.address = static_cast<uint32_t>(b[at]) << 24 | static_cast<uint32_t>(b[at + 1]) << 16 | static_cast<uint32_t>(b[at + 2]) << 8 | b[at + 3];
        at += 4;
        k.port = static_cast<uint16_t>(b[at] << 8 | b[at + 1]), at += 2;
        if (!k.address || !k.port) return Error::Malformed;
        c.candidates.push_back(k);
    }
    *out = std::move(c);
    return Error::None;
}

}
