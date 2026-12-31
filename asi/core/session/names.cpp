// Copyright © 2026 Konstantin Köppe and Dominik König (Mellow Fellows) and contributors (see CONTRIBUTORS)
// SPDX-License-Identifier: LicenseRef-MellowFellows-Noncommercial-1.0
// See LICENSE.md.
#include "core/session/names.hpp"

#include <windows.h>

#include <fstream>
#include <iterator>

#include "core/base/log.hpp"
#include "core/ui/text.hpp"

using namespace mecoop;

namespace names {
namespace {

constinit Game g_game;

std::wstring g_own;
bool g_ownLoaded = false;
std::wstring g_partner;
bool g_host = false;
bool g_fixed = false;

std::wstring NameFile() {
    return DataDir() + L"name.txt";
}

bool Drawn(wchar_t c) {
    if (c >= 0x20 && c <= 0x7E) return true;
    if (c >= 0xA1 && c <= 0xFF) return c != 0xAC && c != 0xAD;
    if (c >= 0x100 && c <= 0x17E) return true;
    return c == 0x401 || c == 0x451 || (c >= 0x410 && c <= 0x44F);
}

std::wstring Marked(wchar_t marker, std::wstring const& name, text::Id role) {
    return std::wstring(1, marker) + (name.empty() ? text::W(role) : name) + L'\x03';
}

constexpr text::Id kHostRole = text::Id::RoleHost, kPartnerRole = text::Id::RolePartner;

wchar_t MarkerOf(int slot) {
    return slot == 0 ? L'\x01' : slot == 2 ? L'\x04' : L'\x02';
}

}

void SetGame(Game const& game) { g_game = game; }

bool Ready() {
    if (g_game.ownSlot && g_game.sendOwnName && g_game.lobby) return true;
    Log("names: ERROR the game's session isn't set (names::SetGame)");
    return false;
}

std::wstring Host() {
    return Marked(L'\x01', g_host ? Own() : g_partner, kHostRole);
}

std::wstring Partner() {
    if (g_host || g_game.ownSlot() != 2) return Marked(L'\x02', g_host ? g_partner : Own(), kPartnerRole);
    return Marked(MarkerOf(2), Own(), text::Id::RolePlayer3);
}

std::wstring Other() {
    return g_host ? Partner() : Host();
}

std::wstring Player(bool host, std::string const& utf8) {
    return host ? Marked(L'\x01', Filter(FromUtf8(utf8)), kHostRole) : Marked(L'\x02', Filter(FromUtf8(utf8)), kPartnerRole);
}

std::wstring Slot(int slot, std::string const& utf8) {
    return Marked(MarkerOf(slot == 2 ? 2 : 1), Filter(FromUtf8(utf8)), slot == 2 ? text::Id::RolePlayer3 : kPartnerRole);
}

void NewSession(bool host) {
    g_host = host;
    if (!g_partner.empty()) Log("names: the last session's partner name \"%s\" dropped: a new session", ToUtf8(g_partner).c_str());
    g_partner.clear();
    g_fixed = false;
    LoadOwn();
}

std::wstring Dot(int slot) {
    return std::wstring(1, MarkerOf(slot)) + L"\x25CF\x03 ";
}

std::wstring Strip(std::wstring const& text) {
    std::wstring plain;
    bool icon = false, pixels = false;
    for (wchar_t c : text)
        if (c == 5) plain += L'[', icon = true;
        else if (c == 6) plain += L']', icon = pixels = false;
        else if (icon && c == L' ') pixels = true;
        else if (c > 4 && !pixels) plain += c;
    return plain;
}

std::string Plain(std::wstring const& text) {
    return ToUtf8(Strip(text));
}

std::wstring CapsMarked(std::wstring const& text) {
    std::wstring caps = text;
    bool icon = false;
    for (wchar_t& c : caps) {
        if (c == 5 || c == 6) icon = c == 5;
        if (c <= 6 || icon) continue;
        wchar_t up = c;
        CharUpperBuffW(&up, 1);
        if (Drawn(up)) c = up;
    }
    return caps;
}

std::wstring Caps(std::wstring const& text) {
    return CapsMarked(Strip(text));
}

std::wstring Filter(std::wstring const& text) {
    std::wstring out;
    for (size_t i = 0; i < text.size(); ++i) {
        wchar_t c = text[i];
        if (c >= 0xD800 && c <= 0xDBFF && i + 1 < text.size() && text[i + 1] >= 0xDC00 && text[i + 1] <= 0xDFFF) ++i, c = L'?';
        else if (c == 0xA0 || c == L'\t') c = L' ';
        else if (c < 0x20 || (c >= 0x7F && c <= 0x9F)) continue;
        else if (!Drawn(c)) c = L'?';
        out += c;
    }
    size_t const a = out.find_first_not_of(L' '), b = out.find_last_not_of(L' ');
    out = a == std::wstring::npos ? std::wstring() : out.substr(a, b - a + 1);
    if (out.size() > kMaxChars) out.resize(kMaxChars), out.erase(out.find_last_not_of(L' ') + 1);
    return out;
}

void LoadOwn() {
    g_ownLoaded = true;
    std::ifstream in(NameFile(), std::ios::binary);
    std::string text;
    if (in) std::getline(in, text);
    if (text.rfind("\xEF\xBB\xBF", 0) == 0) text.erase(0, 3);
    g_own = Filter(FromUtf8(text));
    if (!in) Log("names: no name.txt: our role's name shows");
    else Log("names: our name from name.txt: \"%s\"", ToUtf8(g_own).c_str());
}

std::wstring Own() {
    if (!g_ownLoaded) LoadOwn();
    return g_own;
}

std::wstring SetOwn(std::wstring const& text) {
    g_own = Filter(text), g_ownLoaded = true;
    if (g_own.empty()) {
        DeleteFileW(NameFile().c_str());
        Log("names: our name cleared: our role's name shows");
    } else {
        std::ofstream out(NameFile(), std::ios::binary | std::ios::trunc);
        out << ToUtf8(g_own) << "\n";
        Log("names: our name set to \"%s\"", ToUtf8(g_own).c_str());
        if (!out) Log("names: WARNING name.txt couldn't be written: the next session starts with the name the file has");
    }
    g_game.sendOwnName();
    return g_own;
}

void SetPartner(std::string const& utf8) {
    g_partner = Filter(FromUtf8(utf8));
    if (g_partner.empty()) Log("names: the partner named no name: its role's name shows");
    else Log("names: the partner's name \"%s\"", ToUtf8(g_partner).c_str());
}

void PartnerRenamed(std::string const& utf8, bool host) {
    std::wstring const name = Filter(FromUtf8(utf8));
    if (name == g_partner) return;
    Log("names: the %s renamed itself: \"%s\" (was \"%s\")", host ? "partner" : "host", ToUtf8(name).c_str(), ToUtf8(g_partner).c_str());
    g_partner = name;
}

std::wstring PartnerName() {
    return g_partner;
}

bool OwnChangeable() {
    session::LobbyInfo const l = g_game.lobby();
    return !((l.hosting || l.joining) && g_fixed);
}

void FixOwn(char const* why) {
    if (g_fixed) return;
    g_fixed = true;
    Log("names: our name \"%s\" is fixed for this session: %s", ToUtf8(Own()).c_str(), why);
}

void Command(std::string const& arg) {
    if (arg.empty())
        return Log("names: ours \"%s\", the partner's \"%s\"; shown: host \"%s\", partner \"%s\"", ToUtf8(Own()).c_str(),
                   ToUtf8(g_partner).c_str(), Plain(Host()).c_str(), Plain(Partner()).c_str());
    if (!OwnChangeable()) return Log("names: our name stays for this session (our load into it began): `name` refused");
    SetOwn(arg == "clear" ? std::wstring() : FromUtf8(arg));
}

}
