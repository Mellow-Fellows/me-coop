// Copyright © 2026 Konstantin Köppe and Dominik König (Mellow Fellows) and contributors (see CONTRIBUTORS)
// SPDX-License-Identifier: LicenseRef-MellowFellows-Noncommercial-1.0
// See LICENSE.md.
#include "core/session/agree_inner.hpp"

#include <windows.h>

#include <algorithm>
#include <cstdio>
#include <deque>
#include <string>
#include <utility>
#include <vector>

#include "LESDK/Headers.hpp"
#include "core/base/engine.hpp"
#include "core/base/log.hpp"
#include "core/lockstep/conversation.hpp"
#include "core/lockstep/game.hpp"
#include "core/lockstep/lockstep.hpp"
#include "core/session/agree_game.hpp"
#include "core/session/agreement.hpp"
#include "core/session/names.hpp"
#include "core/ui/owncolour.hpp"
#include "core/ui/wheellook.hpp"

using namespace mecoop;

namespace agree {

namespace {

constexpr int kConversationId = 5;
constexpr uint8_t kFirstPlayer = 1;
constexpr size_t kMaxCaught = 16;

UClass* g_handlerClass = nullptr;

struct Press {
    uint8_t command = 0;
    uint8_t location = 0;
    ConvPlace round, line;
    uint8_t page = 0;
    uint16_t pageCount = 0;
    bool keyed = false;
};
std::vector<Press> g_caught;

bool g_testHideWheel = false;

struct TalkHost {
    UBioConversation* conversation = nullptr;
    bool keyed = false;
    ConvPlace round;
    uint8_t page = 0;
    uint16_t pageCount = 0;
    bool closed = false;
    bool wheel = false;
    Pick host;
    ConvPlace line;
    bool hostSkip = false;
    uint8_t hostSkipCommand = 0;
    wheellook::Arrow partnerArrowFrames;
    bool partnerArrow = false;
    ULONGLONG waitingSince = 0;
    proto::AgreeEvent event = proto::AgreeEvent::None;
} g_h;

struct ConvMessage : proto::Agree {
    uint32_t tag = 0;
    uint8_t slot = 0;
};
std::deque<ConvMessage> g_inbox;
std::wstring g_line;

std::vector<uint8_t> StepSlots() {
    std::vector<uint8_t> in;
    for (Other const& o : g_host.others)
        if (o.in && !o.talk.out) in.push_back(o.slot);
    return in;
}
void ClearPicks() {
    for (Other& o : g_host.others) o.talk.pick = {};
}
void ClearSkips() {
    for (Other& o : g_host.others) o.talk.skip = false;
}
bool AnySkip() {
    for (Other const& o : g_host.others)
        if (o.talk.skip) return true;
    return false;
}
std::vector<agreement::Voter> Voters() {
    std::vector<agreement::Voter> voters{{g_h.host, g_h.hostSkip, g_h.hostSkipCommand}};
    for (Other const& o : g_host.others)
        if (o.in && !o.talk.out) voters.push_back({o.talk.pick, o.talk.skip, o.talk.skipCommand});
    return voters;
}
std::vector<uint8_t> BehindSlots() {
    std::vector<uint8_t> behind;
    if (!g_h.wheel) return behind;
    for (uint8_t const slot : StepSlots()) {
        Other const* o = FindOther(slot);
        if (!(o && o->talk.viewKnown && o->talk.round == g_h.round && o->talk.wheel)) behind.push_back(slot);
    }
    return behind;
}

struct TalkClient {
    std::vector<agreement::Sent> pending;
    UBioConversation* conversation = nullptr;
    ConvPlace round, line;
    bool wheel = false;
    bool viewSent = false;
    ConvPlace sentRound;
    bool sentWheel = false;
    unsigned dueAt = 0;
    bool outSent = false;
    std::string outWhy;
    uint8_t shownPage = 0;
    uint16_t shownPageCount = 0;
    uint32_t outRun = 0;
} g_c;

std::string PlaceText(ConvPlace const& p) {
    char b[64];
    snprintf(b, sizeof b, "%u/%u/%u/%u", p.run, p.kismetWorld, p.gap, p.item);
    return b;
}

std::string PickText(Pick const& p) {
    return p.set ? std::to_string(p.press.location) + ":" + std::to_string(p.press.command) : "-";
}

int ExportId(UBioConversation* c, int reply) {
    UBioConversation_execGetReplyExportID_Parms p{};
    p.nIndex = reply;
    CallFunction(c, L"GetReplyExportID", &p, true);
    return p.ReturnValue;
}

uint8_t Style(UBioConversation* c, int reply) {
    UBioConversation_execGetReplyGUIStyle_Parms p{};
    p.nIndex = reply;
    CallFunction(c, L"GetReplyGUIStyle", &p, true);
    return p.ReturnValue;
}

float NoSkipBuffer() {
    APlayerController* pc = LocalPlayerController();
    auto* w = pc && pc->WorldInfo && pc->WorldInfo->IsA(ABioWorldInfo::StaticClass()) ? static_cast<ABioWorldInfo*>(pc->WorldInfo) : nullptr;
    return w ? w->m_fNoSkipBuffer : 0.0f;
}

void RunCommand(UBioSFHandler_Conversation* h, uint8_t command, int location) {
    UBioSFHandler_Conversation_execHandleEvent_Parms p{};
    p.nCommand = command;
    if (location >= 0) p.lstArguments.Add(FString(std::to_wstring(location).c_str()));
    CallFunction(h, L"HandleEvent", &p, true);
}

bool ResolvePick(UBioSFHandler_Conversation* h, UBioConversation* c, Press const& p, AgreePress* out, char const** refused) {
    int const reply = game::ReplyAt(h, c, p.location);
    if (reply == game::kNoReply) return *refused = "no reply there", false;
    if (reply >= 0 && Style(c, reply) == 4) return *refused = "a greyed reply (GetReplyGUIStyle 4)", false;
    *out = {p.location, reply, reply >= 0 ? ExportId(c, reply) : 0, p.command};
    return true;
}

bool SkipTaken(UBioConversation* c) {
    conversation::SkipTrial const t = conversation::TrySkip();
    if (t == conversation::SkipTrial::Takes) return true;
    if (t == conversation::SkipTrial::Refused) game::PlayPress("ConvError");
    if (g_lines++ < 300)
        Log("agree: our skip press makes no mark: our game %s (node timer %.2f, the no-skip buffer %s)",
            t == conversation::SkipTrial::Refused ? "would refuse it (SkipNode 0, its ConvError)" : "would take it back", c->m_fNodePlayTimer,
            c->m_fNodePlayTimer < NoSkipBuffer() ? "not passed" : "passed");
    return false;
}

void ResetHost(UBioConversation* c) {
    bool const had = g_h.keyed;
    for (Other& o : g_host.others) o.talk = {};
    g_h = {};
    g_h.conversation = c;
    g_host.dirty = had || c;
}

void HostOwnPress(UBioConversation* c, UBioSFHandler_Conversation* h, Press const& p) {
    bool const pick = p.command == 2 || p.command == 4;
    if (!p.keyed || (pick ? p.round != g_h.round || p.page != g_h.page || p.pageCount != g_h.pageCount : p.line != g_h.line)) {
        if (g_lines++ < 300) Log("agree: our press %u dropped: what it was made on has gone (round %s, line %s)", p.command, PlaceText(p.round).c_str(), PlaceText(p.line).c_str());
        return;
    }
    if (pick) {
        if (!h || !h->m_bDisplayingWheel || g_h.closed) {
            if (g_lines++ < 300) Log("agree: our pick %u at location %u dropped: %s", p.command, p.location, g_h.closed ? "the round's reply is committed" : "no wheel up");
            return;
        }
        AgreePress press;
        char const* refused = nullptr;
        if (!ResolvePick(h, c, p, &press, &refused)) {
            game::PlayPress("ConvError");
            if (g_lines++ < 300) Log("agree: our pick at location %u makes no mark: %s (the game's ConvError)", p.location, refused);
            return;
        }
        game::PlayPress("ConvSelect");
        bool const clear = agreement::Toggle(g_h.host, press);
        g_host.dirty = true;
        if (g_lines++ < 300)
            Log("agree: our pick %s: location %u, reply %d (export %d), command %u, round %s page %u/%u", clear ? "cleared (pressed again)" : "marked", press.location,
                press.reply, press.exportId, press.command, PlaceText(g_h.round).c_str(), g_h.page, g_h.pageCount);
        return;
    }
    if (p.command == 1 && !SkipTaken(c)) return;
    g_h.hostSkip = !g_h.hostSkip, g_h.hostSkipCommand = p.command, g_host.dirty = true;
    if (g_lines++ < 300)
        Log("agree: our skip %s (command %u) on the line %s (node timer %.2f)", g_h.hostSkip ? "marked" : "cleared (pressed again)", p.command, PlaceText(g_h.line).c_str(),
            c->m_fNodePlayTimer);
}

void HostPartnerMessage(UBioConversation* c, UBioSFHandler_Conversation* h, ConvMessage const& m) {
    Other& o = OtherOf(m.slot);
    o.acked = std::max(o.acked, m.sequence), g_host.dirty = true;
    if (m.kind == proto::AgreeKind::View || m.kind == proto::AgreeKind::Pick || m.kind == proto::AgreeKind::Skip)
        o.talk.viewKnown = true, o.talk.wheel = m.wheel, o.talk.round = m.round, o.talk.viewTag = m.tag;
    if (m.kind == proto::AgreeKind::View) return;
    if (m.kind == proto::AgreeKind::OutOfStep) {
        if (m.round.run != g_h.round.run && m.round.run != 0) return;
        if (o.talk.out) return void(o.talk.outByHeld = false);
        o.talk.out = true, o.talk.outByHeld = false, o.talk.outWhy = m.why, o.talk.pick = {}, o.talk.skip = false;
        Log("agree: %s game is out of step in this conversation (%s): %s until the reload", Whose(m.slot), m.why.c_str(),
            StepSlots().empty() ? "we choose alone" : "the others choose by the majority");
        return;
    }
    if (o.talk.out) return;
    if (m.kind == proto::AgreeKind::Skip) {
        if (m.line != g_h.line) {
            if (g_lines++ < 300) Log("agree: %s skip for the line %s dropped: ours is %s", Whose(m.slot), PlaceText(m.line).c_str(), PlaceText(g_h.line).c_str());
            return;
        }
        o.talk.skip = !o.talk.skip, o.talk.skipCommand = m.press.command;
        if (g_lines++ < 300) Log("agree: %s skip %s (its command %u) on the line %s", Whose(m.slot), o.talk.skip ? "marked" : "cleared", m.press.command, PlaceText(g_h.line).c_str());
        return;
    }
    if (m.round != g_h.round || m.page != g_h.page || m.pageCount != g_h.pageCount || g_h.closed) {
        if (g_lines++ < 300)
            Log("agree: %s pick at location %u for round %s page %u/%u dropped: ours is %s page %u/%u%s", Whose(m.slot), m.press.location, PlaceText(m.round).c_str(), m.page,
                m.pageCount, PlaceText(g_h.round).c_str(), g_h.page, g_h.pageCount, g_h.closed ? ", its reply committed" : "");
        return;
    }
    if (!h) {
        if (g_lines++ < 300) Log("agree: %s pick at location %u dropped: no wheel handler of ours to map it on", Whose(m.slot), m.press.location);
        return;
    }
    int const reply = game::ReplyAt(h, c, m.press.location);
    int const exportId = reply >= 0 ? ExportId(c, reply) : 0;
    if (reply != m.press.reply || exportId != m.press.exportId) {
        char why[160];
        snprintf(why, sizeof why, "its pick at location %u maps to reply %d (export %d) there, %d (export %d) here", m.press.location, m.press.reply, m.press.exportId,
                 reply, exportId);
        o.talk.out = true, o.talk.outByHeld = false, o.talk.outWhy = why, o.talk.pick = {}, o.talk.skip = false;
        Log("agree: WARNING %s game is out of step: %s: %s until the reload", Whose(m.slot), why, StepSlots().empty() ? "we choose alone" : "the others choose by the majority");
        net::DivergedHere(m.slot == 2 ? "player 3's reply wheel maps a location to another reply than ours"
                                      : "player 2's reply wheel maps a location to another reply than ours");
        return;
    }
    bool const clear = agreement::Toggle(o.talk.pick, m.press);
    if (g_lines++ < 300)
        Log("agree: %s pick %s: location %u, reply %d (export %d), command %u, round %s page %u/%u", Whose(m.slot), clear ? "cleared" : "marked", m.press.location, reply, exportId,
            m.press.command, PlaceText(g_h.round).c_str(), g_h.page, g_h.pageCount);
}

void HostCommit(UBioConversation* c, UBioSFHandler_Conversation* h) {
    std::vector<agreement::Voter> const all = Voters();
    size_t const voters = all.size();
    if (agreement::Agreed const pick = h && !g_h.closed && h->m_bDisplayingWheel ? agreement::AgreedPick(all) : agreement::Agreed{}; pick.yes) {
        bool const before = h->m_bDisplayInvestigateSubMenu != 0;
        int const entry = c->m_nCurrentEntry;
        uint32_t const queued = conversation::QueueReplyCalls();
        game::RunAgreed("ConvSelect", [&] { RunCommand(h, pick.command, pick.location); });
        bool const after = game::WheelHandler() == h && h->m_bDisplayInvestigateSubMenu != 0;
        bool const reply = conversation::QueueReplyCalls() != queued;
        g_h.host = {}, ClearPicks(), g_host.dirty = true;
        if (reply) g_h.closed = true, g_h.page = after ? 1 : 0, g_h.event = proto::AgreeEvent::Committed;
        else if (after != before) g_h.page = after ? 1 : 0, ++g_h.pageCount, g_h.event = proto::AgreeEvent::Committed;
        else g_h.event = proto::AgreeEvent::Refused;
        Log("agree: %s at location %u committed by our HandleEvent(%u) at our frame start (entry %d -> %d): %s",
            VotersText(voters, "our pick alone", "both players' pick", "the majority's pick"), pick.location, pick.command, entry, conversation::Running() ? conversation::Running()->m_nCurrentEntry : -1,
            reply ? "a reply queued, the round done" : after != before ? (after ? "the Investigate sub-menu now" : "the main page again") : "refused by our game (no reply there)");
        return;
    }
    if (agreement::Agreed const skip = h ? agreement::AgreedSkip(all) : agreement::Agreed{}; skip.yes && (skip.command == 1 || game::RepliesMayCome())) {
        bool refused = false;
        game::RunAgreed(nullptr, [&] {
            if (skip.command == 1) {
                refused = conversation::TrySkip() == conversation::SkipTrial::Refused;
                RunCommand(h, 1, -1);
            } else {
                conversation::RecordForceReplies([&] { RunCommand(h, 3, -1); });
            }
        });
        g_h.hostSkip = false, ClearSkips(), g_host.dirty = true;
        g_h.event = refused ? proto::AgreeEvent::Refused : proto::AgreeEvent::Committed;
        Log("agree: %s committed by our HandleEvent(%u) at our frame start (entry %d, node timer %.2f)%s",
            VotersText(voters, "our skip alone", "both players' skip", "the majority's skip"), skip.command,
            c->m_nCurrentEntry, c->m_fNodePlayTimer, refused ? ": refused by our game (its ConvError on both)" : "");
    }
}

bool ClientOut() {
    proto::AgreeMarks const* mine = OwnMarks();
    return g_c.outSent || (g_client.have && g_client.host.conversation && g_client.host.round.run == g_c.round.run &&
                           (g_client.host.players == proto::AgreePlayers::OutOfStep || (mine && mine->out)));
}

proto::Agree ClientMessage(proto::AgreeKind kind) {
    proto::Agree m;
    m.kind = kind, m.round = g_c.round, m.wheel = g_c.wheel, m.line = g_c.line, m.page = g_c.shownPage, m.pageCount = g_c.shownPageCount;
    return m;
}

void ClientOutOfStep(char const* why) {
    if (g_c.outSent) return;
    g_c.outSent = true, g_c.outWhy = why;
    Log("agree: our game is out of step in this conversation (%s): Shepard's player chooses until the reload", why);
    proto::Agree m = ClientMessage(proto::AgreeKind::OutOfStep);
    m.why = why;
    if (m.why.size() > proto::kMaxAgreeWhy) m.why.resize(proto::kMaxAgreeWhy);
    ClientSend(m);
}

void ClientOwnPress(UBioConversation* c, UBioSFHandler_Conversation* h, Press const& p) {
    if (ClientOut()) return;
    bool const pick = p.command == 2 || p.command == 4;
    if (!p.keyed || (pick ? p.round != g_c.round || p.page != g_c.shownPage || p.pageCount != g_c.shownPageCount : p.line != g_c.line)) {
        if (g_lines++ < 300)
            Log("agree: our press %u dropped: what it was made on has gone (round %s, line %s; our replay or the host's page moved on first)", p.command,
                PlaceText(p.round).c_str(), PlaceText(p.line).c_str());
        return;
    }
    proto::Agree m = ClientMessage(pick ? proto::AgreeKind::Pick : proto::AgreeKind::Skip);
    if (pick) {
        if (!h || !h->m_bDisplayingWheel) return;
        char const* refused = nullptr;
        if (!ResolvePick(h, c, p, &m.press, &refused)) {
            game::PlayPress("ConvError");
            if (g_lines++ < 300) Log("agree: our pick at location %u makes no mark: %s (the game's ConvError)", p.location, refused);
            return;
        }
        game::PlayPress("ConvSelect");
    } else {
        if (p.command == 1 && !SkipTaken(c)) return;
        m.press.command = p.command;
    }
    ClientSend(m);
    g_c.pending.push_back({m.sequence, pick, {m.round, m.page, m.pageCount}, m.line, m.press});
    g_c.viewSent = true, g_c.sentRound = m.round, g_c.sentWheel = m.wheel;
    if (g_lines++ < 300)
        Log("agree: our %s (location %u, reply %d, command %u) to the host: message %u, round %s page %u/%u, line %s", pick ? "pick" : "skip", m.press.location,
            m.press.reply, m.press.command, m.sequence, PlaceText(m.round).c_str(), m.page, m.pageCount, PlaceText(m.line).c_str());
}

void ClientMarks(Pick* own, Pick* host, bool* ownSkip, bool* hostSkip) {
    *own = {}, *host = {}, *ownSkip = *hostSkip = false;
    proto::AgreeState const& s = g_client.host;
    bool const sameRound = g_client.have && s.conversation && s.round == g_c.round;
    proto::AgreeMarks const* mine = OwnMarks();
    if (sameRound && !s.closed) {
        if (mine && mine->pick) *own = {true, mine->press};
        if (s.hostPick) *host = {true, s.host};
    }
    if (g_client.have && s.conversation && s.line == g_c.line) *ownSkip = mine && mine->skip, *hostSkip = s.hostSkip;
    agreement::Wheel const wheel{s.round, s.page, s.pageCount};
    agreement::AddSent(g_c.pending, g_c.round, g_c.line, sameRound ? &wheel : nullptr, own, ownSkip);
}

void OutOfStepFor(uint32_t run, char const* why) {
    if (!run || run == g_c.outRun) return;
    g_c.outRun = run;
    proto::Agree m;
    m.kind = proto::AgreeKind::OutOfStep, m.round.run = run, m.why = why;
    if (m.why.size() > proto::kMaxAgreeWhy) m.why.resize(proto::kMaxAgreeWhy);
    Log("agree: the host's conversation run %u: out of step here (%s): Shepard's player chooses until the reload", run, why);
    ClientSend(m);
}

std::wstring Line(std::vector<Seat> const& seats, bool wheel, bool waited) {
    Seat const& me = Self(seats);
    std::vector<Seat const*> const choosers = InStep(seats, true);
    if (me.out)
        return text::W(choosers.size() == 1 ? text::Id::YouOutOfSyncPlayerChooses : text::Id::YouOutOfSyncPlayersChoose, {JoinNames(choosers, text::Id::NamesAnd)});
    std::vector<Seat const*> outs;
    for (Seat const& t : seats)
        if (t.out) outs.push_back(&t);
    if (!outs.empty()) {
        std::wstring const out = JoinNames(outs, text::Id::NamesAnd);
        if (choosers.empty()) return text::W(outs.size() == 1 ? text::Id::PlayerOutOfSyncYouChoose : text::Id::PlayersOutOfSyncYouChoose, {out});
        return text::W(outs.size() == 1 ? text::Id::PlayerOutOfSyncYouAndChoose : text::Id::PlayersOutOfSyncYouAndChoose,
                       {out, JoinNames(choosers, text::Id::NamesAnd)});
    }
    std::vector<Seat const*> const voters = InStep(seats, false);
    if (wheel) {
        std::vector<Seat const*> behind;
        for (Seat const* t : voters)
            if (t->behind) behind.push_back(t);
        if (waited && !behind.empty())
            return names::Dot(behind.front()->slot) + text::W(behind.size() == 1 ? text::Id::WaitingForPlayerToCatchUp : text::Id::WaitingForPlayersToCatchUp, {JoinNames(behind, text::Id::NamesAnd)});
        size_t picks = 0, most = 0;
        for (Seat const* t : voters) {
            if (!t->pick.set) continue;
            ++picks;
            size_t n = 0;
            for (Seat const* u : voters) n += u->pick.set && u->pick.press.location == t->pick.press.location;
            most = std::max(most, n);
        }
        if (most >= agreement::Majority(voters.size()) || picks < 2) return {};
        if (picks == voters.size()) return text::W(text::Id::PickSameReply);
        std::vector<Seat const*> missing;
        for (Seat const* t : voters)
            if (!t->pick.set) missing.push_back(t);
        return text::W(missing.size() == 1 ? text::Id::WaitingForPlayerToPick : text::Id::WaitingForPlayersToPick, {JoinNames(missing, text::Id::NamesAnd)});
    }
    return SkipLine(seats);
}
}

std::wstring inner::SkipLine(std::vector<Seat> const& seats) {
    Seat const& me = Self(seats);
    std::vector<Seat const*> const voters = InStep(seats, false);
    std::vector<Seat const*> skippers, rest;
    for (Seat const* t : voters) (t->skip ? skippers : rest).push_back(t);
    if (skippers.size() >= agreement::Majority(voters.size()) || skippers.empty()) return {};
    if (me.skip) return text::W(text::Id::WaitingForPlayerToSkip, {JoinNames(rest, text::Id::NamesOr)});
    std::wstring const key = game::SkipKey();
    return names::Dot(skippers.front()->slot) +
           text::W(skippers.size() == 1 ? text::Id::PlayerWantsToSkip : text::Id::PlayersWantToSkip, {JoinNames(skippers, text::Id::NamesAnd), key});
}

namespace {

void Capture(Press* p) {
    p->keyed = conversation::Places(&p->round, &p->line);
    if (Side() == Role::Host) p->page = g_h.page, p->pageCount = g_h.pageCount;
    else p->page = g_c.shownPage, p->pageCount = g_c.shownPageCount;
}

}

namespace inner {

void TalkPlayerIn(uint8_t slot, uint32_t entered) {
    Other& o = OtherOf(slot);
    bool const sameWorld = entered && o.talk.viewKnown && o.talk.viewTag == entered;
    if (!sameWorld) o.talk.viewKnown = false;
    std::erase_if(g_inbox, [&](ConvMessage const& m) { return m.slot == slot && (!entered || m.tag != entered); });
    o.talk.out = false, o.talk.outByHeld = false;
    if (sameWorld && o.talk.viewKnown && g_lines++ < 300)
        Log("agree: %s entered our world with its conversation view of this world kept (wheel %d, round %s)", Who(slot), o.talk.wheel,
            PlaceText(o.talk.round).c_str());
}

void TalkForgets(uint8_t slot) {
    std::erase_if(g_inbox, [&](ConvMessage const& m) { return m.slot == slot; });
}

void TalkPlayerOut(uint8_t slot, bool alone) {
    std::erase_if(g_inbox, [&](ConvMessage const& m) { return m.slot == slot; });
    if (alone) g_h.partnerArrow = false;
    if (g_h.keyed) Log("agree: %s left: %s", Who(slot), alone ? "our marks commit alone from here (the game alone)" : "the others' marks commit by the majority from here");
}

void TalkMessage(proto::Agree const& m, uint32_t tag, uint8_t slot) {
    if (g_inbox.size() < 64) g_inbox.push_back({m, tag, slot});
    else if (g_lines++ < 300) Log("agree: WARNING player 2's message %u dropped: 64 waiting for our frame start", m.sequence);
}

void HostConversation() {
    UBioConversation* c = conversation::Running();
    ConvPlace round, line;
    bool const keyed = c && conversation::Places(&round, &line);
    UBioSFHandler_Conversation* h = keyed ? game::WheelHandler() : nullptr;
    bool const partnerIn = g_host.partnerIn;
    if (!keyed) {
        if (g_h.keyed || g_h.conversation) ResetHost(nullptr);
        g_inbox.clear(), g_caught.clear();
        return;
    }
    if (c != g_h.conversation || round.run != g_h.round.run) {
        ResetHost(c);
        g_h.keyed = true, g_h.round = round, g_h.line = line, g_h.page = h && h->m_bDisplayInvestigateSubMenu ? 1 : 0;
        if (g_lines++ < 300) Log("agree: a conversation's agreement begins (run %u): round %s", round.run, PlaceText(round).c_str());
    }
    if (round != g_h.round) {
        g_h.round = round, g_h.page = h && h->m_bDisplayInvestigateSubMenu ? 1 : 0, g_h.pageCount = 0, g_h.closed = false, g_h.host = {}, ClearPicks(), g_host.dirty = true;
        if (g_lines++ < 300) Log("agree: a new round %s (entry %d)", PlaceText(round).c_str(), c->m_nCurrentEntry);
    }
    uint8_t const page = h && h->m_bDisplayInvestigateSubMenu ? 1 : 0;
    if (page != g_h.page && !g_h.closed) {
        g_h.page = page, ++g_h.pageCount, g_h.host = {}, ClearPicks(), g_host.dirty = true;
        Log("agree: our wheel's page changed outside a commit (now %u): the picks cleared", page);
    }
    if (line != g_h.line) {
        if ((g_h.hostSkip || AnySkip()) && g_lines++ < 300) {
            Other const* first = PartnerOther();
            Log("agree: the line %s ended with its skip marks (ours %d, player 2's %d)", PlaceText(g_h.line).c_str(), g_h.hostSkip, first && first->talk.skip);
        }
        g_h.line = line, g_h.hostSkip = false, ClearSkips(), g_host.dirty = true;
    }
    bool const wheel = h && h->m_bDisplayingWheel;
    if (wheel != g_h.wheel) g_h.wheel = wheel, g_host.dirty = true;
    while (!g_inbox.empty()) {
        ConvMessage const m = std::move(g_inbox.front());
        g_inbox.pop_front();
        HostPartnerMessage(c, h, m);
    }
    for (Other& o : g_host.others) {
        if (!o.in) continue;
        bool const held = game::ResyncHeld(o.slot);
        if (!o.talk.out && held) {
            o.talk.out = true, o.talk.outByHeld = true, o.talk.outWhy = "its resync is held here", o.talk.pick = {}, o.talk.skip = false, g_host.dirty = true;
            Log("agree: %s game is out of step in this conversation (its resync is held here): %s until it ends", Whose(o.slot),
                StepSlots().empty() ? "we choose alone" : "the others choose by the majority");
        } else if (o.talk.out && o.talk.outByHeld && !held) {
            o.talk.out = false, o.talk.outByHeld = false, o.talk.outWhy.clear(), g_host.dirty = true;
            Log("agree: %s resync ended without a reload: in step in this conversation again", Whose(o.slot));
        }
    }
    std::vector<Press> caught;
    caught.swap(g_caught);
    for (Press const& p : caught) HostOwnPress(c, h, p);
    HostCommit(c, h);
    Other const* first = FindOther(kFirstPlayer);
    g_h.partnerArrow = partnerIn && first && first->in && !first->talk.out && game::PlayerArrow(kFirstPlayer, &g_h.partnerArrowFrames);
}

void TalkState(proto::AgreeState* out) {
    proto::AgreeState& s = *out;
    s.conversation = g_h.keyed;
    s.round = g_h.round, s.page = g_h.page, s.pageCount = g_h.pageCount, s.wheel = g_h.wheel, s.closed = g_h.closed;
    s.hostPick = g_h.host.set, s.host = g_h.host.press;
    s.line = g_h.line, s.hostSkip = g_h.hostSkip;
    s.players = !g_host.partnerIn ? proto::AgreePlayers::HostAlone : StepSlots().empty() ? proto::AgreePlayers::OutOfStep : proto::AgreePlayers::Both;
    s.event = std::exchange(g_h.event, proto::AgreeEvent::None);
}

void TalkMarks(Other const& o, proto::AgreeMarks* e) {
    e->pick = o.talk.pick.set, e->press = o.talk.pick.press, e->skip = o.talk.skip, e->out = o.in && o.talk.out;
}

void TalkUnsent() {
    g_h.event = proto::AgreeEvent::None;
}

void ClientFrame() {
    UBioConversation* c = conversation::Running();
    ConvPlace round, line;
    bool const keyed = c && conversation::Places(&round, &line);
    if (char const* why = conversation::TakeMissing()) {
        if (g_client.have && g_client.host.conversation) OutOfStepFor(g_client.host.round.run, why);
        else if (g_lines++ < 300) Log("agree: a host's transition found no conversation here or another (%s), and the host's state has none: dropped", why);
    }
    uint32_t lostRun = 0;
    if (char const* why = conversation::Lost(&lostRun)) {
        net::Diverged(why);
        OutOfStepFor(lostRun, why);
    }
    UBioSFHandler_Conversation* h = keyed ? game::WheelHandler() : nullptr;
    if (!keyed) {
        if (g_c.conversation) g_c.conversation = nullptr, g_c.pending.clear(), g_c.dueAt = 0, g_c.viewSent = false;
        g_caught.clear();
        return;
    }
    if (c != g_c.conversation || round.run != g_c.round.run) {
        g_c.conversation = c, g_c.pending.clear(), g_c.dueAt = 0, g_c.outSent = false, g_c.viewSent = false;
        if (g_lines++ < 300) Log("agree: a conversation's agreement begins here (the host's run %u)", round.run);
    }
    if (round != g_c.round) g_c.shownPage = h && h->m_bDisplayInvestigateSubMenu ? 1 : 0, g_c.shownPageCount = 0;
    if (round != g_c.round || line != g_c.line) g_c.dueAt = 0;
    g_c.round = round, g_c.line = line;
    g_c.wheel = h && h->m_bDisplayingWheel && !g_testHideWheel;
    proto::AgreeState const& s = g_client.host;
    std::vector<Press> caught;
    caught.swap(g_caught);
    for (Press const& p : caught) ClientOwnPress(c, h, p);
    if (h && g_client.have && s.conversation && s.round == round && (s.page != g_c.shownPage || s.pageCount != g_c.shownPageCount)) {
        if ((h->m_bDisplayInvestigateSubMenu != 0) != (s.page == 1)) game::HostMenu(s.page == 1, !s.closed);
        g_c.shownPage = s.page, g_c.shownPageCount = s.pageCount;
    }
    if (char const* why = conversation::Differed()) ClientOutOfStep(why);
    if (round.run == 0) ClientOutOfStep("its conversation's start had no host's start paired here");
    if (conversation::TakeRepliesDue()) g_c.dueAt = g_frame, game::WheelDue();
    if (g_c.dueAt && g_c.wheel) {
        if (g_lines++ < 300) Log("agree: our wheel came %u frame starts after the host's finish into its replies was performed here", g_frame - g_c.dueAt);
        g_c.dueAt = 0;
    } else if (g_c.dueAt && game::WheelOverdue(g_frame - g_c.dueAt)) {
        Log("agree: WARNING our wheel isn't up %u frame starts after the host's finish into its replies was performed here: out of step", g_frame - g_c.dueAt);
        g_c.dueAt = 0;
        net::Diverged("player 2's reply wheel didn't show after the host's finish into its replies");
        ClientOutOfStep("its wheel didn't show after the host's finish into its replies");
    }
    if (!g_c.viewSent || g_c.sentRound != round || g_c.sentWheel != g_c.wheel) {
        proto::Agree view = ClientMessage(proto::AgreeKind::View);
        ClientSend(view);
        g_c.viewSent = true, g_c.sentRound = round, g_c.sentWheel = g_c.wheel;
    }
}

void TalkTaken(uint32_t acked) {
    g_c.pending.erase(std::remove_if(g_c.pending.begin(), g_c.pending.end(), [&](agreement::Sent const& p) { return p.sequence <= acked; }), g_c.pending.end());
    proto::AgreeState const& m = g_client.host;
    if (m.event == proto::AgreeEvent::Committed && g_lines++ < 300) Log("agree: the host's state %u: committed (round %s)", m.sequence, PlaceText(m.round).c_str());
}

void TalkNoSession() {
    if (g_h.keyed || g_h.conversation) ResetHost(nullptr), g_host.dirty = false;
    g_c.conversation = nullptr, g_c.pending.clear();
    g_inbox.clear(), g_caught.clear();
    if (char const* why = conversation::TakeMissing(); why && g_lines++ < 300)
        Log("agree: a host's transition found no conversation here or another (%s) with no agreement here: dropped", why);
}

void TalkNewSession() {
    g_h = {}, g_c = {}, g_inbox.clear(), g_caught.clear(), g_line.clear();
}

void TestHideWheel(bool on) {
    g_testHideWheel = on;
}

void ShowTalk(Role side) {
    g_line.clear();
    wheellook::Look look;
    look.ownRgb = owncolour::Now();
    if (side == Role::Host && g_h.keyed && g_host.partnerIn) {
        Other const* first = PartnerOther();
        bool const wheel = g_h.wheel && !(first && first->talk.out && StepSlots().empty());
        look.wheel = wheel, look.arrow = g_h.partnerArrow, look.partner = g_h.partnerArrowFrames, look.arrowRgb = wheellook::kPlayer2Rgb;
        Other const* second = FindOther(2);
        look.arrow2 = wheel && second && second->in && !second->talk.out && game::PlayerArrow(2, &look.partner2);
        look.arrow2Rgb = wheellook::PlayerRgb(2);
        if (wheel && g_h.host.set) look.shepardPick = g_h.host.press.location;
        for (Other const& o : g_host.others)
            if (wheel && o.in && !o.talk.out && o.talk.pick.set && o.slot >= 1 && o.slot <= 2) look.playerPick[o.slot - 1] = o.talk.pick.press.location;
        std::vector<uint8_t> const behindSlots = BehindSlots();
        ULONGLONG const now = GetTickCount64();
        if (behindSlots.empty()) g_h.waitingSince = 0;
        else if (!g_h.waitingSince) g_h.waitingSince = now;
        bool const waited = !behindSlots.empty() && now - g_h.waitingSince >= kWaitingLineMs;
        std::vector<Seat> seats(1);
        seats[0].name = names::Host(), seats[0].host = seats[0].self = true, seats[0].pick = g_h.host, seats[0].skip = g_h.hostSkip;
        for (Other const& o : g_host.others) {
            if (!o.in) continue;
            Seat t;
            t.name = game::PlayerName(o.slot), t.slot = o.slot, t.out = o.talk.out, t.pick = o.talk.pick, t.skip = o.talk.skip;
            t.behind = std::find(behindSlots.begin(), behindSlots.end(), o.slot) != behindSlots.end();
            seats.push_back(t);
        }
        g_line = Line(seats, g_h.wheel, waited);
    } else if (side == Role::Client && g_c.conversation) {
        Pick own, host;
        bool ownSkip = false, hostSkip = false;
        ClientMarks(&own, &host, &ownSkip, &hostSkip);
        bool const out = ClientOut();
        bool const wheel = g_c.wheel && !out;
        look.wheel = wheel, look.arrowRgb = wheellook::kShepardRgb;
        look.arrow = g_client.have && g_client.host.wheel && game::HostArrow(&look.partner);
        look.arrow2 = wheel && game::OtherArrow(&look.partner2, &look.arrow2Rgb);
        if (wheel && host.set) look.shepardPick = host.press.location;
        std::vector<Seat> seats(2);
        seats[0].name = names::Host(), seats[0].host = true, seats[0].pick = host, seats[0].skip = hostSkip;
        seats[1].name = game::PlayerName(net::OwnSlot()), seats[1].slot = static_cast<uint8_t>(net::OwnSlot()), seats[1].self = true, seats[1].out = out;
        seats[1].pick = own, seats[1].skip = ownSkip;
        if (g_client.have && g_client.host.conversation && g_client.host.round == g_c.round) {
            ClientOtherSeats(&seats, false);
            for (Seat& t : seats) {
                if (t.self || t.host) continue;
                if (g_client.host.closed) t.pick = {};
                if (g_client.host.line != g_c.line) t.skip = false;
            }
        }
        for (Seat const& t : seats)
            if (wheel && !t.host && (t.self || !t.out) && t.pick.set && t.slot >= 1 && t.slot <= 2) look.playerPick[t.slot - 1] = t.pick.press.location;
        g_line = Line(seats, g_c.wheel, false);
    } else {
        g_h.waitingSince = 0;
    }
    wheellook::Apply(look);
}

void LogTalk(Role side) {
    std::string slots;
    if (side == Role::Host) {
        Other const* p2 = PartnerOther();
        Log("agree: status side=host conv=%d round=%s page=%u/%u wheel=%d closed=%d players=%s pick.host=%s pick.p2=%s skip.host=%d skip.p2=%d wheel.p2=%d round.p2=%s line=%s",
            g_h.keyed ? 1 : 0, PlaceText(g_h.round).c_str(), g_h.page, g_h.pageCount, g_h.wheel ? 1 : 0, g_h.closed ? 1 : 0,
            !g_host.partnerIn ? "alone" : StepSlots().empty() ? "out" : "both", PickText(g_h.host).c_str(),
            PickText(p2 ? p2->talk.pick : Pick{}).c_str(), g_h.hostSkip ? 1 : 0, p2 && p2->talk.skip ? 1 : 0, p2 && p2->talk.viewKnown && p2->talk.wheel ? 1 : 0,
            p2 && p2->talk.viewKnown ? PlaceText(p2->talk.round).c_str() : "-", PlaceText(g_h.line).c_str());
        for (Other const& o : g_host.others)
            if (o.in)
                slots += " s" + std::to_string(o.slot) + "=" + PickText(o.talk.pick) + "/" + (o.talk.skip ? "1" : "0") + "/" + (o.talk.out ? "out" : "in") + "/" +
                         (o.talk.viewKnown && o.talk.wheel ? "1" : "0");
    } else if (side == Role::Client) {
        Pick own, host;
        bool ownSkip = false, hostSkip = false;
        ClientMarks(&own, &host, &ownSkip, &hostSkip);
        Log("agree: status side=client conv=%d round=%s wheel=%d host.round=%s page=%u/%u closed=%d players=%s pick.host=%s pick.p2=%s skip.host=%d skip.p2=%d pending=%zu line=%s",
            g_c.conversation ? 1 : 0, PlaceText(g_c.round).c_str(), g_c.wheel ? 1 : 0, g_client.have ? PlaceText(g_client.host.round).c_str() : "-", g_client.host.page,
            g_client.host.pageCount, g_client.host.closed ? 1 : 0,
            g_c.outSent || g_client.host.players == proto::AgreePlayers::OutOfStep || (OwnMarks() && OwnMarks()->out) ? "out" : g_client.host.players == proto::AgreePlayers::Both ? "both" : "alone",
            PickText(host).c_str(), PickText(own).c_str(), hostSkip ? 1 : 0, ownSkip ? 1 : 0, g_c.pending.size(), PlaceText(g_c.line).c_str());
        for (proto::AgreeMarks const& e : g_client.host.others)
            slots += " s" + std::to_string(e.slot) + "=" + (e.pick ? std::to_string(e.press.location) + ":" + std::to_string(e.press.command) : "-") + "/" +
                     (e.skip ? "1" : "0") + "/" + (e.out ? "out" : "in") + "/-";
    } else {
        Log("agree: status side=none");
    }
    if (side != Role::None) Log("agree: slots own=%d%s", net::OwnSlot(), slots.c_str());
}

}

bool InstallTalk() {
    g_handlerClass = UBioSFHandler_Conversation::StaticClass();
    if (!g_handlerClass) return Log("agree: WARNING BioSFHandler_Conversation's class not found"), false;
    return true;
}

bool OnDispatch(UBioSFHandler* handler, uint8_t command, void const* arguments) {
    if (handler->nHandlerID != kConversationId || command < 1 || command > 4 || !g_handlerClass) return false;
    if (Side() == Role::None || !handler->IsA(g_handlerClass)) return false;
    ConvPlace round, line;
    if (!conversation::Places(&round, &line)) return false;
    Press p;
    p.command = command;
    if (command == 2 || command == 4) {
        auto const* list = static_cast<TArray<FString> const*>(arguments);
        if (!list || !list->Count()) return false;
        FString const& a = list->GetData()[0];
        if (a.Length() < 1 || (*a)[0] < L'0' || (*a)[0] > L'5') return false;
        p.location = static_cast<uint8_t>((*a)[0] - L'0');
    }
    Capture(&p);
    if (g_caught.size() < kMaxCaught) g_caught.push_back(p);
    else if (g_lines++ < 300) Log("agree: WARNING more than %zu presses caught in one frame: press %u dropped", kMaxCaught, command);
    return true;
}

char const* DeclineWhy() {
    if (conversation::GetRole() == conversation::Role::Client) {
        if (!net::ClientInSession()) return "no session";
        if (net::ClientLoading()) return "a load in progress here";
        if (!lockstep::Driven()) return "our world not driven by the host's passes (a resync or the host's load in progress, or our world not the host's)";
    }
    ConvPlace round, line;
    if (!conversation::Places(&round, &line)) return "no conversation the agreement keys here";
    return "not the movie's form of the command (its argument)";
}

bool CatchSkip() {
    ConvPlace round, line;
    if (Side() == Role::None || !conversation::Places(&round, &line)) return false;
    Press p;
    p.command = 1;
    Capture(&p);
    if (g_caught.size() < kMaxCaught) g_caught.push_back(p);
    else if (g_lines++ < 300) Log("agree: WARNING more than %zu presses caught in one frame: the skip exec's dropped", kMaxCaught);
    if (g_lines++ < 300) Log("agree: the skip exec (SkipConversation) caught as a press of 1");
    return true;
}

unsigned Uncatch(uint8_t command) {
    return static_cast<unsigned>(std::erase_if(g_caught, [&](Press const& p) { return p.command == command; }));
}

void NotStartedHere(uint32_t run) {
    if (conversation::GetRole() != conversation::Role::Client) return;
    OutOfStepFor(run, "the host's conversation didn't start here");
}

bool PlayerOutOfStep(uint8_t slot) {
    if (Side() != Role::Host || !g_h.keyed) return false;
    Other const* o = FindOther(slot);
    return o && o->in && o->talk.out;
}

std::wstring StateLine() {
    return g_line;
}

}
