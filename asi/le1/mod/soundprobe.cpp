// Copyright © 2026 Konstantin Köppe and Dominik König (Mellow Fellows) and contributors (see CONTRIBUTORS)
// SPDX-License-Identifier: LicenseRef-MellowFellows-Noncommercial-1.0
// See LICENSE.md.
#include "soundprobe.hpp"

#include <windows.h>

#include <algorithm>
#include <map>
#include <string>
#include <unordered_map>
#include <vector>

#include "LESDK/Headers.hpp"
#include "common/engine.hpp"
#include "core/base/log.hpp"
#include "core/base/objref.hpp"
#include "net.hpp"
#include "core/lockstep/kismet.hpp"
#include "core/lockstep/recorder.hpp"

using namespace mecoop;

namespace soundprobe {

namespace {

#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Winvalid-offsetof"
static_assert(offsetof(UAudioDevice, AudioComponents) == 0x70, "AudioDevice.AudioComponents isn't the game's");
static_assert(offsetof(UActorComponent, Owner) == 0x78, "ActorComponent.Owner isn't the game's");
static_assert(offsetof(UAudioComponent, SoundCue) == 0x88 && offsetof(UAudioComponent, PlaybackTime) == 0x1d8,
              "AudioComponent's cue or playback time isn't the game's");
static_assert(offsetof(UBioBaseComponent, Owner) == 0x60, "BioBaseComponent.Owner isn't the game's");
#pragma clang diagnostic pop

enum class Kind : uint8_t { ChatterAsk, ChatterPlayed, Pain, PawnSound, WeaponProxy, FireOn, FireOff };

char const* KindText(Kind k) {
    switch (k) {
        case Kind::ChatterAsk: return "chatter-ask";
        case Kind::ChatterPlayed: return "chatter-played";
        case Kind::Pain: return "pain";
        case Kind::PawnSound: return "pawnsound";
        case Kind::WeaponProxy: return "weapon-proxy";
        case Kind::FireOn: return "fire-on";
        case Kind::FireOff: return "fire-off";
    }
    return "?";
}

struct Call {
    Kind kind;
    ObjRef<AActor> pawn;
    ObjRef<UObject> object;
    decltype(UObject::Name) caller;
    bool fromScript;
    uint8_t value;
    float damage;
    float threshold;
};

enum class Mode : uint8_t { Auto, On, Off };
Mode g_mode = Mode::Auto;
bool g_on = false;
bool g_found = false;
constexpr uint64_t kPeriodUs = 300'000'000;
uint64_t g_periodStartUs = 0;
char const* g_dumpOwed = nullptr;
uint64_t g_costUs = 0, g_costFrames = 0, g_costMaxUs = 0;
UFunction* g_fnHandleChatter = nullptr;
UFunction* g_fnChatterPlayed = nullptr;
UFunction* g_fnPainPawn = nullptr;
UFunction* g_fnPainVehicle = nullptr;
UFunction* g_fnPawnSound = nullptr;
UFunction* g_fnProxyPlay = nullptr;
UFunction* g_fnFireOn = nullptr;
UFunction* g_fnFireOff = nullptr;

std::vector<Call> g_calls;
unsigned g_dropped = 0;
ObjRef<UAudioDevice> g_device;
bool g_deviceMissing = false;
struct Playing {
    USoundCue* cue;
    float playback;
};
std::unordered_map<UAudioComponent*, Playing> g_playing;
std::unordered_map<UAudioComponent*, Playing> g_now;
std::map<std::string, unsigned> g_counts;
std::map<std::string, unsigned> g_lines;
constexpr unsigned kLinesPerKind = 300;
constexpr size_t kPeriodLinesPerKind = 60;

char const* SoundSetText(uint8_t s) {
    static char const* const names[] = {"None", "AttackGrunt", "TargetDown", "PainGrunt", "LowHealth", "ShieldsDown", "DeathCry"};
    if (s < sizeof names / sizeof *names) return names[s];
    switch (s) {
        case 16: return "SpecialAbilityRacial1";
        case 17: return "SpecialAbilityRacial2";
        case 32: return "ThrowGrenade";
        case 35: return "PerceptionAttackedByEnemy";
        case 36: return "DebuffToxic";
        case 40: return "LostCover";
        case 41: return "IncomingGrenade";
        case 56: return "Alert";
        case 57: return "BuffActivated";
        case 58: return "HealingSquad";
        case 59: return "HoldingPosition";
        case 60: return "Investigate";
        case 61: return "LOSestablished";
        case 62: return "LOSunavailable";
        case 63: return "MoveToFailure";
        case 64: return "MoveToSuccess";
        case 70: return "StartMoveToConfirmation";
        case 71: return "TacticalDeathRecovery";
        case 72: return "TechBeaconDeployed";
        case 73: return "Jump";
        case 74: return "Land";
        case 75: return "VehicleDamaged";
        case 76: return "VehicleShieldsDown";
        case 77: return "Allclear";
        case 78: return "PlayerRecovery";
        case 79: return "ChargeAtPlayer";
        default: return nullptr;
    }
}

std::string SoundSetName(uint8_t s) {
    char const* n = SoundSetText(s);
    return n ? std::string(n) : "set" + std::to_string(s);
}

std::string ShortName(UObject const* o) {
    if (!o) return "None";
    return o->Name.GetName();
}

AActor* PawnOf(AActor* a) {
    if (a && a->IsA(ABioWeapon::StaticClass())) {
        if (a->Instigator) return a->Instigator;
        if (a->Owner) return a->Owner;
    }
    return a;
}

std::string Who(AActor* a) {
    if (!a) return "none";
    std::string tag = a->Tag.GetName();
    if (tag.empty() || tag == "None") tag = a->Class ? a->Class->Name.GetName() : "?";
    uint32_t const id = net::QuietActorId(a);
    APlayerController* const pc = LocalPlayerController();
    bool const mine = pc && pc->Pawn == a;
    return tag + "#" + std::to_string(id) + (mine ? "*" : "");
}

void Count(char const* kind, std::string const& who, std::string const& name) {
    ++g_counts[std::string(kind) + "\t" + who + "\t" + name];
}

bool LineFor(char const* kind) {
    return g_lines[kind]++ < kLinesPerKind;
}

bool Find() {
    if (g_found) return true;
    g_fnHandleChatter = UObject::FindObject<UFunction>(L"Function SFXGame.BioPawn.HandleChatterEvent");
    g_fnChatterPlayed = UObject::FindObject<UFunction>(L"Function SFXGame.BioPawn.OnChatterLinePlayed");
    g_fnPainPawn = UObject::FindObject<UFunction>(L"Function SFXGame.BioPawnBehavior.PlayDamageSound");
    g_fnPainVehicle = UObject::FindObject<UFunction>(L"Function SFXGame.BioVehicleBehaviorBase.PlayDamageSound");
    g_fnPawnSound = UObject::FindObject<UFunction>(L"Function SFXGame.BioPawnBehavior.PlaySound");
    g_fnProxyPlay = UObject::FindObject<UFunction>(L"Function SFXGame.BioWeapon.ProxyPlaySound");
    g_fnFireOn = UObject::FindObject<UFunction>(L"Function SFXGame.BioWeaponRanged.FireOn");
    g_fnFireOff = UObject::FindObject<UFunction>(L"Function SFXGame.BioWeaponRanged.FireOff");
    Log("soundprobe: functions found: chatter %d, line played %d, pain %d/%d, pawn sound %d, proxy %d, fire %d/%d", g_fnHandleChatter ? 1 : 0,
        g_fnChatterPlayed ? 1 : 0, g_fnPainPawn ? 1 : 0, g_fnPainVehicle ? 1 : 0, g_fnPawnSound ? 1 : 0, g_fnProxyPlay ? 1 : 0, g_fnFireOn ? 1 : 0,
        g_fnFireOff ? 1 : 0);
    g_found = true;
    return g_fnHandleChatter && g_fnChatterPlayed && g_fnPainPawn && g_fnPainVehicle && g_fnPawnSound && g_fnProxyPlay && g_fnFireOn && g_fnFireOff;
}

UAudioDevice* Device() {
    if (UAudioDevice* d = g_device.Get()) return d;
    if (g_deviceMissing || !GEngine || !*GEngine) return nullptr;
    UEngine_execGetAudioDevice_Parms p{};
    if (!CallFunction(*GEngine, L"GetAudioDevice", &p, true)) {
        g_deviceMissing = true;
        Log("soundprobe: WARNING Engine.GetAudioDevice not found: no audio components counted");
        return nullptr;
    }
    if (!p.ReturnValue) {
        g_deviceMissing = true;
        Log("soundprobe: no audio device: no audio components counted");
        return nullptr;
    }
    g_device = p.ReturnValue;
    return p.ReturnValue;
}

struct Heard {
    std::string cue;
    uint64_t startMs, heardMs;
};
std::unordered_map<UAudioComponent*, Heard> g_unheard;
std::vector<Heard> g_heard;
constexpr size_t kMaxHeard = 400;
unsigned g_heardDropped = 0;

uint64_t WallMs() {
    FILETIME ft;
    GetSystemTimePreciseAsFileTime(&ft);
    return ((static_cast<uint64_t>(ft.dwHighDateTime) << 32 | ft.dwLowDateTime) - 116444736000000000ull) / 10000;
}

void NoteHeard(Heard h, uint64_t now) {
    h.heardMs = now;
    if (g_heard.size() < kMaxHeard) g_heard.push_back(std::move(h));
    else ++g_heardDropped;
}

void ReadDevice(bool count) {
    UAudioDevice* const d = Device();
    if (!d) return;
    std::unordered_map<UAudioComponent*, Playing>& now = g_now;
    now.clear();
    uint64_t const wall = count && g_mode == Mode::On ? WallMs() : 0;
    auto const& list = d->AudioComponents;
    for (int i = 0; i < static_cast<int>(list.Count()); ++i) {
        UAudioComponent* const c = list.GetData()[i];
        if (!c) continue;
        Playing const p{c->SoundCue, c->PlaybackTime};
        now[c] = p;
        if (!count) continue;
        auto const was = g_playing.find(c);
        bool const started = was == g_playing.end() || was->second.cue != p.cue || p.playback + 0.001f < was->second.playback;
        if (g_mode == Mode::On && !started)
            if (auto u = g_unheard.find(c); u != g_unheard.end() && p.playback > 0.0f) NoteHeard(std::move(u->second), wall), g_unheard.erase(u);
        if (!started) continue;
        AActor* const owner = c->Owner;
        char const* kind = "comp-none";
        AActor* who = nullptr;
        if (owner && owner->IsA(ABioWeapon::StaticClass())) kind = "comp-weapon", who = PawnOf(owner);
        else if (owner && owner->IsA(APawn::StaticClass())) kind = "comp-pawn", who = owner;
        else if (owner) kind = "comp-world", who = owner;
        std::string const w = who ? Who(who) : "none";
        std::string const cue = ShortName(p.cue);
        Count(kind, w, cue);
        if (g_mode == Mode::On && !owner) {
            g_unheard.erase(c);
            if (p.playback > 0.0f) NoteHeard(Heard{cue, wall, 0}, wall);
            else if (g_unheard.size() < kMaxHeard) g_unheard[c] = Heard{cue, wall, 0};
            else ++g_heardDropped;
        }
        if (g_mode == Mode::On && LineFor(kind))
            Log("soundprobe: %s %s | %s (owner %s, %s)", kind, w.c_str(), cue.c_str(), ShortName(owner).c_str(),
                was == g_playing.end() ? "new" : "restarted");
    }
    if (count && g_mode == Mode::On)
        for (auto u = g_unheard.begin(); u != g_unheard.end();) {
            if (now.count(u->first)) {
                ++u;
                continue;
            }
            NoteHeard(u->second, 0);
            u = g_unheard.erase(u);
        }
    g_playing.swap(now);
}

void LogHeard() {
    for (Heard const& h : g_heard)
        Log("soundprobe: sounding %s started %llu heard %llu", h.cue.c_str(), static_cast<unsigned long long>(h.startMs),
            static_cast<unsigned long long>(h.heardMs));
    for (auto const& [c, h] : g_unheard)
        Log("soundprobe: sounding %s started %llu heard 0 (still waiting)", h.cue.c_str(), static_cast<unsigned long long>(h.startMs));
    Log("soundprobe: sounding end, %zu heard, %zu waiting, %u dropped past the cap", g_heard.size(), g_unheard.size(), g_heardDropped);
}

void NameCalls() {
    std::vector<Call> calls;
    calls.swap(g_calls);
    for (Call const& c : calls) {
        AActor* const pawn = c.pawn.Held();
        std::string const who = Who(pawn);
        char const* const kind = KindText(c.kind);
        std::string const caller = c.fromScript ? std::string(c.caller.GetName()) : std::string("native");
        std::string name;
        switch (c.kind) {
            case Kind::ChatterAsk: name = SoundSetName(c.value) + " from " + caller; break;
            case Kind::ChatterPlayed: name = SoundSetName(c.value); break;
            case Kind::Pain: name = c.damage > c.threshold ? "above threshold" : "below threshold"; break;
            case Kind::PawnSound: name = "pawn sound " + std::to_string(c.value); break;
            case Kind::WeaponProxy: name = ShortName(c.object.Held()); break;
            case Kind::FireOn:
            case Kind::FireOff: name = "edge"; break;
        }
        Count(kind, who, name);
        if (g_mode != Mode::On || !LineFor(kind)) continue;
        if (c.kind == Kind::Pain) Log("soundprobe: pain %s | %s (damage %.2f, threshold %.2f)", who.c_str(), name.c_str(), c.damage, c.threshold);
        else Log("soundprobe: %s %s | %s", kind, who.c_str(), name.c_str());
    }
}

void Status() {
    std::map<std::string, unsigned> perKind;
    for (auto const& [key, n] : g_counts) perKind[key.substr(0, key.find('\t'))] += n;
    Log("soundprobe: status: %s, device %s, %zu playing, %zu names counted, %u calls dropped", g_on ? "on" : "off", g_device.Get() ? "found" : "none",
        g_playing.size(), g_counts.size(), g_dropped);
    for (auto const& [kind, n] : perKind) Log("soundprobe: total %s %u", kind.c_str(), n);
    Log("soundprobe: cost: %llu frame starts counted, %.1f us each on average, %llu us at most", static_cast<unsigned long long>(g_costFrames),
        g_costFrames ? static_cast<double>(g_costUs) / static_cast<double>(g_costFrames) : 0.0, static_cast<unsigned long long>(g_costMaxUs));
}

void Dump(std::string const& filter) {
    for (auto const& [key, n] : g_counts) {
        size_t const a = key.find('\t'), b = key.find('\t', a + 1);
        std::string const kind = key.substr(0, a);
        if (!filter.empty() && kind != filter) continue;
        Log("soundprobe: count %s %u %s | %s", kind.c_str(), n, key.substr(a + 1, b - a - 1).c_str(), key.substr(b + 1).c_str());
    }
    Log("soundprobe: dump end, %u calls dropped", g_dropped);
}

void PeriodDump(char const* why) {
    NameCalls();
    double const minutes = g_periodStartUs ? static_cast<double>(rec::ClockUs64() - g_periodStartUs) / 60e6 : 0.0;
    Log("soundprobe: period begins (%s, %.1f min, %zu names, %u calls dropped, %.1f us a frame start on average)", why, minutes, g_counts.size(),
        g_dropped, g_costFrames ? static_cast<double>(g_costUs) / static_cast<double>(g_costFrames) : 0.0);
    std::map<std::string, std::vector<std::pair<unsigned, std::string const*>>> byKind;
    for (auto const& [key, n] : g_counts) byKind[key.substr(0, key.find('\t'))].push_back({n, &key});
    for (auto& [kind, rows] : byKind) {
        std::sort(rows.begin(), rows.end(), [](auto const& x, auto const& y) { return x.first > y.first; });
        unsigned restNames = 0, restCounts = 0;
        for (size_t i = 0; i < rows.size(); ++i) {
            if (i >= kPeriodLinesPerKind) {
                ++restNames, restCounts += rows[i].first;
                continue;
            }
            std::string const& key = *rows[i].second;
            size_t const a = key.find('\t'), b = key.find('\t', a + 1);
            Log("soundprobe: period count %s %u %s | %s", kind.c_str(), rows[i].first, key.substr(a + 1, b - a - 1).c_str(), key.substr(b + 1).c_str());
        }
        if (restNames) Log("soundprobe: period count %s %u others | %u more names", kind.c_str(), restCounts, restNames);
    }
    Log("soundprobe: period end (%s)", why);
    g_counts.clear(), g_dropped = 0;
    g_periodStartUs = rec::ClockUs64();
}

void Start() {
    g_counts.clear(), g_lines.clear(), g_calls.clear(), g_playing.clear(), g_heard.clear(), g_unheard.clear();
    g_dropped = 0, g_heardDropped = 0, g_deviceMissing = false, g_costUs = 0, g_costFrames = 0, g_costMaxUs = 0, g_dumpOwed = nullptr;
    g_device = nullptr;
    ReadDevice(false);
    g_on = true;
    g_periodStartUs = rec::ClockUs64();
}

}

bool Install() {
    return Find();
}

void OnMapLoadEntry() {
    if (!g_on) return;
    g_playing.clear();
    for (auto const& [c, h] : g_unheard) NoteHeard(h, 0);
    g_unheard.clear();
    if (g_mode == Mode::Auto && !g_dumpOwed) g_dumpOwed = "area change";
}

void OnScriptCall(UObject* self, FFrame* stack) {
    if (!g_on || !stack || !stack->Node) return;
    UFunction* const fn = static_cast<UFunction*>(stack->Node);
    Kind kind;
    if (fn == g_fnHandleChatter) kind = Kind::ChatterAsk;
    else if (fn == g_fnChatterPlayed) kind = Kind::ChatterPlayed;
    else if (fn == g_fnPainPawn || fn == g_fnPainVehicle) kind = Kind::Pain;
    else if (fn == g_fnPawnSound) kind = Kind::PawnSound;
    else if (fn == g_fnProxyPlay) kind = Kind::WeaponProxy;
    else if (fn == g_fnFireOn) kind = Kind::FireOn;
    else if (fn == g_fnFireOff) kind = Kind::FireOff;
    else return;
    if (!stack->Locals && kind != Kind::FireOn && kind != Kind::FireOff) return;
    if (g_calls.size() >= 4096) return void(++g_dropped);
    Call c{kind, nullptr, nullptr, {}, false, 0, 0.0f, 0.0f};
    if (stack->PreviousFrame && stack->PreviousFrame->Node) c.caller = stack->PreviousFrame->Node->Name, c.fromScript = true;
    switch (kind) {
        case Kind::ChatterAsk:
            c.pawn = static_cast<AActor*>(self);
            c.value = reinterpret_cast<ABioPawn_eventHandleChatterEvent_Parms const*>(stack->Locals)->eSoundSet;
            break;
        case Kind::ChatterPlayed:
            c.pawn = static_cast<AActor*>(self);
            c.value = reinterpret_cast<ABioPawn_eventOnChatterLinePlayed_Parms const*>(stack->Locals)->SoundSet;
            break;
        case Kind::Pain:
            c.pawn = static_cast<UBioBaseComponent*>(self)->Owner;
            c.damage = reinterpret_cast<UBioPawnBehavior_execPlayDamageSound_Parms const*>(stack->Locals)->fDamage;
            c.threshold = fn == g_fnPainPawn ? static_cast<UBioPawnBehavior*>(self)->m_fPainSoundDamageThreshold
                                             : static_cast<UBioVehicleBehaviorBase*>(self)->m_fPainSoundDamageThreshold;
            break;
        case Kind::PawnSound:
            c.pawn = static_cast<UBioBaseComponent*>(self)->Owner;
            c.value = reinterpret_cast<UBioPawnBehavior_execPlaySound_Parms const*>(stack->Locals)->ePawnSound;
            break;
        case Kind::WeaponProxy:
            c.pawn = PawnOf(static_cast<AActor*>(self));
            c.object = reinterpret_cast<ABioWeapon_eventProxyPlaySound_Parms const*>(stack->Locals)->SoundCue;
            break;
        case Kind::FireOn:
        case Kind::FireOff: c.pawn = PawnOf(static_cast<AActor*>(self)); break;
    }
    g_calls.push_back(c);
}

void FrameStart() {
    if (g_mode == Mode::Auto) {
        bool const session = net::HostWithPartner() || net::ClientInSession();
        if (session && !g_on) {
            Start();
            Log("soundprobe: counting this session's sounds (audio device %s); the counts land here every 5 minutes, at an area change and "
                "at the session's end",
                g_device.Get() ? "found" : "none");
        } else if (!session && g_on) {
            PeriodDump("the session's end");
            g_on = false, g_calls.clear(), g_playing.clear();
            return;
        }
    }
    if (!g_on) return;
    if (g_dumpOwed) PeriodDump(g_dumpOwed), g_dumpOwed = nullptr;
    uint64_t const t0 = rec::ClockUs64();
    NameCalls();
    ReadDevice(true);
    uint64_t const us = rec::ClockUs64() - t0;
    g_costUs += us, ++g_costFrames, g_costMaxUs = std::max(g_costMaxUs, us);
    if (g_mode == Mode::Auto && rec::ClockUs64() - g_periodStartUs >= kPeriodUs) PeriodDump("5 minutes");
}

void LogPlaying(std::string const& cue) {
    UAudioDevice* const d = Device();
    if (!d) return;
    auto const& list = d->AudioComponents;
    unsigned shown = 0;
    for (int i = 0; i < static_cast<int>(list.Count()); ++i) {
        UAudioComponent* const c = list.GetData()[i];
        if (!c || c->bFinished) continue;
        if (!cue.empty() && ShortName(c->SoundCue) != cue) continue;
        if (++shown > 60 && cue.empty()) continue;
        Log("soundprobe: playing %s | owner %s | %.3f s%s", ShortName(c->SoundCue).c_str(),
            (cue.empty() || !c->Owner ? ShortName(c->Owner) : kismet::PathOf(c->Owner)).c_str(), c->PlaybackTime,
            c->bCurrentIsMusic ? " | music" : "");
    }
    if (!cue.empty()) return Log("soundprobe: playing: %u components of %s of %d listed", shown, cue.c_str(), static_cast<int>(list.Count()));
    Log("soundprobe: playing: %u components unfinished of %d listed%s", shown, static_cast<int>(list.Count()), shown > 60 ? " (60 shown)" : "");
}

UAudioDevice* AudioDevice() {
    return Device();
}

void Command(std::string const& arg) {
    if (arg == "playing" || arg.rfind("playing ", 0) == 0) return LogPlaying(arg.size() > 8 ? arg.substr(8) : "");
    if (arg == "sounding") return LogHeard();
    if (arg == "on") {
        g_mode = Mode::On;
        Start();
        Log("soundprobe: on: audio device %s, %zu components playing", g_device.Get() ? "found" : "none", g_playing.size());
    } else if (arg == "off") {
        if (g_on) NameCalls();
        g_on = false, g_mode = Mode::Off;
        Log("soundprobe: off");
    } else if (arg == "auto") {
        g_on = false, g_mode = Mode::Auto, g_calls.clear();
        Log("soundprobe: auto (counting in a session, its counts logged by itself)");
    } else if (arg == "reset") {
        g_counts.clear(), g_lines.clear(), g_dropped = 0, g_heard.clear(), g_unheard.clear(), g_heardDropped = 0;
        Log("soundprobe: counts reset");
    } else if (arg.rfind("dump", 0) == 0) {
        Dump(arg.size() > 5 ? arg.substr(5) : std::string());
    } else {
        Status();
    }
}

void Uninstall() {
    if (g_on && g_mode == Mode::Auto) PeriodDump("the module's unload");
    g_on = false;
    g_calls.clear(), g_playing.clear(), g_unheard.clear();
}

}
