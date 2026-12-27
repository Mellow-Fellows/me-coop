// Copyright © 2026 Konstantin Köppe and Dominik König (Mellow Fellows) and contributors (see CONTRIBUTORS)
// SPDX-License-Identifier: LicenseRef-MellowFellows-Noncommercial-1.0
// See LICENSE.md.
#include "uilock.hpp"

#include <windows.h>

#include <algorithm>
#include <cstring>
#include <string>
#include <utility>
#include <vector>

#include "LESDK/Headers.hpp"
#include "common/engine.hpp"
#include "core/base/loader_guard.hpp"
#include "core/base/log.hpp"
#include "core/base/objref.hpp"
#include "core/lockstep/record.hpp"
#include "core/ui/gfx.hpp"
#include "net.hpp"
#include "recorder_items.hpp"
#include "screens.hpp"

using namespace mecoop;

namespace uilock {

namespace {

constexpr uintptr_t kRemovePanelSlotRvas[] = {0xfd8748, 0x132ac30};
constexpr uintptr_t kRemovePanelRva = 0x192a30;
using RemovePanelFn = uint32_t (*)(UObject* manager, UBioSFPanel* panel, uint32_t reportUsage);
RemovePanelFn g_removePanel = nullptr;
std::vector<void**> g_slots;

bool PassesMark(int type) {
    return type == 7 || type == 8 || type == 9;
}

struct Held {
    uint8_t bytes[32] = {};
    uint32_t type = 0, code = 0;
    bool repeat = false;
};

struct Marked {
    ObjRef<UBioSFPanel> panel;
    Kind kind = Kind::Shared;
    std::string tag;
    bool wasDisabled = false;
    uint32_t typesLogged = 0;
    Catch keep;
    void* movie = nullptr;
    bool pressSeen = false;
    int pressHovered = -2;
    std::vector<Held> held;
    std::vector<std::vector<Held>> later;
    bool moveHeld = false;
    Held lastMove;
    std::vector<uint32_t> down;
    unsigned repeats = 0;
    unsigned kept = 0, given = 0;
    uint32_t serial = 0;
    bool waiting = false;
    bool passes = false;
    std::wstring waitNote;
    unsigned waitDropped = 0;
    unsigned events[16] = {};
};
std::vector<Marked> g_marks;
uint32_t g_serials = 0;
struct Ended {
    UBioSFPanel const* panel = nullptr;
    End end = End::Unowned;
    bool seen = false;
};
std::vector<Ended> g_ended;
unsigned g_owned = 0;
char const* g_ownedWhat = nullptr;
bool g_givingBack = false;
unsigned g_catchLines = 0;

std::string TagOf(UBioSFPanel const* panel) {
    char const* t = panel ? panel->nmTag.GetName() : nullptr;
    return t ? t : "?";
}

bool WriteSlot(void** slot, void* fn) {
    DWORD old;
    if (!VirtualProtect(slot, sizeof(void*), PAGE_READWRITE, &old)) return false;
    *slot = fn;
    VirtualProtect(slot, sizeof(void*), old, &old);
    return true;
}

uint32_t RemovePanelHook(UObject* manager, UBioSFPanel* panel, uint32_t reportUsage) {
    loaderguard::Frame frame;
    bool const map = panel && TagOf(panel) == "GalaxyMap";
    bool const invNotice = screens::InventoryBoxClosing(panel);
    uint32_t const removed = g_removePanel(manager, panel, reportUsage);
    if (!removed) return removed;
    if (invNotice) screens::InventoryBoxClosed();
    for (size_t k = 0; k < g_marks.size(); ++k) {
        if (!g_marks[k].panel.Is(panel)) continue;
        bool const load = rec::InMapLoad();
        End const end = load ? End::Load : g_owned ? End::Owned : End::Unowned;
        Log("uilock: %s's %s ends with its panel's removal: %s%s%s (in a map load %d, our resync's load %d; %u kept, %u given back, %zu held dropped)",
            g_marks[k].tag.c_str(), g_marks[k].kind == Kind::Own ? "own input catch" : "shared mark", EndName(end), end == End::Owned ? ", in " : "",
            end == End::Owned ? g_ownedWhat : "", load ? 1 : 0, net::ClientLoading() ? 1 : 0, g_marks[k].kept, g_marks[k].given, g_marks[k].held.size());
        g_ended.push_back({panel, end, false});
        g_marks.erase(g_marks.begin() + static_cast<std::ptrdiff_t>(k));
        break;
    }
    if (map) rec::OnUiClose(record::UiClose{record::UiCloseKind::GalaxyMap});
    return removed;
}

}

bool Install() {
    auto const base = reinterpret_cast<uintptr_t>(GetModuleHandleW(nullptr));
    if (!loaderguard::Available())
        return Log("uilock: WARNING the loader has no MECoopLoaderEnter/Leave (older loader): RemovePanel not wrapped"), false;
    for (uintptr_t rva : kRemovePanelSlotRvas)
        if (reinterpret_cast<uintptr_t>(*reinterpret_cast<void**>(base + rva)) != base + kRemovePanelRva)
            return Log("uilock: WARNING a GUI manager's RemovePanel slot (rva 0x%llx) isn't the supported build's: not wrapped",
                       static_cast<unsigned long long>(rva)),
                   false;
    g_removePanel = reinterpret_cast<RemovePanelFn>(base + kRemovePanelRva);
    for (uintptr_t rva : kRemovePanelSlotRvas) {
        auto** slot = reinterpret_cast<void**>(base + rva);
        if (!WriteSlot(slot, reinterpret_cast<void*>(&RemovePanelHook))) return Log("uilock: WARNING a RemovePanel slot couldn't be written"), false;
        g_slots.push_back(slot);
    }
    Log("uilock: RemovePanel wrapped in %zu GUI managers' tables", g_slots.size());
    return true;
}

void Uninstall() {
    ReleaseAll("the module's unload");
    for (void** slot : g_slots) WriteSlot(slot, reinterpret_cast<void*>(g_removePanel));
    g_slots.clear();
}

void MarkShared(UBioSFPanel* panel, Catch const& keep) {
    if (!panel) return;
    for (Marked const& m : g_marks)
        if (m.panel.Is(panel)) return;
    std::erase_if(g_ended, [panel](Ended const& e) { return e.panel == panel; });
    Marked m;
    m.panel = panel, m.kind = Kind::Shared, m.tag = TagOf(panel), m.wasDisabled = panel->bInputDisabled != 0;
    m.keep = keep, m.movie = flash::Movie::Of(panel).Raw();
    std::string kept;
    for (std::string const& e : keep.elements) kept += (kept.empty() ? "" : ", ") + e;
    for (uint32_t k : keep.keys) kept += (kept.empty() ? "key " : ", key ") + std::to_string(k);
    Log("uilock: %s marked (our shared copy: its movie takes our input, its commands caught at the slot): every release and the kept keys held "
        "at the movie event, resolved at the next frame start (kept: %s)",
        m.tag.c_str(), kept.empty() ? "none" : kept.c_str());
    m.serial = ++g_serials;
    g_marks.push_back(std::move(m));
}

void CatchOwn(UBioSFPanel* panel, Catch const& keep) {
    if (!panel) return;
    for (Marked const& m : g_marks)
        if (m.panel.Is(panel)) return;
    std::erase_if(g_ended, [panel](Ended const& e) { return e.panel == panel; });
    Marked m;
    m.panel = panel, m.kind = Kind::Own, m.tag = TagOf(panel), m.wasDisabled = panel->bInputDisabled != 0;
    m.keep = keep, m.movie = flash::Movie::Of(panel).Raw();
    std::string kept;
    for (std::string const& e : keep.elements) kept += (kept.empty() ? "" : ", ") + e;
    for (uint32_t k : keep.keys) kept += (kept.empty() ? "key " : ", key ") + std::to_string(k);
    Log("uilock: our own %s's input catch on: every release and the kept keys held at the movie event, resolved at the next frame start (kept: %s)",
        m.tag.c_str(), kept.empty() ? "none" : kept.c_str());
    m.serial = ++g_serials;
    g_marks.push_back(std::move(m));
}

void FrameStart() {
    std::erase_if(g_ended, [](Ended const& e) { return e.seen; });
    for (Ended& e : g_ended) e.seen = true;
    for (size_t k = 0; k < g_marks.size();) {
        if (g_marks[k].panel.Held()) {
            ++k;
            continue;
        }
        Log("uilock: %s's mark dropped: its panel is gone with no removal seen (Unowned)", g_marks[k].tag.c_str());
        g_ended.push_back({g_marks[k].panel.Raw(), End::Unowned, true});
        g_marks.erase(g_marks.begin() + static_cast<std::ptrdiff_t>(k));
    }
}

char const* EndName(End end) {
    switch (end) {
        case End::Load: return "Load (our map load)";
        case End::Owned: return "Owned (the host's decision or our closer)";
        case End::Unowned: return "Unowned (no decision of the host's, no closer of ours)";
    }
    return "?";
}

bool TakeEnd(UBioSFPanel const* panel, End* end) {
    for (size_t k = 0; k < g_ended.size(); ++k) {
        if (g_ended[k].panel != panel) continue;
        *end = g_ended[k].end;
        g_ended.erase(g_ended.begin() + static_cast<std::ptrdiff_t>(k));
        return true;
    }
    for (size_t k = 0; k < g_marks.size(); ++k) {
        if (g_marks[k].panel.Raw() != panel || g_marks[k].panel.Held()) continue;
        Log("uilock: %s's mark dropped: its panel is gone with no removal seen (Unowned)", g_marks[k].tag.c_str());
        g_marks.erase(g_marks.begin() + static_cast<std::ptrdiff_t>(k));
        *end = End::Unowned;
        return true;
    }
    return false;
}

bool OnMovieEvent(void* movie, void const* event) {
    if (g_marks.empty() || !movie || !event || g_givingBack) return true;
    int type = 0;
    memcpy(&type, event, sizeof type);
    for (Marked& m : g_marks) {
        UBioSFPanel* p = m.panel.Held();
        if (!p || flash::Movie::Of(p).Raw() != movie) continue;
        ++m.events[type >= 0 && type < 16 ? type : 0];
        if (PassesMark(type)) return true;
        uint32_t code = 0, button = 0;
        memcpy(&code, static_cast<uint8_t const*>(event) + 4, sizeof code);
        memcpy(&button, static_cast<uint8_t const*>(event) + 0x10, sizeof button);
        bool repeat = false;
        if ((type == 5 || type == 6) && std::find(m.keep.keys.begin(), m.keep.keys.end(), code) != m.keep.keys.end()) {
            auto const at = std::find(m.down.begin(), m.down.end(), code);
            if (type == 6) {
                if (at != m.down.end()) m.down.erase(at);
            } else if (at != m.down.end()) {
                repeat = true;
                if (m.repeats++ < 20) Log("uilock: %s: key %u down again with no key up since: a repeat (a held key is one press)", m.tag.c_str(), code);
            } else {
                m.down.push_back(code);
            }
        }
        if (type == 1 && !m.later.empty()) {
            memcpy(m.lastMove.bytes, event, sizeof m.lastMove.bytes);
            m.moveHeld = true;
            return false;
        }
        if (m.waiting && !m.passes) {
            uint32_t const bit = type >= 0 && type < 32 ? 1u << type : 1u << 31;
            if (!(m.typesLogged & bit)) m.typesLogged |= bit, Log("uilock: an input event (type %d) into the waiting %s dropped (the first of its type)", type, m.tag.c_str());
            ++m.waitDropped;
            return false;
        }
        if (type == 2) return m.pressSeen |= button == 0, true;
        bool const hold = (type == 3 && button == 0 && !m.keep.elements.empty()) ||
                          (type == 5 && std::find(m.keep.keys.begin(), m.keep.keys.end(), code) != m.keep.keys.end());
        if (!hold) return true;
        if (m.held.size() >= 32) return true;
        Held h;
        memcpy(h.bytes, event, sizeof h.bytes);
        h.type = static_cast<uint32_t>(type), h.code = type == 3 ? 0 : code, h.repeat = repeat;
        m.held.push_back(h);
        return false;
    }
    return true;
}

void ReleaseAll(char const* why) {
    g_ended.clear();
    if (g_marks.empty()) return;
    Log("uilock: released %zu marked panels (%s)", g_marks.size(), why);
    g_marks.clear();
}

namespace {

void GiveBack(void* movie, Held const& h) {
    using HandleEventFn = unsigned (*)(void* movie, void const* event);
    g_givingBack = true;
    reinterpret_cast<HandleEventFn>((*reinterpret_cast<void***>(movie))[0x180 / 8])(movie, h.bytes);
    g_givingBack = false;
}

struct Element {
    int id = -1;
    std::string name;
    bool enabled = false, visible = false;
};

Element ElementOf(flash::Movie const& movie, int id) {
    Element e;
    e.id = id;
    if (id < 0) return e;
    std::string const at = "_root.buttonManager.aElements." + std::to_string(id);
    e.name = movie.Text((at + ".mc._name").c_str());
    e.enabled = movie.Bool((at + ".enabled").c_str()), e.visible = movie.Bool((at + ".visible").c_str());
    return e;
}

int Hovered(flash::Movie const& movie) {
    return static_cast<int>(movie.Number("_root.buttonManager.nElementHovered", -1));
}

}

std::vector<Kept> ResolveHeld(UBioSFPanel* panel) {
    std::vector<Kept> out;
    Marked* m = nullptr;
    for (Marked& k : g_marks)
        if (k.panel.Is(panel)) m = &k;
    if (!m || !panel) return out;
    flash::Movie const movie = flash::Movie::Of(panel);
    if (movie.Raw() != m->movie) {
        if (!m->held.empty() || !m->later.empty())
            Log("uilock: %s's movie is new: %zu held events and %zu steps of a kept press's end dropped with the old one", m->tag.c_str(), m->held.size(),
                m->later.size());
        m->movie = movie.Raw(), m->pressHovered = -2, m->held.clear(), m->later.clear();
    }
    if (!movie) return out;
    if (!m->later.empty()) {
        std::vector<Held> step = std::move(m->later.front());
        m->later.erase(m->later.begin());
        if (m->later.empty() && std::exchange(m->moveHeld, false))
            for (Held& h : step) memcpy(h.bytes + 4, m->lastMove.bytes + 4, 2 * sizeof(float));
        for (Held const& h : step) GiveBack(movie.Raw(), h);
    }
    if (m->pressSeen) m->pressSeen = false, m->pressHovered = Hovered(movie);
    if (m->held.empty()) return out;
    std::vector<Held> held;
    held.swap(m->held);
    unsigned releases = 0;
    for (Held const& h : held) releases += h.type == 3;
    bool keepRelease = false;
    Element hovered;
    if (releases) {
        hovered = ElementOf(movie, Hovered(movie));
        bool const keyboard = movie.Bool("_root.buttonManager.bUsingKeyboard");
        keepRelease = hovered.id >= 0 && hovered.enabled && hovered.visible && !keyboard && m->pressHovered == hovered.id &&
                      std::find(m->keep.elements.begin(), m->keep.elements.end(), hovered.name) != m->keep.elements.end();
        if (g_catchLines++ < 200)
            Log("uilock: %s: %u releases held (%s): hovered %d (%s, enabled %d, visible %d), at the press %d, keyboard first %d", m->tag.c_str(), releases,
                keepRelease ? "KEPT" : "given back", hovered.id, hovered.id >= 0 ? hovered.name.c_str() : "none", hovered.enabled, hovered.visible,
                m->pressHovered, keyboard);
    }
    for (Held const& h : held) {
        if (h.type == 3) {
            if (!keepRelease) GiveBack(movie.Raw(), h), ++m->given;
            continue;
        }
        char const* flag = h.code == 65 ? "_root.bAIsValidInput" : h.code == 66 ? "_root.bBIsValidInput" : h.code == 89 ? "_root.bYIsValidInput" : nullptr;
        bool const busy = movie.Defined("_root.bEnterFrameOccupied") && movie.Bool("_root.bEnterFrameOccupied");
        bool const valid = !busy && (!flag || !movie.Defined(flag) || movie.Bool(flag));
        if (g_catchLines++ < 200)
            Log("uilock: %s: key %u held: %s%s", m->tag.c_str(), h.code, valid ? "KEPT" : busy ? "given back (its movie's enter frame busy)" : "given back (not valid input there)",
                h.repeat ? " (a repeat)" : "");
        if (valid) out.push_back({std::string(), h.code, h.repeat}), ++m->kept;
        else GiveBack(movie.Raw(), h), ++m->given;
    }
    if (keepRelease) {
        Held last;
        for (Held const& h : held)
            if (h.type == 3) last = h;
        float const away = -10000;
        uint32_t const move = 1;
        Held leave = last, up = last, back = last;
        memcpy(leave.bytes, &move, sizeof move), memcpy(leave.bytes + 4, &away, sizeof away), memcpy(leave.bytes + 8, &away, sizeof away);
        memcpy(up.bytes + 4, &away, sizeof away), memcpy(up.bytes + 8, &away, sizeof away);
        memcpy(back.bytes, &move, sizeof move);
        m->later.assign({std::vector<Held>(releases, leave), std::vector<Held>(releases, up), std::vector<Held>(releases, back)});
        for (Held const& h : m->later.front()) GiveBack(movie.Raw(), h);
        m->later.erase(m->later.begin());
        out.push_back({hovered.name, 0});
        ++m->kept;
    }
    return out;
}

void NewSession() {
    g_catchLines = 0;
}

void EndCatch(UBioSFPanel* panel, char const* why) {
    for (size_t k = 0; k < g_marks.size(); ++k) {
        Marked& m = g_marks[k];
        if (m.kind != Kind::Own || !m.panel.Is(panel)) continue;
        flash::Movie const movie = flash::Movie::Of(panel);
        unsigned given = 0;
        if (movie && movie.Raw() == m.movie)
            for (Held const& h : m.held) GiveBack(movie.Raw(), h), ++given;
        Log("uilock: our own %s's input catch off (%s): %u held events given to its movie", m.tag.c_str(), why, given);
        g_marks.erase(g_marks.begin() + static_cast<std::ptrdiff_t>(k));
        return;
    }
}

bool Wait(UBioSFPanel* panel, wchar_t const* note, bool passInput) {
    for (Marked& m : g_marks) {
        if (!m.panel.Is(panel)) continue;
        if (!note) {
            if (std::exchange(m.waiting, false))
                Log("uilock: %s takes its input again (%u input events dropped while it waited)", m.tag.c_str(), std::exchange(m.waitDropped, 0));
            m.passes = false;
            return true;
        }
        if (m.waiting && m.waitNote == note && m.passes == passInput) return true;
        if (passInput) Log("uilock: %s waits, offering its options alone (its input reaches its movie): %s", m.tag.c_str(), ToUtf8(note).c_str());
        else Log("uilock: %s waits, taking no input: %s", m.tag.c_str(), ToUtf8(note).c_str());
        m.waiting = true, m.passes = passInput, m.waitNote = note, m.typesLogged = 0;
        return true;
    }
    return false;
}

unsigned KeyUps(UBioSFPanel const* panel) {
    for (Marked const& m : g_marks)
        if (m.panel.Is(panel)) return m.events[6];
    return 0;
}

bool IsWaiting(UBioSFPanel const* panel) {
    for (Marked const& m : g_marks)
        if (UBioSFPanel* p = m.panel.Held(); p && p == panel && m.waiting) return true;
    return false;
}

bool IsShared(UBioSFPanel const* panel) {
    if (!panel) return false;
    for (Marked const& m : g_marks)
        if (UBioSFPanel* p = m.panel.Held(); p && p == panel && m.kind == Kind::Shared) return true;
    return false;
}

bool GivingBack() {
    return g_givingBack;
}

bool AnySharedMark() {
    for (Marked const& m : g_marks)
        if (m.kind == Kind::Shared && m.panel.Held()) return true;
    return false;
}

std::vector<SharedMark> SharedMarks() {
    std::vector<SharedMark> out;
    for (Marked const& m : g_marks) {
        if (m.kind != Kind::Shared) continue;
        UBioSFPanel* p = m.panel.Held();
        if (!p) continue;
        SharedMark s;
        s.panel = p, s.tag = m.tag, s.serial = m.serial;
        memcpy(s.events, m.events, sizeof s.events);
        out.push_back(std::move(s));
    }
    return out;
}

bool IsMarked(UBioSFPanel const* panel) {
    if (!panel) return false;
    for (Marked const& m : g_marks)
        if (UBioSFPanel* p = m.panel.Held(); p && p == panel && m.kind != Kind::Own) return true;
    return false;
}

UBioSFPanel* MarkedPanel(char const* tag) {
    if (!tag || !*tag) return nullptr;
    for (auto it = g_marks.rbegin(); it != g_marks.rend(); ++it)
        if (UBioSFPanel* p = it->panel.Held(); p && it->kind != Kind::Own && _stricmp(it->tag.c_str(), tag) == 0) return p;
    return nullptr;
}

}

storygame::HostsClosing::HostsClosing(char const* what) {
    if (!uilock::g_owned++) uilock::g_ownedWhat = what;
}

storygame::HostsClosing::~HostsClosing() {
    if (!--uilock::g_owned) uilock::g_ownedWhat = nullptr;
}
