// Copyright © 2026 Konstantin Köppe and Dominik König (Mellow Fellows) and contributors (see CONTRIBUTORS)
// SPDX-License-Identifier: LicenseRef-MellowFellows-Noncommercial-1.0
// See LICENSE.md.
#pragma once

#include <cstdint>
#include <string>
#include <vector>

typedef struct _ENetHost ENetHost;

namespace reach {

struct Game {
    std::string (*release)() = nullptr;
    uint16_t (*protocol)() = nullptr;
};
void SetGame(Game const& game);

enum class Refused : uint8_t {
    None,
    NothingToPaste,
    IncompleteCode,
    HostsCode,
    ReplyCode,
    OtherRelease,
    EarlierCode,
    LobbyFull,
    NoSocket,
    NoHostToRejoin,
};
struct Refusal {
    Refused why = Refused::None;
    std::string theirs{}, ours{};
    explicit operator bool() const { return why != Refused::None; }
};
std::string Words(Refusal const& refusal);

void HostStarted(ENetHost* host, uint16_t port);
void HostStopping(ENetHost* host);
bool OnDatagram(ENetHost* host);
void Uninstall();

struct View {
    enum class Public { Off, Finding, Found, NotFound } pub = Public::Off;
    std::string address;
    uint16_t port = 0;
    enum class Forward { Off, Asking, Mapped, DoubleNat, NotAvailable } fwd = Forward::Off;
    char const* how = "";
    std::string Key() const;
};
View Current();

struct CodeView {
    enum class Own { Off, Making, Ready } own = Own::Off;
    std::string code;
    enum class Link { Idle, Connecting, Trying, Failed } link = Link::Idle;
    bool pasted = false;
    bool remembered = false;
    std::string friendName;
    std::vector<std::string> waiting;
    std::string Key() const;
};
CodeView Codes();

struct Remembered {
    bool any = false;
    bool host = false;
    bool thisRun = false;
    std::string name;
};
Remembered RememberedPartner();
Refusal JoinRemembered();
void ForgetPartner();
void HostPlayerIn(ENetHost* enetHost, uint32_t addressNetworkOrder, uint16_t port, uint64_t player, std::wstring const& name, int freeSlots, int admitted);
void HostPlayerGone(uint64_t player, int freeSlots);
void JoinedHost(ENetHost* enetHost, uint32_t addressNetworkOrder, uint16_t port);

Refusal PasteHostCode(std::string const& text);
Refusal PasteReply(std::string const& text);
bool TakeJoinPath(ENetHost** host, std::string* address, uint16_t* port);
void JoinCancel();
bool Admits(uint32_t addressNetworkOrder, uint16_t port);
void TestRestricted(bool on);
void TestKnob(std::string const& name, bool on);

}
