// Copyright © 2026 Konstantin Köppe and Dominik König (Mellow Fellows) and contributors (see CONTRIBUTORS)
// SPDX-License-Identifier: LicenseRef-MellowFellows-Noncommercial-1.0
// See LICENSE.md.
#pragma once

#include <cstddef>
#include <cstdint>
#include <string>

#include "core/ui/place.hpp"

class UBioSFPanel;

namespace menustream {

constexpr size_t kEventBytes = 32;
constexpr double kPointerMs = 33;
constexpr uint8_t kNobody = 0xff;

enum class Passes : uint8_t { No, Nothing, Drag };

struct Event {
    uint32_t opening = 0;
    std::string panel;
    uint8_t event[kEventBytes] = {};
    bool mouse = false;
    bool pad = false;
    place::Place where;
    Passes passes = Passes::No;
    uint8_t from = 0;
    uint32_t frame = 0;
    uint32_t seen = 0;
    uint8_t own = 0;
    std::string text;
    bool ended = false;
    double came = 0;
};

enum class Role : uint8_t { None, Host, Player };

struct Game {
    void (*ToPlayers)(Event const& e) = nullptr;
    void (*ToHost)(Event const& e) = nullptr;
    int (*OwnSlot)() = nullptr;
    void (*CannotFollow)(char const* why) = nullptr;
    void (*Points)(Event const& e) = nullptr;
    bool (*Local)(void* movie) = nullptr;
    bool (*WindowActive)() = nullptr;
    bool (*BeforeNext)() = nullptr;
    UBioSFPanel* (*PanelOf)(std::string const& panel) = nullptr;
    char const* (*InFlight)(std::string const& panel, UBioSFPanel* open, char const* tag) = nullptr;
    bool (*HostWentOn)() = nullptr;
    bool (*TakeOwn)(Event const& e) = nullptr;
    bool (*OnPad)() = nullptr;
    void (*Before)(Event const& e) = nullptr;
    bool (*CopyTakes)(Event const& e) = nullptr;
    void (*ForgetClick)(void* movie) = nullptr;
    bool (*Refuses)(Event const& e) = nullptr;
    bool (*SameSince)(int slot, Event const& e) = nullptr;
    void (*Dropped)(int slot, Event const& e) = nullptr;
    void (*AtRest)() = nullptr;
    bool (*Turns)(Event const& e) = nullptr;
    std::string (*Rests)(std::string const& panel) = nullptr;
    bool pressFromElsewhere = false;
};
void SetGame(Game const& game);
bool Ready();

uint32_t NewNumber();
void Begin(Role role, uint32_t opening);
void Close();
void End();
void Stop();
Role Now();
uint32_t Opening();

bool OnMovieEvent(void* movie, void const* event);
bool Putting();
void LetGo();
uint32_t Own(uint8_t own, char const* panel, std::string text);
void PageTurned(char const* panel);
void Flush();
void FrameStart();
void Opened();
bool ButtonDown();
place::Held const& Pressed();
uint64_t Frame();

void FromHost(Event const& e);
bool FromPlayer(int slot, Event const& e);
bool HidePointer(int slot, uint32_t opening);
void OtherPointer(int slot, uint32_t opening, char const* panel, place::Place const& where);
bool PlayerGone(int slot);

uint64_t Received();
uint64_t Taken();
size_t Skip(char const* panel);
void SkipOpening(uint32_t opening, void (*own)(Event const& e));
bool Stopped();
uint32_t Steps();
bool PanelComing();
char const* NextPanel();

struct Pointer {
    std::string panel;
    place::Place where;
};
bool PointerOf(unsigned who, Pointer* out);

}
