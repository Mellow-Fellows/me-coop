// Copyright © 2026 Konstantin Köppe and Dominik König (Mellow Fellows) and contributors (see CONTRIBUTORS)
// SPDX-License-Identifier: LicenseRef-MellowFellows-Noncommercial-1.0
// See LICENSE.md.
#include "core/net/partner.hpp"

#include <windows.h>

#include <algorithm>
#include <cstdio>
#include <fstream>
#include <sstream>

#include "core/base/log.hpp"

using namespace mecoop;

namespace partner {
namespace {

std::wstring File() {
    return DataDir() + L"partner.txt";
}

template <size_t N>
std::string Hex(std::array<uint8_t, N> const& bytes) {
    static constexpr char kDigits[] = "0123456789abcdef";
    std::string out;
    for (uint8_t b : bytes) out += kDigits[b >> 4], out += kDigits[b & 15];
    return out;
}

template <size_t N>
bool FromHex(std::string const& text, std::array<uint8_t, N>* out) {
    if (text.size() != 2 * N) return false;
    auto nibble = [](char c) { return c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : c >= 'A' && c <= 'F' ? c - 'A' + 10 : -1; };
    for (size_t i = 0; i < N; ++i) {
        int const hi = nibble(text[2 * i]), lo = nibble(text[2 * i + 1]);
        if (hi < 0 || lo < 0) return false;
        (*out)[i] = static_cast<uint8_t>(hi << 4 | lo);
    }
    return true;
}

}

std::vector<Entry> Load() {
    std::vector<Entry> out;
    std::ifstream in(File());
    if (!in) return out;
    Entry e;
    bool started = false, role = false, key = false;
    auto finish = [&] {
        if (!started) return;
        if (!role || !key || e.candidates.empty()) Log("partner: an entry of partner.txt is incomplete: not used");
        else out.push_back(std::move(e));
        e = {}, role = key = false;
    };
    std::string line;
    while (std::getline(in, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        size_t const space = line.find(' ');
        std::string const what = line.substr(0, space), value = space == std::string::npos ? "" : line.substr(space + 1);
        if (what == "role") finish(), started = true;
        if (what == "role") role = value == "host" || value == "join", e.role = value == "host" ? Entry::Role::Host : Entry::Role::Join;
        else if (what == "name") e.name = FromUtf8(value);
        else if (what == "key") key = FromHex(value, &e.key);
        else if (what == "token") e.hasToken = FromHex(value, &e.token);
        else if (what == "port") e.ourPort = static_cast<uint16_t>(strtoul(value.c_str(), nullptr, 10));
        else if (what == "player") e.player = strtoull(value.c_str(), nullptr, 16);
        else if (what == "process") e.process = static_cast<uint32_t>(strtoul(value.c_str(), nullptr, 10));
        else if (what == "candidate" && e.candidates.size() < joincode::kMaxCandidates) {
            char kind[16] = {};
            unsigned a, b, c, d, port;
            if (sscanf(value.c_str(), "%15s %u.%u.%u.%u %u", kind, &a, &b, &c, &d, &port) != 6 || a > 255 || b > 255 || c > 255 || d > 255 ||
                !port || port > 65535)
                continue;
            joincode::Candidate k;
            std::string const kindText = kind;
            k.kind = kindText == "public" ? joincode::Candidate::Kind::Public
                     : kindText == "mapped" ? joincode::Candidate::Kind::Mapped
                     : kindText == "vpn"    ? joincode::Candidate::Kind::Vpn
                                            : joincode::Candidate::Kind::Lan;
            k.address = a << 24 | b << 16 | c << 8 | d, k.port = static_cast<uint16_t>(port);
            e.candidates.push_back(k);
        }
    }
    finish();
    return out;
}

namespace {

bool Save(std::vector<Entry> const& entries) {
    std::wstring const path = File(), temporary = path + L".new";
    {
        std::ofstream out(temporary, std::ios::trunc);
        if (!out) return Log("partner: partner.txt couldn't be written"), false;
        for (Entry const& e : entries) {
            out << "role " << (e.role == Entry::Role::Host ? "host" : "join") << "\n";
            out << "name " << ToUtf8(e.name) << "\n";
            out << "key " << Hex(e.key) << "\n";
            if (e.hasToken) out << "token " << Hex(e.token) << "\n";
            if (e.ourPort) out << "port " << e.ourPort << "\n";
            if (e.player) {
                char id[17];
                snprintf(id, sizeof id, "%016llx", static_cast<unsigned long long>(e.player));
                out << "player " << id << "\n";
            }
            out << "process " << e.process << "\n";
            for (joincode::Candidate const& c : e.candidates)
                out << "candidate " << joincode::KindName(c.kind) << " " << (c.address >> 24 & 255) << "." << (c.address >> 16 & 255) << "."
                    << (c.address >> 8 & 255) << "." << (c.address & 255) << " " << c.port << "\n";
        }
        if (!out.flush()) return Log("partner: partner.txt couldn't be written"), false;
    }
    if (!MoveFileExW(temporary.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING))
        return Log("partner: partner.txt couldn't be replaced (%lu)", GetLastError()), false;
    return true;
}

}

bool Remember(Entry const& entry, int keep) {
    std::vector<Entry> entries;
    if (entry.role == Entry::Role::Host) {
        for (Entry& old : Load()) {
            bool const same = old.role != Entry::Role::Host || (entry.player && old.player == entry.player) || old.key == entry.key;
            if (!same) entries.push_back(std::move(old));
        }
        while (!entries.empty() && static_cast<int>(entries.size()) >= std::max(keep, 1)) entries.erase(entries.begin());
    }
    entries.push_back(entry);
    return Save(entries);
}

void Forget() {
    if (DeleteFileW(File().c_str())) Log("partner: the remembered partner forgotten");
    else Log("partner: nothing to forget (%lu)", GetLastError());
}

std::string Shown(Entry const& e) {
    return e.name.empty() ? std::string("your partner") : ToUtf8(e.name);
}

}
