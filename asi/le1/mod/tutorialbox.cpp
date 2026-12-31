// Copyright © 2026 Konstantin Köppe and Dominik König (Mellow Fellows) and contributors (see CONTRIBUTORS)
// SPDX-License-Identifier: LicenseRef-MellowFellows-Noncommercial-1.0
// See LICENSE.md.
#include "tutorialbox.hpp"

#include <algorithm>
#include <cstring>
#include <utility>
#include <vector>

#include "LESDK/Headers.hpp"
#include "agree.hpp"
#include "common/engine.hpp"
#include "core/base/counters.hpp"
#include "core/base/log.hpp"
#include "core/base/makename.hpp"
#include "core/base/objref.hpp"
#include "core/base/reflect.hpp"
#include "core/lockstep/lockstep.hpp"
#include "core/ui/biosf.hpp"
#include "loot.hpp"
#include "msgbox.hpp"
#include "net.hpp"
#include "recorder_items.hpp"
#include "screens.hpp"
#include "uilock.hpp"

using namespace mecoop;
namespace R = mecoop::record;

namespace tutorialbox {

namespace {

constexpr int kModal = 2;
constexpr size_t kMaxLines = 100;

UFunction* g_dismissed = nullptr;
unsigned g_lines = 0;

std::vector<std::string> g_shown, g_opened;
struct Host {
    ObjRef<UBioSFPanel> panel;
    proto::AgreeBox key;
    uint32_t opener = 0;
    bool answered = false;
} g_host;
ObjRef<UBioSFPanel> g_alone;

struct Copy {
    ObjRef<UBioSFPanel> panel;
    ObjRef<UBioSFHandler_MessageBox> handler;
    proto::AgreeBox key;
} g_copy;
struct Unit {
    uint8_t world = 0;
    uint32_t pass = 0, opener = 0;
    kismetbox::Copy state = kismetbox::Copy::None;
} g_unit;

ABioWorldInfo* World() {
    APlayerController* pc = LocalPlayerController();
    AWorldInfo* w = pc ? pc->WorldInfo : nullptr;
    return w && w->IsA(ABioWorldInfo::StaticClass()) ? static_cast<ABioWorldInfo*>(w) : nullptr;
}

bool Row(std::string const& name, char const* column, int* value) {
    ABioWorldInfo* w = World();
    if (!w || !w->oTutorials2DA || name.empty()) return false;
    UBio2DA_execGetIntEntryNN_Parms p{};
    p.sRow = MakeName(name), p.sColumn = MakeName(column);
    if (!CallFunction(w->oTutorials2DA, L"GetIntEntryNN", &p, true) || !p.ReturnValue) return false;
    *value = p.nEntry;
    return true;
}

bool Up(UBioSFPanel* panel) {
    if (!panel || panel->bToBeRemoved) return false;
    std::vector<UBioSFPanel*> const up = flash::Panels("MessageBox");
    return std::find(up.begin(), up.end(), panel) != up.end();
}

bool FindTutorial(msgbox::Box* box) {
    ABioWorldInfo* w = World();
    return w && msgbox::FindTop([w](UObject* object, char const* function) { return object == w && strcmp(function, "TutorialDismissed") == 0; }, box);
}

std::string OpenedName() {
    if (!g_opened.empty()) {
        std::string name = std::move(g_opened.front());
        g_opened.erase(g_opened.begin());
        return name;
    }
    ABioWorldInfo* w = World();
    char const* const next = w ? w->__TutorialCompletionCallback__Delegate.FunctionName.GetName() : nullptr;
    if (next && strcmp(next, "CallbackShowAdditonalTutorial") == 0) return "METR_DoorMiniGame1";
    if (next && strcmp(next, "CallbackSkillGame") == 0) return "METR_DoorMiniGame2_PC";
    return {};
}

rec::ItemPlace Record(R::MenuCall call, uint8_t button, std::string const& name, uint32_t opener) {
    R::ScreenCommand item;
    item.screen = R::Screen::CharacterRecord, item.call = call, item.command = button, item.opener = opener;
    if (!name.empty()) item.arguments = {name};
    return rec::OnScreenCommand(item);
}

void HostFrameStart() {
    for (std::string& name : g_shown) {
        int location = 0;
        if (Row(name, "Location", &location) && location == kModal) g_opened.push_back(std::move(name));
    }
    g_shown.clear();
    if (UBioSFPanel* ours = g_host.panel.Kept() ? g_host.panel.Held() : nullptr; g_host.panel.Kept() && !Up(ours)) {
        uint32_t world = 0, gap = 0, items = 0;
        if (!g_host.answered && rec::RecordPlace(&world, &gap, &items) && world == g_host.key.kismetWorld) {
            Log("tutorialbox: WARNING our tutorial's box went with no answer: the players' copies close with it");
            Record(R::MenuCall::TutorialAnswer, msgbox::kNoAnswer, {}, 0);
        }
        g_host = {};
    }
    if (g_host.panel.Kept()) return;
    msgbox::Box box;
    if (!FindTutorial(&box)) {
        if (!g_opened.empty() && !msgbox::AnyUp()) {
            Log("tutorialbox: WARNING the tutorial %s opened no box here", g_opened.front().c_str());
            g_opened.clear();
        }
        return;
    }
    if (box.panel == kismetbox::HostNotedBox() || g_alone.Is(box.panel)) return;
    uint32_t world = 0, gap = 0, items = 0;
    if (!net::HostWithPartner() || !rec::RecordPlace(&world, &gap, &items)) {
        g_opened.clear();
        g_alone = box.panel;
        return;
    }
    std::string const name = OpenedName();
    if (name.empty()) return void(g_alone = box.panel);
    bool const menu = screens::HostMenuOn();
    if (!menu) loot::HostTutorialBox();
    uint32_t const opener = menu ? 0 : screens::NextOpener(world);
    rec::ItemPlace const place = Record(R::MenuCall::TutorialBox, 0, name, opener);
    if (!place.recorded) return void(g_alone = box.panel);
    g_host.panel = box.panel, g_host.opener = opener, g_host.answered = false;
    g_host.key = {proto::AgreeBoxKind::ScreenTutorial, static_cast<uint8_t>(place.world), place.gap, place.index};
    counters::Add("tutorialbox: host box", name, "gap %u of world %u, %s", place.gap, place.world, menu ? "over our followed menu" : "a paused unit of its own");
    if (g_lines++ < kMaxLines)
        Log("tutorialbox: our tutorial %s is up (%s): its item %u in gap %u of world %u, every player confirms it", name.c_str(),
            menu ? "over our followed menu" : "a paused unit of its own", place.index, place.gap, place.world);
}

void CopyGone(kismetbox::Copy state) {
    g_copy = {};
    if (g_unit.state == kismetbox::Copy::Held) g_unit.state = state;
}

void PlayerFrameStart() {
    if (!g_copy.panel.Kept() || uilock::IsShared(g_copy.panel.Held())) return;
    uilock::End end{};
    if (!uilock::TakeEnd(g_copy.panel.Raw(), &end)) {
        Log("tutorialbox: WARNING our tutorial box's mark ended with no end kept (a read our frame starts missed): our copy reset");
    } else if (end == uilock::End::Unowned) {
        Log("tutorialbox: WARNING our tutorial box went with no decision of the host's (%s): a divergence", msgbox::BoxesText().c_str());
        agree::BoxMissing(g_copy.key, "our tutorial box went with no decision of the host's");
        net::Diverged("a player's copy of the host's tutorial box went with no decision of the host's");
    } else {
        Log("tutorialbox: our tutorial box went: %s", uilock::EndName(end));
    }
    CopyGone(kismetbox::Copy::Closed);
}

char const* Open(R::ScreenCommand const& item) {
    ABioWorldInfo* w = World();
    int text = 0;
    if (!w || item.arguments.size() != 1 || !Row(item.arguments[0], "StringRef", &text) || text <= 0) return "our game has no text for the host's tutorial";
    bool const paused = w->bPlayersOnly;
    ABioWorldInfo_execShowTutorialMessageBox_Parms p{};
    p.nmCallbackFunction = MakeName(""), p.srTutorial = text;
    if (!CallFunction(w, L"ShowTutorialMessageBox", &p, true)) return "ShowTutorialMessageBox isn't there";
    msgbox::Box box;
    if (!FindTutorial(&box)) return "our copy of the host's tutorial box didn't come up";
    if (paused && w->m_bPausedByFocusLoss && item.opener && !lockstep::PlayersOnlyByReplay()) w->m_bGameWasPaused = 0, w->m_bPausedByFocusLoss = 0;
    g_copy.panel = box.panel, g_copy.handler = box.handler;
    uilock::MarkShared(box.panel, agree::BoxCatch());
    return nullptr;
}

}

bool Install() {
    g_dismissed = UObject::FindObject<UFunction>(L"Function SFXGame.BioWorldInfo.TutorialDismissed");
    return g_dismissed != nullptr;
}

std::string NameOf(FFrame* stack) {
    if (lockstep::Driven() || !stack) return {};
    SFXName name{};
    if (stack->Code) {
        auto* const code = stack->Code;
        stack->Step(stack->Object, &name);
        stack->Code = code;
    } else if (stack->Locals) {
        name = reinterpret_cast<ABioWorldInfo_execShowTutorial_Parms const*>(stack->Locals)->nmTutorial;
    }
    char const* const text = name.GetName();
    return text ? text : "";
}

void HostShown(std::string const& name, bool shown) {
    if (!shown || name.empty() || lockstep::Driven() || rec::CurrentUnit()) return;
    g_shown.push_back(name);
}

void FrameStart() {
    if (lockstep::Driven()) {
        g_host = {}, g_shown.clear(), g_opened.clear(), g_alone = nullptr;
        PlayerFrameStart();
    } else {
        g_copy = {}, g_unit = {};
        HostFrameStart();
    }
}

void OnProcessEvent(UObject* self, UFunction* function, void* parms) {
    if (!function || function != g_dismissed || !self || !parms) return;
    bool const a = static_cast<ABioWorldInfo_execTutorialDismissed_Parms const*>(parms)->bAButtonPressed != 0;
    if (!lockstep::Driven()) {
        if (!g_host.panel.Kept() || g_host.answered) return;
        g_host.answered = true;
        agree::OnHostBoxAnswer(g_host.key, a);
        Record(R::MenuCall::TutorialAnswer, a ? msgbox::kA : msgbox::kB, {}, 0);
        return;
    }
    if (screens::Applying() || !g_copy.panel.Kept()) return;
    Log("tutorialbox: WARNING our own answer to our copy of the host's tutorial box (a press past its input catch): a divergence");
    agree::BoxMissing(g_copy.key, "our own answer to our copy of the host's tutorial box");
    net::Diverged("a player's own answer to its copy of the host's tutorial box");
    CopyGone(kismetbox::Copy::Closed);
}

bool HostUp() {
    return !lockstep::Driven() && g_host.panel.Kept() && !g_host.answered;
}

bool HostPausedUnit(uint8_t* world, uint32_t* pass, uint32_t* opener) {
    if (!HostUp() || !g_host.opener) return false;
    *world = g_host.key.kismetWorld, *pass = g_host.key.gap - 1, *opener = g_host.opener;
    return true;
}

void OnHostItem(R::ScreenCommand const& item, uint8_t world, uint32_t gap, uint32_t index) {
    if (item.call == R::MenuCall::TutorialBox) {
        g_copy = {};
        g_copy.key = {proto::AgreeBoxKind::ScreenTutorial, world, gap, index};
        char const* const why = Open(item);
        if (item.opener) g_unit = {world, gap - 1, item.opener, why ? kismetbox::Copy::Missing : kismetbox::Copy::Held};
        std::string const name = item.arguments.empty() ? "?" : item.arguments[0];
        if (why) {
            Log("tutorialbox: WARNING the host's tutorial %s at gap %u: %s (%s): a divergence", name.c_str(), gap, why, msgbox::BoxesText().c_str());
            agree::BoxMissing(g_copy.key, why);
            net::Diverged("the host's tutorial box didn't open here");
            g_copy = {};
            return;
        }
        counters::Add("tutorialbox: our copy", name, "gap %u of world %u", gap, world);
        if (g_lines++ < kMaxLines) Log("tutorialbox: the host's tutorial %s at gap %u: our copy up, every player confirms it", name.c_str(), gap);
        return;
    }
    UBioSFHandler_MessageBox* const handler = CopyUp() ? g_copy.handler.Held() : nullptr;
    if (!handler) {
        Log("tutorialbox: WARNING the host answered its tutorial box at gap %u with no copy of ours up (%s): a divergence", gap, msgbox::BoxesText().c_str());
        net::Diverged("the host answered its tutorial box with no copy of ours up");
        return;
    }
    UBioSFPanel* const panel = g_copy.panel.Held();
    CopyGone(kismetbox::Copy::Closed);
    msgbox::Press(handler, item.command == msgbox::kB ? msgbox::kB : msgbox::kA);
    counters::Add("tutorialbox: our copy closed by the host's answer", "", "gap %u", gap);
    if (g_lines++ < kMaxLines) Log("tutorialbox: the host's answer at gap %u: our copy %s", gap, Up(panel) ? "WARNING still up" : "closed");
}

bool CopyUp() {
    return lockstep::Driven() && g_copy.panel.Kept() && uilock::IsShared(g_copy.panel.Held());
}

kismetbox::Copy CopyOf(uint8_t world, uint32_t pass, uint32_t opener) {
    return g_unit.opener && g_unit.opener == opener && g_unit.world == world && g_unit.pass == pass ? g_unit.state : kismetbox::Copy::None;
}

void CopyMissing(char const* why) {
    if (CopyUp()) agree::BoxMissing(g_copy.key, why);
}

void CloseCopy(char const* why) {
    UBioSFHandler_MessageBox* const handler = CopyUp() ? g_copy.handler.Held() : nullptr;
    CopyGone(kismetbox::Copy::Closed);
    if (!handler) return;
    msgbox::Press(handler, msgbox::kA);
    Log("tutorialbox: our copy of the host's tutorial box closed by our own closer: %s", why);
}

bool HostBox(proto::AgreeBox* key, UBioSFPanel** panel, proto::AgreeBoxRule* rule) {
    UBioSFPanel* const p = HostUp() ? g_host.panel.Held() : nullptr;
    if (!Up(p)) return false;
    *key = g_host.key, *panel = p, *rule = proto::AgreeBoxRule::Ready;
    return true;
}

bool ClientBox(proto::AgreeBox* key, UBioSFPanel** panel, proto::AgreeBoxRule* rule) {
    if (!CopyUp()) return false;
    *key = g_copy.key, *panel = g_copy.panel.Held(), *rule = proto::AgreeBoxRule::Ready;
    return true;
}

void NewSession() {
    g_lines = 0;
}

}
