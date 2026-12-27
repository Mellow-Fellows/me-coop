// Copyright © 2026 Konstantin Köppe and Dominik König (Mellow Fellows) and contributors (see CONTRIBUTORS)
// SPDX-License-Identifier: LicenseRef-MellowFellows-Noncommercial-1.0
// See LICENSE.md.
#pragma once

#include <string>

#include "core/session/lobby.hpp"

namespace names {

struct Game {
    int (*ownSlot)() = nullptr;
    bool (*sendOwnName)() = nullptr;
    mecoop::session::LobbyInfo (*lobby)() = nullptr;
};
void SetGame(Game const& game);
bool Ready();

std::wstring Host();
std::wstring Partner();
std::wstring Other();
std::wstring Dot(int slot);

std::wstring Strip(std::wstring const& text);
std::string Plain(std::wstring const& text);
std::wstring Caps(std::wstring const& text);
std::wstring CapsMarked(std::wstring const& text);

constexpr size_t kMaxChars = 16;
std::wstring Filter(std::wstring const& text);
std::wstring Own();
void LoadOwn();
std::wstring SetOwn(std::wstring const& text);
void NewSession(bool host);
std::wstring Player(bool host, std::string const& utf8);
std::wstring Slot(int slot, std::string const& utf8);
void SetPartner(std::string const& utf8);
void PartnerRenamed(std::string const& utf8, bool host);
std::wstring PartnerName();
bool OwnChangeable();
void FixOwn(char const* why);
void Command(std::string const& arg);

}
