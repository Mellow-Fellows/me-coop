// Copyright © 2026 Konstantin Köppe and Dominik König (Mellow Fellows) and contributors (see CONTRIBUTORS)
// SPDX-License-Identifier: LicenseRef-MellowFellows-Noncommercial-1.0
// See LICENSE.md.
#include "core/ui/biosf.hpp"

#include <windows.h>

#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>

#include "LESDK/Headers.hpp"
#include "core/base/log.hpp"
#include "core/base/makename.hpp"

namespace flash {

UBioSFManager* Manager() {
    if (!GEngine || !*GEngine || !(*GEngine)->IsA(UGameEngine::StaticClass())) return nullptr;
    UGameViewportClient* viewport = static_cast<UGameEngine*>(*GEngine)->GameViewport;
    return viewport ? viewport->m_pScaleFormManager : nullptr;
}

UBioSFPanel* FindPanel(char const* tag) {
    UBioSFManager* manager = Manager();
    for (unsigned i = 0; manager && i < manager->m_lstPanels.Count(); ++i) {
        UBioSFPanel* p = manager->m_lstPanels.GetData()[i];
        char const* t = p ? p->nmTag.GetName() : nullptr;
        if (t && _stricmp(t, tag) == 0) return p;
    }
    return nullptr;
}

std::vector<UBioSFPanel*> Panels(char const* tag) {
    std::vector<UBioSFPanel*> found;
    UBioSFManager* manager = Manager();
    for (unsigned i = 0; manager && i < manager->m_lstPanels.Count(); ++i) {
        UBioSFPanel* p = manager->m_lstPanels.GetData()[i];
        char const* t = p ? p->nmTag.GetName() : nullptr;
        if (t && _stricmp(t, tag) == 0) found.push_back(p);
    }
    return found;
}

bool IsOpen(UBioSFPanel const* panel) {
    UBioSFManager* manager = Manager();
    for (unsigned i = 0; panel && manager && i < manager->m_lstPanels.Count(); ++i)
        if (manager->m_lstPanels.GetData()[i] == panel) return true;
    return false;
}

UBioSFPanel* Held(UBioSFPanel* held, char const* tag) { return held && held == FindPanel(tag) ? held : nullptr; }

bool WindowActive() {
    DWORD pid = 0;
    HWND const front = GetForegroundWindow();
    return front && GetWindowThreadProcessId(front, &pid) && pid == GetCurrentProcessId();
}

UBioSFPanel* FocusPanel() {
    UBioSFManager* manager = Manager();
    return manager ? manager->m_FocusPanel : nullptr;
}

bool BoxHasInput() {
    UBioSFPanel* const focus = FocusPanel();
    char const* const tag = focus ? focus->nmTag.GetName() : nullptr;
    return tag && _stricmp(tag, kBoxPanel) == 0;
}

namespace {

UObject* FindOrConstruct(UClass* cls, UObject* outer, std::string const& name) {
    std::string path = outer ? std::string(outer->Name.GetName()) + "." + name : name;
    UObject* found = TheGfx().find(path);
    return found ? found : TheGfx().construct(cls, outer, name);
}

std::string Hex(unsigned char const* data, size_t size) {
    uint32_t h = 2166136261u;
    for (size_t i = 0; i < size; ++i) h = (h ^ data[i]) * 16777619u;
    char t[16];
    snprintf(t, sizeof t, "%08x", h);
    return t;
}

}

bool RegisterPanel(char const* tag, char const* name, unsigned char const* data, size_t size, int zOrder) {
    UBioSFManager* manager = Manager();
    if (!manager) return false;
    UObject* package = FindOrConstruct(UPackage::StaticClass(), nullptr, "MECoopUI");
    if (!package) return mecoop::Log("flash: no package for our movies"), false;
    std::string objectName = std::string(name) + "_" + Hex(data, size) + "m";
    auto* movie = static_cast<UGFxMovieInfo*>(FindOrConstruct(UGFxMovieInfo::StaticClass(), package, objectName));
    if (!movie) return mecoop::Log("flash: movie object %s not made", objectName.c_str()), false;
    auto& raw = *reinterpret_cast<TArray<unsigned char>*>(reinterpret_cast<BYTE*>(movie) + 0x60);
    if (raw.Count() != size) {
        raw.Clear();
        raw.Reserve(static_cast<unsigned>(size));
        for (size_t i = 0; i < size; ++i) raw.Add(data[i]);
    }
    movie->bUsesFontlib = TheGfx().fontlib == Gfx::Fontlib::Yes ? 1 : 0;
    std::wstring path = L"MECoopUI." + std::wstring(objectName.begin(), objectName.end());
    SFXName const tagName = mecoop::MakeName(tag);
    for (unsigned i = 0; i < manager->HandlerLibrary.Count(); ++i) {
        FSFHandlerTemplate& t = manager->HandlerLibrary.GetData()[i];
        if (t.Tag == tagName) {
            t.PanelResource = FString(path.c_str());
            t.ZOrder = zOrder;
            return true;
        }
    }
    FSFHandlerTemplate entry{};
    new (&entry.HandlerClass) FString(L"Engine.BioSFHandler");
    new (&entry.PanelResource) FString(path.c_str());
    new (&entry.PanelClass) FString(L"Engine.BioSFPanel");
    entry.Tag = tagName;
    entry.CurvePixelError = 1.0f;
    entry.ZOrder = zOrder;
    entry.UseEdgeAA = 1;
    manager->HandlerLibrary.Add(std::move(entry));
    return true;
}

bool RegisterGamePanel(char const* tag, char const* moviePath, int zOrder) {
    UBioSFManager* manager = Manager();
    if (!manager) return false;
    if (!TheGfx().find(moviePath)) return mecoop::Log("flash: no movie object %s for panel type %s", moviePath, tag), false;
    std::string const path(moviePath);
    std::wstring const wide(path.begin(), path.end());
    SFXName const tagName = mecoop::MakeName(tag);
    for (unsigned i = 0; i < manager->HandlerLibrary.Count(); ++i) {
        FSFHandlerTemplate& t = manager->HandlerLibrary.GetData()[i];
        if (t.Tag == tagName) {
            t.PanelResource = FString(wide.c_str());
            t.ZOrder = zOrder;
            return true;
        }
    }
    FSFHandlerTemplate entry{};
    new (&entry.HandlerClass) FString(L"Engine.BioSFHandler");
    new (&entry.PanelResource) FString(wide.c_str());
    new (&entry.PanelClass) FString(L"Engine.BioSFPanel");
    entry.Tag = tagName;
    entry.CurvePixelError = 1.0f;
    entry.ZOrder = zOrder;
    entry.UseEdgeAA = 1;
    manager->HandlerLibrary.Add(std::move(entry));
    return true;
}

UBioSFPanel* OpenBarePanel(char const* tag, bool shown) {
    UBioSFManager* manager = Manager();
    if (!manager) return nullptr;
    UBioSFManager_execCreatePanel_Parms create;
    create.nmMovieTag = mecoop::MakeName(tag);
    create.bAddPanel = 0;
    TheGfx().call(manager, L"CreatePanel", &create);
    UBioSFPanel* panel = create.ReturnValue;
    if (!panel) return nullptr;
    UBioSFPanel_execSetEventsDisabled_Parms events;
    events.bDisabled = 1;
    TheGfx().call(panel, L"SetEventsDisabled", &events);
    SetPanelInput(panel, false);
    UBioSFManager_execAddPanel_Parms add;
    add.oPanel = panel, add.bAddDefaultHandler = 0;
    TheGfx().call(manager, L"AddPanel", &add);
    panel->IsVisible = shown ? 1 : 0;
    return panel;
}

bool SetRealTime(UBioSFPanel* panel) {
    if (!panel || !panel->MovieRef) return false;
    UGFxMovie_execSetTimingMode_Parms parms;
    parms.Mode = 1;
    return TheGfx().call(panel->MovieRef, L"SetTimingMode", &parms);
}

UBioSFPanel* OpenPanel(char const* tag) {
    UBioSFManager* manager = Manager();
    if (!manager) return nullptr;
    UBioSFManager_execCreatePanel_Parms create;
    create.nmMovieTag = mecoop::MakeName(tag);
    create.bAddPanel = 1;
    TheGfx().call(manager, L"CreatePanel", &create);
    UBioSFPanel* panel = create.ReturnValue;
    if (!panel) return nullptr;
    SetPanelInput(panel, false);
    panel->IsVisible = 1;
    return panel;
}

void SetPanelInput(UBioSFPanel* panel, bool enabled) {
    if (!panel) return;
    UBioSFPanel_execSetInputDisabled_Parms input;
    input.bDisabled = enabled ? 0 : 1;
    TheGfx().call(panel, L"SetInputDisabled", &input);
}

void AllowEveryCharacter(UBioSFPanel* panel) {
    if (!panel || panel->bannedChars.Empty()) return;
    panel->bannedChars.Clear();
    mecoop::Log("flash: our panel takes every typed character (the game's banned ones off it)");
}

void ClosePanel(UBioSFPanel* panel) {
    UBioSFManager* manager = Manager();
    if (!manager || !panel) return;
    UBioSFManager_execRemovePanel_Parms remove;
    remove.oPanel = panel;
    TheGfx().call(manager, L"RemovePanel", &remove);
}

}
