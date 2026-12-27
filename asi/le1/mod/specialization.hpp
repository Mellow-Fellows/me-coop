// Copyright © 2026 Konstantin Köppe and Dominik König (Mellow Fellows) and contributors (see CONTRIBUTORS)
// SPDX-License-Identifier: LicenseRef-MellowFellows-Noncommercial-1.0
// See LICENSE.md.
#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include "core/ui/boxlook.hpp"
#include "common/protocol.hpp"

class UBioSFPanel;
class UBioSFHandler_Specialization;

namespace specialization {

bool Install();
void Uninstall();
void NewSession();

UBioSFPanel* Panel();
UBioSFHandler_Specialization* Handler();
bool Ready();
bool Started();
bool CopyFaded();
int ShepardBonus();
int ShepardClass();
uint32_t Fold();
std::string Text();

void WrapMovie();

bool HostBox(mecoop::proto::AgreeBox* key, UBioSFPanel** panel, mecoop::proto::AgreeBoxRule* rule);
bool ClientBox(mecoop::proto::AgreeBox* key, UBioSFPanel** panel, mecoop::proto::AgreeBoxRule* rule);
void CatchPanel(UBioSFPanel* panel);
void Presses(UBioSFPanel* panel, std::vector<uint8_t>* out);
bool Commit(UBioSFPanel* panel, uint8_t button);
char const* PressSound(uint8_t button);
void Look(boxlook::Look const& look);

void Command(std::string const& arg);

}
