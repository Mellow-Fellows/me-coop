// Copyright © 2026 Konstantin Köppe and Dominik König (Mellow Fellows) and contributors (see CONTRIBUTORS)
// SPDX-License-Identifier: LicenseRef-MellowFellows-Noncommercial-1.0
// See LICENSE.md.
#pragma once

#include <algorithm>
#include <cstddef>
#include <string>

namespace lockstep::gaprule {

struct Part {
    size_t to = 0;
    bool held = false;
    bool stuck = false;
    std::string why;
};

template <class Here, class HoldFor, class Content, class Lets>
Part Next(size_t from, size_t end, size_t size, Here here, HoldFor holdFor, Content content, Lets lets) {
    Part part;
    part.to = end;
    bool first = true;
    for (size_t k = from; k < end && here(k); ++k) {
        part.why = holdFor(k, first);
        first = first && !lets(k);
        if (part.why.empty()) continue;
        part.held = true, part.to = k;
        break;
    }
    if (!part.held) return part;
    size_t const held = part.to;
    for (size_t j = held; j < size; ++j) part.to = std::min(part.to, std::max(from, j - std::min(content(j), j)));
    for (size_t k = part.to; k < held; ++k) part.stuck |= lets(k);
    return part;
}

}
