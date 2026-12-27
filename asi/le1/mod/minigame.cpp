// Copyright © 2026 Konstantin Köppe and Dominik König (Mellow Fellows) and contributors (see CONTRIBUTORS)
// SPDX-License-Identifier: LicenseRef-MellowFellows-Noncommercial-1.0
// See LICENSE.md.
#include "minigame.hpp"

#include <windows.h>

#include <cmath>
#include <string>

#include "LESDK/Headers.hpp"
#include "common/engine.hpp"
#include "core/base/loader_guard.hpp"
#include "core/base/log.hpp"
#include "common/protocol.hpp"
#include "core/base/counters.hpp"
#include "core/ui/biosf.hpp"
#include "core/lockstep/lockstep.hpp"
#include "core/lockstep/recorder.hpp"

using namespace mecoop;

namespace minigame {

namespace {

constexpr uintptr_t kVtableRva = 0x1224140;
constexpr uintptr_t kShowSlot = 0x410, kShowRva = 0x9e8d80;
constexpr uintptr_t kMouseSlot = 0x2d0, kMouseRva = 0x1aa820;
using FlagFn = void (*)(UObject* handler, uint32_t flag);

constexpr int kToxinCure = 5;
constexpr char kLabel[] = "_root.modalMinigame.AButton.toxinBtnMC.textMC.textBox.text";
constexpr uint32_t kStartMixing = 163880, kFinishMixing = 178814;

struct Slot {
    uintptr_t offset, fnRva;
    void** slot = nullptr;
    FlagFn original = nullptr;
};
Slot g_show{kShowSlot, kShowRva}, g_mouse{kMouseSlot, kMouseRva};

struct Counts {
    unsigned shows = 0, refused = 0, labels = 0;
    unsigned showLines = 0, refusedLines = 0, labelLines = 0, neitherLines = 0;
} g_n;

struct RefText {
    uint32_t ref = 0;
    bool have = false;
    std::string text{};
};
RefText g_refs[2] = {{kStartMixing}, {kFinishMixing}};

std::string const& TextOf(uint32_t ref) {
    static std::string const none;
    for (RefText& r : g_refs) {
        if (r.ref != ref) continue;
        if (!r.have) {
            UClass* game = ABioSPGame::StaticClass();
            if (!game || !game->ClassDefaultObject) return none;
            ABioSPGame_execGetSimpleString_Parms parms;
            parms.StrRef = static_cast<int>(ref), parms.bParse = 0;
            bool const called = CallFunction(game->ClassDefaultObject, L"GetSimpleString", &parms, true);
            std::string text = called && parms.ReturnValue.Length() ? ToUtf8(std::wstring_view(parms.ReturnValue.Chars(), parms.ReturnValue.Length()))
                                                                     : std::string();
            parms.ReturnValue.~FString();
            if (text.empty()) return none;
            r.text = std::move(text), r.have = true;
        }
        return r.text;
    }
    return none;
}

bool g_watch = false;
std::string g_watched;

uintptr_t Base() {
    return reinterpret_cast<uintptr_t>(GetModuleHandleW(nullptr));
}

bool WriteSlot(void** slot, void* fn) {
    DWORD old;
    if (!VirtualProtect(slot, sizeof(void*), PAGE_READWRITE, &old)) return false;
    *slot = fn;
    VirtualProtect(slot, sizeof(void*), old, &old);
    return true;
}

bool WatchOnly() {
    return lockstep::Driven();
}

int LayoutOf(UObject* handler) {
    return handler ? static_cast<UBioSFHandler_DesignerUI*>(handler)->m_nLayout : 0;
}

void ShowHook(UObject* handler, uint32_t shown) {
    loaderguard::Frame frame;
    if (!shown || !WatchOnly()) return g_show.original(handler, shown);
    g_mouse.original(handler, 0);
    g_show.original(handler, 0);
    ++g_n.shows;
    counters::Add("minigame: a layout shown watch-only");
    if (g_n.showLines++ < 20)
        Log("minigame: our designer panel's layout %d shown watch-only (its input off, no cursor of ours): the host plays it, our replay draws it",
            LayoutOf(handler));
}

void MouseHook(UObject* handler, uint32_t shown) {
    loaderguard::Frame frame;
    if (!shown || !WatchOnly()) return g_mouse.original(handler, shown);
    g_mouse.original(handler, 0);
    ++g_n.refused;
    counters::Add("minigame: our cursor over our designer panel refused");
    if (g_n.refusedLines++ < 20) Log("minigame: our designer panel's cursor refused (the host plays it; layout %d)", LayoutOf(handler));
}

bool InstallSlot(Slot& s, void* hook, char const* what) {
    if (s.slot) return true;
    auto** slot = reinterpret_cast<void**>(Base() + kVtableRva + s.offset);
    if (reinterpret_cast<uintptr_t>(*slot) != Base() + s.fnRva)
        return Log("minigame: WARNING the designer handler's %s slot (+0x%llx) holds rva 0x%llx, not the supported build's 0x%llx (another module's "
                   "wrap?): not wrapped",
                   what, static_cast<unsigned long long>(s.offset), static_cast<unsigned long long>(reinterpret_cast<uintptr_t>(*slot) - Base()),
                   static_cast<unsigned long long>(s.fnRva)),
               false;
    s.original = reinterpret_cast<FlagFn>(*slot);
    if (!WriteSlot(slot, hook)) return Log("minigame: WARNING the designer handler's %s slot couldn't be written", what), false;
    s.slot = slot;
    return true;
}

void UninstallSlot(Slot& s, void* hook, char const* what) {
    if (!s.slot) return;
    if (*s.slot == hook) WriteSlot(s.slot, reinterpret_cast<void*>(s.original));
    else Log("minigame: WARNING the designer handler's %s slot holds another wrap than ours at our unwrap: left as it is", what);
    s.slot = nullptr;
}

UBioSFHandler_DesignerUI* Handler() {
    UBioSFManager* manager = flash::Manager();
    if (!manager || !manager->IsA(UMassEffectGuiManager::StaticClass())) return nullptr;
    return static_cast<UMassEffectGuiManager*>(manager)->m_oDUIHandler;
}

UBioSFPanel* PanelOf(UBioSFHandler_DesignerUI* h) {
    UBioSFPanel* panel = h ? h->oPanel : nullptr;
    return panel && flash::IsOpen(panel) ? panel : nullptr;
}

struct Look {
    bool panel = false, shown = false, input = false, cursor = false;
    int frame = 0, layout = 0, passive = -1, modal = -1;
    std::string label;
};

Look Read() {
    Look v;
    UBioSFHandler_DesignerUI* h = Handler();
    UBioSFPanel* panel = PanelOf(h);
    if (!panel) return v;
    v.panel = true, v.shown = panel->IsVisible, v.input = !panel->bInputDisabled, v.cursor = panel->bMouseVisible, v.layout = h->m_nLayout;
    flash::Movie const movie = flash::Movie::Of(panel);
    v.frame = static_cast<int>(movie.Number("_root._currentframe", 0));
    if (h->lstElementStatus[3].bVisible) v.passive = static_cast<int>(movie.Number("_root.minigameBar.MaskBar._currentframe", 0)) - 1;
    if (h->lstElementStatus[6].bVisible) v.modal = static_cast<int>(movie.Number("_root.modalMinigame.minigameBar.MaskBar._currentframe", 0)) - 1;
    if (v.layout == kToxinCure) v.label = movie.Text(kLabel);
    return v;
}

std::string Describe(Look const& v) {
    if (!v.panel) return "no designer panel";
    char text[256];
    snprintf(text, sizeof text, "%s, frame %d, layout %d, input %s, cursor %s, the bars %d and %d", v.shown ? "shown" : "hidden", v.frame, v.layout,
             v.input ? "on" : "off", v.cursor ? "shown" : "hidden", v.passive, v.modal);
    return std::string(text) + (v.layout == kToxinCure ? ", the label \"" + v.label + "\"" : "");
}

}

bool Install() {
    if (!loaderguard::Available())
        return Log("minigame: WARNING the loader has no MECoopLoaderEnter/Leave (older loader): the designer handler's slots not wrapped"), false;
    if (!UBioSFHandler_DesignerUI::StaticClass() || !UMassEffectGuiManager::StaticClass())
        return Log("minigame: WARNING the designer handler's classes aren't found: not wrapped"), false;
    if (!InstallSlot(g_show, reinterpret_cast<void*>(&ShowHook), "layout show")) return false;
    if (!InstallSlot(g_mouse, reinterpret_cast<void*>(&MouseHook), "SetMouseShown")) return UninstallSlot(g_show, reinterpret_cast<void*>(&ShowHook), "layout show"), false;
    Log("minigame: the designer handler's layout show (+0x410) and SetMouseShown (+0x2d0) wrapped (its vtable at rva 0x%llx)",
        static_cast<unsigned long long>(kVtableRva));
    return true;
}

void Uninstall() {
    UninstallSlot(g_mouse, reinterpret_cast<void*>(&MouseHook), "SetMouseShown");
    UninstallSlot(g_show, reinterpret_cast<void*>(&ShowHook), "layout show");
}

UBioSFPanel* HostPanel(HostView* out) {
    *out = {};
    UBioSFHandler_DesignerUI* h = Handler();
    UBioSFPanel* panel = PanelOf(h);
    if (!panel || !panel->IsVisible || panel->bInputDisabled) return nullptr;
    out->layout = static_cast<uint8_t>(h->m_nLayout < 0 || h->m_nLayout > 255 ? 0 : h->m_nLayout);
    if (h->m_nLayout == kToxinCure) {
        std::string const label = flash::Movie::Of(panel).Text(kLabel);
        for (uint32_t ref : {kStartMixing, kFinishMixing})
            if (!label.empty() && label == TextOf(ref)) out->labelRef = ref;
        if (!out->labelRef && !label.empty()) {
            counters::Add("minigame: our cure's label shows neither of its texts", {}, "\"%s\"", label.c_str());
            if (g_n.neitherLines++ < 5) Log("minigame: our cure's label \"%s\" is neither of its texts: none goes to player 2", label.c_str());
        }
    }
    return panel;
}

UBioSFPanel* OurPanel() {
    return PanelOf(Handler());
}

void FollowLabel(uint8_t hostLayout, uint32_t hostLabelRef) {
    if (hostLayout != kToxinCure || !hostLabelRef) return;
    UBioSFHandler_DesignerUI* h = Handler();
    UBioSFPanel* panel = PanelOf(h);
    if (!panel || h->m_nLayout != kToxinCure) return;
    std::string const& want = TextOf(hostLabelRef);
    if (want.empty()) return;
    flash::Movie const movie = flash::Movie::Of(panel);
    std::string const ours = movie.Text(kLabel);
    if (ours == want) return;
    movie.Set(kLabel, flash::Value(want.c_str()));
    ++g_n.labels;
    counters::Add("minigame: our cure's label set to the host's", {}, "%u \"%s\" (ours was \"%s\")", hostLabelRef, want.c_str(), ours.c_str());
    if (g_n.labelLines++ < 20) Log("minigame: our cure's label set to the host's %u, \"%s\" here (ours was \"%s\")", hostLabelRef, want.c_str(), ours.c_str());
}

void FrameStart() {
    if (!g_watch) return;
    std::string const now = Describe(Read());
    if (now == g_watched) return;
    g_watched = now;
    uint32_t world = 0, pass = 0;
    bool inPass = false;
    uint8_t hostWorld = 0;
    if (lockstep::Driven()) {
        if (lockstep::ReplayedPass(&hostWorld, &pass)) world = hostWorld;
    } else {
        rec::Position(&world, &pass, &inPass);
        world &= 0xFF;
    }
    Log("minigame: watch: our %s after pass %u (world %u)", now.c_str(), pass, world);
}

void Command(std::string const& arg) {
    if (arg == "watch on" || arg == "watch off") {
        g_watch = arg == "watch on", g_watched.clear();
        return Log("minigame: watch %s", g_watch ? "on: a line at each frame start that finds our designer panel changed" : "off");
    }
    if (!arg.empty() && arg != "status") return Log("usage: minigame [status] | minigame watch on|off");
    Log("minigame: our %s; watch-only %s; shows watch-only %u, cursors refused %u, labels set to the host's %u; the slots %s", Describe(Read()).c_str(),
        WatchOnly() ? "(our world runs the host's passes)" : "no (the game's own)", g_n.shows, g_n.refused, g_n.labels,
        g_show.slot && g_mouse.slot ? "wrapped" : "not wrapped");
}

}
