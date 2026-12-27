// Copyright © 2026 Konstantin Köppe and Dominik König (Mellow Fellows) and contributors (see CONTRIBUTORS)
// SPDX-License-Identifier: LicenseRef-MellowFellows-Noncommercial-1.0
// See LICENSE.md.
#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include "core/session/agree.hpp"
#include "core/session/agreement.hpp"
#include "core/ui/text.hpp"

namespace agree {
namespace inner {

namespace agreement = mecoop::agreement;
namespace proto = mecoop::proto;
using agreement::Pick;
using proto::AgreePress;
using proto::ConvPlace;

struct TalkPart {
    Pick pick;
    bool skip = false;
    uint8_t skipCommand = 0;
    bool viewKnown = false, wheel = false;
    ConvPlace round;
    uint32_t viewTag = 0;
    bool out = false, outByHeld = false;
    std::string outWhy;
};
struct BoxPart {
    bool out = false;
    std::string outWhy;
};
struct Other {
    uint8_t slot = 0;
    uint32_t acked = 0;
    bool in = false;
    uint32_t entered = 0;
    TalkPart talk;
    BoxPart box;
};
struct HostSide {
    std::vector<Other> others;
    bool partnerIn = false;
    uint32_t sequence = 0;
    bool dirty = false;
};
extern HostSide g_host;
struct ClientSide {
    bool have = false;
    proto::AgreeState host;
    uint32_t sequence = 0;
};
extern ClientSide g_client;
extern unsigned g_frame;
extern unsigned g_lines;

enum class Role { None, Host, Client };
Role Side();

Other& OtherOf(uint8_t slot);
Other const* FindOther(uint8_t slot);
Other const* PartnerOther();
std::vector<uint8_t> InSlots();
char const* Who(uint8_t slot);
char const* Whose(uint8_t slot);
char const* VotersText(size_t voters, char const* alone, char const* both, char const* majority);
void HostSend(bool now = false);
proto::AgreeMarks const* OwnMarks();
uint32_t OwnAcked();
void ClientSend(proto::Agree& m);

struct Seat {
    std::wstring name;
    uint8_t slot = 0;
    bool host = false, self = false;
    bool out = false;
    Pick pick;
    bool skip = false;
    bool behind = false;
    uint8_t boxPick = 0;
    bool seen = true;
};
std::vector<Seat const*> InStep(std::vector<Seat> const& seats, bool others);
std::wstring JoinNames(std::vector<Seat const*> const& seats, text::Id last);
Seat const& Self(std::vector<Seat> const& seats);
std::wstring SkipLine(std::vector<Seat> const& seats);
void ClientOtherSeats(std::vector<Seat>* seats, bool box);

constexpr uint64_t kWaitingLineMs = 1000;

void TalkPlayerIn(uint8_t slot, uint32_t entered);
void BoxPlayerIn(uint8_t slot, uint32_t entered, bool again);
void TalkPlayerOut(uint8_t slot, bool alone);
void BoxPlayerOut(uint8_t slot, bool alone);
void TalkForgets(uint8_t slot);
void BoxForgets(uint8_t slot, bool in);
void TalkMessage(proto::Agree const& m, uint32_t tag, uint8_t slot);
void BoxMessageIn(proto::Agree const& m, uint32_t tag, uint8_t slot);
void HostConversation();
void HostBoxFrame();
bool HostBoxUp();
void TalkState(proto::AgreeState* s);
void BoxState(proto::AgreeState* s, proto::AgreePlace const& madeAt);
void TalkMarks(Other const& o, proto::AgreeMarks* e);
void BoxMarks(Other const& o, proto::AgreeMarks* e);
void TalkUnsent();
void BoxUnsent();
void ClientFrame();
void ClientBoxFrame();
void BoxFollow(proto::AgreeState const* before);
void TalkTaken(uint32_t acked);
void BoxTaken(uint32_t acked);
void TalkNoSession();
void BoxNoSession();
void TalkNewSession();
void BoxNewSession();
void ShowTalk(Role side);
void ShowBoxes(Role side);
void LogTalk(Role side);
void LogBox(Role side);
void LogBoxLines();
void TestHideWheel(bool on);
bool BoxCommand(std::string const& arg);

}
using namespace inner;
}
