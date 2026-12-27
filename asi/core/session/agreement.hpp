// Copyright © 2026 Konstantin Köppe and Dominik König (Mellow Fellows) and contributors (see CONTRIBUTORS)
// SPDX-License-Identifier: LicenseRef-MellowFellows-Noncommercial-1.0
// See LICENSE.md.
#pragma once

#include <cstddef>
#include <cstdint>
#include <vector>

namespace mecoop::proto {

struct ConvPlace {
    uint32_t run = 0;
    uint8_t kismetWorld = 0;
    uint32_t gap = 0;
    uint32_t item = 0;
    bool operator==(ConvPlace const&) const = default;
};
struct AgreePress {
    uint8_t location = 0;
    int32_t reply = -1;
    int32_t exportId = 0;
    uint8_t command = 0;
};

}

namespace mecoop::agreement {

struct Wheel {
    proto::ConvPlace round;
    uint8_t page = 0;
    uint16_t pageCount = 0;
    bool operator==(Wheel const&) const = default;
};

struct Pick {
    bool set = false;
    proto::AgreePress press;
};
inline bool SameReply(Pick const& pick, proto::AgreePress const& press) { return pick.set && pick.press.location == press.location; }
inline bool Toggle(Pick& pick, proto::AgreePress const& press) {
    bool const clear = SameReply(pick, press);
    if (clear) pick = {};
    else pick = {true, press};
    return clear;
}

struct Voter {
    Pick pick;
    bool skip = false;
    uint8_t skipCommand = 0;
};

inline size_t Majority(size_t voters) { return voters / 2 + 1; }

struct Agreed {
    bool yes = false;
    uint8_t location = 0;
    uint8_t command = 0;
    size_t votes = 0;
};
inline Agreed AgreedPick(std::vector<Voter> const& voters) {
    for (Voter const& candidate : voters) {
        if (!candidate.pick.set) continue;
        size_t votes = 0;
        bool allTwo = true;
        for (Voter const& v : voters)
            if (SameReply(v.pick, candidate.pick.press)) ++votes, allTwo = allTwo && v.pick.press.command == 2;
        if (votes >= Majority(voters.size())) return {true, candidate.pick.press.location, allTwo ? uint8_t{2} : uint8_t{4}, votes};
    }
    return {};
}
inline Agreed AgreedSkip(std::vector<Voter> const& voters) {
    size_t votes = 0;
    uint8_t command = 0;
    for (Voter const& v : voters)
        if (v.skip) ++votes, command = command ? command : v.skipCommand;
    if (votes < Majority(voters.size()) || !command) return {};
    return {true, 0, command, votes};
}

struct Sent {
    uint32_t sequence = 0;
    bool pick = false;
    Wheel wheel;
    proto::ConvPlace line;
    proto::AgreePress press;
};
inline void AddSent(std::vector<Sent> const& sent, proto::ConvPlace const& round, proto::ConvPlace const& line, Wheel const* host, Pick* pick, bool* skip) {
    for (Sent const& s : sent) {
        if (s.pick && s.wheel.round == round && (!host || s.wheel == *host)) Toggle(*pick, s.press);
        else if (!s.pick && s.line == line) *skip = !*skip;
    }
}

}
