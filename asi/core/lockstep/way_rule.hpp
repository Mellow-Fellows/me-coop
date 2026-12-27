// Copyright © 2026 Konstantin Köppe and Dominik König (Mellow Fellows) and contributors (see CONTRIBUTORS)
// SPDX-License-Identifier: LicenseRef-MellowFellows-Noncommercial-1.0
// See LICENSE.md.
#pragma once

#include <algorithm>
#include <cstdint>
#include <deque>
#include <map>
#include <set>
#include <utility>
#include <vector>

namespace wayrule {

using Use = uint32_t;
inline constexpr Use kNobodys = 0;

template <class Step>
class Ways {
public:
    bool Quiet() const { return !making_ && steps_.empty() && delays_.empty(); }

    void Begin(Use use) { making_ = use, started_ = {}; }
    void End() { making_ = kNobodys; }

    void Enter(Step step) { stack_.push_back(step), started_ = {}; }
    void Leave() {
        if (!stack_.empty()) stack_.pop_back();
    }
    void Started(Step step) { started_ = step; }
    Step Working() const { return stack_.empty() ? Step{} : stack_.back(); }
    Use AtWork() const { return !stack_.empty() ? Of(stack_.back()) : started_ != Step{} ? Of(started_) : making_; }

    Use Of(Step step) const {
        auto const it = steps_.find(step);
        return it == steps_.end() ? kNobodys : it->second.runs;
    }

    void Impulse(Step step, int input, Use use, int before) {
        auto it = steps_.find(step);
        if (it == steps_.end()) {
            if (!use) return;
            it = steps_.try_emplace(step).first;
        }
        Put(it->second.waits[input], use, before);
    }
    void Delay(Step step, int input, Use use) {
        if (use) delays_[{step, input}] = use;
        else delays_.erase({step, input});
    }
    void Due(Step step, int input, int before) {
        Use use = kNobodys;
        if (auto const it = delays_.find({step, input}); it != delays_.end()) use = it->second, delays_.erase(it);
        Impulse(step, input, use, before);
    }

    void Takes(Step step, std::vector<int> const& impulsed, bool start) {
        auto const it = steps_.find(step);
        if (it == steps_.end()) return;
        auto const first = impulsed.empty() ? it->second.waits.end() : it->second.waits.find(impulsed.front());
        if (first != it->second.waits.end() && !first->second.empty()) it->second.runs = first->second.front();
        else if (start) it->second.runs = kNobodys;
    }
    void Cleared(Step step, bool latent) {
        auto const it = steps_.find(step);
        if (it == steps_.end()) return;
        for (auto& [input, waits] : it->second.waits) {
            if (latent) waits.clear();
            else if (!waits.empty()) waits.pop_front();
        }
        std::erase_if(it->second.waits, [](auto const& w) { return w.second.empty(); });
    }
    void Lends(Step reference, Step sequence) {
        if (Use const use = Of(reference); use || steps_.contains(sequence)) steps_[sequence].runs = use;
    }

    void Activated(Step event, bool waits, bool replayed, int before) {
        Use const use = AtWork();
        auto it = steps_.find(event);
        if (it == steps_.end()) {
            if (!use || replayed) return;
            it = steps_.try_emplace(event).first;
        }
        if (waits) return Put(it->second.again, use, before);
        if (!replayed) return void(it->second.runs = use);
        it->second.runs = kNobodys;
        if (!it->second.again.empty()) it->second.runs = it->second.again.front(), it->second.again.pop_front();
    }

    template <class F, class G>
    std::vector<Use> Sweep(F const& lives, G const& delayed) {
        std::set<Use> const before = Uses();
        std::erase_if(steps_, [&](auto const& s) { return !lives(s.first); });
        std::erase_if(delays_, [&](auto const& d) { return !delayed(d.first.first, d.first.second); });
        std::set<Use> const after = Uses();
        std::vector<Use> over;
        std::set_difference(before.begin(), before.end(), after.begin(), after.end(), std::back_inserter(over));
        if (after.empty()) steps_.clear();
        started_ = {};
        return over;
    }
    template <class F>
    void Each(F const& f) const {
        for (auto const& [step, s] : steps_) {
            std::set<Use> uses{s.runs};
            for (auto const& [input, waits] : s.waits) uses.insert(waits.begin(), waits.end());
            uses.insert(s.again.begin(), s.again.end());
            for (Use const use : uses)
                if (use) f(step, use);
        }
        for (auto const& [to, use] : delays_) f(to.first, use);
    }
    void Clear() { *this = {}; }

private:
    struct Record {
        Use runs = kNobodys;
        std::map<int, std::deque<Use>> waits;
        std::deque<Use> again;
    };
    static void Put(std::deque<Use>& waits, Use use, int before) { waits.resize(static_cast<size_t>(std::max(before, 0)), kNobodys), waits.push_back(use); }
    std::set<Use> Uses() const {
        std::set<Use> uses;
        Each([&](Step, Use use) { uses.insert(use); });
        return uses;
    }

    std::map<Step, Record> steps_;
    std::map<std::pair<Step, int>, Use> delays_;
    std::vector<Step> stack_;
    Step started_{};
    Use making_ = kNobodys;
};

}
