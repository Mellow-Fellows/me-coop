// Copyright © 2026 Konstantin Köppe and Dominik König (Mellow Fellows) and contributors (see CONTRIBUTORS)
// SPDX-License-Identifier: LicenseRef-MellowFellows-Noncommercial-1.0
// See LICENSE.md.
#include "text.hpp"

#include <windows.h>

#include <array>
#include <cwctype>
#include <iterator>

#include "common/log.hpp"

using namespace mecoop;

namespace text {
namespace {

constexpr size_t kCount = static_cast<size_t>(Id::Count);

struct Entry {
    Id id;
    char const* text;
};

#define T(id, s) Entry{Id::id, s},
constexpr Entry kEn[] = {
#include "text/en.inc"
};
constexpr Entry kFr[] = {
#include "text/fr.inc"
};
constexpr Entry kDe[] = {
#include "text/de.inc"
};
constexpr Entry kIt[] = {
#include "text/it.inc"
};
constexpr Entry kEs[] = {
#include "text/es.inc"
};
constexpr Entry kPl[] = {
#include "text/pl.inc"
};
constexpr Entry kRu[] = {
#include "text/ru.inc"
};
constexpr Entry kJa[] = {
#include "text/ja.inc"
};
#undef T

constexpr unsigned Args(char const* s) {
    unsigned bits = 0;
    for (; *s; ++s) {
        if (*s == '{') {
            if (s[1] >= '0' && s[1] <= '9' && s[2] == '}') bits |= 1u << (s[1] - '0'), s += 2;
            else if (s[1] == 'n' && s[2] == '}') bits |= 1u << 10, s += 2;
            else bits |= 1u << 15;
        } else if (*s == '}') {
            bits |= 1u << 15;
        }
    }
    return bits;
}

template <size_t N>
constexpr std::array<char const*, kCount> ById(Entry const (&entries)[N]) {
    std::array<char const*, kCount> out{};
    for (Entry const& e : entries) out[static_cast<size_t>(e.id)] = e.text;
    return out;
}

constexpr auto kEnById = ById(kEn);

template <size_t N>
constexpr int FirstBad(Entry const (&entries)[N]) {
    std::array<int, kCount> seen{};
    for (Entry const& e : entries) {
        size_t const i = static_cast<size_t>(e.id);
        if (++seen[i] > 1 || !e.text || !*e.text) return static_cast<int>(i);
        if (Args(e.text) != Args(kEnById[i]) || (Args(e.text) & (1u << 15))) return static_cast<int>(i);
    }
    for (size_t i = 0; i < kCount; ++i)
        if (seen[i] != 1) return static_cast<int>(i);
    return -1;
}

static_assert(FirstBad(kEn) == -1, "text/en.inc: every key once, no stray braces");
static_assert(FirstBad(kFr) == -1, "text/fr.inc: every key once, with the English text's arguments");
static_assert(FirstBad(kDe) == -1, "text/de.inc: every key once, with the English text's arguments");
static_assert(FirstBad(kIt) == -1, "text/it.inc: every key once, with the English text's arguments");
static_assert(FirstBad(kEs) == -1, "text/es.inc: every key once, with the English text's arguments");
static_assert(FirstBad(kPl) == -1, "text/pl.inc: every key once, with the English text's arguments");
static_assert(FirstBad(kRu) == -1, "text/ru.inc: every key once, with the English text's arguments");
static_assert(FirstBad(kJa) == -1, "text/ja.inc: every key once, with the English text's arguments");

constexpr std::array<std::array<char const*, kCount>, static_cast<size_t>(Lang::Count)> kTable = {
    kEnById, ById(kFr), ById(kDe), ById(kIt), ById(kEs), ById(kPl), ById(kRu), ById(kJa),
};

struct Code {
    wchar_t const* code;
    Lang lang;
};
constexpr Code kCodes[] = {
    {L"INT", Lang::En}, {L"FR", Lang::Fr}, {L"FE", Lang::Fr},   {L"DE", Lang::De}, {L"GE", Lang::De}, {L"IT", Lang::It}, {L"IE", Lang::It},
    {L"ES", Lang::Es},  {L"PL", Lang::Pl}, {L"PLPC", Lang::Pl}, {L"RU", Lang::Ru}, {L"RA", Lang::Ru}, {L"JA", Lang::Ja},
};

struct Read {
    std::string code;
    Lang lang = Lang::En;
    bool known = true;
};

Read ReadLanguage() {
    Read r;
    std::wstring const line = GetCommandLineW();
    std::wstring upper = line;
    for (wchar_t& c : upper) c = static_cast<wchar_t>(towupper(c));
    static constexpr wchar_t kArg[] = L"-OVERRIDELANGUAGE=";
    size_t at = upper.find(kArg);
    if (at == std::wstring::npos) return r;
    at += std::size(kArg) - 1;
    size_t const end = upper.find_first_of(L" \t\"", at);
    std::wstring const value = upper.substr(at, end == std::wstring::npos ? std::wstring::npos : end - at);
    r.code = ToUtf8(std::wstring_view(line).substr(at, value.size()));
    r.known = false;
    for (Code const& c : kCodes)
        if (value == c.code) r.lang = c.lang, r.known = true;
    return r;
}

Read const& Language() {
    static Read const r = ReadLanguage();
    return r;
}

template <typename Char>
std::basic_string<Char> Put(std::basic_string_view<Char> pattern, std::initializer_list<std::basic_string_view<Char>> args) {
    std::basic_string<Char> out;
    out.reserve(pattern.size() + 32);
    for (size_t i = 0; i < pattern.size(); ++i) {
        if (pattern[i] == '{' && i + 2 < pattern.size() && pattern[i + 1] >= '0' && pattern[i + 1] <= '9' && pattern[i + 2] == '}') {
            size_t const n = static_cast<size_t>(pattern[i + 1] - '0');
            if (n < args.size()) out += *(args.begin() + n);
            i += 2;
        } else {
            out += pattern[i];
        }
    }
    return out;
}

char const* Raw(Lang lang, Id id) {
    size_t const l = static_cast<size_t>(lang), i = static_cast<size_t>(id);
    if (l >= kTable.size() || i >= kCount) return "";
    char const* t = kTable[l][i];
    return t ? t : kEnById[i];
}

}

Lang Current() {
    return Language().lang;
}

std::string const& LauncherCode() {
    return Language().code;
}

char const* Name(Lang lang) {
    static constexpr char const* kNames[] = {"en", "fr", "de", "it", "es", "pl", "ru", "ja"};
    size_t const l = static_cast<size_t>(lang);
    return l < std::size(kNames) ? kNames[l] : "?";
}

std::string UIn(Lang lang, Id id, std::initializer_list<std::string_view> args) {
    return Put<char>(Raw(lang, id), args);
}

std::string U(Id id, std::initializer_list<std::string_view> args) {
    return UIn(Current(), id, args);
}

std::wstring W(Id id, std::initializer_list<std::wstring_view> args) {
    std::wstring const pattern = FromUtf8(Raw(Current(), id));
    return Put<wchar_t>(pattern, args);
}

void Command(std::string const& arg) {
    Read const& r = Language();
    if (arg.empty()) {
        Log("text: language %s (the command line's -OVERRIDELANGUAGE=%s%s), %zu texts in %zu languages", Name(r.lang),
            r.code.empty() ? "(none: English)" : r.code.c_str(), r.known ? "" : ", not a code of ours: English", kCount, kTable.size());
        return;
    }
    static constexpr char const* kKeys[] = {
#define T(id, en) #id,
#include "text/en.inc"
#undef T
    };
    for (size_t i = 0; i < kCount; ++i) {
        if (arg != kKeys[i]) continue;
        for (size_t l = 0; l < kTable.size(); ++l)
            Log("text: %s %s: %s", kKeys[i], Name(static_cast<Lang>(l)), Raw(static_cast<Lang>(l), static_cast<Id>(i)));
        return;
    }
    Log("text: no key %s", arg.c_str());
}

}
