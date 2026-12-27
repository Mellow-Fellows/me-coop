// Copyright © 2026 Konstantin Köppe and Dominik König (Mellow Fellows) and contributors (see CONTRIBUTORS)
// SPDX-License-Identifier: LicenseRef-MellowFellows-Noncommercial-1.0
// See LICENSE.md.
#include "modules.hpp"

#include "core/base/log.hpp"

using namespace mecoop;

namespace mecoop::modules {
namespace {

ISharedProxyInterface* g_spi = nullptr;
ModuleGame g_game{};
std::wstring g_modulesDir;
std::wstring g_loadedDir;
unsigned g_generation = 0;
constexpr wchar_t const* kMod = L"MECoopMod.dll";
bool g_modLoaded = false;
bool g_refusalShown = false;

HWND GameWindow() {
    HWND found = nullptr;
    EnumWindows([](HWND w, LPARAM out) -> BOOL {
        DWORD pid = 0;
        GetWindowThreadProcessId(w, &pid);
        wchar_t name[128] = {};
        if (pid != GetCurrentProcessId() || !IsWindowVisible(w) || !GetClassNameW(w, name, 128) || !wcsstr(name, L"UWindowsClient")) return TRUE;
        *reinterpret_cast<HWND*>(out) = w;
        return FALSE;
    }, reinterpret_cast<LPARAM>(&found));
    return found;
}

DWORD WINAPI ShowRefusal(void*) {
    HWND game = nullptr;
    while (!(game = GameWindow())) Sleep(500);
    Log("load: the box that ME-Coop couldn't start opens over the game's window");
    MessageBoxW(game,
                L"ME-Coop couldn't start, so co-op isn't available. The game itself still works.\n\n"
                L"The game may have been changed by an update or another mod, or ME-Coop's files don't belong together. "
                L"Please install the newest version of ME-Coop. If that doesn't help, try it without other mods.\n\n"
                L"Details are in loader.log and dump.log, in the MECoop folder next to the game's exe.",
                L"ME-Coop", MB_OK | MB_ICONWARNING | MB_SETFOREGROUND);
    Log("load: the box is closed");
    return 0;
}

}

void TellCantStart() {
    if (g_refusalShown) return;
    g_refusalShown = true;
    HMODULE self = nullptr;
    GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_PIN, reinterpret_cast<LPCWSTR>(&ShowRefusal), &self);
    HANDLE const thread = self ? CreateThread(nullptr, 0, ShowRefusal, nullptr, 0, nullptr) : nullptr;
    Log("load: ME-Coop can't start: %s", thread ? "the player is told in a box once the game's window is up" : "the player couldn't be told (no thread)");
    if (thread) CloseHandle(thread);
}

static void TellRefusal(std::wstring const& name) {
    if (!g_modLoaded && _wcsicmp(name.c_str(), kMod) == 0) TellCantStart();
}

void Open(std::wstring const& exeDir, ISharedProxyInterface* spi, ModuleGame const& game) {
    g_spi = spi;
    g_game = game;
    g_modulesDir = exeDir + L"MECoop\\modules\\";
    g_loadedDir = g_modulesDir + L".loaded\\";
    CreateDirectoryW((exeDir + L"MECoop\\").c_str(), nullptr);
    CreateDirectoryW(g_modulesDir.c_str(), nullptr);
    CreateDirectoryW(g_loadedDir.c_str(), nullptr);

    WIN32_FIND_DATAW fd;
    HANDLE find = FindFirstFileW((g_loadedDir + L"*").c_str(), &fd);
    if (find != INVALID_HANDLE_VALUE) {
        do {
            if (!(fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)) DeleteFileW((g_loadedDir + fd.cFileName).c_str());
        } while (FindNextFileW(find, &fd));
        FindClose(find);
    }
    if (GetFileAttributesW((g_modulesDir + kMod).c_str()) == INVALID_FILE_ATTRIBUTES) {
        Log("load %s: not in the modules folder", ToUtf8(kMod).c_str());
        TellRefusal(kMod);
    }
}

std::wstring const& Folder() { return g_modulesDir; }

void Unload(ModuleFile& m) {
    if (!m.handle) return;
    if (g_game.beforeUnload) g_game.beforeUnload();
    if (m.unload) m.unload();
    FreeLibrary(m.handle);
    DeleteFileW(m.loadedPath.c_str());
    Log("unloaded %s", ToUtf8(m.name).c_str());
    m.handle = nullptr;
    m.unload = nullptr;
    m.processEvent = nullptr;
    m.processInternal = nullptr;
    m.clientTick = nullptr;
    m.nestedTick = nullptr;
    m.frameEnd = nullptr;
    m.mapLoad = nullptr;
    if (g_game.clear) g_game.clear(m);
}

void Load(ModuleFile& m) {
    std::wstring src = g_modulesDir + m.name;
    m.loadedPath = g_loadedDir + std::to_wstring(++g_generation) + L"_" + m.name;
    if (!CopyFileW(src.c_str(), m.loadedPath.c_str(), FALSE)) {
        Log("load %s: copy failed (%lu)", ToUtf8(m.name).c_str(), GetLastError());
        TellRefusal(m.name);
        return;
    }
    HMODULE h = LoadLibraryW(m.loadedPath.c_str());
    if (!h) {
        Log("load %s: LoadLibrary failed (%lu)", ToUtf8(m.name).c_str(), GetLastError());
        DeleteFileW(m.loadedPath.c_str());
        TellRefusal(m.name);
        return;
    }
    auto* load = reinterpret_cast<MECoopModuleLoadFn*>(GetProcAddress(h, MECOOP_MODULE_LOAD));
    auto* unload = reinterpret_cast<MECoopModuleUnloadFn*>(GetProcAddress(h, MECOOP_MODULE_UNLOAD));
    if (!load || !unload) {
        Log("load %s: missing %s/%s exports", ToUtf8(m.name).c_str(), MECOOP_MODULE_LOAD, MECOOP_MODULE_UNLOAD);
        FreeLibrary(h);
        DeleteFileW(m.loadedPath.c_str());
        TellRefusal(m.name);
        return;
    }
    if (!load(g_spi)) {
        Log("load %s: module Load returned false", ToUtf8(m.name).c_str());
        FreeLibrary(h);
        DeleteFileW(m.loadedPath.c_str());
        TellRefusal(m.name);
        return;
    }
    m.handle = h;
    if (_wcsicmp(m.name.c_str(), kMod) == 0) g_modLoaded = true;
    m.unload = unload;
    m.processEvent = reinterpret_cast<MECoopModuleProcessEventFn*>(GetProcAddress(h, MECOOP_MODULE_PROCESSEVENT));
    m.processInternal = reinterpret_cast<MECoopModuleProcessInternalFn*>(GetProcAddress(h, MECOOP_MODULE_PROCESSINTERNAL));
    m.clientTick = reinterpret_cast<MECoopModuleClientTickFn*>(GetProcAddress(h, MECOOP_MODULE_CLIENTTICK));
    m.nestedTick = reinterpret_cast<MECoopModuleNestedTickFn*>(GetProcAddress(h, MECOOP_MODULE_NESTEDTICK));
    m.frameEnd = reinterpret_cast<MECoopModuleFrameEndFn*>(GetProcAddress(h, MECOOP_MODULE_FRAMEEND));
    m.mapLoad = reinterpret_cast<MECoopModuleMapLoadFn*>(GetProcAddress(h, MECOOP_MODULE_MAPLOAD));
    if (g_game.resolve) g_game.resolve(m, h);
    Log("loaded %s (generation %u)", ToUtf8(m.name).c_str(), g_generation);
}

std::vector<std::pair<std::wstring, FILETIME>> ListDlls() {
    std::vector<std::pair<std::wstring, FILETIME>> out;
    WIN32_FIND_DATAW fd;
    HANDLE find = FindFirstFileW((g_modulesDir + L"*.dll").c_str(), &fd);
    if (find != INVALID_HANDLE_VALUE) {
        do {
            if (!(fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)) out.emplace_back(fd.cFileName, fd.ftLastWriteTime);
        } while (FindNextFileW(find, &fd));
        FindClose(find);
    }
    return out;
}

void Seen(ModuleFile& m, FILETIME const& writeTime) {
    m.seen = true;
    bool const changed = CompareFileTime(&m.writeTime, &writeTime) != 0;
    if ((!m.handle && !m.loadFailed) || changed) {
        if (m.handle) Log("reloading %s", ToUtf8(m.name).c_str());
        Unload(m);
        m.writeTime = writeTime;
        Load(m);
        m.loadFailed = !m.handle;
        if (m.loadFailed) Log("load %s: failed; tried again when its file changes", ToUtf8(m.name).c_str());
    }
}

void Gone(ModuleFile& m) {
    if (m.handle) Unload(m);
    m.loadFailed = false;
}

}
