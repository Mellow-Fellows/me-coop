// Copyright © 2026 Konstantin Köppe and Dominik König (Mellow Fellows) and contributors (see CONTRIBUTORS)
// SPDX-License-Identifier: LicenseRef-MellowFellows-Noncommercial-1.0
// See LICENSE.md.
#include "msgbox.hpp"

#include <cstring>
#include <string>
#include <vector>

#include "LESDK/Headers.hpp"
#include "core/base/log.hpp"
#include "core/ui/biosf.hpp"

namespace msgbox {

namespace {

constexpr size_t kCommandSlot = 0x318 / 8;
using CommandFn = void (*)(UObject* handler, uint8_t command, TArray<FString>* arguments);

}

bool IsButton(uint8_t command) {
    return command == kA || command == kB || command == kY;
}

UBioSFHandler_MessageBox* HandlerOf(UBioSFPanel* panel) {
    if (!panel) return nullptr;
    UClass* cls = UBioSFHandler_MessageBox::StaticClass();
    if (panel->m_DefaultHandler && panel->m_DefaultHandler->IsA(cls)) return static_cast<UBioSFHandler_MessageBox*>(panel->m_DefaultHandler);
    for (unsigned i = 0; i < panel->ScriptHandlers.Count(); ++i)
        if (UBioSFHandler* h = panel->ScriptHandlers.GetData()[i]; h && h->IsA(cls)) return static_cast<UBioSFHandler_MessageBox*>(h);
    return nullptr;
}

bool DelegateOf(UBioSFHandler_MessageBox const* handler, UObject** object, char const** function) {
    FScriptDelegate const& d = handler->__InputCallback__Delegate;
    char const* fn = d.FunctionName.GetName();
    if (!fn || d.FunctionName.Number != 0 || !strcmp(fn, "None")) return false;
    *object = d.Object, *function = fn;
    return true;
}

bool OnItsOwnClock(UBioSFHandler_MessageBox const* handler) {
    UObject* object = nullptr;
    char const* function = nullptr;
    return handler && handler->__UpdateCallback__Delegate.Object && !DelegateOf(handler, &object, &function);
}

bool Find(Match const& match, Box* out) {
    for (UBioSFPanel* p : flash::Panels("MessageBox")) {
        UBioSFHandler_MessageBox* h = HandlerOf(p);
        UObject* object = nullptr;
        char const* function = nullptr;
        if (!h || !DelegateOf(h, &object, &function) || !match(object, function)) continue;
        if (out) *out = {p, h, object};
        return true;
    }
    return false;
}

bool FindTop(Match const& match, Box* out) {
    std::vector<UBioSFPanel*> const panels = flash::Panels("MessageBox");
    for (auto it = panels.rbegin(); it != panels.rend(); ++it) {
        UBioSFHandler_MessageBox* h = HandlerOf(*it);
        UObject* object = nullptr;
        char const* function = nullptr;
        if (!h || !DelegateOf(h, &object, &function) || !match(object, function)) continue;
        if (out) *out = {*it, h, object};
        return true;
    }
    return false;
}

UBioSFPanel* AnyUp() {
    for (UBioSFPanel* p : flash::Panels("MessageBox"))
        if (p && !p->bToBeRemoved) return p;
    return nullptr;
}

std::string BoxesText() {
    std::string out;
    for (UBioSFPanel* p : flash::Panels("MessageBox")) {
        UBioSFHandler_MessageBox* h = HandlerOf(p);
        if (!out.empty()) out += ", ";
        if (!h) {
            out += "a box with no message box handler";
            continue;
        }
        FScriptDelegate const& d = h->__InputCallback__Delegate;
        char const* fn = d.FunctionName.GetName();
        char const* cls = d.Object && d.Object->Class ? d.Object->Class->Name.GetName() : nullptr;
        out += std::string("a box delegating to ") + (cls ? cls : "none") + "." + (fn ? fn : "None") + " (context " + std::to_string(h->nInputCallbackContext) + ")";
    }
    return out.empty() ? "no MessageBox panel" : out;
}

void Press(UBioSFHandler_MessageBox* handler, uint8_t button) {
    auto* command = reinterpret_cast<CommandFn>((*reinterpret_cast<void***>(handler))[kCommandSlot]);
    TArray<FString> arguments;
    command(handler, button, &arguments);
}

void Dismiss(UBioSFPanel* panel, char const* over) {
    if (!panel) return;
    if (UBioSFHandler_MessageBox* h = HandlerOf(panel)) return Press(h, kNoAnswer);
    mecoop::Log("msgbox: WARNING a box panel over %s has no box handler: removed by RemovePanel alone (its mode 7 entry may stay)", over);
    flash::ClosePanel(panel);
}

}
