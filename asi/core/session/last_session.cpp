// Copyright © 2026 Konstantin Köppe and Dominik König (Mellow Fellows) and contributors (see CONTRIBUTORS)
// SPDX-License-Identifier: LicenseRef-MellowFellows-Noncommercial-1.0
// See LICENSE.md.
#include "core/session/last_session.hpp"

#include <windows.h>

#include <fstream>

#include "core/base/log.hpp"
#include "core/net/reach.hpp"
#include "core/session/protocol.hpp"

using namespace mecoop;

namespace last_session {
namespace {

std::wstring HostFile() {
    return DataDir() + L"last_host.txt";
}

std::wstring RoleFile() {
    return DataDir() + L"last_join.txt";
}

void RememberHost(std::string const& address) {
    std::ofstream out(HostFile(), std::ios::trunc);
    out << address << "\n";
}

void RememberRole(char const* role) {
    std::ofstream out(RoleFile(), std::ios::trunc);
    out << role << "\n";
    if (!out) return Log("menu: WARNING last_join.txt couldn't be written");
    Log("menu: the last session remembered: %s", role);
}

bool Exists(std::wstring const& file) {
    return GetFileAttributesW(file.c_str()) != INVALID_FILE_ATTRIBUTES;
}

}

std::string Host() {
    std::ifstream in(HostFile());
    std::string line;
    std::getline(in, line);
    return line;
}

std::string Role() {
    std::ifstream in(RoleFile());
    std::string line;
    std::getline(in, line);
    return line == "code" || line == "lan" || line == "hosted" ? line : std::string();
}

bool CanRejoin() {
    std::string const last = Role();
    return last == "code" || last == "lan";
}

bool CanForget() {
    return !Role().empty() || reach::RememberedPartner().any || Exists(HostFile());
}

void Forget() {
    reach::ForgetPartner();
    DeleteFileW(RoleFile().c_str());
    DeleteFileW(HostFile().c_str());
    Log("menu: the last session forgotten (last_join.txt, partner.txt, last_host.txt)");
}

std::optional<std::string> Record(session::LobbyInfo const& lobby) {
    if (lobby.hosting) return RememberRole("hosted"), std::nullopt;
    if (lobby.byCode) return RememberRole("code"), std::nullopt;
    RememberRole("lan");
    std::string address = lobby.address;
    if (lobby.port != proto::kDefaultPort) address += ":" + std::to_string(lobby.port);
    RememberHost(address);
    return address;
}

}
