// Copyright © 2026 Konstantin Köppe and Dominik König (Mellow Fellows) and contributors (see CONTRIBUTORS)
// SPDX-License-Identifier: LicenseRef-MellowFellows-Noncommercial-1.0
// See LICENSE.md.
#include "menu_lock.hpp"

#include <windows.h>

#include <cstring>
#include <string>

#include "common/engine.hpp"
#include "core/base/log.hpp"
#include "core/ui/biosf.hpp"
#include "core/lockstep/lockstep.hpp"
#include "net.hpp"
#include "text.hpp"

using namespace mecoop;
using flash::CallParams;
using flash::Movie;
using flash::Value;

namespace menu_lock {
namespace {

char const* Label() {
    static std::string const label = text::U(text::GameId::PartnerCommands);
    return label.c_str();
}
constexpr char kBlank[] = " ";
constexpr char kInstalled[] = "mecoop_lockInstalled";
double const g_token = static_cast<double>(GetTickCount64() % 1000000000ull) + 1;

struct Wrapped {
    char const* name;
    flash::FunctionBody body;
    flash::Function* function;
};

std::string Mark(int page) {
    return "mecoop_lock" + std::to_string(page);
}

struct Args {
    alignas(Value) unsigned char raw[sizeof(Value) * 20] = {};
    unsigned count = 0;
    explicit Args(CallParams const& call) : count(call.count < 20 ? call.count : 20) {
        if (call.args && count) memcpy(raw, call.args, sizeof(Value) * count);
    }
    Value* at(unsigned i) { return reinterpret_cast<Value*>(raw) + i; }
    void SetBool(unsigned i, bool b) {
        if (i >= count) return;
        Value* v = at(i);
        v->iface = nullptr, v->type = Value::Boolean, v->pad = 0, v->data = nullptr, v->boolean = b;
    }
    void SetText(unsigned i, char const* text) {
        if (i >= count) return;
        Value* v = at(i);
        v->iface = nullptr, v->type = Value::String, v->pad = 0, v->text = text;
    }
    Value const* data() const { return reinterpret_cast<Value const*>(raw); }
};

int PageOf(CallParams const& call) {
    return call.count && call.args ? static_cast<int>(call.args[0].AsNumber(-1)) : -1;
}

void CallOriginal(Movie const& movie, char const* name, CallParams const& call, Args const& args) {
    std::string const original = std::string("mecoop_") + name;
    movie.Invoke(original.c_str(), call.result, args.data(), args.count);
}

unsigned g_lines = 0;

void CreateMapPowerList(Movie const& movie, CallParams const& call) {
    Args args(call);
    int const page = PageOf(call);
    if (page >= 0 && call.count >= 4) {
        std::string const mark = Mark(page);
        if (call.args[2].AsBool()) {
            if (movie.Bool(mark.c_str())) movie.Set(mark.c_str(), Value(false));
        } else if (movie.Bool(mark.c_str())) {
            args.SetBool(2, true);
            args.SetText(3, Label());
        }
    }
    CallOriginal(movie, "CreateMapPowerList", call, args);
}

void PopulateMapPowerItem(Movie const& movie, CallParams const& call) {
    Args args(call);
    int const page = PageOf(call);
    if (page >= 0 && call.count >= 11 && movie.Bool(Mark(page).c_str())) {
        args.SetBool(3, false);
        args.SetBool(10, true);
    }
    CallOriginal(movie, "PopulateMapPowerItem", call, args);
}

void ChangeSelectedWeapon(Movie const& movie, CallParams const& call) {
    Args args(call);
    int const page = PageOf(call);
    if (page >= 0 && call.count >= 17 && !call.args[15].AsBool() && movie.Bool(Mark(page).c_str())) {
        args.SetBool(15, true);
        args.SetText(16, kBlank);
    }
    CallOriginal(movie, "ChangeSelectedWeapon", call, args);
}

Wrapped g_wrapped[] = {
    {"CreateMapPowerList", &CreateMapPowerList, nullptr},
    {"PopulateMapPowerItem", &PopulateMapPowerItem, nullptr},
    {"ChangeSelectedWeapon", &ChangeSelectedWeapon, nullptr},
};

}

UBioSFHandler_HUD* HudHandler() {
    UBioSFPanel* panel = flash::FindPanel("HUD");
    for (unsigned i = 0; panel && i < panel->ScriptHandlers.Count(); ++i)
        if (UBioSFHandler* h = panel->ScriptHandlers.GetData()[i]; h && h->IsA(UBioSFHandler_HUD::StaticClass()))
            return static_cast<UBioSFHandler_HUD*>(h);
    return nullptr;
}

Movie HudMovie() {
    UBioSFHandler_HUD* hud = HudHandler();
    return hud ? Movie::Of(hud->oPanel) : Movie();
}

namespace {

bool Locked(APawn* pawn) {
    if (!pawn) return false;
    bool commanded = false;
    for (int slot = 1; slot <= net::kPlayerSlots; ++slot)
        commanded |= net::PartnersCompanion(slot) != nullptr;
    if (commanded) return net::PlayerSlotOf(pawn) != 0;
    if (!net::InHostsWorld()) return false;
    if (net::PlayingOurCompanion()) {
        APlayerController* pc = LocalPlayerController();
        return pc && pawn != pc->Pawn;
    }
    return true;
}

}

void OnPage(UBioSFHandler_HUD* hud, APawn* pawn, int page) {
    if (!hud || page < 0 || page > 2 || hud != HudHandler()) return;
    Movie const movie = HudMovie();
    if (!movie || movie.Number(kInstalled, -1) != g_token) return;
    bool const lock = Locked(pawn);
    std::string const mark = Mark(page);
    if (movie.Bool(mark.c_str()) != lock) {
        movie.Set(mark.c_str(), Value(lock));
        if (g_lines++ < 60) Log("menu lock: page %d %s (%s)", page, lock ? "locked: partner commands" : "unlocked", FullName(pawn).c_str());
    }
}

void FrameStart() {
    Movie const movie = HudMovie();
    if (!movie || movie.Number(kInstalled, -1) == g_token) return;
    for (Wrapped const& w : g_wrapped)
        if (!movie.Defined(w.name)) return;
    bool const stale = movie.Number(kInstalled, 0) != 0;
    for (Wrapped& w : g_wrapped) {
        if (!w.function) w.function = new flash::Function(w.body);
        std::string const original = std::string("mecoop_") + w.name;
        if (!movie.Defined(original.c_str())) movie.Copy(w.name, original.c_str());
        Value fn;
        movie.CreateFunction(&fn, w.function);
        movie.Set(w.name, fn);
    }
    movie.Set(kInstalled, Value(g_token));
    g_lines = 0;
    Log("menu lock: the HUD movie's three menu functions wrapped%s", stale ? " (over an earlier module's wraps)" : "");
}

void Uninstall() {
    for (UBioSFPanel* panel : flash::Panels("HUD")) {
        Movie const movie = Movie::Of(panel);
        if (!movie || !movie.Defined(kInstalled)) continue;
        for (Wrapped const& w : g_wrapped) {
            std::string const original = std::string("mecoop_") + w.name;
            if (!movie.Defined(original.c_str())) continue;
            movie.Copy(original.c_str(), w.name);
            movie.Set(original.c_str(), Value());
        }
        for (int page = 0; page < 3; ++page) movie.Set(Mark(page).c_str(), Value(false));
        movie.Set(kInstalled, Value());
        Log("menu lock: the HUD movie's own menu functions given back");
    }
}

}
