// Copyright © 2026 Konstantin Köppe and Dominik König (Mellow Fellows) and contributors (see CONTRIBUTORS)
// SPDX-License-Identifier: LicenseRef-MellowFellows-Noncommercial-1.0
// See LICENSE.md.
#include "text.hpp"

#include "core/ui/text_table.hpp"

namespace text {
namespace {

constexpr size_t kCount = static_cast<size_t>(GameId::Count);

#define T(id, s) Entry{static_cast<size_t>(GameId::id), s},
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

static_assert(FirstBad(kEn, kEnByKey) == -1, "LE1: text/en.inc: every key once, no stray braces");
static_assert(FirstBad(kFr, kEnByKey) == -1, "LE1: text/fr.inc: every key once, with the English text's arguments");
static_assert(FirstBad(kDe, kEnByKey) == -1, "LE1: text/de.inc: every key once, with the English text's arguments");
static_assert(FirstBad(kIt, kEnByKey) == -1, "LE1: text/it.inc: every key once, with the English text's arguments");
static_assert(FirstBad(kEs, kEnByKey) == -1, "LE1: text/es.inc: every key once, with the English text's arguments");
static_assert(FirstBad(kPl, kEnByKey) == -1, "LE1: text/pl.inc: every key once, with the English text's arguments");
static_assert(FirstBad(kRu, kEnByKey) == -1, "LE1: text/ru.inc: every key once, with the English text's arguments");
static_assert(FirstBad(kJa, kEnByKey) == -1, "LE1: text/ja.inc: every key once, with the English text's arguments");

constexpr ByLang kByLang = {
    kEnByKey.data(), kFrByKey.data(), kDeByKey.data(), kItByKey.data(),
    kEsByKey.data(), kPlByKey.data(), kRuByKey.data(), kJaByKey.data(),
};
constexpr Table kTable{kCount, kKeys, kByLang.data()};

constexpr Code kCodes[] = {
    {L"INT", Lang::En}, {L"FR", Lang::Fr}, {L"FE", Lang::Fr},   {L"DE", Lang::De}, {L"GE", Lang::De}, {L"IT", Lang::It}, {L"IE", Lang::It},
    {L"ES", Lang::Es},  {L"PL", Lang::Pl}, {L"PLPC", Lang::Pl}, {L"RU", Lang::Ru}, {L"RA", Lang::Ru}, {L"JA", Lang::Ja},
};
[[maybe_unused]] bool const g_gameSet = (SetGame({kCodes, "Mass Effect 1", &kTable}), true);

}

std::string U(GameId id, std::initializer_list<std::string_view> args) {
    return U(kTable, static_cast<size_t>(id), args);
}

std::wstring W(GameId id, std::initializer_list<std::wstring_view> args) {
    return W(kTable, static_cast<size_t>(id), args);
}

}
