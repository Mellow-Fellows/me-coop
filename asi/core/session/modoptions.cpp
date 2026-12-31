// Copyright © 2026 Konstantin Köppe and Dominik König (Mellow Fellows) and contributors (see CONTRIBUTORS)
// SPDX-License-Identifier: LicenseRef-MellowFellows-Noncommercial-1.0
// See LICENSE.md.
#include "core/session/modoptions.hpp"

#include <windows.h>

#include <charconv>
#include <string>

#include "core/base/log.hpp"

using namespace mecoop;

namespace modoptions {
namespace {

constexpr char kHeader[] = "# ME-Coop's own options, set on the game's Options screen.";

List g_list;
bool g_loaded = false, g_unread = false;

std::wstring StorePath() { return DataDir() + L"options.txt"; }

List& Loaded() {
    if (g_loaded) return g_list;
    g_loaded = true;
    HANDLE const file = CreateFileW(StorePath().c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    std::string text;
    DWORD error = 0;
    if (file != INVALID_HANDLE_VALUE) {
        char part[4096];
        DWORD got = 0;
        while (!(g_unread = !ReadFile(file, part, sizeof part, &got, nullptr)) && got) text.append(part, got);
        error = g_unread ? GetLastError() : 0;
        CloseHandle(file);
    } else if (error = GetLastError(); error != ERROR_FILE_NOT_FOUND) g_unread = true;
    if (g_unread) text.clear(), Log("options: WARNING our own options can't be read (%s, error %lu): the defaults count", ToUtf8(StorePath()).c_str(), error);
    g_list.lines.Read(text.empty() ? std::string(kHeader) : text);
    return g_list;
}

void Store() {
    std::wstring const path = StorePath(), temp = path + L".new";
    if (g_unread) return Log("options: WARNING our own options aren't written, as their file couldn't be read (%s): the choice holds until the game ends", ToUtf8(path).c_str());
    std::string const text = g_list.lines.Text();
    HANDLE const file = CreateFileW(temp.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    DWORD wrote = 0, error = 0;
    bool ok = file != INVALID_HANDLE_VALUE && WriteFile(file, text.data(), static_cast<DWORD>(text.size()), &wrote, nullptr) && wrote == text.size();
    if (!ok) error = GetLastError();
    if (file != INVALID_HANDLE_VALUE) CloseHandle(file);
    if (ok && !MoveFileExW(temp.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) ok = false, error = GetLastError();
    if (ok) return;
    DeleteFileW(temp.c_str());
    Log("options: WARNING our own options can't be written (%s, error %lu): the choice holds until the game ends", ToUtf8(path).c_str(), error);
}

std::string Here(List const& list) {
    switch (list.Where()) {
        case Place::Career: return "the career " + list.Career();
        case Place::Making: return "the new career";
        case Place::None: break;
    }
    return "no career";
}

void LogRules(char const* when) {
    List const& list = Loaded();
    Log("options: %s %s: replies=%d skips=%d", Here(list).c_str(), when, list.Value(kRules[0]), list.Value(kRules[1]));
}

}

void Add(Option const& personal) { Loaded().Add(personal); }

int Value(std::string_view key) {
    List const& list = Loaded();
    Option const* const o = list.Find(key);
    return o ? list.Value(*o) : 0;
}

bool Set(std::string_view key, int value) {
    List& list = Loaded();
    std::string const name(key);
    Option const* const o = list.Find(key);
    if (!o) return Log("options: %s isn't one of ours", name.c_str()), false;
    switch (list.Set(*o, value)) {
        case List::Answer::Same: return true;
        case List::Answer::NoSuchValue: return Log("options: %s has no choice %d", name.c_str(), value), false;
        case List::Answer::NoCareer: return Log("options: %s stays as it is: no career here to keep it", name.c_str()), false;
        case List::Answer::Set: break;
    }
    Log("options: %s=%d from now on, for %s", name.c_str(), value, o->kind == Kind::Personal ? "this PC" : Here(list).c_str());
    if (o->kind == Kind::Personal || list.Where() == Place::Career) Store();
    return true;
}

void MapLoads() { Loaded().Leaves(); }

void WorldComes(Place place, std::string_view career) {
    List& list = Loaded();
    if (place == Place::None && list.Where() == Place::None) return;
    list.WorldComes(place, career);
    LogRules("counts from here");
}

void MapFailed() {
    Loaded().Failed();
    LogRules("counts again");
}

void CareerMade(std::string_view career) {
    List& list = Loaded();
    std::string const before = list.lines.Text();
    list.Made(career);
    LogRules("is made");
    if (list.lines.Text() != before) Store();
}

void Command(std::string const& args) {
    List& list = Loaded();
    if (args == "reset all") {
        list.ForgetCareers();
        Store();
        return Log("options: every career's rules are back to the vote");
    }
    if (args.empty()) {
        LogRules("counts");
        for (Option const& o : list.Personal()) Log("options: %s=%d on this PC", o.key, list.Value(o));
        return;
    }
    size_t const space = args.find(' ');
    int value = 0;
    char const* const end = args.data() + args.size();
    if (space != std::string::npos)
        if (auto const [at, error] = std::from_chars(args.data() + space + 1, end, value); error == std::errc() && at == end) return void(Set(args.substr(0, space), value));
    Log("options: usage: option | option <key> <value> | option reset all");
}

}
