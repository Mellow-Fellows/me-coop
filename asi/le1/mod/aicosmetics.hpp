// Copyright © 2026 Konstantin Köppe and Dominik König (Mellow Fellows) and contributors (see CONTRIBUTORS)
// SPDX-License-Identifier: LicenseRef-MellowFellows-Noncommercial-1.0
// See LICENSE.md.
#pragma once

#include <string>

class UObject;
struct FFrame;
namespace mecoop::proto {
struct AiOutputs;
}

namespace aicosmetics {

bool Install();
void OnScriptCall(UObject* self, FFrame* stack);
bool ScriptOverride(UObject* self, FFrame* stack, void* result);
void OnHost(mecoop::proto::AiOutputs const& m);
void FrameStart();
void OnMapLoadEntry();
void Command(std::string const& arg);
void Uninstall();

}
