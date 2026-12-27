// Copyright © 2026 Konstantin Köppe and Dominik König (Mellow Fellows) and contributors (see CONTRIBUTORS)
// SPDX-License-Identifier: LicenseRef-MellowFellows-Noncommercial-1.0
// See LICENSE.md.
#pragma once

#include <cstdint>
#include <functional>
#include <string>
#include <string_view>

#include "core/session/lobby.hpp"
#include "core/ui/gfx.hpp"

typedef struct _ENetHost ENetHost;

namespace lobby {

using flash::Movie;

inline constexpr char kHub[] = "coop";
inline constexpr char kHostLobby[] = "host";
inline constexpr char kJoinNet[] = "joinnet";
inline constexpr char kJoinLan[] = "joinlan";
inline constexpr char kPartnerLobby[] = "partner";
inline constexpr char kInvite[] = "invite";

enum class Command { None, NewCareer, LoadCareer };

struct MenuAdapter {
    char const* panel = nullptr;
    bool (*shown)(UBioSFPanel const* menuPanel) = nullptr;
    struct Place {
        double left = 0, top = 0, width = 0;
    };
    bool (*noticePlace)(Movie const& menu, Movie const& overlay, Place* place) = nullptr;

    bool (*install)(Movie const& menu) = nullptr;
    bool (*started)(Movie const& menu) = nullptr;
    bool (*inPages)(Movie const& menu) = nullptr;
    bool (*listBuilt)(Movie const& menu) = nullptr;

    void (*keepMainEntry)(Movie const& menu) = nullptr;

    bool (*enter)(Movie const& menu, char const* page) = nullptr;
    void (*title)(Movie const& menu, std::string const& text) = nullptr;
    void (*entry)(Movie const& menu, int index, std::string const& label, Command command, bool dim) = nullptr;
    void (*dotsEntry)(Movie const& menu, int index, std::string const& label, int dots, int most, bool dim) = nullptr;
    std::string (*label)(Movie const& menu, int index) = nullptr;
    void (*length)(Movie const& menu, int count, int selected) = nullptr;
    int (*selected)(Movie const& menu) = nullptr;
    int (*mark)(Movie const& menu) = nullptr;
    void (*setMark)(Movie const& menu, int mark) = nullptr;
    bool (*freeArea)(Movie const& menu, Movie const& overlay, double* left, double* top, double* right, double* bottom) = nullptr;
};
inline constexpr int kNoMark = -2;

struct OverlayGame {
    int z = 0;
    char const* (*kind)() = nullptr;
    void (*draw)(Movie const& overlay, std::string_view kind, std::string* shown) = nullptr;
    bool everyCharacter = false;
};

struct Session {
    mecoop::session::LobbyInfo (*now)() = nullptr;
    bool (*host)() = nullptr;
    bool (*hostAgain)() = nullptr;
    bool (*join)(std::string const& address, uint16_t port, ENetHost* via) = nullptr;
    mecoop::session::StartError (*lastError)() = nullptr;
    void (*stop)() = nullptr;
    int (*ownSlot)() = nullptr;
};

struct Game {
    MenuAdapter menu;
    OverlayGame overlay;
    Session session;
    std::string (*newCareerHint)() = nullptr;
};
void SetGame(Game const& game);
bool Ready();

Movie Menu();
void FrameStart(Movie const& menu);
void OverlayTick(Movie const& menu);
double CardBottom();
void Uninstall();

bool OurPage(std::string const& screen);
void BuildPage(Movie const& menu, std::string const& page);
void HubChosen();
void Choose(Movie const& menu, int selected, std::function<void()> const& original);
bool Back(Movie const& menu);

std::string const& CodeRefusal();
void ClearCodeRefusal();
void TakeCode(std::string const& text);
void CopyCode();
std::string InviteText();

void StatusCommand(std::string const& arg);
void CodeCommand(std::string const& arg);

}
