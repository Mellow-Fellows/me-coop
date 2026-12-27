// Copyright © 2026 Konstantin Köppe and Dominik König (Mellow Fellows) and contributors (see CONTRIBUTORS)
// SPDX-License-Identifier: LicenseRef-MellowFellows-Noncommercial-1.0
// See LICENSE.md.
#include "focus.hpp"

#include <windows.h>

#include <cstdint>
#include <cstring>
#include <string>
#include <utility>
#include <vector>

#include "LESDK/Headers.hpp"
#include "common/engine.hpp"
#include "core/base/loader_guard.hpp"
#include "core/base/log.hpp"
#include "core/base/reflect.hpp"
#include "core/ui/biosf.hpp"
#include "core/lockstep/lockstep.hpp"
#include "heldleave.hpp"
#include "screens.hpp"
#include "uilock.hpp"

using namespace mecoop;

namespace focus {

namespace {

constexpr uintptr_t kTickSlotRvas[] = {0xfd8828, 0x132ad10};
constexpr uintptr_t kTickRva = 0x193bc0;
using TickFn = void (*)(UObject* manager, float delta);
constexpr uintptr_t kIsPausedRva = 0x414660;
using IsPausedFn = uint32_t (*)(UWorld* world);
constexpr uintptr_t kGfxEngineRva = 0x1799458;
constexpr uint32_t kVisible = 0x4, kInputThisFrame = 0x40, kInputDisabled = 0x80, kDirectInput = 0x2000, kMouseVisible = 0x10000, kGamepad = 0x20000;
constexpr size_t kFlags = 0x16C, kResource = 0x98;
constexpr uint8_t kLeftPress = 0x32, kLeftRelease = 0x34;

constexpr unsigned kMostLines = 4000;
constexpr unsigned kMostWatchLines = 80;

uintptr_t Base() {
    return reinterpret_cast<uintptr_t>(GetModuleHandleW(nullptr));
}

template <class T>
T At(void const* p, size_t offset) {
    T v{};
    memcpy(&v, static_cast<uint8_t const*>(p) + offset, sizeof v);
    return v;
}

TickFn g_tick = nullptr;
std::vector<void**> g_slots;
UFunction* g_update[2] = {};
UFunction* g_guiKey = nullptr;
UClass* g_movieClass = nullptr;

UObject* g_ticking = nullptr;
bool g_sawUpdate = false;
unsigned g_drawn = 0, g_focusTicks = 0;
unsigned g_guiKeys[3] = {};
bool g_watching = false;
unsigned g_lines = 0;

bool SessionLine() {
    if (g_lines > kMostLines) return false;
    if (g_lines++ < kMostLines) return true;
    Log("focus: the session's budget of %u diagnostic lines is reached: no more focus lines (WARNINGs still) until the next session", kMostLines);
    return false;
}

struct Seen {
    UBioSFPanel* panel = nullptr;
    char const* tag = nullptr;
    uint32_t flags = 0;
    int z = 0;
    bool resource = false;
    bool ours = false;
};
struct TickSeen {
    unsigned tick = 0;
    UBioSFPanel* focus = nullptr;
    std::vector<Seen> panels;
} g_seen;

int ZOf(UBioSFPanel const* p) {
    UObject* ref = p ? p->MovieRef : nullptr;
    return ref && g_movieClass && ref->IsA(g_movieClass) ? static_cast<UGFxMovie*>(ref)->nZOrder : -1;
}

uint32_t FlagsOf(UBioSFPanel const* p) {
    return At<uint32_t>(p, kFlags);
}

bool ResourceOf(UBioSFPanel const* p) {
    return At<void*>(p, kResource) != nullptr;
}

char const* TagText(UBioSFPanel const* p) {
    char const* t = p ? p->nmTag.GetName() : nullptr;
    return t ? t : "?";
}

struct Watch {
    uint32_t serial = 0;
    UBioSFPanel* panel = nullptr;
    std::string tag;
    ULONGLONG started = 0;
    unsigned drawnAt = 0, focusAt = 0;
    unsigned keysAt[3] = {};
    unsigned evaluated = 0;
    bool checked = false;
    bool warned = false;
    unsigned focused = 0, oursAbove = 0;
    unsigned present = 0, presentFocus = 0;
    bool pressedEver = false;
    std::string last;
    ULONGLONG lastLine = 0;
    unsigned lines = 0;
};
std::vector<Watch> g_watches;

void Look(UBioSFManager* manager) {
    g_seen.tick = g_focusTicks, g_seen.focus = manager->m_FocusPanel;
    g_seen.panels.clear();
    for (unsigned i = 0; i < manager->m_lstPanels.Count() && i < 64; ++i) {
        UBioSFPanel* p = manager->m_lstPanels.GetData()[i];
        if (!p) continue;
        g_seen.panels.push_back({p, TagText(p), FlagsOf(p), ZOf(p), ResourceOf(p), uilock::IsMarked(p) || heldleave::Is(p)});
    }
}

void TickHook(UObject* manager, float delta) {
    loaderguard::Frame frame;
    UObject* const outer = std::exchange(g_ticking, manager);
    bool const outerSaw = std::exchange(g_sawUpdate, false);
    g_tick(manager, delta);
    bool const focusStep = g_sawUpdate;
    g_ticking = outer, g_sawUpdate = outerSaw;
    ++g_drawn;
    if (focusStep) ++g_focusTicks;
    if (!g_watching || manager != flash::Manager()) return;
    auto* m = static_cast<UBioSFManager*>(manager);
    for (Watch& w : g_watches)
        for (unsigned i = 0; i < m->m_lstPanels.Count(); ++i)
            if (m->m_lstPanels.GetData()[i] == w.panel) {
                ++w.present, w.presentFocus += focusStep;
                break;
            }
    if (focusStep) Look(m);
}

bool WriteSlot(void** slot, void* fn) {
    DWORD old;
    if (!VirtualProtect(slot, sizeof(void*), PAGE_READWRITE, &old)) return false;
    *slot = fn;
    VirtualProtect(slot, sizeof(void*), old, &old);
    return true;
}

std::string PanelText(char const* tag, int z, uint32_t flags, bool resource, bool marked) {
    char buf[200];
    snprintf(buf, sizeof buf, "%s (z %d, visible %u, input %u, disabled %u, resource %u%s)", tag, z, (flags & kVisible) ? 1u : 0u,
             (flags & kInputThisFrame) ? 1u : 0u, (flags & kInputDisabled) ? 1u : 0u, resource ? 1u : 0u, marked ? ", ours" : "");
    return buf;
}

std::string Gate(Watch& w, TickSeen const& seen, bool* later) {
    int copy = -1, focus = -1;
    for (size_t i = 0; i < seen.panels.size(); ++i) {
        if (seen.panels[i].panel == w.panel) copy = static_cast<int>(i);
        if (seen.panels[i].panel == seen.focus) focus = static_cast<int>(i);
    }
    *later = w.checked;
    if (copy < 0) return {};
    Seen const& c = seen.panels[static_cast<size_t>(copy)];
    if (seen.focus == w.panel && (c.flags & kInputThisFrame)) return w.checked = true, ++w.focused, std::string();
    if (focus > copy && (seen.panels[static_cast<size_t>(focus)].ours || uilock::IsMarked(seen.focus) || screens::InOwnPage()))
        return w.checked = true, ++w.oursAbove, std::string();
    w.checked = true;
    bool const eligible = (c.flags & kVisible) && !(c.flags & kInputDisabled) && c.resource;
    if (*later && !eligible) return {};
    if (!(c.flags & kVisible)) return "the copy is hidden (IsVisible off)";
    if (c.flags & kInputDisabled) return "the copy's input is off (bInputDisabled)";
    if (!c.resource) return "the copy's movie resource (+0x98) is empty, which the focus step skips";
    if (seen.focus == w.panel) return "the copy holds the focus without its input bit (bHandleInputThisFrame)";
    if (focus >= 0) {
        Seen const& f = seen.panels[static_cast<size_t>(focus)];
        return std::string("another panel holds the focus: ") + PanelText(f.tag, f.z, f.flags, f.resource, f.ours || uilock::IsMarked(f.panel)) +
               (focus > copy ? ", above the copy" : ", below the copy");
    }
    return seen.focus ? "a panel outside the GUI manager's list holds the focus" : "no panel holds the focus";
}

std::string MovieName(UBioSFManager* manager, UObject* movie) {
    for (unsigned i = 0; manager && i < manager->m_lstPanels.Count(); ++i)
        if (UBioSFPanel* p = manager->m_lstPanels.GetData()[i]; p && p->MovieRef == movie) return TagText(p);
    return movie ? "a movie of no panel" : "none";
}

void GfxState(UBioSFManager* manager, std::string* focusMovie, std::string* capturing) {
    void* engine = *reinterpret_cast<void**>(Base() + kGfxEngineRva);
    if (!engine) return void(*focusMovie = "no GFx engine");
    void* focus = At<void*>(engine, 0x1c8);
    *focusMovie = focus ? MovieName(manager, At<UObject*>(focus, 0x5c)) : "none";
    for (size_t list : {size_t{0x3c}, size_t{0xac}}) {
        void* data = At<void*>(engine, list);
        int const count = At<int>(engine, list + 8);
        for (int i = 0; data && i < count && i < 32; ++i) {
            void* entry = static_cast<void**>(data)[i];
            if (!entry || !At<int>(entry, 0x4c)) continue;
            UObject* movie = At<UObject*>(entry, 0x5c);
            void* keys = movie ? At<void*>(movie, 0xb8) : nullptr;
            if (!keys || !At<int>(keys, 0x44)) continue;
            *capturing += (capturing->empty() ? "" : ", ") + MovieName(manager, movie);
        }
    }
    if (capturing->empty()) *capturing = "none";
}

bool LeftHeld(APlayerController* pc) {
    UPlayerInput* in = pc ? pc->PlayerInput : nullptr;
    for (unsigned i = 0; in && i < in->PressedKeys.Count(); ++i)
        if (char const* n = in->PressedKeys.GetData()[i].GetName(); n && !strcmp(n, "LeftMouseButton")) return true;
    return false;
}

int ModeIndex(APlayerController* pc) {
    if (!pc || !pc->IsA(ABioPlayerController::StaticClass())) return -1;
    USFXGameModeManager* m = static_cast<ABioPlayerController*>(pc)->GameModeManager;
    return m ? m->CurrentMode : -1;
}

void Line(Watch& w, uilock::SharedMark const& mark) {
    UBioSFManager* manager = flash::Manager();
    APlayerController* pc = LocalPlayerController();
    AWorldInfo* wi = pc ? pc->WorldInfo : nullptr;
    UBioSFPanel* focus = manager ? manager->m_FocusPanel : nullptr;
    std::string const focusText = focus ? PanelText(TagText(focus), ZOf(focus), FlagsOf(focus), ResourceOf(focus), uilock::IsMarked(focus)) : "none";
    uint32_t const flags = FlagsOf(w.panel);
    std::string direct;
    for (unsigned i = 0; manager && i < manager->m_lstPanels.Count(); ++i)
        if (UBioSFPanel* p = manager->m_lstPanels.GetData()[i]; p && (FlagsOf(p) & kDirectInput))
            direct += std::string(direct.empty() ? "" : ", ") + TagText(p) + ((FlagsOf(p) & kVisible) ? "" : " (hidden)");
    if (direct.empty()) direct = "none";
    std::string gfxFocus, capturing;
    GfxState(manager, &gfxFocus, &capturing);
    UWorld* world = GWorld ? *GWorld : nullptr;
    int const paused = world ? static_cast<int>(reinterpret_cast<IsPausedFn>(Base() + kIsPausedRva)(world)) : -1;
    char const* pauser = wi && wi->Pauser ? "set" : "none";
    UEngine* engine = GEngine ? *GEngine : nullptr;
    int const commit = engine && engine->IsA(UGameEngine::StaticClass()) ? static_cast<int>(static_cast<UGameEngine*>(engine)->bShouldCommitPendingMapChange) : -1;
    int const mode = ModeIndex(pc);
    bool const held = LeftHeld(pc);
    w.pressedEver |= held;
    CURSORINFO ci{};
    ci.cbSize = sizeof ci;
    char const* cursor = GetCursorInfo(&ci) ? ((ci.flags & CURSOR_SHOWING) ? "shown" : "hidden") : "unknown";
    unsigned const* e = mark.events;
    unsigned const k32 = g_guiKeys[0] - w.keysAt[0], k34 = g_guiKeys[1] - w.keysAt[1], kOther = g_guiKeys[2] - w.keysAt[2];
    unsigned const drawn = g_drawn - w.drawnAt, ran = g_focusTicks - w.focusAt;
    std::string key = focusText + "|" + std::to_string(flags & (kVisible | kInputThisFrame | kInputDisabled | kMouseVisible | kGamepad)) + "|" +
                      std::to_string(ResourceOf(w.panel)) + "|" + direct + "|" + gfxFocus + "|" + capturing + "|" + std::to_string(paused) + pauser +
                      std::to_string(wi ? wi->bRequestedBlockOnAsyncLoading : 0) + std::to_string(wi ? wi->NetMode : 0) + std::to_string(commit) + "|" +
                      std::to_string(mode) + "|" + std::to_string(w.pressedEver) + std::to_string(held) + "|" + std::to_string(e[1] > 0) + "|" +
                      std::to_string(e[2]) + "/" + std::to_string(e[3]) + "/" + std::to_string(e[5]) + "/" + std::to_string(e[6]) + "/" +
                      std::to_string(e[8]) + "/" + std::to_string(e[9]) + "|" + std::to_string(k32) + "/" + std::to_string(k34) + "/" + std::to_string(kOther) +
                      "|" + std::to_string(ran > 0) + "|" + cursor;
    ULONGLONG const now = GetTickCount64();
    bool const changed = key != w.last;
    if (!changed && !(held && now - w.lastLine >= 1000)) return;
    w.last = std::move(key), w.lastLine = now;
    if (w.lines >= kMostWatchLines || !SessionLine()) return;
    if (++w.lines == kMostWatchLines) Log("focus: %s (mark %u): its last line (the copy's budget of %u)", w.tag.c_str(), w.serial, kMostWatchLines);
    Log("focus: %s (mark %u, %.1f s): the focus %s; ours visible %u input %u disabled %u resource %u mouse %u gamepad %u; direct input %s; the GFx "
        "focus movie %s, capturing %s; IsPaused %d (Pauser %s, PauseDelay %.2f, TimeSeconds %.2f, async block %u, NetMode %u, map change commit %d); "
        "mode %d; GUI ticks since %u drawn, %u ran the focus step (%u with ours focused, %u with a mark of ours above); LeftMouseButton in "
        "PressedKeys %s (ever %u); its movie got %u moves, %u presses, %u releases, %u key downs, %u key ups, %u focus, %u lost focus; our GuiKey "
        "0x32 %u, 0x34 %u, other %u; the cursor %s",
        w.tag.c_str(), w.serial, static_cast<double>(now - w.started) / 1000.0, focusText.c_str(), (flags & kVisible) ? 1u : 0u,
        (flags & kInputThisFrame) ? 1u : 0u, (flags & kInputDisabled) ? 1u : 0u, ResourceOf(w.panel) ? 1u : 0u, (flags & kMouseVisible) ? 1u : 0u,
        (flags & kGamepad) ? 1u : 0u, direct.c_str(), gfxFocus.c_str(), capturing.c_str(), paused, pauser, wi ? wi->PauseDelay : 0.f,
        wi ? wi->TimeSeconds : 0.f, wi ? static_cast<unsigned>(wi->bRequestedBlockOnAsyncLoading) : 0u, wi ? static_cast<unsigned>(wi->NetMode) : 0u, commit,
        mode, drawn, ran, w.focused, w.oursAbove, held ? "now" : "not now", w.pressedEver ? 1u : 0u, e[1], e[2], e[3], e[5], e[6], e[8], e[9], k32, k34,
        kOther, cursor);
}

void End(Watch const& w) {
    unsigned const drawn = g_drawn - w.drawnAt;
    if (SessionLine())
        Log("focus: %s (mark %u): its mark ended after %.1f s: %u GUI ticks drawn, %u with it in the list, %u of those ran the focus step, %u with "
            "ours focused, %u with a mark of ours above; our GuiKey 0x32 %u, 0x34 %u",
            w.tag.c_str(), w.serial, static_cast<double>(GetTickCount64() - w.started) / 1000.0, drawn, w.present, w.presentFocus, w.focused, w.oursAbove,
            g_guiKeys[0] - w.keysAt[0], g_guiKeys[1] - w.keysAt[1]);
    if (w.present && !w.presentFocus && !w.warned)
        Log("focus: WARNING our shared copy %s (mark %u) ended with no GUI manager tick that ran the focus step while it was up (%u ticks with it in "
            "the list, each paused or without the GFx viewport's show flag): it never took the focus, so player 2's clicks couldn't reach it",
            w.tag.c_str(), w.serial, w.present);
}

}

bool Install() {
    if (!g_slots.empty()) return true;
    auto const base = Base();
    if (!loaderguard::Available()) return Log("focus: WARNING the loader has no MECoopLoaderEnter/Leave (older loader): the GUI manager's tick not wrapped"), false;
    for (uintptr_t rva : kTickSlotRvas)
        if (reinterpret_cast<uintptr_t>(*reinterpret_cast<void**>(base + rva)) != base + kTickRva)
            return Log("focus: WARNING a GUI manager's tick slot (rva 0x%llx) holds rva 0x%llx, not the supported build's 0x%llx: not wrapped",
                       static_cast<unsigned long long>(rva), static_cast<unsigned long long>(reinterpret_cast<uintptr_t>(*reinterpret_cast<void**>(base + rva)) - base),
                       static_cast<unsigned long long>(kTickRva)),
                   false;
    char const* const updates[] = {"Engine.BioSFManager.Update", "SFXGame.MassEffectGuiManager.Update"};
    for (size_t i = 0; i < 2; ++i) {
        UObject* o = EngineFindObject(updates[i]);
        if (!o || !o->IsA(UFunction::StaticClass())) return Log("focus: WARNING %s not found: the GUI focus not watched", updates[i]), false;
        g_update[i] = static_cast<UFunction*>(o);
    }
    UObject* key = EngineFindObject("SFXGame.SFXGameModeBase.GuiKey");
    if (!key || !key->IsA(UFunction::StaticClass())) return Log("focus: WARNING SFXGameModeBase.GuiKey not found: the GUI focus not watched"), false;
    g_guiKey = static_cast<UFunction*>(key);
    g_movieClass = UGFxMovie::StaticClass();
    if (!g_movieClass || !ABioPlayerController::StaticClass() || !UGameEngine::StaticClass())
        return Log("focus: WARNING a class isn't found: the GUI focus not watched"), false;
    g_tick = reinterpret_cast<TickFn>(base + kTickRva);
    for (uintptr_t rva : kTickSlotRvas) {
        auto** slot = reinterpret_cast<void**>(base + rva);
        if (!WriteSlot(slot, reinterpret_cast<void*>(&TickHook))) {
            Uninstall();
            return Log("focus: WARNING a GUI manager's tick slot couldn't be written"), false;
        }
        g_slots.push_back(slot);
    }
    Log("focus: the GUI manager's tick wrapped in %zu tables (rva 0x%llx): player 2's shared copies and the focus watched", g_slots.size(),
        static_cast<unsigned long long>(kTickRva));
    return true;
}

void Uninstall() {
    for (void** slot : g_slots)
        if (*slot == reinterpret_cast<void*>(&TickHook)) WriteSlot(slot, reinterpret_cast<void*>(g_tick));
        else Log("focus: WARNING a GUI manager's tick slot holds another wrap than ours at our unwrap: left as it is");
    g_slots.clear();
    g_watches.clear(), g_watching = false;
}

void OnProcessEvent(UObject* self, UFunction* function) {
    if (g_ticking && self == g_ticking && (function == g_update[0] || function == g_update[1])) g_sawUpdate = true;
}

void OnScriptCall(UObject*, FFrame* stack) {
    if (!g_guiKey || !stack || stack->Node != g_guiKey || !stack->Locals) return;
    uint8_t const event = stack->Locals[0];
    ++g_guiKeys[event == kLeftPress ? 0 : event == kLeftRelease ? 1 : 2];
}

void FrameStart() {
    if (g_slots.empty()) return;
    if (!lockstep::Driven()) {
        for (Watch const& w : g_watches) End(w);
        g_watches.clear(), g_watching = false;
        return;
    }
    std::vector<uilock::SharedMark> const marks = uilock::SharedMarks();
    for (Watch& w : g_watches) {
        if (g_seen.tick <= w.evaluated) continue;
        w.evaluated = g_seen.tick;
        bool later = false;
        std::string const gate = Gate(w, g_seen, &later);
        if (gate.empty() || w.warned) continue;
        w.warned = true;
        Log("focus: WARNING our shared copy %s (mark %u) isn't the input-taking focus panel at %s GUI manager tick since its mark that ran the "
            "focus step: %s; player 2's clicks can't reach it",
            w.tag.c_str(), w.serial, later ? "a later" : "the first", gate.c_str());
    }
    for (size_t k = 0; k < g_watches.size();) {
        bool up = false;
        for (uilock::SharedMark const& m : marks) up |= m.serial == g_watches[k].serial;
        if (up) {
            ++k;
            continue;
        }
        End(g_watches[k]);
        g_watches.erase(g_watches.begin() + static_cast<std::ptrdiff_t>(k));
    }
    for (uilock::SharedMark const& m : marks) {
        bool known = false;
        for (Watch const& w : g_watches) known |= w.serial == m.serial;
        if (known) continue;
        Watch w;
        w.serial = m.serial, w.panel = m.panel, w.tag = m.tag, w.started = GetTickCount64();
        w.drawnAt = g_drawn, w.focusAt = w.evaluated = g_focusTicks;
        memcpy(w.keysAt, g_guiKeys, sizeof w.keysAt);
        g_watches.push_back(std::move(w));
    }
    g_watching = !g_watches.empty();
    for (Watch& w : g_watches) {
        uilock::SharedMark const* mark = nullptr;
        for (uilock::SharedMark const& m : marks)
            if (m.serial == w.serial) mark = &m;
        if (!mark) continue;
        w.panel = mark->panel;
        Line(w, *mark);
    }
}

void NewSession() {
    g_lines = 0;
}

}
