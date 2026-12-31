// Copyright © 2026 Konstantin Köppe and Dominik König (Mellow Fellows) and contributors (see CONTRIBUTORS)
// SPDX-License-Identifier: LicenseRef-MellowFellows-Noncommercial-1.0
// See LICENSE.md.
#include "loadscreen.hpp"

#include <windows.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <string>
#include <utility>

#include "common/engine.hpp"
#include "core/base/log.hpp"
#include "common/module_api.hpp"
#include "core/ui/gfx.hpp"
#include "core/ui/moviedraw.hpp"
#include "movie.hpp"
#include "net.hpp"
#include "ui/mark.hpp"
#include "text.hpp"

using namespace mecoop;

namespace loadscreen {
namespace {

using flash::Movie;
using flash::Value;

constexpr uintptr_t kGfxEngineRva = 0x1799458;
constexpr size_t kRtGuiOffset = 0x28c, kTipWidgetOffset = 0x10, kWidgetMovieOffset = 0x10, kWidgetVisibleOffset = 0x1c;
constexpr uintptr_t kTipWidgetVtableRva = 0x142b738, kMovieVtableRva = 0x144d808;

void* TipMovie(bool* shown, BYTE** widgetOut = nullptr) {
    uintptr_t base = reinterpret_cast<uintptr_t>(GetModuleHandleW(nullptr));
    auto* engine = *reinterpret_cast<BYTE**>(base + kGfxEngineRva);
    if (!engine) return nullptr;
    BYTE* manager;
    memcpy(&manager, engine + kRtGuiOffset, sizeof manager);
    if (!manager) return nullptr;
    auto* widget = *reinterpret_cast<BYTE**>(manager + kTipWidgetOffset);
    if (!widget || *reinterpret_cast<uintptr_t*>(widget) != base + kTipWidgetVtableRva) return nullptr;
    void* movie = *reinterpret_cast<void**>(widget + kWidgetMovieOffset);
    if (!movie || *reinterpret_cast<uintptr_t*>(movie) != base + kMovieVtableRva) return nullptr;
    *shown = *reinterpret_cast<int*>(widget + kWidgetVisibleOffset) != 0;
    if (widgetOut) *widgetOut = widget;
    return movie;
}

constexpr uintptr_t kLoadMovieManagerRva = 0x17813f8;
constexpr uintptr_t kMapLoadCallerRva = 0x3c5457;

USFXLoadMovieManager* LoadMovieManager() {
    uintptr_t base = reinterpret_cast<uintptr_t>(GetModuleHandleW(nullptr));
    auto* manager = *reinterpret_cast<USFXLoadMovieManager**>(base + kLoadMovieManagerRva);
    return manager && manager->IsA(USFXLoadMovieManager::StaticClass()) ? manager : nullptr;
}

constexpr char const* kClip = "mecoopCredit";
constexpr char const* kVisible = "mecoopCredit._visible";
constexpr char const* kShift = "mecoopCredit._x";
constexpr double kSessionShift = 132;
ULONGLONG g_nextLook = 0;
bool g_warned = false, g_hookChecked = false, g_managerWarned = false;
bool g_mayShow = true;
bool g_mapScreen = false;

constexpr uintptr_t kStopCountRva = 0x1780d1c;
constexpr int kHeldCount = 60;
struct Hold {
    bool on = false;
    int left = 0;
    double sinceMs = 0;
} g_hold;

constexpr uintptr_t kWorldDrawnRva = 0x16516b0;

int* StopCount() { return reinterpret_cast<int*>(reinterpret_cast<uintptr_t>(GetModuleHandleW(nullptr)) + kStopCountRva); }

double NowMs() { return static_cast<double>(GetTickCount64()); }

void HoldStep() {
    if (!g_hold.on && !g_mapScreen) return;
    USFXLoadMovieManager* const manager = LoadMovieManager();
    bool const playing = manager && manager->PlaybackState == 1;
    int* const count = StopCount();
    if (g_hold.on && !playing) return LetGo("the game took it down itself");
    if (!playing || *count <= 0) return;
    if (char const* why = net::StartScreenEnds()) return LetGo(why);
    if (!g_hold.on) {
        g_hold = {true, *count, NowMs()};
        Log("loadscreen: our loading screen stays up until our replay is where the host's went down (the game's own count: %d draws)", *count);
    } else {
        g_hold.left -= std::max(0, kHeldCount - *count);
    }
    *count = kHeldCount;
}

struct Decision {
    bool applied = false;
    bool mapLoad = false;
    char const* why = nullptr;
} g_decision;

std::string At(char const* name, char const* member) {
    return std::string(kClip) + "." + name + "." + member;
}

void Call(Movie const& movie, std::string const& path, std::initializer_list<double> numbers) {
    Value args[6];
    unsigned n = 0;
    for (double v : numbers) args[n++] = Value(v);
    movie.Invoke(path.c_str(), nullptr, args, n);
}

void RoundRect(Movie const& movie, std::string const& clip, double x, double y, double w, double h, double r) {
    Call(movie, clip + ".moveTo", {x + r, y});
    Call(movie, clip + ".lineTo", {x + w - r, y});
    Call(movie, clip + ".curveTo", {x + w, y, x + w, y + r});
    Call(movie, clip + ".lineTo", {x + w, y + h - r});
    Call(movie, clip + ".curveTo", {x + w, y + h, x + w - r, y + h});
    Call(movie, clip + ".lineTo", {x + r, y + h});
    Call(movie, clip + ".curveTo", {x, y + h, x, y + h - r});
    Call(movie, clip + ".lineTo", {x, y + r});
    Call(movie, clip + ".curveTo", {x, y, x + r, y});
}

std::string Clip(Movie const& movie, std::string const& parent, char const* name, int depth) {
    Value args[2];
    args[0] = Value(name), args[1] = Value(depth);
    movie.Invoke((parent + ".createEmptyMovieClip").c_str(), nullptr, args, 2);
    return parent + "." + name;
}

double Text(Movie const& movie, char const* name, int depth, double x, double y, std::string const& html) {
    Value args[6];
    args[0] = Value(name), args[1] = Value(depth), args[2] = Value(x), args[3] = Value(y), args[4] = Value(900.0), args[5] = Value(80.0);
    movie.Invoke((std::string(kClip) + ".createTextField").c_str(), nullptr, args, 6);
    movie.Set(At(name, "embedFonts").c_str(), Value(true));
    movie.Set(At(name, "html").c_str(), Value(true));
    movie.Set(At(name, "selectable").c_str(), Value(false));
    movie.Set(At(name, "htmlText").c_str(), Value(html.c_str()));
    return movie.Number(At(name, "textWidth").c_str());
}

void Draw(Movie const& movie) {
    Value args[2];
    args[0] = Value(kClip), args[1] = Value(100);
    movie.Invoke("createEmptyMovieClip", nullptr, args, 2);
    std::string root = kClip;

    constexpr double kTop = 540, kLogo = 132, kGap = 32, kLineY = kTop - 40;
    std::string line = Clip(movie, root, "line", 1);
    constexpr int kSegments = 40;
    for (int i = 0; i < kSegments; ++i) {
        double t = (i + 0.5) / kSegments, alpha = 55 * (1 - std::abs(2 * t - 1));
        Call(movie, line + ".lineStyle", {1, 0x7FD4F5, alpha});
        Call(movie, line + ".moveTo", {340 + 600.0 * i / kSegments, kLineY});
        Call(movie, line + ".lineTo", {340 + 600.0 * (i + 1) / kSegments, kLineY});
    }

    double w1 = Text(movie, "title", 10, 0, 0, "<font face='$BioMass' size='40' color='#EEF8FB' letterspacing='6'>ME-COOP</font>");
    double w2 = Text(movie, "who", 11, 0, 0,
                     "<font face='$Myriad' size='18' color='#A9D2E3'>" + moviedraw::Html(text::W(text::GameId::LoadCredit)) + "</font>");
    double w3 = Text(movie, "site", 12, 0, 0, "<font face='$Myriad' size='34' color='#FBEBCD'><b>mellow-fellows.eu</b></font>");
    double width = kLogo + kGap + std::max(w1, std::max(w2, w3));
    double x0 = 640 - width / 2, tx = x0 + kLogo + kGap;
    movie.Set(At("title", "_x").c_str(), Value(tx)), movie.Set(At("title", "_y").c_str(), Value(kTop - 2));
    movie.Set(At("who", "_x").c_str(), Value(tx)), movie.Set(At("who", "_y").c_str(), Value(kTop + 52));
    movie.Set(At("site", "_x").c_str(), Value(tx)), movie.Set(At("site", "_y").c_str(), Value(kTop + 80));

    std::string halo = Clip(movie, root, "halo", 0);
    for (int i = 0; i < 6; ++i) {
        double grow = 30 - 5.0 * i;
        Call(movie, halo + ".beginFill", {0x000000, 8});
        RoundRect(movie, halo, x0 - grow, kTop - grow, width + 2 * grow, kLogo + 2 * grow, 18 + grow / 2);
        Call(movie, halo + ".endFill", {});
    }

    std::string tile = Clip(movie, root, "tile", 2);
    Call(movie, tile + ".beginFill", {0x0E1526, 100});
    RoundRect(movie, tile, x0, kTop, kLogo, kLogo, 12);
    Call(movie, tile + ".endFill", {});

    std::string mark = Clip(movie, root, "mark", 3);
    movie.Set((mark + "._x").c_str(), Value(x0)), movie.Set((mark + "._y").c_str(), Value(kTop));
    movie.Set((mark + "._xscale").c_str(), Value(kLogo * 100 / ui::kMarkFrame));
    movie.Set((mark + "._yscale").c_str(), Value(kLogo * 100 / ui::kMarkFrame));
    for (size_t i = 0; i < ui::kMarkShapeCount; ++i) {
        ui::DrawShape const& s = ui::kMarkShapes[i];
        if (s.mask != -1) continue;
        char name[16];
        snprintf(name, sizeof name, "s%zu", i);
        std::string shape = Clip(movie, mark, name, static_cast<int>(i) + 1);
        Call(movie, shape + ".beginFill", {static_cast<double>(s.rgb), 100});
        for (uint32_t k = s.first; k < s.first + s.count; ++k) {
            ui::DrawOp const& op = ui::kMarkOps[k];
            if (op.kind == 0) Call(movie, shape + ".moveTo", {op.x, op.y});
            else if (op.kind == 1) Call(movie, shape + ".lineTo", {op.x, op.y});
            else Call(movie, shape + ".curveTo", {op.cx, op.cy, op.x, op.y});
        }
        Call(movie, shape + ".endFill", {});
    }
    movie.Set(kVisible, Value(false));
    Log("loadscreen: our credit drawn into the loading screen's movie, hidden until a map load (%u drawing commands)",
        static_cast<unsigned>(ui::kMarkOpCount));
}

constexpr size_t kWidgetTextOffset = 0x24;
constexpr uintptr_t kThreadedRenderingRva = 0x1777740, kRenderRingRva = 0x1777770;
constexpr uintptr_t kRingTakeRva = 0xe5dd0, kRingCommitRva = 0xe5fb0, kRingWrapRva = 0xe6dc0;
constexpr uintptr_t kSetLoadTipVtableRva = 0x1320800, kSetLoadTipDestructorRva = 0xc7af30, kSetLoadTipExecuteRva = 0xc7ede0;
constexpr uintptr_t kSkipVtableRva = 0xfda788;
constexpr uintptr_t kSetTipTextRva = 0xce7de0, kSetTipShownRva = 0xce7e00;
constexpr unsigned kSetLoadTipSize = 0x24;

struct RingTake {
    void* ring;
    uint8_t* start;
    uint8_t* end;
};
using RingTakeFn = RingTake* (*)(RingTake*, void*, int);
using RingCommitFn = void (*)(RingTake*);
using SetTipTextFn = void (*)(void*, void*, int);
using SetTipShownFn = void (*)(void*, int);

constexpr size_t kOurWord = 256;

struct Word {
    bool pending = false;
    wchar_t* data = nullptr;
    int count = 0, max = 0;
    wchar_t* ours = nullptr;
} g_word;

void PutWordBack(BYTE* widget, char const* why) {
    *reinterpret_cast<wchar_t**>(widget + kWidgetTextOffset) = g_word.data;
    *reinterpret_cast<int*>(widget + kWidgetTextOffset + 8) = g_word.count;
    *reinterpret_cast<int*>(widget + kWidgetTextOffset + 12) = g_word.max;
    if (g_word.ours) (*GMalloc)->Free(g_word.ours);
    g_word = {};
    Log("loadscreen: the loading screen's own word put back (%s)", why);
}

void FillSetLoadTip(uint8_t* at, uintptr_t base, void* engine, std::wstring const& text, int subtitle) {
    *reinterpret_cast<uintptr_t*>(at) = base + kSetLoadTipVtableRva;
    *reinterpret_cast<void**>(at + 8) = engine;
    wchar_t* data = nullptr;
    int count = 0;
    if (!text.empty()) {
        count = static_cast<int>(text.size()) + 1;
        data = static_cast<wchar_t*>((*GMalloc)->Malloc(static_cast<DWORD>(count * sizeof(wchar_t)), 16));
        memcpy(data, text.c_str(), count * sizeof(wchar_t));
    }
    *reinterpret_cast<wchar_t**>(at + 0x10) = data;
    *reinterpret_cast<int*>(at + 0x18) = count;
    *reinterpret_cast<int*>(at + 0x1c) = count;
    *reinterpret_cast<int*>(at + 0x20) = subtitle;
}

bool CommandAsRead(uintptr_t base) {
    auto const* vtable = reinterpret_cast<uintptr_t const*>(base + kSetLoadTipVtableRva);
    return vtable[0] == base + kSetLoadTipDestructorRva && vtable[1] == base + kSetLoadTipExecuteRva;
}

bool SendSetLoadTip(std::wstring const& text, int subtitle) {
    uintptr_t const base = reinterpret_cast<uintptr_t>(GetModuleHandleW(nullptr));
    if (!CommandAsRead(base)) return false;
    void* engine = *reinterpret_cast<void**>(base + kGfxEngineRva);
    if (!engine) return false;
    if (*reinterpret_cast<int const*>(base + kThreadedRenderingRva) == 0) {
        alignas(8) uint8_t command[0x28] = {};
        FillSetLoadTip(command, base, engine, text, subtitle);
        reinterpret_cast<SetTipTextFn>(base + kSetTipTextRva)(engine, command + 0x10, subtitle);
        reinterpret_cast<SetTipShownFn>(base + kSetTipShownRva)(engine, 1);
        if (void* data = *reinterpret_cast<void**>(command + 0x10)) (*GMalloc)->Free(data);
        return true;
    }
    auto const take = reinterpret_cast<RingTakeFn>(base + kRingTakeRva);
    auto const commit = reinterpret_cast<RingCommitFn>(base + kRingCommitRva);
    void* const ring = reinterpret_cast<void*>(base + kRenderRingRva);
    RingTake first{};
    take(&first, ring, kSetLoadTipSize);
    if (static_cast<uint32_t>(first.end - first.start) < kSetLoadTipSize) {
        int const skip = static_cast<int>(first.end - first.start);
        if (first.start) {
            *reinterpret_cast<uintptr_t*>(first.start) = base + kSkipVtableRva;
            *reinterpret_cast<int*>(first.start + 8) = skip;
        }
        reinterpret_cast<RingCommitFn>(base + kRingWrapRva)(&first);
        RingTake second{};
        take(&second, ring, kSetLoadTipSize);
        if (second.start) FillSetLoadTip(second.start, base, engine, text, subtitle);
        commit(&second);
        Log("loadscreen: our load tip command wrapped the render ring (a skip of %d bytes before it)", skip);
        return true;
    }
    if (first.start) FillSetLoadTip(first.start, base, engine, text, subtitle);
    commit(&first);
    return true;
}

bool LoaderHasHook() {
    HMODULE loader = GetModuleHandleW(MECOOP_LOADER_FILE);
    auto* hooks = loader ? reinterpret_cast<MECoopLoaderHooksFn*>(GetProcAddress(loader, MECOOP_LOADER_HOOKS)) : nullptr;
    return hooks && (hooks() & MECOOP_HOOK_LOADINGMOVIE);
}

}

void LetGo(char const* why) {
    if (!std::exchange(g_hold.on, false)) return;
    if (int* const count = StopCount(); *count > 0) {
        USFXLoadMovieManager* const manager = LoadMovieManager();
        bool const playing = manager && manager->PlaybackState == 1;
        int const left = g_hold.left - std::max(0, kHeldCount - *count);
        *count = std::max(playing ? 1 : 0, left);
        if (*count == 0) *reinterpret_cast<int*>(reinterpret_cast<uintptr_t>(GetModuleHandleW(nullptr)) + kWorldDrawnRva) = 1;
    }
    Log("loadscreen: our loading screen no longer held after %.0f ms: %s", NowMs() - g_hold.sinceMs, why);
}

void FrameStart() {
    HoldStep();
    bool shown = false;
    BYTE* widget = nullptr;
    void* raw = TipMovie(&shown, &widget);
    if (g_word.pending && raw && !shown) {
        USFXLoadMovieManager* manager = LoadMovieManager();
        if (!manager || manager->PlaybackState != 1) PutWordBack(widget, "the loading screen is down");
    }
    if (g_mapScreen && !shown) {
        USFXLoadMovieManager* manager = LoadMovieManager();
        if (!raw || !manager || manager->PlaybackState != 1) g_mapScreen = false;
    }
    if (g_mayShow && raw && !shown) {
        USFXLoadMovieManager* manager = LoadMovieManager();
        if (!manager && !g_managerWarned)
            g_managerWarned = true, Log("loadscreen: WARNING no loading movie manager at rva 0x%llx (another build?): our credit hidden by the "
                                        "widget's state alone", static_cast<unsigned long long>(kLoadMovieManagerRva));
        if (!manager || manager->PlaybackState != 1) {
            Movie movie(raw);
            if (movie.Defined(kClip)) movie.Set(kVisible, Value(false));
            g_mayShow = false;
        }
    }
    ULONGLONG now = GetTickCount64();
    if (now < g_nextLook) return;
    g_nextLook = now + 1000;
    if (!raw) {
        if (!g_warned) g_warned = true, Log("loadscreen: the loading screen's movie isn't there (yet)");
        return;
    }
    if (!g_hookChecked) {
        g_hookChecked = true;
        if (!LoaderHasHook()) Log("loadscreen: WARNING the loader has no loading movie hook (older loader? loader.log): our credit stays hidden");
    }
    Movie movie(raw);
    if (shown || movie.Defined(kClip)) return;
    Draw(movie);
}

void OnLoadingMovie(UObject* object, uintptr_t callerRva, bool after, bool started) {
    auto* manager = static_cast<USFXLoadMovieManager*>(object);
    auto caller = static_cast<unsigned long long>(callerRva);
    if (!after) {
        if (!movie::Playing()) LetGo("another loading screen begins");
        g_decision = {};
        g_decision.mapLoad = (manager && manager->bIsInLoad) || callerRva == kMapLoadCallerRva;
        if (callerRva == kMapLoadCallerRva && !(manager && manager->bIsInLoad))
            Log("loadscreen: the map load's movie with the engine's map load flag already clear (an earlier load's movie still playing): our credit by the call site");
        bool shown = false;
        Movie movie(TipMovie(&shown));
        if (!movie) g_decision.why = "the loading screen's movie isn't there";
        else if (shown) g_decision.why = "the loading screen shows already";
        else if (!movie.Defined(kClip)) g_decision.why = "our credit isn't drawn yet";
        else {
            if (g_decision.mapLoad || g_mayShow) movie.Set(kVisible, Value(g_decision.mapLoad));
            movie.Set(kShift, Value(net::HostWithPartner() || net::ClientInSession() ? kSessionShift : 0.0));
            g_decision.applied = true;
            g_mayShow = g_decision.mapLoad;
        }
        return;
    }
    if (!started) {
        if (g_decision.applied && g_decision.mapLoad) {
            bool shown = false;
            Movie movie(TipMovie(&shown));
            if (movie && !shown) movie.Set(kVisible, Value(false)), g_mayShow = false;
        }
        if (g_decision.mapLoad && manager && manager->PlaybackState == 1) g_mapScreen = true;
        Log("loadscreen: a loading movie asked for (caller rva 0x%llx%s) while a movie plays: none started", caller,
            g_decision.mapLoad ? ", a map load" : "");
        return;
    }
    g_mapScreen = g_decision.mapLoad;
    std::string name = manager ? ToUtf8(manager->LoadingMovieName) : std::string("?");
    if (!g_decision.applied)
        return Log("loadscreen: WARNING loading movie %s started (caller rva 0x%llx%s) while %s: our credit shows as it was", name.c_str(),
                   caller, g_decision.mapLoad ? ", a map load" : "", g_decision.why);
    Log("loadscreen: loading movie %s (caller rva 0x%llx%s): our credit %s", name.c_str(), caller, g_decision.mapLoad ? ", a map load" : "",
        g_decision.mapLoad ? "shown" : "hidden");
    if (g_decision.mapLoad != (callerRva == kMapLoadCallerRva))
        Log("loadscreen: WARNING the engine's map load flag (%s) and the caller (rva 0x%llx) disagree: our credit went by the flag",
            g_decision.mapLoad ? "set" : "clear", caller);
}

bool MapLoadScreenUp() { return g_mapScreen; }

bool WaitLine(std::wstring const& text, bool quiet) {
    bool shown = false;
    BYTE* widget = nullptr;
    if (!TipMovie(&shown, &widget) || !shown) return false;
    USFXLoadMovieManager* const manager = LoadMovieManager();
    if (!manager || manager->PlaybackState != 1) return false;
    std::array<wchar_t, kOurWord> word{};
    text.copy(word.data(), kOurWord - 1);
    if (g_word.pending) {
        bool const same = !memcmp(g_word.ours, word.data(), sizeof word);
        if (!same) memcpy(g_word.ours, word.data(), sizeof word);
        SendSetLoadTip(std::wstring(), 0);
        if (!quiet) Log("loadscreen: the loading screen's line says \"%s\"%s (the start point's wait)", ToUtf8(text).c_str(), same ? " again" : "");
        return true;
    }
    if (!CommandAsRead(reinterpret_cast<uintptr_t>(GetModuleHandleW(nullptr)))) {
        Log("loadscreen: WARNING the game's load tip command isn't the one read (another build?): no wait line on the loading screen");
        return false;
    }
    g_word.data = *reinterpret_cast<wchar_t**>(widget + kWidgetTextOffset);
    g_word.count = *reinterpret_cast<int*>(widget + kWidgetTextOffset + 8);
    g_word.max = *reinterpret_cast<int*>(widget + kWidgetTextOffset + 12);
    auto* ours = static_cast<wchar_t*>((*GMalloc)->Malloc(static_cast<DWORD>(sizeof word), 16));
    memcpy(ours, word.data(), sizeof word);
    *reinterpret_cast<wchar_t**>(widget + kWidgetTextOffset) = ours;
    *reinterpret_cast<int*>(widget + kWidgetTextOffset + 8) = static_cast<int>(kOurWord);
    *reinterpret_cast<int*>(widget + kWidgetTextOffset + 12) = static_cast<int>(kOurWord);
    g_word.pending = true, g_word.ours = ours;
    SendSetLoadTip(std::wstring(), 0);
    Log("loadscreen: the loading screen's line says \"%s\" (the start point's wait)", ToUtf8(text).c_str());
    return true;
}

void EndWaitLine() {
    if (g_word.pending) Log("loadscreen: the start point's wait ended: our line until the loading screen goes");
}

void Uninstall() {
    LetGo("our module unloads");
    if (g_word.pending) {
        bool up = false;
        BYTE* widget = nullptr;
        if (TipMovie(&up, &widget) && !up) PutWordBack(widget, "our module unloads");
        else Log("loadscreen: WARNING our module unloads with our line on the loading screen: it stays the screen's word until the game restarts");
    }
    bool shown = false;
    Movie movie(TipMovie(&shown));
    if (!movie || shown || !movie.Defined(kClip)) return;
    movie.Invoke((std::string(kClip) + ".removeMovieClip").c_str(), nullptr);
}

}
