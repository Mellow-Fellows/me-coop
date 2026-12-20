// Copyright © 2026 Konstantin Köppe and Dominik König (Mellow Fellows) and contributors (see CONTRIBUTORS)
// SPDX-License-Identifier: LicenseRef-MellowFellows-Noncommercial-1.0
// See LICENSE.md.
#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include "common/protocol.hpp"
#include "uilock.hpp"

class UBioSFHandler;
class UBioSFPanel;
class UObject;
struct FFrame;

namespace agree {

bool Install();

bool OnDispatch(UBioSFHandler* handler, uint8_t command, void const* arguments);
bool ScriptOverride(UObject* self, FFrame* stack, void* result);
char const* DeclineWhy();
void FrameStart();
void OnPartner(mecoop::proto::Agree const& m, uint32_t tag, uint8_t slot);
void OnHost(mecoop::proto::AgreeState const& m);
void NewSession();
void NotStartedHere(uint32_t run);

std::wstring StateLine();

uilock::Catch const& BoxCatch();
void OnHostBoxAnswer(mecoop::proto::AgreeBox const& key, bool a);
void BoxMissing(mecoop::proto::AgreeBox const& key, char const* why);
void StoryBoxMissing(uint8_t world, uint32_t pass, char const* why);
UBioSFPanel* HostBoxPanel();
bool HostChecks();
bool PlayerOutOfStep(uint8_t slot);
bool BoxNotice(std::wstring* heading, std::wstring* line, char const** icon);

void Command(std::string const& arg);

}
