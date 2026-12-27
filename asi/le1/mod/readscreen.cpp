// Copyright © 2026 Konstantin Köppe and Dominik König (Mellow Fellows) and contributors (see CONTRIBUTORS)
// SPDX-License-Identifier: LicenseRef-MellowFellows-Noncommercial-1.0
// See LICENSE.md.
#include "readscreen.hpp"

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <utility>

#include "common/engine.hpp"
#include "core/base/loader_guard.hpp"
#include "core/base/log.hpp"
#include "core/ui/biosf.hpp"
#include "core/lockstep/lockstep.hpp"
#include "net.hpp"
#include "screens.hpp"

using namespace mecoop;

namespace readscreen {

namespace {

constexpr uintptr_t kDispatchReturnRva = 0x1a4085;
constexpr size_t kCommandSlot = 0x318 / 8;

bool g_counting = false;
std::vector<Sent> g_sent;
bool g_picture = false;
unsigned g_swallowed = 0;
unsigned g_lines = 0;
unsigned g_depth = 0;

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

}

bool Install(Slot& s, CommandFn hook) {
    if (!loaderguard::Available())
        return Log("%s: WARNING the loader has no MECoopLoaderEnter/Leave (older loader): the command function not wrapped", s.name), false;
    if (s.slot) return true;
    auto** slot = reinterpret_cast<void**>(Base() + s.slotRva);
    if (reinterpret_cast<uintptr_t>(*slot) != Base() + s.fnRva)
        return Log("%s: WARNING the handler's command slot holds rva 0x%llx, not the supported build's 0x%llx (another module's wrap?): not wrapped", s.name,
                   static_cast<unsigned long long>(reinterpret_cast<uintptr_t>(*slot) - Base()), static_cast<unsigned long long>(s.fnRva)),
               false;
    s.original = reinterpret_cast<CommandFn>(*slot);
    if (!WriteSlot(slot, reinterpret_cast<void*>(hook))) return Log("%s: WARNING the handler's command slot couldn't be written", s.name), false;
    s.slot = slot;
    Log("%s: the handler's command function wrapped (its slot at rva 0x%llx)", s.name, static_cast<unsigned long long>(s.slotRva));
    return true;
}

void Uninstall(Slot& s, CommandFn hook) {
    if (!s.slot) return;
    if (*s.slot == reinterpret_cast<void*>(hook)) WriteSlot(s.slot, reinterpret_cast<void*>(s.original));
    else Log("%s: WARNING the handler's command slot holds another wrap than ours at our unwrap: left as it is", s.name);
    s.slot = nullptr;
}

bool InCommand() {
    return g_depth > 0;
}

bool FromDispatch(void const* returnAddress) {
    return reinterpret_cast<uintptr_t>(returnAddress) == Base() + kDispatchReturnRva;
}

void OnCommand(Screen& s, UObject* handlerObject, uint8_t command, TArray<FString>* arguments, bool dispatch) {
    auto* h = static_cast<UBioSFHandler*>(handlerObject);
    bool const outermost = s.depth == 0;
    std::vector<std::string> const args = Arguments(arguments);
    UBioSFPanel* const panel = h ? h->oPanel : nullptr;
    char const* const name = s.name ? s.name(command) : "?";
    if (g_picture && dispatch) {
        ++g_swallowed;
        if (g_lines++ < 2000)
            Log("%s: our picture's command %u (%s, %s) swallowed: our handler shows the host's view already", s.slot.name, command, name, ArgsText(args).c_str());
        return;
    }
    bool const driven = lockstep::Driven();
    bool const own = command == s.start || (s.own && s.own(command));
    if (driven && outermost && dispatch && !screens::Applying() && !own && s.catchClick && s.catchClick(h, command, args)) return;
    if (driven && outermost && !dispatch && !screens::Applying() && screens::ReadingCopy(panel, s.page)) {
        Log("%s: WARNING a command %u (%s, %s) into our copy of the host's screen from no click and no run of ours: a divergence", s.slot.name, command, name,
            ArgsText(args).c_str());
        if (!std::exchange(s.ownLogged, true)) net::Diverged("a command of our own into our copy of the host's reading screen");
    }
    if (outermost && g_counting) g_sent.push_back({command, args});
    bool const followed = outermost && !driven && screens::Follows(s.page);
    ++s.depth, ++g_depth;
    s.slot.original(handlerObject, command, arguments);
    --s.depth, --g_depth;
    if (!outermost) return;
    if (command == s.start) s.ownLogged = false;
    if (s.ran) s.ran(h, command, args, driven);
    if (!driven) {
        if (command == s.start) {
            screens::OnReadingStart(s.page);
        } else if (!own && (!s.recordable || s.recordable(h, command, args))) {
            screens::Recorded const r = screens::RecordReading(s.page, s.call, command, args, followed);
            if (s.recorded) s.recorded(h, command, args, r.done, r.world, r.gap, r.item);
        }
    }
    if (g_lines++ < 2000)
        Log("%s: command %u (%s, %s) %s%s", s.slot.name, command, name, ArgsText(args).c_str(), dispatch ? "from its movie" : "from a call of ours or a module's",
            driven && screens::Applying() ? ", our run of the host's" : "");
}

Counting::Counting() {
    g_counting = true, g_sent.clear();
}
Counting::~Counting() {
    g_counting = false;
}

std::vector<Sent> const& SentNow() {
    return g_sent;
}

bool SameSent(std::vector<Sent> const& expect, char const** why) {
    if (g_sent.size() != expect.size()) return *why = "another number of commands", false;
    for (size_t i = 0; i < expect.size(); ++i) {
        if (g_sent[i].command != expect[i].command) return *why = "another command", false;
        if (!expect[i].args.empty() && g_sent[i].args != expect[i].args) return *why = "other arguments", false;
    }
    return true;
}

std::string SentText(std::vector<Sent> const& sent) {
    std::string out;
    for (Sent const& s : sent) out += (out.empty() ? "" : ", ") + std::to_string(s.command) + "(" + ArgsText(s.args) + ")";
    return out.empty() ? "none" : out;
}

PictureScope::PictureScope() {
    g_picture = true;
}
PictureScope::~PictureScope() {
    g_picture = false;
}

unsigned Swallowed() {
    return g_swallowed;
}

void ShowTabs(flash::Movie const& m, bool show) {
    Invoke(m, "_root.ShowCats", show);
}

void NewSession() {
    g_lines = 0;
}

void ToSlot(UBioSFHandler* h, uint8_t command, std::vector<std::string> const& args) {
    TArray<FString> list;
    for (std::string const& a : args) list.Add(FString(FromUtf8(a).c_str()));
    auto* fn = reinterpret_cast<CommandFn>((*reinterpret_cast<void***>(h))[kCommandSlot]);
    fn(h, command, &list);
}

std::vector<std::string> Arguments(TArray<FString> const* list) {
    std::vector<std::string> out;
    for (unsigned i = 0; list && i < list->Count() && i < mecoop::record::kMaxScreenArguments; ++i) {
        FString const& a = list->GetData()[i];
        std::string text = a.Length() ? ToUtf8(std::wstring_view(*a, a.Length())) : std::string();
        if (text.size() > mecoop::record::kMaxScreenArgument) text.resize(mecoop::record::kMaxScreenArgument);
        out.push_back(std::move(text));
    }
    return out;
}

std::string ArgsText(std::vector<std::string> const& args) {
    std::string out;
    for (std::string const& a : args) out += (out.empty() ? "\"" : " \"") + a + "\"";
    return out.empty() ? "no arguments" : out;
}

bool ParseInt(std::string const& s, int* out) {
    if (s.empty()) return false;
    char* end = nullptr;
    long const v = strtol(s.c_str(), &end, 10);
    if (!end || *end) return false;
    *out = static_cast<int>(v);
    return true;
}

int Int(flash::Movie const& m, char const* path, int fallback) {
    double const d = m.Number(path, fallback);
    return std::isfinite(d) ? static_cast<int>(d) : fallback;
}

void Invoke(flash::Movie const& m, char const* fn) {
    flash::Value result;
    m.Invoke(fn, &result);
}
void Invoke(flash::Movie const& m, char const* fn, int arg) {
    flash::Value a(arg), result;
    m.Invoke(fn, &result, &a, 1);
}
void Invoke(flash::Movie const& m, char const* fn, bool arg) {
    flash::Value a(arg), result;
    m.Invoke(fn, &result, &a, 1);
}

ABioWorldInfo* World() {
    APlayerController* pc = LocalPlayerController();
    AWorldInfo* w = pc ? pc->WorldInfo : nullptr;
    return w && w->IsA(ABioWorldInfo::StaticClass()) ? static_cast<ABioWorldInfo*>(w) : nullptr;
}

UBioSFPanel* Panel(char const* tag) {
    for (UBioSFPanel* p : flash::Panels(tag))
        if (p && !p->bToBeRemoved) return p;
    return nullptr;
}

UBioSFHandler* Handler(UBioSFPanel* panel, int id, UClass* cls) {
    for (unsigned i = panel ? panel->ScriptHandlers.Count() : 0; i > 0; --i)
        if (UBioSFHandler* h = panel->ScriptHandlers.GetData()[i - 1]; h && h->nHandlerID == id) return cls && h->IsA(cls) ? h : nullptr;
    return nullptr;
}

bool ListBuilt(UBioSFPanel* panel) {
    flash::Movie const movie = panel ? flash::Movie::Of(panel) : flash::Movie();
    return movie && Int(movie, "_root.itemSlider.totalBlocks", 0) > 0;
}

}
