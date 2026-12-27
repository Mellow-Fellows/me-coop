// Copyright © 2026 Konstantin Köppe and Dominik König (Mellow Fellows) and contributors (see CONTRIBUTORS)
// SPDX-License-Identifier: LicenseRef-MellowFellows-Noncommercial-1.0
// See LICENSE.md.
#include "profileread.hpp"

#include <windows.h>

#include <intrin.h>

#include <cstdint>
#include <string>

#include "LESDK/Headers.hpp"
#include "common/engine.hpp"
#include "core/base/loader_guard.hpp"
#include "core/base/log.hpp"
#include "core/base/counters.hpp"
#include "recorder_items.hpp"

using namespace mecoop;

namespace profileread {

namespace {

constexpr uintptr_t kGetOptionSlotRva = 0x122cf18;
constexpr uintptr_t kGetOptionRva = 0xa036d0;
constexpr uintptr_t kGateReturnRva = 0xabfe80;
constexpr int32_t kDialogModeOption = 1;
constexpr int32_t kTutorialsOption = 4;

using GetOptionFn = uint64_t (*)(void* profile, int32_t option, int32_t* out);
GetOptionFn g_original = nullptr;
void** g_slot = nullptr;

bool g_gate = false;
int32_t g_gateAnswer = 1;
bool g_sessionOff = false;
bool g_plantMovie = false;
unsigned g_gateAnswers = 0, g_gateLines = 0, g_movieAnswers = 0, g_movieLines = 0;

uintptr_t Base() {
    return reinterpret_cast<uintptr_t>(GetModuleHandleW(nullptr));
}

bool WriteSlot(void** slot, void* fn) {
    DWORD old;
    if (!VirtualProtect(slot, sizeof(void*), PAGE_READWRITE, &old)) return false;
    *slot = fn;
    VirtualProtect(slot, sizeof(void*), old, &old);
    return true;
}

uint64_t GetOptionHook(void* profile, int32_t option, int32_t* out) {
    loaderguard::Frame frame;
    uint64_t const result = g_original(profile, option, out);
    if (!out) return result;
    if (option == kDialogModeOption) {
        if (g_plantMovie) *out = 1;
        if (g_sessionOff && *out != 0) {
            int32_t const own = *out;
            *out = 0;
            ++g_movieAnswers;
            counters::Add("profile: the dialogue mode's read answered normal in a session", {}, "the profile's own %d", own);
            if (g_movieLines++ < 20) Log("profile: a read of the dialogue mode answered normal (the profile's own %d, left as it is): a session", own);
        }
    }
    if (option == kTutorialsOption && reinterpret_cast<uintptr_t>(_ReturnAddress()) == Base() + kGateReturnRva) {
        if (g_gate) {
            int32_t const own = *out;
            *out = g_gateAnswer;
            ++g_gateAnswers;
            if (g_gateAnswer) counters::Add("tutorial: the gate's read of option 4 answered on", {}, "the profile's own %d", own);
            else counters::Add("tutorial: the gate's read of option 4 answered off", {}, "the profile's own %d", own);
            if (g_gateLines++ < 20)
                Log("tutorial: ShowTutorial's read of option 4 answered %s (the profile's own %d, left as it is): the test knob (a player's in a session "
                    "takes the host's answer over it)",
                    g_gateAnswer ? "on" : "off", own);
        }
        if (rec::OnTutorialGate(out) == rec::TutorialGateAsk::NoAnswer) *out = 0;
    }
    return result;
}

bool Wanted() {
    return g_gate || g_sessionOff || g_plantMovie;
}

bool Apply() {
    if (Wanted() == (g_slot != nullptr)) return true;
    if (!g_slot) {
        if (!loaderguard::Available())
            return Log("profile: WARNING the loader has no MECoopLoaderEnter/Leave (older loader): the profile's GetOption slot not wrapped"), false;
        auto** slot = reinterpret_cast<void**>(Base() + kGetOptionSlotRva);
        auto const held = reinterpret_cast<uintptr_t>(*slot);
        if (held != Base() + kGetOptionRva)
            return Log("profile: WARNING the profile's GetOption slot holds rva 0x%llx, not the supported build's 0x%llx (another module's wrap?): "
                       "not wrapped",
                       static_cast<unsigned long long>(held - Base()), static_cast<unsigned long long>(kGetOptionRva)),
                   false;
        g_original = reinterpret_cast<GetOptionFn>(held);
        if (!WriteSlot(slot, reinterpret_cast<void*>(&GetOptionHook))) return Log("profile: WARNING the profile's GetOption slot couldn't be written"), false;
        g_slot = slot;
        Log("profile: the profile's GetOption slot (rva 0x%llx) wrapped: our answers on, the profile's options untouched",
            static_cast<unsigned long long>(kGetOptionSlotRva));
        return true;
    }
    if (*g_slot == reinterpret_cast<void*>(&GetOptionHook)) {
        WriteSlot(g_slot, reinterpret_cast<void*>(g_original));
        Log("profile: the profile's GetOption slot put back: no answer of ours wanted");
    } else {
        Log("profile: WARNING the profile's GetOption slot holds another wrap than ours at its put-back: left as it is");
    }
    g_slot = nullptr;
    return true;
}

int ReadDialogMode(int* own) {
    UObject* profile = nullptr;
    if (APlayerController* pc = LocalPlayerController(); pc && pc->WorldInfo && pc->WorldInfo->IsA(ABioWorldInfo::StaticClass())) {
        ABioWorldInfo_execGetBioGamerProfile_Parms p{};
        CallFunction(pc->WorldInfo, L"GetBioGamerProfile", &p, true);
        profile = p.ReturnValue;
    }
    if (!profile) return -1;
    UBioGamerProfile_execGetOption_Parms get{};
    get.i_nOptionType = kDialogModeOption;
    CallFunction(profile, L"GetOption", &get, true);
    if (own) *own = static_cast<UBioGamerProfile*>(profile)->m_GameOptions.m_nDialogMode;
    return get.i_nOptionValue;
}

}

void SessionMovieModeOff(bool on, char const* why) {
    if (on == g_sessionOff) return;
    g_sessionOff = on;
    bool const applied = Apply();
    int own = -1;
    int const read = ReadDialogMode(&own);
    Log("profile: the dialogue's movie mode %s (%s): option 1 reads %d, the profile's own %d", on ? "answered off for the session" : "the profile's own again",
        why, read, own);
    if (on && !applied)
        Log("profile: WARNING the session's rules couldn't take the profile's GetOption slot: a profile in movie mode keeps it, and the tutorial steps' "
            "gate isn't the host's");
}

bool TutorialGate(bool on, int32_t answer) {
    g_gate = on, g_gateAnswer = answer;
    return Apply();
}

int32_t TutorialGateAnswer() {
    return g_gateAnswer;
}

bool TutorialGateOn() {
    return g_gate && g_slot;
}

unsigned TutorialGateAnswers() {
    return g_gateAnswers;
}

char const* SlotText() {
    if (!loaderguard::Available()) return "unread";
    auto const held = reinterpret_cast<uintptr_t>(*reinterpret_cast<void**>(Base() + kGetOptionSlotRva));
    return held == Base() + kGetOptionRva ? "original" : held == reinterpret_cast<uintptr_t>(&GetOptionHook) ? "ours" : "other";
}

void Command(std::string const& arg) {
    if (arg == "test moviemode on" || arg == "test moviemode off") {
        g_plantMovie = arg == "test moviemode on";
        Apply();
        return Log("profile: test: the profile's own dialogue mode read as %s", g_plantMovie ? "movie (a plant: the profile untouched)" : "the profile's");
    }
    if (!arg.empty() && arg != "status") return Log("usage: profile [status] | profile test moviemode on|off");
    int own = -1;
    int const read = ReadDialogMode(&own);
    Log("profile: status option1=%d own=%d slot=%s sessionoff=%s plant=%s answered=%u", read, own, SlotText(), g_sessionOff ? "on" : "off",
        g_plantMovie ? "on" : "off", g_movieAnswers);
}

void Uninstall() {
    g_gate = g_sessionOff = g_plantMovie = false;
    if (g_slot) Apply();
}

}
