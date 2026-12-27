// Copyright © 2026 Konstantin Köppe and Dominik König (Mellow Fellows) and contributors (see CONTRIBUTORS)
// SPDX-License-Identifier: LicenseRef-MellowFellows-Noncommercial-1.0
// See LICENSE.md.
#pragma once

#include <windows.h>

#include <string>
#include <utility>
#include <vector>

#include "core/base/module_api.hpp"

namespace mecoop::modules {

struct ModuleFile {
    std::wstring name;
    FILETIME writeTime{};
    HMODULE handle = nullptr;
    std::wstring loadedPath;
    MECoopModuleUnloadFn* unload = nullptr;
    MECoopModuleProcessEventFn* processEvent = nullptr;
    MECoopModuleProcessInternalFn* processInternal = nullptr;
    MECoopModuleClientTickFn* clientTick = nullptr;
    MECoopModuleNestedTickFn* nestedTick = nullptr;
    MECoopModuleFrameEndFn* frameEnd = nullptr;
    MECoopModuleMapLoadFn* mapLoad = nullptr;
    bool seen = false;
    bool loadFailed = false;
};

struct ModuleGame {
    void (*beforeUnload)();
    void (*resolve)(ModuleFile& m, HMODULE h);
    void (*clear)(ModuleFile& m);
};

void Open(std::wstring const& exeDir, ISharedProxyInterface* spi, ModuleGame const& game);
void TellCantStart();
std::wstring const& Folder();

void Load(ModuleFile& m);
void Unload(ModuleFile& m);

std::vector<std::pair<std::wstring, FILETIME>> ListDlls();
void Seen(ModuleFile& m, FILETIME const& writeTime);
void Gone(ModuleFile& m);

template <class M>
void Scan(std::vector<M>& set) {
    for (M& m : set) m.seen = false;
    for (auto const& [name, writeTime] : ListDlls()) {
        M* m = nullptr;
        for (M& existing : set)
            if (_wcsicmp(existing.name.c_str(), name.c_str()) == 0) m = &existing;
        if (!m) {
            m = &set.emplace_back();
            m->name = name;
        }
        Seen(*m, writeTime);
    }
    for (M& m : set)
        if (!m.seen) Gone(m);
}

}
