// Copyright © 2026 Konstantin Köppe and Dominik König (Mellow Fellows) and contributors (see CONTRIBUTORS)
// SPDX-License-Identifier: LicenseRef-MellowFellows-Noncommercial-1.0
// See LICENSE.md.
#include "travel.hpp"

#include <windows.h>

#include <string>

#include "LESDK/Headers.hpp"
#include "core/base/makename.hpp"
#include "common/engine.hpp"
#include "core/base/log.hpp"
#include "core/base/reflect.hpp"
#include "galaxy.hpp"
#include "core/lockstep/lockstep.hpp"
#include "net.hpp"
#include "core/lockstep/recorder.hpp"
#include "loot.hpp"
#include "core/base/wrap.hpp"

using namespace mecoop;

namespace travel {

namespace {

wrap::Wrapped g_moveToArea{L"Function SFXGame.BioWorldInfo.MoveToArea"};

struct Calls {
    unsigned count = 0;
    uint32_t world = 0, pass = 0;
    bool inPass = false, replayed = false;
    double firstMs = 0;
    unsigned plotWrites = 0;
} g_calls;

unsigned g_frameStarts = 0;

bool g_followingHost = false;
bool g_replayCalled = false;

struct Hold {
    bool pending = false;
    bool held = false;
    std::string area;
    wchar_t* data = nullptr;
    int32_t count = 0;
    double sinceMs = 0;
    bool released = false;
    unsigned frameStarts = 0;
    bool madeByReplay = false;
} g_hold;

double NowMs() {
    LARGE_INTEGER now, frequency;
    QueryPerformanceCounter(&now);
    QueryPerformanceFrequency(&frequency);
    return static_cast<double>(now.QuadPart) * 1000.0 / static_cast<double>(frequency.QuadPart);
}

std::string Text(FString const& s) {
    return ToUtf8(std::wstring_view(s.Length() ? *s : L"", s.Length()));
}

void SavedNames(std::string& area, std::string& startPoint) {
    APlayerController* pc = LocalPlayerController();
    auto* world = pc && pc->WorldInfo && pc->WorldInfo->IsA(ABioWorldInfo::StaticClass()) ? static_cast<ABioWorldInfo*>(pc->WorldInfo) : nullptr;
    if (!world || !world->CurrentGame) return;
    area = Text(world->CurrentGame->m_sMapName);
    FString start = world->CurrentGame->m_DesiredStartPoint.ToString();
    startPoint = Text(start);
}

void MoveToAreaWrapper(UObject* self, FFrame* stack, void* result) {
    loot::OnMoveToArea();
    g_moveToArea.original(self, stack, result);
    uint32_t world = 0, pass = 0;
    bool inPass = false;
    rec::Position(&world, &pass, &inPass);
    bool const unit = lockstep::InUnit();
    bool replayed = unit || g_followingHost;
    if (replayed) {
        uint8_t hostWorld = 0;
        lockstep::ReplayedPass(&hostWorld, &pass);
        world = hostWorld;
        if (unit) inPass = true, ++pass;
        else inPass = false;
    }
    std::string area, startPoint;
    SavedNames(area, startPoint);
    net::StoryEndTravel(area);
    if (replayed && lockstep::Driven()) {
        if (g_hold.held) Log("travel: our replay called MoveToArea again while its first travel is held");
        g_hold.pending = true, g_hold.area = area, g_hold.frameStarts = g_frameStarts;
        g_replayCalled |= unit;
    }
    if (!g_calls.count++) {
        g_calls.world = world, g_calls.pass = pass, g_calls.inPass = inPass, g_calls.replayed = replayed;
        g_calls.firstMs = NowMs(), g_calls.plotWrites = 0;
    }
    auto* info = self && self->IsA(AWorldInfo::StaticClass()) ? static_cast<AWorldInfo*>(self) : nullptr;
    Log("travel: X14: MoveToArea(%s, %s), call %u since the last map load, in Kismet world %u %s %u%s (world time %.3f)", area.c_str(),
        startPoint.c_str(), g_calls.count, world, inPass ? "pass" : "after pass", pass,
        g_followingHost ? ", following the host's travel outside its passes" : replayed ? ", our replay of the host's" : "", info ? info->TimeSeconds : 0.f);
}

struct RawString {
    wchar_t* data;
    int32_t count;
    int32_t max;
};

RawString* TravelUrl() {
    if (!GEngine || !*GEngine || !(*GEngine)->IsA(UGameEngine::StaticClass())) return nullptr;
    return reinterpret_cast<RawString*>(&static_cast<UGameEngine*>(*GEngine)->TravelURL);
}

bool MapChangeUrl(wchar_t const* text, int32_t count) {
    if (!text || count <= 0 || g_hold.area.empty()) return false;
    std::wstring want = FromUtf8(g_hold.area) + L"?BioTransition";
    std::wstring_view url(text, static_cast<size_t>(count - 1));
    return url.size() == want.size() && _wcsnicmp(url.data(), want.c_str(), want.size()) == 0;
}

void Release(char const* why) {
    if (!g_hold.held) return;
    RawString* url = TravelUrl();
    bool ours = url && url->count == 0 && url->data == g_hold.data && MapChangeUrl(g_hold.data, g_hold.count);
    if (ours) lockstep::ApplyOldWorldTail(), url->count = g_hold.count, g_hold.released = true;
    Log("travel: our replay's travel to %s %s after %.0f ms (%s)", g_hold.area.c_str(), ours ? "released" : "not restored: the engine's URL changed",
        NowMs() - g_hold.sinceMs, why);
    g_hold.held = false, g_hold.pending = false, g_hold.data = nullptr, g_hold.count = 0;
}

void Drop(char const* why) {
    if (RawString* url = TravelUrl(); url && !g_hold.held && url->count > 0 && MapChangeUrl(url->data, url->count)) url->count = 0;
    if (g_hold.pending || g_hold.held)
        Log("travel: our replay's travel to %s dropped (%s): its URL stays empty", g_hold.area.c_str(), why);
    bool made = g_hold.madeByReplay;
    g_hold = {};
    g_hold.madeByReplay = made;
}

}

void FrameStart() {
    struct Count {
        ~Count() { ++g_frameStarts; }
    } count;
    if (g_hold.released) {
        RawString* failed = TravelUrl();
        if (failed && failed->count > 0 && MapChangeUrl(failed->data, failed->count))
            Log("travel: WARNING our replay's travel to %s failed: its URL is back, no map load came", g_hold.area.c_str()), g_hold.released = false;
    }
    if (!g_hold.pending) return;
    if (!lockstep::Driven()) return Drop("the session ended: we stay where we are until a load of our own");
    if (net::ClientLoading()) return Drop("our load of the host's save replaces it");
    lockstep::TravelGate gate = lockstep::OldWorldGate(g_hold.area);
    if (gate == lockstep::TravelGate::Drop)
        return Drop("the host's old world ended at a resync's save or a load of its own, its map change went elsewhere, or ours has no stream");
    RawString* url = TravelUrl();
    if (!url) return;
    if (url->count > 0 && MapChangeUrl(url->data, url->count)) {
        if (gate == lockstep::TravelGate::Release) {
            if (g_hold.held) Log("travel: a newer travel URL replaced the held one");
            lockstep::ApplyOldWorldTail();
            g_hold.held = false, g_hold.pending = false, g_hold.released = true;
            return Log("travel: our replay's travel to %s goes at once: our replay has run the host's old world to its end", g_hold.area.c_str());
        }
        if (g_hold.held) Log("travel: a newer travel URL replaced the held one: held instead");
        g_hold.data = url->data, g_hold.count = url->count, url->count = 0;
        if (!g_hold.held) {
            g_hold.held = true, g_hold.sinceMs = NowMs();
            Log("travel: our replay's travel to %s held until our replay has run the host's old world to its end", g_hold.area.c_str());
        }
        return;
    }
    if (g_hold.held && gate == lockstep::TravelGate::Release) return Release("our replay has run the host's old world to its end");
    if (!g_hold.held && g_hold.frameStarts != g_frameStarts) Drop("no travel URL of ours came");
}

bool MadeByReplay() {
    return g_hold.madeByReplay;
}

bool Coming() {
    return g_hold.pending || g_hold.held || g_hold.released;
}

bool ReplayCalled() {
    return g_replayCalled;
}

void FollowHost(std::string const& area, std::string const& startPoint, bool skipCall) {
    bool const map = galaxy::CloseHostsMap() != galaxy::Close::NoMap;
    if (skipCall) {
        g_hold.pending = true, g_hold.area = area, g_hold.frameStarts = g_frameStarts;
        return Log("travel: test: our travel to %s (%s) armed as our MoveToArea would arm it, the call skipped%s: no URL comes", area.c_str(),
                   startPoint.c_str(), map ? ", after our galaxy map's close" : "");
    }
    APlayerController* pc = LocalPlayerController();
    auto* world = pc && pc->WorldInfo && pc->WorldInfo->IsA(ABioWorldInfo::StaticClass()) ? static_cast<ABioWorldInfo*>(pc->WorldInfo) : nullptr;
    if (!world) return Log("travel: WARNING no BioWorldInfo of ours to follow the host's travel to %s with", area.c_str());
    ABioWorldInfo_execMoveToArea_Parms p;
    p.sAreaName = MakeName(area, 0, true);
    p.sNextAreaStartPoint = MakeName(startPoint, 0, true);
    net::BeginDrivenUnit();
    g_followingHost = true;
    bool const called = CallFunction(world, L"MoveToArea", &p, true);
    g_followingHost = false;
    net::EndDrivenUnit();
    if (!called) return Log("travel: WARNING BioWorldInfo.MoveToArea not found: no travel to %s of ours", area.c_str());
    if (!g_hold.pending) return Log("travel: WARNING our MoveToArea to %s wasn't seen by its wrapper: its travel isn't held", area.c_str());
    Log("travel: our MoveToArea follows the host's travel to %s (%s) outside its passes%s: it goes at the next frame start", area.c_str(),
        startPoint.c_str(), map ? ", after our galaxy map's close" : "");
}

bool Install() {
    if (!wrap::Wrap(g_moveToArea, &MoveToAreaWrapper)) return Log("travel: WARNING BioWorldInfo.MoveToArea not found: its calls aren't seen"), false;
    Log("travel: BioWorldInfo.MoveToArea's calls are seen");
    return true;
}

void Uninstall() {
    if (g_hold.pending || g_hold.held) Drop("the module's unload ends the session");
    wrap::Unwrap(g_moveToArea);
}

void NotePlotWrite() {
    if (g_calls.count) ++g_calls.plotWrites;
}

void OnMapLoadEntry() {
    bool made = g_hold.released;
    if (g_hold.held) Drop("our map load");
    g_hold = {};
    g_hold.madeByReplay = made;
    g_replayCalled = false;
    if (!g_calls.count) return;
    uint32_t world = 0, pass = 0;
    bool inPass = false;
    rec::Position(&world, &pass, &inPass);
    if (g_calls.replayed) {
        uint8_t hostWorld = 0;
        lockstep::ReplayedPass(&hostWorld, &pass);
        world = hostWorld;
    }
    Log("travel: X14: the map load %.0f ms after the first of %u MoveToArea calls (Kismet world %u pass %u%s); %u passes and %u plot writes after "
        "it (now world %u pass %u)",
        NowMs() - g_calls.firstMs, g_calls.count, g_calls.world, g_calls.pass, g_calls.replayed ? ", our replay's" : "",
        world == g_calls.world && pass >= g_calls.pass ? pass - g_calls.pass : 0, g_calls.plotWrites, world, pass);
    g_calls = {};
}

}
