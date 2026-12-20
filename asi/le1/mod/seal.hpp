// Copyright © 2026 Konstantin Köppe and Dominik König (Mellow Fellows) and contributors (see CONTRIBUTORS)
// SPDX-License-Identifier: LicenseRef-MellowFellows-Noncommercial-1.0
// See LICENSE.md.
#pragma once

#include <cstdint>
#include <vector>

struct _ENetHost;
struct _ENetAddress;

namespace seal {

bool Attach(_ENetHost* host);
struct Psk {
    int tag = 0;
    uint8_t key[32] = {};
};
void SetKeys(_ENetHost* host, std::vector<Psk> const& keys);
int KeyTagOf(_ENetHost* host, _ENetAddress const& address);
bool Datagrams(_ENetHost* host, _ENetAddress const& address, uint32_t* out, uint32_t* in);
void Detach(_ENetHost* host);
int Open(_ENetHost* host);
bool PairSecret(_ENetHost* host, _ENetAddress const& address, uint8_t (&out)[32]);

}
