// Copyright © 2026 Konstantin Köppe and Dominik König (Mellow Fellows) and contributors (see CONTRIBUTORS)
// SPDX-License-Identifier: LicenseRef-MellowFellows-Noncommercial-1.0
// See LICENSE.md.
#pragma once

#include <string>

#include "common/protocol.hpp"

class UBioSFPanel;

namespace hackwatch {

void Uninstall();

void SenderTick();
void FrameStart();

void OnMessage(mecoop::proto::HackOpen const& m);
void OnMessage(mecoop::proto::HackStart const& m);
void OnMessage(mecoop::proto::HackState const& m);
void OnMessage(mecoop::proto::HackEnd const& m);
void OnMessage(mecoop::proto::HackClose const& m);
void OnMessage(mecoop::proto::HackHover const& m);

bool ViewUp();
bool ViewShown();
bool OwnHackWatched();
bool PartnerPointer(UBioSFPanel** view, mecoop::proto::PanelPointer* p, int* hacker);
bool IsView(UBioSFPanel const* panel);
bool WatchedPanel(UBioSFPanel const* panel);
bool OwnPanelUp();

void Command(std::string const& arg);

}
