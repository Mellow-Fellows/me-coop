// Copyright © 2026 Konstantin Köppe and Dominik König (Mellow Fellows) and contributors (see CONTRIBUTORS)
// SPDX-License-Identifier: LicenseRef-MellowFellows-Noncommercial-1.0
// See LICENSE.md.
#include "conversation.hpp"

#include <windows.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <deque>
#include <iterator>
#include <utility>
#include <vector>

#include "LESDK/Headers.hpp"
#include "common/engine.hpp"
#include "common/loader_guard.hpp"
#include "common/log.hpp"
#include "common/reflect.hpp"
#include "counters.hpp"
#include "game_build.hpp"
#include "lockstep.hpp"
#include "net.hpp"
#include "recorder.hpp"
#include "screens.hpp"
#include "agree.hpp"
#include "slotcatch.hpp"
#include "wheellook.hpp"
#include "wrap.hpp"

using namespace mecoop;

namespace conversation {

namespace {

using wrap::Wrapped;
Wrapped g_skipNode{L"Function SFXGame.BioConversation.SkipNode"};
UFunction* g_handleEvent = nullptr;

Role g_role = Role::None;
bool g_applying = false;
ULONGLONG g_cameraCheckAt = 0;

bool g_haveArrow = false;
wheellook::Arrow g_arrow{};

struct Keys {
    UBioConversation* conversation = nullptr;
    proto::ConvPlace round, line;
    uint32_t world = 0;
    bool ended = false;
} g_keys;
uint32_t g_noted = 0;
bool g_repliesDue = false;
unsigned g_placeLines = 0;
unsigned g_declinedLines = 0;
uint32_t g_queueReplies = 0;
std::string g_missingWhy;
bool g_missing = false;

UBioConversation* Current() {
    APlayerController* pc = LocalPlayerController();
    auto* world = pc && pc->WorldInfo && pc->WorldInfo->IsA(ABioWorldInfo::StaticClass()) ? static_cast<ABioWorldInfo*>(pc->WorldInfo) : nullptr;
    return world ? world->m_oCurrentConversation : nullptr;
}

UBioSFHandler_Conversation* FindWheel() {
    APlayerController* pc = LocalPlayerController();
    if (!pc) return nullptr;
    APlayerController_execGetScaleFormManager_Parms gui;
    CallFunction(pc, L"GetScaleFormManager", &gui, true);
    UBioSFManager* manager = gui.ReturnValue;
    for (unsigned i = 0; manager && i < manager->m_lstPanels.Count(); ++i) {
        UBioSFPanel* panel = manager->m_lstPanels.GetData()[i];
        if (!panel) continue;
        if (panel->m_DefaultHandler && panel->m_DefaultHandler->IsA(UBioSFHandler_Conversation::StaticClass()))
            return static_cast<UBioSFHandler_Conversation*>(panel->m_DefaultHandler);
        for (unsigned k = 0; k < panel->ScriptHandlers.Count(); ++k) {
            UBioSFHandler* h = panel->ScriptHandlers.GetData()[k];
            if (h && h->IsA(UBioSFHandler_Conversation::StaticClass())) return static_cast<UBioSFHandler_Conversation*>(h);
        }
    }
    return nullptr;
}

void SkipNodeWrapper(UObject* self, FFrame* stack, void* result) {
    auto* c = static_cast<UBioConversation*>(self);
    int entry = c->m_nCurrentEntry;
    unsigned long const requested = c->m_bSkipRequested, showReplies = c->m_bForceShowReplies;
    g_skipNode.original(self, stack, result);
    if (g_role == Role::Host) {
        bool took = c->m_bSkipRequested && !requested, shown = c->m_bForceShowReplies && !showReplies;
        Log("conversation: our skip at entry %d %s (node flags 0x%x, flags 0x%x, node play timer %.2f)", entry,
            took ? "requested" : shown ? "brought the replies up early" : *static_cast<unsigned long*>(result) ? "taken back by the game" : "refused by the game",
            c->m_nNodeStateFlags,
            *reinterpret_cast<uint32_t const*>(reinterpret_cast<uint8_t const*>(c) + 0x2c0), c->m_fNodePlayTimer);
    }
}

using TransitionFn = uint32_t (*)(UBioConversation* conversation, int32_t arg);
struct TransitionSlot {
    size_t offset;
    uintptr_t rva;
    char const* name;
    bool takesArg;
};
constexpr uintptr_t kConversationVtableRva = 0x131ef20;
constexpr TransitionSlot kTransitionSlots[] = {
    {0x2e8, 0xc85a60, "SelectReply", true},          {0x2f0, 0xc84f40, "QueueReply", true},
    {0x2f8, 0xc7f200, "FinishSelectedReply", false}, {0x300, 0xc86930, "SkipNode", false},
    {0x378, 0xc7f190, "FinishEntryNode", true},
};
constexpr size_t kTransitions = std::size(kTransitionSlots);
enum : size_t { kSelectReply, kQueueReply, kFinishSelectedReply, kSkipNode, kFinishEntryNode };
TransitionFn g_transitionOriginal[kTransitions] = {};
void** g_conversationVtable = nullptr;
unsigned g_transitionDepth = 0;
unsigned g_inStart = 0, g_inEnd = 0;
bool g_performing = false;
unsigned g_transitionLogged = 0, g_convNodesOutside = 0;
unsigned g_watched = 0, g_drawing = 0, g_drawsLogged = 0;
struct HeldKey {
    UBioConversation* conversation = nullptr;
    size_t slot = kTransitions;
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

void NotePlace(mecoop::record::TransitionKind kind, UBioConversation* c, int entryBefore, bool recorded, uint8_t world, uint32_t gap, uint32_t item) {
    using K = mecoop::record::TransitionKind;
    if (c != g_keys.conversation) return;
    bool const round = kind == K::FinishSelectedReply || c->m_nCurrentEntry != entryBefore;
    bool const line = kind == K::SelectReply || kind == K::FinishSelectedReply || kind == K::FinishEntryNode;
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

uint32_t OnTransition(size_t k, UBioConversation* c, int32_t arg) {
    TransitionSlot const& s = kTransitionSlots[k];
    if (k == kQueueReply) ++g_queueReplies;
    bool outermost = g_transitionDepth == 0;
    bool own = outermost && !g_inStart && !g_inEnd;
    int entry = c->m_nCurrentEntry, selected = c->m_nSelectedReply, delayed = c->m_nDelayedReplyChoice;
    uint32_t flags = static_cast<uint32_t>(c->m_nNodeStateFlags);
    if (own && OwnCall()) {
        HeldKey key{c, k, entry};
        if (!(key == g_heldLast)) {
            g_heldLast = key;
            if (g_heldLogged++ < 40)
                Log("conv: our own %s(%d) of %s held at entry %d (the host's comes in its records)", s.name, s.takesArg ? arg : -1,
                    FullName(c).c_str(), entry);
        }
        return k == kSelectReply || k == kFinishSelectedReply || k == kFinishEntryNode ? 1 : 0;
    }
    std::string drew;
    bool recorded = own && g_role == Role::Host;
    bool began = recorded && rec::BeginHostTransition();
    ++g_transitionDepth;
    uint32_t result;
    {
        rec::DrawWatch watch;
        result = g_transitionOriginal[k](c, arg);
        if (outermost) drew = watch.Drew();
    }
    --g_transitionDepth;
    if (outermost) {
        ++g_watched;
        if (!drew.empty() && (++g_drawing, g_drawsLogged++ < 20))
            Log("conv: WARNING %s(%d) %s drew at entry %d: %s (not recorded: each game draws its own, design 2.7)", s.name, s.takesArg ? arg : -1,
                Where(), entry, drew.c_str());
    }
    uint32_t state = 0;
    if (k == kSkipNode)
        state = (c->m_bSkipRequested ? mecoop::record::kSkipRequested : 0u) | (c->m_bForceShowReplies ? mecoop::record::kSkipForceShowReplies : 0u) |
                (c->m_bSkipProtectionDisabled ? mecoop::record::kSkipProtectionDisabled : 0u);
    else if (k == kFinishSelectedReply || k == kFinishEntryNode)
        state = flags;
    if (recorded) {
        rec::ItemPlace const place = rec::OnTransition(static_cast<mecoop::record::TransitionKind>(k), c, s.takesArg ? arg : -1, entry, result, state);
        NotePlace(static_cast<mecoop::record::TransitionKind>(k), c, entry, place.recorded, static_cast<uint8_t>(place.world), place.gap, place.index);
    }
    if (began) rec::EndHostTransition();
    if (g_transitionLogged++ < 20 || g_transitionLogged % 100 == 0)
        Log("conv X7: %s(%d) %s%s, %s: entry %d -> %d, selected %d -> %d, delayed %d -> %d, node flags 0x%x -> 0x%x, result %u", s.name,
            s.takesArg ? arg : -1, outermost ? "outermost" : "nested", g_inStart ? " in the start" : g_inEnd ? " in the end" : "", Where(), entry,
            c->m_nCurrentEntry, selected, c->m_nSelectedReply, delayed, c->m_nDelayedReplyChoice, flags, static_cast<uint32_t>(c->m_nNodeStateFlags),
            result);
    return result;
}

template <size_t K>
uint32_t TransitionHook(UBioConversation* c, int32_t arg) {
    return OnTransition(K, c, arg);
}
template <size_t... K>
constexpr std::array<TransitionFn, kTransitions> MakeTransitionHooks(std::index_sequence<K...>) {
    return {&TransitionHook<K>...};
}
constexpr std::array<TransitionFn, kTransitions> kTransitionHooks = MakeTransitionHooks(std::make_index_sequence<kTransitions>{});

using UpdateFn = uint32_t (*)(UBioConversation* conversation, float deltaSeconds);
using InterruptFn = void (*)(UObject* world, UBioConversation* ignore);
constexpr size_t kUpdateSlot = 0x2e0;
constexpr uintptr_t kUpdateRva = 0xc87830;
constexpr uintptr_t kWorldInterruptSlotRva = 0x12973a0, kInterruptRva = 0xb60460;
UpdateFn g_updateOriginal = nullptr;
InterruptFn g_interruptOriginal = nullptr;
void** g_interruptSlot = nullptr;
unsigned g_interruptsLogged = 0, g_oversHeldLogged = 0;
UBioConversation* g_interruptLast = nullptr;
uintptr_t g_interruptCaller = 0;
UBioConversation* g_overLast = nullptr;
int g_overEntry = -1;

uint32_t UpdateHook(UBioConversation* c, float deltaSeconds) {
    loaderguard::Frame frame;
    bool over = c->m_bConversationOver, held = OwnCallHeld();
    int entry = c->m_nCurrentEntry;
    uint32_t result = g_updateOriginal(c, deltaSeconds);
    if (over || !c->m_bConversationOver) return result;
    if (held) {
        c->m_bConversationOver = 0;
        if ((c != g_overLast || entry != g_overEntry) && g_oversHeldLogged++ < 20)
            Log("conv: our own update's over of %s held at entry %d (the host's comes in its records)", FullName(c).c_str(), entry);
        g_overLast = c, g_overEntry = entry;
    } else if (g_role == Role::Host) {
        bool began = rec::BeginHostTransition();
        rec::OnTransition(mecoop::record::TransitionKind::Over, c, -1, entry, 1);
        if (began) rec::EndHostTransition();
    }
    return result;
}

void InterruptHook(UObject* world, UBioConversation* ignore) {
    loaderguard::Frame frame;
    if (!OwnCallHeld()) return g_interruptOriginal(world, ignore);
    UBioConversation* c = Current();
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
constexpr size_t kStartSlot = 0x2d0;
constexpr uintptr_t kStartRva = 0xc86b00;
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

bool PatchTransitions() {
    auto base = reinterpret_cast<uintptr_t>(GetModuleHandleW(nullptr));
    auto** vtable = reinterpret_cast<void**>(base + kConversationVtableRva);
    for (TransitionSlot const& s : kTransitionSlots)
        if (reinterpret_cast<uintptr_t>(vtable[s.offset / 8]) != base + s.rva)
            return Log("conversation: WARNING BioConversation +0x%zx holds rva 0x%llx, not %s's 0x%llx: transitions not hooked", s.offset,
                       static_cast<unsigned long long>(reinterpret_cast<uintptr_t>(vtable[s.offset / 8]) - base), s.name,
                       static_cast<unsigned long long>(s.rva)),
                   false;
    if (!loaderguard::Available())
        return Log("conversation: WARNING the loader has no MECoopLoaderEnter/Leave (older loader): transitions not hooked"), false;
    auto** interruptSlot = reinterpret_cast<void**>(base + kWorldInterruptSlotRva);
    if (reinterpret_cast<uintptr_t>(vtable[kUpdateSlot / 8]) != base + kUpdateRva || reinterpret_cast<uintptr_t>(vtable[kStartSlot / 8]) != base + kStartRva ||
        reinterpret_cast<uintptr_t>(*interruptSlot) != base + kInterruptRva)
        return Log("conversation: WARNING the conversation's update or start or the world's interrupt isn't the supported build's: transitions not hooked"), false;
    for (size_t k = 0; k < kTransitions; ++k) {
        g_transitionOriginal[k] = reinterpret_cast<TransitionFn>(vtable[kTransitionSlots[k].offset / 8]);
        WriteSlot(&vtable[kTransitionSlots[k].offset / 8], reinterpret_cast<void*>(kTransitionHooks[k]));
    }
    g_updateOriginal = reinterpret_cast<UpdateFn>(vtable[kUpdateSlot / 8]);
    WriteSlot(&vtable[kUpdateSlot / 8], reinterpret_cast<void*>(&UpdateHook));
    g_startOriginal = reinterpret_cast<StartFn>(vtable[kStartSlot / 8]);
    WriteSlot(&vtable[kStartSlot / 8], reinterpret_cast<void*>(&StartHook));
    g_interruptOriginal = reinterpret_cast<InterruptFn>(*interruptSlot);
    if (WriteSlot(interruptSlot, reinterpret_cast<void*>(&InterruptHook))) g_interruptSlot = interruptSlot;
    g_conversationVtable = vtable;
    Log("conversation: BioConversation's %zu transition slots, its update and start and the world's interrupt hooked", kTransitions);
    return true;
}

using NodeSkipFn = uint32_t (*)(UBioConversation* conversation, uint32_t force);
constexpr uintptr_t kNodeSkipRva = 0xc7b320;
constexpr uint32_t kNodeDone = 0x200;
constexpr uint32_t kNodeSkipped = 0x400;

float CutLine(UBioConversation* c, uint32_t gap) {
    float left = c->m_fRemainingVOLength > 0 ? c->m_fRemainingVOLength * 1000 : 0;
    if (!game_build::Current().supported)
        return Log("conv: WARNING line of entry %d not cut at the host's finish (gap %u): not a supported game build", c->m_nCurrentEntry, gap), 0;
    reinterpret_cast<NodeSkipFn>(reinterpret_cast<uintptr_t>(GetModuleHandleW(nullptr)) + kNodeSkipRva)(c, 1);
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

void UnpatchTransitions() {
    if (!g_conversationVtable) return;
    for (size_t k = 0; k < kTransitions; ++k) WriteSlot(&g_conversationVtable[kTransitionSlots[k].offset / 8], reinterpret_cast<void*>(g_transitionOriginal[k]));
    WriteSlot(&g_conversationVtable[kUpdateSlot / 8], reinterpret_cast<void*>(g_updateOriginal));
    WriteSlot(&g_conversationVtable[kStartSlot / 8], reinterpret_cast<void*>(g_startOriginal));
    if (g_interruptSlot) WriteSlot(g_interruptSlot, reinterpret_cast<void*>(g_interruptOriginal)), g_interruptSlot = nullptr;
    g_conversationVtable = nullptr;
}

}

UBioConversation* g_differed = nullptr;
std::string g_differedWhy;

UBioConversation* g_ending = nullptr;
int g_endingEntry = -1;
bool g_endBegan = false;

bool TakeStart(UObject* conversation) {
    if (g_starts.empty()) return false;
    UBioConversation* const started = g_starts.back();
    g_starts.pop_back();
    return started && started == conversation;
}

void OnPhase(MECoopConversationPhase phase, bool allowed, bool started) {
    if (g_role == Role::Host && phase == MECoopConversationPhase::BeforeEnd && !g_inEnd) {
        g_ending = !g_transitionDepth && !g_inStart ? Current() : nullptr, g_endingEntry = g_ending ? g_ending->m_nCurrentEntry : -1;
        g_endBegan = g_ending && rec::BeginHostTransition();
    }
    if (g_role == Role::Host && phase == MECoopConversationPhase::AfterEnd && g_inEnd == 1) {
        if (g_ending && !Current()) rec::OnTransition(mecoop::record::TransitionKind::End, std::exchange(g_ending, nullptr), -1, g_endingEntry, 1);
        if (std::exchange(g_endBegan, false)) rec::EndHostTransition();
    }
    if (phase == MECoopConversationPhase::BeforeStart && allowed) g_starts.push_back(nullptr), ++g_inStart;
    if (phase == MECoopConversationPhase::AfterStart && g_inStart) --g_inStart;
    if (phase == MECoopConversationPhase::AfterStart && started) g_differed = nullptr, g_differedWhy.clear();
    if (phase == MECoopConversationPhase::AfterStart && started && g_role != Role::None && Current()) {
        uint32_t const run = g_role == Role::Host ? net::HostConversationRun() : std::exchange(g_noted, 0u);
        g_keys = {Current(), {run, 0, 0, 0}, {run, 0, 0, 0}, net::OurWorldNumber(), false};
        g_repliesDue = false;
        if (g_placeLines++ < 200) Log("conversation: the agreement's round and line at the host's run %u's start (%s)", run, FullName(Current()).c_str());
    }
    if (phase == MECoopConversationPhase::BeforeEnd && g_keys.conversation && Current() == g_keys.conversation) g_keys.ended = true;
    if (phase == MECoopConversationPhase::BeforeEnd) ++g_inEnd;
    if (phase == MECoopConversationPhase::AfterEnd && g_inEnd) --g_inEnd;
    if (phase == MECoopConversationPhase::AfterEnd && g_role == Role::Client) g_cameraCheckAt = GetTickCount64() + 1000, g_haveArrow = false, LogLineCuts();
    if (phase == MECoopConversationPhase::AfterEnd && g_watched) {
        Log("conv: the conversation's outermost transitions: %u, %u of them drew (rand or the engine's seed)", g_watched, g_drawing);
        g_watched = g_drawing = 0;
    }
}

bool HoldsEnd(MECoopConversationPhase phase) {
    if (phase != MECoopConversationPhase::BeforeEnd || g_inStart || g_inEnd) return false;
    if (!OwnCallHeld()) return false;
    UBioConversation* c = Current();
    if (!c) return false;
    static UBioConversation* last = nullptr;
    static unsigned logged = 0;
    if (c != last && logged++ < 40)
        Log("conv: our own end of %s held at entry %d (the host's comes in its records)", FullName(c).c_str(), c->m_nCurrentEntry);
    last = c;
    return true;
}

bool PerformEnd(mecoop::record::Transition const& t, uint32_t gap, std::string* why) {
    UBioConversation* c = Current();
    static unsigned ended = 0;
    if (lockstep::TestDropsEnd(gap)) return true;
    if (!c) return *why = "no conversation runs here at the host's end", false;
    if (rec::PathHashOf(c) != t.conversation) return *why = "another conversation runs here at the host's end (" + FullName(c) + ")", false;
    APlayerController* pc = LocalPlayerController();
    if (!pc || !pc->WorldInfo) return *why = "no world", false;
    int entry = c->m_nCurrentEntry;
    g_performing = true, g_applying = true;
    unsigned char parms[16] = {};
    CallFunction(pc->WorldInfo, L"EndCurrentConversation", parms, true);
    g_performing = false, g_applying = false;
    counters::Add("conv: the host's end performed here", Current() ? "and ours still runs" : "", "%s at gap %u", FullName(c).c_str(), gap);
    if (ended++ < 60)
        Log("conv: the host's end of %s at gap %u performed here (entry %d here, %d there)%s", FullName(c).c_str(), gap, entry, t.entry,
            Current() ? ": WARNING it still runs" : "");
    if (Current()) return *why = "the host's end left ours running", false;
    return true;
}

bool PerformOver(mecoop::record::Transition const& t, uint32_t gap, std::string* why) {
    UBioConversation* c = Current();
    if (!c) return *why = "no conversation runs here at the host's over", false;
    if (rec::PathHashOf(c) != t.conversation) return *why = "another conversation runs here at the host's over (" + FullName(c) + ")", false;
    c->m_bConversationOver = 1;
    static unsigned performed = 0;
    if (performed++ < 60) Log("conv: the host's over of %s at gap %u performed here (entry %d here, %d there)", FullName(c).c_str(), gap, c->m_nCurrentEntry, t.entry);
    return true;
}

bool PerformForceReplies(mecoop::record::Transition const& t, uint32_t gap, std::string* why) {
    UBioConversation* c = Current();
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

bool PerformCall(mecoop::record::Transition const& t, uint32_t gap, std::string* why);

bool PerformHost(mecoop::record::Transition const& t, uint8_t world, uint32_t gap, uint32_t item, std::string* why) {
    UBioConversation* const c = Current();
    int const entry = c ? c->m_nCurrentEntry : -1;
    bool const ok = PerformCall(t, gap, why);
    if (!ok && c && c == g_differed && g_differedWhy.empty()) g_differedWhy = *why;
    if (!ok && (!c || rec::PathHashOf(c) != t.conversation) && t.kind != mecoop::record::TransitionKind::End && t.kind != mecoop::record::TransitionKind::Over)
        g_missing = true, g_missingWhy = *why;
    if (ok && c && c == Current() && c != g_differed) {
        NotePlace(t.kind, c, entry, true, world, gap, item);
        if (t.kind == mecoop::record::TransitionKind::FinishEntryNode) {
            UBioConversation_execNeedToDisplayReplies_Parms need{};
            CallFunction(c, L"NeedToDisplayReplies", &need, true);
            g_repliesDue = need.ReturnValue != 0;
        } else if (t.kind != mecoop::record::TransitionKind::SkipNode && t.kind != mecoop::record::TransitionKind::ForceReplies) {
            g_repliesDue = false;
        }
    }
    return ok;
}

bool PerformCall(mecoop::record::Transition const& t, uint32_t gap, std::string* why) {
    if (t.kind == mecoop::record::TransitionKind::End) return PerformEnd(t, gap, why);
    if (t.kind == mecoop::record::TransitionKind::Over) return PerformOver(t, gap, why);
    if (t.kind == mecoop::record::TransitionKind::ForceReplies) return PerformForceReplies(t, gap, why);
    UBioConversation* c = Current();
    if (!c) return *why = "no conversation runs here", false;
    if (rec::PathHashOf(c) != t.conversation) return *why = "another conversation runs here (" + FullName(c) + ")", false;
    size_t k = static_cast<size_t>(t.kind);
    if (k >= kTransitions) return *why = "an unknown transition", false;
    TransitionSlot const& s = kTransitionSlots[k];
    if (c == g_differed) {
        static unsigned skipped = 0;
        counters::Add("conv: the host's transition not performed here: this conversation came out otherwise", s.name);
        if (skipped++ < 40) Log("conv: the host's %s(%d) at gap %u not performed here: this conversation came out otherwise", s.name, t.arg, gap);
        return true;
    }
    int entry = c->m_nCurrentEntry;
    if (entry != t.entry) {
        g_differed = c;
        return *why = std::string(s.name) + " on another entry here: the host's conversation at " + std::to_string(t.entry) + ", ours at " + std::to_string(entry), false;
    }
    if (k == kFinishSelectedReply && (c->m_nSelectedReply < 0 || c->m_nSelectedReply >= static_cast<int>(c->m_lstCurrentReplyIndices.Count()))) {
        g_differed = c;
        return *why = std::string(s.name) + " with no selected reply here (" + std::to_string(c->m_nSelectedReply) + " of " +
                      std::to_string(c->m_lstCurrentReplyIndices.Count()) + ")", false;
    }
    if (k == kSkipNode && t.inner)
        return *why = "the host's skip came with " + std::to_string(t.inner) + " items of content, which a skip makes none of", false;
    bool finish = k == kFinishSelectedReply || k == kFinishEntryNode;
    if (finish) {
        g_lineCuts.push_back(!(static_cast<uint32_t>(c->m_nNodeStateFlags) & kNodeDone) ? CutLine(c, gap) : 0.0f);
        c->m_nNodeStateFlags = static_cast<int>((static_cast<uint32_t>(c->m_nNodeStateFlags) & ~kNodeSkipped) | (t.state & kNodeSkipped));
    }
    uint32_t flags = static_cast<uint32_t>(c->m_nNodeStateFlags);
    g_performing = true, g_applying = true;
    bool result = false;
    switch (k) {
        case kSelectReply: result = c->SelectReply(t.arg); break;
        case kQueueReply: result = c->QueueReply(t.arg); break;
        case kFinishSelectedReply: result = c->FinishSelectedReply(); break;
        case kSkipNode:
            c->m_bSkipRequested = (t.state & mecoop::record::kSkipRequested) != 0;
            c->m_bForceShowReplies = (t.state & mecoop::record::kSkipForceShowReplies) != 0;
            c->m_bSkipProtectionDisabled = (t.state & mecoop::record::kSkipProtectionDisabled) != 0;
            result = t.result != 0;
            Log("conv: the host's skip at gap %u taken here (our node timer %.2f): skip requested %u, replies up %u, protection off %u, result %u",
                gap, c->m_fNodePlayTimer, c->m_bSkipRequested ? 1u : 0u, c->m_bForceShowReplies ? 1u : 0u, c->m_bSkipProtectionDisabled ? 1u : 0u,
                result ? 1u : 0u);
            break;
        default: result = c->FinishEntryNode(t.arg); break;
    }
    g_performing = false, g_applying = false;
    if (finish) c->m_bSkipRequested = 0;
    static unsigned performed = 0;
    if (performed++ < 60)
        Log("conv: the host's %s(%d) at gap %u performed here: entry %d -> %d, node flags 0x%x -> 0x%x, result %u", s.name, t.arg, gap, entry,
            c->m_nCurrentEntry, flags, static_cast<uint32_t>(c->m_nNodeStateFlags), result ? 1u : 0u);
    if ((result ? 1u : 0u) != (t.result ? 1u : 0u)) {
        if (!finish) {
            Log("conv: the host's %s(%d) at gap %u returned %u there, %u here", s.name, t.arg, gap, t.result, result ? 1u : 0u);
            return true;
        }
        g_differed = c;
        return *why = std::string(s.name) + " returned " + std::to_string(t.result) + " there, " + (result ? "1" : "0") + " here", false;
    }
    return true;
}

char const* TransitionName(mecoop::record::TransitionKind kind) {
    size_t k = static_cast<size_t>(kind);
    return k < kTransitions                                         ? kTransitionSlots[k].name
           : kind == mecoop::record::TransitionKind::End          ? "End"
           : kind == mecoop::record::TransitionKind::ForceReplies ? "ForceReplies"
                                                                  : "Over";
}

void OnEvent(UObject* event) {
    if (!event || !event->IsA(UBioSeqEvt_ConvNode::StaticClass()) || g_transitionDepth || g_inStart || g_inEnd) return;
    if (g_convNodesOutside++ < 20) Log("conv X7: ConvNode %s fired outside a transition, the start and the end (%s)", FullName(event).c_str(), Where());
}

bool Install() {
    bool ok = PatchTransitions();
    ok = wrap::Wrap(g_skipNode, &SkipNodeWrapper) && ok;
    g_handleEvent = UObject::FindObject<UFunction>(L"Function SFXGame.BioSFHandler_Conversation.HandleEvent");
    ok = ok && g_handleEvent;
    if (ok) Log("conversation: SkipNode wrapped");
    else Log("conversation: WARNING not installed (the log above, or the wheel's functions not found)");
    return ok;
}

void Uninstall() {
    UnpatchTransitions();
    wrap::Unwrap(g_skipNode);
}

Role GetRole() {
    return g_role;
}

void SetRole(Role role) {
    g_role = role;
    g_haveArrow = false;
    g_heldLast = {}, g_heldLogged = 0;
    g_differed = nullptr, g_differedWhy.clear();
    g_keys = {}, g_noted = 0, g_repliesDue = false, g_placeLines = 0, g_missing = false, g_declinedLines = 0;
    g_interruptsLogged = g_oversHeldLogged = 0, g_interruptLast = nullptr, g_interruptCaller = 0;
    g_overLast = nullptr, g_overEntry = -1;
    g_lineCuts.clear();
}

bool HostWheel(wheellook::Arrow* arrow) {
    return g_role == Role::Host && OwnWheel(arrow);
}

bool OwnWheel(wheellook::Arrow* arrow) {
    UBioSFHandler_Conversation* h = g_role != Role::None ? FindWheel() : nullptr;
    return h && h->m_bDisplayingWheel && wheellook::OwnArrow(arrow);
}

void HostArrow(wheellook::Arrow const& arrow) {
    if (!g_haveArrow) Log("conversation: the host's wheel arrow shows as its copy on ours");
    g_haveArrow = true, g_arrow = arrow;
}

bool HostArrowNow(wheellook::Arrow* arrow) {
    if (g_role != Role::Client || !g_haveArrow || !Current()) return false;
    *arrow = g_arrow;
    return true;
}

bool HostMenu(bool open, bool redraw) {
    UBioConversation* c = Current();
    UBioSFHandler_Conversation* handler = c ? FindWheel() : nullptr;
    if (!handler) return false;
    g_applying = true;
    handler->m_bDisplayInvestigateSubMenu = open ? 1 : 0;
    if (redraw) {
        UBioSFHandler_Conversation_execUpdateConversationOptions_Parms parms{};
        parms.oConversation = c;
        CallFunction(handler, L"UpdateConversationOptions", &parms, true);
    }
    g_applying = false;
    Log("conversation: the host's sub-menu %s here%s", open ? "opened" : "closed", redraw ? "" : " (the flag only: the host's reply cleared it)");
    return true;
}

UBioConversation* Running() {
    return Current();
}

UBioSFHandler_Conversation* WheelHandler() {
    return FindWheel();
}

bool Places(proto::ConvPlace* round, proto::ConvPlace* line) {
    UBioConversation* c = Current();
    if (!c || c != g_keys.conversation) return false;
    *round = g_keys.round, *line = g_keys.line;
    return true;
}

void NoteHostRun(uint32_t run) {
    g_noted = run;
}

char const* Differed() {
    UBioConversation* c = Current();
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
    if (g_role != Role::Client || !c || g_keys.ended || Current() == c) return nullptr;
    g_keys.conversation = nullptr;
    *run = g_keys.round.run;
    if (g_keys.world != net::OurWorldNumber() || !net::OurWorldLive()) return nullptr;
    return "our conversation stopped running here with no end of the host's";
}

uint32_t QueueReplyCalls() {
    return g_queueReplies;
}

SkipTrial TrySkip() {
    UBioConversation* c = Current();
    if (!c || !g_conversationVtable) return SkipTrial::Nothing;
    auto* bits = reinterpret_cast<uint32_t*>(reinterpret_cast<uint8_t*>(c) + 0x2c0);
    uint32_t const saved = *bits;
    bool const requested = c->m_bSkipRequested, shown = c->m_bForceShowReplies;
    uint32_t const result = g_transitionOriginal[kSkipNode](c, 0);
    bool const took = (c->m_bSkipRequested && !requested) || (c->m_bForceShowReplies && !shown);
    *bits = saved;
    return !result ? SkipTrial::Refused : took ? SkipTrial::Takes : SkipTrial::Nothing;
}

void RecordForceRepliesAround(void (*call)(void*), void* context) {
    UBioConversation* c = Current();
    if (!c || g_role != Role::Host) return call(context);
    int const entry = c->m_nCurrentEntry;
    bool const began = rec::BeginHostTransition();
    call(context);
    if (Current() == c) {
        uint32_t const state = c->m_bForceShowReplies ? mecoop::record::kSkipForceShowReplies : 0u;
        rec::ItemPlace const place = rec::OnTransition(mecoop::record::TransitionKind::ForceReplies, c, -1, entry, 1, state);
        Log("conv: our replies now at entry %d recorded (%s; the flag %u)", entry, place.recorded ? "an item" : "not recorded", state ? 1u : 0u);
    }
    if (began) rec::EndHostTransition();
}

void OnScriptCall(UObject*, FFrame* stack) {
    if (g_role != Role::Client || g_applying || stack->Node != g_handleEvent) return;
    auto* command = reinterpret_cast<unsigned char*>(stack->Locals);
    if (slotcatch::InDispatch()) {
        if (*command >= 1 && *command <= 4) {
            if (g_declinedLines++ < 50) Log("conversation: our player's command %u not run: the agreement declined it (%s)", *command, agree::DeclineWhy());
            *command = 0;
        }
        return;
    }
    if (*command == 1 || *command == 2 || *command == 3 || *command == 4) {
        Log("conversation: WARNING a module's own command %u into our wheel (not our player's press, which the slot takes): a divergence, not run", *command);
        net::Diverged("a module's own command into player 2's conversation wheel");
        *command = 0;
    }
}

void WarnStuckCamera() {
    auto* pc = static_cast<ABioPlayerController*>(LocalPlayerController());
    if (!pc || !pc->PlayerCamera || !pc->PlayerCamera->IsA(ASFXCameraNativeBase::StaticClass())) return;
    USFXCameraMode* mode = static_cast<ASFXCameraNativeBase*>(pc->PlayerCamera)->CurrentCameraMode;
    if (mode && mode->IsA(UBioCameraBehaviorConversation::StaticClass()) && !Current())
        Log("conversation: WARNING the camera is still the conversation's (%s); `camera reset` switches it", FullName(mode).c_str());
}

bool RepairCamera(bool always) {
    auto* pc = static_cast<ABioPlayerController*>(LocalPlayerController());
    if (!pc || !pc->GameModeManager || !pc->PlayerCamera || !pc->PlayerCamera->IsA(ASFXCameraNativeBase::StaticClass())) return false;
    auto* camera = static_cast<ASFXCameraNativeBase*>(pc->PlayerCamera);
    USFXCameraMode* current = camera->CurrentCameraMode;
    bool stuck = current && current->IsA(UBioCameraBehaviorConversation::StaticClass()) && !Current();
    if (!stuck && !always) return false;
    USFXGameModeManager_execGetCameraMode_Parms want;
    want.OldCameraMode = current;
    CallFunction(pc->GameModeManager, L"GetCameraMode", &want, true);
    if (!want.ReturnValue || (want.ReturnValue == current && !always)) return false;
    ASFXPlayerCamera_execSwitchTo_Parms sw;
    sw.NewMode = want.ReturnValue;
    CallFunction(camera, L"SwitchTo", &sw, true);
    Log("conversation: camera was %s, switched to %s", FullName(current).c_str(), FullName(want.ReturnValue).c_str());
    return true;
}

void LogSpeakers(UBioConversation* c) {
    static UBioConversation* conv = nullptr;
    static UObject* speaker = nullptr;
    if (!c) {
        conv = nullptr;
        return;
    }
    if (c != conv) {
        conv = c, speaker = nullptr;
        Log("conversation: %s owner %s, player %s", FullName(c).c_str(), FullName(c->m_pConversationOwner).c_str(),
            FullName(c->m_pConversationPlayer).c_str());
    }
    if (c->m_pSpeaker != speaker) {
        speaker = c->m_pSpeaker;
        Log("conversation: entry %d speaker %s, listener %s", c->m_nCurrentEntry, FullName(speaker).c_str(),
            FullName(c->m_pListener).c_str());
    }
}

void Tick() {
    if (g_role == Role::None) return;
    LogSpeakers(Current());
    if (g_role != Role::Client) return;
    if (g_cameraCheckAt && GetTickCount64() >= g_cameraCheckAt) {
        if (screens::HoldsUs()) {
            g_cameraCheckAt = GetTickCount64() + 1000;
            return;
        }
        g_cameraCheckAt = 0;
        WarnStuckCamera();
    }
}

}
