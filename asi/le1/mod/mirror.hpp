// Copyright © 2026 Konstantin Köppe and Dominik König (Mellow Fellows) and contributors (see CONTRIBUTORS)
// SPDX-License-Identifier: LicenseRef-MellowFellows-Noncommercial-1.0
// See LICENSE.md.
#pragma once

#include <cstddef>
#include <cstdint>
#include <string>

#include "core/ui/place.hpp"

class UObject;
class UFunction;
class UBioSFPanel;
struct FFrame;
namespace mecoop::proto {
struct AgreeBox;
enum class AgreeBoxRule : uint8_t;
enum class AgreeEvent : uint8_t;
struct MenuStart;
struct MenuInput;
struct MenuCareer;
struct MenuPartnerInput;
struct MenuPointer;
struct MenuTalents;
}

namespace mirror {

bool Install();
void OnProcessEvent(UObject* self, UFunction* function, void* parms);
void OnScriptCall(UObject* self, FFrame* stack);
bool ScriptOverride(UObject* self, FFrame* stack, void* result);
bool OnMovieEvent(void* movie, void const* event);
void OnHostMenuStart(mecoop::proto::MenuStart const& m);
void OnHostMenuInput(mecoop::proto::MenuInput const& m);
void OnHostMenuCareer(mecoop::proto::MenuCareer const& m);
void OnHostMenuTalents(mecoop::proto::MenuTalents const& m);
void OnScriptReturn(UObject* self, FFrame* stack);
bool OnPartnerMenuInput(int slot, mecoop::proto::MenuPartnerInput const& m);
void OnPlayerGone(int slot);
void OnOtherMenuPointer(mecoop::proto::MenuPointer const& m);
void OnClipEvent(uint32_t eventId, bool after);
struct CreationPointer {
    std::string panel;
    place::Place where;
    uint32_t rgb = 0;
    char const* whose = "";
};
bool Pointer(unsigned i, CreationPointer* out);
void FrameStart();
bool Following();
bool GaveUp();
void Uninstall();
void SetTestNoCareer(bool on);
bool Leading();
bool PlayerFollows(int slot);

bool HostStartBox(mecoop::proto::AgreeBox* key, UBioSFPanel** panel, mecoop::proto::AgreeBoxRule* rule);
bool ClientStartBox(mecoop::proto::AgreeBox* key, UBioSFPanel** panel, mecoop::proto::AgreeBoxRule* rule);
bool CommitStartBox(UBioSFPanel* panel, uint8_t button);
void FollowStartBox(mecoop::proto::AgreeBox const& key, mecoop::proto::AgreeEvent event);

}
