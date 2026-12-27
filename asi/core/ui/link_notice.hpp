// Copyright © 2026 Konstantin Köppe and Dominik König (Mellow Fellows) and contributors (see CONTRIBUTORS)
// SPDX-License-Identifier: LicenseRef-MellowFellows-Noncommercial-1.0
// See LICENSE.md.
#pragma once

#include <span>
#include <string>

#include "core/net/link.hpp"
#include "core/ui/notice.hpp"

namespace notice {

struct LinkFacts {
    int slot = 0;
    mecoop::link::Conn conn = nullptr;
    bool settling = false;
    unsigned pingMs = 0;
    double loss = -1;
    bool silent = false;
    bool apart = false;
    bool resyncWaitsForLoad = false;
    std::wstring who;
};

bool LinkWords(bool hosting, std::span<LinkFacts const> links, Words* words);

}
