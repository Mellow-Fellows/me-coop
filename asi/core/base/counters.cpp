// Copyright © 2026 Konstantin Köppe and Dominik König (Mellow Fellows) and contributors (see CONTRIBUTORS)
// SPDX-License-Identifier: LicenseRef-MellowFellows-Noncommercial-1.0
// See LICENSE.md.
#include "core/base/counters.hpp"

#include <cctype>
#include <cstdarg>
#include <cstdio>
#include <cstring>
#include <map>
#include <memory>
#include <string>

#include "core/base/log.hpp"

using namespace mecoop;

namespace counters {

namespace {

struct Texts {
    char text[kKept][kText];
};

struct Count {
    uint64_t n = 0;
    std::unique_ptr<Texts> texts;
};
std::map<std::string, Count, std::less<>> g_counts;

Count& Find(std::string_view name, std::string_view key) {
    char room[kKeyRoom];
    std::string longer;
    std::string_view whole = name;
    if (!key.empty()) {
        size_t const size = name.size() + 1 + key.size();
        if (size <= sizeof room) {
            memcpy(room, name.data(), name.size());
            room[name.size()] = ' ';
            memcpy(room + name.size() + 1, key.data(), key.size());
            whole = std::string_view(room, size);
        } else {
            longer.reserve(size);
            longer.append(name).append(" ").append(key);
            whole = longer;
        }
    }
    auto it = g_counts.find(whole);
    if (it == g_counts.end()) it = g_counts.emplace(std::string(whole), Count{}).first;
    return it->second;
}

char const* Latest(Count const& c) {
    return c.texts && c.n ? c.texts->text[(c.n - 1) % kKept] : "";
}

}

void Add(std::string_view name, std::string_view key) {
    Count& c = Find(name, key);
    ++c.n;
    if (c.texts) snprintf(c.texts->text[(c.n - 1) % kKept], kText, "-");
}

void Add(std::string_view name, std::string_view key, char const* fmt, ...) {
    Count& c = Find(name, key);
    if (!c.texts) c.texts = std::make_unique<Texts>();
    ++c.n;
    char* const text = c.texts->text[(c.n - 1) % kKept];
    va_list args;
    va_start(args, fmt);
    int const length = vsnprintf(text, kText, fmt, args);
    va_end(args);
    static constexpr char kCut[] = " (cut)";
    if (length >= static_cast<int>(kText)) memcpy(text + kText - sizeof kCut, kCut, sizeof kCut);
}

void Command(std::string const& filter) {
    unsigned shown = 0;
    for (auto const& [what, c] : g_counts) {
        if (!filter.empty() && what.find(filter) == std::string::npos) continue;
        if (!c.texts) Log("counters: %llu %s", static_cast<unsigned long long>(c.n), what.c_str());
        else Log("counters: %llu %s | %s", static_cast<unsigned long long>(c.n), what.c_str(), Latest(c));
        ++shown;
    }
    if (!shown) Log("counters: none%s%s", filter.empty() ? "" : " holding ", filter.c_str());
}

void DumpAtDivergence() {
    auto lower = [](std::string s) {
        for (char& c : s) c = static_cast<char>(tolower(static_cast<unsigned char>(c)));
        return s;
    };
    Log("counters at divergence: %zu counts", g_counts.size());
    for (auto const& [what, c] : g_counts)
        Log("counters at divergence: %llu %s%s%s", static_cast<unsigned long long>(c.n), lower(what).c_str(), c.texts ? " | " : "",
            c.texts ? lower(Latest(c)).c_str() : "");
}

void Events(std::string const& filter) {
    unsigned shown = 0;
    for (auto const& [what, c] : g_counts) {
        if (!filter.empty() && what.find(filter) == std::string::npos) continue;
        ++shown;
        if (!c.texts) {
            Log("counted: %llu %s", static_cast<unsigned long long>(c.n), what.c_str());
            continue;
        }
        for (uint64_t k = c.n > kKept ? c.n - kKept + 1 : 1; k <= c.n; ++k)
            Log("counted: %llu %s | %s", static_cast<unsigned long long>(k), what.c_str(), c.texts->text[(k - 1) % kKept]);
    }
    if (!shown) Log("counted: none%s%s", filter.empty() ? "" : " holding ", filter.c_str());
}

}
