// Copyright © 2026 Konstantin Köppe and Dominik König (Mellow Fellows) and contributors (see CONTRIBUTORS)
// SPDX-License-Identifier: LicenseRef-MellowFellows-Noncommercial-1.0
// See LICENSE.md.
#pragma once

#include <cstdint>

struct _ENetHost;
struct _ENetPeer;

namespace mecoop::signs {

constexpr uint8_t kKind = 0xC9;
constexpr int64_t kUnservedMs = 1000, kEveryMs = 500;

void Connected(_ENetPeer const* peer);
void Ended(_ENetPeer const* peer);
void Closed(_ENetHost const* host);

void Served(_ENetHost const* host);
bool Take(_ENetHost const* host, _ENetPeer const*& of);
void Heard(_ENetHost const* host);

void SetLoading(bool on);
void SetLimit(uint32_t limitMs);
void Arrived(uint32_t limitMs);
void Hush();
void Uninstall();

void SetTestOff(bool off);

}
