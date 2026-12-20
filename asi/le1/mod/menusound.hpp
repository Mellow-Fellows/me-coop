// Copyright © 2026 Konstantin Köppe and Dominik König (Mellow Fellows) and contributors (see CONTRIBUTORS)
// SPDX-License-Identifier: LicenseRef-MellowFellows-Noncommercial-1.0
// See LICENSE.md.
#pragma once

#include <string>

namespace mecoop::proto {
struct MenuSound;
}

namespace menusound {

bool Install();
void Uninstall();

struct FrameScope {
    FrameScope();
    ~FrameScope();
    FrameScope(FrameScope const&) = delete;
    FrameScope& operator=(FrameScope const&) = delete;
};

struct PressScope {
    PressScope();
    ~PressScope();
    PressScope(PressScope const&) = delete;
    PressScope& operator=(PressScope const&) = delete;
};

struct RunScope {
    explicit RunScope(char const* pressSound);
    ~RunScope();
    RunScope(RunScope const&) = delete;
    RunScope& operator=(RunScope const&) = delete;
};

struct MuteScope {
    explicit MuteScope(char const* sound);
    ~MuteScope();
    MuteScope(MuteScope const&) = delete;
    MuteScope& operator=(MuteScope const&) = delete;
};

void PlayPress(char const* sound);

bool PlayHere(char const* sound);

void ToPartner(char const* sound);

void OnClipEvent(uint32_t eventId, bool after);

void FrameStart();
void OnPartner(mecoop::proto::MenuSound const& m);
void Command(std::string const& arg);

}
