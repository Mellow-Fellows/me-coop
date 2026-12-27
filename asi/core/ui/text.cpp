// Copyright © 2026 Konstantin Köppe and Dominik König (Mellow Fellows) and contributors (see CONTRIBUTORS)
// SPDX-License-Identifier: LicenseRef-MellowFellows-Noncommercial-1.0
// See LICENSE.md.
#include "core/ui/text.hpp"

#include <windows.h>

#include <cwctype>
#include <iterator>

#include "core/base/log.hpp"
#include "core/ui/text_table.hpp"

using namespace mecoop;

namespace text {
namespace {

constexpr size_t kCount = static_cast<size_t>(Id::Count);

#define T(id, s) Entry{static_cast<size_t>(Id::id), s},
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

constexpr char const* kKeys[] = {
#define T(id, en) #id,
#include "text/en.inc"
#undef T
};

constexpr ByKey<kCount> kEnByKey = ById<kCount>(kEn);
constexpr ByKey<kCount> kFrByKey = ById<kCount>(kFr);
constexpr ByKey<kCount> kDeByKey = ById<kCount>(kDe);
constexpr ByKey<kCount> kItByKey = ById<kCount>(kIt);
constexpr ByKey<kCount> kEsByKey = ById<kCount>(kEs);
constexpr ByKey<kCount> kPlByKey = ById<kCount>(kPl);
constexpr ByKey<kCount> kRuByKey = ById<kCount>(kRu);
constexpr ByKey<kCount> kJaByKey = ById<kCount>(kJa);

static_assert(FirstBad(kEn, kEnByKey) == -1, "core: text/en.inc: every key once, no stray braces");
static_assert(FirstBad(kFr, kEnByKey) == -1, "core: text/fr.inc: every key once, with the English text's arguments");
static_assert(FirstBad(kDe, kEnByKey) == -1, "core: text/de.inc: every key once, with the English text's arguments");
static_assert(FirstBad(kIt, kEnByKey) == -1, "core: text/it.inc: every key once, with the English text's arguments");
static_assert(FirstBad(kEs, kEnByKey) == -1, "core: text/es.inc: every key once, with the English text's arguments");
static_assert(FirstBad(kPl, kEnByKey) == -1, "core: text/pl.inc: every key once, with the English text's arguments");
static_assert(FirstBad(kRu, kEnByKey) == -1, "core: text/ru.inc: every key once, with the English text's arguments");
static_assert(FirstBad(kJa, kEnByKey) == -1, "core: text/ja.inc: every key once, with the English text's arguments");

constexpr ByLang kByLang = {
    kEnByKey.data(), kFrByKey.data(), kDeByKey.data(), kItByKey.data(),
    kEsByKey.data(), kPlByKey.data(), kRuByKey.data(), kJaByKey.data(),
};
constexpr Table kTable{kCount, kKeys, kByLang.data()};

constinit Game g_game;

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
    for (Code const& c : g_game.codes)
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

char const* Raw(Table const& table, Lang lang, size_t key) {
    return lang < Lang::Count && key < table.count ? table.byLang[static_cast<size_t>(lang)][key] : "";
}

bool LogKey(Table const& table, std::string const& name) {
    for (size_t i = 0; i < table.count; ++i) {
        if (name != table.keys[i]) continue;
        for (size_t l = 0; l < kByLang.size(); ++l)
            Log("text: %s %s: %s", table.keys[i], Name(static_cast<Lang>(l)), Raw(table, static_cast<Lang>(l), i));
        return true;
    }
    return false;
}

}

void SetGame(Game const& game) { g_game = game; }

bool Ready() {
    if (!g_game.codes.empty() && g_game.brandGame) return true;
    Log("text: ERROR the game's language codes or its name for the brand line aren't set (text::SetGame)");
    return false;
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

std::string U(Table const& table, size_t key, std::initializer_list<std::string_view> args) {
    return Put<char>(Raw(table, Current(), key), args);
}

std::wstring W(Table const& table, size_t key, std::initializer_list<std::wstring_view> args) {
    std::wstring const pattern = FromUtf8(Raw(table, Current(), key));
    return Put<wchar_t>(pattern, args);
}

std::string U(Id id, std::initializer_list<std::string_view> args) {
    return U(kTable, static_cast<size_t>(id), args);
}

std::wstring W(Id id, std::initializer_list<std::wstring_view> args) {
    return W(kTable, static_cast<size_t>(id), args);
}

std::string BrandLine() {
    return U(Id::BrandLine, {g_game.brandGame});
}

void Command(std::string const& arg) {
    Read const& r = Language();
    if (arg.empty()) {
        Log("text: language %s (the command line's -OVERRIDELANGUAGE=%s%s), %zu texts in %zu languages", Name(r.lang),
            r.code.empty() ? "(none: English)" : r.code.c_str(), r.known ? "" : ", not a code of ours: English",
            kCount + (g_game.own ? g_game.own->count : 0), kByLang.size());
        return;
    }
    if (!LogKey(kTable, arg) && !(g_game.own && LogKey(*g_game.own, arg))) Log("text: no key %s", arg.c_str());
}

}
