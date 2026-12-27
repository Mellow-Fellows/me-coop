// Copyright © 2026 Konstantin Köppe and Dominik König (Mellow Fellows) and contributors (see CONTRIBUTORS)
// SPDX-License-Identifier: LicenseRef-MellowFellows-Noncommercial-1.0
// See LICENSE.md.
#include "core/base/log.hpp"

#include <windows.h>

#include <atomic>
#include <cstdarg>
#include <cstdio>
#include <cstring>

#include "core/base/logqueue.hpp"

namespace mecoop {

namespace {

struct Writer {
    MECoopLoaderLogOpenFn* open = nullptr;
    MECoopLoaderLogTextFn* text = nullptr;
    MECoopLoaderLogCrashFn* crash = nullptr;
    MECoopLoaderLogHoldFn* hold = nullptr;
    MECoopLoaderLogLimitFn* limit = nullptr;
    MECoopLoaderLogStatsFn* stats = nullptr;
};
Writer g_writer;
std::atomic<MECoopLogFile*> g_file{nullptr};

constexpr size_t kText = logq::kMaxText + 1;

bool Resolve() {
    if (g_writer.text) return true;
    HMODULE self = nullptr;
    GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT, reinterpret_cast<LPCWSTR>(&Resolve),
                       &self);
    for (HMODULE module : {self, GetModuleHandleW(MECOOP_LOADER_FILE)}) {
        if (!module) continue;
        Writer w;
        w.open = reinterpret_cast<MECoopLoaderLogOpenFn*>(GetProcAddress(module, MECOOP_LOADER_LOGOPEN));
        w.text = reinterpret_cast<MECoopLoaderLogTextFn*>(GetProcAddress(module, MECOOP_LOADER_LOGTEXT));
        w.crash = reinterpret_cast<MECoopLoaderLogCrashFn*>(GetProcAddress(module, MECOOP_LOADER_LOGCRASH));
        w.hold = reinterpret_cast<MECoopLoaderLogHoldFn*>(GetProcAddress(module, MECOOP_LOADER_LOGHOLD));
        w.limit = reinterpret_cast<MECoopLoaderLogLimitFn*>(GetProcAddress(module, MECOOP_LOADER_LOGLIMIT));
        w.stats = reinterpret_cast<MECoopLoaderLogStatsFn*>(GetProcAddress(module, MECOOP_LOADER_LOGSTATS));
        if (w.open && w.text && w.crash && w.hold && w.limit && w.stats) {
            g_writer = w;
            return true;
        }
    }
    return false;
}

}

std::wstring ExeDir() {
    wchar_t path[MAX_PATH];
    DWORD len = GetModuleFileNameW(nullptr, path, MAX_PATH);
    std::wstring dir(path, len);
    return dir.substr(0, dir.find_last_of(L'\\') + 1);
}

std::wstring InstanceName() {
    wchar_t buf[32] = {};
    DWORD n = GetEnvironmentVariableW(L"MECOOP_INSTANCE", buf, 32);
    std::wstring name;
    for (DWORD i = 0; i < n && i < 32; ++i)
        if (iswalnum(buf[i])) name += buf[i];
    return name.empty() ? L"A" : name;
}

std::wstring DataDir(std::wstring_view sub) {
    std::wstring dir = ExeDir() + L"MECoop\\";
    CreateDirectoryW(dir.c_str(), nullptr);
    dir += InstanceName() + L"\\";
    CreateDirectoryW(dir.c_str(), nullptr);
    if (!sub.empty()) {
        dir.append(sub).append(L"\\");
        CreateDirectoryW(dir.c_str(), nullptr);
    }
    return dir;
}

std::string ToUtf8(std::wstring_view s) {
    if (s.empty()) return {};
    int n = WideCharToMultiByte(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), nullptr, 0, nullptr, nullptr);
    std::string out(n, '\0');
    WideCharToMultiByte(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), out.data(), n, nullptr, nullptr);
    return out;
}

std::wstring FromUtf8(std::string_view s) {
    if (s.empty()) return {};
    int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), nullptr, 0);
    std::wstring out(n, L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), out.data(), n);
    return out;
}

bool LogHasWriter() {
    return Resolve();
}

bool LogOpen(std::wstring const& path) {
    if (!Resolve()) {
        OutputDebugStringW(L"MECoop: no log writer in the loader (an older loader: restart the game)\n");
        return false;
    }
    MECoopLogFile* file = g_writer.open(path.c_str());
    g_file.store(file, std::memory_order_release);
    if (!file) OutputDebugStringW(L"MECoop: the log can't be opened: no log\n");
    return file != nullptr;
}

void LogClose() {
    g_file.store(nullptr, std::memory_order_release);
}

void Log(char const* fmt, ...) {
    MECoopLogFile* const file = g_file.load(std::memory_order_acquire);
    if (!file) return;
    SYSTEMTIME t;
    GetLocalTime(&t);
    char line[kText];
    int n = snprintf(line, kText, "%02u:%02u:%02u.%03u  ", t.wHour, t.wMinute, t.wSecond, t.wMilliseconds);
    if (n < 0) n = 0;
    va_list args;
    va_start(args, fmt);
    vsnprintf(line + n, kText - n, fmt, args);
    va_end(args);
    g_writer.text(file, line, strnlen(line, kText), static_cast<size_t>(n));
}

}

void MECoopSdkCheckFailed(char const* condition, char const* message, char const* file, int line) {
    static std::atomic<uint32_t> failed{0};
    uint32_t const n = failed.fetch_add(1, std::memory_order_relaxed) + 1;
    if (n > 20 && (n & (n - 1)) != 0) return;
    char const* const sdk = file ? strstr(file, "LESDK") : nullptr;
    mecoop::Log("sdk: WARNING a check of the SDK failed (%u so far): %s (%s) at %s:%d", n, condition ? condition : "?", message && *message ? message : "no message",
                sdk ? sdk : (file ? file : "?"), line);
}

namespace mecoop {

void LogCrash() {
    if (g_writer.crash) g_writer.crash();
}

MECoopLogFile* LogOwnFile() {
    return g_file.load(std::memory_order_acquire);
}

MECoopLogFile* LogFileAt(std::wstring const& path) {
    return Resolve() ? g_writer.open(path.c_str()) : nullptr;
}

void LogHold(MECoopLogFile* file, uint32_t ms, bool inside) {
    if (g_writer.hold) g_writer.hold(file, ms, inside ? MECOOP_LOG_HOLD_INSIDE : MECOOP_LOG_HOLD_OUTSIDE);
}

void LogLimit(MECoopLogFile* file, uint32_t bytes) {
    if (g_writer.limit) g_writer.limit(file, bytes);
}

bool LogStats(MECoopLogFile* file, MECoopLogStats* stats) {
    return g_writer.stats && g_writer.stats(file, stats);
}

}
