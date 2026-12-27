// Copyright © 2026 Konstantin Köppe and Dominik König (Mellow Fellows) and contributors (see CONTRIBUTORS)
// SPDX-License-Identifier: LicenseRef-MellowFellows-Noncommercial-1.0
// See LICENSE.md.
#pragma once
#include <cstdint>

namespace mecoop::proto {

struct MoverPlace {
    uint32_t key = 0;
    float place[3] = {};
    int32_t rotation[3] = {};
    uint8_t atRest = 0;
};
template <class IO> void Fields(IO& io, MoverPlace& m) {
    io.U32(m.key, "key");
    for (float& f : m.place) io.F32(f, "place");
    for (int32_t& r : m.rotation) io.I32(r, "rotation");
    io.U8(m.atRest, "atRest");
}

}
