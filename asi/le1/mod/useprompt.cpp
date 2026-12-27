// Copyright © 2026 Konstantin Köppe and Dominik König (Mellow Fellows) and contributors (see CONTRIBUTORS)
// SPDX-License-Identifier: LicenseRef-MellowFellows-Noncommercial-1.0
// See LICENSE.md.
#include "useprompt.hpp"

#include <windows.h>

#include <cstring>
#include <string>
#include <utility>
#include <vector>

#include "common/engine.hpp"
#include "core/base/log.hpp"
#include "core/base/objref.hpp"
#include "core/ui/biosf.hpp"
#include "core/lockstep/kismet.hpp"
#include "kismet_reach.hpp"
#include "menu_lock.hpp"
#include "net.hpp"
#include "ownsteps.hpp"
#include "text.hpp"

using namespace mecoop;
using flash::CallParams;
using flash::Movie;
using flash::Value;

namespace useprompt {
namespace {

constexpr unsigned kTip = 7, kShowA = 8, kDim = 9, kArgs = 13;
char const* Text() {
    static std::string const shown = text::U(text::Id::ShepardOnly);
    return shown.c_str();
}
constexpr char kFunction[] = "UpdateTargetStatus";
constexpr char kOriginal[] = "mecoop_UpdateTargetStatus";
constexpr char kFlag[] = "mecoop_shepardOnly";
constexpr char kInstalled[] = "mecoop_usePromptInstalled";
double const g_token = static_cast<double>(GetTickCount64() % 1000000000ull) + 1;

flash::Function* g_function = nullptr;

struct {
    ObjRef<> target;
    std::string path;
    bool on = false;
    bool reached = false;
    unsigned calls = 0;
    ULONGLONG since = 0;
    unsigned lines = 0;
} g_state;
constexpr unsigned kLines = 60;

struct Args {
    alignas(Value) unsigned char raw[sizeof(Value) * kArgs] = {};
    explicit Args(CallParams const& call) { memcpy(raw, call.args, sizeof(Value) * kArgs); }
    Value* at(unsigned i) { return reinterpret_cast<Value*>(raw) + i; }
    Value const* data() const { return reinterpret_cast<Value const*>(raw); }
};

bool HasTip(Value const& tip) {
    if (tip.Kind() == Value::String) return !tip.Text().empty();
    if (tip.Kind() != Value::StringW || !tip.data) return false;
    wchar_t const* t = (tip.type & Value::Managed) ? *static_cast<wchar_t const* const*>(tip.data) : static_cast<wchar_t const*>(tip.data);
    return t && *t;
}

void UpdateTargetStatus(Movie const& movie, CallParams const& call) {
    if (call.count < kArgs || !call.args || !movie.Bool(kFlag) || !HasTip(call.args[kTip])) {
        movie.Invoke(kOriginal, call.result, call.args, call.count);
        return;
    }
    Args args(call);
    Value* tip = args.at(kTip);
    tip->iface = nullptr, tip->type = Value::String, tip->pad = 0, tip->text = Text();
    Value* dim = args.at(kDim);
    dim->iface = nullptr, dim->type = Value::Boolean, dim->pad = 0, dim->data = nullptr, dim->boolean = true;
    Value* showA = args.at(kShowA);
    showA->iface = nullptr, showA->type = Value::Boolean, showA->pad = 0, showA->data = nullptr, showA->boolean = false;
    ++g_state.calls;
    if (!g_state.reached) {
        g_state.reached = true;
        Log("use prompt: the HUD's call carries \"Shepard only\" (dimmed); the game's own tip \"%s\", dimmed %d, status %d",
            call.args[kTip].Text().c_str(), call.args[kDim].AsBool() ? 1 : 0, static_cast<int>(call.args[10].AsNumber(-1)));
    }
    movie.Invoke(kOriginal, call.result, args.data(), kArgs);
}

bool Install(Movie const& movie) {
    if (movie.Number(kInstalled, -1) == g_token) return true;
    if (!movie.Defined(kFunction)) return false;
    bool const stale = movie.Number(kInstalled, 0) != 0;
    if (!g_function) g_function = new flash::Function(&UpdateTargetStatus);
    if (!movie.Defined(kOriginal)) movie.Copy(kFunction, kOriginal);
    Value fn;
    movie.CreateFunction(&fn, g_function);
    movie.Set(kFunction, fn);
    movie.Set(kFlag, Value(false));
    movie.Set(kInstalled, Value(g_token));
    g_state = {};
    Log("use prompt: the HUD movie's UpdateTargetStatus wrapped%s", stale ? " (over an earlier module's wrap)" : "");
    return true;
}

}

bool Talks(ABioPlayerController* pc, AActor* selection) {
    if (!selection->IsA(APawn::StaticClass()) || !selection->oBioComponent || !selection->oBioComponent->IsA(UBioActorBehavior::StaticClass())) return false;
    UBioActorBehavior_execIsCombatSelectable_Parms combat;
    combat.pPlayerController = pc;
    CallFunction(selection->oBioComponent, L"IsCombatSelectable", &combat, true);
    UBioActorBehavior_execIsWithinUseRange_Parms range;
    range.vRefLocation = pc->Pawn->Location;
    CallFunction(selection->oBioComponent, L"IsWithinUseRange", &range, true);
    if (combat.ReturnValue || !range.ReturnValue) return false;
    for (unsigned i = 0; i < selection->GeneratedEvents.Count(); ++i) {
        USequenceEvent* event = selection->GeneratedEvents.GetData()[i];
        if (!event || !event->bEnabled || !event->IsA(UBioSeqEvt_OnPlayerActivate::StaticClass())) continue;
        bool linked = false;
        for (unsigned k = 0; k < event->OutputLinks.Count() && !linked; ++k) linked = event->OutputLinks.GetData()[k].Links.Count() > 0;
        if (!linked) continue;
        USequenceEvent_execCheckActivate_Parms check;
        check.InOriginator = selection;
        check.InInstigator = pc->Pawn;
        check.bTest = 1;
        CallFunction(event, L"CheckActivate", &check, true);
        if (check.ReturnValue) return true;
    }
    return false;
}

namespace {

struct {
    ObjRef<> object;
    ObjRef<> minigame;
} g_walk;

UObject* Minigame(ABioArtPlaceable* placeable, bool cached) {
    if (!cached) return kismet::KismetReaches(placeable, UBioSeqAct_MiniGame::StaticClass());
    if (!g_walk.object.Get() || !g_walk.object.Is(placeable)) {
        g_walk.object = placeable;
        g_walk.minigame = kismet::KismetReaches(placeable, UBioSeqAct_MiniGame::StaticClass());
    }
    return g_walk.minigame.Get();
}

}

UObject* ShepardsUse(ABioArtPlaceable* placeable, bool cached) {
    if (!placeable) return nullptr;
    if (UObject* minigame = Minigame(placeable, cached); minigame && !ownsteps::IsTimedTask(minigame)) return minigame;
    for (unsigned i = 0; i < placeable->GeneratedEvents.Count(); ++i)
        if (USequenceEvent* e = placeable->GeneratedEvents.GetData()[i];
            e && e->IsA(UBioSeqEvt_ArtPlaceableUsed::StaticClass()) && e->WhoTriggers == 0)
            return e;
    return nullptr;
}

namespace {

bool ObjectShepardOnly(ABioPlayerController* pc, ABioArtPlaceable* placeable) {
    UBioArtPlaceableBehavior* behavior = placeable->m_oBehavior;
    if (!behavior) return false;
    UBioActorBehavior_execIsWithinUseRange_Parms range;
    range.vRefLocation = pc->Pawn->Location;
    CallFunction(behavior, L"IsWithinUseRange", &range, true);
    if (!range.ReturnValue) return false;
    UBioArtPlaceableBehavior_eventIsInteractive_Parms interactive;
    CallFunction(behavior, L"IsInteractive", &interactive, true);
    return interactive.ReturnValue && ShepardsUse(placeable, true);
}

}

bool ShepardOnly(ABioPlayerController* pc, AActor* selection) {
    if (!pc || !pc->Pawn || !selection) return false;
    if (selection->IsA(ABioArtPlaceable::StaticClass())) return ObjectShepardOnly(pc, static_cast<ABioArtPlaceable*>(selection));
    return false;
}

void FrameStart() {
    Movie const movie = menu_lock::HudMovie();
    if (!movie || !Install(movie)) return;
    AActor* target = nullptr;
    if (net::ClientInSession() && net::InHostsWorld() && net::PlayingOurCompanion()) {
        auto* pc = static_cast<ABioPlayerController*>(LocalPlayerController());
        AActor* selection = pc && pc->m_oPlayerSelection ? pc->m_oPlayerSelection->m_oCurrentSelectionTarget : nullptr;
        if (selection && ShepardOnly(pc, selection)) target = selection;
    }
    bool const on = target != nullptr;
    if (on == g_state.on && (!on || g_state.target.Is(target))) return;
    if (g_state.on && g_state.lines++ < kLines)
        Log("use prompt: \"Shepard only\" off for %s (%u calls of the HUD's in %.1f s)", g_state.path.c_str(), g_state.calls,
            (GetTickCount64() - g_state.since) / 1000.0);
    g_state.path = on ? kismet::PathOf(target) : std::string();
    if (on && g_state.lines++ < kLines) Log("use prompt: \"Shepard only\" for %s", g_state.path.c_str());
    if (movie.Bool(kFlag) != on) movie.Set(kFlag, Value(on));
    g_state.on = on, g_state.target = target, g_state.reached = false, g_state.calls = 0, g_state.since = GetTickCount64();
}

void Uninstall() {
    for (UBioSFPanel* panel : flash::Panels("HUD")) {
        Movie const movie = Movie::Of(panel);
        if (!movie || !movie.Defined(kInstalled)) continue;
        if (movie.Defined(kOriginal)) {
            movie.Copy(kOriginal, kFunction);
            movie.Set(kOriginal, Value());
        }
        movie.Set(kFlag, Value());
        movie.Set(kInstalled, Value());
        Log("use prompt: the HUD movie's own UpdateTargetStatus given back");
    }
}

}
