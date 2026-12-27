// Copyright © 2026 Konstantin Köppe and Dominik König (Mellow Fellows) and contributors (see CONTRIBUTORS)
// SPDX-License-Identifier: LicenseRef-MellowFellows-Noncommercial-1.0
// See LICENSE.md.
#pragma once

#include <algorithm>
#include <cstddef>
#include <unordered_map>
#include <vector>

namespace nestedrule {

template <typename O, typename Outer, typename IsPrefabs, typename Placed>
bool OfThePackage(O* o, Outer outer, IsPrefabs isPrefabs, Placed placed) {
    for (O* p = o; p; p = outer(p))
        if (isPrefabs(p) && !placed(p)) return false;
    return true;
}

template <typename O, typename Ref>
class TrackSteps {
public:
    void Note(O* step) {
        if (steps_.size() >= next_) {
            std::erase_if(steps_, [](auto const& s) { return !s.second.Is(s.first); });
            next_ = std::max<size_t>(64, steps_.size() * 2);
        }
        steps_.insert_or_assign(step, Ref(step));
    }
    bool Has(O* o) const {
        if (steps_.empty()) return false;
        auto const it = steps_.find(o);
        return it != steps_.end() && it->second.Is(o);
    }
    void Clear() { steps_.clear(), next_ = 64; }
    size_t Count() const { return steps_.size(); }

private:
    std::unordered_map<O*, Ref> steps_;
    size_t next_ = 64;
};

template <typename Call>
void TakeOffMuted(std::vector<Call>& calls, std::vector<Call>& off) {
    while (!calls.empty() && calls.back().muted) off.push_back(calls.back()), calls.pop_back();
}
template <typename Call>
void PutBack(std::vector<Call>& calls, std::vector<Call>& off) {
    while (!off.empty()) calls.push_back(off.back()), off.pop_back();
}

template <typename S>
bool Has(std::vector<S*> const& list, S const* s) {
    return std::find(list.begin(), list.end(), s) != list.end();
}

template <typename S, typename Level>
std::vector<S*> Recorded(std::vector<S*> live, Level isLevel) {
    std::erase_if(live, [&](S* s) { return s && !isLevel(s); });
    return live;
}

template <typename S, typename Level>
std::vector<S*> ForPass(std::vector<S*> const& hosts, std::vector<S*> const& before, Level isLevel) {
    std::vector<S*> pass = hosts;
    for (S* s : before)
        if (s && !isLevel(s) && !Has(pass, s)) pass.push_back(s);
    return pass;
}

template <typename S, typename Left>
std::vector<S*> AfterPass(std::vector<S*> const& before, std::vector<S*> const& pass, std::vector<S*> const& after, Left left) {
    std::vector<S*> result;
    for (S* s : before)
        if (Has(after, s) || (!Has(pass, s) && !left(s))) result.push_back(s);
    for (S* s : after)
        if (!Has(pass, s) && !Has(result, s)) result.push_back(s);
    return result;
}

}
