// Copyright © 2026 Konstantin Köppe and Dominik König (Mellow Fellows) and contributors (see CONTRIBUTORS)
// SPDX-License-Identifier: LicenseRef-MellowFellows-Noncommercial-1.0
// See LICENSE.md.
#pragma once

#include <cstdint>
#include <utility>

namespace mecoop::wayout {

enum class Kind : uint8_t {
    None,
    Pause,
    Page,
    Refused,
    Silent,
    CatchingUp,
};
struct Held {
    Kind kind = Kind::None;
    int holder = -1;
    bool operator==(Held const&) const = default;
};

constexpr bool Lasts(Kind k) { return k == Kind::Pause || k == Kind::Page; }
constexpr bool Offers(Kind k) { return Lasts(k) || k == Kind::Refused; }

enum class Answer : uint8_t { Nothing, Note, Question };

class Offer {
public:
    Answer Press(Held const& held, bool noteStands) {
        if (!Offers(held.kind)) return Answer::Nothing;
        if (Lasts(held.kind)) return made_ = false, Answer::Question;
        if (std::exchange(made_, false) && noteStands && held == under_) return Answer::Question;
        made_ = true, under_ = held;
        return Answer::Note;
    }
private:
    bool made_ = false;
    Held under_;
};

constexpr bool Stays(Held const& askedIn, Held const& now) { return !Lasts(askedIn.kind) || now.kind != Kind::None; }

}
