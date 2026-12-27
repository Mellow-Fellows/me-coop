// Copyright © 2026 Konstantin Köppe and Dominik König (Mellow Fellows) and contributors (see CONTRIBUTORS)
// SPDX-License-Identifier: LicenseRef-MellowFellows-Noncommercial-1.0
// See LICENSE.md.
#include "menusound.hpp"

#include <windows.h>

#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

#include "LESDK/Headers.hpp"
#include "core/base/makename.hpp"
#include "common/engine.hpp"
#include "core/base/loader_guard.hpp"
#include "core/base/log.hpp"
#include "common/protocol.hpp"
#include "core/base/counters.hpp"
#include "core/ui/biosf.hpp"
#include "hackwatch.hpp"
#include "core/lockstep/lockstep.hpp"
#include "net.hpp"
#include "pointing.hpp"
#include "slider.hpp"
#include "soundprobe.hpp"
#include "uilock.hpp"

using namespace mecoop;

namespace menusound {

namespace {

constexpr uintptr_t kSlotRvas[] = {0xfd87b8, 0x132aca0};
constexpr uintptr_t kPlayRva = 0x191ee0;
constexpr uintptr_t kMovieSoundReturnRva = 0xce4dfd;
constexpr uintptr_t kManagerExecReturnRva = 0x371889, kHandlerExecReturnRva = 0x3524b9;
constexpr size_t kFrameObject = 0x1c;
using PlayFn = uint32_t (*)(UObject* manager, uint64_t name);
PlayFn g_play = nullptr;
std::vector<void**> g_slots;

int g_inFrame = 0;
int g_press = 0;
int g_run = 0;
std::string g_runSwallow;
char const* g_mute = nullptr;
std::vector<uint32_t> g_clips;
int g_arrow = 0;
uint64_t g_clipRuns = 0, g_clipHoverRuns = 0;
std::vector<std::string> g_out;
std::vector<std::string> g_in;
unsigned g_lines = 0;
unsigned g_noComponentLines = 0;
unsigned g_logNext = 0;
bool g_scriptFrames = false;
bool g_logAll = false;
constexpr size_t kMaxQueued = 64;

bool WriteSlot(void** slot, void* fn) {
    DWORD old;
    if (!VirtualProtect(slot, sizeof(void*), PAGE_READWRITE, &old)) return false;
    *slot = fn;
    VirtualProtect(slot, sizeof(void*), old, &old);
    return true;
}

bool OwnFrame() {
    if (g_clips.empty()) return false;
    uint32_t const id = g_clips.back();
    return id == 0x1 || id == 0x2;
}

bool Hovering() {
    if (g_arrow > 0) return true;
    if (g_clips.empty()) return false;
    uint32_t const id = g_clips.back();
    return id == 0x2000 || id == 0x4000 || id == 0x8000 || id == 0x10000;
}

std::string NameOf(uint64_t name) {
    SFXName n;
    memcpy(&n, &name, sizeof n);
    char const* text = n.GetName();
    return text ? text : "None";
}

enum class Watch { None, Copy, View };

Watch Watched(UBioSFPanel const* panel) {
    if (!panel) return Watch::None;
    if (pointing::SharedScreenUp() && pointing::SharedPanel(panel)) return Watch::Copy;
    if (hackwatch::WatchedPanel(panel)) return Watch::View;
    return Watch::None;
}

}

extern "C" uint32_t MECoopMenuSoundPlay(UObject* manager, uint64_t name, UBioSFPanel* panel, void* scriptFrame) {
    loaderguard::Frame frame;
    auto const caller = reinterpret_cast<uintptr_t>(__builtin_return_address(0)) - reinterpret_cast<uintptr_t>(GetModuleHandleW(nullptr));
    bool const movie = caller == kMovieSoundReturnRva;
    if (g_mute && NameOf(name) == g_mute) {
        counters::Add("menusound: dropped", g_mute, "%s", "the host's run of player 2's key (its feedback is player 2's)");
        return 0;
    }
    UObject* const script = g_logNext && g_scriptFrames && (caller == kManagerExecReturnRva || caller == kHandlerExecReturnRva) && scriptFrame
                                ? *reinterpret_cast<UObject**>(static_cast<char*>(scriptFrame) + kFrameObject)
                                : nullptr;
    if (g_logNext && (!movie || g_logAll)) {
        --g_logNext;
        char const* const what = movie ? (panel && panel->nmTag.GetName() ? panel->nmTag.GetName() : "?")
                                 : script && script->Class ? script->Class->Name.GetName() : "-";
        Log("menusound: log: %s played, its caller at rva 0x%llx (%s %s %s, clip event 0x%x, in our frame %d)", NameOf(name).c_str(),
            static_cast<unsigned long long>(caller), movie ? "the movie of panel" : script ? "the script of" : "no panel or script:", what ? what : "?",
            script ? script->Name.GetName() : "", g_clips.empty() ? 0u : g_clips.back(), g_inFrame);
    }
    if (movie && hackwatch::IsView(panel)) {
        counters::Add("menusound: dropped", NameOf(name), "%s", "our view of the partner's hack (the hacker's sound brings it)");
        return 0;
    }
    if (caller == kMovieSoundReturnRva && g_press == 0 && g_run == 0 && Hovering()) {
        counters::Add("menusound: hover", NameOf(name), "%s 0x%x", g_arrow > 0 ? "a wheel's arrow" : "a clip event", g_arrow > 0 ? 0u : g_clips.back());
        return g_play(manager, name);
    }
    bool const press = g_press > 0 || g_run > 0;
    Watch const watch = movie ? Watched(panel) : Watch::None;
    if (!press && watch == Watch::None) return g_play(manager, name);
    std::string sound = NameOf(name);
    if (sound.size() > proto::kMaxMenuSound) sound.resize(proto::kMaxMenuSound);
    if (!press && watch == Watch::Copy && OwnFrame()) {
        counters::Add("menusound: own", sound, "a movie's own frame 0x%x (each game's own)", g_clips.back());
        return g_play(manager, name);
    }
    if (g_run > 0 && g_press == 0 && !g_runSwallow.empty() && sound == g_runSwallow) {
        g_runSwallow.clear();
        counters::Add("menusound: dropped", sound, "%s", "the commit's press (its marks sounded)");
        return 0;
    }
    if (slider::InPositional()) {
        counters::Add("menusound: own", sound, "a list's positional selection (each game's own)");
        return g_play(manager, name);
    }
    if (g_inFrame > 0 && !uilock::GivingBack() && !press) {
        counters::Add("menusound: dropped", sound, "our own run's (the partner's sound brings it)");
        return 0;
    }
    if (g_out.size() < kMaxQueued) g_out.push_back(sound);
    else counters::Add("menusound: over", sound, "more than %zu in a frame", kMaxQueued);
    counters::Add(press ? "menusound: pressed" : "menusound: noted", sound, "%s", press ? "a player's press we ran (a mark, player 2's kept click, a commit's effects)" : "a player's own");
    return g_play(manager, name);
}

namespace {

__attribute__((naked)) uint32_t PlayHook(UObject*, uint64_t) {
    __asm__ volatile("movq %r14, %r8\n\tmovq %rbx, %r9\n\tjmp MECoopMenuSoundPlay");
}

}

FrameScope::FrameScope() {
    ++g_inFrame;
}

FrameScope::~FrameScope() {
    --g_inFrame;
}

PressScope::PressScope() {
    ++g_press;
}

PressScope::~PressScope() {
    --g_press;
}

RunScope::RunScope(char const* pressSound) {
    if (g_run++ == 0) g_runSwallow = pressSound ? pressSound : "";
}

RunScope::~RunScope() {
    if (--g_run == 0) g_runSwallow.clear();
}

MuteScope::MuteScope(char const* sound) {
    g_mute = sound;
}

MuteScope::~MuteScope() {
    g_mute = nullptr;
}

void PlayPress(char const* sound) {
    UBioSFManager* manager = flash::Manager();
    if (!manager || !sound) return;
    PressScope press;
    UBioSFManager_execPlayGuiSound_Parms p{};
    p.nmSound = MakeName(sound);
    CallFunction(manager, L"PlayGuiSound", &p, true);
}

bool PlayHere(char const* sound) {
    UBioSFManager* manager = flash::Manager();
    if (!manager || !sound) return false;
    UBioSFManager_execPlayGuiSound_Parms p{};
    p.nmSound = MakeName(sound);
    CallFunction(manager, L"PlayGuiSound", &p, true);
    return true;
}

void OnClipEvent(uint32_t eventId, bool after) {
    if (!after) {
        g_clips.push_back(eventId);
        ++g_clipRuns;
        if (Hovering()) ++g_clipHoverRuns;
    }
    else if (!g_clips.empty()) g_clips.pop_back();
}

namespace {

constexpr char const* kArrowPanels[] = {"Conversation", "MenuBrowser"};
flash::Function* g_arrowFn = nullptr;
unsigned g_arrowLines = 0;

void ArrowBody(flash::Movie const& movie, flash::CallParams const& call) {
    ++g_arrow;
    movie.Invoke("_root.mecoop_setArrowPosition", call.result, call.args, call.count);
    --g_arrow;
}

void WrapArrows() {
    for (char const* tag : kArrowPanels) {
        flash::Movie const movie = flash::Movie::Of(flash::FindPanel(tag));
        if (!movie || !movie.Defined("_root.setArrowPosition") || movie.Defined("_root.mecoop_setArrowPosition")) continue;
        if (!g_arrowFn) g_arrowFn = new flash::Function(&ArrowBody);
        movie.Copy("_root.setArrowPosition", "_root.mecoop_setArrowPosition");
        flash::Value fn;
        movie.CreateFunction(&fn, g_arrowFn);
        movie.Set("_root.setArrowPosition", fn);
        if (g_arrowLines++ < 50) Log("menusound: %s's setArrowPosition wrapped (its sound a hover's)", tag);
    }
}

void UnwrapArrows() {
    for (char const* tag : kArrowPanels) {
        flash::Movie const movie = flash::Movie::Of(flash::FindPanel(tag));
        if (!movie || !movie.Defined("_root.mecoop_setArrowPosition")) continue;
        movie.Copy("_root.mecoop_setArrowPosition", "_root.setArrowPosition");
        movie.Set("_root.mecoop_setArrowPosition", flash::Value());
    }
}

bool PartnerPlays() {
    return lockstep::Driven() ? net::ClientInSession() && !net::ClientLoading() : net::HostWithPartner();
}

}

bool Install() {
    auto const base = reinterpret_cast<uintptr_t>(GetModuleHandleW(nullptr));
    if (!loaderguard::Available()) return Log("menusound: WARNING the loader has no MECoopLoaderEnter/Leave (older loader): PlayGuiSound not wrapped"), false;
    auto* hooked = reinterpret_cast<bool (*)()>(GetProcAddress(GetModuleHandleW(MECOOP_LOADER_FILE), MECOOP_LOADER_CLIPEVENTHOOKED));
    if (!hooked || !hooked())
        return Log("menusound: WARNING the loader's clip event run isn't hooked (an older loader, or another build): PlayGuiSound not wrapped"), false;
    static constexpr unsigned char kLoad[] = {0x49, 0x8b, 0xbe, 0x48, 0x01, 0x00, 0x00}, kCall[] = {0xff, 0xd3};
    if (memcmp(reinterpret_cast<void const*>(base + 0xce4db4), kLoad, sizeof kLoad) || memcmp(reinterpret_cast<void const*>(base + 0xce4dfb), kCall, sizeof kCall))
        return Log("menusound: WARNING the fscommand handler's char-8 branch isn't the supported build's (its r14 load or its slot call): PlayGuiSound not wrapped"),
               false;
    for (uintptr_t rva : kSlotRvas)
        if (reinterpret_cast<uintptr_t>(*reinterpret_cast<void**>(base + rva)) != base + kPlayRva)
            return Log("menusound: WARNING a GUI manager's PlayGuiSound slot (rva 0x%llx) isn't the supported build's: not wrapped",
                       static_cast<unsigned long long>(rva)),
                   false;
    struct Bytes {
        uintptr_t rva;
        std::vector<unsigned char> b;
    };
    Bytes const frames[] = {{0x37180d, {0x48, 0x8b, 0xda}},
                            {0x37181c, {0x48, 0x8b, 0x4b, 0x1c}},
                            {0x371883, {0xff, 0x90, 0x48, 0x03, 0x00, 0x00}},
                            {0x35243d, {0x48, 0x8b, 0xda}},
                            {0x35244c, {0x48, 0x8b, 0x4b, 0x1c}},
                            {0x3524b3, {0xff, 0x90, 0xe8, 0x02, 0x00, 0x00}},
                            {0x1a8050, {0x48, 0x8b, 0x89, 0x80, 0x00, 0x00, 0x00, 0x48, 0x85, 0xc9, 0x74, 0x16, 0x48, 0x8b, 0x89, 0x48, 0x01, 0x00, 0x00, 0x48,
                                        0x85, 0xc9, 0x74, 0x0a, 0x48, 0x8b, 0x01, 0x48, 0xff, 0xa0, 0x48, 0x03, 0x00, 0x00, 0xc3}}};
    g_scriptFrames = true;
    for (Bytes const& f : frames)
        if (memcmp(reinterpret_cast<void const*>(base + f.rva), f.b.data(), f.b.size())) g_scriptFrames = false;
    if (!g_scriptFrames) Log("menusound: WARNING the script natives' PlayGuiSound calls aren't the supported build's: a script's sound not told by its object");
    g_play = reinterpret_cast<PlayFn>(base + kPlayRva);
    for (uintptr_t rva : kSlotRvas) {
        auto** slot = reinterpret_cast<void**>(base + rva);
        if (!WriteSlot(slot, reinterpret_cast<void*>(&PlayHook))) return Log("menusound: WARNING a PlayGuiSound slot couldn't be written"), false;
        g_slots.push_back(slot);
    }
    Log("menusound: PlayGuiSound wrapped in %zu GUI managers' tables (the shared menus' sounds, both ways)", g_slots.size());
    return true;
}

void Uninstall() {
    for (void** slot : g_slots) WriteSlot(slot, reinterpret_cast<void*>(g_play));
    g_slots.clear();
    UnwrapArrows();
}

void FrameStart() {
    if (!g_slots.empty()) WrapArrows();
    if (!g_out.empty()) {
        proto::MenuSound m;
        m.names = std::move(g_out);
        g_out.clear();
        if (m.names.size() > proto::kMaxMenuSounds) {
            counters::Add("menusound: over", "message", "%zu sounds in a frame, %zu sent", m.names.size(), proto::kMaxMenuSounds);
            m.names.resize(proto::kMaxMenuSounds);
        }
        bool const sent = net::SendMenuSound(m);
        if (g_lines++ < 200) Log("menusound: %zu sound(s) to the partner (%s, first %s)", m.names.size(), sent ? "sent" : "no partner", m.names[0].c_str());
    }
    if (g_in.empty()) return;
    std::vector<std::string> const in = std::move(g_in);
    g_in.clear();
    UBioSFManager* manager = flash::Manager();
    for (std::string const& sound : in) {
        if (!manager || !PartnerPlays()) {
            counters::Add("menusound: partner's not played", sound, "no session here, or a load under way");
            continue;
        }
        UAudioDevice* const device = soundprobe::AudioDevice();
        int const before = device ? static_cast<int>(device->AudioComponents.Count()) : -1;
        UBioSFManager_execPlayGuiSound_Parms p{};
        p.nmSound = MakeName(sound);
        CallFunction(manager, L"PlayGuiSound", &p, true);
        int const after = device ? static_cast<int>(device->AudioComponents.Count()) : -1;
        UAudioComponent* c = nullptr;
        for (int i = before; before >= 0 && i < after; ++i) {
            UAudioComponent* const added = device->AudioComponents.GetData()[i];
            if (!added || added->Owner || !added->bAutoDestroy || added->bFinished) continue;
            if (c) {
                c = nullptr;
                break;
            }
            c = added;
        }
        if (c) c->bNonRealtime = 1;
        counters::Add("menusound: partner's played", sound, "%s",
                      c ? "at our frame start, real time" : after == before ? "at our frame start, no component made" : "at our frame start, not told");
        if (!c && after != before && g_noComponentLines++ < 20)
            Log("menusound: WARNING the partner's %s played and its component not told among the audio device's new entries (its list %d, "
                "then %d): it waits for our world if paused",
                sound.c_str(), before, after);
    }
}

void ToPartner(char const* sound) {
    if (g_out.size() < kMaxQueued) g_out.push_back(sound);
    else counters::Add("menusound: over", sound, "more than %zu in a frame", kMaxQueued);
    counters::Add("menusound: forwarded", sound, "a world sound of ours the partner hears too");
}

void OnPartner(proto::MenuSound const& m) {
    for (std::string const& sound : m.names)
        if (g_in.size() < kMaxQueued) g_in.push_back(sound);
}

void Command(std::string const& arg) {
    if (arg.rfind("play ", 0) == 0) {
        if (!PlayHere(arg.substr(5).c_str())) return Log("menusound: play: no GUI manager");
        return Log("menusound: play: %s through the manager's PlayGuiSound", arg.substr(5).c_str());
    }
    if (arg.rfind("log", 0) == 0) {
        std::string const n = arg.size() > 4 ? arg.substr(4) : "";
        g_logNext = n == "off" ? 0 : static_cast<unsigned>(std::strtoul(n.c_str(), nullptr, 10));
        g_logAll = n.find(" all") != std::string::npos;
        return Log("menusound: log: the next %u PlayGuiSound call(s) through our wrap logged%s", g_logNext, g_logAll ? ", a movie's own too" : "");
    }
    Log("menusound: %s, %zu slot(s) wrapped, a shared screen %s; %zu noted and %zu of the partner's waiting; %zu clip event(s) running, %llu run, %llu of them a hover's",
        g_play ? "on" : "off", g_slots.size(), pointing::SharedScreenUp() ? "up" : "not up", g_out.size(), g_in.size(), g_clips.size(),
        static_cast<unsigned long long>(g_clipRuns), static_cast<unsigned long long>(g_clipHoverRuns));
}

}
