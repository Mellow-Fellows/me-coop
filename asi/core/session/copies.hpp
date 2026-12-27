// Copyright © 2026 Konstantin Köppe and Dominik König (Mellow Fellows) and contributors (see CONTRIBUTORS)
// SPDX-License-Identifier: LicenseRef-MellowFellows-Noncommercial-1.0
// See LICENSE.md.
#pragma once

#include <cstddef>
#include <cstdint>
#include <functional>
#include <vector>

#include "core/net/link.hpp"
#include "core/session/protocol.hpp"

namespace mecoop::copies {

void Note(link::Conn conn, std::vector<uint8_t> const& bytes, double now);
uint32_t SentTo(link::Conn conn);
void SendDue(double now, std::function<size_t(link::Conn, proto::Copies const&)> const& send);
void Force(int forced);

void Start();
void Take(proto::Copies const& m);
void Refuse();
void DropKept();

struct Arrived {
    bool handle = true;
    char const* diverged = nullptr;
};
Arrived Original(uint8_t const* data, size_t size, double now);
bool Next(std::vector<uint8_t>& packet, double now);
uint32_t Handled();

void LogHostLine();
void LogClientLine();
void Reset();

}
