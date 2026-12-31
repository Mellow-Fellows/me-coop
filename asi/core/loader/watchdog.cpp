// Copyright © 2026 Konstantin Köppe and Dominik König (Mellow Fellows) and contributors (see CONTRIBUTORS)
// SPDX-License-Identifier: LicenseRef-MellowFellows-Noncommercial-1.0
// See LICENSE.md.
#include "core/loader/watchdog.hpp"

#include <tlhelp32.h>

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <initializer_list>
#include <vector>

#include "core/base/log.hpp"

namespace mecoop::watchdog {

using namespace stacks;

namespace {

constexpr ULONGLONG kFrameStartStallMs = 30000;
constexpr int kMaxThreads = 128;
DWORD g_gameThreadId = 0;
DWORD g_watchdogThreadId = 0;
Watch g_watch{};
RenderThreadTable g_render{};
bool g_renderProbe = false;
constexpr uintptr_t kRunnableThreadIdOffset = 0x2c;

alignas(16) uint8_t g_stackCopy[kStackCopyBytes + kStackSlack];

bool NamesGlobal(BYTE const* base, uintptr_t rva, std::initializer_list<BYTE> op, size_t immediate, uintptr_t target) {
    BYTE const* at = base + rva;
    if (memcmp(at, op.begin(), op.size())) return false;
    int32_t disp = 0;
    memcpy(&disp, at + op.size(), sizeof disp);
    return at + op.size() + 4 + immediate + disp == base + target;
}

int ReadInt(uintptr_t rva) {
    return *reinterpret_cast<int volatile const*>(reinterpret_cast<BYTE const*>(GetModuleHandleW(nullptr)) + rva);
}

void ReadRenderError(char* out, size_t size) {
    out[0] = 0;
    __try {
        auto const* base = reinterpret_cast<BYTE const*>(GetModuleHandleW(nullptr));
        wchar_t const* text = *reinterpret_cast<wchar_t const* const*>(base + g_render.error.rva);
        int const count = *reinterpret_cast<int const*>(base + g_render.error.rva + 8);
        if (!text || count <= 0) return;
        int const n = WideCharToMultiByte(CP_UTF8, 0, text, std::min(count, 130), out, static_cast<int>(size) - 1, nullptr, nullptr);
        out[n > 0 ? n : 0] = 0;
        for (char* c = out; *c; ++c)
            if (*c == '\r' || *c == '\n') *c = ' ';
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        snprintf(out, size, "(unreadable)");
    }
}

void LogThreadStack(DWORD id, bool game) {
    HANDLE thread = OpenThread(THREAD_SUSPEND_RESUME | THREAD_GET_CONTEXT | THREAD_QUERY_INFORMATION, FALSE, id);
    if (!thread) return Log("watchdog: thread %lu can't be opened", id);
    if (GetProcessIdOfThread(thread) != GetCurrentProcessId()) {
        CloseHandle(thread);
        return Log("watchdog: thread %lu ended", id);
    }
    uint64_t const start = ThreadStart(thread);
    CONTEXT c{};
    c.ContextFlags = CONTEXT_FULL;
    StackCopy stack = DumpCopy();
    if (SuspendThread(thread) == static_cast<DWORD>(-1)) {
        CloseHandle(thread);
        return Log("watchdog: thread %lu can't be suspended", id);
    }
    bool got = GetThreadContext(thread, &c) != 0;
    if (got) stack.Take(c.Rsp, kStackCopyBytes);
    ResumeThread(thread);
    CloseHandle(thread);
    if (!got) return Log("watchdog: thread %lu's registers can't be read", id);
    if (game)
        Log("watchdog: the game thread (%lu): rip 0x%llx, rsp 0x%llx", id, static_cast<unsigned long long>(c.Rip), static_cast<unsigned long long>(c.Rsp));
    Walk const w = WalkCopy(c, stack);
    char startName[300];
    DescribeCode(start, startName, sizeof startName);
    Log("watchdog: thread %lu%s, start %s: rip + %d frames walked by unwind data + %d scanned (code addresses on its stack), ended by %s",
        id, game ? " (the game thread)" : id == RenderThreadId() ? " (the render thread)" : "", startName, w.walked, w.scanned, w.end);
    LogFrames(id, w, false);
}

DWORD WINAPI Watchdog(void*) {
    g_watchdogThreadId = GetCurrentThreadId();
    uint64_t last = g_ticks.load();
    ULONGLONG since = GetTickCount64(), nextPoll = since + 1000;
    bool reported = false, focused = true;
    uint64_t lastFrame = g_frameTicks.load();
    ULONGLONG frameSince = since;
    bool frameReported = false;
    RECT clip{};
    GetClipCursor(&clip);
    for (;;) {
        ULONGLONG const before = GetTickCount64();
        if (before < nextPoll) {
            if (g_watch.wake) WaitForSingleObject(g_watch.wake, static_cast<DWORD>(nextPoll - before));
            else Sleep(static_cast<DWORD>(nextPoll - before));
        }
        if (g_watch.woken) g_watch.woken();
        if (GetTickCount64() < nextPoll) continue;
        nextPoll = std::max(nextPoll + 1000, GetTickCount64() + 1000);
        uint64_t now = g_ticks.load();
        ULONGLONG ms = GetTickCount64();
        if (now != last) {
            if (reported) {
                Log("watchdog: the game thread ticks again after %.1f s", (ms - since) / 1000.0);
                frameSince = ms;
            }
            last = now, since = ms, reported = false;
        } else if (!reported && ms - since >= g_watch.stopMs) {
            LogAllThreads((ms - since) / 1000.0, false);
            reported = true;
        }
        if (uint64_t const frame = g_frameTicks.load(); frame != lastFrame) {
            if (frameReported) Log("watchdog: the modules' frame start came again after %.1f s", (ms - frameSince) / 1000.0);
            lastFrame = frame, frameSince = ms, frameReported = false;
        } else if (frame && !frameReported && !reported && ms - frameSince >= kFrameStartStallMs) {
            LogAllThreads((ms - frameSince) / 1000.0, true);
            frameReported = true;
        }
        if (g_watch.poll) g_watch.poll(now, (ms - since) / 1000.0);
        DWORD pid = 0;
        GetWindowThreadProcessId(GetForegroundWindow(), &pid);
        bool ours = pid == GetCurrentProcessId();
        RECT c{};
        GetClipCursor(&c);
        static unsigned lines = 0;
        if (ours != focused && lines++ < 200) Log("watchdog: the game %s the focus", ours ? "has" : "lost");
        if (memcmp(&c, &clip, sizeof c) && lines++ < 200) Log("watchdog: the cursor's clip is now (%ld, %ld)-(%ld, %ld)", c.left, c.top, c.right, c.bottom);
        focused = ours, clip = c;
    }
}

}

DWORD RenderThreadId() {
    if (!g_renderProbe) return 0;
    auto const* base = reinterpret_cast<BYTE const*>(GetModuleHandleW(nullptr));
    uint64_t const object = *reinterpret_cast<uint64_t volatile const*>(base + g_render.thread.rva);
    MEMORY_BASIC_INFORMATION mbi;
    if (!object || !VirtualQuery(reinterpret_cast<void const*>(object), &mbi, sizeof mbi) || mbi.State != MEM_COMMIT ||
        object + kRunnableThreadIdOffset + 4 > reinterpret_cast<uint64_t>(mbi.BaseAddress) + mbi.RegionSize)
        return 0;
    return *reinterpret_cast<DWORD volatile const*>(object + kRunnableThreadIdOffset);
}

RenderState ReadRenderState() {
    RenderState s;
    if (!g_renderProbe) return s;
    s.known = true;
    s.healthy = ReadInt(g_render.healthy.rva), s.threaded = ReadInt(g_render.threaded.rva), s.reportGate = ReadInt(g_render.reportGate.rva),
    s.exiting = ReadInt(g_render.exiting.rva);
    s.thread = RenderThreadId();
    if (s.thread) {
        s.presence = "gone";
        if (HANDLE t = OpenThread(THREAD_QUERY_LIMITED_INFORMATION, FALSE, s.thread)) {
            DWORD code = 0;
            if (GetProcessIdOfThread(t) == GetCurrentProcessId() && GetExitCodeThread(t, &code) && code == STILL_ACTIVE) s.presence = "present";
            CloseHandle(t);
        }
    }
    ReadRenderError(s.error, sizeof s.error);
    return s;
}

void LogRenderState(RenderState const& s) {
    if (!s.known) return Log("watchdog: the render thread's state unknown (its probe is off)");
    Log("watchdog: the render thread: healthy %d, threaded rendering %d, report gate %d, exit requested %d; its thread %lu %s; the engine's error text \"%s\"",
        s.healthy, s.threaded, s.reportGate, s.exiting, s.thread, s.presence, s.error);
}

StackCopy DumpCopy() { return {g_stackCopy}; }

void LogAllThreads(double seconds, bool frameStartOnly) {
    std::vector<DWORD> ids{g_gameThreadId};
    DWORD const pid = GetCurrentProcessId(), self = GetCurrentThreadId();
    HANDLE snapshot = CreateToolhelp32Snapshot(TH32CS_SNAPTHREAD, 0);
    if (snapshot != INVALID_HANDLE_VALUE) {
        THREADENTRY32 entry{};
        entry.dwSize = sizeof entry;
        for (BOOL more = Thread32First(snapshot, &entry); more; more = Thread32Next(snapshot, &entry))
            if (entry.th32OwnerProcessID == pid && entry.th32ThreadID != self && entry.th32ThreadID != g_gameThreadId) ids.push_back(entry.th32ThreadID);
        CloseHandle(snapshot);
    } else {
        Log("watchdog: no thread snapshot: the game thread's stack alone");
    }
    size_t const total = ids.size();
    if (ids.size() > static_cast<size_t>(kMaxThreads)) ids.resize(kMaxThreads);
    if (frameStartOnly)
        Log("watchdog: the modules' frame start hasn't come for %.1f s while the client's tick still runs nested (the game thread loops in a wait inside its own processing, a load's or a movie's): the stacks of %zu of the game's %zu threads follow (the watchdog's own aside)",
            seconds, ids.size(), total);
    else
        Log("watchdog: the game thread hasn't ticked for %.1f s: the stacks of %zu of the game's %zu threads follow (the watchdog's own aside)", seconds,
            ids.size(), total);
    LogRenderState(ReadRenderState());
    for (size_t i = 0; i < ids.size(); ++i) LogThreadStack(ids[i], i == 0);
    Log("watchdog: the stacks end");
}

void Prepare(RenderThreadTable const& render) {
    g_gameThreadId = GetCurrentThreadId();
    g_render = render;
    stacks::Prepare();
    auto const* base = reinterpret_cast<BYTE const*>(GetModuleHandleW(nullptr));
    auto names = [&](std::initializer_list<BYTE> op, size_t immediate, RenderThreadTable::Global const& g) {
        return NamesGlobal(base, g.namedAt, op, immediate, g.rva);
    };
    static constexpr BYTE kLeaRbxRdi2c[] = {0x48, 0x8d, 0x5f, 0x2c};
    g_renderProbe = names({0xc7, 0x05}, 4, render.healthy) &&
                    names({0x48, 0x8d, 0x0d}, 0, render.error) &&
                    names({0xc7, 0x05}, 4, render.threaded) &&
                    names({0x48, 0x89, 0x05}, 0, render.thread) &&
                    names({0x8b, 0x05}, 0, render.exiting) &&
                    names({0x39, 0x05}, 0, render.reportGate) &&
                    !memcmp(base + render.threadIdLeaRva, kLeaRbxRdi2c, sizeof kLeaRbxRdi2c);
    if (g_renderProbe) Log("watchdog: the render thread's probe is on (the engine's flags checked at their instructions)");
    else Log("watchdog: WARNING the engine's render thread flags aren't where expected (another build?): its probe is off");
}

void Start(Watch const& watch) {
    g_watch = watch;
    if (HANDLE t = CreateThread(nullptr, 0, &Watchdog, nullptr, 0, nullptr)) CloseHandle(t);
}

DWORD GameThread() { return g_gameThreadId; }
DWORD OwnThread() { return g_watchdogThreadId; }

}
