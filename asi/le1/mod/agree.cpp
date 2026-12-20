// Copyright © 2026 Konstantin Köppe and Dominik König (Mellow Fellows) and contributors (see CONTRIBUTORS)
// SPDX-License-Identifier: LicenseRef-MellowFellows-Noncommercial-1.0
// See LICENSE.md.
#include "agree.hpp"

#include <windows.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <deque>
#include <string>
#include <utility>
#include <vector>

#include "LESDK/Headers.hpp"
#include "areamap.hpp"
#include "boxlook.hpp"
#include "common/engine.hpp"
#include "common/log.hpp"
#include "common/objref.hpp"
#include "common/reflect.hpp"
#include "conversation.hpp"
#include "counters.hpp"
#include "flash.hpp"
#include "galaxy.hpp"
#include "kismetbox.hpp"
#include "lockstep.hpp"
#include "msgbox.hpp"
#include "menusound.hpp"
#include "mirror.hpp"
#include "names.hpp"
#include "padicon.hpp"
#include "text.hpp"
#include "net.hpp"
#include "notice.hpp"
#include "partyselect.hpp"
#include "pointing.hpp"
#include "recorder.hpp"
#include "specialization.hpp"
#include "uilock.hpp"
#include "wheellook.hpp"

using namespace mecoop;

namespace agree {

namespace {

using proto::AgreePress;
using proto::ConvPlace;

constexpr int kConversationId = 5;
constexpr size_t kMaxCaught = 16;

UFunction* g_skipExec = nullptr;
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
unsigned g_frame = 0;
unsigned g_lines = 0;
bool g_testHideWheel = false;

struct Pick {
    bool set = false;
    AgreePress press;
};

struct Other {
    uint8_t slot = 0;
    Pick pick;
    bool skip = false;
    uint8_t skipCommand = 0;
    uint32_t acked = 0;
    bool viewKnown = false, wheel = false;
    ConvPlace round;
    uint32_t viewTag = 0;
    bool in = false;
    bool out = false, outByHeld = false;
    std::string outWhy;
    bool boxOut = false;
    std::string boxOutWhy;
};
struct Host {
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
    std::vector<Other> others;
    bool partnerIn = false;
    wheellook::Arrow partnerArrowFrames;
    bool partnerArrow = false;
    ULONGLONG waitingSince = 0;
    proto::AgreeEvent event = proto::AgreeEvent::None;
    uint32_t sequence = 0;
    bool dirty = false;
} g_h;
struct ConvMessage : proto::Agree {
    uint32_t tag = 0;
    uint8_t slot = 0;
};

Other& OtherOf(uint8_t slot) {
    auto it = std::find_if(g_h.others.begin(), g_h.others.end(), [&](Other const& o) { return o.slot >= slot; });
    if (it != g_h.others.end() && it->slot == slot) return *it;
    Other o;
    o.slot = slot;
    return *g_h.others.insert(it, o);
}
Other const* FindOther(uint8_t slot) {
    for (Other const& o : g_h.others)
        if (o.slot == slot) return &o;
    return nullptr;
}
char const* Who(uint8_t slot) {
    return slot == 2 ? "player 3" : "player 2";
}
char const* Whose(uint8_t slot) {
    return slot == 2 ? "player 3's" : "player 2's";
}
std::vector<uint8_t> InSlots() {
    std::vector<uint8_t> in;
    for (Other const& o : g_h.others)
        if (o.in) in.push_back(o.slot);
    return in;
}
std::vector<uint8_t> StepSlots() {
    std::vector<uint8_t> in;
    for (Other const& o : g_h.others)
        if (o.in && !o.out) in.push_back(o.slot);
    return in;
}
Other const* PartnerOther() {
    for (Other const& o : g_h.others)
        if (o.in) return &o;
    return nullptr;
}
void ClearPicks() {
    for (Other& o : g_h.others) o.pick = {};
}
void ClearSkips() {
    for (Other& o : g_h.others) o.skip = false;
}
bool AnySkip() {
    for (Other const& o : g_h.others)
        if (o.skip) return true;
    return false;
}
size_t Majority(size_t voters) {
    return voters / 2 + 1;
}
bool MajorityPick(uint8_t* location, uint8_t* command, size_t* votes, size_t* voters) {
    std::vector<AgreePress> picks;
    if (g_h.host.set) picks.push_back(g_h.host.press);
    std::vector<uint8_t> const step = StepSlots();
    for (uint8_t const slot : step)
        for (Other const& o : g_h.others)
            if (o.slot == slot && o.pick.set) picks.push_back(o.pick.press);
    *voters = 1 + step.size();
    for (AgreePress const& candidate : picks) {
        size_t n = 0;
        bool allTwo = true;
        for (AgreePress const& p : picks)
            if (p.location == candidate.location) ++n, allTwo = allTwo && p.command == 2;
        if (n < Majority(*voters)) continue;
        *location = candidate.location, *command = allTwo ? 2 : 4, *votes = n;
        return true;
    }
    return false;
}
bool MajoritySkip(uint8_t* command, size_t* votes, size_t* voters) {
    std::vector<uint8_t> const step = StepSlots();
    *voters = 1 + step.size();
    size_t n = g_h.hostSkip ? 1 : 0;
    uint8_t first = g_h.hostSkip ? g_h.hostSkipCommand : 0;
    for (uint8_t const slot : step)
        for (Other const& o : g_h.others)
            if (o.slot == slot && o.skip) ++n, first = first ? first : o.skipCommand;
    if (n < Majority(*voters) || !first) return false;
    *command = first, *votes = n;
    return true;
}
std::vector<uint8_t> BehindSlots() {
    std::vector<uint8_t> behind;
    if (!g_h.wheel) return behind;
    for (uint8_t const slot : StepSlots()) {
        Other const* o = FindOther(slot);
        if (!(o && o->viewKnown && o->round == g_h.round && o->wheel)) behind.push_back(slot);
    }
    return behind;
}
std::deque<ConvMessage> g_inbox;

struct Client {
    bool have = false;
    proto::AgreeState host;
    uint32_t sequence = 0;
    struct Pending {
        uint32_t sequence = 0;
        bool pick = false;
        ConvPlace key;
        uint8_t page = 0;
        uint16_t pageCount = 0;
        AgreePress press;
    };
    std::vector<Pending> pending;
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

using proto::AgreeBox;
uilock::Catch const kBoxCatch{{"ABtn", "BBtn"}, {65, 66}};

struct BoxSource {
    proto::AgreeBoxKind kind;
    bool (*host)(AgreeBox*, UBioSFPanel**, proto::AgreeBoxRule*);
    bool (*client)(AgreeBox*, UBioSFPanel**, proto::AgreeBoxRule*);
    char const* name;
    void (*waiting)(std::vector<UBioSFPanel*>*);
    void (*catchPanel)(UBioSFPanel*) = nullptr;
    void (*presses)(UBioSFPanel*, std::vector<uint8_t>*) = nullptr;
    bool (*commit)(UBioSFPanel*, uint8_t) = nullptr;
    void (*look)(boxlook::Look const&) = nullptr;
    bool pointer = true;
    bool keepsPick = false;
    char const* (*pressSound)(uint8_t) = nullptr;
    void (*follow)(AgreeBox const&, proto::AgreeEvent) = nullptr;
};
BoxSource const kBoxSources[] = {
    {proto::AgreeBoxKind::PartyConfirm, &partyselect::HostConfirmBox, &partyselect::ClientConfirmBox, "the squad screen's confirm box", nullptr},
    {proto::AgreeBoxKind::MapConfirm, &galaxy::HostConfirmBox, &galaxy::ClientConfirmBox, "the galaxy map's jump confirm box", nullptr},
    {proto::AgreeBoxKind::StoryBox, &kismetbox::HostReadyBox, &kismetbox::ClientReadyBox, "the story box", &kismetbox::HostReadyWaiting},
    {proto::AgreeBoxKind::AreaMapReturn, &areamap::HostReturnBox, &areamap::ClientReturnBox, "the area map's Return to the Normandy box", nullptr},
    {proto::AgreeBoxKind::Specialization, &specialization::HostBox, &specialization::ClientBox, "the specialization screen", nullptr,
     &specialization::CatchPanel, &specialization::Presses, &specialization::Commit, &specialization::Look, false, true,
     &specialization::PressSound},
    {proto::AgreeBoxKind::CareerStart, &mirror::HostStartBox, &mirror::ClientStartBox, "the new career's start box", nullptr, nullptr, nullptr,
     &mirror::CommitStartBox, nullptr, false, false, nullptr, &mirror::FollowStartBox},
};

char const* PressSound(BoxSource const* source, uint8_t button) {
    if (source && source->pressSound) return source->pressSound(button);
    return button == msgbox::kB ? "MessageBoxB" : "MessageBoxA";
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

proto::AgreePlace OpenedAt(AgreeBox const& key, bool host) {
    if (key.kind == proto::AgreeBoxKind::StoryBox) return host ? kismetbox::HostOpenedAt() : kismetbox::ClientOpenedAt();
    return {key.kismetWorld, key.gap, key.item + 1};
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
    uint8_t hostPick = 0;
    std::vector<BoxOther> others;
    bool veto = false;
    uint8_t vetoBy = 0;
    bool committing = false;
    uint8_t commitButton = 0;
    bool waitLogged = false;
    proto::AgreeEvent event = proto::AgreeEvent::None;
    uint8_t by = 0;
    ULONGLONG since = 0;
    ULONGLONG commitDue = 0;
    BoxSource const* source = nullptr;
} g_hb;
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
    AgreeBox key;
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
uint8_t BoxPickOf(uint8_t slot) {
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
    o.acked = std::max(o.acked, m.sequence), g_h.dirty = true;
    auto it = std::find_if(g_partnerBoxes.begin(), g_partnerBoxes.end(), [&](LastBox const& b) { return b.slot == m.slot; });
    if (it == g_partnerBoxes.end()) it = g_partnerBoxes.insert(it, LastBox{m.slot});
    it->key = m.box, it->tag = m.tag;
}

bool IsPick(proto::AgreeBoxRule rule) {
    return rule == proto::AgreeBoxRule::Pick;
}
char const* ButtonText(uint8_t pick) {
    return pick == msgbox::kA ? "A" : pick == msgbox::kB ? "B" : "-";
}
static_assert(static_cast<uint8_t>(proto::AgreeBoxPick::A) == msgbox::kA && static_cast<uint8_t>(proto::AgreeBoxPick::B) == msgbox::kB);
proto::AgreeBoxPick PickOnWire(uint8_t pick) {
    return pick == msgbox::kA ? proto::AgreeBoxPick::A : pick == msgbox::kB ? proto::AgreeBoxPick::B : proto::AgreeBoxPick::None;
}
bool g_answeredValid = false;
AgreeBox g_answered;
std::vector<ObjRef<UBioSFPanel>> g_caughtPanels;

void CatchBox(UBioSFPanel* panel) {
    uilock::CatchOwn(panel, kBoxCatch);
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
        if (p) uilock::EndCatch(p, "no ready check of ours on it or waiting for it: the game alone's");
        g_caughtPanels.erase(g_caughtPanels.begin() + static_cast<std::ptrdiff_t>(i));
    }
}

void BoxPresses(BoxSource const* source, UBioSFPanel* panel, char const* name, std::vector<uint8_t>* out) {
    if (source && source->presses) return source->presses(panel, out);
    for (uilock::Kept const& k : uilock::ResolveHeld(panel)) {
        uint8_t const pick = k.element == "ABtn" || k.key == 65 ? msgbox::kA : k.element == "BBtn" || k.key == 66 ? msgbox::kB : 0;
        if (!pick) continue;
        if (k.repeat) {
            if (g_lines++ < 300) Log("agree: our key %u on %s again with no key up since: a repeat, no press (a held key is one press)", k.key, name);
            continue;
        }
        out->push_back(pick);
    }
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
std::wstring g_line;
std::wstring g_boxLine, g_boxHeading;
char const* g_boxIcon = "info";

enum class Role { None, Host, Client };

Role Side() {
    conversation::Role const r = conversation::GetRole();
    if (r == conversation::Role::Host) return Role::Host;
    if (r == conversation::Role::Client && net::ClientInSession() && (lockstep::Driven() || (mirror::Following() && !mirror::GaveUp())) && !net::ClientLoading()) return Role::Client;
    return Role::None;
}

std::string PlaceText(ConvPlace const& p) {
    char b[64];
    snprintf(b, sizeof b, "%u/%u/%u/%u", p.run, p.kismetWorld, p.gap, p.item);
    return b;
}

std::string PickText(Pick const& p) {
    return p.set ? std::to_string(p.press.location) + ":" + std::to_string(p.press.command) : "-";
}

int NumReplies(UBioConversation* c) {
    return static_cast<int>(c->m_lstCurrentReplyIndices.Count());
}

int Category(UBioConversation* c, int reply) {
    UBioConversation_execGetReplyCategory_Parms p{};
    p.nIndex = reply;
    CallFunction(c, L"GetReplyCategory", &p, true);
    return p.ReturnValue;
}

int ReplyAt(UBioSFHandler_Conversation* h, UBioConversation* c, uint8_t location) {
    if (location >= 6) return -1;
    if (h->m_bDisplayInvestigateSubMenu) {
        UBioSFHandler_Conversation_execGetInvestigateReplyFromWheelLocation_Parms p{};
        p.oConversation = c, p.nWheelLocation = location;
        CallFunction(h, L"GetInvestigateReplyFromWheelLocation", &p, true);
        return p.ReturnValue;
    }
    int const category = h->m_aReplyLocations[location];
    for (int i = 0; i < NumReplies(c); ++i)
        if (Category(c, i) == category) return i;
    return 0;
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
    int const reply = ReplyAt(h, c, p.location);
    if (reply < 0) return *refused = "no reply there", false;
    if (Style(c, reply) == 4) return *refused = "a greyed reply (GetReplyGUIStyle 4)", false;
    *out = {p.location, reply, ExportId(c, reply), p.command};
    return true;
}

bool SkipTaken(UBioConversation* c) {
    conversation::SkipTrial const t = conversation::TrySkip();
    if (t == conversation::SkipTrial::Takes) return true;
    if (t == conversation::SkipTrial::Refused) menusound::PlayPress("ConvError");
    if (g_lines++ < 300)
        Log("agree: our skip press makes no mark: our game %s (node timer %.2f, the no-skip buffer %s)",
            t == conversation::SkipTrial::Refused ? "would refuse it (SkipNode 0, its ConvError)" : "would take it back", c->m_fNodePlayTimer,
            c->m_fNodePlayTimer < NoSkipBuffer() ? "not passed" : "passed");
    return false;
}

void ResetHost(UBioConversation* c) {
    bool const had = g_h.keyed;
    uint32_t const sequence = g_h.sequence;
    bool const partnerIn = g_h.partnerIn;
    std::vector<Other> others;
    for (Other const& o : g_h.others) {
        Other kept;
        kept.slot = o.slot, kept.acked = o.acked, kept.in = o.in, kept.boxOut = o.boxOut, kept.boxOutWhy = o.boxOutWhy;
        others.push_back(kept);
    }
    g_h = {};
    g_h.sequence = sequence, g_h.others = std::move(others), g_h.partnerIn = partnerIn;
    g_h.conversation = c;
    g_h.dirty = had || c;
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
            menusound::PlayPress("ConvError");
            if (g_lines++ < 300) Log("agree: our pick at location %u makes no mark: %s (the game's ConvError)", p.location, refused);
            return;
        }
        bool const clear = g_h.host.set && g_h.host.press.location == press.location;
        menusound::PlayPress("ConvSelect");
        if (clear) g_h.host = {};
        else g_h.host = {true, press};
        g_h.dirty = true;
        if (g_lines++ < 300)
            Log("agree: our pick %s: location %u, reply %d (export %d), command %u, round %s page %u/%u", clear ? "cleared (pressed again)" : "marked", press.location,
                press.reply, press.exportId, press.command, PlaceText(g_h.round).c_str(), g_h.page, g_h.pageCount);
        return;
    }
    if (p.command == 1 && !SkipTaken(c)) return;
    g_h.hostSkip = !g_h.hostSkip, g_h.hostSkipCommand = p.command, g_h.dirty = true;
    if (g_lines++ < 300)
        Log("agree: our skip %s (command %u) on the line %s (node timer %.2f)", g_h.hostSkip ? "marked" : "cleared (pressed again)", p.command, PlaceText(g_h.line).c_str(),
            c->m_fNodePlayTimer);
}

void HostPartnerMessage(UBioConversation* c, UBioSFHandler_Conversation* h, ConvMessage const& m) {
    Other& o = OtherOf(m.slot);
    o.acked = std::max(o.acked, m.sequence), g_h.dirty = true;
    if (m.kind == proto::AgreeKind::View || m.kind == proto::AgreeKind::Pick || m.kind == proto::AgreeKind::Skip)
        o.viewKnown = true, o.wheel = m.wheel, o.round = m.round, o.viewTag = m.tag;
    if (m.kind == proto::AgreeKind::View) return;
    if (m.kind == proto::AgreeKind::OutOfStep) {
        if (m.round.run != g_h.round.run && m.round.run != 0) return;
        if (o.out) return void(o.outByHeld = false);
        o.out = true, o.outByHeld = false, o.outWhy = m.why, o.pick = {}, o.skip = false;
        Log("agree: %s game is out of step in this conversation (%s): %s until the reload", Whose(m.slot), m.why.c_str(),
            StepSlots().empty() ? "we choose alone" : "the others choose by the majority");
        return;
    }
    if (o.out) return;
    if (m.kind == proto::AgreeKind::Skip) {
        if (m.line != g_h.line) {
            if (g_lines++ < 300) Log("agree: %s skip for the line %s dropped: ours is %s", Whose(m.slot), PlaceText(m.line).c_str(), PlaceText(g_h.line).c_str());
            return;
        }
        o.skip = !o.skip, o.skipCommand = m.press.command;
        if (g_lines++ < 300) Log("agree: %s skip %s (its command %u) on the line %s", Whose(m.slot), o.skip ? "marked" : "cleared", m.press.command, PlaceText(g_h.line).c_str());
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
    int const reply = ReplyAt(h, c, m.press.location);
    int const exportId = reply >= 0 ? ExportId(c, reply) : 0;
    if (reply != m.press.reply || exportId != m.press.exportId) {
        char why[160];
        snprintf(why, sizeof why, "its pick at location %u maps to reply %d (export %d) there, %d (export %d) here", m.press.location, m.press.reply, m.press.exportId,
                 reply, exportId);
        o.out = true, o.outByHeld = false, o.outWhy = why, o.pick = {}, o.skip = false;
        Log("agree: WARNING %s game is out of step: %s: %s until the reload", Whose(m.slot), why, StepSlots().empty() ? "we choose alone" : "the others choose by the majority");
        net::DivergedHere(m.slot == 2 ? "player 3's reply wheel maps a location to another reply than ours"
                                      : "player 2's reply wheel maps a location to another reply than ours");
        return;
    }
    bool const clear = o.pick.set && o.pick.press.location == m.press.location;
    if (clear) o.pick = {};
    else o.pick = {true, m.press};
    if (g_lines++ < 300)
        Log("agree: %s pick %s: location %u, reply %d (export %d), command %u, round %s page %u/%u", Whose(m.slot), clear ? "cleared" : "marked", m.press.location, reply, exportId,
            m.press.command, PlaceText(g_h.round).c_str(), g_h.page, g_h.pageCount);
}

char const* VotersText(size_t voters, char const* alone, char const* both, char const* majority) {
    return voters <= 1 ? alone : voters == 2 ? both : majority;
}

void HostCommit(UBioConversation* c, UBioSFHandler_Conversation* h) {
    uint8_t location = 0, command = 0;
    size_t votes = 0, voters = 0;
    if (h && !g_h.closed && h->m_bDisplayingWheel && MajorityPick(&location, &command, &votes, &voters)) {
        bool const before = h->m_bDisplayInvestigateSubMenu != 0;
        int const entry = c->m_nCurrentEntry;
        uint32_t const queued = conversation::QueueReplyCalls();
        {
            menusound::RunScope run("ConvSelect");
            RunCommand(h, command, location);
        }
        bool const after = conversation::WheelHandler() == h && h->m_bDisplayInvestigateSubMenu != 0;
        bool const reply = conversation::QueueReplyCalls() != queued;
        g_h.host = {}, ClearPicks(), g_h.dirty = true;
        if (reply) g_h.closed = true, g_h.page = after ? 1 : 0, g_h.event = proto::AgreeEvent::Committed;
        else if (after != before) g_h.page = after ? 1 : 0, ++g_h.pageCount, g_h.event = proto::AgreeEvent::Committed;
        else g_h.event = proto::AgreeEvent::Refused;
        Log("agree: %s at location %u committed by our HandleEvent(%u) at our frame start (entry %d -> %d): %s",
            VotersText(voters, "our pick alone", "both players' pick", "the majority's pick"), location, command, entry, conversation::Running() ? conversation::Running()->m_nCurrentEntry : -1,
            reply ? "a reply queued, the round done" : after != before ? (after ? "the Investigate sub-menu now" : "the main page again") : "refused by our game (no reply there)");
        return;
    }
    if (h && MajoritySkip(&command, &votes, &voters)) {
        bool refused = false;
        menusound::RunScope run(nullptr);
        if (command == 1) {
            refused = conversation::TrySkip() == conversation::SkipTrial::Refused;
            RunCommand(h, 1, -1);
        } else {
            conversation::RecordForceReplies([&] { RunCommand(h, 3, -1); });
        }
        g_h.hostSkip = false, ClearSkips(), g_h.dirty = true;
        g_h.event = refused ? proto::AgreeEvent::Refused : proto::AgreeEvent::Committed;
        Log("agree: %s committed by our HandleEvent(%u) at our frame start (entry %d, node timer %.2f)%s",
            VotersText(voters, "our skip alone", "both players' skip", "the majority's skip"), command,
            c->m_nCurrentEntry, c->m_fNodePlayTimer, refused ? ": refused by our game (its ConvError on both)" : "");
    }
}

unsigned g_testHoldMs = 0;
proto::AgreePlace g_madeAt;
bool g_again = false;
std::deque<std::pair<ULONGLONG, proto::AgreeState>> g_held;

void SendState(proto::AgreeState const& s, bool now) {
    if (g_testHoldMs && !now) {
        g_held.push_back({GetTickCount64() + g_testHoldMs, s});
        return;
    }
    while (!g_held.empty()) {
        net::SendAgreeState(g_held.front().second);
        g_held.pop_front();
    }
    net::SendAgreeState(s);
}

void SendHeld() {
    ULONGLONG const now = GetTickCount64();
    while (!g_held.empty() && g_held.front().first <= now) {
        net::SendAgreeState(g_held.front().second);
        g_held.pop_front();
    }
}

proto::AgreePlace HostPlace() {
    uint32_t world = 0, gap = 0, items = 0;
    if (!rec::RecordPlace(&world, &gap, &items)) return {};
    return {static_cast<uint8_t>(world), gap, items};
}

void HostSend(bool now = false) {
    if (!now) SendHeld();
    if (!g_h.dirty) return;
    g_h.dirty = false;
    bool const again = std::exchange(g_again, false);
    if (!net::HostWithPartner()) return void((g_h.event = proto::AgreeEvent::None, g_hb.event = proto::AgreeEvent::None));
    proto::AgreeState s;
    s.sequence = ++g_h.sequence, s.conversation = g_h.keyed;
    s.round = g_h.round, s.page = g_h.page, s.pageCount = g_h.pageCount, s.wheel = g_h.wheel, s.closed = g_h.closed;
    s.hostPick = g_h.host.set, s.host = g_h.host.press;
    s.line = g_h.line, s.hostSkip = g_h.hostSkip;
    bool const anyIn = g_h.partnerIn;
    s.players = !anyIn ? proto::AgreePlayers::HostAlone : StepSlots().empty() ? proto::AgreePlayers::OutOfStep : proto::AgreePlayers::Both;
    s.event = std::exchange(g_h.event, proto::AgreeEvent::None);
    s.box = g_hb.up;
    g_madeAt = HostPlace();
    if (s.box) {
        s.boxKey = g_hb.key, s.boxRule = g_hb.rule, s.boxHostPick = PickOnWire(g_hb.hostPick);
        s.boxPlayers = !anyIn ? proto::AgreePlayers::HostAlone : BoxStepSlots().empty() ? proto::AgreePlayers::OutOfStep : proto::AgreePlayers::Both;
        s.boxEvent = std::exchange(g_hb.event, proto::AgreeEvent::None), s.boxBy = g_hb.by;
        s.place = g_madeAt, s.opened = g_hb.opened;
    }
    for (Other const& o : g_h.others) {
        proto::AgreeMarks e;
        e.slot = o.slot, e.acked = o.acked, e.pick = o.pick.set, e.press = o.pick.press, e.skip = o.skip, e.out = o.in && o.out;
        if (s.box) e.boxPick = PickOnWire(BoxPickOf(o.slot)), e.boxOut = o.in && BoxOutOf(o.slot);
        s.others.push_back(e);
    }
    if (again) {
        std::vector<uint8_t> bytes;
        wire::Failure why;
        if (proto::EncodePacket(s, 0, bytes, why)) counters::Add("agree: our box state again, our records moved past it:", "", "%zu bytes", bytes.size());
    }
    SendState(s, now);
}

void HostConversation();
void HostBoxFrame();

void HostPlayerInOut(uint8_t slot, bool in) {
    g_h.dirty = true;
    if (in) {
        uint32_t const entered = net::PlayerEnteredTag(slot);
        Other& o = OtherOf(slot);
        o.in = true, o.acked = 0;
        bool const sameWorld = entered && o.viewKnown && o.viewTag == entered;
        if (!sameWorld) o.viewKnown = false;
        std::erase_if(g_inbox, [&](ConvMessage const& m) { return m.slot == slot && (!entered || m.tag != entered); });
        std::erase_if(g_boxInbox, [&](BoxMessage const& m) { return m.slot == slot && (!entered || m.tag != entered); });
        std::erase_if(g_partnerBoxes, [&](LastBox const& b) { return b.slot == slot && (!entered || b.tag != entered); });
        SeenFromLast();
        if (g_hb.up && InSlots().size() == 1) g_hb.since = GetTickCount64();
        if (g_hb.up && g_lines++ < 300)
            Log("agree: %s entered our world during our check of %s (%s): its copy %s", Who(slot), g_hb.name, BoxText(g_hb.key).c_str(),
                SeenOf(slot) ? "is up there (its message of this world kept)" : "not seen yet (the waiting line counts from now)");
        if (o.boxOut) Log("agree: %s is in our world again: in step for the ready checks again", Who(slot));
        o.out = false, o.outByHeld = false, o.boxOut = false, o.boxOutWhy.clear();
        for (BoxOther& b : g_hb.others)
            if (b.slot == slot) b.out = false;
        if (sameWorld && o.viewKnown && g_lines++ < 300)
            Log("agree: %s entered our world with its conversation view of this world kept (wheel %d, round %s)", Who(slot), o.wheel,
                PlaceText(o.round).c_str());
        return;
    }
    std::erase_if(g_h.others, [&](Other const& o) { return o.slot == slot; });
    std::erase_if(g_hb.others, [&](BoxOther const& b) { return b.slot == slot; });
    std::erase_if(g_inbox, [&](ConvMessage const& m) { return m.slot == slot; });
    std::erase_if(g_boxInbox, [&](BoxMessage const& m) { return m.slot == slot; });
    std::erase_if(g_partnerBoxes, [&](LastBox const& b) { return b.slot == slot; });
    bool const alone = InSlots().empty();
    if (alone) g_h.partnerArrow = false;
    if (g_h.keyed) Log("agree: %s left: %s", Who(slot), alone ? "our marks commit alone from here (the game alone)" : "the others' marks commit by the majority from here");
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

void HostFrame() {
    bool const creating = mirror::Leading();
    for (uint8_t slot = 1; slot <= net::kPlayerSlots; ++slot) {
        bool const in = net::PlayerInOurWorld(slot) || (creating && mirror::PlayerFollows(slot));
        Other const* o = FindOther(slot);
        if (in != (o && o->in)) HostPlayerInOut(slot, in);
    }
    g_h.partnerIn = !InSlots().empty();
    HostConversation();
    HostBoxFrame();
    if (g_hb.up && !(HostPlace() == g_madeAt) && !std::exchange(g_h.dirty, true)) g_again = true;
    HostSend();
}

void HostConversation() {
    UBioConversation* c = conversation::Running();
    ConvPlace round, line;
    bool const keyed = c && conversation::Places(&round, &line);
    UBioSFHandler_Conversation* h = keyed ? conversation::WheelHandler() : nullptr;
    bool const partnerIn = g_h.partnerIn;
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
        g_h.round = round, g_h.page = h && h->m_bDisplayInvestigateSubMenu ? 1 : 0, g_h.pageCount = 0, g_h.closed = false, g_h.host = {}, ClearPicks(), g_h.dirty = true;
        if (g_lines++ < 300) Log("agree: a new round %s (entry %d)", PlaceText(round).c_str(), c->m_nCurrentEntry);
    }
    uint8_t const page = h && h->m_bDisplayInvestigateSubMenu ? 1 : 0;
    if (page != g_h.page && !g_h.closed) {
        g_h.page = page, ++g_h.pageCount, g_h.host = {}, ClearPicks(), g_h.dirty = true;
        Log("agree: our wheel's page changed outside a commit (now %u): the picks cleared", page);
    }
    if (line != g_h.line) {
        if ((g_h.hostSkip || AnySkip()) && g_lines++ < 300) {
            Other const* first = PartnerOther();
            Log("agree: the line %s ended with its skip marks (ours %d, player 2's %d)", PlaceText(g_h.line).c_str(), g_h.hostSkip, first && first->skip);
        }
        g_h.line = line, g_h.hostSkip = false, ClearSkips(), g_h.dirty = true;
    }
    bool const wheel = h && h->m_bDisplayingWheel;
    if (wheel != g_h.wheel) g_h.wheel = wheel, g_h.dirty = true;
    while (!g_inbox.empty()) {
        ConvMessage const m = std::move(g_inbox.front());
        g_inbox.pop_front();
        HostPartnerMessage(c, h, m);
    }
    for (Other& o : g_h.others) {
        if (!o.in) continue;
        bool const held = net::PlayerResyncHeld(o.slot);
        if (!o.out && held) {
            o.out = true, o.outByHeld = true, o.outWhy = "its resync is held here", o.pick = {}, o.skip = false, g_h.dirty = true;
            Log("agree: %s game is out of step in this conversation (its resync is held here): %s until it ends", Whose(o.slot),
                StepSlots().empty() ? "we choose alone" : "the others choose by the majority");
        } else if (o.out && o.outByHeld && !held) {
            o.out = false, o.outByHeld = false, o.outWhy.clear(), g_h.dirty = true;
            Log("agree: %s resync ended without a reload: in step in this conversation again", Whose(o.slot));
        }
    }
    std::vector<Press> caught;
    caught.swap(g_caught);
    for (Press const& p : caught) HostOwnPress(c, h, p);
    HostCommit(c, h);
    Other const* first = FindOther(static_cast<uint8_t>(net::kFirstPlayer));
    g_h.partnerArrow = partnerIn && first && first->in && !first->out && pointing::PartnerWheel(net::kFirstPlayer, &g_h.partnerArrowFrames);
}

BoxSource const* FindHostBox(AgreeBox* key, UBioSFPanel** panel, proto::AgreeBoxRule* rule) {
    for (BoxSource const& b : kBoxSources)
        if (b.host(key, panel, rule)) return &b;
    return nullptr;
}

BoxSource const* FindClientBox(AgreeBox* key, UBioSFPanel** panel, proto::AgreeBoxRule* rule) {
    for (BoxSource const& b : kBoxSources)
        if (b.client(key, panel, rule)) return &b;
    return nullptr;
}

bool PressBox(UBioSFPanel* panel, uint8_t button) {
    bool const a = button == msgbox::kA;
    flash::Movie const movie = flash::Movie::Of(panel);
    if (!movie || !movie.Bool(a ? "_root.bAIsValidInput" : "_root.bBIsValidInput")) return false;
    flash::Value result;
    return movie.Invoke(a ? "aOnPress" : "bOnPress", &result);
}

bool CommitBox(UBioSFPanel* panel, uint8_t button, proto::AgreeEvent event, uint8_t by) {
    g_hb.committing = true, g_hb.commitButton = button, g_hb.event = event, g_hb.by = by, g_h.dirty = true;
    bool pressed = false;
    {
        menusound::RunScope run(PressSound(g_hb.source, button));
        pressed = g_hb.source && g_hb.source->commit ? g_hb.source->commit(panel, button) : PressBox(panel, button);
    }
    if (pressed) return true;
    g_hb.committing = false, g_hb.commitButton = 0, g_hb.event = proto::AgreeEvent::None, g_hb.by = 0;
    if (!std::exchange(g_hb.waitLogged, true)) Log("agree: WARNING our box %s takes no %s now: its %s waits", g_hb.name, button == msgbox::kA ? "A" : "B",
                                                   IsPick(g_hb.rule) ? "commit" : button == msgbox::kA ? "confirm" : "cancel");
    return false;
}

void HostBoxFrame() {
    for (auto it = g_boxInbox.begin(); it != g_boxInbox.end();) {
        if (it->kind != proto::AgreeKind::BoxOutOfStep) {
            ++it;
            continue;
        }
        Other& o = OtherOf(it->slot);
        o.acked = std::max(o.acked, it->sequence), g_h.dirty = true;
        if (!o.boxOut) {
            o.boxOut = true, o.boxOutWhy = it->why;
            Log("agree: %s game is out of step at the box %s (%s): %s until its reload", Whose(it->slot), BoxText(it->box).c_str(), it->why.c_str(),
                InSlots().size() > 1 ? "it leaves every ready check" : "we answer every ready check alone");
        }
        it = g_boxInbox.erase(it);
    }
    auto const sessionOut = [](uint8_t slot) {
        Other const* o = FindOther(slot);
        return (o && o->boxOut) || net::PlayerResyncHeld(slot);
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
                g_h.dirty = true;
        else if (g_hb.up)
            Log("agree: our ready check of %s (%s) ends: its box gone (our Yes %d, player 2's %d%s)", g_hb.name, BoxText(g_hb.key).c_str(),
                g_hb.hostPick == msgbox::kA, PartnerBoxPick() == msgbox::kA, g_hb.committing ? ", our commit's" : ""),
                g_h.dirty = true;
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
        g_hb.up = true, g_hb.key = key, g_hb.opened = OpenedAt(key, true), g_hb.panel = panel, g_hb.name = source->name, g_hb.rule = rule, g_h.dirty = true;
        g_hb.source = source;
        g_hb.since = GetTickCount64();
        SeenFromLast();
        if (IsPick(rule))
            Log("agree: both players' pick begins: %s (%s, rule %s), %s", source->name, BoxText(key).c_str(), proto::AgreeBoxRuleName(rule),
                !g_h.partnerIn  ? "with no partner our pick alone answers it (the game alone)"
                : anySessionOut ? (InSlots().size() > 1 ? "a player out of step until its reload: the others' picks answer it"
                                                        : "player 2 out of step until its reload: our pick alone answers it")
                : InSlots().size() > 1 ? "the button every player picks answers it"
                                       : "the button both players pick answers it");
        else
            Log("agree: a ready check begins: %s (%s, rule %s), %s", source->name, BoxText(key).c_str(), proto::AgreeBoxRuleName(rule),
                !g_h.partnerIn                            ? "with no partner our press alone answers it (the game alone)"
                : anySessionOut ? (InSlots().size() > 1 ? "a player out of step until its reload: the others confirm"
                                                        : "player 2 out of step until its reload: our press alone answers it")
                : InSlots().size() > 1 ? (rule == proto::AgreeBoxRule::ReadyCancel ? "every player confirms, anyone cancels" : "every player confirms (its one button)")
                : rule == proto::AgreeBoxRule::ReadyCancel ? "both players confirm, either cancels"
                                                           : "both players confirm (its one button)");
    }
    for (uint8_t const slot : InSlots()) {
        BoxOther& b = BoxOtherOf(slot);
        if (b.out || !sessionOut(slot)) continue;
        Other const* o = FindOther(slot);
        b.out = true, b.pick = 0, g_h.dirty = true;
        Log("agree: %s game is out of step at %s (%s): %s until the reload", Whose(slot), g_hb.name,
            o && o->boxOut ? o->boxOutWhy.c_str() : "its resync held here", BoxStepSlots().empty() ? "we answer it alone" : "the others answer it");
    }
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
            if (m.press.command != msgbox::kA && m.press.command != msgbox::kB) {
                if (g_lines++ < 300) Log("agree: %s press %u on %s (%s) dropped: not a box's A or B", Whose(m.slot), m.press.command, g_hb.name, BoxText(g_hb.key).c_str());
                continue;
            }
            bool const again = other.pick == m.press.command, clear = again && !source->keepsPick;
            other.pick = clear ? 0 : m.press.command;
            Log("agree: %s pick %s on %s (%s): %s", Whose(m.slot), ButtonText(m.press.command), g_hb.name, BoxText(g_hb.key).c_str(),
                clear ? "cleared (picked again)" : again ? "kept (picked again)" : "marked");
            continue;
        }
        if (m.press.command == msgbox::kA) {
            if (other.pick != msgbox::kA) Log("agree: %s Yes on %s (%s)", Whose(m.slot), g_hb.name, BoxText(g_hb.key).c_str());
            other.pick = msgbox::kA;
        } else if (m.press.command == msgbox::kB) {
            if (g_hb.rule == proto::AgreeBoxRule::Ready) {
                if (g_lines++ < 300) Log("agree: %s No on %s (%s) dropped: the box has no B", Whose(m.slot), g_hb.name, BoxText(g_hb.key).c_str());
                continue;
            }
            g_hb.veto = true, g_hb.vetoBy = m.slot;
            Log("agree: %s No on %s (%s): cancelled at once", Whose(m.slot), g_hb.name, BoxText(g_hb.key).c_str());
        } else if (g_lines++ < 300) {
            Log("agree: %s press %u on %s (%s) dropped: not a box's A or B", Whose(m.slot), m.press.command, g_hb.name, BoxText(g_hb.key).c_str());
        }
    }
    std::vector<uint8_t> presses;
    BoxPresses(source, panel, g_hb.name, &presses);
    for (uint8_t const pick : presses) {
        if (g_hb.committing || (pick == msgbox::kB && g_hb.rule == proto::AgreeBoxRule::Ready)) continue;
        menusound::PlayPress(PressSound(source, pick));
        if (IsPick(g_hb.rule)) {
            bool const again = g_hb.hostPick == pick, clear = again && !source->keepsPick;
            g_hb.hostPick = clear ? 0 : pick, g_h.dirty = true;
            Log("agree: our pick %s on %s (%s): %s", ButtonText(pick), g_hb.name, BoxText(g_hb.key).c_str(),
                clear ? "cleared (picked again)" : again ? "kept (picked again)" : "marked");
            continue;
        }
        if (pick == msgbox::kA) {
            Log("agree: our Yes on %s (%s)%s", g_hb.name, BoxText(g_hb.key).c_str(), g_hb.hostPick == msgbox::kA ? ": marked already (a second Yes keeps it)" : "");
            g_hb.hostPick = msgbox::kA, g_h.dirty = true;
        } else if (!g_hb.veto) {
            g_hb.veto = true, g_hb.vetoBy = 0;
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
            g_hb.source && g_hb.source->commit ? "own commit" : button == msgbox::kA ? "aOnPress" : "bOnPress");
        return;
    }
    if (g_hb.veto) {
        uint8_t const by = g_hb.vetoBy;
        if (!CommitBox(panel, msgbox::kB, proto::AgreeEvent::Cancelled, by)) return;
        Log("agree: %s cancelled by %s No: our box's bOnPress at our frame start", name, by ? Whose(by) : "our");
        return;
    }
    if (g_hb.hostPick == msgbox::kA && (!partner || EveryBoxPick(msgbox::kA))) {
        if (CommitHeld(partner) || !CommitBox(panel, msgbox::kA, proto::AgreeEvent::Committed, 0)) return;
        Log("agree: %s confirmed by %s: our box's aOnPress at our frame start", name, VotersText(voters, "our Yes alone", "both players' Yes", "every player's Yes"));
    }
}

proto::AgreeMarks const* OwnMarks() {
    int const slot = net::OwnSlot();
    for (proto::AgreeMarks const& o : g_c.host.others)
        if (slot > 0 && o.slot == slot) return &o;
    return nullptr;
}
uint32_t OwnAcked() {
    proto::AgreeMarks const* o = OwnMarks();
    return o ? o->acked : 0;
}
bool ClientOut();

void ClientSend(proto::Agree& m) {
    m.sequence = ++g_c.sequence;
    if (!net::SendAgree(m)) Log("agree: our message %u not sent: no session", m.sequence);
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
            menusound::PlayPress("ConvError");
            if (g_lines++ < 300) Log("agree: our pick at location %u makes no mark: %s (the game's ConvError)", p.location, refused);
            return;
        }
        menusound::PlayPress("ConvSelect");
    } else {
        if (p.command == 1 && !SkipTaken(c)) return;
        m.press.command = p.command;
    }
    ClientSend(m);
    g_c.pending.push_back({m.sequence, pick, pick ? m.round : m.line, m.page, m.pageCount, m.press});
    g_c.viewSent = true, g_c.sentRound = m.round, g_c.sentWheel = m.wheel;
    if (g_lines++ < 300)
        Log("agree: our %s (location %u, reply %d, command %u) to the host: message %u, round %s page %u/%u, line %s", pick ? "pick" : "skip", m.press.location,
            m.press.reply, m.press.command, m.sequence, PlaceText(m.round).c_str(), m.page, m.pageCount, PlaceText(m.line).c_str());
}

void ClientMarks(Pick* own, Pick* host, bool* ownSkip, bool* hostSkip) {
    *own = {}, *host = {}, *ownSkip = *hostSkip = false;
    proto::AgreeState const& s = g_c.host;
    bool const sameRound = g_c.have && s.conversation && s.round == g_c.round;
    proto::AgreeMarks const* mine = OwnMarks();
    if (sameRound && !s.closed) {
        if (mine && mine->pick) *own = {true, mine->press};
        if (s.hostPick) *host = {true, s.host};
    }
    if (g_c.have && s.conversation && s.line == g_c.line) *ownSkip = mine && mine->skip, *hostSkip = s.hostSkip;
    for (Client::Pending const& p : g_c.pending) {
        if (p.pick && p.key == g_c.round && (!sameRound || (p.page == s.page && p.pageCount == s.pageCount))) {
            if (own->set && own->press.location == p.press.location) *own = {};
            else *own = {true, p.press};
        } else if (!p.pick && p.key == g_c.line) {
            *ownSkip = !*ownSkip;
        }
    }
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

void ClientFrame() {
    UBioConversation* c = conversation::Running();
    ConvPlace round, line;
    bool const keyed = c && conversation::Places(&round, &line);
    if (char const* why = conversation::TakeMissing()) {
        if (g_c.have && g_c.host.conversation) OutOfStepFor(g_c.host.round.run, why);
        else if (g_lines++ < 300) Log("agree: a host's transition found no conversation here or another (%s), and the host's state has none: dropped", why);
    }
    uint32_t lostRun = 0;
    if (char const* why = conversation::Lost(&lostRun)) {
        net::Diverged(why);
        OutOfStepFor(lostRun, why);
    }
    UBioSFHandler_Conversation* h = keyed ? conversation::WheelHandler() : nullptr;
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
    g_c.round = round, g_c.line = line;
    g_c.wheel = h && h->m_bDisplayingWheel && !g_testHideWheel;
    proto::AgreeState const& s = g_c.host;
    std::vector<Press> caught;
    caught.swap(g_caught);
    for (Press const& p : caught) ClientOwnPress(c, h, p);
    if (h && g_c.have && s.conversation && s.round == round && (s.page != g_c.shownPage || s.pageCount != g_c.shownPageCount)) {
        if ((h->m_bDisplayInvestigateSubMenu != 0) != (s.page == 1)) conversation::HostMenu(s.page == 1, !s.closed);
        g_c.shownPage = s.page, g_c.shownPageCount = s.pageCount;
    }
    if (char const* why = conversation::Differed()) ClientOutOfStep(why);
    if (round.run == 0) ClientOutOfStep("its conversation's start had no host's start paired here");
    if (conversation::TakeRepliesDue()) g_c.dueAt = g_frame;
    if (g_c.dueAt && g_c.wheel) {
        if (g_lines++ < 300) Log("agree: our wheel came %u frame starts after the host's finish into its replies was performed here", g_frame - g_c.dueAt);
        g_c.dueAt = 0;
    } else if (g_c.dueAt && g_frame >= g_c.dueAt + 2) {
        g_c.dueAt = 0;
        Log("agree: WARNING our wheel isn't up two frame starts after the host's finish into its replies was performed here: out of step");
        net::Diverged("player 2's reply wheel didn't show after the host's finish into its replies");
        ClientOutOfStep("its wheel didn't show after the host's finish into its replies");
    }
    if (!g_c.viewSent || g_c.sentRound != round || g_c.sentWheel != g_c.wheel) {
        proto::Agree view = ClientMessage(proto::AgreeKind::View);
        ClientSend(view);
        g_c.viewSent = true, g_c.sentRound = round, g_c.sentWheel = g_c.wheel;
    }
}

void ClientBoxFrame() {
    AgreeBox key;
    UBioSFPanel* panel = nullptr;
    proto::AgreeBoxRule rule{};
    BoxSource const* source = FindClientBox(&key, &panel, &rule);
    proto::AgreeState const& s = g_c.host;
    char const* ours = nullptr;
    if (g_c.have && s.box && s.boxKey.kind == proto::AgreeBoxKind::StoryBox && !(g_ruleNotedValid && g_ruleNoted == s.boxKey) &&
        !(g_missingSent && g_missing == s.boxKey) && kismetbox::ClientCopyOtherRule(s.boxKey, s.boxRule, &ours)) {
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
        g_cb.up = true, g_cb.key = key, g_cb.opened = OpenedAt(key, false), g_cb.panel = panel, g_cb.name = name, g_cb.rule = rule;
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
    if (g_c.have && s.box && !(s.boxKey == key) && !g_cb.keyNoted) {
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
    bool const out = (g_missingSent && g_missing == key) || (g_c.have && s.box && s.boxKey == key && s.boxPlayers == proto::AgreePlayers::OutOfStep);
    std::vector<uint8_t> presses;
    BoxPresses(source, panel, name, &presses);
    for (uint8_t const press : presses) {
        bool const yes = press == msgbox::kA, no = press == msgbox::kB;
        if (out) {
            if (g_lines++ < 300)
                Log("agree: our %s on %s (%s) not sent: we're out of step there, Shepard's player answers it alone", yes ? "A" : "B", name, BoxText(key).c_str());
            continue;
        }
        menusound::PlayPress(PressSound(source, press));
        if (IsPick(g_cb.rule)) {
            proto::Agree m;
            m.kind = proto::AgreeKind::Box, m.box = key, m.press.command = yes ? msgbox::kA : msgbox::kB;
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
        m.kind = proto::AgreeKind::Box, m.box = key, m.press.command = yes ? msgbox::kA : msgbox::kB;
        ClientSend(m);
        if (yes) g_cb.yesSent = true, g_cb.yesSequence = m.sequence;
        else g_cb.noSent = true;
        Log("agree: our %s on %s (%s) to the host: message %u", yes ? "Yes" : "No", name, BoxText(key).c_str(), m.sequence);
    }
}

uint8_t ClientOwnPick() {
    proto::AgreeState const& s = g_c.host;
    bool const known = g_c.have && s.box && g_cb.up && s.boxKey == g_cb.key;
    proto::AgreeMarks const* mine = OwnMarks();
    uint8_t own = known && mine ? static_cast<uint8_t>(mine->boxPick) : 0;
    bool const keeps = g_cb.source && g_cb.source->keepsPick;
    for (ClientBox::Pending const& p : g_cb.pending) own = own == p.pick && !keeps ? 0 : p.pick;
    return own;
}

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
std::vector<Seat const*> InStep(std::vector<Seat> const& seats, bool others) {
    std::vector<Seat const*> in;
    for (Seat const& t : seats)
        if (!t.out && !(others && t.self)) in.push_back(&t);
    return in;
}
std::wstring JoinNames(std::vector<Seat const*> const& seats, text::Id last) {
    std::wstring s;
    for (size_t i = 0; i < seats.size(); ++i)
        s = !i ? seats[i]->name : text::W(i + 1 == seats.size() ? last : text::Id::NamesComma, {s, seats[i]->name});
    return s;
}
Seat const& Self(std::vector<Seat> const& seats) {
    for (Seat const& t : seats)
        if (t.self) return t;
    return seats.front();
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
        if (most >= Majority(voters.size()) || picks < 2) return {};
        if (picks == voters.size()) return text::W(text::Id::PickSameReply);
        std::vector<Seat const*> missing;
        for (Seat const* t : voters)
            if (!t->pick.set) missing.push_back(t);
        return text::W(missing.size() == 1 ? text::Id::WaitingForPlayerToPick : text::Id::WaitingForPlayersToPick, {JoinNames(missing, text::Id::NamesAnd)});
    }
    std::vector<Seat const*> skippers, rest;
    for (Seat const* t : voters) (t->skip ? skippers : rest).push_back(t);
    if (skippers.size() >= Majority(voters.size()) || skippers.empty()) return {};
    if (me.skip) return text::W(text::Id::WaitingForPlayerToSkip, {JoinNames(rest, text::Id::NamesOr)});
    std::wstring const key = padicon::Pad(flash::FindPanel("Conversation")) ? padicon::Marker(padicon::Button::X) : text::W(text::Id::KeySkipLine);
    return names::Dot(skippers.front()->slot) +
           text::W(skippers.size() == 1 ? text::Id::PlayerWantsToSkip : text::Id::PlayersWantToSkip, {JoinNames(skippers, text::Id::NamesAnd), key});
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
    for (Seat const* t : InStep(seats, false)) a = a || t->boxPick == msgbox::kA, b = b || t->boxPick == msgbox::kB;
    if (a && b) return g_boxIcon = "info", *heading = text::W(text::Id::PickSameAnswer), text::W(text::Id::AgreeOnAnswer);
    return {};
}

constexpr ULONGLONG kWaitingLineMs = 1000;

bool ClientOut() {
    proto::AgreeMarks const* mine = OwnMarks();
    return g_c.outSent || (g_c.have && g_c.host.conversation && g_c.host.round.run == g_c.round.run &&
                           (g_c.host.players == proto::AgreePlayers::OutOfStep || (mine && mine->out)));
}
void ClientOtherSeats(std::vector<Seat>* seats, bool box) {
    int const own = net::OwnSlot();
    bool const creating = mirror::Following() && !mirror::GaveUp();
    for (proto::AgreeMarks const& e : g_c.host.others) {
        if (e.slot == own || !(creating || net::SlotInHostWorld(e.slot))) continue;
        Seat t;
        t.name = net::SlotName(e.slot), t.slot = e.slot;
        t.out = box ? e.boxOut : e.out;
        if (e.pick) t.pick = {true, e.press};
        t.skip = e.skip, t.boxPick = static_cast<uint8_t>(e.boxPick);
        auto self = std::find_if(seats->begin(), seats->end(), [](Seat const& s) { return s.self; });
        if (e.slot < own && self != seats->end()) seats->insert(self, t);
        else seats->push_back(t);
    }
}

void ShowBox(Role side) {
    using boxlook::TabState;
    if (side == Role::Host && g_hb.up && g_h.partnerIn) {
        bool const late = GetTickCount64() - g_hb.since >= kWaitingLineMs;
        std::vector<Seat> seats(1);
        seats[0].name = names::Host(), seats[0].host = seats[0].self = true, seats[0].boxPick = g_hb.hostPick;
        for (uint8_t const slot : InSlots()) {
            Seat t;
            t.name = net::SlotName(slot), t.slot = slot, t.out = BoxOutOf(slot), t.boxPick = t.out ? 0 : BoxPickOf(slot), t.seen = SeenOf(slot);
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
                                                       : t.boxPick == msgbox::kA ? TabState::Ready : TabState::NotYet});
        return;
    }
    if (side == Role::Client && g_cb.up) {
        proto::AgreeState const& s = g_c.host;
        bool const known = g_c.have && s.box && s.boxKey == g_cb.key;
        proto::AgreeMarks const* own = OwnMarks();
        bool const out = (g_missingSent && g_missing == g_cb.key) || (known && (s.boxPlayers == proto::AgreePlayers::OutOfStep || (own && own->boxOut)));
        std::vector<Seat> seats(2);
        seats[0].name = names::Host(), seats[0].host = true, seats[0].boxPick = known ? static_cast<uint8_t>(s.boxHostPick) : 0;
        seats[1].name = net::SlotName(net::OwnSlot()), seats[1].slot = static_cast<uint8_t>(net::OwnSlot()), seats[1].self = true, seats[1].out = out;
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
            bool const yes = t.self ? mine : t.boxPick == msgbox::kA;
            g_boxLook.slots.push_back({t.name, t.slot, t.out ? TabState::OutOfSync : yes ? TabState::Ready : TabState::NotYet});
        }
    }
}

void Show() {
    Role const side = Side();
    g_boxLook = {}, g_line.clear(), g_boxLine.clear(), g_boxHeading.clear();
    ShowBox(side);
    BoxSource const* const shown = side == Role::Host && g_hb.up ? g_hb.source : side == Role::Client && g_cb.up ? g_cb.source : nullptr;
    for (BoxSource const& b : kBoxSources)
        if (b.look) b.look(&b == shown ? g_boxLook : boxlook::Look{});
    boxlook::Apply(shown && shown->look ? boxlook::Look{} : g_boxLook);
    wheellook::Look look;
    if (side == Role::Host && g_h.keyed && g_h.partnerIn) {
        Other const* first = PartnerOther();
        bool const wheel = g_h.wheel && !(first && first->out && StepSlots().empty());
        look.wheel = wheel, look.arrow = g_h.partnerArrow, look.partner = g_h.partnerArrowFrames, look.arrowRgb = wheellook::kPlayer2Rgb;
        Other const* second = FindOther(2);
        look.arrow2 = wheel && second && second->in && !second->out && pointing::PartnerWheel(2, &look.partner2);
        look.arrow2Rgb = wheellook::PlayerRgb(2);
        if (wheel && g_h.host.set) look.shepardPick = g_h.host.press.location;
        for (Other const& o : g_h.others)
            if (wheel && o.in && !o.out && o.pick.set && o.slot >= 1 && o.slot <= 2) look.playerPick[o.slot - 1] = o.pick.press.location;
        std::vector<uint8_t> const behindSlots = BehindSlots();
        ULONGLONG const now = GetTickCount64();
        if (behindSlots.empty()) g_h.waitingSince = 0;
        else if (!g_h.waitingSince) g_h.waitingSince = now;
        bool const waited = !behindSlots.empty() && now - g_h.waitingSince >= kWaitingLineMs;
        std::vector<Seat> seats(1);
        seats[0].name = names::Host(), seats[0].host = seats[0].self = true, seats[0].pick = g_h.host, seats[0].skip = g_h.hostSkip;
        for (Other const& o : g_h.others) {
            if (!o.in) continue;
            Seat t;
            t.name = net::SlotName(o.slot), t.slot = o.slot, t.out = o.out, t.pick = o.pick, t.skip = o.skip;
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
        look.arrow = g_c.have && g_c.host.wheel && conversation::HostArrowNow(&look.partner);
        look.arrow2 = wheel && pointing::OtherPlayerWheel(&look.partner2, &look.arrow2Rgb);
        if (wheel && host.set) look.shepardPick = host.press.location;
        std::vector<Seat> seats(2);
        seats[0].name = names::Host(), seats[0].host = true, seats[0].pick = host, seats[0].skip = hostSkip;
        seats[1].name = net::SlotName(net::OwnSlot()), seats[1].slot = static_cast<uint8_t>(net::OwnSlot()), seats[1].self = true, seats[1].out = out;
        seats[1].pick = own, seats[1].skip = ownSkip;
        if (g_c.have && g_c.host.conversation && g_c.host.round == g_c.round) {
            ClientOtherSeats(&seats, false);
            for (Seat& t : seats) {
                if (t.self || t.host) continue;
                if (g_c.host.closed) t.pick = {};
                if (g_c.host.line != g_c.line) t.skip = false;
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

void Capture(Press* p) {
    p->keyed = conversation::Places(&p->round, &p->line);
    if (Side() == Role::Host) p->page = g_h.page, p->pageCount = g_h.pageCount;
    else p->page = g_c.shownPage, p->pageCount = g_c.shownPageCount;
}

}

bool Install() {
    UObject* exec = EngineFindObject("SFXGame.BioSFHandler_Conversation.SkipConversation");
    if (!exec || !exec->IsA(UFunction::StaticClass())) return Log("agree: WARNING BioSFHandler_Conversation.SkipConversation not found"), false;
    g_skipExec = static_cast<UFunction*>(exec);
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

bool ScriptOverride(UObject*, FFrame* stack, void*) {
    if (!stack || stack->Node != g_skipExec || !g_skipExec) return false;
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

void FrameStart() {
    ++g_frame;
    Role const side = Side();
    if (side == Role::Host) HostFrame();
    else if (side == Role::Client) ClientFrame(), ClientBoxFrame();
    else {
        if (g_h.keyed || g_h.conversation) ResetHost(nullptr), g_h.dirty = false;
        for (ObjRef<UBioSFPanel> const& c : g_caughtPanels)
            if (UBioSFPanel* p = c.Held()) uilock::EndCatch(p, "no session: the game alone");
        g_caughtPanels.clear();
        g_hb = {}, g_cb = {}, g_boxInbox.clear();
        g_c.conversation = nullptr, g_c.pending.clear(), g_c.have = false;
        g_inbox.clear(), g_caught.clear();
        if (char const* why = conversation::TakeMissing(); why && g_lines++ < 300)
            Log("agree: a host's transition found no conversation here or another (%s) with no agreement here: dropped", why);
    }
    Show();
}

void OnPartner(proto::Agree const& m, uint32_t tag, uint8_t slot) {
    if (Side() != Role::Host) return;
    if (m.kind == proto::AgreeKind::Box || m.kind == proto::AgreeKind::BoxOutOfStep) {
        if (g_boxInbox.size() < 64) g_boxInbox.push_back({m, tag, slot});
        else if (g_lines++ < 300) Log("agree: WARNING player 2's box message %u dropped: 64 waiting for our frame start", m.sequence);
        return;
    }
    if (g_inbox.size() < 64) g_inbox.push_back({m, tag, slot});
    else if (g_lines++ < 300) Log("agree: WARNING player 2's message %u dropped: 64 waiting for our frame start", m.sequence);
}

void OnHost(proto::AgreeState const& m) {
    if (conversation::GetRole() != conversation::Role::Client) return;
    bool seen[proto::kMaxRosterPlayers + 1] = {};
    for (proto::AgreeMarks const& o : m.others) {
        if (o.slot < 1 || o.slot > proto::kMaxRosterPlayers || seen[o.slot]) {
            if (g_lines++ < 300) Log("agree: WARNING the host's state %u names slot %u, out of range or twice: not taken", m.sequence, static_cast<unsigned>(o.slot));
            return;
        }
        seen[o.slot] = true;
    }
    proto::AgreeState const before = g_c.host;
    bool const hadBefore = g_c.have;
    g_c.have = true, g_c.host = m;
    for (BoxSource const& b : kBoxSources) {
        if (!b.follow) continue;
        if (hadBefore && before.box && before.boxKey.kind == b.kind && !(m.box && m.boxKey == before.boxKey)) b.follow(before.boxKey, proto::AgreeEvent::Cancelled);
        if (m.box && m.boxKey.kind == b.kind) b.follow(m.boxKey, m.boxEvent);
    }
    uint32_t const acked = OwnAcked();
    g_c.pending.erase(std::remove_if(g_c.pending.begin(), g_c.pending.end(), [&](Client::Pending const& p) { return p.sequence <= acked; }), g_c.pending.end());
    g_cb.pending.erase(std::remove_if(g_cb.pending.begin(), g_cb.pending.end(), [&](ClientBox::Pending const& p) { return p.sequence <= acked; }),
                       g_cb.pending.end());
    if (m.event == proto::AgreeEvent::Committed && g_lines++ < 300) Log("agree: the host's state %u: committed (round %s)", m.sequence, PlaceText(m.round).c_str());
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

uilock::Catch const& BoxCatch() {
    return kBoxCatch;
}

void OnHostBoxAnswer(proto::AgreeBox const& key, bool a) {
    if (Side() != Role::Host) return;
    if (g_hb.up && g_hb.key == key && g_hb.committing && g_hb.commitButton == (a ? msgbox::kA : msgbox::kB)) {
        if (g_lines++ < 300) Log("agree: our box %s answered with %s: our commit's", g_hb.name, a ? "A" : "B");
    } else if (g_hb.up && g_hb.key == key && g_hb.committing && g_hb.source && g_hb.source->commit) {
        Log("agree: WARNING our %s answered with %s, not the agreed %s our commit held: the agreed choice overridden", g_hb.name, a ? "A" : "B",
            g_hb.commitButton == msgbox::kA ? "A" : "B");
    } else {
        Log("agree: our box (%s) answered with %s outside the ready check (%s): a module's call of its press, past its input catch", BoxText(key).c_str(),
            a ? "A" : "B", !g_hb.up ? "none up" : !(g_hb.key == key) ? "another box's" : g_hb.committing ? "our commit was the other button" : "waiting for both players");
    }
    g_answeredValid = true, g_answered = key;
    if (g_hb.up && g_hb.key == key) {
        if (g_hb.event != proto::AgreeEvent::None) g_h.dirty = true, HostSend(true);
        if (IsPick(g_hb.rule))
            Log("agree: our pick of %s (%s) ends at its answer (our pick %s, player 2's %s)", g_hb.name, BoxText(key).c_str(), ButtonText(g_hb.hostPick),
                ButtonText(PartnerBoxPick()));
        else
            Log("agree: our ready check of %s (%s) ends at its answer (our Yes %d, player 2's %d)", g_hb.name, BoxText(key).c_str(), g_hb.hostPick == msgbox::kA,
                PartnerBoxPick() == msgbox::kA);
        g_hb = {};
        g_h.dirty = true;
    }
}

void BoxMissing(proto::AgreeBox const& key, char const* why) {
    if (conversation::GetRole() != conversation::Role::Client || (g_missingSent && g_missing == key)) return;
    g_missing = key, g_missingSent = true;
    proto::Agree m;
    m.kind = proto::AgreeKind::BoxOutOfStep, m.box = key, m.why = why;
    if (m.why.size() > proto::kMaxAgreeWhy) m.why.resize(proto::kMaxAgreeWhy);
    proto::AgreeState const& s = g_c.host;
    bool const pick = key.kind == proto::AgreeBoxKind::Specialization ||
                      (g_c.have && s.box && s.boxKey == key ? IsPick(s.boxRule) : g_cb.up && g_cb.key == key && IsPick(g_cb.rule));
    if (pick) Log("agree: our box %s didn't come (%s): out of step there, Shepard's player chooses alone until the reload", BoxText(key).c_str(), why);
    else Log("agree: our box %s didn't come (%s): out of step there, Shepard's player confirms alone until the reload", BoxText(key).c_str(), why);
    ClientSend(m);
}

void StoryBoxMissing(uint8_t world, uint32_t pass, char const* why) {
    proto::AgreeState const& s = g_c.host;
    AgreeBox key{proto::AgreeBoxKind::StoryBox, world, pass, 0};
    if (g_c.have && s.box && s.boxKey.kind == proto::AgreeBoxKind::StoryBox && s.boxKey.kismetWorld == world && s.boxKey.gap == pass) key = s.boxKey;
    BoxMissing(key, why);
}

bool BoxNotice(std::wstring* heading, std::wstring* line, char const** icon) {
    if (g_boxLine.empty()) return false;
    *heading = g_boxHeading, *line = g_boxLine, *icon = g_boxIcon;
    return true;
}

void NotStartedHere(uint32_t run) {
    if (conversation::GetRole() != conversation::Role::Client) return;
    OutOfStepFor(run, "the host's conversation didn't start here");
}

void NewSession() {
    g_h = {}, g_c = {}, g_inbox.clear(), g_caught.clear(), g_lines = 0, g_held.clear(), g_answeredValid = false;
    g_boxLook = {}, g_line.clear();
    g_hb = {}, g_cb = {}, g_boxInbox.clear(), g_missingSent = false, g_ruleNotedValid = false, g_boxLine.clear(), g_boxHeading.clear();
    g_partnerBoxes.clear(), g_madeAt = {};
}

UBioSFPanel* HostBoxPanel() {
    return Side() == Role::Host && g_hb.up && (!g_hb.source || g_hb.source->pointer) ? g_hb.panel.Held() : nullptr;
}

bool HostChecks() {
    return Side() == Role::Host;
}

bool PlayerOutOfStep(uint8_t slot) {
    if (Side() != Role::Host || !g_h.keyed) return false;
    Other const* o = FindOther(slot);
    return o && o->in && o->out;
}

std::wstring StateLine() {
    return g_line;
}

void Command(std::string const& arg) {
    if (arg == "test hidewheel on" || arg == "test hidewheel off") {
        g_testHideWheel = arg == "test hidewheel on";
        return Log("agree: test: our wheel read as %s", g_testHideWheel ? "never shown (a plant: the wheel missing)" : "it is");
    }
    unsigned ms = 0;
    if (arg == "test hold off" || sscanf(arg.c_str(), "test hold %u", &ms) == 1) {
        g_testHoldMs = arg == "test hold off" ? 0 : ms;
        if (!g_testHoldMs) {
            while (!g_held.empty()) net::SendAgreeState(g_held.front().second), g_held.pop_front();
        }
        return Log("agree: test: our frame start's states %s", g_testHoldMs ? "held before they go (a state that must go at once sends them first)" : "go at once");
    }
    if (arg == "test holdcommit off" || sscanf(arg.c_str(), "test holdcommit %u", &ms) == 1) {
        g_testHoldCommitMs = arg == "test holdcommit off" ? 0 : ms;
        return Log("agree: test: our box's commit %s", g_testHoldCommitMs ? "held after both players' marks match (a plant: both marks stand meanwhile)" : "at the frame start the marks match");
    }
    if (arg == "look") return Log("agree: %s", wheellook::Status().c_str());
    if (arg == "boxlook") return Log("agree: %s", boxlook::Status().c_str()), Log("agree: %s", boxlook::TabStatus().c_str());
    if (arg == "test tintfail on" || arg == "test tintfail off") return wheellook::TestTintFail(arg == "test tintfail on");
    if (!arg.empty() && arg != "status")
        return Log("usage: agree [status] | agree look | agree boxlook | agree test holdcommit <ms>|off | agree test hidewheel on|off | agree test tintfail on|off | agree test hold <ms>|off");
    Role const side = Side();
    std::string slots, boxSlots;
    if (side == Role::Host) {
        Other const* p2 = PartnerOther();
        Log("agree: status side=host conv=%d round=%s page=%u/%u wheel=%d closed=%d players=%s pick.host=%s pick.p2=%s skip.host=%d skip.p2=%d wheel.p2=%d round.p2=%s line=%s",
            g_h.keyed ? 1 : 0, PlaceText(g_h.round).c_str(), g_h.page, g_h.pageCount, g_h.wheel ? 1 : 0, g_h.closed ? 1 : 0,
            !g_h.partnerIn ? "alone" : StepSlots().empty() ? "out" : "both", PickText(g_h.host).c_str(),
            PickText(p2 ? p2->pick : Pick{}).c_str(), g_h.hostSkip ? 1 : 0, p2 && p2->skip ? 1 : 0, p2 && p2->viewKnown && p2->wheel ? 1 : 0,
            p2 && p2->viewKnown ? PlaceText(p2->round).c_str() : "-", PlaceText(g_h.line).c_str());
        for (Other const& o : g_h.others)
            if (o.in)
                slots += " s" + std::to_string(o.slot) + "=" + PickText(o.pick) + "/" + (o.skip ? "1" : "0") + "/" + (o.out ? "out" : "in") + "/" +
                         (o.viewKnown && o.wheel ? "1" : "0");
        for (uint8_t const slot : InSlots())
            boxSlots += " s" + std::to_string(slot) + "=" + (BoxPickOf(slot) == msgbox::kA ? "1" : "0") + "/" + ButtonText(BoxPickOf(slot)) + "/" +
                        (BoxOutOf(slot) ? "out" : "in") + "/" + (SeenOf(slot) ? "1" : "0");
    } else if (side == Role::Client) {
        Pick own, host;
        bool ownSkip = false, hostSkip = false;
        ClientMarks(&own, &host, &ownSkip, &hostSkip);
        Log("agree: status side=client conv=%d round=%s wheel=%d host.round=%s page=%u/%u closed=%d players=%s pick.host=%s pick.p2=%s skip.host=%d skip.p2=%d pending=%zu line=%s",
            g_c.conversation ? 1 : 0, PlaceText(g_c.round).c_str(), g_c.wheel ? 1 : 0, g_c.have ? PlaceText(g_c.host.round).c_str() : "-", g_c.host.page,
            g_c.host.pageCount, g_c.host.closed ? 1 : 0,
            g_c.outSent || g_c.host.players == proto::AgreePlayers::OutOfStep || (OwnMarks() && OwnMarks()->out) ? "out" : g_c.host.players == proto::AgreePlayers::Both ? "both" : "alone",
            PickText(host).c_str(), PickText(own).c_str(), hostSkip ? 1 : 0, ownSkip ? 1 : 0, g_c.pending.size(), PlaceText(g_c.line).c_str());
        for (proto::AgreeMarks const& e : g_c.host.others)
            slots += " s" + std::to_string(e.slot) + "=" + (e.pick ? std::to_string(e.press.location) + ":" + std::to_string(e.press.command) : "-") + "/" +
                     (e.skip ? "1" : "0") + "/" + (e.out ? "out" : "in") + "/-";
        for (proto::AgreeMarks const& e : g_c.host.others)
            boxSlots += " s" + std::to_string(e.slot) + "=" + (e.boxPick == proto::AgreeBoxPick::A ? "1" : "0") + "/" +
                        ButtonText(static_cast<uint8_t>(e.boxPick)) + "/" + (e.boxOut ? "out" : "in") + "/-";
    } else {
        Log("agree: status side=none");
    }
    if (side != Role::None) Log("agree: slots own=%d%s", net::OwnSlot(), slots.c_str());
    if (side == Role::Host) {
        Other const* p2 = PartnerOther();
        uint8_t const p2Pick = PartnerBoxPick();
        Log("agree: box status box=%d key=%s rule=%s yes.host=%d yes.p2=%d pick.host=%s pick.p2=%s players=%s committing=%d seen.p2=%d", g_hb.up ? 1 : 0,
            g_hb.up ? BoxText(g_hb.key).c_str() : "-", g_hb.up ? proto::AgreeBoxRuleName(g_hb.rule) : "-", g_hb.hostPick == msgbox::kA ? 1 : 0,
            p2Pick == msgbox::kA ? 1 : 0, ButtonText(g_hb.hostPick), ButtonText(p2Pick), !g_h.partnerIn ? "alone" : BoxStepSlots().empty() ? "out" : "both",
            g_hb.committing ? 1 : 0, p2 && SeenOf(p2->slot) ? 1 : 0);
    } else if (side == Role::Client) {
        proto::AgreeState const& s = g_c.host;
        bool const known = g_c.have && s.box && g_cb.up && s.boxKey == g_cb.key;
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
    std::wstring const line = StateLine();
    if (!line.empty()) Log("agree: line: %s", names::Plain(line).c_str());
    if (!g_boxLine.empty()) Log("agree: box line: %s (its heading %s)", names::Plain(g_boxLine).c_str(), names::Plain(g_boxHeading).c_str());
    if (g_boxLook.tab) Log("agree: box tab: %s", boxlook::TabWords(g_boxLook, " · ").c_str());
}

}
