// Copyright © 2026 Konstantin Köppe and Dominik König (Mellow Fellows) and contributors (see CONTRIBUTORS)
// SPDX-License-Identifier: LicenseRef-MellowFellows-Noncommercial-1.0
// See LICENSE.md.
#include "core/lockstep/levelstate.hpp"

#include <windows.h>

#include <cstdint>
#include <cstring>
#include <cwchar>
#include <string>
#include <unordered_map>
#include <utility>

#include "LESDK/Headers.hpp"
#include "core/base/engine.hpp"
#include "core/base/log.hpp"
#include "game/engine_table.hpp"
#include "game/level_raw.hpp"
#include "core/base/objref.hpp"
#include "core/lockstep/collect.hpp"
#include "core/lockstep/game.hpp"
#include "core/lockstep/lockstep.hpp"
#include "core/lockstep/record_parts.hpp"
#include "core/base/reflect.hpp"

using namespace mecoop;

namespace levelstate {
namespace {

constexpr uintptr_t kAsyncQueueRva = engine::kSync.asyncQueue;
constexpr size_t kEntrySize = engine::kSync.asyncEntrySize, kEntryName = engine::kSync.asyncEntryName, kEntryNameCount = kEntryName + engine::kArrayCount;
constexpr uintptr_t kUnloadsPendingRva = engine::kSync.pendingUnloads + engine::kArrayCount;
constexpr uintptr_t kGWorldRva = engine::kGlobals.world.rva;

uintptr_t Base() {
    return reinterpret_cast<uintptr_t>(GetModuleHandleW(nullptr));
}

template <typename T>
T At(void const* object, size_t offset) {
    T value;
    memcpy(&value, static_cast<char const*>(object) + offset, sizeof value);
    return value;
}

bool NameIs(wchar_t const* queued, int length, wchar_t const* package) {
    if (!queued || length <= 0) return false;
    wchar_t const* start = queued;
    for (int i = 0; i < length; ++i)
        if (queued[i] == L'\\' || queued[i] == L'/') start = queued + i + 1;
    size_t const n = wcslen(package);
    if (_wcsnicmp(start, package, n)) return false;
    wchar_t const next = start[n];
    return next == 0 || next == L'.' || !_wcsnicmp(start + n, L"_LOC", 4);
}

struct Queue {
    int count = 0;
    bool there = false;
};

Queue ReadQueue(wchar_t const* package) {
    Queue q;
    char const* entries = At<char const*>(reinterpret_cast<void*>(Base() + kAsyncQueueRva), 0);
    q.count = At<int>(reinterpret_cast<void*>(Base() + kAsyncQueueRva), 8);
    for (int i = 0; i < q.count && entries; ++i) {
        char const* entry = entries + i * kEntrySize;
        q.there = q.there || NameIs(At<wchar_t const*>(entry, kEntryName), At<int>(entry, kEntryNameCount), package);
    }
    return q;
}

struct InPlace {
    unsigned calls = 0;
    double ms = 0;
    LARGE_INTEGER began{};
};
std::unordered_map<std::wstring, InPlace> g_inPlace;
unsigned g_collections = 0;

struct Found {
    UObject* package = nullptr;
    UObject* theWorld = nullptr;
    void* level = nullptr;
    void* first = nullptr;
    int actors = -1;
};

Found Find(std::string const& name) {
    Found f;
    f.package = EngineFindObject(name);
    f.theWorld = f.package ? EngineFindObject(name + ".TheWorld") : nullptr;
    f.level = f.theWorld ? At<void*>(f.theWorld, engine::kSync.worldPersistentLevel) : nullptr;
    f.actors = f.level ? At<int>(f.level, engine::kSync.levelActors + engine::kArrayCount) : -1;
    if (f.actors > 0) {
        char const* data = At<char const*>(f.level, engine::kSync.levelActors);
        f.first = data ? At<void*>(data, 0) : nullptr;
    }
    return f;
}

}

void OnInPlaceLoad(wchar_t const* package, bool after) {
    if (!package) return;
    InPlace& p = g_inPlace[package];
    if (!after) {
        ++p.calls;
        QueryPerformanceCounter(&p.began);
        return;
    }
    LARGE_INTEGER now, frequency;
    QueryPerformanceCounter(&now);
    QueryPerformanceFrequency(&frequency);
    p.ms += 1000.0 * static_cast<double>(now.QuadPart - p.began.QuadPart) / static_cast<double>(frequency.QuadPart);
}

void OnCollection() {
    ++g_collections;
    ++mecoop::g_refCollections;
}

unsigned Collections() {
    return g_collections;
}

namespace {
Stage StageFrom(bool shouldLoad, bool shouldShow, bool loaded, bool visible) {
    if (visible) return shouldShow ? Stage::Shown : Stage::Hiding;
    if (shouldShow) return Stage::ShowAsked;
    if (!loaded) return shouldLoad ? Stage::LoadAsked : Stage::Absent;
    return shouldLoad ? Stage::Loaded : Stage::Unloading;
}
}

std::string NameKey(std::string name) { return storygame::FoldsNames() ? LowerCase(std::move(name)) : name; }

std::string const& NameOf(ULevelStreaming const* l) {
    static std::unordered_map<uint64_t, std::string> names;
    static std::string const none = "?";
    if (!l) return none;
    uint64_t key = 0;
    static_assert(sizeof l->PackageName == sizeof key);
    std::memcpy(&key, static_cast<void const*>(&l->PackageName), sizeof key);
    auto const [it, fresh] = names.try_emplace(key);
    if (fresh) it->second = NameKey(WholeName(l->PackageName.GetName(), l->PackageName.Number));
    return it->second;
}

Stage StageOf(ULevelStreaming const* l) {
    return StageFrom(l->bShouldBeLoaded, l->bShouldBeVisible, l->LoadedLevel != nullptr, l->bIsVisible);
}

char const* StageName(Stage stage) {
    switch (stage) {
        case Stage::Absent: return "not asked";
        case Stage::LoadAsked: return "asked to load";
        case Stage::Loaded: return "loaded, hidden";
        case Stage::ShowAsked: return "asked to show";
        case Stage::Shown: return "shown";
        case Stage::Hiding: return "hiding";
        case Stage::Unloading: return "not asked, not unloaded yet";
    }
    return "?";
}

Stage StageOfFlags(uint16_t flags) {
    namespace R = mecoop::record;
    return StageFrom(flags & R::kLevelShouldBeLoaded, flags & R::kLevelShouldBeVisible, flags & R::kLevelLoaded, flags & R::kLevelVisible);
}

bool EngineHolds(uint16_t flags) {
    namespace R = mecoop::record;
    return (flags & R::kLevelLoadPending) || ((flags & R::kLevelLoaded) && !(flags & R::kLevelUnloadPending));
}

bool LoadInFlight(ULevelStreaming* l) {
    return l->bHasLoadRequestPending;
}

namespace {
void* PendingLevel() {
    char const* world = At<char const*>(reinterpret_cast<void*>(Base() + kGWorldRva), 0);
    return world ? At<void*>(world, engine::kSync.worldPendingLevel) : nullptr;
}

bool PendingLevelOrphaned() {
    void* pending = PendingLevel();
    APlayerController* pc = LocalPlayerController();
    AWorldInfo* info = pc ? pc->WorldInfo : nullptr;
    if (!pending || !info) return false;
    for (unsigned i = 0; i < info->StreamingLevels.Count(); ++i)
        if (ULevelStreaming* l = info->StreamingLevels.GetData()[i]; l && l->LoadedLevel == pending) return false;
    return true;
}
}

bool ShowUnderWay() { return PendingLevel() && !PendingLevelOrphaned(); }

std::string CollectionHeldBy() {
    char const* entries = At<char const*>(reinterpret_cast<void*>(Base() + kAsyncQueueRva), 0);
    int const count = At<int>(reinterpret_cast<void*>(Base() + kAsyncQueueRva), 8);
    std::string held;
    for (int i = 0; i < count && entries; ++i) {
        char const* entry = entries + i * kEntrySize;
        wchar_t const* name = At<wchar_t const*>(entry, kEntryName);
        int const length = At<int>(entry, kEntryNameCount);
        if (!name || length <= 0) continue;
        std::wstring_view base(name, static_cast<size_t>(length));
        while (!base.empty() && base.back() == 0) base.remove_suffix(1);
        if (size_t const slash = base.find_last_of(L"\\/"); slash != std::wstring_view::npos) base.remove_prefix(slash + 1);
        if (size_t const dot = base.find(L'.'); dot != std::wstring_view::npos) base = base.substr(0, dot);
        held += " " + ToUtf8(base);
    }
    if (count > 0) held = " our loads of" + (held.empty() ? std::string(" ?") : held) + " (our disk)";
    if (engine::kSync.collectWaitsForAttach && ShowUnderWay()) held += std::string(held.empty() ? "" : " and") + " a level's AddToWorld (our frames)";
    return held;
}

bool NothingBrings(ULevelStreaming* l) {
    if (PendingLevelOrphaned()) return true;
    if (l->LoadedLevel) return false;
    std::string const& name = NameOf(l);
    std::wstring const wide = FromUtf8(name);
    Queue const q = ReadQueue(wide.c_str());
    if (LoadInFlight(l)) return !q.there;
    if (q.count > 0 || At<int>(reinterpret_cast<void*>(Base() + kUnloadsPendingRva), 0) > 0) return false;
    Found const f = Find(name);
    return f.theWorld && (!f.level || f.actors < 1 || !f.first);
}

bool NeverComes(ULevelStreaming* l, unsigned callsAtAsk) {
    return collect::Calls() != callsAtAsk && !lockstep::HostCollectionAhead(NameOf(l)) && NothingBrings(l);
}

void Line(ULevelStreaming* l, char const* why) {
    char const* const name = NameOf(l).c_str();
    std::wstring const wide = FromUtf8(name);
    Queue const q = ReadQueue(wide.c_str());
    char const* world = At<char const*>(reinterpret_cast<void*>(Base() + kGWorldRva), 0);
    APlayerController* pc = LocalPlayerController();
    Found const f = Find(name);
    auto const inPlace = g_inPlace.find(wide);
    char const* loaded = reinterpret_cast<char const*>(l->LoadedLevel);
    constexpr engine::LevelRaw const& kRaw = engine::kLevelRaw;
    auto raw = [](void const* object, engine::Offset at) { return object && at != engine::kUnread ? At<int>(object, at) : -1; };
    auto stage = [&](size_t n) { return raw(loaded, kRaw.stages[n]); };
    Log("net levels: state of %s: %s; its stages %d %d %d %d %d %d %d %d %d; the world's pending level 0x%llx", name, StageName(StageOf(l)), stage(0),
        stage(1), stage(2), stage(3), stage(4), stage(5), stage(6), stage(7), stage(8),
        reinterpret_cast<unsigned long long>(PendingLevel()));
    Log("net levels: state of %s (%s): word 0x%x, LoadedLevel 0x%llx; the async queue %d, it's in it %d; unloads pending %d, the world's gate +0x%zx %d, its block lists %d %d, world time %.1f; "
        "package 0x%llx flags 0x%llx, TheWorld 0x%llx flags 0x%llx, its level 0x%llx with %d actors, the first 0x%llx; in-place loads %u, %.0f ms",
        name, why, At<unsigned>(l, 0xcc), reinterpret_cast<unsigned long long>(l->LoadedLevel), q.count, q.there ? 1 : 0,
        At<int>(reinterpret_cast<void*>(Base() + kUnloadsPendingRva), 0), kRaw.worldGate.value, raw(world, kRaw.worldGate),
        raw(world, kRaw.blockLists[0]),
        raw(world, kRaw.blockLists[1]), pc && pc->WorldInfo ? pc->WorldInfo->TimeSeconds : -1.f, reinterpret_cast<unsigned long long>(f.package),
        f.package ? At<unsigned long long>(f.package, 0xc) : 0ull, reinterpret_cast<unsigned long long>(f.theWorld), f.theWorld ? At<unsigned long long>(f.theWorld, 0xc) : 0ull,
        reinterpret_cast<unsigned long long>(f.level), f.actors, reinterpret_cast<unsigned long long>(f.first), inPlace == g_inPlace.end() ? 0u : inPlace->second.calls,
        inPlace == g_inPlace.end() ? 0.0 : inPlace->second.ms);
}

bool LiveHere(UObject* o, std::function<bool(ULevelStreaming*)> const& askedShown) {
    if (!o || !o->IsA(AActor::StaticClass())) return true;
    auto* a = static_cast<AActor*>(o);
    if (a->bDeleteMe) return false;
    UObject* level = a->Outer;
    while (level && !level->IsA(ULevel::StaticClass())) level = level->Outer;
    UWorld* world = GWorld ? *GWorld : nullptr;
    if (!level || !world) return false;
    if (level == At<UObject*>(world, engine::kSync.worldPersistentLevel)) return true;
    APlayerController* pc = LocalPlayerController();
    AWorldInfo* info = pc ? pc->WorldInfo : nullptr;
    for (unsigned i = 0; info && i < info->StreamingLevels.Count(); ++i)
        if (ULevelStreaming* l = info->StreamingLevels.GetData()[i]; l && reinterpret_cast<UObject*>(l->LoadedLevel) == level)
            return askedShown ? askedShown(l) : AskedShown(StageOf(l));
    return false;
}

ULevel* PersistentLevel(UWorld* world) { return At<ULevel*>(world, engine::kSync.worldPersistentLevel); }

}
