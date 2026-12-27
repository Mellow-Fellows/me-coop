// Copyright © 2026 Konstantin Köppe and Dominik König (Mellow Fellows) and contributors (see CONTRIBUTORS)
// SPDX-License-Identifier: LicenseRef-MellowFellows-Noncommercial-1.0
// See LICENSE.md.
#include "log_writer.hpp"

#include <windows.h>

#include <algorithm>
#include <atomic>
#include <cstdarg>
#include <cstdio>
#include <cstring>
#include <string>

#include "core/base/logqueue.hpp"

using namespace mecoop;
using namespace std::chrono_literals;

struct MECoopLogFile {
    MECoopLogFile(char* buffer, size_t capacity) : ring(buffer, capacity) {}
    std::wstring path;
    HANDLE handle = INVALID_HANDLE_VALUE;
    HANDLE wake = nullptr;
    DWORD threadId = 0;
    logq::Ring ring;
    std::atomic<ULONGLONG> holdUntil{0};
    std::atomic<ULONGLONG> holdInsideUntil{0};
    std::atomic<ULONGLONG> writeSince{0};
    std::atomic<bool> crash{false};
    logq::SpinLock crashWriters;
    std::atomic<uint32_t> writeFailures{0};
    char writerScratch[logq::kMaxLine];
    char drainScratch[logq::kMaxLine];
};

namespace {

constexpr size_t kCapacity = size_t{4} << 20;
constexpr unsigned kMaxFiles = 8;

SRWLOCK g_openLock = SRWLOCK_INIT;
MECoopLogFile* g_files[kMaxFiles] = {};
std::atomic<unsigned> g_count{0};

bool WriteAll(MECoopLogFile& f, char const* bytes, size_t size) {
    while (size) {
        DWORD done = 0;
        DWORD const chunk = size > 0x10000000 ? 0x10000000 : static_cast<DWORD>(size);
        if (!WriteFile(f.handle, bytes, chunk, &done, nullptr) || !done) {
            f.writeFailures.fetch_add(1, std::memory_order_relaxed);
            return false;
        }
        bytes += done, size -= done;
    }
    return true;
}

void WriteSpan(MECoopLogFile& f, logq::Span const& span, char* scratch) {
    logq::Writes const w = logq::SplitAtLines(span, scratch, logq::kMaxLine);
    for (unsigned i = 0; i < w.count; ++i) WriteAll(f, w.data[i], w.size[i]);
}

void DrainHere(MECoopLogFile& f) {
    logq::Span span;
    while (f.ring.Take(&span, false, false)) {
        WriteSpan(f, span, f.drainScratch);
        f.ring.Done(span);
    }
}

void WriteNote(MECoopLogFile& f, char const* fmt, ...) {
    SYSTEMTIME t;
    GetLocalTime(&t);
    char line[512];
    int n = snprintf(line, sizeof line - 2, "%02u:%02u:%02u.%03u  ", t.wHour, t.wMinute, t.wSecond, t.wMilliseconds);
    if (n < 0) n = 0;
    va_list args;
    va_start(args, fmt);
    vsnprintf(line + n, sizeof line - 2 - n, fmt, args);
    va_end(args);
    size_t size = strnlen(line, sizeof line - 2);
    line[size++] = '\r';
    line[size++] = '\n';
    WriteAll(f, line, size);
}

void WriteHere(MECoopLogFile& f, char const* text, size_t size) {
    bool const locked = f.crashWriters.TryLockFor(2000ms);
    DrainHere(f);
    if (text) logq::ToFileBytes(text, size, [&f](char const* bytes, size_t n) { WriteAll(f, bytes, n); });
    if (locked) f.crashWriters.Unlock();
}

DWORD WINAPI WriterThread(void* parameter) {
    MECoopLogFile& f = *static_cast<MECoopLogFile*>(parameter);
    for (;;) {
        if (f.crash.load(std::memory_order_acquire)) return 0;
        ULONGLONG const now = GetTickCount64();
        ULONGLONG const hold = f.holdUntil.load(std::memory_order_relaxed);
        if (now < hold) {
            WaitForSingleObject(f.wake, static_cast<DWORD>(std::min<ULONGLONG>(hold - now, 1000)));
            continue;
        }
        logq::Span span;
        if (!f.ring.Take(&span, true, true)) {
            WaitForSingleObject(f.wake, 1000);
            continue;
        }
        f.writeSince.store(now ? now : 1, std::memory_order_relaxed);
        for (ULONGLONG t; (t = GetTickCount64()) < f.holdInsideUntil.load(std::memory_order_relaxed);)
            WaitForSingleObject(f.wake, static_cast<DWORD>(std::min<ULONGLONG>(f.holdInsideUntil.load(std::memory_order_relaxed) - t, 1000)));
        WriteSpan(f, span, f.writerScratch);
        f.writeSince.store(0, std::memory_order_relaxed);
        f.ring.Done(span);
    }
}

void NameThread(HANDLE thread) {
    using SetThreadDescriptionFn = HRESULT WINAPI(HANDLE, PCWSTR);
    if (HMODULE kernel = GetModuleHandleW(L"kernel32.dll"))
        if (auto* set = reinterpret_cast<SetThreadDescriptionFn*>(GetProcAddress(kernel, "SetThreadDescription"))) set(thread, L"MECoop log writer");
}

MECoopLogFile* Create(wchar_t const* path) {
    HANDLE handle = CreateFileW(path, FILE_APPEND_DATA, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (handle == INVALID_HANDLE_VALUE) return nullptr;
    SetFilePointerEx(handle, LARGE_INTEGER{}, nullptr, FILE_END);
    auto* buffer = static_cast<char*>(VirtualAlloc(nullptr, kCapacity, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE));
    HANDLE wake = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    if (!buffer || !wake) {
        if (buffer) VirtualFree(buffer, 0, MEM_RELEASE);
        if (wake) CloseHandle(wake);
        CloseHandle(handle);
        return nullptr;
    }
    auto* f = new MECoopLogFile(buffer, kCapacity);
    f->path = path;
    f->handle = handle;
    f->wake = wake;
    HANDLE thread = CreateThread(nullptr, 64 * 1024, &WriterThread, f, STACK_SIZE_PARAM_IS_A_RESERVATION, &f->threadId);
    if (!thread) {
        CloseHandle(wake);
        CloseHandle(handle);
        VirtualFree(buffer, 0, MEM_RELEASE);
        delete f;
        return nullptr;
    }
    NameThread(thread);
    CloseHandle(thread);
    return f;
}

struct ExitDrain {
    ExitDrain() = default;
    ExitDrain(ExitDrain const&) = delete;
    ExitDrain& operator=(ExitDrain const&) = delete;
    ~ExitDrain() {
        unsigned const count = g_count.load(std::memory_order_acquire);
        for (unsigned i = 0; i < count; ++i) {
            MECoopLogFile& f = *g_files[i];
            ULONGLONG const since = f.writeSince.load(std::memory_order_relaxed);
            if (since && GetTickCount64() - since > 1000) continue;
            f.crash.store(true, std::memory_order_release);
            f.ring.BreakIfStuck(50ms);
            if (!f.crashWriters.TryLockFor(50ms)) f.crashWriters.Break(), f.crashWriters.TryLock();
            f.ring.CloseWriter();
            f.ring.Abandon();
            DrainHere(f);
            f.crashWriters.Unlock();
        }
    }
};
ExitDrain g_exitDrain;

template <typename F>
void ForFiles(MECoopLogFile* file, F&& f) {
    if (file) return f(*file);
    unsigned const count = g_count.load(std::memory_order_acquire);
    for (unsigned i = 0; i < count; ++i) f(*g_files[i]);
}

}

namespace mecoop::logwriter {

MECoopLogFile* Open(wchar_t const* path) {
    if (!path || !*path) return nullptr;
    AcquireSRWLockExclusive(&g_openLock);
    MECoopLogFile* found = nullptr;
    unsigned const count = g_count.load(std::memory_order_relaxed);
    for (unsigned i = 0; i < count && !found; ++i)
        if (_wcsicmp(g_files[i]->path.c_str(), path) == 0) found = g_files[i];
    if (!found && count < kMaxFiles && (found = Create(path))) {
        g_files[count] = found;
        g_count.store(count + 1, std::memory_order_release);
    }
    ReleaseSRWLockExclusive(&g_openLock);
    return found;
}

void Line(MECoopLogFile* file, char const* text, size_t size, size_t stampSize) {
    if (!file || !text) return;
    MECoopLogFile& f = *file;
    if (size > logq::kMaxText) size = logq::kMaxText;
    if (f.crash.load(std::memory_order_acquire)) return WriteHere(f, text, size);
    logq::Ring::Pushed const pushed = f.ring.Push(text, size, stampSize);
    if (pushed.closed) return WriteHere(f, text, size);
    if (pushed.wake) SetEvent(f.wake);
}

void Crash() {
    unsigned const count = g_count.load(std::memory_order_acquire);
    for (unsigned i = 0; i < count; ++i) {
        MECoopLogFile& f = *g_files[i];
        bool const locked = f.crashWriters.TryLockFor(2000ms);
        if (f.crash.exchange(true, std::memory_order_acq_rel)) {
            if (locked) f.crashWriters.Unlock();
            continue;
        }
        bool const broken = f.ring.BreakIfStuck(200ms);
        f.ring.CloseWriter();
        SetEvent(f.wake);
        if (GetCurrentThreadId() != f.threadId)
            for (ULONGLONG const end = GetTickCount64() + 1000; f.ring.InFlight() && GetTickCount64() < end;) Sleep(1);
        size_t const abandoned = f.ring.Abandon();
        if (broken) WriteNote(f, "CRASH: log: this file's queue stayed locked for 200 ms (a thread stopped inside its copy): taken over");
        if (abandoned)
            WriteNote(f, "CRASH: log: this file's writer didn't finish writing %zu bytes in 1 s: they come after this report, or never",
                      abandoned);
        DrainHere(f);
        if (locked) f.crashWriters.Unlock();
    }
}

void Hold(MECoopLogFile* file, uint32_t ms, uint32_t mode) {
    ULONGLONG const until = ms ? GetTickCount64() + ms : 0;
    ForFiles(file, [until, mode](MECoopLogFile& f) {
        f.holdUntil.store(mode == MECOOP_LOG_HOLD_INSIDE ? 0 : until, std::memory_order_relaxed);
        f.holdInsideUntil.store(mode == MECOOP_LOG_HOLD_INSIDE ? until : 0, std::memory_order_relaxed);
        SetEvent(f.wake);
    });
}

void Limit(MECoopLogFile* file, uint32_t bytes) {
    ForFiles(file, [bytes](MECoopLogFile& f) { f.ring.SetLimit(bytes); });
}

bool Stats(MECoopLogFile* file, MECoopLogStats* stats) {
    if (!file || !stats || stats->size < sizeof(uint32_t)) return false;
    logq::Counts const c = file->ring.Read();
    ULONGLONG const now = GetTickCount64(), hold = file->holdUntil.load(std::memory_order_relaxed);
    MECoopLogStats s{};
    s.size = stats->size < sizeof s ? stats->size : static_cast<uint32_t>(sizeof s);
    s.capacity = static_cast<uint32_t>(c.capacity);
    s.limit = static_cast<uint32_t>(c.limit);
    s.peak = static_cast<uint32_t>(c.peak);
    s.queuedNow = static_cast<uint32_t>(c.queued - c.written);
    s.holdLeftMs = hold > now ? static_cast<uint32_t>(hold - now) : 0;
    s.writeFailures = file->writeFailures.load(std::memory_order_relaxed);
    s.crash = file->crash.load(std::memory_order_relaxed) ? 1 : 0;
    s.inFlight = c.inFlight ? 1 : 0;
    s.queued = c.queued, s.written = c.written, s.lines = c.lines, s.dropped = c.dropped, s.notes = c.notes;
    memcpy(stats, &s, s.size);
    return true;
}

}

MECOOP_MODULE_EXPORT MECoopLogFile* MECoopLoaderLogOpen(wchar_t const* path) {
    return mecoop::logwriter::Open(path);
}
MECOOP_MODULE_EXPORT void MECoopLoaderLogText(MECoopLogFile* file, char const* text, size_t size, size_t stampSize) {
    mecoop::logwriter::Line(file, text, size, stampSize);
}
MECOOP_MODULE_EXPORT void MECoopLoaderLogCrash() {
    mecoop::logwriter::Crash();
}
MECOOP_MODULE_EXPORT void MECoopLoaderLogHold(MECoopLogFile* file, uint32_t ms, uint32_t mode) {
    mecoop::logwriter::Hold(file, ms, mode);
}
MECOOP_MODULE_EXPORT void MECoopLoaderLogLimit(MECoopLogFile* file, uint32_t bytes) {
    mecoop::logwriter::Limit(file, bytes);
}
MECOOP_MODULE_EXPORT bool MECoopLoaderLogStats(MECoopLogFile* file, MECoopLogStats* stats) {
    return mecoop::logwriter::Stats(file, stats);
}
