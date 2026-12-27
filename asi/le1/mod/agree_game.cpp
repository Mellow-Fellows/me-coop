// Copyright © 2026 Konstantin Köppe and Dominik König (Mellow Fellows) and contributors (see CONTRIBUTORS)
// SPDX-License-Identifier: LicenseRef-MellowFellows-Noncommercial-1.0
// See LICENSE.md.
#include <functional>
#include <string>

#include "LESDK/Headers.hpp"
#include "agree.hpp"
#include "common/engine.hpp"
#include "conversation.hpp"
#include "core/base/log.hpp"
#include "core/base/reflect.hpp"
#include "core/lockstep/lockstep.hpp"
#include "core/session/agree_game.hpp"
#include "core/ui/biosf.hpp"
#include "core/ui/padicon.hpp"
#include "core/ui/text.hpp"
#include "menusound.hpp"
#include "mirror.hpp"
#include "net.hpp"
#include "pointing.hpp"

using namespace mecoop;

namespace agree {

namespace {

UFunction* g_skipExec = nullptr;

int Category(UBioConversation* c, int reply) {
    UBioConversation_execGetReplyCategory_Parms p{};
    p.nIndex = reply;
    CallFunction(c, L"GetReplyCategory", &p, true);
    return p.ReturnValue;
}

}

bool Install() {
    UObject* exec = EngineFindObject("SFXGame.BioSFHandler_Conversation.SkipConversation");
    if (!exec || !exec->IsA(UFunction::StaticClass())) return Log("agree: WARNING BioSFHandler_Conversation.SkipConversation not found"), false;
    g_skipExec = static_cast<UFunction*>(exec);
    return InstallTalk();
}

bool ScriptOverride(UObject*, FFrame* stack, void*) {
    if (!stack || stack->Node != g_skipExec || !g_skipExec) return false;
    return CatchSkip();
}

namespace game {

bool HostWithPartner() {
    return net::HostWithPartner();
}

bool PlayerIn(int slot) {
    return net::PlayerInOurWorld(slot) || (mirror::Leading() && mirror::PlayerFollows(slot));
}

uint32_t EnteredTag(int slot) {
    return net::PlayerEnteredTag(slot);
}

bool ResyncHeld(int slot) {
    return net::PlayerResyncHeld(slot);
}

bool Follows() {
    return lockstep::Driven() || (mirror::Following() && !mirror::GaveUp());
}

bool OtherPlayerIn(int slot) {
    return (mirror::Following() && !mirror::GaveUp()) || net::SlotInHostWorld(slot);
}

std::wstring PlayerName(int slot) {
    return net::SlotName(slot);
}

bool Send(proto::Agree const& m) {
    return net::SendAgree(m);
}

void Send(proto::AgreeState const& m) {
    net::SendAgreeState(m);
}

UBioSFHandler_Conversation* WheelHandler() {
    return conversation::WheelHandler();
}

int ReplyAt(UBioSFHandler_Conversation* h, UBioConversation* c, uint8_t location) {
    if (location >= 6) return kNoReply;
    if (h->m_bDisplayInvestigateSubMenu) {
        UBioSFHandler_Conversation_execGetInvestigateReplyFromWheelLocation_Parms p{};
        p.oConversation = c, p.nWheelLocation = location;
        CallFunction(h, L"GetInvestigateReplyFromWheelLocation", &p, true);
        return p.ReturnValue < 0 ? kNoReply : p.ReturnValue;
    }
    int const category = h->m_aReplyLocations[location];
    int const replies = static_cast<int>(c->m_lstCurrentReplyIndices.Count());
    for (int i = 0; i < replies; ++i)
        if (Category(c, i) == category) return i;
    return 0;
}

void HostMenu(bool open, bool redraw) {
    conversation::HostMenu(open, redraw);
}

void WheelDue() {}
bool WheelOverdue(unsigned frames) {
    return frames >= 2;
}

std::wstring SkipKey() {
    return padicon::Pad(wheellook::game::Panel()) ? padicon::Marker(padicon::Button::X) : text::W(text::Id::KeySkipLine);
}

bool RepliesMayCome() { return true; }

bool PlayerArrow(int slot, wheellook::Arrow* arrow) {
    return pointing::PartnerWheel(slot, arrow);
}

bool HostArrow(wheellook::Arrow* arrow) {
    return conversation::HostArrowNow(arrow);
}

bool OtherArrow(wheellook::Arrow* arrow, uint32_t* rgb) {
    return pointing::OtherPlayerWheel(arrow, rgb);
}

void PlayPress(char const* sound) {
    menusound::PlayPress(sound);
}

void RunAgreed(char const* pressSound, std::function<void()> const& run) {
    menusound::RunScope scope(pressSound);
    run();
}

}
}

UBioSFPanel* wheellook::game::Panel() {
    return flash::FindPanel("Conversation");
}
