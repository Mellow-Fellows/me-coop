// Copyright © 2026 Konstantin Köppe and Dominik König (Mellow Fellows) and contributors (see CONTRIBUTORS)
// SPDX-License-Identifier: LicenseRef-MellowFellows-Noncommercial-1.0
// See LICENSE.md.
#pragma once

#include <cstddef>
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

constexpr size_t kSignTag = 16;
bool SignKeys(_ENetHost* host, _ENetAddress const& address, uint32_t connectId, uint8_t (&tx)[32], uint8_t (&rx)[32]);
void SignTag(uint8_t const (&key)[32], uint8_t const* bytes, size_t size, uint8_t* tag);
bool SignTagFits(uint8_t const (&key)[32], uint8_t const* bytes, size_t size, uint8_t const* tag);

}
