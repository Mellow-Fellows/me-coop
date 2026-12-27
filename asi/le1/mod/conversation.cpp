// Copyright © 2026 Konstantin Köppe and Dominik König (Mellow Fellows) and contributors (see CONTRIBUTORS)
// SPDX-License-Identifier: LicenseRef-MellowFellows-Noncommercial-1.0
// See LICENSE.md.
#include "conversation.hpp"

#include <windows.h>

#include <array>
#include <iterator>
#include <utility>

#include "LESDK/Headers.hpp"
#include "common/engine.hpp"
#include "core/base/log.hpp"
#include "core/base/reflect.hpp"
#include "net.hpp"
#include "screens.hpp"
#include "agree.hpp"
#include "slotcatch.hpp"
#include "core/ui/wheellook.hpp"
#include "core/base/wrap.hpp"

using namespace mecoop;

namespace conversation {

namespace {

using wrap::Wrapped;
Wrapped g_skipNode{L"Function SFXGame.BioConversation.SkipNode"};
UFunction* g_handleEvent = nullptr;

bool g_applying = false;
ULONGLONG g_cameraCheckAt = 0;

bool g_haveArrow = false;
wheellook::Arrow g_arrow{};

unsigned g_declinedLines = 0;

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
    if (GetRole() == Role::Host) {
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
static_assert(static_cast<size_t>(mecoop::record::TransitionKind::FinishEntryNode) == kTransitions - 1);
TransitionFn g_transitionOriginal[kTransitions] = {};
void** g_conversationVtable = nullptr;

template <size_t K>
uint32_t TransitionHook(UBioConversation* c, int32_t arg) {
    uint32_t result = 0;
    if (!Begins(static_cast<mecoop::record::TransitionKind>(K), c, kTransitionSlots[K].takesArg ? arg : -1, &result)) return result;
    result = g_transitionOriginal[K](c, arg);
    Ended(result);
    return result;
}
template <size_t... K>
constexpr std::array<TransitionFn, kTransitions> MakeTransitionHooks(std::index_sequence<K...>) {
    return {&TransitionHook<K>...};
}
constexpr std::array<TransitionFn, kTransitions> kTransitionHooks = MakeTransitionHooks(std::make_index_sequence<kTransitions>{});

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
    if (!Hook()) return false;
    for (size_t k = 0; k < kTransitions; ++k) {
        g_transitionOriginal[k] = reinterpret_cast<TransitionFn>(vtable[kTransitionSlots[k].offset / 8]);
        WriteSlot(&vtable[kTransitionSlots[k].offset / 8], reinterpret_cast<void*>(kTransitionHooks[k]));
    }
    g_conversationVtable = vtable;
    Log("conversation: BioConversation's %zu transition slots hooked", kTransitions);
    return true;
}

void UnpatchTransitions() {
    if (!g_conversationVtable) return;
    for (size_t k = 0; k < kTransitions; ++k) WriteSlot(&g_conversationVtable[kTransitionSlots[k].offset / 8], reinterpret_cast<void*>(g_transitionOriginal[k]));
    g_conversationVtable = nullptr;
    Unhook();
}

}

namespace game {

void Interruption(UBioConversation*, int32_t*, uint32_t*) {}
bool TakeInterruption(UBioConversation*, int32_t, uint32_t) { return false; }

}

void OnPhase(MECoopConversationPhase phase, bool allowed, bool started) {
    Phase(phase, allowed, started);
    if (phase == MECoopConversationPhase::AfterEnd && GetRole() == Role::Client) g_cameraCheckAt = GetTickCount64() + 1000, g_haveArrow = false;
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

void SetRole(Role role) {
    RoleIs(role);
    g_haveArrow = false;
    g_declinedLines = 0;
}

bool HostWheel(wheellook::Arrow* arrow) {
    return GetRole() == Role::Host && OwnWheel(arrow);
}

bool OwnWheel(wheellook::Arrow* arrow) {
    UBioSFHandler_Conversation* h = GetRole() != Role::None ? FindWheel() : nullptr;
    return h && h->m_bDisplayingWheel && wheellook::OwnArrow(arrow);
}

void HostArrow(wheellook::Arrow const& arrow) {
    if (!g_haveArrow) Log("conversation: the host's wheel arrow shows as its copy on ours");
    g_haveArrow = true, g_arrow = arrow;
}

bool HostArrowNow(wheellook::Arrow* arrow) {
    if (GetRole() != Role::Client || !g_haveArrow || !Running()) return false;
    *arrow = g_arrow;
    return true;
}

bool HostMenu(bool open, bool redraw) {
    UBioConversation* c = Running();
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

UBioSFHandler_Conversation* WheelHandler() {
    return FindWheel();
}

void OnScriptCall(UObject*, FFrame* stack) {
    if (GetRole() != Role::Client || g_applying || Performing() || stack->Node != g_handleEvent) return;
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
    if (mode && mode->IsA(UBioCameraBehaviorConversation::StaticClass()) && !Running())
        Log("conversation: WARNING the camera is still the conversation's (%s); `camera reset` switches it", FullName(mode).c_str());
}

bool RepairCamera(bool always) {
    auto* pc = static_cast<ABioPlayerController*>(LocalPlayerController());
    if (!pc || !pc->GameModeManager || !pc->PlayerCamera || !pc->PlayerCamera->IsA(ASFXCameraNativeBase::StaticClass())) return false;
    auto* camera = static_cast<ASFXCameraNativeBase*>(pc->PlayerCamera);
    USFXCameraMode* current = camera->CurrentCameraMode;
    bool stuck = current && current->IsA(UBioCameraBehaviorConversation::StaticClass()) && !Running();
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
    if (GetRole() == Role::None) return;
    LogSpeakers(Running());
    if (GetRole() != Role::Client) return;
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
