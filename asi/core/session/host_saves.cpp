// Copyright © 2026 Konstantin Köppe and Dominik König (Mellow Fellows) and contributors (see CONTRIBUTORS)
// SPDX-License-Identifier: LicenseRef-MellowFellows-Noncommercial-1.0
// See LICENSE.md.
#include "core/session/host_saves.hpp"

#include <windows.h>

#include <algorithm>
#include <set>
#include <utility>
#include <vector>

#include "core/base/log.hpp"
#include "core/session/copies.hpp"

namespace mecoop::host_saves {

namespace {

std::wstring (*g_saveFolder)() = nullptr;
std::optional<proto::SaveFile> g_held;

std::wstring ListFile() {
    return DataDir() + L"host-saves.txt";
}

std::vector<std::wstring> Listed() {
    std::vector<std::wstring> out;
    HANDLE h = CreateFileW(ListFile().c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr);
    if (h == INVALID_HANDLE_VALUE) return out;
    std::string text;
    char buf[4096];
    DWORD got = 0;
    while (ReadFile(h, buf, sizeof buf, &got, nullptr) && got) text.append(buf, got);
    CloseHandle(h);
    for (size_t at = 0; at < text.size();) {
        size_t end = text.find('\n', at);
        std::string line = text.substr(at, end == std::string::npos ? std::string::npos : end - at);
        at = end == std::string::npos ? text.size() : end + 1;
        if (!line.empty()) out.push_back(FromUtf8(line));
    }
    return out;
}

void Note(std::wstring const& file) {
    HANDLE h = CreateFileW(ListFile().c_str(), FILE_APPEND_DATA, 0, nullptr, OPEN_ALWAYS, 0, nullptr);
    if (h == INVALID_HANDLE_VALUE) {
        DWORD const error = GetLastError();
        return Log("net join: WARNING the host's save copy %s couldn't be listed (error %lu): it stays after the session", ToUtf8(file).c_str(), error);
    }
    std::string line = ToUtf8(file) + "\n";
    DWORD wrote = 0;
    WriteFile(h, line.data(), static_cast<DWORD>(line.size()), &wrote, nullptr);
    CloseHandle(h);
}

bool FolderThere(std::wstring const& path) {
    DWORD const is = GetFileAttributesW(path.c_str());
    return is != INVALID_FILE_ATTRIBUTES && (is & FILE_ATTRIBUTE_DIRECTORY);
}

DWORD MakeFolders(std::wstring const& folder, std::wstring* failed) {
    constexpr size_t kOurs = 5;
    std::vector<std::wstring> missing;
    for (std::wstring at = folder.substr(0, folder.size() - 1); !FolderThere(at);) {
        size_t const slash = at.find_last_of(L'\\');
        if (missing.size() == kOurs || slash == std::wstring::npos) return *failed = at, ERROR_PATH_NOT_FOUND;
        missing.push_back(at);
        at.resize(slash);
    }
    for (auto it = missing.rbegin(); it != missing.rend(); ++it) {
        if (CreateDirectoryW(it->c_str(), nullptr)) continue;
        DWORD const error = GetLastError();
        if (error == ERROR_ALREADY_EXISTS && FolderThere(*it)) continue;
        return *failed = *it, error;
    }
    return 0;
}

std::set<std::wstring> g_straysNamed;

}

void SetSaveFolder(std::wstring (*folder)()) { g_saveFolder = folder; }

bool Hold(proto::SaveFile const& save) {
    if (copies::Handled() >= save.orderedBefore) {
        g_held.reset();
        return false;
    }
    Log("net join: resync %u: the host's save came ahead of its channel 1 (%u of the %u packets sent before it here): held until they're in",
        save.sequence, copies::Handled(), save.orderedBefore);
    g_held = save;
    return true;
}

std::optional<proto::SaveFile> TakeDue() {
    if (!g_held || copies::Handled() < g_held->orderedBefore) return std::nullopt;
    Log("net join: resync %u: our channel 1 has the %u packets the host sent before its save: the save handled now", g_held->sequence,
        g_held->orderedBefore);
    return std::exchange(g_held, std::nullopt);
}

void DropHeld() { g_held.reset(); }

bool NameOk(std::string const& name) {
    return name.rfind('_') != std::string::npos && name.find_first_of("\\/.:") == std::string::npos;
}

char const* Write(proto::SaveFile const& save, std::string* local) {
    if (!g_saveFolder) return "no save folder is set";
    std::string const& name = save.name;
    std::wstring const root = g_saveFolder();
    if (root.empty()) {
        Log("net join: WARNING the host's save %s: Windows doesn't name our documents folder: not written", name.c_str());
        return "our game's save folder isn't known";
    }
    std::wstring const folder = root + FromUtf8(name.substr(0, name.rfind('_'))) + L"\\";
    std::wstring failed;
    if (DWORD const error = MakeFolders(folder, &failed)) {
        Log("net join: WARNING couldn't make the folder %s for the host's save (error %lu)", ToUtf8(failed).c_str(), error);
        return "the folder for the host's save couldn't be made here";
    }
    std::vector<std::wstring> listed = Listed();
    std::wstring file;
    local->clear();
    for (uint32_t n = save.sequence; n < save.sequence + 1000; ++n) {
        std::string const candidate = name + std::to_string(n);
        std::wstring const path = folder + FromUtf8(candidate) + L".pcsav";
        WIN32_FILE_ATTRIBUTE_DATA there{};
        if (!GetFileAttributesExW(path.c_str(), GetFileExInfoStandard, &there)) {
            DWORD const error = GetLastError();
            if (error == ERROR_FILE_NOT_FOUND || error == ERROR_PATH_NOT_FOUND) {
                *local = candidate, file = path;
                break;
            }
            if (g_straysNamed.insert(path).second) Log("net join: our save folder's %s can't be read (error %lu): skipped", candidate.c_str(), error);
            continue;
        }
        if (!g_straysNamed.insert(path).second) continue;
        SYSTEMTIME at{};
        FileTimeToSystemTime(&there.ftLastWriteTime, &at);
        bool const ours = std::find(listed.begin(), listed.end(), path) != listed.end();
        Log("net join: our save folder has %s (written %04u-%02u-%02u %02u:%02u UTC), %s: kept, the host's save goes under another name",
            candidate.c_str(), at.wYear, at.wMonth, at.wDay, at.wHour, at.wMinute,
            ours ? "a listed copy of ours not deleted yet" : "not one of our listed copies (delete it if it's an old copy of ours)");
    }
    if (local->empty()) {
        Log("net join: WARNING the host's save %s: no free copy name from %s%u on: not written", name.c_str(), name.c_str(), save.sequence);
        return "the host's save found no free copy name";
    }
    DWORD const size = static_cast<DWORD>(save.file.size());
    std::wstring const temp = file + L".tmp";
    HANDLE h = CreateFileW(temp.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, 0, nullptr);
    DWORD wrote = 0;
    char const* step = nullptr;
    if (h == INVALID_HANDLE_VALUE) step = "its new file";
    else if (!WriteFile(h, save.file.data(), size, &wrote, nullptr) || wrote != size) step = "its bytes";
    DWORD error = step ? GetLastError() : 0;
    if (h != INVALID_HANDLE_VALUE) CloseHandle(h);
    if (!step && !MoveFileExW(temp.c_str(), file.c_str(), 0)) {
        step = "its name";
        error = GetLastError();
    }
    if (step) {
        if (h != INVALID_HANDLE_VALUE) DeleteFileW(temp.c_str());
        Log("net join: WARNING couldn't write the host's save %s in %s: %s, error %lu", local->c_str(), ToUtf8(folder).c_str(), step, error);
        return "the host's save couldn't be written here";
    }
    if (std::find(listed.begin(), listed.end(), file) == listed.end()) Note(file);
    return nullptr;
}

bool Forget(char const* why) {
    g_straysNamed.clear();
    std::vector<std::wstring> files = Listed();
    if (files.empty()) return false;
    unsigned deleted = 0, gone = 0;
    std::vector<std::wstring> kept;
    for (std::wstring const& file : files) {
        if (DeleteFileW(file.c_str())) ++deleted;
        else if (GetLastError() == ERROR_FILE_NOT_FOUND || GetLastError() == ERROR_PATH_NOT_FOUND) ++gone;
        else kept.push_back(file), Log("net join: WARNING the host's save copy %s couldn't be deleted (error %lu)", ToUtf8(file).c_str(), GetLastError());
        if (size_t slash = file.find_last_of(L'\\'); slash != std::wstring::npos) RemoveDirectoryW(file.substr(0, slash).c_str());
    }
    DeleteFileW(ListFile().c_str());
    for (std::wstring const& file : kept) Note(file);
    Log("net join: the host's save copies in our save folder deleted (%s): %u deleted, %u gone already, %u kept", why, deleted, gone, static_cast<unsigned>(kept.size()));
    return deleted > 0;
}

}
