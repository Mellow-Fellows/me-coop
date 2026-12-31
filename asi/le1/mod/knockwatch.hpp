// Copyright © 2026 Konstantin Köppe and Dominik König (Mellow Fellows) and contributors (see CONTRIBUTORS)
// SPDX-License-Identifier: LicenseRef-MellowFellows-Noncommercial-1.0
// See LICENSE.md.
#pragma once

#include <string>

class ABioPawn;
class AActor;
class APawn;
class UObject;
struct AActor_eventTakeDamage_Parms;
struct FFrame;

namespace knockwatch {

bool Install();
void Uninstall();

void FrameStart();
void OnScriptCall(UObject* self, FFrame* stack);
void OnScriptReturn(UObject* self, FFrame* stack);
void OnZeroHit(AActor* self, FFrame* stack, AActor_eventTakeDamage_Parms const& hit);

bool Watching();
bool May(ABioPawn* pawn);
bool Stranded(ABioPawn* pawn);
bool ClearInDoor(APawn* shepard, bool isPlayer);
std::string Who(APawn* pawn);
std::string Where();
std::string Calls();

void LogStats();
void NewSession();

class Site {
public:
    Site(char const* name, int line);
    ~Site();
    Site(Site const&) = delete;
    Site& operator=(Site const&) = delete;

private:
    char const* wasName_;
    int wasLine_;
};

}
