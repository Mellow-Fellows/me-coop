// Copyright © 2026 Konstantin Köppe and Dominik König (Mellow Fellows) and contributors (see CONTRIBUTORS)
// SPDX-License-Identifier: LicenseRef-MellowFellows-Noncommercial-1.0
// See LICENSE.md.
#include "flash.hpp"

#include <windows.h>

#include <cstdint>
#include <cstring>
#include <optional>
#include <string>

#include "LESDK/Headers.hpp"
#include "common/engine.hpp"
#include "common/loader_guard.hpp"
#include "common/log.hpp"
#include "common/makename.hpp"
#include "common/construct.hpp"
#include "common/reflect.hpp"

namespace flash {
namespace {

constexpr size_t kCreateObject = 0x68, kCreateFunction = 0x78, kSetVariable = 0x80, kGetVariable = 0x88, kInvoke = 0xb8;
constexpr size_t kGetViewport = 0xd0, kViewportMouseX = 0x90, kViewportMouseY = 0x98;
constexpr int kSetSticky = 1;
constexpr uintptr_t kValueReleaseRva = 0xdb81e0;

using CreateObjectFn = void (*)(void* movie, Value* out, char const* className, Value const* args, unsigned count);
using CreateFunctionFn = void (*)(void* movie, Value* out, Function* function, void* userData);
using SetVariableFn = bool (*)(void* movie, char const* path, Value const* value, int setType);
using GetVariableFn = bool (*)(void* movie, Value* out, char const* path);
using InvokeFn = bool (*)(void* movie, char const* path, Value* result, Value const* args, unsigned count);
using ReleaseFn = void (*)(void* iface, Value* value, void* data);

template <typename Fn>
Fn Slot(void* movie, size_t offset) {
    return reinterpret_cast<Fn>((*reinterpret_cast<void***>(movie))[offset / 8]);
}

}

std::string Value::Text() const {
    if (Kind() != String) return {};
    char const* t = (type & Managed) ? *reinterpret_cast<char const* const*>(data) : text;
    return t ? t : "";
}

void Value::Release() {
    if (type & Managed) {
        auto release = reinterpret_cast<ReleaseFn>(reinterpret_cast<uintptr_t>(GetModuleHandleW(nullptr)) + kValueReleaseRva);
        release(iface, this, data);
    }
    type = Undefined, data = nullptr;
}

void Function::Call(CallParams const& call) {
    std::optional<mecoop::loaderguard::Frame> guard;
    if (mecoop::loaderguard::Available()) guard.emplace();
    body_(Movie(call.userData), call);
}

Movie Movie::Of(UBioSFPanel* panel) {
    return Movie(panel ? *reinterpret_cast<void**>(reinterpret_cast<BYTE*>(panel) + 0x68) : nullptr);
}

bool Movie::Get(char const* path, Value* out) const {
    out->Release();
    return raw_ && Slot<GetVariableFn>(raw_, kGetVariable)(raw_, out, path);
}

bool Movie::Set(char const* path, Value const& value) const {
    return raw_ && Slot<SetVariableFn>(raw_, kSetVariable)(raw_, path, &value, kSetSticky);
}

bool Movie::Invoke(char const* path, Value* result, Value const* args, unsigned count) const {
    Value ignored;
    Value* r = result ? result : &ignored;
    r->Release();
    return raw_ && Slot<InvokeFn>(raw_, kInvoke)(raw_, path, r, args, count);
}

void Movie::CreateObject(Value* out, char const* className, Value const* args, unsigned count) const {
    out->Release();
    if (raw_) Slot<CreateObjectFn>(raw_, kCreateObject)(raw_, out, className, args, count);
}

void Movie::CreateFunction(Value* out, Function* function) const {
    out->Release();
    if (raw_) Slot<CreateFunctionFn>(raw_, kCreateFunction)(raw_, out, function, raw_);
}

double Movie::Number(char const* path, double fallback) const {
    Value v;
    return Get(path, &v) ? v.AsNumber(fallback) : fallback;
}

bool Movie::Bool(char const* path) const {
    Value v;
    return Get(path, &v) && v.AsBool();
}

std::string Movie::Text(char const* path) const {
    Value v;
    return Get(path, &v) ? v.Text() : std::string();
}

bool Movie::Defined(char const* path) const {
    Value v;
    return Get(path, &v) && !v.IsUndefined();
}

bool Movie::Copy(char const* from, char const* to) const {
    Value v;
    Get(from, &v);
    return Set(to, v);
}

bool Movie::HitBounds(char const* clip, float x, float y, float range, Bounds* out) const {
    if (!raw_ || !clip) return false;
    std::string const fn = std::string(clip) + ".hitTest";
    auto hit = [&](float px, float py) {
        Value args[3] = {Value(static_cast<double>(px)), Value(static_cast<double>(py)), Value(false)};
        Value r;
        return Invoke(fn.c_str(), &r, args, 3) && r.AsBool();
    };
    float hx = x, hy = y;
    bool found = hit(hx, hy);
    for (int j = -8; j <= 8 && !found; ++j)
        for (int i = -8; i <= 8 && !found; ++i)
            if (hit(x + range * static_cast<float>(i) / 8, y + range * static_cast<float>(j) / 8))
                hx = x + range * static_cast<float>(i) / 8, hy = y + range * static_cast<float>(j) / 8, found = true;
    if (!found) return false;
    auto edge = [&](float in, float outside, bool horizontal) {
        for (int k = 0; k < 13; ++k) {
            float const mid = (in + outside) / 2;
            if (horizontal ? hit(mid, hy) : hit(hx, mid)) in = mid;
            else outside = mid;
        }
        return in;
    };
    out->left = edge(hx, hx - 4000, true), out->right = edge(hx, hx + 4000, true);
    out->top = edge(hy, hy - 4000, false), out->bottom = edge(hy, hy + 4000, false);
    return true;
}

StageTransform Movie::Transform() const {
    if (!raw_) return {};
    auto const* f = reinterpret_cast<float const*>(static_cast<BYTE*>(raw_) + 0xb0);
    return {f[0], f[1], f[2], f[3]};
}

MovieViewport Movie::Viewport() const {
    if (!raw_) return {};
    alignas(8) int32_t vp[16] = {};
    vp[4] = vp[5] = 1;
    float const one = 1.0f;
    memcpy(&vp[10], &one, sizeof one);
    memcpy(&vp[11], &one, sizeof one);
    using GetViewportFn = void (*)(void* movie, void* viewport);
    Slot<GetViewportFn>(raw_, kGetViewport)(raw_, vp);
    return {vp[2], vp[3], vp[4], vp[5]};
}

bool ViewMouse(int* x, int* y) {
    if (!GEngine || !*GEngine || !(*GEngine)->IsA(UGameEngine::StaticClass())) return false;
    UGameViewportClient* client = static_cast<UGameEngine*>(*GEngine)->GameViewport;
    void* viewport = client ? client->Viewport : nullptr;
    if (!viewport) return false;
    using MouseFn = int32_t (*)(void* viewport);
    *x = Slot<MouseFn>(viewport, kViewportMouseX)(viewport);
    *y = Slot<MouseFn>(viewport, kViewportMouseY)(viewport);
    return true;
}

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

UBioSFPanel* FocusPanel() {
    UBioSFManager* manager = Manager();
    return manager ? manager->m_FocusPanel : nullptr;
}

namespace {

UObject* Construct(UClass* cls, UObject* outer, std::string const& name) {
    return mecoop::ConstructObject(cls, outer, name);
}

UObject* FindOrConstruct(UClass* cls, UObject* outer, std::string const& name) {
    std::string path = outer ? std::string(outer->Name.GetName()) + "." + name : name;
    UObject* found = mecoop::EngineFindObject(path);
    return found ? found : Construct(cls, outer, name);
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
    movie->bUsesFontlib = 1;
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
    if (!mecoop::EngineFindObject(moviePath)) return mecoop::Log("flash: no movie object %s for panel type %s", moviePath, tag), false;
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
    create.bAddPanel = 0, create.bModal = 0;
    mecoop::CallFunction(manager, L"CreatePanel", &create, true);
    UBioSFPanel* panel = create.ReturnValue;
    if (!panel) return nullptr;
    UBioSFPanel_execSetEventsDisabled_Parms events;
    events.bDisabled = 1;
    mecoop::CallFunction(panel, L"SetEventsDisabled", &events, true);
    SetPanelInput(panel, false);
    UBioSFManager_execAddPanel_Parms add;
    add.oPanel = panel, add.bModal = 0, add.bAddDefaultHandler = 0;
    mecoop::CallFunction(manager, L"AddPanel", &add, true);
    panel->IsVisible = shown ? 1 : 0;
    return panel;
}

bool SetRealTime(UBioSFPanel* panel) {
    if (!panel || !panel->MovieRef) return false;
    UGFxMovie_execSetTimingMode_Parms parms;
    parms.Mode = 1;
    return mecoop::CallFunction(panel->MovieRef, L"SetTimingMode", &parms, true);
}

UBioSFPanel* OpenPanel(char const* tag) {
    UBioSFManager* manager = Manager();
    if (!manager) return nullptr;
    UBioSFManager_execCreatePanel_Parms create;
    create.nmMovieTag = mecoop::MakeName(tag);
    create.bAddPanel = 1;
    mecoop::CallFunction(manager, L"CreatePanel", &create, true);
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
    mecoop::CallFunction(panel, L"SetInputDisabled", &input, true);
}

void ClosePanel(UBioSFPanel* panel) {
    UBioSFManager* manager = Manager();
    if (!manager || !panel) return;
    UBioSFManager_execRemovePanel_Parms remove;
    remove.oPanel = panel;
    mecoop::CallFunction(manager, L"RemovePanel", &remove, true);
}

}
