// Copyright © 2026 Konstantin Köppe and Dominik König (Mellow Fellows) and contributors (see CONTRIBUTORS)
// SPDX-License-Identifier: LicenseRef-MellowFellows-Noncommercial-1.0
// See LICENSE.md.
#include "core/session/agree_box.hpp"

#include <windows.h>

#include <algorithm>
#include <cstdio>
#include <deque>
#include <string>
#include <utility>
#include <vector>

#include "LESDK/Headers.hpp"
#include "core/base/counters.hpp"
#include "core/base/log.hpp"
#include "core/base/objref.hpp"
#include "core/lockstep/conversation.hpp"
#include "core/lockstep/game.hpp"
#include "core/lockstep/lockstep.hpp"
#include "core/session/agree_game.hpp"
#include "core/session/agree_inner.hpp"
#include "core/session/names.hpp"
#include "core/session/vote.hpp"
#include "core/ui/biosf.hpp"
#include "core/ui/boxlook.hpp"
#include "core/ui/text.hpp"

using namespace mecoop;

namespace agree {

namespace {

using proto::AgreeBox;

char const* PressSound(BoxSource const* source, uint8_t button) {
    if (source && source->pressSound) return source->pressSound(button);
    return button == kBoxB ? "MessageBoxB" : "MessageBoxA";
}

std::string BoxText(AgreeBox const& k) {
    char b[48];
    snprintf(b, sizeof b, "%u/%u/%u", k.kismetWorld, k.gap, k.item);
    return b;
}

std::string AtText(proto::AgreePlace const& p) {
    char b[48];
    snprintf(b, sizeof b, "%u/%u/%u", p.kismetWorld, p.gap, p.items);
    return b;
}

proto::AgreePlace OpenedAt(BoxSource const& source, AgreeBox const& key, bool host) {
    return source.openedAt ? source.openedAt(host) : proto::AgreePlace{key.kismetWorld, key.gap, key.item + 1};
}

struct BoxOther {
    uint8_t slot = 0;
    uint8_t pick = 0;
    bool seen = false;
    bool out = false;
};
struct HostBox {
    bool up = false;
    AgreeBox key;
    proto::AgreePlace opened;
    ObjRef<UBioSFPanel> panel;
    char const* name = "";
    proto::AgreeBoxRule rule = proto::AgreeBoxRule::ReadyCancel;
    vote::Check check;
    uint8_t hostPick = 0;
    std::vector<BoxOther> others;
    bool committing = false;
    uint8_t commitButton = 0;
    bool waitLogged = false;
    proto::AgreeEvent event = proto::AgreeEvent::None;
    uint8_t by = 0;
    ULONGLONG since = 0;
    ULONGLONG commitDue = 0;
    BoxSource const* source = nullptr;
} g_hb;
uint32_t g_readyChecks = 0;
unsigned g_testHoldCommitMs = 0;

bool CommitHeld(bool partner) {
    if (!g_testHoldCommitMs || !partner) return false;
    ULONGLONG const now = GetTickCount64();
    if (!g_hb.commitDue) {
        g_hb.commitDue = now;
        Log("agree: test: our commit of %s held %u ms (a plant: both players' marks stand on both boxes meanwhile)", g_hb.name, g_testHoldCommitMs);
    }
    return now - g_hb.commitDue < g_testHoldCommitMs;
}
struct BoxMessage : proto::Agree {
    uint32_t tag = 0;
    uint8_t slot = 0;
};
std::deque<BoxMessage> g_boxInbox;
struct LastBox {
    uint8_t slot = 0;
    AgreeBox key{};
    uint32_t tag = 0;
};
std::vector<LastBox> g_partnerBoxes;

bool LastBoxAt(uint8_t slot, AgreeBox const& key) {
    for (LastBox const& b : g_partnerBoxes)
        if (b.slot == slot) return b.key == key;
    return false;
}

BoxOther& BoxOtherOf(uint8_t slot) {
    for (BoxOther& b : g_hb.others)
        if (b.slot == slot) return b;
    BoxOther b;
    b.slot = slot;
    return g_hb.others.emplace_back(b);
}
bool IsPick(proto::AgreeBoxRule rule) {
    return rule == proto::AgreeBoxRule::Pick;
}
uint8_t YesPick(uint8_t slot) {
    return g_hb.check.Yes() >> slot & 1 ? kBoxA : uint8_t{0};
}
uint8_t HostBoxPick() {
    return IsPick(g_hb.rule) ? g_hb.hostPick : YesPick(0);
}
uint8_t BoxPickOf(uint8_t slot) {
    if (!IsPick(g_hb.rule)) return YesPick(slot);
    for (BoxOther const& b : g_hb.others)
        if (b.slot == slot) return b.pick;
    return 0;
}
uint8_t PartnerBoxPick() {
    Other const* o = PartnerOther();
    return o ? BoxPickOf(o->slot) : 0;
}
bool BoxOutOf(uint8_t slot) {
    for (BoxOther const& b : g_hb.others)
        if (b.slot == slot) return b.out;
    return false;
}
bool SeenOf(uint8_t slot) {
    for (BoxOther const& b : g_hb.others)
        if (b.slot == slot) return b.seen;
    return false;
}
std::vector<uint8_t> BoxStepSlots() {
    std::vector<uint8_t> in;
    for (uint8_t const slot : InSlots())
        if (!BoxOutOf(slot)) in.push_back(slot);
    return in;
}
void AskBox() {
    uint8_t slots = 0;
    for (uint8_t const slot : BoxStepSlots()) slots |= static_cast<uint8_t>(1u << slot);
    g_hb.check.Ask(slots);
}
bool EveryBoxPick(uint8_t button) {
    for (uint8_t const slot : BoxStepSlots())
        if (BoxPickOf(slot) != button) return false;
    return true;
}
void SeenFromLast() {
    for (uint8_t const slot : InSlots()) BoxOtherOf(slot);
    for (BoxOther& b : g_hb.others) b.seen = g_hb.up && LastBoxAt(b.slot, g_hb.key);
}

void TakeBoxMessage(BoxMessage const& m) {
    Other& o = OtherOf(m.slot);
    o.acked = std::max(o.acked, m.sequence), g_host.dirty = true;
    auto it = std::find_if(g_partnerBoxes.begin(), g_partnerBoxes.end(), [&](LastBox const& b) { return b.slot == m.slot; });
    if (it == g_partnerBoxes.end()) it = g_partnerBoxes.insert(it, LastBox{m.slot});
    it->key = m.box, it->tag = m.tag;
}

char const* ButtonText(uint8_t pick) {
    return pick == kBoxA ? "A" : pick == kBoxB ? "B" : "-";
}
proto::AgreeBoxPick PickOnWire(uint8_t pick) {
    return pick == kBoxA ? proto::AgreeBoxPick::A : pick == kBoxB ? proto::AgreeBoxPick::B : proto::AgreeBoxPick::None;
}
bool g_answeredValid = false;
AgreeBox g_answered;
std::vector<ObjRef<UBioSFPanel>> g_caughtPanels;

void CatchBox(UBioSFPanel* panel) {
    boxes::Catch(panel);
    for (ObjRef<UBioSFPanel> const& c : g_caughtPanels)
        if (c.Is(panel)) return;
    g_caughtPanels.push_back(panel);
}

void ReleaseUnwaited(UBioSFPanel const* current, std::vector<UBioSFPanel*> const& waiting) {
    for (size_t i = 0; i < g_caughtPanels.size();) {
        UBioSFPanel* p = g_caughtPanels[i].Held();
        bool const keep = p && (p == current || std::find(waiting.begin(), waiting.end(), p) != waiting.end());
        if (keep) {
            ++i;
            continue;
        }
        if (p) boxes::EndCatch(p, "no ready check of ours on it or waiting for it: the game alone's");
        g_caughtPanels.erase(g_caughtPanels.begin() + static_cast<std::ptrdiff_t>(i));
    }
}

void BoxPresses(BoxSource const* source, UBioSFPanel* panel, char const* name, std::vector<uint8_t>* out) {
    if (source && source->presses) return source->presses(panel, out);
    boxes::Presses(panel, name, out);
}

struct ClientBox {
    bool up = false;
    AgreeBox key;
    ObjRef<UBioSFPanel> panel;
    char const* name = "";
    proto::AgreeBoxRule rule = proto::AgreeBoxRule::ReadyCancel;
    bool yesSent = false, noSent = false;
    uint32_t yesSequence = 0;
    struct Pending {
        uint32_t sequence = 0;
        uint8_t pick = 0;
    };
    std::vector<Pending> pending;
    proto::AgreePlace opened;
    bool keyNoted = false;
    bool staleNoted = false;
    AgreeBox behindKey;
    bool behindNoted = false;
    BoxSource const* source = nullptr;
} g_cb;
AgreeBox g_ruleNoted;
bool g_ruleNotedValid = false;
AgreeBox g_missing;
bool g_missingSent = false;

boxlook::Look g_boxLook;
std::wstring g_boxLine, g_boxHeading;
char const* g_boxIcon = "info";

BoxSource const* FindHostBox(AgreeBox* key, UBioSFPanel** panel, proto::AgreeBoxRule* rule) {
    for (BoxSource const& b : boxes::Sources())
        if (b.host(key, panel, rule)) return &b;
    return nullptr;
}

BoxSource const* SourceOf(proto::AgreeBoxKind kind) {
    for (BoxSource const& b : boxes::Sources())
        if (b.kind == kind) return &b;
    return nullptr;
}

BoxSource const* FindClientBox(AgreeBox* key, UBioSFPanel** panel, proto::AgreeBoxRule* rule) {
    for (BoxSource const& b : boxes::Sources())
        if (b.client(key, panel, rule)) return &b;
    return nullptr;
}

bool CommitBox(UBioSFPanel* panel, uint8_t button, proto::AgreeEvent event, uint8_t by) {
    g_hb.committing = true, g_hb.commitButton = button, g_hb.event = event, g_hb.by = by;
    bool pressed = false;
    game::RunAgreed(PressSound(g_hb.source, button), [&] {
        pressed = g_hb.source && g_hb.source->commit ? g_hb.source->commit(panel, button) : boxes::Press(panel, button);
    });
    if (pressed) return g_host.dirty = true;
    g_hb.committing = false, g_hb.commitButton = 0, g_hb.event = proto::AgreeEvent::None, g_hb.by = 0;
    if (!std::exchange(g_hb.waitLogged, true)) Log("agree: WARNING our box %s takes no %s now: its %s waits", g_hb.name, button == kBoxA ? "A" : "B",
                                                   IsPick(g_hb.rule) ? "commit" : button == kBoxA ? "confirm" : "cancel");
    return false;
}

uint8_t ClientOwnPick() {
    proto::AgreeState const& s = g_client.host;
    bool const known = g_client.have && s.box && g_cb.up && s.boxKey == g_cb.key;
    proto::AgreeMarks const* mine = OwnMarks();
    uint8_t own = known && mine ? static_cast<uint8_t>(mine->boxPick) : 0;
    bool const keeps = g_cb.source && g_cb.source->keepsPick;
    for (ClientBox::Pending const& p : g_cb.pending) own = own == p.pick && !keeps ? 0 : p.pick;
    return own;
}

std::wstring PickLineOf(std::vector<Seat> const& seats, bool waited, std::wstring* heading) {
    heading->clear();
    Seat const& me = Self(seats);
    std::vector<Seat const*> const others = InStep(seats, true);
    if (me.out || others.empty()) return {};
    std::vector<Seat const*> unseen;
    for (Seat const* t : others)
        if (!t->seen) unseen.push_back(t);
    if (me.host && waited && !unseen.empty())
        return g_boxIcon = "resync", *heading = text::W(text::Id::WaitingFor, {JoinNames(unseen, text::Id::NamesAnd)}), text::W(text::Id::TheirGameCatchingUp);
    bool a = false, b = false;
    for (Seat const* t : InStep(seats, false)) a = a || t->boxPick == kBoxA, b = b || t->boxPick == kBoxB;
    if (a && b) return g_boxIcon = "info", *heading = text::W(text::Id::PickSameAnswer), text::W(text::Id::AgreeOnAnswer);
    return {};
}

void ShowBox(Role side) {
    using boxlook::TabState;
    if (side == Role::Host && g_hb.up && g_host.partnerIn) {
        bool const late = GetTickCount64() - g_hb.since >= kWaitingLineMs;
        std::vector<Seat> seats(1);
        seats[0].name = names::Host(), seats[0].host = seats[0].self = true, seats[0].boxPick = HostBoxPick();
        for (uint8_t const slot : InSlots()) {
            Seat t;
            t.name = game::PlayerName(slot), t.slot = slot, t.out = BoxOutOf(slot), t.boxPick = t.out ? 0 : BoxPickOf(slot), t.seen = SeenOf(slot);
            seats.push_back(t);
        }
        g_boxLook.panel = g_hb.panel.Held();
        if (IsPick(g_hb.rule)) {
            if (!BoxStepSlots().empty()) {
                g_boxLook.shepard = g_hb.hostPick;
                for (Seat const& t : seats)
                    if (t.slot && !t.out) g_boxLook.players[t.slot - 1] = t.boxPick;
            }
            g_boxLine = PickLineOf(seats, late, &g_boxHeading);
            return;
        }
        g_boxLook.tab = true;
        for (Seat const& t : seats)
            g_boxLook.slots.push_back({t.name, t.slot, t.out ? TabState::OutOfSync : (late && !t.seen) ? TabState::CatchingUp
                                                       : t.boxPick == kBoxA ? TabState::Ready : TabState::NotYet});
        return;
    }
    if (side == Role::Client && g_cb.up) {
        proto::AgreeState const& s = g_client.host;
        bool const known = g_client.have && s.box && s.boxKey == g_cb.key;
        proto::AgreeMarks const* own = OwnMarks();
        bool const out = (g_missingSent && g_missing == g_cb.key) || (known && (s.boxPlayers == proto::AgreePlayers::OutOfStep || (own && own->boxOut)));
        std::vector<Seat> seats(2);
        seats[0].name = names::Host(), seats[0].host = true, seats[0].boxPick = known ? static_cast<uint8_t>(s.boxHostPick) : 0;
        seats[1].name = game::PlayerName(net::OwnSlot()), seats[1].slot = static_cast<uint8_t>(net::OwnSlot()), seats[1].self = true, seats[1].out = out;
        seats[1].boxPick = ClientOwnPick();
        if (known) ClientOtherSeats(&seats, true);
        if ((out && known) ? IsPick(s.boxRule) : IsPick(g_cb.rule)) {
            if (!out) {
                g_boxLook.panel = g_cb.panel.Held(), g_boxLook.shepard = seats[0].boxPick;
                for (Seat const& t : seats)
                    if (t.slot >= 1 && t.slot <= 2 && !t.out) g_boxLook.players[t.slot - 1] = t.boxPick;
            }
            g_boxLine = PickLineOf(seats, false, &g_boxHeading);
            return;
        }
        bool const mine = (known && own && own->boxPick == proto::AgreeBoxPick::A) || (g_cb.yesSent && !(known && OwnAcked() >= g_cb.yesSequence));
        g_boxLook.panel = g_cb.panel.Held();
        g_boxLook.tab = true;
        for (Seat const& t : seats) {
            bool const yes = t.self ? mine : t.boxPick == kBoxA;
            g_boxLook.slots.push_back({t.name, t.slot, t.out ? TabState::OutOfSync : yes ? TabState::Ready : TabState::NotYet});
        }
    }
}

}

namespace inner {

void BoxPlayerIn(uint8_t slot, uint32_t entered, bool again) {
    Other& o = OtherOf(slot);
    std::erase_if(g_boxInbox, [&](BoxMessage const& m) { return m.slot == slot && (!entered || m.tag != entered); });
    std::erase_if(g_partnerBoxes, [&](LastBox const& b) { return b.slot == slot && (!entered || b.tag != entered); });
    SeenFromLast();
    if (g_hb.up && InSlots().size() == 1) g_hb.since = GetTickCount64();
    if (g_hb.up && g_lines++ < 300)
        Log("agree: %s entered our world during our check of %s (%s): its copy %s", Who(slot), g_hb.name, BoxText(g_hb.key).c_str(),
            SeenOf(slot) ? "is up there (its message of this world kept)" : "not seen yet (the waiting line counts from now)");
    if (o.box.out) Log("agree: %s is in our world again: in step for the ready checks again", Who(slot));
    o.box.out = false, o.box.outWhy.clear();
    for (BoxOther& b : g_hb.others)
        if (b.slot == slot) b.out = false;
    if (!again) return;
    g_hb.check.Forget(slot);
    for (BoxOther& b : g_hb.others)
        if (b.slot == slot) b.pick = 0;
}

void BoxForgets(uint8_t slot, bool in) {
    g_hb.check.Forget(slot);
    std::erase_if(g_boxInbox, [&](BoxMessage const& m) { return m.slot == slot; });
    std::erase_if(g_partnerBoxes, [&](LastBox const& b) { return b.slot == slot; });
    if (!in) std::erase_if(g_hb.others, [&](BoxOther const& b) { return b.slot == slot; });
}

void BoxPlayerOut(uint8_t slot, bool alone) {
    std::erase_if(g_hb.others, [&](BoxOther const& b) { return b.slot == slot; });
    std::erase_if(g_boxInbox, [&](BoxMessage const& m) { return m.slot == slot; });
    std::erase_if(g_partnerBoxes, [&](LastBox const& b) { return b.slot == slot; });
    if (g_hb.up && IsPick(g_hb.rule)) {
        if (alone)
            Log("agree: %s left: our pick of %s goes on with our pick alone (the game alone): %s", Who(slot), g_hb.name,
                g_hb.hostPick ? "ours stands, it commits now" : "none of ours yet, our next commits");
        else
            Log("agree: %s left: our pick of %s goes on with the others' picks", Who(slot), g_hb.name);
    } else if (g_hb.up) {
        if (alone) Log("agree: %s left: our ready check of %s goes on with our Yes alone (the game alone)", Who(slot), g_hb.name);
        else Log("agree: %s left: our ready check of %s goes on with the others' Yes", Who(slot), g_hb.name);
    }
}

void BoxMessageIn(proto::Agree const& m, uint32_t tag, uint8_t slot) {
    if (g_boxInbox.size() < 64) g_boxInbox.push_back({m, tag, slot});
    else if (g_lines++ < 300) Log("agree: WARNING player 2's box message %u dropped: 64 waiting for our frame start", m.sequence);
}

void HostBoxFrame() {
    for (auto it = g_boxInbox.begin(); it != g_boxInbox.end();) {
        if (it->kind != proto::AgreeKind::BoxOutOfStep) {
            ++it;
            continue;
        }
        Other& o = OtherOf(it->slot);
        o.acked = std::max(o.acked, it->sequence), g_host.dirty = true;
        if (!o.box.out) {
            o.box.out = true, o.box.outWhy = it->why;
            Log("agree: %s game is out of step at the box %s (%s): %s until its reload", Whose(it->slot), BoxText(it->box).c_str(), it->why.c_str(),
                InSlots().size() > 1 ? "it leaves every ready check" : "we answer every ready check alone");
        }
        it = g_boxInbox.erase(it);
    }
    auto const sessionOut = [](uint8_t slot) {
        Other const* o = FindOther(slot);
        return (o && o->box.out) || game::ResyncHeld(slot);
    };
    bool anySessionOut = false;
    for (uint8_t const slot : InSlots()) anySessionOut = anySessionOut || sessionOut(slot);
    AgreeBox key;
    UBioSFPanel* panel = nullptr;
    proto::AgreeBoxRule rule{};
    BoxSource const* source = FindHostBox(&key, &panel, &rule);
    if (source && g_answeredValid && g_answered == key) source = nullptr;
    std::vector<UBioSFPanel*> waiting;
    if (source && source->waiting) source->waiting(&waiting);
    ReleaseUnwaited(source ? panel : nullptr, waiting);
    if (!source) {
        if (g_hb.up && IsPick(g_hb.rule))
            Log("agree: our pick of %s (%s) ends: its box gone (our pick %s, player 2's %s%s)", g_hb.name, BoxText(g_hb.key).c_str(), ButtonText(g_hb.hostPick),
                ButtonText(PartnerBoxPick()), g_hb.committing ? ", our commit's" : ""),
                g_host.dirty = true;
        else if (g_hb.up)
            Log("agree: our ready check of %s (%s) ends: its box gone (our Yes %d, player 2's %d%s)", g_hb.name, BoxText(g_hb.key).c_str(),
                HostBoxPick() == kBoxA, PartnerBoxPick() == kBoxA, g_hb.committing ? ", our commit's" : ""),
                g_host.dirty = true;
        for (BoxMessage const& m : g_boxInbox) {
            TakeBoxMessage(m);
            if (g_lines++ < 300)
                Log("agree: %s box message %u (%s) for %s dropped: no box of ours up (answered already, or not up yet)", Whose(m.slot), m.sequence,
                    m.press.command ? ButtonText(m.press.command) : "its view", BoxText(m.box).c_str());
        }
        g_hb = {}, g_boxInbox.clear();
        return;
    }
    if (!g_hb.up || !(g_hb.key == key)) {
        g_hb = {};
        g_hb.up = true, g_hb.key = key, g_hb.opened = OpenedAt(*source, key, true), g_hb.panel = panel, g_hb.name = source->name, g_hb.rule = rule, g_host.dirty = true;
        g_hb.source = source;
        if (!IsPick(rule)) g_hb.check.Open(++g_readyChecks);
        g_hb.since = GetTickCount64();
        SeenFromLast();
        if (IsPick(rule))
            Log("agree: both players' pick begins: %s (%s, rule %s), %s", source->name, BoxText(key).c_str(), proto::AgreeBoxRuleName(rule),
                !g_host.partnerIn  ? "with no partner our pick alone answers it (the game alone)"
                : anySessionOut ? (InSlots().size() > 1 ? "a player out of step until its reload: the others' picks answer it"
                                                        : "player 2 out of step until its reload: our pick alone answers it")
                : InSlots().size() > 1 ? "the button every player picks answers it"
                                       : "the button both players pick answers it");
        else
            Log("agree: a ready check begins: %s (%s, rule %s), %s", source->name, BoxText(key).c_str(), proto::AgreeBoxRuleName(rule),
                !g_host.partnerIn                            ? "with no partner our press alone answers it (the game alone)"
                : anySessionOut ? (InSlots().size() > 1 ? "a player out of step until its reload: the others confirm"
                                                        : "player 2 out of step until its reload: our press alone answers it")
                : InSlots().size() > 1 ? (rule == proto::AgreeBoxRule::ReadyCancel ? "every player confirms, anyone cancels" : "every player confirms (its one button)")
                : rule == proto::AgreeBoxRule::ReadyCancel ? "both players confirm, either cancels"
                                                           : "both players confirm (its one button)");
    }
    AskBox();
    for (uint8_t const slot : InSlots()) {
        BoxOther& b = BoxOtherOf(slot);
        if (b.out || !sessionOut(slot)) continue;
        Other const* o = FindOther(slot);
        b.out = true, b.pick = 0, g_host.dirty = true;
        Log("agree: %s game is out of step at %s (%s): %s until the reload", Whose(slot), g_hb.name,
            o && o->box.out ? o->box.outWhy.c_str() : "its resync held here", BoxStepSlots().empty() ? "we answer it alone" : "the others answer it");
    }
    AskBox();
    auto const catchIt = source->catchPanel ? source->catchPanel : &CatchBox;
    catchIt(panel);
    for (UBioSFPanel* p : waiting) catchIt(p);
    while (!g_boxInbox.empty()) {
        BoxMessage const m = std::move(g_boxInbox.front());
        g_boxInbox.pop_front();
        TakeBoxMessage(m);
        if (!(m.box == g_hb.key)) {
            if (g_lines++ < 300)
                Log("agree: %s %s for the box %s dropped: ours is %s", Whose(m.slot), m.press.command ? "press" : "view", BoxText(m.box).c_str(), BoxText(g_hb.key).c_str());
            continue;
        }
        BoxOther& other = BoxOtherOf(m.slot);
        if (!std::exchange(other.seen, true) && g_lines++ < 300)
            Log("agree: %s copy of %s (%s) is up there (its %s)", Whose(m.slot), g_hb.name, BoxText(g_hb.key).c_str(), m.press.command ? "press" : "view");
        if (m.press.command == 0) continue;
        if (g_hb.committing || other.out) {
            if (g_lines++ < 300) Log("agree: %s press %u on %s dropped: %s", Whose(m.slot), m.press.command, g_hb.name, other.out ? "it is out of step there" : "our commit has begun");
            continue;
        }
        if (IsPick(g_hb.rule)) {
            if (m.press.command != kBoxA && m.press.command != kBoxB) {
                if (g_lines++ < 300) Log("agree: %s press %u on %s (%s) dropped: not a box's A or B", Whose(m.slot), m.press.command, g_hb.name, BoxText(g_hb.key).c_str());
                continue;
            }
            bool const again = other.pick == m.press.command, clear = again && !source->keepsPick;
            other.pick = clear ? 0 : m.press.command;
            Log("agree: %s pick %s on %s (%s): %s", Whose(m.slot), ButtonText(m.press.command), g_hb.name, BoxText(g_hb.key).c_str(),
                clear ? "cleared (picked again)" : again ? "kept (picked again)" : "marked");
            continue;
        }
        if (m.press.command == kBoxA) {
            if (BoxPickOf(m.slot) != kBoxA) Log("agree: %s Yes on %s (%s)", Whose(m.slot), g_hb.name, BoxText(g_hb.key).c_str());
            g_hb.check.Answer(g_hb.check.Key(), m.slot, true);
        } else if (m.press.command == kBoxB) {
            if (g_hb.rule == proto::AgreeBoxRule::Ready) {
                if (g_lines++ < 300) Log("agree: %s No on %s (%s) dropped: the box has no B", Whose(m.slot), g_hb.name, BoxText(g_hb.key).c_str());
                continue;
            }
            g_hb.check.Answer(g_hb.check.Key(), m.slot, false);
            Log("agree: %s No on %s (%s): cancelled at once", Whose(m.slot), g_hb.name, BoxText(g_hb.key).c_str());
        } else if (g_lines++ < 300) {
            Log("agree: %s press %u on %s (%s) dropped: not a box's A or B", Whose(m.slot), m.press.command, g_hb.name, BoxText(g_hb.key).c_str());
        }
    }
    std::vector<uint8_t> presses;
    BoxPresses(source, panel, g_hb.name, &presses);
    for (uint8_t const pick : presses) {
        if (g_hb.committing || (pick == kBoxB && g_hb.rule == proto::AgreeBoxRule::Ready)) continue;
        game::PlayPress(PressSound(source, pick));
        if (IsPick(g_hb.rule)) {
            bool const again = g_hb.hostPick == pick, clear = again && !source->keepsPick;
            g_hb.hostPick = clear ? 0 : pick, g_host.dirty = true;
            Log("agree: our pick %s on %s (%s): %s", ButtonText(pick), g_hb.name, BoxText(g_hb.key).c_str(),
                clear ? "cleared (picked again)" : again ? "kept (picked again)" : "marked");
            continue;
        }
        if (pick == kBoxA) {
            Log("agree: our Yes on %s (%s)%s", g_hb.name, BoxText(g_hb.key).c_str(), HostBoxPick() == kBoxA ? ": marked already (a second Yes keeps it)" : "");
            g_hb.check.Answer(g_hb.check.Key(), 0, true), g_host.dirty = true;
        } else if (g_hb.check.Now() != vote::Check::Result::Cancelled) {
            g_hb.check.Answer(g_hb.check.Key(), 0, false);
            Log("agree: our No on %s (%s): cancelled at once", g_hb.name, BoxText(g_hb.key).c_str());
        }
    }
    if (g_hb.committing) return;
    size_t const voters = 1 + BoxStepSlots().size();
    bool const partner = voters > 1;
    char const* const name = g_hb.name;
    if (IsPick(g_hb.rule)) {
        uint8_t const button = g_hb.hostPick;
        if (!button || (partner && !EveryBoxPick(button))) return void(g_hb.commitDue = 0);
        if (CommitHeld(partner) || !CommitBox(panel, button, proto::AgreeEvent::Committed, 0)) return;
        Log("agree: %s committed with %s by %s: our box's %s at our frame start", name, ButtonText(button),
            VotersText(voters, "our pick alone", "both players' pick", "every player's pick"),
            g_hb.source && g_hb.source->commit ? "own commit" : button == kBoxA ? "aOnPress" : "bOnPress");
        return;
    }
    vote::Check::Result const result = g_hb.check.Now();
    if (result == vote::Check::Result::Cancelled) {
        uint8_t const by = static_cast<uint8_t>(g_hb.check.By());
        if (!CommitBox(panel, kBoxB, proto::AgreeEvent::Cancelled, by)) return;
        Log("agree: %s cancelled by %s No: our box's bOnPress at our frame start", name, by ? Whose(by) : "our");
        return;
    }
    if (result == vote::Check::Result::Agreed) {
        if (CommitHeld(partner) || !CommitBox(panel, kBoxA, proto::AgreeEvent::Committed, 0)) return;
        Log("agree: %s confirmed by %s: our box's aOnPress at our frame start", name, VotersText(voters, "our Yes alone", "both players' Yes", "every player's Yes"));
    }
}

void BoxState(proto::AgreeState* out, proto::AgreePlace const& madeAt) {
    proto::AgreeState& s = *out;
    s.box = g_hb.up;
    if (!s.box) return;
    s.boxKey = g_hb.key, s.boxRule = g_hb.rule, s.boxHostPick = PickOnWire(HostBoxPick());
    s.boxPlayers = !g_host.partnerIn ? proto::AgreePlayers::HostAlone : BoxStepSlots().empty() ? proto::AgreePlayers::OutOfStep : proto::AgreePlayers::Both;
    s.boxEvent = std::exchange(g_hb.event, proto::AgreeEvent::None), s.boxBy = g_hb.by;
    s.place = madeAt, s.opened = g_hb.opened;
}

void BoxMarks(Other const& o, proto::AgreeMarks* e) {
    if (g_hb.up) e->boxPick = PickOnWire(BoxPickOf(o.slot)), e->boxOut = o.in && BoxOutOf(o.slot);
}

void BoxUnsent() {
    g_hb.event = proto::AgreeEvent::None;
}

bool HostBoxUp() {
    return g_hb.up;
}

void ClientBoxFrame() {
    AgreeBox key;
    UBioSFPanel* panel = nullptr;
    proto::AgreeBoxRule rule{};
    BoxSource const* source = FindClientBox(&key, &panel, &rule);
    proto::AgreeState const& s = g_client.host;
    BoxSource const* const named = g_client.have && s.box ? SourceOf(s.boxKey.kind) : nullptr;
    char const* ours = nullptr;
    if (named && named->copyOtherRule && !(g_ruleNotedValid && g_ruleNoted == s.boxKey) && !(g_missingSent && g_missing == s.boxKey) &&
        named->copyOtherRule(s.boxKey, s.boxRule, &ours)) {
        g_ruleNotedValid = true, g_ruleNoted = s.boxKey;
        Log("agree: WARNING the host's ready check of its story box %s has the rule %s, our copy of that box %s: out of step", BoxText(s.boxKey).c_str(),
            proto::AgreeBoxRuleName(s.boxRule), ours);
        BoxMissing(s.boxKey, "our copy of the host's story box has another rule");
        net::Diverged("player 2's copy of the host's story box has another rule");
    }
    if (!source) {
        g_cb = {};
        return;
    }
    char const* name = source->name;
    if (!g_cb.up || !(g_cb.key == key)) {
        g_cb = {};
        g_cb.up = true, g_cb.key = key, g_cb.opened = OpenedAt(*source, key, false), g_cb.panel = panel, g_cb.name = name, g_cb.rule = rule;
        g_cb.source = source;
        if (g_lines++ < 300) {
            if (IsPick(rule))
                Log("agree: our copy of the host's %s (%s) takes our picks (both players pick the same, rule %s)", name, BoxText(key).c_str(),
                    proto::AgreeBoxRuleName(rule));
            else
                Log("agree: our copy of the host's %s (%s) takes our %s (the ready check, rule %s)", name, BoxText(key).c_str(),
                    rule == proto::AgreeBoxRule::ReadyCancel ? "Yes and No" : "OK", proto::AgreeBoxRuleName(rule));
        }
        proto::Agree view;
        view.kind = proto::AgreeKind::Box, view.box = key, view.press.command = 0;
        ClientSend(view);
        if (g_lines++ < 300) Log("agree: our view of %s (%s) to the host: message %u", name, BoxText(key).c_str(), view.sequence);
    }
    if (g_client.have && s.box && !(s.boxKey == key) && !g_cb.keyNoted) {
        proto::AgreePlace replay;
        bool const replayKnown = lockstep::ReplayPlace(&replay.kismetWorld, &replay.gap, &replay.items);
        if (!proto::AtOrAfter(s.place, g_cb.opened)) {
            if (!std::exchange(g_cb.staleNoted, true)) {
                counters::Add("agree: the host's box state older than our copy:", "not here yet", "ours %s at %s, the host's %s made at %s", BoxText(key).c_str(),
                              AtText(g_cb.opened).c_str(), BoxText(s.boxKey).c_str(), AtText(s.place).c_str());
                if (g_lines++ < 300)
                    Log("agree: our box %s (%s, up at %s) waits for the host's state of it: its latest (%s) was made at %s, before ours came up: not here yet",
                        name, BoxText(key).c_str(), AtText(g_cb.opened).c_str(), BoxText(s.boxKey).c_str(), AtText(s.place).c_str());
            }
        } else if (!replayKnown || !proto::AtOrAfter(replay, s.opened)) {
            if (!(g_cb.behindNoted && g_cb.behindKey == s.boxKey)) {
                g_cb.behindNoted = true, g_cb.behindKey = s.boxKey;
                counters::Add("agree: the host's box past our replay:", "behind", "ours %s, the host's %s up at %s, our replay at %s", BoxText(key).c_str(),
                              BoxText(s.boxKey).c_str(), AtText(s.opened).c_str(), replayKnown ? AtText(replay).c_str() : "-");
                if (g_lines++ < 300)
                    Log("agree: our box %s (%s) isn't the host's (%s, up at %s), and our replay (at %s) hasn't reached it: our replay brings the host's first",
                        name, BoxText(key).c_str(), BoxText(s.boxKey).c_str(), AtText(s.opened).c_str(), replayKnown ? AtText(replay).c_str() : "-");
            }
        } else {
            g_cb.keyNoted = true;
            Log("agree: WARNING our box %s (%s, up at %s) isn't the host's (%s, up at %s; its state made at %s), and our replay is at %s, at or past "
                "its place: out of step",
                name, BoxText(key).c_str(), AtText(g_cb.opened).c_str(), BoxText(s.boxKey).c_str(), AtText(s.opened).c_str(), AtText(s.place).c_str(),
                AtText(replay).c_str());
            BoxMissing(key, "our confirm box isn't the host's");
            net::Diverged("player 2's confirm box isn't the host's");
        }
    }
    bool const out = (g_missingSent && g_missing == key) || (g_client.have && s.box && s.boxKey == key && s.boxPlayers == proto::AgreePlayers::OutOfStep);
    std::vector<uint8_t> presses;
    BoxPresses(source, panel, name, &presses);
    for (uint8_t const press : presses) {
        bool const yes = press == kBoxA, no = press == kBoxB;
        if (out) {
            if (g_lines++ < 300)
                Log("agree: our %s on %s (%s) not sent: we're out of step there, Shepard's player answers it alone", yes ? "A" : "B", name, BoxText(key).c_str());
            continue;
        }
        game::PlayPress(PressSound(source, press));
        if (IsPick(g_cb.rule)) {
            proto::Agree m;
            m.kind = proto::AgreeKind::Box, m.box = key, m.press.command = yes ? kBoxA : kBoxB;
            ClientSend(m);
            g_cb.pending.push_back({m.sequence, m.press.command});
            Log("agree: our pick %s on %s (%s) to the host: message %u", ButtonText(m.press.command), name, BoxText(key).c_str(), m.sequence);
            continue;
        }
        if (yes && g_cb.yesSent) {
            if (g_lines++ < 300) Log("agree: our Yes on %s again: marked already (a second Yes keeps it)", name);
            continue;
        }
        if (no && g_cb.noSent) continue;
        proto::Agree m;
        m.kind = proto::AgreeKind::Box, m.box = key, m.press.command = yes ? kBoxA : kBoxB;
        ClientSend(m);
        if (yes) g_cb.yesSent = true, g_cb.yesSequence = m.sequence;
        else g_cb.noSent = true;
        Log("agree: our %s on %s (%s) to the host: message %u", yes ? "Yes" : "No", name, BoxText(key).c_str(), m.sequence);
    }
}

void BoxFollow(proto::AgreeState const* before) {
    proto::AgreeState const& m = g_client.host;
    for (BoxSource const& b : boxes::Sources()) {
        if (!b.follow) continue;
        if (before && before->box && before->boxKey.kind == b.kind && !(m.box && m.boxKey == before->boxKey)) b.follow(before->boxKey, proto::AgreeEvent::Cancelled);
        if (m.box && m.boxKey.kind == b.kind) b.follow(m.boxKey, m.boxEvent);
    }
}

void BoxTaken(uint32_t acked) {
    g_cb.pending.erase(std::remove_if(g_cb.pending.begin(), g_cb.pending.end(), [&](ClientBox::Pending const& p) { return p.sequence <= acked; }),
                       g_cb.pending.end());
    proto::AgreeState const& m = g_client.host;
    if (m.box && m.boxEvent != proto::AgreeEvent::None && IsPick(m.boxRule)) {
        Log("agree: the host's pick of the box %s: committed with %s by %s", BoxText(m.boxKey).c_str(), ButtonText(static_cast<uint8_t>(m.boxHostPick)),
            m.boxPlayers == proto::AgreePlayers::Both        ? "both players' pick"
            : m.boxPlayers == proto::AgreePlayers::OutOfStep ? "Shepard's player's pick alone (we're out of step there)"
                                                             : "Shepard's player's pick alone (no partner in its check)");
    } else if (m.box && m.boxEvent != proto::AgreeEvent::None) {
        char const* confirmed = m.boxPlayers == proto::AgreePlayers::Both        ? "both ready, confirmed"
                                : m.boxPlayers == proto::AgreePlayers::OutOfStep ? "confirmed by Shepard's player alone (we're out of step there)"
                                                                                 : "confirmed by Shepard's player alone (no partner in its check)";
        Log("agree: the host's ready check of the box %s: %s%s", BoxText(m.boxKey).c_str(), m.boxEvent == proto::AgreeEvent::Committed ? confirmed : "cancelled",
            m.boxEvent != proto::AgreeEvent::Cancelled ? ""
            : m.boxBy == 0                             ? " by Shepard's player's No"
            : m.boxBy == net::OwnSlot()                ? " by our No"
                                                       : " by the other player's No");
    }
}

void BoxNoSession() {
    for (ObjRef<UBioSFPanel> const& c : g_caughtPanels)
        if (UBioSFPanel* p = c.Held()) boxes::EndCatch(p, "no session: the game alone");
    g_caughtPanels.clear();
    g_hb = {}, g_cb = {}, g_boxInbox.clear();
}

void BoxNewSession() {
    g_answeredValid = false, g_boxLook = {};
    g_hb = {}, g_cb = {}, g_boxInbox.clear(), g_missingSent = false, g_ruleNotedValid = false, g_boxLine.clear(), g_boxHeading.clear();
    g_partnerBoxes.clear();
}

bool BoxCommand(std::string const& arg) {
    unsigned ms = 0;
    if (arg == "test holdcommit off" || sscanf(arg.c_str(), "test holdcommit %u", &ms) == 1) {
        if (arg == "test holdcommit off") ms = 0;
        g_testHoldCommitMs = ms;
        Log("agree: test: our box's commit %s", ms ? "held after both players' marks match (a plant: both marks stand meanwhile)" : "at the frame start the marks match");
        return true;
    }
    if (arg == "boxlook") return Log("agree: %s", boxlook::Status().c_str()), Log("agree: %s", boxlook::TabStatus().c_str()), true;
    return false;
}

void ShowBoxes(Role side) {
    g_boxLook = {}, g_boxLine.clear(), g_boxHeading.clear();
    ShowBox(side);
    BoxSource const* const shown = side == Role::Host && g_hb.up ? g_hb.source : side == Role::Client && g_cb.up ? g_cb.source : nullptr;
    for (BoxSource const& b : boxes::Sources())
        if (b.look) b.look(&b == shown ? g_boxLook : boxlook::Look{});
    boxlook::Apply(shown && shown->look ? boxlook::Look{} : g_boxLook);
}

void LogBox(Role side) {
    std::string boxSlots;
    if (side == Role::Host) {
        for (uint8_t const slot : InSlots())
            boxSlots += " s" + std::to_string(slot) + "=" + (BoxPickOf(slot) == kBoxA ? "1" : "0") + "/" + ButtonText(BoxPickOf(slot)) + "/" +
                        (BoxOutOf(slot) ? "out" : "in") + "/" + (SeenOf(slot) ? "1" : "0");
    } else if (side == Role::Client) {
        for (proto::AgreeMarks const& e : g_client.host.others)
            boxSlots += " s" + std::to_string(e.slot) + "=" + (e.boxPick == proto::AgreeBoxPick::A ? "1" : "0") + "/" +
                        ButtonText(static_cast<uint8_t>(e.boxPick)) + "/" + (e.boxOut ? "out" : "in") + "/-";
    }
    if (side == Role::Host) {
        Other const* p2 = PartnerOther();
        uint8_t const p2Pick = PartnerBoxPick();
        Log("agree: box status box=%d key=%s rule=%s yes.host=%d yes.p2=%d pick.host=%s pick.p2=%s players=%s committing=%d seen.p2=%d", g_hb.up ? 1 : 0,
            g_hb.up ? BoxText(g_hb.key).c_str() : "-", g_hb.up ? proto::AgreeBoxRuleName(g_hb.rule) : "-", HostBoxPick() == kBoxA ? 1 : 0,
            p2Pick == kBoxA ? 1 : 0, ButtonText(HostBoxPick()), ButtonText(p2Pick), !g_host.partnerIn ? "alone" : BoxStepSlots().empty() ? "out" : "both",
            g_hb.committing ? 1 : 0, p2 && SeenOf(p2->slot) ? 1 : 0);
    } else if (side == Role::Client) {
        proto::AgreeState const& s = g_client.host;
        bool const known = g_client.have && s.box && g_cb.up && s.boxKey == g_cb.key;
        proto::AgreeMarks const* own = OwnMarks();
        bool const out = known && (s.boxPlayers == proto::AgreePlayers::OutOfStep || (own && own->boxOut));
        Log("agree: box status box=%d key=%s rule=%s hostrule=%s yes.host=%d yes.p2=%d pick.host=%s pick.p2=%s pending=%zu sent.yes=%d sent.no=%d players=%s",
            g_cb.up ? 1 : 0, g_cb.up ? BoxText(g_cb.key).c_str() : "-", g_cb.up ? proto::AgreeBoxRuleName(g_cb.rule) : "-",
            known ? proto::AgreeBoxRuleName(s.boxRule) : "-", known && s.boxHostPick == proto::AgreeBoxPick::A ? 1 : 0,
            known && own && own->boxPick == proto::AgreeBoxPick::A ? 1 : 0, known ? ButtonText(static_cast<uint8_t>(s.boxHostPick)) : "-",
            g_cb.up ? ButtonText(ClientOwnPick()) : "-", g_cb.pending.size(), g_cb.yesSent ? 1 : 0, g_cb.noSent ? 1 : 0,
            !known ? "-" : out ? "out" : s.boxPlayers == proto::AgreePlayers::Both ? "both" : "alone");
    }
    if (side != Role::None) Log("agree: box slots own=%d%s", net::OwnSlot(), boxSlots.c_str());
}

void LogBoxLines() {
    if (!g_boxLine.empty()) Log("agree: box line: %s (its heading %s)", names::Plain(g_boxLine).c_str(), names::Plain(g_boxHeading).c_str());
    if (g_boxLook.tab) Log("agree: box tab: %s", boxlook::TabWords(g_boxLook, " · ").c_str());
}

}

void OnHostBoxAnswer(proto::AgreeBox const& key, bool a) {
    if (Side() != Role::Host) return;
    if (g_hb.up && g_hb.key == key && g_hb.committing && g_hb.commitButton == (a ? kBoxA : kBoxB)) {
        if (g_lines++ < 300) Log("agree: our box %s answered with %s: our commit's", g_hb.name, a ? "A" : "B");
    } else if (g_hb.up && g_hb.key == key && g_hb.committing && g_hb.source && g_hb.source->commit) {
        Log("agree: WARNING our %s answered with %s, not the agreed %s our commit held: the agreed choice overridden", g_hb.name, a ? "A" : "B",
            g_hb.commitButton == kBoxA ? "A" : "B");
    } else {
        Log("agree: our box (%s) answered with %s outside the ready check (%s): a module's call of its press, past its input catch", BoxText(key).c_str(),
            a ? "A" : "B", !g_hb.up ? "none up" : !(g_hb.key == key) ? "another box's" : g_hb.committing ? "our commit was the other button" : "waiting for both players");
    }
    g_answeredValid = true, g_answered = key;
    if (g_hb.up && g_hb.key == key) {
        if (g_hb.event != proto::AgreeEvent::None) g_host.dirty = true, HostSend(true);
        if (IsPick(g_hb.rule))
            Log("agree: our pick of %s (%s) ends at its answer (our pick %s, player 2's %s)", g_hb.name, BoxText(key).c_str(), ButtonText(g_hb.hostPick),
                ButtonText(PartnerBoxPick()));
        else
            Log("agree: our ready check of %s (%s) ends at its answer (our Yes %d, player 2's %d)", g_hb.name, BoxText(key).c_str(), HostBoxPick() == kBoxA,
                PartnerBoxPick() == kBoxA);
        g_hb = {};
        g_host.dirty = true;
    }
}

void BoxMissing(proto::AgreeBox const& key, char const* why) {
    if (conversation::GetRole() != conversation::Role::Client || (g_missingSent && g_missing == key)) return;
    g_missing = key, g_missingSent = true;
    proto::Agree m;
    m.kind = proto::AgreeKind::BoxOutOfStep, m.box = key, m.why = why;
    if (m.why.size() > proto::kMaxAgreeWhy) m.why.resize(proto::kMaxAgreeWhy);
    proto::AgreeState const& s = g_client.host;
    BoxSource const* const source = SourceOf(key.kind);
    bool const pick = (source && source->alwaysPick) ||
                      (g_client.have && s.box && s.boxKey == key ? IsPick(s.boxRule) : g_cb.up && g_cb.key == key && IsPick(g_cb.rule));
    if (pick) Log("agree: our box %s didn't come (%s): out of step there, Shepard's player chooses alone until the reload", BoxText(key).c_str(), why);
    else Log("agree: our box %s didn't come (%s): out of step there, Shepard's player confirms alone until the reload", BoxText(key).c_str(), why);
    ClientSend(m);
}

void StoryBoxMissing(proto::AgreeBoxKind kind, uint8_t world, uint32_t pass, char const* why) {
    proto::AgreeState const& s = g_client.host;
    AgreeBox key{kind, world, pass, 0};
    if (g_client.have && s.box && s.boxKey.kind == kind && s.boxKey.kismetWorld == world && s.boxKey.gap == pass) key = s.boxKey;
    BoxMissing(key, why);
}

bool BoxNotice(std::wstring* heading, std::wstring* line, char const** icon) {
    if (g_boxLine.empty()) return false;
    *heading = g_boxHeading, *line = g_boxLine, *icon = g_boxIcon;
    return true;
}

UBioSFPanel* HostBoxPanel() {
    return Side() == Role::Host && g_hb.up && (!g_hb.source || g_hb.source->pointer) ? g_hb.panel.Held() : nullptr;
}

}
