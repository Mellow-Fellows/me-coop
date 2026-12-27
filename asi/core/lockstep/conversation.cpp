// Copyright © 2026 Konstantin Köppe and Dominik König (Mellow Fellows) and contributors (see CONTRIBUTORS)
// SPDX-License-Identifier: LicenseRef-MellowFellows-Noncommercial-1.0
// See LICENSE.md.
#include "core/lockstep/conversation.hpp"

#include <windows.h>

#include <algorithm>
#include <cmath>
#include <deque>
#include <utility>
#include <vector>

#include "LESDK/Headers.hpp"
#include "core/base/counters.hpp"
#include "core/base/engine.hpp"
#include "core/base/loader_guard.hpp"
#include "core/base/log.hpp"
#include "core/lockstep/game.hpp"
#include "core/lockstep/lockstep.hpp"
#include "core/lockstep/recorder.hpp"
#include "core/session/game_build.hpp"
#include "game/conversation_game.hpp"

using namespace mecoop;

namespace conversation {

namespace {

using Kind = mecoop::record::TransitionKind;
using engine::kConversation;

Role g_role = Role::None;

struct Keys {
    UBioConversation* conversation = nullptr;
    proto::ConvPlace round, line;
    uint32_t world = 0;
    bool ended = false;
} g_keys;
uint32_t g_noted = 0;
bool g_repliesDue = false;
unsigned g_placeLines = 0;
uint32_t g_queueReplies = 0;
std::string g_missingWhy;
bool g_missing = false;

struct Call {
    Kind kind = Kind::SelectReply;
    UBioConversation* conversation = nullptr;
    int32_t arg = -1;
    bool outermost = false, recorded = false, began = false;
    int entry = -1, selected = -1, delayed = -1;
    uint32_t flags = 0;
    uint32_t state = 0;
};
struct Open {
    Call call;
    rec::DrawWatch watch;
};
std::deque<Open> g_open;
unsigned g_inStart = 0, g_inEnd = 0;
bool g_performing = false;
bool g_trying = false;
unsigned g_tried = 0;
unsigned g_transitionLogged = 0, g_convNodesOutside = 0;
unsigned g_watched = 0, g_drawing = 0, g_drawsLogged = 0;
struct HeldKey {
    UBioConversation* conversation = nullptr;
    Kind kind = Kind::End;
    int entry = -2;
    bool operator==(HeldKey const&) const = default;
};
HeldKey g_heldLast;
unsigned g_heldLogged = 0;

char const* Where() {
    uint32_t world = 0, pass = 0;
    bool inPass = false;
    if (lockstep::InUnit()) return "in our driven unit";
    if (rec::Position(&world, &pass, &inPass)) return inPass ? "in a pass" : "between passes";
    return "outside a recorded pass";
}

bool OwnCall() {
    return g_role == Role::Client && !g_performing && lockstep::Driven() && !lockstep::InUnit();
}

bool OwnCallHeld() {
    return OwnCall() && !rec::InMapLoad() && !lockstep::HostWorldOver();
}

void NotePlace(Kind kind, UBioConversation* c, int entryBefore, bool recorded, uint8_t world, uint32_t gap, uint32_t item) {
    if (c != g_keys.conversation) return;
    bool const round = kind == Kind::FinishSelectedReply || c->m_nCurrentEntry != entryBefore;
    bool const line = kind == Kind::SelectReply || kind == Kind::FinishSelectedReply || kind == Kind::FinishEntryNode;
    if (!round && !line) return;
    if (!recorded) {
        if (g_placeLines++ < 40)
            Log("conversation: WARNING the host's %s at entry %d has no item in its records: the agreement can't key its %s", TransitionName(kind), entryBefore,
                round ? "round" : "line");
        return;
    }
    proto::ConvPlace const place{g_keys.round.run, world, gap, item};
    if (round) g_keys.round = place;
    if (line) g_keys.line = place;
    if (g_placeLines++ < 200)
        Log("conversation: the %s%s%s at the host's %s (gap %u, item %u): entry %d -> %d", round ? "round" : "", round && line ? " and the " : "", line ? "line" : "",
            TransitionName(kind), gap, item, entryBefore, c->m_nCurrentEntry);
}

bool IsFinish(Kind kind) { return kind == Kind::FinishSelectedReply || kind == Kind::FinishEntryNode; }

uint32_t SkipBits(UBioConversation const* c) {
    return (c->m_bSkipRequested ? mecoop::record::kSkipRequested : 0u) | (c->m_bForceShowReplies ? mecoop::record::kSkipForceShowReplies : 0u) |
           (c->m_bSkipProtectionDisabled ? mecoop::record::kSkipProtectionDisabled : 0u);
}

void TakeSkipBits(UBioConversation* c, uint32_t state) {
    c->m_bSkipRequested = (state & mecoop::record::kSkipRequested) != 0;
    c->m_bForceShowReplies = (state & mecoop::record::kSkipForceShowReplies) != 0;
    c->m_bSkipProtectionDisabled = (state & mecoop::record::kSkipProtectionDisabled) != 0;
}

using UpdateFn = uint32_t (*)(UBioConversation* conversation, float deltaSeconds);
using InterruptFn = void (*)(UObject* world, UBioConversation* ignore);
UpdateFn g_updateOriginal = nullptr;
InterruptFn g_interruptOriginal = nullptr;
void** g_interruptSlot = nullptr;
unsigned g_interruptsLogged = 0, g_oversHeldLogged = 0;
UBioConversation* g_interruptLast = nullptr;
uintptr_t g_interruptCaller = 0;
UBioConversation* g_overLast = nullptr;
int g_overEntry = -1;

using NodeSkipFn = uint32_t (*)(UBioConversation* conversation, uint32_t force);
void SkipNodeOf(UBioConversation* c, bool force) {
    reinterpret_cast<NodeSkipFn>(reinterpret_cast<uintptr_t>(GetModuleHandleW(nullptr)) + kConversation.nodeSkip)(c, force ? 1 : 0);
}
constexpr uint32_t kNodeDone = 0x200;
constexpr uint32_t kNodeSkipped = 0x400;
bool Marked(UBioConversation const* c) { return (static_cast<uint32_t>(c->m_nNodeStateFlags) & kNodeSkipped) != 0; }

uint32_t UpdateHook(UBioConversation* c, float deltaSeconds) {
    loaderguard::Frame frame;
    bool over = c->m_bConversationOver, held = OwnCallHeld();
    int entry = c->m_nCurrentEntry;
    bool const marked = Marked(c);
    uint32_t result = g_updateOriginal(c, deltaSeconds);
    if (!marked && Marked(c)) {
        if (held) {
            c->m_nNodeStateFlags = static_cast<int>(static_cast<uint32_t>(c->m_nNodeStateFlags) & ~kNodeSkipped);
        } else if (g_role == Role::Host && Running() == c) {
            bool const began = rec::BeginHostTransition();
            rec::ItemPlace const place = rec::OnTransition(Kind::NodeSkipped, c, -1, c->m_nCurrentEntry, 1);
            if (began) rec::EndHostTransition();
            static unsigned logged = 0;
            if (place.recorded && logged++ < 60)
                Log("conv: the skipped line of entry %d waits for its Kismet: its mark recorded (gap %u, item %u)", c->m_nCurrentEntry, place.gap, place.index);
        }
    }
    if (over || !c->m_bConversationOver) return result;
    if (held) {
        c->m_bConversationOver = 0;
        if ((c != g_overLast || entry != g_overEntry) && g_oversHeldLogged++ < 20)
            Log("conv: our own update's over of %s held at entry %d (the host's comes in its records)", FullName(c).c_str(), entry);
        g_overLast = c, g_overEntry = entry;
    } else if (g_role == Role::Host) {
        bool began = rec::BeginHostTransition();
        rec::OnTransition(Kind::Over, c, -1, entry, 1);
        if (began) rec::EndHostTransition();
    }
    return result;
}

void ByTrackStep(UObject* world, UBioConversation* c, UBioConversation* ignore) {
    static unsigned logged = 0;
    if (g_role == Role::Client && lockstep::Driven()) {
        if (logged++ < 40) Log("conv: our cutscene line's end of %s held at entry %d (the host's is an input of its pass)", FullName(c).c_str(), c->m_nCurrentEntry);
        return;
    }
    rec::OuterPlace const outer;
    bool const recording = rec::Recording();
    if (recording && !storygame::RecordTalkCut(c)) {
        Log("conv: WARNING %s ended at entry %d by a cutscene's line with no place in the pass for it", FullName(c).c_str(), c->m_nCurrentEntry);
        net::DivergedHere("an ambient talk ended by a cutscene's line, with no place for it in the pass");
    } else if (logged++ < 40) {
        Log("conv: %s ended at entry %d by a cutscene's line%s", FullName(c).c_str(), c->m_nCurrentEntry, recording ? ": an input of this pass" : "");
    }
    g_interruptOriginal(world, ignore);
}

void InterruptHook(UObject* world, UBioConversation* ignore) {
    loaderguard::Frame frame;
    UBioConversation* c = Running();
    if (c && c != ignore && c->m_bAmbient && g_role != Role::None && rec::InTrackStep()) return ByTrackStep(world, c, ignore);
    if (!OwnCallHeld()) return g_interruptOriginal(world, ignore);
    auto caller = reinterpret_cast<uintptr_t>(__builtin_return_address(0)) - reinterpret_cast<uintptr_t>(GetModuleHandleW(nullptr));
    if (!c || c == ignore || !c->m_bAmbient || (c == g_interruptLast && caller == g_interruptCaller) || g_interruptsLogged++ >= 40) return;
    g_interruptLast = c, g_interruptCaller = caller;
    float distance = -1;
    if (c->m_pConversationPlayer && c->m_pSpeaker) {
        FVector const& a = c->m_pConversationPlayer->Location;
        FVector const& b = c->m_pSpeaker->Location;
        distance = std::sqrt((a.X - b.X) * (a.X - b.X) + (a.Y - b.Y) * (a.Y - b.Y) + (a.Z - b.Z) * (a.Z - b.Z));
    }
    Log("conv: our own interrupt of %s held at entry %d (the host's comes in its records): from rva 0x%llx, its player %.0f from its speaker, its range %.0f (0 or less: the world's)",
        FullName(c).c_str(), c->m_nCurrentEntry, static_cast<unsigned long long>(caller), distance, c->m_fInterruptRange);
}

using StartFn = uint32_t (*)(UBioConversation* conversation, void* owner, void* target);
StartFn g_startOriginal = nullptr;
std::vector<UBioConversation*> g_starts;

uint32_t StartHook(UBioConversation* c, void* owner, void* target) {
    loaderguard::Frame frame;
    uint32_t const result = g_startOriginal(c, owner, target);
    if (result && !g_starts.empty()) g_starts.back() = c;
    return result;
}

bool WriteSlot(void** slot, void* fn) {
    DWORD old;
    if (!VirtualProtect(slot, sizeof(void*), PAGE_READWRITE, &old)) return false;
    *slot = fn;
    VirtualProtect(slot, sizeof(void*), old, &old);
    return true;
}

void** g_vtable = nullptr;

float CutLine(UBioConversation* c, uint32_t gap) {
    float left = c->m_fRemainingVOLength > 0 ? c->m_fRemainingVOLength * 1000 : 0;
    if (!game_build::Current().supported)
        return Log("conv: WARNING line of entry %d not cut at the host's finish (gap %u): not a supported game build", c->m_nCurrentEntry, gap), 0;
    SkipNodeOf(c, true);
    Log("conv: line of entry %d cut with %.0f ms of it left, at the host's finish (gap %u; node flags now 0x%x)", c->m_nCurrentEntry, left, gap,
        static_cast<uint32_t>(c->m_nNodeStateFlags));
    return left;
}

std::vector<float> g_lineCuts;

void LogLineCuts() {
    if (g_lineCuts.empty()) return;
    std::vector<float> v = g_lineCuts;
    g_lineCuts.clear();
    std::sort(v.begin(), v.end());
    auto at = [&](double q) { return v[std::min(v.size() - 1, static_cast<size_t>(std::ceil(q * static_cast<double>(v.size()))) - 1)]; };
    size_t cut = static_cast<size_t>(std::count_if(v.begin(), v.end(), [](float ms) { return ms > 0; }));
    Log("conv: the host's finishes of our lines in this conversation: %zu, %zu of them cut (ms left p50 %.0f, p95 %.0f, max %.0f)", v.size(), cut,
        at(0.5), at(0.95), v.back());
}

}

UBioConversation* Running() {
    APlayerController* pc = LocalPlayerController();
    auto* world = pc && pc->WorldInfo && pc->WorldInfo->IsA(ABioWorldInfo::StaticClass()) ? static_cast<ABioWorldInfo*>(pc->WorldInfo) : nullptr;
    return world ? world->m_oCurrentConversation : nullptr;
}

bool Begins(Kind kind, UBioConversation* c, int32_t arg, uint32_t* result) {
    if (g_trying) return ++g_tried, true;
    if (kind == Kind::QueueReply) ++g_queueReplies;
    Call call{kind, c, arg, g_open.empty()};
    bool const own = call.outermost && !g_inStart && !g_inEnd;
    call.entry = c->m_nCurrentEntry, call.selected = c->m_nSelectedReply, call.delayed = c->m_nDelayedReplyChoice;
    call.flags = static_cast<uint32_t>(c->m_nNodeStateFlags);
    if (own && OwnCall()) {
        HeldKey key{c, kind, call.entry};
        if (!(key == g_heldLast)) {
            g_heldLast = key;
            if (g_heldLogged++ < 40)
                Log("conv: our own %s(%d) of %s held at entry %d (the host's comes in its records)", TransitionName(kind), arg, FullName(c).c_str(),
                    call.entry);
        }
        *result = kind == Kind::SelectReply || IsFinish(kind) ? 1 : 0;
        return false;
    }
    if (IsFinish(kind)) call.state = call.flags;
    else if (kind == Kind::SelectInterruption) game::Interruption(c, &call.arg, &call.state);
    call.recorded = own && g_role == Role::Host;
    call.began = call.recorded && rec::BeginHostTransition();
    g_open.emplace_back().call = call;
    return true;
}

void Ended(uint32_t result) {
    if (g_tried) return void(--g_tried);
    if (g_open.empty()) return;
    Call const call = g_open.back().call;
    std::string const drew = call.outermost ? g_open.back().watch.Drew() : std::string();
    g_open.pop_back();
    UBioConversation* const c = call.conversation;
    if (call.outermost) {
        ++g_watched;
        if (!drew.empty() && (++g_drawing, g_drawsLogged++ < 20))
            Log("conv: WARNING %s(%d) %s drew at entry %d: %s (not recorded: each game draws its own)", TransitionName(call.kind), call.arg, Where(),
                call.entry, drew.c_str());
    }
    uint32_t const state = call.state | (call.kind == Kind::SkipNode || call.kind == Kind::SelectInterruption ? SkipBits(c) : 0u);
    if (call.recorded) {
        rec::ItemPlace const place = rec::OnTransition(call.kind, c, call.arg, call.entry, result, state);
        NotePlace(call.kind, c, call.entry, place.recorded, static_cast<uint8_t>(place.world), place.gap, place.index);
    }
    if (call.began) rec::EndHostTransition();
    if (g_transitionLogged++ < 20 || g_transitionLogged % 100 == 0)
        Log("conv X7: %s(%d) %s%s, %s: entry %d -> %d, selected %d -> %d, delayed %d -> %d, node flags 0x%x -> 0x%x, result %u", TransitionName(call.kind),
            call.arg, call.outermost ? "outermost" : "nested", g_inStart ? " in the start" : g_inEnd ? " in the end" : "", Where(), call.entry,
            c->m_nCurrentEntry, call.selected, c->m_nSelectedReply, call.delayed, c->m_nDelayedReplyChoice, call.flags,
            static_cast<uint32_t>(c->m_nNodeStateFlags), result);
}

bool Hook() {
    if (!loaderguard::Available())
        return Log("conversation: WARNING the loader has no MECoopLoaderEnter/Leave (older loader): not hooked"), false;
    auto const base = reinterpret_cast<uintptr_t>(GetModuleHandleW(nullptr));
    auto slotOf = [&](engine::Method const& m) { return reinterpret_cast<void**>(base + m.vtable + m.slot.offset); };
    auto holds = [&](engine::Method const& m) { return reinterpret_cast<uintptr_t>(*slotOf(m)) == base + m.function; };
    if (!holds(kConversation.update) || !holds(kConversation.start) || !holds(kConversation.interrupt))
        return Log("conversation: WARNING the conversation's update or start or the world's interrupt isn't the supported build's: not hooked"), false;
    g_updateOriginal = reinterpret_cast<UpdateFn>(*slotOf(kConversation.update));
    WriteSlot(slotOf(kConversation.update), reinterpret_cast<void*>(&UpdateHook));
    g_startOriginal = reinterpret_cast<StartFn>(*slotOf(kConversation.start));
    WriteSlot(slotOf(kConversation.start), reinterpret_cast<void*>(&StartHook));
    g_interruptOriginal = reinterpret_cast<InterruptFn>(*slotOf(kConversation.interrupt));
    if (WriteSlot(slotOf(kConversation.interrupt), reinterpret_cast<void*>(&InterruptHook))) g_interruptSlot = slotOf(kConversation.interrupt);
    g_vtable = reinterpret_cast<void**>(base + kConversation.update.vtable);
    Log("conversation: BioConversation's update and start and the world's interrupt hooked");
    return true;
}

void Unhook() {
    if (!g_vtable) return;
    WriteSlot(&g_vtable[kConversation.update.slot.Index()], reinterpret_cast<void*>(g_updateOriginal));
    WriteSlot(&g_vtable[kConversation.start.slot.Index()], reinterpret_cast<void*>(g_startOriginal));
    if (g_interruptSlot) WriteSlot(g_interruptSlot, reinterpret_cast<void*>(g_interruptOriginal)), g_interruptSlot = nullptr;
    g_vtable = nullptr;
}

bool Performing() {
    return g_performing;
}

namespace {

UBioConversation* g_differed = nullptr;
std::string g_differedWhy;

UBioConversation* g_ending = nullptr;
int g_endingEntry = -1;
bool g_endBegan = false;

}

bool TakeStart(UObject* conversation) {
    if (g_starts.empty()) return false;
    UBioConversation* const started = g_starts.back();
    g_starts.pop_back();
    return started && started == conversation;
}

void Phase(MECoopConversationPhase phase, bool allowed, bool started) {
    if (g_role == Role::Host && phase == MECoopConversationPhase::BeforeEnd && !g_inEnd) {
        g_ending = g_open.empty() && !g_inStart ? Running() : nullptr, g_endingEntry = g_ending ? g_ending->m_nCurrentEntry : -1;
        g_endBegan = g_ending && rec::BeginHostTransition();
    }
    if (g_role == Role::Host && phase == MECoopConversationPhase::AfterEnd && g_inEnd == 1) {
        if (g_ending && !Running()) rec::OnTransition(Kind::End, std::exchange(g_ending, nullptr), -1, g_endingEntry, 1);
        if (std::exchange(g_endBegan, false)) rec::EndHostTransition();
    }
    if (phase == MECoopConversationPhase::BeforeStart && allowed) g_starts.push_back(nullptr), ++g_inStart;
    if (phase == MECoopConversationPhase::AfterStart && g_inStart) --g_inStart;
    if (phase == MECoopConversationPhase::AfterStart && started) g_differed = nullptr, g_differedWhy.clear();
    if (phase == MECoopConversationPhase::AfterStart && started && g_role != Role::None && Running()) {
        uint32_t const run = g_role == Role::Host ? net::HostConversationRun() : std::exchange(g_noted, 0u);
        g_keys = {Running(), {run, 0, 0, 0}, {run, 0, 0, 0}, net::OurWorldNumber(), false};
        g_repliesDue = false;
        if (g_placeLines++ < 200) Log("conversation: the agreement's round and line at the host's run %u's start (%s)", run, FullName(Running()).c_str());
    }
    if (phase == MECoopConversationPhase::BeforeEnd && g_keys.conversation && Running() == g_keys.conversation) g_keys.ended = true;
    if (phase == MECoopConversationPhase::BeforeEnd) ++g_inEnd;
    if (phase == MECoopConversationPhase::AfterEnd && g_inEnd) --g_inEnd;
    if (phase == MECoopConversationPhase::AfterEnd && g_role == Role::Client) LogLineCuts();
    if (phase == MECoopConversationPhase::AfterEnd && g_watched) {
        Log("conv: the conversation's outermost transitions: %u, %u of them drew (rand or the engine's seed)", g_watched, g_drawing);
        g_watched = g_drawing = 0;
    }
}

bool HoldsEnd(MECoopConversationPhase phase) {
    if (phase != MECoopConversationPhase::BeforeEnd || g_inStart || g_inEnd) return false;
    if (!OwnCallHeld()) return false;
    UBioConversation* c = Running();
    if (!c) return false;
    static UBioConversation* last = nullptr;
    static unsigned logged = 0;
    if (c != last && logged++ < 40)
        Log("conv: our own end of %s held at entry %d (the host's comes in its records)", FullName(c).c_str(), c->m_nCurrentEntry);
    last = c;
    return true;
}

namespace {

bool PerformEnd(mecoop::record::Transition const& t, uint32_t gap, std::string* why) {
    UBioConversation* c = Running();
    static unsigned ended = 0;
    if (lockstep::TestDropsEnd(gap)) return true;
    if (!c) return *why = "no conversation runs here at the host's end", false;
    if (rec::PathHashOf(c) != t.conversation) return *why = "another conversation runs here at the host's end (" + FullName(c) + ")", false;
    APlayerController* pc = LocalPlayerController();
    if (!pc || !pc->WorldInfo) return *why = "no world", false;
    int entry = c->m_nCurrentEntry;
    g_performing = true;
    unsigned char parms[16] = {};
    CallFunction(pc->WorldInfo, L"EndCurrentConversation", parms, true);
    g_performing = false;
    counters::Add("conv: the host's end performed here", Running() ? "and ours still runs" : "", "%s at gap %u", FullName(c).c_str(), gap);
    if (ended++ < 60)
        Log("conv: the host's end of %s at gap %u performed here (entry %d here, %d there)%s", FullName(c).c_str(), gap, entry, t.entry,
            Running() ? ": WARNING it still runs" : "");
    if (Running()) return *why = "the host's end left ours running", false;
    return true;
}

}

bool PerformCut(uint64_t conversation, int entry, std::string* why) {
    UBioConversation* c = Running();
    if (!c) return *why = "no conversation runs here", false;
    if (rec::PathHashOf(c) != conversation) return *why = "another conversation runs here (" + FullName(c) + ")", false;
    APlayerController* pc = LocalPlayerController();
    if (!pc || !pc->WorldInfo || !g_interruptOriginal) return *why = "no world", false;
    int const ours = c->m_nCurrentEntry;
    {
        rec::NestedReplay const nested;
        g_interruptOriginal(pc->WorldInfo, nullptr);
    }
    static unsigned performed = 0;
    if (performed++ < 60) Log("conv: the host's end of %s by a cutscene's line performed here (entry %d here, %d there)", FullName(c).c_str(), ours, entry);
    if (Running() == c) return *why = "ours still runs after it" + std::string(c->m_bAmbient ? "" : " (it isn't ambient here)"), false;
    return true;
}

namespace {

bool PerformOver(mecoop::record::Transition const& t, uint32_t gap, std::string* why) {
    UBioConversation* c = Running();
    if (!c) return *why = "no conversation runs here at the host's over", false;
    if (rec::PathHashOf(c) != t.conversation) return *why = "another conversation runs here at the host's over (" + FullName(c) + ")", false;
    c->m_bConversationOver = 1;
    static unsigned performed = 0;
    if (performed++ < 60) Log("conv: the host's over of %s at gap %u performed here (entry %d here, %d there)", FullName(c).c_str(), gap, c->m_nCurrentEntry, t.entry);
    return true;
}

bool PerformNodeSkipped(mecoop::record::Transition const& t, uint32_t gap, std::string* why) {
    UBioConversation* c = Running();
    if (!c) return *why = "no conversation runs here at the host's skipped line", false;
    if (rec::PathHashOf(c) != t.conversation) return *why = "another conversation runs here at the host's skipped line (" + FullName(c) + ")", false;
    if (c == g_differed) return true;
    if (c->m_nCurrentEntry != t.entry)
        return g_differed = c, *why = "the host's skipped line on another entry here: the host's conversation at " + std::to_string(t.entry) + ", ours at " +
                                      std::to_string(c->m_nCurrentEntry),
               false;
    uint32_t const before = static_cast<uint32_t>(c->m_nNodeStateFlags);
    if (!Marked(c) && !game_build::Current().supported) return g_differed = c, *why = "the host's skipped line can't be marked here: not a supported game build", false;
    if (!Marked(c)) SkipNodeOf(c, false);
    static unsigned performed = 0;
    if (performed++ < 60)
        Log("conv: the host's mark on the skipped line of entry %d at gap %u set here: node flags 0x%x -> 0x%x", c->m_nCurrentEntry, gap, before,
            static_cast<uint32_t>(c->m_nNodeStateFlags));
    if (!Marked(c)) return g_differed = c, *why = "the host's skipped line waits for its Kismet, ours doesn't", false;
    return true;
}

bool PerformForceReplies(mecoop::record::Transition const& t, uint32_t gap, std::string* why) {
    UBioConversation* c = Running();
    if (!c) return *why = "no conversation runs here at the host's replies now", false;
    if (rec::PathHashOf(c) != t.conversation) return *why = "another conversation runs here at the host's replies now (" + FullName(c) + ")", false;
    if (c == g_differed) return true;
    if (c->m_nCurrentEntry != t.entry)
        return g_differed = c, *why = "the host's replies now on another entry here: the host's conversation at " + std::to_string(t.entry) + ", ours at " +
                                      std::to_string(c->m_nCurrentEntry),
               false;
    c->m_bForceShowReplies = (t.state & mecoop::record::kSkipForceShowReplies) != 0;
    Log("conv: the host's replies now at gap %u taken here (entry %d, our node timer %.2f): replies up %u", gap, c->m_nCurrentEntry, c->m_fNodePlayTimer,
        c->m_bForceShowReplies ? 1u : 0u);
    return true;
}

}

static bool PerformCall(mecoop::record::Transition const& t, uint32_t gap, std::string* why);

bool PerformHost(mecoop::record::Transition const& t, uint8_t world, uint32_t gap, uint32_t item, std::string* why) {
    UBioConversation* const c = Running();
    int const entry = c ? c->m_nCurrentEntry : -1;
    bool const ok = PerformCall(t, gap, why);
    if (!ok && c && c == g_differed && g_differedWhy.empty()) g_differedWhy = *why;
    if (!ok && (!c || rec::PathHashOf(c) != t.conversation) && t.kind != Kind::End && t.kind != Kind::Over)
        g_missing = true, g_missingWhy = *why;
    if (ok && c && c == Running() && c != g_differed) {
        NotePlace(t.kind, c, entry, true, world, gap, item);
        if (t.kind == Kind::FinishEntryNode) {
            UBioConversation_execNeedToDisplayReplies_Parms need{};
            CallFunction(c, L"NeedToDisplayReplies", &need, true);
            g_repliesDue = need.ReturnValue != 0;
        } else if (t.kind != Kind::SkipNode && t.kind != Kind::ForceReplies && t.kind != Kind::NodeSkipped) {
            g_repliesDue = false;
        }
    }
    return ok;
}

static bool PerformCall(mecoop::record::Transition const& t, uint32_t gap, std::string* why) {
    if (t.kind == Kind::End) return PerformEnd(t, gap, why);
    if (t.kind == Kind::Over) return PerformOver(t, gap, why);
    if (t.kind == Kind::ForceReplies) return PerformForceReplies(t, gap, why);
    if (t.kind == Kind::NodeSkipped) return PerformNodeSkipped(t, gap, why);
    UBioConversation* c = Running();
    if (!c) return *why = "no conversation runs here", false;
    if (rec::PathHashOf(c) != t.conversation) return *why = "another conversation runs here (" + FullName(c) + ")", false;
    char const* const name = TransitionName(t.kind);
    if (c == g_differed) {
        static unsigned skipped = 0;
        counters::Add("conv: the host's transition not performed here: this conversation came out otherwise", name);
        if (skipped++ < 40) Log("conv: the host's %s(%d) at gap %u not performed here: this conversation came out otherwise", name, t.arg, gap);
        return true;
    }
    int entry = c->m_nCurrentEntry;
    if (entry != t.entry) {
        g_differed = c;
        return *why = std::string(name) + " on another entry here: the host's conversation at " + std::to_string(t.entry) + ", ours at " + std::to_string(entry), false;
    }
    if (t.kind == Kind::FinishSelectedReply && (c->m_nSelectedReply < 0 || c->m_nSelectedReply >= static_cast<int>(c->m_lstCurrentReplyIndices.Count()))) {
        g_differed = c;
        return *why = std::string(name) + " with no selected reply here (" + std::to_string(c->m_nSelectedReply) + " of " +
                      std::to_string(c->m_lstCurrentReplyIndices.Count()) + ")", false;
    }
    if (t.kind == Kind::SkipNode && t.inner)
        return *why = "the host's skip came with " + std::to_string(t.inner) + " items of content, which a skip makes none of", false;
    bool const finish = IsFinish(t.kind);
    if (finish) {
        g_lineCuts.push_back(!(static_cast<uint32_t>(c->m_nNodeStateFlags) & kNodeDone) || Marked(c) ? CutLine(c, gap) : 0.0f);
        c->m_nNodeStateFlags = static_cast<int>((static_cast<uint32_t>(c->m_nNodeStateFlags) & ~kNodeSkipped) | (t.state & kNodeSkipped));
    }
    uint32_t flags = static_cast<uint32_t>(c->m_nNodeStateFlags);
    g_performing = true;
    bool result = false;
    switch (t.kind) {
        case Kind::SelectReply: result = c->SelectReply(t.arg); break;
        case Kind::QueueReply: result = c->QueueReply(t.arg); break;
        case Kind::FinishSelectedReply: result = c->FinishSelectedReply(); break;
        case Kind::SkipNode:
            TakeSkipBits(c, t.state);
            result = t.result != 0;
            Log("conv: the host's skip at gap %u taken here (our node timer %.2f): skip requested %u, replies up %u, protection off %u, result %u",
                gap, c->m_fNodePlayTimer, c->m_bSkipRequested ? 1u : 0u, c->m_bForceShowReplies ? 1u : 0u, c->m_bSkipProtectionDisabled ? 1u : 0u,
                result ? 1u : 0u);
            break;
        case Kind::SelectInterruption:
            result = t.result != 0;
            if (!result) break;
            result = game::TakeInterruption(c, t.arg, t.state);
            TakeSkipBits(c, t.state);
            break;
        default: result = c->FinishEntryNode(t.arg); break;
    }
    g_performing = false;
    if (finish) c->m_bSkipRequested = 0;
    static unsigned performed = 0;
    if (performed++ < 60)
        Log("conv: the host's %s(%d) at gap %u performed here: entry %d -> %d, node flags 0x%x -> 0x%x, result %u", name, t.arg, gap, entry,
            c->m_nCurrentEntry, flags, static_cast<uint32_t>(c->m_nNodeStateFlags), result ? 1u : 0u);
    if ((result ? 1u : 0u) != (t.result ? 1u : 0u)) {
        if (!finish && t.kind != Kind::SelectInterruption) {
            Log("conv: the host's %s(%d) at gap %u returned %u there, %u here", name, t.arg, gap, t.result, result ? 1u : 0u);
            return true;
        }
        g_differed = c;
        return *why = std::string(name) + " returned " + std::to_string(t.result) + " there, " + (result ? "1" : "0") + " here", false;
    }
    return true;
}

char const* TransitionName(Kind kind) {
    switch (kind) {
        case Kind::SelectReply: return "SelectReply";
        case Kind::QueueReply: return "QueueReply";
        case Kind::FinishSelectedReply: return "FinishSelectedReply";
        case Kind::SkipNode: return "SkipNode";
        case Kind::FinishEntryNode: return "FinishEntryNode";
        case Kind::End: return "End";
        case Kind::Over: return "Over";
        case Kind::ForceReplies: return "ForceReplies";
        case Kind::NodeSkipped: return "NodeSkipped";
        case Kind::SelectInterruption: return "SelectInterruption";
    }
    return "?";
}

void OnEvent(UObject* event) {
    if (!event || !event->IsA(UBioSeqEvt_ConvNode::StaticClass()) || !g_open.empty() || g_inStart || g_inEnd) return;
    if (g_convNodesOutside++ < 20) Log("conv X7: ConvNode %s fired outside a transition, the start and the end (%s)", FullName(event).c_str(), Where());
}

Role GetRole() {
    return g_role;
}

void RoleIs(Role role) {
    g_role = role;
    g_heldLast = {}, g_heldLogged = 0;
    g_differed = nullptr, g_differedWhy.clear();
    g_keys = {}, g_noted = 0, g_repliesDue = false, g_placeLines = 0, g_missing = false;
    g_interruptsLogged = g_oversHeldLogged = 0, g_interruptLast = nullptr, g_interruptCaller = 0;
    g_overLast = nullptr, g_overEntry = -1;
    g_lineCuts.clear();
}

bool Places(proto::ConvPlace* round, proto::ConvPlace* line) {
    UBioConversation* c = Running();
    if (!c || c != g_keys.conversation) return false;
    *round = g_keys.round, *line = g_keys.line;
    return true;
}

void NoteHostRun(uint32_t run) {
    g_noted = run;
}

char const* Differed() {
    UBioConversation* c = Running();
    return c && c == g_differed ? (g_differedWhy.empty() ? "its conversation came out otherwise at a host's transition" : g_differedWhy.c_str()) : nullptr;
}

bool TakeRepliesDue() {
    return std::exchange(g_repliesDue, false);
}

char const* TakeMissing() {
    return std::exchange(g_missing, false) ? g_missingWhy.c_str() : nullptr;
}

char const* Lost(uint32_t* run) {
    UBioConversation* const c = g_keys.conversation;
    if (g_role != Role::Client || !c || g_keys.ended || Running() == c) return nullptr;
    g_keys.conversation = nullptr;
    *run = g_keys.round.run;
    if (g_keys.world != net::OurWorldNumber() || !net::OurWorldLive()) return nullptr;
    return "our conversation stopped running here with no end of the host's";
}

uint32_t QueueReplyCalls() {
    return g_queueReplies;
}

SkipTrial TrySkip() {
    UBioConversation* c = Running();
    if (!c || !g_vtable) return SkipTrial::Nothing;
    auto* bits = reinterpret_cast<uint32_t*>(reinterpret_cast<uint8_t*>(c) + kConversation.flags);
    uint32_t const saved = *bits;
    using SkipFn = uint32_t (*)(UBioConversation* conversation);
    bool const requested = c->m_bSkipRequested, shown = c->m_bForceShowReplies;
    g_trying = true;
    uint32_t const result = reinterpret_cast<SkipFn>(reinterpret_cast<uintptr_t>(GetModuleHandleW(nullptr)) + kConversation.skipNode.function)(c);
    g_trying = false;
    bool const took = (c->m_bSkipRequested && !requested) || (c->m_bForceShowReplies && !shown);
    *bits = saved;
    return !result ? SkipTrial::Refused : took ? SkipTrial::Takes : SkipTrial::Nothing;
}

void RecordForceRepliesAround(void (*call)(void*), void* context) {
    UBioConversation* c = Running();
    if (!c || g_role != Role::Host) return call(context);
    int const entry = c->m_nCurrentEntry;
    bool const began = rec::BeginHostTransition();
    call(context);
    if (Running() == c) {
        uint32_t const state = c->m_bForceShowReplies ? mecoop::record::kSkipForceShowReplies : 0u;
        rec::ItemPlace const place = rec::OnTransition(Kind::ForceReplies, c, -1, entry, 1, state);
        Log("conv: our replies now at entry %d recorded (%s; the flag %u)", entry, place.recorded ? "an item" : "not recorded", state ? 1u : 0u);
    }
    if (began) rec::EndHostTransition();
}

}
