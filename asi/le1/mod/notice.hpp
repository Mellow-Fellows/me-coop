// Copyright © 2026 Konstantin Köppe and Dominik König (Mellow Fellows) and contributors (see CONTRIBUTORS)
// SPDX-License-Identifier: LicenseRef-MellowFellows-Noncommercial-1.0
// See LICENSE.md.
#pragma once

#include <string>

#include "common/protocol.hpp"

namespace notice {

enum class Kind : unsigned char {
    Left,
    Ended,
    Connection,
    Answer,
    Info,
    Choice,
    Paused,
    Away,
    CatchingUp,
    Mako,
    Spectating,
    Watching,
    Count,
};

constexpr double kEndedMs = 8000, kShortMs = 4000, kAfterLoadMs = 6000;

void Answer(std::wstring heading, std::wstring line, double ms, std::wstring hint = {}, char const* icon = "warn");

enum class GameNo : unsigned char {
    Silent,
    UnableToStartPower,
    VehicleExitError,
};
void GameRefusal(GameNo feedback, char const* what);
void HeardRefusal(GameNo own, char const* what);

void Info(std::wstring heading, std::wstring line, double ms, std::wstring hint = {}, char const* icon = "info", bool centre = false);

enum class Personal : unsigned char { Loot, Hack };
void Interrupted(Personal what);

void Ended(std::wstring heading, std::wstring line, double ms, std::wstring hint = {}, char const* icon = "left", bool centre = true);
void EndedAgain(double ms, char const* why);
void DropEnded(char const* why);

char const* ShownKind();
std::string ShownLine();

void PartnerLeft(mecoop::proto::LeaveReason why, std::wstring const& who);
void PlayerJoined(std::wstring const& who);
void PlayerInLobby(int slot, std::wstring const& who, int players, int admitted);
void DropInLobby(int slot, char const* why);

void FrameStart();

void Command(std::string const& arg);
void UiCommand(std::string const& arg);
bool UiHidden();

void Uninstall();

}
