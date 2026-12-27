// Copyright © 2026 Konstantin Köppe and Dominik König (Mellow Fellows) and contributors (see CONTRIBUTORS)
// SPDX-License-Identifier: LicenseRef-MellowFellows-Noncommercial-1.0
// See LICENSE.md.
#include "heldleave.hpp"

#include <windows.h>

#include <new>
#include <string>
#include <utility>

#include "LESDK/Headers.hpp"
#include "common/engine.hpp"
#include "core/base/log.hpp"
#include "core/base/objref.hpp"
#include "core/session/agree_box.hpp"
#include "core/session/way_out.hpp"
#include "core/ui/biosf.hpp"
#include "menukey.hpp"
#include "net.hpp"
#include "text.hpp"
#include "uilock.hpp"

using namespace mecoop;

namespace heldleave {
namespace {

constexpr int kYesText = 153362, kNoText = 153363;

constexpr uint32_t kEnter = 13, kEscape = 27;
uilock::Catch const kCatch{{"ABtn", "BBtn"}, {65, 66, kEnter, kEscape}};

wayout::Held g_in;
bool g_answered = false;
ObjRef<UBioSFHandler_MessageBox> g_handler;
ObjRef<UBioSFPanel> g_box;
uint32_t g_opener = 0;
bool g_keyHeld = false;
ULONGLONG g_openedMs = 0;
ObjRef<AWorldInfo> g_world;
bool g_holds = false;

void HoldWorld() {
    AWorldInfo* const world = g_world.Held();
    if (world && !world->bPlayersOnly) world->bPlayersOnly = 1, g_holds = true;
}
void LetGo() {
    AWorldInfo* const world = g_world.Held();
    if (std::exchange(g_holds, false) && world) world->bPlayersOnly = 0;
    g_world = {}, g_box = {};
}

UBioSFPanel* Panel() {
    UBioSFHandler_MessageBox* const h = g_handler.Held();
    UBioSFPanel* const p = h ? h->oPanel : nullptr;
    return p && flash::IsOpen(p) && !p->bToBeRemoved && p->m_DefaultHandler == h ? p : nullptr;
}

void Open(wayout::Held const& in, uint32_t key) {
    UBioSFManager* const m = flash::Manager();
    UMassEffectGuiManager* const gui = m && m->IsA(UMassEffectGuiManager::StaticClass()) ? static_cast<UMassEffectGuiManager*>(m) : nullptr;
    UMassEffectGuiManager_execCreateMessageBox_Parms made{};
    if (!gui || !CallFunction(gui, L"CreateMessageBox", &made, true) || !made.ReturnValue) return Log("way out: WARNING the game made no box");
    std::wstring const text = text::W(net::Hosting() ? text::Id::EndSessionAsk : text::Id::LeaveSessionAsk);
    UBioSFHandler_MessageBox_execDisplayMessageBoxEx_Parms show{};
    new (&show.sGamepadMessage) FString(text.c_str());
    new (&show.sPCMessage) FString(text.c_str());
    show.stParams.srAText = kYesText, show.stParams.srBText = kNoText;
    bool const ok = CallFunction(made.ReturnValue, L"DisplayMessageBoxEx", &show, true);
    show.sGamepadMessage.~FString(), show.sPCMessage.~FString();
    g_handler = made.ReturnValue, g_answered = false, g_in = in;
    g_openedMs = GetTickCount64(), g_keyHeld = menukey::Down(), g_opener = key;
    if (UBioSFPanel* const panel = ok ? Panel() : nullptr)
        return g_box = panel, g_world = LocalPlayerController()->WorldInfo, HoldWorld(), uilock::CatchOwn(panel, kCatch), Log("way out: our player is asked whether to leave the session");
    g_handler = {};
    Log("way out: WARNING its box didn't show");
}

void Close(char const* why) {
    UBioSFPanel* const panel = Panel();
    if (!panel) return;
    agree::boxes::EndCatch(panel, "the way out's question closes");
    UBioSFHandler_MessageBox_execHideMessageBox_Parms hide{};
    CallFunction(g_handler.Held(), L"HideMessageBox", &hide, true);
    g_handler = {};
    Log("way out: the question closed unanswered: %s", why);
}

void QuestionTick(wayout::Held const& held) {
    UBioSFPanel* const panel = Panel();
    if (g_answered) return;
    if (!wayout::Stays(g_in, held)) return Close("nobody holds us any more");
    uint8_t pick = 0;
    for (uilock::Kept const& k : uilock::ResolveHeld(panel)) {
        if (k.repeat) continue;
        if (g_keyHeld && k.key == g_opener) continue;
        if (k.element == "BBtn" || k.key == 66 || k.key == kEscape) pick = agree::kBoxB;
        else if (!pick) pick = agree::kBoxA;
    }
    if (!menukey::Down() || uilock::KeyUps(panel)) g_keyHeld = false;
    if (GetTickCount64() - g_openedMs < GetDoubleClickTime()) return;
    if (!pick || !agree::boxes::Press(panel, pick)) return;
    g_answered = true;
    bool const yes = pick == agree::kBoxA;
    Log("way out: our player says %s", yes ? "yes: the session ends for us" : "no");
    if (yes) net::LeaveWhileHeld();
}

}

bool Up() { return Panel() != nullptr; }
bool Stands() {
    UBioSFPanel* const p = g_box.Held();
    return p && flash::IsOpen(p) && !p->bToBeRemoved;
}
bool Holds() {
    if (Stands()) return HoldWorld(), true;
    LetGo();
    return false;
}
bool TakeHold() { return std::exchange(g_holds, false); }
bool Is(UBioSFPanel const* panel) { return panel && g_box.Is(panel); }
std::wstring Hint() {
    if (Up() || !wayout::Lasts(net::HeldNow().kind)) return {};
    return text::W(net::Hosting() ? text::Id::MenuToEnd : text::Id::MenuToLeave);
}

void FrameStart() {
    wayout::Held const held = net::HeldNow();
    menukey::Press const press = menukey::TakePress();
    if (!Holds()) g_handler = {};
    if (Up()) return QuestionTick(held);
    if (wayout::Lasts(held.kind) && (press.menu || (press.b && held.kind == wayout::Kind::Page))) Open(held, press.menu ? kEscape : 66);
}

void Uninstall() {
    Close("the module unloads");
    LetGo();
}

}
