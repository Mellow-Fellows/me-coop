// Copyright © 2026 Konstantin Köppe and Dominik König (Mellow Fellows) and contributors (see CONTRIBUTORS)
// SPDX-License-Identifier: LicenseRef-MellowFellows-Noncommercial-1.0
// See LICENSE.md.
#pragma once

#include <charconv>
#include <cstdint>
#include <string>
#include <string_view>

namespace namerule {

struct Name {
    uint32_t id = 0;
    bool player = false;
    std::string ref;
    bool operator==(Name const&) const = default;
};

inline constexpr std::string_view kMember = "member:";

inline std::string MemberRef(std::string const& chain, Name const& holder) {
    if (chain.empty() || (!holder.id && !holder.player && holder.ref.empty())) return {};
    return std::string(kMember) + chain + "@" + (holder.id ? "#" + std::to_string(holder.id) : holder.player ? std::string("@player") : holder.ref);
}
inline bool Split(std::string_view ref, std::string* chain, Name* holder) {
    *holder = {};
    size_t const at = ref.find('@');
    if (!ref.starts_with(kMember) || at == std::string_view::npos || at == kMember.size() || at + 1 == ref.size()) return false;
    *chain = std::string(ref.substr(kMember.size(), at - kMember.size()));
    std::string_view const of = ref.substr(at + 1);
    if (of == "@player") return holder->player = true;
    if (of[0] != '#') return holder->ref = std::string(of), true;
    auto const [end, error] = std::from_chars(of.data() + 1, of.data() + of.size(), holder->id);
    return error == std::errc() && end == of.data() + of.size() && holder->id;
}

inline std::string LevelOf(std::string_view ref) {
    constexpr std::string_view kSaved = "path:";
    return ref.starts_with(kSaved) ? std::string(ref.substr(kSaved.size(), ref.find('.') - kSaved.size())) : std::string();
}

template <class F>
std::string PathHere(std::string const& identity, F const& sequenceOf) {
    std::string here;
    for (size_t at = 0; at <= identity.size();) {
        size_t const dot = identity.find('.', at), end = dot == std::string::npos ? identity.size() : dot;
        std::string const step = identity.substr(at, end - at);
        at = end + 1;
        if (step != "@") here += (here.empty() ? "" : ".") + step;
        else if (here = here.empty() ? here : sequenceOf(here); here.empty()) return {};
    }
    return here;
}

}
