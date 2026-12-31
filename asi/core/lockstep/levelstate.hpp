// Copyright © 2026 Konstantin Köppe and Dominik König (Mellow Fellows) and contributors (see CONTRIBUTORS)
// SPDX-License-Identifier: LicenseRef-MellowFellows-Noncommercial-1.0
// See LICENSE.md.
#pragma once

#include <cstdint>
#include <functional>
#include <string>

#include "core/base/names.hpp"

class ULevel;
class ULevelStreaming;
class UObject;
class UWorld;

namespace levelstate {

enum class Stage : uint8_t {
    Absent,
    LoadAsked,
    Loaded,
    ShowAsked,
    Shown,
    Hiding,
    Unloading,
};
Stage StageOf(ULevelStreaming const* level);
inline std::string WholeName(char const* text, int number) {
    std::string name = text ? text : "None";
    if (number > 0) name += "_" + std::to_string(number - 1);
    return name;
}
using names::LowerCase;
std::string NameKey(std::string name);
std::string const& NameOf(ULevelStreaming const* level);
char const* StageName(Stage stage);
Stage StageOfFlags(uint16_t flags);
inline bool AskedShown(Stage s) { return s == Stage::ShowAsked || s == Stage::Shown; }
inline bool Visible(Stage s) { return s == Stage::Shown || s == Stage::Hiding; }
inline bool Coming(Stage s) { return s == Stage::LoadAsked || s == Stage::ShowAsked; }
inline bool Shows(Stage s) { return AskedShown(s) || s == Stage::Hiding; }

bool EngineHolds(uint16_t flags);

void OnInPlaceLoad(wchar_t const* package, bool after);
void OnCollection();
unsigned Collections();
void Line(ULevelStreaming* level, char const* why);
bool LoadInFlight(ULevelStreaming* level);
bool ShowUnderWay();
std::string CollectionHeldBy();

bool NothingBrings(ULevelStreaming* level);
bool NeverComes(ULevelStreaming* level, unsigned callsAtAsk);
bool LiveHere(UObject* o, std::function<bool(ULevelStreaming*)> const& askedShown = {});

ULevel* PersistentLevel(UWorld* world);

}
