// Copyright © 2026 Konstantin Köppe and Dominik König (Mellow Fellows) and contributors (see CONTRIBUTORS)
// SPDX-License-Identifier: LicenseRef-MellowFellows-Noncommercial-1.0
// See LICENSE.md.
#pragma once

#include <cstdint>
#include <functional>
#include <string>

#include "core/ui/menu_stream.hpp"

class UBioSFPanel;

namespace sharedscreens {

struct Screen {
    char const* panel = nullptr;
    bool (*takeOwn)(menustream::Event const& e) = nullptr;
    void (*before)(menustream::Event const& e) = nullptr;
    bool (*refuses)(menustream::Event const& e) = nullptr;
    bool (*sameSince)(int slot, menustream::Event const& e) = nullptr;
    void (*atRest)() = nullptr;
    bool (*beforeNext)() = nullptr;
    void (*toShared)(void* movie, float stage[2]) = nullptr;
    void (*fromShared)(void* movie, float stage[2]) = nullptr;
    bool (*shared)(UBioSFPanel* open) = nullptr;
    bool hostAlone = false;
    bool (*ownPress)(menustream::Event const& e) = nullptr;
    bool (*drops)(void const* event) = nullptr;
    bool (*copyTakes)(menustream::Event const& e) = nullptr;
    bool (*turns)(menustream::Event const& e) = nullptr;
    std::string (*rests)() = nullptr;
    bool (*keeps)(void* movie, void const* event) = nullptr;
    UBioSFPanel* (*find)() = nullptr;
    bool (*keepsOff)(void* movie) = nullptr;
    char const* (*inFlight)(std::string const& panel, UBioSFPanel* open, char const* tag) = nullptr;
    bool (*up)() = nullptr;
    std::string (*shows)() = nullptr;
};
bool Add(Screen const& screen);
bool Up();
void EachUp(std::function<void(char const* panel, std::string const& shows)> const& screen);

struct PointerWord {
    uint32_t opening = 0;
    int slot = 0;
    std::string panel;
    float stage[2] = {};
};

struct Side {
    bool (*hosting)() = nullptr;
    int (*ownSlot)() = nullptr;
    void (*toPlayers)(menustream::Event const& e) = nullptr;
    void (*toHost)(menustream::Event const& e) = nullptr;
    void (*pointer)(PointerWord const& p, int except) = nullptr;
    bool (*onPad)() = nullptr;
    void (*forgetClick)(void* movie) = nullptr;
    void (*dropped)(int slot, std::string const& panel) = nullptr;
    void (*hostAlonePress)() = nullptr;
};
bool SetSide(Side const& side);
bool Ready();

void Begin(menustream::Role role, uint32_t opening, void (*cannotFollow)(char const* why));

UBioSFPanel* PointedAt(menustream::Pointer* p);
void OwnPointerGone();

bool OnMovieEvent(void* movie, void const* event);
void PlayerGone(int slot);

void FromPlayer(int slot, menustream::Event const& e);
void PointerFrom(int from, PointerWord const& p);

}
