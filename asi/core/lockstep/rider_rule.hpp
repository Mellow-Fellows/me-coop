// Copyright © 2026 Konstantin Köppe and Dominik König (Mellow Fellows) and contributors (see CONTRIBUTORS)
// SPDX-License-Identifier: LicenseRef-MellowFellows-Noncommercial-1.0
// See LICENSE.md.
#pragma once
#include <cstdint>
#include <unordered_map>

namespace riderrule {

struct At {
    uint8_t world = 0;
    uint32_t pass = 0;
};
struct Ours {
    bool known = false;
    At at;
    bool replays = false;
    bool levelInFlight = false;
};

class Absences {
public:
    void NewWorld() { departed_.clear(), ahead_.clear(); }
    void Came(uint32_t key) { ahead_.erase(key), departed_.erase(key); }
    void Left(uint32_t key, At const& at) { departed_.try_emplace(key, at); }
    char const* Awaited(uint32_t key, At const& said, Ours const& ours) {
        if (!ours.known || said.world != ours.at.world) return "its sample is of another Kismet world, or ours isn't known";
        if (ours.replays && (said.pass > ours.at.pass || ahead_.count(key))) {
            auto const it = ahead_.try_emplace(key, said.pass).first;
            if (ours.at.pass < it->second) return "its sample is ahead of our replay";
            ahead_.erase(it);
        }
        if (ours.levelInFlight) return "a level is in flight here";
        auto const gone = departed_.find(key);
        if (gone != departed_.end() && gone->second.world == said.world && said.pass < gone->second.pass) return "its sample is from before that mover left here";
        return nullptr;
    }

private:
    std::unordered_map<uint32_t, At> departed_;
    std::unordered_map<uint32_t, uint32_t> ahead_;
};

}
