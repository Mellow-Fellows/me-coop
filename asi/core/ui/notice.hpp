// Copyright © 2026 Konstantin Köppe and Dominik König (Mellow Fellows) and contributors (see CONTRIBUTORS)
// SPDX-License-Identifier: LicenseRef-MellowFellows-Noncommercial-1.0
// See LICENSE.md.
#pragma once

#include <cstddef>
#include <span>
#include <string>

#include "core/session/handshake.hpp"
#include "core/session/protocol.hpp"

namespace notice {

struct Words {
    std::wstring heading = {};
    char const* icon = "";
    std::wstring line = {}, hint = {};
    bool centre = false;
    double clockSinceMs = 0;
    double countdownUntilMs = 0;
    double* firstShownMs = nullptr;
};

struct Timed {
    bool armed = false;
    double firstShownMs = 0;
    void Arm() { armed = true, firstShownMs = 0; }
    void Disarm() { armed = false, firstShownMs = 0; }
    bool Active(double now, double ms) const { return armed && (!firstShownMs || now - firstShownMs < ms); }
};

enum class Place {
    Open,
    Scene,
    Covered,
    MainMenu,
    Nowhere,
};
struct Where {
    Place place = Place::Open;
    char const* why = "";
};

struct Game {
    std::span<char const* const> kinds;
    int z = 0;
    Where (*where)() = nullptr;
    using Put = void (*)(size_t kind, Words words);
    void (*gather)(double now, Put put) = nullptr;
    bool (*connection)(Words* words) = nullptr;
    int (*players)() = nullptr;
    bool (*inSession)() = nullptr;
    bool (*rejoinWaitsForLoad)() = nullptr;
    void* (*world)() = nullptr;
    double (*cornerBelow)() = nullptr;
};
void SetGame(Game const& game);
bool Ready();

constexpr double kEndedMs = 8000, kShortMs = 4000, kAfterLoadMs = 6000;

void Answer(std::wstring heading, std::wstring line, double ms, std::wstring hint = {}, char const* icon = "warn");

unsigned LastAnswer();
bool AnswerStands(unsigned note);
void DropAnswer(unsigned note, char const* why);

void Info(std::wstring heading, std::wstring line, double ms, std::wstring hint = {}, char const* icon = "info", bool centre = false);

void Ended(std::wstring heading, std::wstring line, double ms, std::wstring hint = {}, char const* icon = "left", bool centre = true);
void EndedAgain(double ms, char const* why);
void DropEnded(char const* why);

char const* ShownKind();
std::string ShownLine();

void JoinRefused(mecoop::handshake::RefusedJoin const& r, bool host, std::wstring const& playingWith = {});
void GameBuildRefused();
void BuildsDisagree();

void PartnerLeft(mecoop::proto::LeaveReason why, std::wstring const& who);
void PlayerJoined(std::wstring const& who);
void PlayerInLobby(int slot, std::wstring const& who, int players, int admitted);
void DropInLobby(int slot, char const* why);

void FrameStart();

void Command(std::string const& arg);
void UiCommand(std::string const& arg);
bool UiHidden();

bool OnPad();

void Uninstall();

}
