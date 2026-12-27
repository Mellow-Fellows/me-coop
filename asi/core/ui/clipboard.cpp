// Copyright © 2026 Konstantin Köppe and Dominik König (Mellow Fellows) and contributors (see CONTRIBUTORS)
// SPDX-License-Identifier: LicenseRef-MellowFellows-Noncommercial-1.0
// See LICENSE.md.
#include "core/ui/clipboard.hpp"

#include <windows.h>

#include <cstring>
#include <cwchar>

#include "core/base/log.hpp"

using namespace mecoop;

namespace clipboard {
namespace {

HWND OurWindow() {
    if (HWND w = GetActiveWindow()) return w;
    struct Find {
        DWORD pid;
        HWND found;
    } find{GetCurrentProcessId(), nullptr};
    EnumWindows(
        [](HWND w, LPARAM p) -> BOOL {
            auto* f = reinterpret_cast<Find*>(p);
            DWORD pid = 0;
            GetWindowThreadProcessId(w, &pid);
            if (pid != f->pid || !IsWindowVisible(w)) return TRUE;
            f->found = w;
            return FALSE;
        },
        reinterpret_cast<LPARAM>(&find));
    return find.found;
}

}

bool Copy(std::string const& text) {
    std::wstring const wide = FromUtf8(text);
    if (!OpenClipboard(OurWindow())) return Log("menu: WARNING the clipboard couldn't be opened (%lu)", GetLastError()), false;
    EmptyClipboard();
    HGLOBAL h = GlobalAlloc(GMEM_MOVEABLE, (wide.size() + 1) * sizeof(wchar_t));
    bool ok = false;
    if (h) {
        memcpy(GlobalLock(h), wide.c_str(), (wide.size() + 1) * sizeof(wchar_t));
        GlobalUnlock(h);
        ok = SetClipboardData(CF_UNICODETEXT, h) != nullptr;
        if (!ok) GlobalFree(h);
    }
    CloseClipboard();
    if (!ok) Log("menu: WARNING the code couldn't be put on the clipboard (%lu)", GetLastError());
    return ok;
}

std::string Text() {
    std::string text;
    if (!OpenClipboard(OurWindow())) return Log("menu: WARNING the clipboard couldn't be opened (%lu)", GetLastError()), text;
    if (HANDLE h = GetClipboardData(CF_UNICODETEXT)) {
        if (auto const* w = static_cast<wchar_t const*>(GlobalLock(h))) {
            std::wstring const wide(w, wcsnlen(w, 4096));
            GlobalUnlock(h);
            text = ToUtf8(wide);
        }
    }
    CloseClipboard();
    return text;
}

}
