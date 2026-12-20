// Copyright © 2026 Konstantin Köppe and Dominik König (Mellow Fellows) and contributors (see CONTRIBUTORS)
// SPDX-License-Identifier: LicenseRef-MellowFellows-Noncommercial-1.0
// See LICENSE.md.
#pragma once

#include <cstdint>
#include <string>
#include <vector>

class UBioSFPanel;

namespace uilock {

bool Install();
void Uninstall();

enum class Kind { Shared, Own };
struct Catch {
    std::vector<std::string> elements;
    std::vector<uint32_t> keys;
};
void MarkShared(UBioSFPanel* panel, Catch const& keep);
void CatchOwn(UBioSFPanel* panel, Catch const& keep);
void EndCatch(UBioSFPanel* panel, char const* why);
bool Wait(UBioSFPanel* panel, wchar_t const* note, bool passInput = false);
bool IsWaiting(UBioSFPanel const* panel);

struct Kept {
    std::string element;
    uint32_t key = 0;
    bool repeat = false;
};
std::vector<Kept> ResolveHeld(UBioSFPanel* panel);
void NewSession();
bool IsShared(UBioSFPanel const* panel);
bool AnySharedMark();
bool GivingBack();
void FrameStart();
bool OnMovieEvent(void* movie, void const* event);
void ReleaseAll(char const* why);

enum class End { Load, Owned, Unowned };
char const* EndName(End end);
class Owned {
public:
    explicit Owned(char const* what);
    ~Owned();
    Owned(Owned const&) = delete;
    Owned& operator=(Owned const&) = delete;
};
bool TakeEnd(UBioSFPanel const* panel, End* end);
struct SharedMark {
    UBioSFPanel* panel = nullptr;
    std::string tag;
    uint32_t serial = 0;
    unsigned events[16] = {};
};
std::vector<SharedMark> SharedMarks();
bool IsMarked(UBioSFPanel const* panel);
UBioSFPanel* MarkedPanel(char const* tag);

}
