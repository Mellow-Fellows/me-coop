// Copyright © 2026 Konstantin Köppe and Dominik König (Mellow Fellows) and contributors (see CONTRIBUTORS)
// SPDX-License-Identifier: LicenseRef-MellowFellows-Noncommercial-1.0
// See LICENSE.md.
#include "hotbar.hpp"

#include <windows.h>

#include <array>
#include <cerrno>
#include <cstdio>
#include <cstring>
#include <map>
#include <string>

#include "common/engine.hpp"
#include "core/base/log.hpp"
#include "core/base/reflect.hpp"
#include "core/lockstep/lockstep.hpp"
#include "net.hpp"

using namespace mecoop;

namespace hotbar {
namespace {

constexpr int kSlots = 12;
using Layout = std::array<std::string, kSlots>;

struct {
    std::map<std::string, Layout> store;
    bool loaded = false;
    bool unreadable = false;
    bool dirty = false;
    UFunction* handleEvent = nullptr;
    std::string applied;
    unsigned repeats = 0;
} g;

std::wstring StorePath() {
    return DataDir() + L"hotbar.txt";
}

int NameIndex(SFXName const& name) {
    int index = -1;
    memcpy(&index, &name, sizeof index);
    return index;
}

std::string NameText(SFXName const& name) {
    char const* text = name.GetName();
    return text ? text : "";
}

void Load() {
    g.loaded = true;
    g.unreadable = false;
    g.store.clear();
    FILE* f = _wfopen(StorePath().c_str(), L"r");
    if (!f && errno == ENOENT) return Log("hotbar: no store yet (%s): every companion's bar starts empty", ToUtf8(StorePath()).c_str());
    if (!f) {
        g.unreadable = true;
        return Log("hotbar: WARNING the store %s couldn't be read (errno %d): the bars start empty and it isn't overwritten", ToUtf8(StorePath()).c_str(), errno);
    }
    char line[2048];
    while (fgets(line, sizeof line, f)) {
        char* save = nullptr;
        char* tag = strtok_s(line, " \t\r\n", &save);
        if (!tag || tag[0] == '#') continue;
        Layout layout;
        for (std::string& slot : layout) {
            char* word = strtok_s(nullptr, " \t\r\n", &save);
            if (!word) break;
            slot = strcmp(word, "-") == 0 ? "" : word;
        }
        g.store[tag] = layout;
    }
    g.unreadable = ferror(f) != 0;
    fclose(f);
    if (g.unreadable) Log("hotbar: WARNING the store %s was read in part only: it isn't overwritten", ToUtf8(StorePath()).c_str());
    Log("hotbar: the store read: %zu companions' layouts", g.store.size());
}

void Save() {
    g.dirty = false;
    if (g.unreadable) return Log("hotbar: WARNING the store wasn't read, so the capture isn't written over it (%s)", ToUtf8(StorePath()).c_str());
    std::wstring const path = StorePath(), temp = path + L".new";
    FILE* f = _wfopen(temp.c_str(), L"w");
    if (!f) return Log("hotbar: WARNING the store's new file couldn't be opened (%s)", ToUtf8(temp).c_str());
    bool ok = fputs("# Player 2's power bar per companion: its tag, then 12 slots: '-' empty, '@-1'..'@-4' the grenade, heal,\n"
                    "# weapon power, armour emitter, else the power's name. Written by MECoopMod after each drop; kept across sessions.\n", f) >= 0;
    for (auto const& [tag, layout] : g.store) {
        ok = ok && fputs(tag.c_str(), f) >= 0;
        for (std::string const& slot : layout) ok = ok && fprintf(f, " %s", slot.empty() ? "-" : slot.c_str()) >= 0;
        ok = ok && fputc('\n', f) != EOF;
    }
    ok = fclose(f) == 0 && ok;
    if (!ok || !MoveFileExW(temp.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
        DWORD const error = ok ? GetLastError() : 0;
        DeleteFileW(temp.c_str());
        return Log("hotbar: WARNING the store couldn't be written (%s, error %lu): the old one stays", ToUtf8(path).c_str(), error);
    }
}

bool InHostsWorld() {
    return net::InHostsWorld();
}

ABioPlayerController* OurController() {
    APlayerController* pc = LocalPlayerController();
    return pc && pc->IsA(ABioPlayerController::StaticClass()) ? static_cast<ABioPlayerController*>(pc) : nullptr;
}

UBioPawnBehavior* BehaviourOf(APawn* pawn) {
    return pawn && pawn->IsA(ABioPawn::StaticClass()) ? static_cast<ABioPawn*>(pawn)->m_oBehavior : nullptr;
}

void Wanted(APawn* companion, int pawns[kSlots], int events[kSlots]) {
    for (int s = 0; s < kSlots; ++s) pawns[s] = events[s] = -1;
    UBioPawnBehavior* behaviour = BehaviourOf(companion);
    if (!behaviour) return;
    auto found = g.store.find(NameText(companion->Tag));
    if (found == g.store.end()) return;
    int const tag = NameIndex(companion->Tag);
    auto const& powers = behaviour->m_powers;
    for (int s = 0; s < kSlots; ++s) {
        std::string const& slot = found->second[s];
        int event = -1;
        bool have = false;
        if (slot.size() > 1 && slot[0] == '@') {
            event = atoi(slot.c_str() + 1), have = event >= -4 && event <= -1;
        } else if (!slot.empty()) {
            for (unsigned i = 0; i < powers.Count() && !have; ++i)
                if (UBioPower* p = powers.GetData()[i]; p && NameText(p->m_nmPower) == slot) event = static_cast<int>(i), have = true;
        }
        if (have) pawns[s] = tag, events[s] = event;
    }
}

}

bool Install() {
    g.handleEvent = static_cast<UFunction*>(EngineFindObject("SFXGame.BioSFHandler_PCHUD.HandleEvent"));
    return g.handleEvent != nullptr;
}

void FrameStart() {
    if (g.dirty) Save();
    if (!InHostsWorld()) return;
    if (!g.loaded) Load();
    ABioPlayerController* pc = OurController();
    if (!pc) return;
    APawn* const companion = net::PlayingOurCompanion() ? pc->Pawn : nullptr;
    int pawns[kSlots], events[kSlots];
    Wanted(companion, pawns, events);
    int written = 0;
    for (int s = 0; s < kSlots; ++s) {
        if (pc->lstHotKeyPawns[s] != pawns[s]) pc->lstHotKeyPawns[s] = pawns[s], ++written;
        if (pc->lstHotKeyEvents[s] != events[s]) pc->lstHotKeyEvents[s] = events[s], ++written;
    }
    UPlayerInput* input = pc->PlayerInput;
    if (input && input->IsA(UBioPlayerInput::StaticClass()) && NameIndex(static_cast<UBioPlayerInput*>(input)->MappedPower) != 0)
        memset(&static_cast<UBioPlayerInput*>(input)->MappedPower, 0, sizeof(SFXName)), ++written;
    std::string const applied = companion ? NameText(companion->Tag) : std::string("none");
    bool const changed = applied != g.applied;
    if (changed) g.repeats = 0;
    if (changed || (written && g.repeats++ < 20)) {
        std::string slots;
        for (int s = 0; s < kSlots; ++s)
            if (pawns[s] >= 0) slots += " [" + std::to_string(s) + "] " + std::to_string(events[s]);
        Log("hotbar: our bar %s%s (%d fields written)", companion ? ("is " + applied + "'s stored layout:").c_str() : "is empty (not on our companion)",
            companion ? (slots.empty() ? " empty" : slots.c_str()) : "", written);
    }
    g.applied = applied;
}

void OnScriptReturn(UObject*, FFrame* stack) {
    if (!g.handleEvent || !stack || stack->Node != g.handleEvent || !stack->Locals) return;
    if (*reinterpret_cast<unsigned char const*>(stack->Locals) != 14) return;
    if (!InHostsWorld() || !net::PlayingOurCompanion()) return;
    ABioPlayerController* pc = OurController();
    APawn* const companion = pc ? pc->Pawn : nullptr;
    UBioPawnBehavior* behaviour = BehaviourOf(companion);
    if (!behaviour) return;
    if (!g.loaded) Load();
    int const tag = NameIndex(companion->Tag);
    auto const& powers = behaviour->m_powers;
    auto resolves = [&](std::string const& name) {
        for (unsigned i = 0; i < powers.Count(); ++i)
            if (UBioPower* p = powers.GetData()[i]; p && NameText(p->m_nmPower) == name) return true;
        return false;
    };
    Layout const before = g.store[NameText(companion->Tag)];
    Layout layout;
    std::string text;
    for (int s = 0; s < kSlots; ++s) {
        int const event = pc->lstHotKeyEvents[s];
        if (pc->lstHotKeyPawns[s] == tag) {
            if (event < 0 && event >= -4) layout[s] = "@" + std::to_string(event);
            else if (event >= 0 && event < static_cast<int>(powers.Count()) && powers.GetData()[event]) layout[s] = NameText(powers.GetData()[event]->m_nmPower);
        } else if (!before[s].empty() && before[s][0] != '@' && !resolves(before[s])) {
            layout[s] = before[s];
        }
        if (!layout[s].empty()) text += " [" + std::to_string(s) + "] " + layout[s];
    }
    g.store[NameText(companion->Tag)] = layout;
    g.dirty = true;
    Log("hotbar: %s's layout captured after a drop:%s", NameText(companion->Tag).c_str(), text.empty() ? " empty" : text.c_str());
}

void Command(std::string const& arg) {
    if (arg.find("reload") != std::string::npos) {
        g.dirty = false;
        Load();
        g.applied = "?";
    }
    if (!g.loaded) Load();
    for (auto const& [tag, layout] : g.store) {
        std::string text;
        for (int s = 0; s < kSlots; ++s)
            if (!layout[s].empty()) text += " [" + std::to_string(s) + "] " + layout[s];
        Log("hotbar: store %s:%s", tag.c_str(), text.empty() ? " empty" : text.c_str());
    }
    Log("hotbar: store %zu companions' layouts (%s)", g.store.size(), ToUtf8(StorePath()).c_str());
}

}
