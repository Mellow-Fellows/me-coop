// Copyright © 2026 Konstantin Köppe and Dominik König (Mellow Fellows) and contributors (see CONTRIBUTORS)
// SPDX-License-Identifier: LicenseRef-MellowFellows-Noncommercial-1.0
// See LICENSE.md.
#pragma once

#include <bitset>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

namespace check {

inline uint32_t Fnv(uint32_t h, void const* data, size_t size) {
    auto const* p = static_cast<uint8_t const*>(data);
    for (size_t i = 0; i < size; ++i) h = (h ^ p[i]) * 16777619u;
    return h;
}
inline uint32_t Fnv(uint32_t h, std::string const& s) {
    return Fnv(h, s.data(), s.size() + 1);
}
constexpr uint32_t kFnvBasis = 2166136261u;

inline uint64_t SplitMix64(uint64_t x) {
    x += 0x9E3779B97F4A7C15ull;
    x = (x ^ (x >> 30)) * 0xBF58476D1CE4E5B9ull;
    x = (x ^ (x >> 27)) * 0x94D049BB133111EBull;
    return x ^ (x >> 31);
}

class Sum {
public:
    void Add(uint32_t id, uint32_t value) { sum_ += SplitMix64((static_cast<uint64_t>(id) << 32) | value), ++count_; }
    uint32_t Hash() const { return static_cast<uint32_t>(sum_ ^ (sum_ >> 32)); }
    unsigned Count() const { return count_; }

private:
    uint64_t sum_ = 0;
    unsigned count_ = 0;
};

template <int N>
class Parts {
public:
    void Set(int part, uint32_t hash) { hash_[part] = hash, set_.set(static_cast<size_t>(part)); }
    uint32_t operator[](int part) const { return hash_[part]; }
    uint32_t Differ(uint32_t const (&host)[N]) const {
        uint32_t mismatch = 0;
        for (int i = 0; i < N; ++i)
            if (hash_[i] != host[i]) mismatch |= 1u << i;
        return mismatch;
    }
    uint32_t Missing(uint32_t wanted) const { return wanted & ~static_cast<uint32_t>(set_.to_ulong()); }

private:
    uint32_t hash_[N] = {};
    std::bitset<N> set_;
};

template <class Saved, class Hosts, class Replays>
uint32_t InMarkOrder(Saved&& saved, Hosts&& hosts, Replays&& replays) {
    uint32_t const mismatch = saved();
    hosts();
    return mismatch | replays();
}

struct Walked {
    unsigned levels = 0;
    unsigned objects = 0;
    unsigned items = 0;
};
inline char const* NothingCompared(Walked const& w, uint32_t missing) {
    if (missing) return "a part of the state check has no value";
    if (!w.levels) return "the state check found no shown level";
    if (!w.objects) return "the state check found no level Kismet";
    if (!w.items) return "the state check compared none of the level Kismet's objects";
    return nullptr;
}

enum class Outcome : uint8_t { Red, Unsettled, Green };
inline bool Closes(Outcome now) { return now != Outcome::Red; }
struct Course {
    bool redBefore = false;
    bool repairedBefore = false;
    bool clear = false;
    struct Said {
        bool again = false;
        bool repaired = false;
    };
    Said Next(Outcome now, bool red, bool repaired) {
        clear = Closes(now);
        redBefore = clear && (redBefore || red);
        repairedBefore = clear && (repairedBefore || repaired);
        if (now != Outcome::Green) return {};
        return {std::exchange(redBefore, false), std::exchange(repairedBefore, false)};
    }
    void Diverged() { clear = false; }
};

enum class Against : uint8_t { Same, Differs, OnlyOurs };
inline Against Compare(std::unordered_map<uint32_t, uint32_t>& host, uint32_t id, uint32_t value) {
    auto const it = host.find(id);
    if (it == host.end()) return Against::OnlyOurs;
    bool const same = it->second == value;
    host.erase(it);
    return same ? Against::Same : Against::Differs;
}

template <class Hosts, class Theirs>
std::vector<uint32_t> ApartIds(Hosts const& host, Theirs const& theirs) {
    auto const key = [](auto const& item) { return static_cast<uint64_t>(item.id) << 32 | item.value; };
    std::unordered_set<uint64_t> hosts, others;
    for (auto const& item : host) hosts.insert(key(item));
    for (auto const& item : theirs) others.insert(key(item));
    std::vector<uint32_t> ids;
    std::unordered_set<uint32_t> said;
    auto const add = [&](auto const& items, std::unordered_set<uint64_t> const& against) {
        for (auto const& item : items)
            if (!against.count(key(item)) && said.insert(item.id).second) ids.push_back(item.id);
    };
    add(host, others), add(theirs, hosts);
    return ids;
}

struct OwnTimer {
    float value;
    std::string name;
};
template <class HostTimer>
std::vector<std::string> TimersDiffer(std::vector<HostTimer> const& host, std::unordered_map<uint32_t, OwnTimer> own) {
    std::vector<std::string> issues;
    char line[512];
    for (HostTimer const& t : host) {
        auto o = own.find(t.id);
        if (o == own.end()) {
            snprintf(line, sizeof line, "timer %08x: only the host's (%g)", t.id, t.value);
            issues.push_back(line);
            continue;
        }
        if (memcmp(&o->second.value, &t.value, sizeof t.value) != 0) {
            snprintf(line, sizeof line, "%s: ours %.9g, the host's %.9g", o->second.name.c_str(), o->second.value, t.value);
            issues.push_back(line);
        }
        own.erase(o);
    }
    for (auto const& [id, o] : own) {
        snprintf(line, sizeof line, "%s: only ours (%g)", o.name.c_str(), o.value);
        issues.push_back(line);
    }
    return issues;
}

}
