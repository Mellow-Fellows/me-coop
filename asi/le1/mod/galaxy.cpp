// Copyright © 2026 Konstantin Köppe and Dominik König (Mellow Fellows) and contributors (see CONTRIBUTORS)
// SPDX-License-Identifier: LicenseRef-MellowFellows-Noncommercial-1.0
// See LICENSE.md.
#include "galaxy.hpp"

#include <windows.h>

#include <intrin.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <deque>
#include <string>
#include <vector>

#include "LESDK/Headers.hpp"
#include "agree.hpp"
#include "common/engine.hpp"
#include "core/base/loader_guard.hpp"
#include "core/base/log.hpp"
#include "core/session/names.hpp"
#include "core/base/objref.hpp"
#include "core/base/reflect.hpp"
#include "core/base/counters.hpp"
#include "core/ui/biosf.hpp"
#include "core/lockstep/lockstep.hpp"
#include "msgbox.hpp"
#include "net.hpp"
#include "notice.hpp"
#include "pointing.hpp"
#include "recorder_items.hpp"
#include "screens.hpp"
#include "uilock.hpp"

using namespace mecoop;
namespace R = mecoop::record;

namespace galaxy {

namespace {

constexpr uintptr_t kCommandSlotRva = 0x126d3f0;
constexpr uintptr_t kCommandRva = 0xaf84e0;
constexpr size_t kCommandSlot = 0x318 / 8;
enum : uint8_t { kClose = 1, kSelect = 3, kBack = 4, kScan = 5, kClosePlanet = 6 };
constexpr uint8_t kBoxYes = msgbox::kA, kBoxNo = msgbox::kB;
constexpr int kGalaxyMode = 9;
constexpr int kPlanet = 4;
using CommandFn = void (*)(UObject* handler, uint8_t command, TArray<FString>* arguments);
constexpr uintptr_t kDispatchReturnRva = 0x1a4085;

CommandFn g_original = nullptr;
void** g_slot = nullptr;
uintptr_t g_dispatchReturn = 0;
UFunction* g_travelConfirm = nullptr;

constexpr size_t kKeptStates = 8;
struct Map {
    ObjRef<UBioSFPanel> panel;
    int level = 0;
    uint32_t commits = 0;
    uint32_t due = 0;
    uint32_t openingWorld = 0, openingPass = 0;
    bool partnerZoom = false;
    std::vector<bool> byPartner;
    std::deque<proto::MapCheck> after;
} g_map;
ObjRef<AActor> g_crosshair;
bool g_applying = false;
bool g_partnerRun = false;
uint8_t g_did = 0;
unsigned g_lines = 0;

constexpr char kPressName[] = "_root.landOnPress";
constexpr char kPressKept[] = "_root.mecoop_landOnPress";
flash::Function* g_pressFn = nullptr;
bool g_inPress = false;
bool g_pressHides = false;
uint32_t g_hostPresses = 0;
unsigned g_testBusy = 0;
struct PressSeen {
    unsigned commands = 0;
    uint8_t command = 0;
} g_pressSeen;

struct Caught {
    uint8_t command = 0;
    proto::MapBasis basis;
    bool hid = false;
    uint32_t hostPresses = 0;
};
constexpr size_t kMaxCaught = 8;
std::vector<Caught> g_caught;
struct Out {
    uint32_t sequence = 0;
    uint8_t command = 0;
    bool hid = false;
    uint8_t level = 0;
    uint32_t commits = 0;
    uint32_t hostPresses = 0;
    ObjRef<UBioSFPanel> panel;
};
std::deque<Out> g_out;
unsigned g_clickLines = 0;
struct Own {
    bool valid = false;
    FVector at{};
    ObjRef<AActor> selected;
};
struct BoxKey {
    bool valid = false;
    proto::AgreeBox key;
    ObjRef<UBioSFPanel> panel;
    bool byPartner = false;
    Own own;
};
BoxKey g_hostBox, g_ourBox;
ObjRef<UBioSFPanel> g_ourMap;
Own g_restoreDue;

void Note(std::wstring const& text) {
    if (g_clickLines++ < 300) Log("galaxy: event, no note: %s", names::Plain(text).c_str());
}

ABioPlayerController* Controller() {
    APlayerController* pc = LocalPlayerController();
    return pc && pc->IsA(ABioPlayerController::StaticClass()) ? static_cast<ABioPlayerController*>(pc) : nullptr;
}

UBioCameraBehaviorGalaxy* Camera() {
    ABioPlayerController* pc = Controller();
    USFXGameModeManager* manager = pc ? pc->GameModeManager : nullptr;
    if (!manager || manager->GameModes.Count() <= kGalaxyMode) return nullptr;
    USFXGameModeBase* mode = manager->GameModes.GetData()[kGalaxyMode];
    return mode && mode->IsA(USFXGameModeGalaxy::StaticClass()) ? static_cast<USFXGameModeGalaxy*>(mode)->GalaxyCam : nullptr;
}

UBioSFHandler_GalaxyMap* Handler(UBioSFPanel* panel) {
    UClass* cls = UBioSFHandler_GalaxyMap::StaticClass();
    if (panel->m_DefaultHandler && panel->m_DefaultHandler->IsA(cls)) return static_cast<UBioSFHandler_GalaxyMap*>(panel->m_DefaultHandler);
    for (unsigned i = 0; i < panel->ScriptHandlers.Count(); ++i)
        if (UBioSFHandler* h = panel->ScriptHandlers.GetData()[i]; h && h->IsA(cls)) return static_cast<UBioSFHandler_GalaxyMap*>(h);
    return nullptr;
}

int CurrentMode() {
    ABioPlayerController* pc = Controller();
    return pc && pc->GameModeManager ? pc->GameModeManager->CurrentMode : -1;
}

bool Live(AActor* a) {
    if (!a) return false;
    auto const& objects = *UObject::GObjObjects;
    int const index = a->ObjectInternalInteger;
    return index >= 0 && static_cast<unsigned>(index) < objects.Count() && objects.GetData()[index] == a && !a->bDeleteMe;
}

std::string TagText(AActor* a) {
    if (!Live(a)) return {};
    char const* t = a->Tag.GetName();
    std::string s = t ? t : "None";
    if (a->Tag.Number > 0) s += "_" + std::to_string(a->Tag.Number - 1);
    return s;
}

proto::MapCheck StateNow(UBioCameraBehaviorGalaxy* c, uint32_t commits) {
    proto::MapCheck m;
    m.up = true, m.commits = commits, m.level = static_cast<uint8_t>(c->m_nCurrentState), m.activeWorld = c->m_nActiveWorld;
    m.cluster = TagText(c->m_pSelectedCluster), m.system = TagText(c->m_pSelectedSystem), m.planet = TagText(c->m_pSelectedPlanet);
    for (unsigned i = 0; i < c->m_pDynamicObjects.Count(); ++i) {
        AActor* o = c->m_pDynamicObjects.GetData()[i];
        if (!Live(o)) continue;
        ++m.objects;
        m.objectsSum += static_cast<uint32_t>(wire::PathHash(TagText(o)));
    }
    return m;
}

void Keep(UBioCameraBehaviorGalaxy* c) {
    g_map.after.push_back(StateNow(c, g_map.commits));
    while (g_map.after.size() > kKeptStates) g_map.after.pop_front();
}

std::string StateText(proto::MapCheck const& m) {
    char buf[400];
    snprintf(buf, sizeof buf, "level %u, active world %d, cluster %s, system %s, planet %s, %u objects (sum %08x)", m.level, m.activeWorld,
             m.cluster.empty() ? "none" : m.cluster.c_str(), m.system.empty() ? "none" : m.system.c_str(), m.planet.empty() ? "none" : m.planet.c_str(),
             m.objects, m.objectsSum);
    return buf;
}

int32_t IndexOf(UBioCameraBehaviorGalaxy* c, AActor* a) {
    if (!c || !a) return -1;
    for (unsigned i = 0; i < c->m_pDynamicObjects.Count(); ++i)
        if (c->m_pDynamicObjects.GetData()[i] == a) return static_cast<int32_t>(i);
    return -1;
}

char const* CommandName(unsigned command) {
    static char const* const names[] = {"?", "Close", "Initialize", "Select", "back", "Scan", "ClosePlanet"};
    return command < 7 ? names[command] : "?";
}

struct Seen {
    bool up = false;
    int level = 0;
    float zoom = 0;
    bool box = false, closing = false, refresh = false;
    AActor* selected = nullptr;
    bool hidden = false;
};
Seen Look(UBioSFHandler_GalaxyMap* h, UBioCameraBehaviorGalaxy* c) {
    Seen s;
    s.up = flash::FindPanel("GalaxyMap") != nullptr;
    if (h) s.box = h->m_bWaitingForMsgBox != 0, s.closing = h->m_bClosingPlanet != 0;
    if (!c) return s;
    s.level = c->m_nCurrentState, s.zoom = c->m_fZoomTime, s.refresh = c->m_bRefreshPlanetUsable != 0;
    if (Live(c->m_pSelectedObject)) s.selected = c->m_pSelectedObject, s.hidden = s.selected->bHidden != 0;
    return s;
}
uint8_t EffectsOf(Seen const& before, Seen const& after) {
    uint8_t e = 0;
    if (after.zoom != before.zoom) e |= R::kMapZoom;
    if (after.box && !before.box) e |= R::kMapBox;
    if (after.closing && !before.closing) e |= R::kMapClosingPlanet;
    if (after.refresh && !before.refresh) e |= R::kMapRefreshUsable;
    if (before.selected && before.hidden && Live(before.selected) && !before.selected->bHidden) e |= R::kMapUnhidden;
    if (after.level != before.level) e |= R::kMapLevel;
    return e;
}

bool ConfirmBox(UBioSFHandler_GalaxyMap* map, msgbox::Box* out) {
    return msgbox::Find([map](UObject* object, char const* function) { return object == map && strcmp(function, "TravelConfirm") == 0; }, out);
}

bool WriteSlot(void** slot, void* fn) {
    DWORD old;
    if (!VirtualProtect(slot, sizeof(void*), PAGE_READWRITE, &old)) return false;
    *slot = fn;
    VirtualProtect(slot, sizeof(void*), old, &old);
    return true;
}

void ReadBasis(UBioCameraBehaviorGalaxy* c, proto::MapBasis* b) {
    b->level = static_cast<uint8_t>(c->m_nCurrentState), b->commits = g_map.commits;
    if (AActor* crosshair = c->m_pCrossHairObject; Live(crosshair))
        b->hasCursor = true, b->cursor[0] = crosshair->Location.X, b->cursor[1] = crosshair->Location.Y, b->cursor[2] = crosshair->Location.Z;
    if (AActor* selected = c->m_pSelectedObject; Live(selected)) b->selected = TagText(selected), b->index = IndexOf(c, selected);
}

Own KeepOwn(UBioCameraBehaviorGalaxy* c) {
    Own o;
    if (AActor* x = c ? c->m_pCrossHairObject : nullptr; Live(x)) {
        o.valid = true, o.at = x->Location;
        if (Live(c->m_pSelectedObject)) o.selected = c->m_pSelectedObject;
    }
    return o;
}

bool PutBackOwn(UBioCameraBehaviorGalaxy* c, Own const& o) {
    AActor* x = c ? c->m_pCrossHairObject : nullptr;
    if (!o.valid || !Live(x)) return false;
    AActor_execSetLocation_Parms p;
    p.NewLocation = o.at;
    CallFunction(x, L"SetLocation", &p, true);
    AActor* selected = o.selected.Held();
    c->m_pSelectedObject = Live(selected) ? selected : nullptr;
    return true;
}

bool BoxOverMap() {
    return msgbox::AnyUp() != nullptr;
}

std::string ManagerPress(flash::Movie const& movie) {
    int const id = movie.Defined("_root.BUTTON_LAND_SURVEY") ? static_cast<int>(movie.Number("_root.BUTTON_LAND_SURVEY", -1)) : -1;
    return id < 0 ? std::string() : "_root.buttonManager.aElements." + std::to_string(id) + ".pressFunction";
}

void PressBody(flash::Movie const& movie, flash::CallParams const& call) {
    bool const outer = g_inPress, outerHides = g_pressHides;
    g_inPress = true, g_pressHides = movie.Bool("_root.surveyButtonVisible");
    movie.Invoke(kPressKept, call.result, call.args, call.count);
    g_inPress = outer, g_pressHides = outerHides;
}

void WrapMap(UBioSFPanel* panel) {
    flash::Movie const movie = flash::Movie::Of(panel);
    if (!movie || !movie.Defined(kPressName) || movie.Defined(kPressKept)) return;
    std::string const press = ManagerPress(movie);
    if (press.empty() || !movie.Defined(press.c_str())) return;
    if (!g_pressFn) g_pressFn = new flash::Function(&PressBody);
    movie.Copy(kPressName, kPressKept);
    flash::Value fn;
    movie.CreateFunction(&fn, g_pressFn);
    movie.Set(kPressName, fn);
    movie.Set(press.c_str(), fn);
    Log("galaxy: the map movie's Land/Survey press wrapped (landOnPress and its button manager's element %s)", press.c_str());
}

void UnwrapMap(UBioSFPanel* panel) {
    flash::Movie const movie = flash::Movie::Of(panel);
    if (!movie || !movie.Defined(kPressKept)) return;
    movie.Copy(kPressKept, kPressName);
    if (std::string const press = ManagerPress(movie); !press.empty() && movie.Defined(press.c_str())) movie.Copy(kPressKept, press.c_str());
    movie.Set(kPressKept, flash::Value());
}

bool InvokePress(UBioSFPanel* panel, uint8_t want, PressSeen* seen) {
    WrapMap(panel);
    flash::Movie const movie = flash::Movie::Of(panel);
    g_pressSeen = {};
    if (movie && movie.Defined(kPressKept)) movie.Invoke(kPressName, nullptr);
    *seen = g_pressSeen;
    g_pressSeen = {};
    return seen->commands == 1 && seen->command == want;
}

bool ClientCatch(UBioSFHandler_GalaxyMap* h, uint8_t command) {
    if (command != kClose && command != kSelect && command != kBack && command != kScan) return false;
    UBioCameraBehaviorGalaxy* c = Camera();
    if (!c) {
        if (g_clickLines++ < 300) Log("galaxy: our command %u (%s) from our map's movie: no galaxy camera here, nothing", command, CommandName(command));
        return true;
    }
    bool const guarded = command != kScan && (c->m_fZoomTime != 0 || h->m_bWaitingForMsgBox || (command == kBack && c->m_nCurrentState == kPlanet && h->m_bClosingPlanet));
    UBioSFPanel* panel = h->oPanel;
    bool const covered = BoxOverMap() || !panel || !panel->IsVisible;
    if (guarded || covered) {
        if (g_clickLines++ < 300)
            Log("galaxy: our command %u (%s) from our map's movie at level %d: our map takes none now (zoom %.3f, waiting for a box %u, closing planet %u, a box "
                "over it or hidden %u), so no request, as the game alone does nothing",
                command, CommandName(command), c->m_nCurrentState, c->m_fZoomTime, h->m_bWaitingForMsgBox ? 1u : 0u, h->m_bClosingPlanet ? 1u : 0u, covered ? 1u : 0u);
        return true;
    }
    if (g_caught.size() >= kMaxCaught) {
        if (g_clickLines++ < 300) Log("galaxy: WARNING more than %zu commands of our map's movie in one frame: command %u dropped", kMaxCaught, command);
        return true;
    }
    Caught k;
    k.command = command;
    ReadBasis(c, &k.basis);
    k.basis.press = g_inPress;
    k.hid = g_inPress && g_pressHides, k.hostPresses = g_hostPresses;
    g_caught.push_back(std::move(k));
    return true;
}

void CommandHook(UObject* handlerObject, uint8_t command, TArray<FString>* arguments) {
    loaderguard::Frame frame;
    if (g_inPress) ++g_pressSeen.commands, g_pressSeen.command = command;
    Observe();
    auto* h = static_cast<UBioSFHandler_GalaxyMap*>(handlerObject);
    if (lockstep::Driven() && !g_applying && reinterpret_cast<uintptr_t>(_ReturnAddress()) == g_dispatchReturn && ClientCatch(h, command)) return;
    UBioCameraBehaviorGalaxy* c = Camera();
    Seen const before = Look(h, c);
    R::ScreenCommand m;
    m.command = command, m.level = static_cast<uint8_t>(before.level), m.commits = g_map.commits;
    m.selected = TagText(before.selected), m.index = m.selected.empty() ? -1 : IndexOf(c, before.selected);
    if (AActor* crosshair = c ? c->m_pCrossHairObject : nullptr; Live(crosshair))
        m.hasCursor = true, m.cursor[0] = crosshair->Location.X, m.cursor[1] = crosshair->Location.Y, m.cursor[2] = crosshair->Location.Z;
    m.press = g_inPress ? static_cast<uint8_t>(R::kMapPressButton | (g_partnerRun ? R::kMapPressPartner : 0)) : 0;
    bool const inPass = rec::Recording() || rec::InReplayedUnit();
    bool const refreshOnly = lockstep::Driven() && g_applying && command == kSelect && before.level == kPlanet && c;
    if (refreshOnly) c->m_bRefreshPlanetUsable = 1;
    else g_original(handlerObject, command, arguments);
    Seen const after = Look(h, Camera());
    m.effects = EffectsOf(before, after);
    bool const ours = g_applying;
    if (ours || g_partnerRun) g_did = m.effects;
    if (g_lines++ < 2000)
        Log("galaxy: command %u (%s) at level %d, zoom %.3f, selected %s (%d), %s a pass: did 0x%x, the map %s (%s%s%s)", command, CommandName(command),
            before.level, before.zoom, m.selected.empty() ? "none" : m.selected.c_str(), m.index, inPass ? "inside" : "outside", m.effects,
            after.up ? "up" : "gone",
            ours ? "ours, the host's" : g_partnerRun ? ("player " + std::to_string(net::RequestSlot() + 1) + "'s request, run by us").c_str() : "our movie's or a module's",
            g_inPress ? ", from the Land/Survey button's press" : "", refreshOnly ? "; not run here, the planet's usable flag asked" : "");
    if (!lockstep::Driven() && command != kClosePlanet && (m.effects & (R::kMapZoom | R::kMapClosingPlanet))) g_map.partnerZoom = g_partnerRun;
    if ((command == kSelect || command == kBack || command == kScan) && m.effects && after.up) {
        rec::ItemPlace const place = rec::OnScreenCommand(m);
        if ((m.effects & R::kMapBox) && place.recorded && !lockstep::Driven()) {
            g_hostBox = {};
            g_hostBox.valid = true, g_hostBox.key = {proto::AgreeBoxKind::MapConfirm, static_cast<uint8_t>(place.world), place.gap, place.index};
            g_hostBox.byPartner = g_partnerRun;
        }
    }
    if (!ours && lockstep::Driven() && (command == kSelect || command == kBack || command == kScan) && m.effects &&
        !(m.effects & (R::kMapZoom | R::kMapClosingPlanet | R::kMapLevel))) {
        Log("galaxy: WARNING a command %u (%s) of our own moved our galaxy map (did 0x%x) with no host's item behind it", command,
            CommandName(command), m.effects);
        net::Diverged("our galaxy map moved by a command of its own, with no command of the host's behind it");
    }
}

}

bool Install() {
    auto const base = reinterpret_cast<uintptr_t>(GetModuleHandleW(nullptr));
    if (!loaderguard::Available())
        return Log("galaxy: WARNING the loader has no MECoopLoaderEnter/Leave (older loader): the map handler's command function not wrapped"), false;
    auto** slot = reinterpret_cast<void**>(base + kCommandSlotRva);
    if (reinterpret_cast<uintptr_t>(*slot) != base + kCommandRva)
        return Log("galaxy: WARNING the galaxy map handler's command slot holds rva 0x%llx, not the supported build's 0x%llx (another module's wrap?): "
                   "not wrapped",
                   static_cast<unsigned long long>(reinterpret_cast<uintptr_t>(*slot) - base), static_cast<unsigned long long>(kCommandRva)),
               false;
    UObject* confirm = EngineFindObject("SFXGame.BioSFHandler_GalaxyMap.TravelConfirm");
    if (!confirm || !confirm->IsA(UFunction::StaticClass()))
        return Log("galaxy: WARNING SFXGame.BioSFHandler_GalaxyMap.TravelConfirm not found: the map's confirm box can't be recorded"), false;
    g_travelConfirm = static_cast<UFunction*>(confirm);
    g_dispatchReturn = base + kDispatchReturnRva;
    g_original = reinterpret_cast<CommandFn>(*slot);
    if (!WriteSlot(slot, reinterpret_cast<void*>(&CommandHook))) return Log("galaxy: WARNING the map handler's command slot couldn't be written"), false;
    g_slot = slot;
    Log("galaxy: the galaxy map handler's command function wrapped (its slot at rva 0x%llx)", static_cast<unsigned long long>(kCommandSlotRva));
    return true;
}

void Uninstall() {
    UnwrapMap(flash::FindPanel("GalaxyMap"));
    if (!g_slot) return;
    WriteSlot(g_slot, reinterpret_cast<void*>(g_original));
    g_slot = nullptr;
}

void Observe() {
    UBioSFPanel* panel = flash::FindPanel("GalaxyMap");
    UBioCameraBehaviorGalaxy* c = panel ? Camera() : nullptr;
    if (!panel || !c) {
        if (g_map.panel.Kept())
            Log("galaxy: our galaxy map is gone after %u level changes (%u of them asked by the host's items)", g_map.commits, g_map.due);
        g_map = {}, g_hostBox = {};
        return;
    }
    if (Live(c->m_pCrossHairObject)) g_crosshair = c->m_pCrossHairObject;
    if (!g_map.panel.Is(panel)) {
        g_map = {}, g_hostBox = {};
        g_map.panel = panel, g_map.level = c->m_nCurrentState;
        Keep(c);
        bool inPass = false;
        if (!lockstep::Driven() && rec::Position(&g_map.openingWorld, &g_map.openingPass, &inPass))
            Log("galaxy: our galaxy map is up (its opening: pass %u of world %u): %s", g_map.openingPass, g_map.openingWorld, StateText(g_map.after.back()).c_str());
        else Log("galaxy: our galaxy map is up: %s", StateText(g_map.after.back()).c_str());
        return;
    }
    if (c->m_nCurrentState == g_map.level) return;
    int const from = g_map.level;
    g_map.level = c->m_nCurrentState, ++g_map.commits;
    Keep(c);
    Log("galaxy: our galaxy map's level change %u from level %d (zoom %.3f): %s", g_map.commits, from, c->m_fZoomTime, StateText(g_map.after.back()).c_str());
    R::ScreenCommand m;
    m.level = static_cast<uint8_t>(g_map.level), m.commits = g_map.commits;
    rec::OnScreenCommand(m);
    if (!lockstep::Driven()) {
        if (g_map.byPartner.size() <= g_map.commits) g_map.byPartner.resize(g_map.commits + 1, false);
        g_map.byPartner[g_map.commits] = g_map.partnerZoom;
    }
    if (lockstep::Driven() && g_map.commits > g_map.due) {
        Log("galaxy: WARNING our galaxy map's level change %u (level %d -> %d) has no host's item behind it (%u asked of it)", g_map.commits, from,
            g_map.level, g_map.due);
        net::Diverged("our galaxy map changed level with no command of the host's behind it");
    }
}

Close CloseHostsMap() {
    UBioSFPanel* panel = flash::FindPanel("GalaxyMap");
    if (!panel) return Close::NoMap;
    uilock::Owned owned("our close of the galaxy map as the host's");
    UBioSFHandler_GalaxyMap* handler = Handler(panel);
    UBioCameraBehaviorGalaxy* camera = Camera();
    if (!handler || !camera) {
        Log("galaxy: WARNING our galaxy map is up with no %s: not closed", handler ? "galaxy camera" : "handler of its own");
        return Close::Stayed;
    }
    int const level = camera->m_nCurrentState, exitRow = camera->m_nExitMap;
    float const zoom = camera->m_fZoomTime;
    unsigned const box = handler->m_bWaitingForMsgBox;
    camera->m_nExitMap = -1;
    camera->m_fZoomTime = 0;
    handler->m_bWaitingForMsgBox = 0;
    auto* command = reinterpret_cast<CommandFn>((*reinterpret_cast<void***>(handler))[kCommandSlot]);
    TArray<FString> arguments;
    command(handler, kClose, &arguments);
    if (flash::FindPanel("GalaxyMap")) {
        Log("galaxy: WARNING our galaxy map is still up after its Close (level %d, zoom %.3f, exit row %d, waiting for a box %u before; game mode %d now)",
            level, zoom, exitRow, box, CurrentMode());
        return Close::Stayed;
    }
    Log("galaxy: our galaxy map closed as the host's, with no travel of its own (level %d, zoom %.3f, exit row %d, waiting for a box %u before; game mode %d now)",
        level, zoom, exitRow, box, CurrentMode());
    return Close::Closed;
}

void OnHostClose(uint32_t gap) {
    Log("galaxy: the host closed its galaxy map at gap %u: ours closes here", gap);
    Close const closed = CloseHostsMap();
    if (closed == Close::Closed) return;
    if (closed == Close::NoMap) {
        Log("galaxy: WARNING the host closed its galaxy map at gap %u, and ours isn't up", gap);
        return net::Diverged("the host closed its galaxy map, and ours wasn't up");
    }
    net::Diverged("the host closed its galaxy map, and ours stayed up");
}

void OnHostConfirm(R::UiClose const& answer, uint32_t gap) {
    Own const own = g_ourBox.own;
    g_ourBox = {};
    UBioSFPanel* panel = flash::FindPanel("GalaxyMap");
    UBioSFHandler_GalaxyMap* h = panel ? Handler(panel) : nullptr;
    UBioCameraBehaviorGalaxy* c = panel ? Camera() : nullptr;
    msgbox::Box box;
    if (!h || !c || !ConfirmBox(h, &box)) {
        Log("galaxy: WARNING the host answered its galaxy map's confirm box at gap %u, and ours isn't up (map %s; %s)", gap, h ? "up" : "not up",
            msgbox::BoxesText().c_str());
        return net::Diverged("the host answered its galaxy map's confirm box, and ours isn't up");
    }
    if (answer.command != kBoxYes && answer.command != kBoxNo) {
        Log("galaxy: WARNING the host's answer %u to its galaxy map's confirm box at gap %u is no button its TravelConfirm takes", answer.command, gap);
        return net::Diverged("the host's answer to its galaxy map's confirm box isn't one ours takes");
    }
    if (box.handler->nInputCallbackContext != answer.context) {
        Log("galaxy: WARNING the host's galaxy map's confirm box at gap %u has context %d, ours %d", gap, answer.context, box.handler->nInputCallbackContext);
        return net::Diverged("our galaxy map's confirm box isn't the host's (another context)");
    }
    msgbox::Press(box.handler, answer.command);
    bool const yes = answer.command == kBoxYes;
    bool const gone = !ConfirmBox(h, nullptr), waiting = h->m_bWaitingForMsgBox != 0, zooms = c->m_fZoomTime > 0;
    if (!gone || waiting || zooms != yes) {
        Log("galaxy: WARNING the host's answer %u to its galaxy map's confirm box at gap %u did otherwise here: the box %s, waiting %u, zoom %.3f",
            answer.command, gap, gone ? "gone" : "still up", waiting ? 1u : 0u, c->m_fZoomTime);
        return net::Diverged("our galaxy map's confirm box did otherwise than the host's answer");
    }
    if (yes) ++g_map.due;
    bool const restored = !yes && PutBackOwn(c, own);
    Log("galaxy: the host answered its galaxy map's confirm box %s at gap %u: ours too, our map %s%s", yes ? "yes" : "no", gap,
        yes ? "zooms in" : "stays", restored ? "; our own crosshair and selection back" : "");
}

void OnHostCommand(R::ScreenCommand const& command, uint8_t world, uint32_t gap, uint32_t item) {
    UBioSFPanel* panel = flash::FindPanel("GalaxyMap");
    UBioSFHandler_GalaxyMap* h = panel ? Handler(panel) : nullptr;
    UBioCameraBehaviorGalaxy* c = panel ? Camera() : nullptr;
    proto::AgreeBox const key{proto::AgreeBoxKind::MapConfirm, world, gap, item};
    bool const opensBox = command.command == kSelect && (command.effects & R::kMapBox);
    auto diverge = [&](char const* why) {
        if (opensBox) agree::BoxMissing(key, why);
        net::Diverged(why);
    };
    if (!h || !c) {
        if (!command.command) {
            Log("galaxy: WARNING the host's level change %u on its galaxy map (to level %u) at gap %u, and our map isn't up", command.commits,
                command.level, gap);
            return diverge("the host's galaxy map changed level, and our map isn't up");
        }
        Log("galaxy: WARNING the host's galaxy map command %u at gap %u, and our map isn't up", command.command, gap);
        return diverge("the host's galaxy map command came, and our map isn't up");
    }
    if (!command.command) Observe();
    if (!command.command && g_map.commits < command.commits) {
        Log("galaxy: WARNING the host's galaxy map made its level change %u (to level %u), ours %u, and nothing here brings it (level %d, zoom %.3f, "
            "first half %u, closing planet %u, game mode %d, %u asked of it)",
            command.commits, command.level, g_map.commits, c->m_nCurrentState, c->m_fZoomTime, c->m_bFirstStage ? 1u : 0u, h->m_bClosingPlanet ? 1u : 0u,
            CurrentMode(), g_map.due);
        return diverge("the host's galaxy map changed level, and nothing brings ours there");
    }
    if (!command.command) {
        Log("galaxy: the host's level change %u (to level %u) at gap %u: ours is made (%u here)", command.commits, command.level, gap, g_map.commits);
        return;
    }
    if (c->m_nCurrentState != command.level || g_map.commits != command.commits) {
        Log("galaxy: WARNING the host's galaxy map command %u at gap %u came at level %u after %u level changes; ours is at level %d after %u",
            command.command, gap, command.level, command.commits, c->m_nCurrentState, g_map.commits);
        return diverge("our galaxy map is elsewhere than the host's at its command");
    }
    bool const press = (command.press & R::kMapPressButton) && !(command.press & R::kMapPressPartner);
    TArray<FString> arguments;
    auto run = [&](uint8_t which) {
        g_applying = true, g_did = 0;
        PressSeen seen;
        bool ran = true;
        if (press) ran = InvokePress(panel, which, &seen), ++g_hostPresses;
        else reinterpret_cast<CommandFn>((*reinterpret_cast<void***>(h))[kCommandSlot])(h, which, &arguments);
        g_applying = false;
        if (!ran)
            Log("galaxy: WARNING our Land/Survey press for the host's command %u (%s) at gap %u sent %u commands (the last %u), not the host's one",
                which, CommandName(which), gap, seen.commands, seen.command);
        return ran;
    };
    if (command.command == kSelect && command.level == kPlanet) {
        if (command.effects != R::kMapRefreshUsable) {
            Log("galaxy: WARNING the host's Select at a planet at gap %u did 0x%x, which ours doesn't follow", gap, command.effects);
            return diverge("the host's Select at a planet did what ours doesn't follow");
        }
        if (!run(kSelect)) return diverge("our Land/Survey press didn't send the host's Select at the planet");
        if (g_did != command.effects) {
            Log("galaxy: WARNING the host's Select at the planet at gap %u did 0x%x there, 0x%x here", gap, command.effects, g_did);
            return diverge("our galaxy map's command did otherwise than the host's");
        }
        Log("galaxy: the host's Select at the planet at gap %u: our planet's usable flag asked again, the command not run (it would land)%s", gap,
            press ? "; through our movie's Land/Survey press, as the host's" : "");
        return;
    }
    AActor* const crosshair = c->m_pCrossHairObject;
    Own const own = KeepOwn(c);
    if (command.hasCursor) {
        if (!Live(crosshair)) {
            Log("galaxy: WARNING the host's galaxy map command %u at gap %u has a crosshair at level %u, ours none", command.command, gap, command.level);
            return diverge("the host's galaxy map has a crosshair, ours none");
        }
        AActor_execSetLocation_Parms p;
        p.NewLocation.X = command.cursor[0], p.NewLocation.Y = command.cursor[1], p.NewLocation.Z = command.cursor[2];
        CallFunction(crosshair, L"SetLocation", &p, true);
    }
    AActor* selected = nullptr;
    if (!command.selected.empty()) {
        TArray<AActor*>& objects = c->m_pDynamicObjects;
        selected = command.index >= 0 && static_cast<unsigned>(command.index) < objects.Count() ? objects.GetData()[command.index] : nullptr;
        if (std::string const ours = TagText(selected); ours != command.selected) {
            Log("galaxy: WARNING the host's selection %s (its object %d of %u) at gap %u isn't ours (%s there)", command.selected.c_str(), command.index,
                objects.Count(), gap, ours.empty() ? "none" : ours.c_str());
            PutBackOwn(c, own);
            return diverge("the host's selection on its galaxy map isn't ours");
        }
    }
    c->m_pSelectedObject = selected;
    if (!run(command.command)) {
        PutBackOwn(c, own);
        return diverge("our Land/Survey press didn't send the host's command");
    }
    if (g_did != command.effects) {
        Log("galaxy: WARNING the host's galaxy map command %u (%s) at gap %u did 0x%x there, 0x%x here (level %u, selected %s)", command.command,
            CommandName(command.command), gap, command.effects, g_did, command.level, command.selected.empty() ? "none" : command.selected.c_str());
        return diverge("our galaxy map's command did otherwise than the host's");
    }
    if (command.effects & (R::kMapZoom | R::kMapClosingPlanet | R::kMapLevel)) ++g_map.due;
    bool const restored = !(g_did & (R::kMapZoom | R::kMapClosingPlanet | R::kMapLevel | R::kMapBox)) && PutBackOwn(c, own);
    if (g_did & R::kMapBox) {
        msgbox::Box box;
        if (!ConfirmBox(h, &box)) {
            Log("galaxy: WARNING the host's Select at gap %u opened our jump's confirm box's wait (did 0x%x) and no box is up here (%s)", gap, g_did,
                msgbox::BoxesText().c_str());
            return diverge("our run of the host's Select opened no jump confirm box panel here");
        }
        g_ourBox = {};
        g_ourBox.valid = true, g_ourBox.key = key, g_ourBox.own = own;
        uilock::MarkShared(box.panel, agree::BoxCatch()), g_ourBox.panel = box.panel;
    }
    Log("galaxy: the host's galaxy map command %u (%s) at gap %u ran here at level %u with %s selected: did 0x%x, as the host's%s%s%s", command.command,
        CommandName(command.command), gap, command.level, command.selected.empty() ? "none" : command.selected.c_str(), g_did,
        restored ? "; our own crosshair and selection back" : "", (g_did & R::kMapBox) ? "; our jump's confirm box shared for the ready check" : "",
        press ? "; through our movie's Land/Survey press" : "");
}

std::string HoldFor(R::ScreenCommand const& command, bool first) {
    UBioSFPanel* panel = flash::FindPanel("GalaxyMap");
    UBioSFHandler_GalaxyMap* h = panel ? Handler(panel) : nullptr;
    UBioCameraBehaviorGalaxy* c = panel ? Camera() : nullptr;
    if (!h || !c) return {};
    bool const mode9 = CurrentMode() == kGalaxyMode;
    if (command.command) {
        if (!flash::Movie::Of(panel).Bool("bInitializeGalaxy")) return "the host's galaxy map command: our map's movie isn't initialized yet";
        if (mode9 && c->m_fZoomTime > 0) return "the host's galaxy map command: our map's zoom is still running";
        if (mode9 && h->m_bClosingPlanet) return "the host's galaxy map command: our planet panel is still closing";
        return {};
    }
    if (g_map.commits >= command.commits) return {};
    bool const coming = mode9 && g_map.commits + 1 == command.commits && g_map.due >= command.commits;
    std::string const which = "the host's level change " + std::to_string(command.commits) + " on its galaxy map: ";
    if (coming && c->m_fZoomTime > 0 && c->m_bFirstStage) return which + "our zoom's first half is still running";
    if (coming && h->m_bClosingPlanet && c->m_nCurrentState == kPlanet) return which + "our planet panel is still closing (its zoom follows)";
    return first ? std::string() : which + "an item of the host's before it runs first";
}

void FillCheck(proto::MapCheck* out) {
    Observe();
    *out = {};
    UBioSFPanel* panel = flash::FindPanel("GalaxyMap");
    UBioSFHandler_GalaxyMap* h = panel ? Handler(panel) : nullptr;
    if (!panel || g_map.after.empty()) return;
    *out = g_map.after.back();
    out->box = h && h->m_bWaitingForMsgBox;
}

uint16_t CheckDiffers(proto::MapCheck const& host) {
    Observe();
    static unsigned lines = 0;
    UBioSFPanel* panel = flash::FindPanel("GalaxyMap");
    UBioSFHandler_GalaxyMap* h = panel ? Handler(panel) : nullptr;
    bool const up = panel && !g_map.after.empty();
    if (!up && !host.up) return 0;
    if (up != host.up) {
        if (lines++ < 40) Log("net join:   map: %s here, %s on the host", up ? "up" : "not up", host.up ? "up" : "not up");
        return proto::kPartUi;
    }
    bool const box = h && h->m_bWaitingForMsgBox;
    if (box != host.box) {
        if (lines++ < 40) Log("net join:   map: its confirm box %s here, %s on the host", box ? "up" : "not up", host.box ? "up" : "not up");
        return proto::kPartUi;
    }
    proto::MapCheck const* ours = nullptr;
    for (proto::MapCheck const& m : g_map.after)
        if (m.commits == host.commits) ours = &m;
    if (!ours) {
        if (lines++ < 40)
            Log("net join:   map: the host's state after its level change %u, ours not here (%u made here, the oldest kept %u)", host.commits,
                g_map.commits, g_map.after.front().commits);
        return proto::kPartUi;
    }
    if (ours->level == host.level && ours->activeWorld == host.activeWorld && ours->cluster == host.cluster && ours->system == host.system &&
        ours->planet == host.planet && ours->objects == host.objects && ours->objectsSum == host.objectsSum)
        return 0;
    counters::Add("net join:   map: the map part differs after a level change", "", "level change %u ours is at %s; the host's at %s", host.commits,
                  StateText(*ours).c_str(), StateText(host).c_str());
    if (lines++ < 40)
        Log("net join:   map: after level change %u ours is at %s; the host's at %s", host.commits, StateText(*ours).c_str(), StateText(host).c_str());
    return proto::kPartUi;
}

AActor* Crosshair() {
    if (UBioCameraBehaviorGalaxy* c = Camera(); c && Live(c->m_pCrossHairObject)) g_crosshair = c->m_pCrossHairObject;
    return g_crosshair.Held();
}

void OnProcessEvent(UObject* self, UFunction* function, void* parms) {
    if (!function || function != g_travelConfirm || !self || !parms) return;
    auto const* p = static_cast<UBioSFHandler_GalaxyMap_execTravelConfirm_Parms const*>(parms);
    if (g_hostBox.valid && !lockstep::Driven()) {
        agree::OnHostBoxAnswer(g_hostBox.key, p->bAPressed != 0);
        if (!p->bAPressed && g_hostBox.own.valid) g_restoreDue = g_hostBox.own;
        if (p->bAPressed) g_map.partnerZoom = false;
    }
    g_hostBox = {};
    R::UiClose answer;
    answer.kind = R::UiCloseKind::MapConfirm, answer.command = p->bAPressed ? kBoxYes : kBoxNo, answer.context = p->nContext;
    rec::OnUiClose(answer);
}

namespace {

void OurBoxEnded() {
    if (!g_ourBox.valid || uilock::IsShared(g_ourBox.panel.Held())) return;
    uilock::End end{};
    if (!uilock::TakeEnd(g_ourBox.panel.Raw(), &end)) {
        Log("galaxy: WARNING our jump's confirm box's mark ended with no end kept (a read our frame starts missed): our box reset");
    } else if (end == uilock::End::Unowned) {
        Log("galaxy: WARNING our jump's confirm box went with no decision of the host's (%s): a divergence", msgbox::BoxesText().c_str());
        agree::BoxMissing(g_ourBox.key, "our jump's confirm box went with no decision of the host's");
        net::Diverged("a player's jump confirm box went with no decision of the host's");
    } else {
        Log("galaxy: our jump's confirm box went: %s", uilock::EndName(end));
    }
    g_ourBox = {};
}

void OurMapEnded() {
    if (!g_ourMap.Kept() || uilock::IsShared(g_ourMap.Held())) return;
    uilock::End end{};
    if (!uilock::TakeEnd(g_ourMap.Raw(), &end)) {
        Log("galaxy: WARNING our galaxy map's mark ended with no end kept (a read our frame starts missed): our map reset");
    } else if (end == uilock::End::Unowned) {
        Log("galaxy: WARNING our galaxy map went with no decision of the host's (after %u level changes; game mode %d): a divergence", g_map.commits,
            CurrentMode());
        if (g_ourBox.valid) agree::BoxMissing(g_ourBox.key, "our galaxy map went with no decision of the host's"), g_ourBox = {};
        net::Diverged("a player's galaxy map went with no decision of the host's");
    } else {
        Log("galaxy: our galaxy map went: %s", uilock::EndName(end));
    }
    g_ourMap = {};
}

void SendCaught() {
    if (g_caught.empty()) return;
    uint8_t world = 0;
    uint32_t replayed = 0;
    lockstep::ReplayedPass(&world, &replayed);
    uint32_t const opening = pointing::HostMapOpening();
    for (Caught const& k : g_caught) {
        proto::ScreenRequest r;
        r.screen = R::Screen::GalaxyMap, r.kismetWorld = world, r.pass = opening;
        r.calls.push_back({R::MenuCall::MapCommand, k.command, {}});
        r.map = k.basis;
        uint32_t const sequence = screens::SendRequest(r);
        g_out.push_back({sequence, k.command, k.hid, k.basis.level, k.basis.commits, k.hostPresses, g_map.panel});
        if (g_clickLines++ < 300)
            Log("galaxy: our %s on our shared map (level %u after %u level changes, selected %s (%d), our crosshair %s): request %u to the host (its map's "
                "opening at pass %u of world %u)",
                CommandName(k.command), k.basis.level, k.basis.commits, k.basis.selected.empty() ? "none" : k.basis.selected.c_str(), k.basis.index,
                k.basis.hasCursor ? "shown" : "none", sequence, opening, world);
    }
    g_caught.clear();
}

}

void FrameStart() {
    if (UBioSFPanel* map = flash::FindPanel("GalaxyMap")) WrapMap(map);
    if (g_restoreDue.valid && !lockstep::Driven()) {
        UBioSFPanel* map = flash::FindPanel("GalaxyMap");
        UBioCameraBehaviorGalaxy* c = map ? Camera() : nullptr;
        if (c && c->m_fZoomTime == 0 && PutBackOwn(c, g_restoreDue) && g_clickLines++ < 300)
            Log("galaxy: our own crosshair and selection back after our jump box's No to a player's Select");
        g_restoreDue = {};
    }
    if (!lockstep::Driven() || !net::ClientInSession() || net::ClientLoading()) {
        if ((!g_caught.empty() || !g_out.empty()) && g_clickLines++ < 300)
            Log("galaxy: our world goes (a load, the session's end): %zu caught commands and %zu unanswered requests of ours dropped", g_caught.size(), g_out.size());
        g_caught.clear(), g_out.clear();
        if (lockstep::Driven() && net::ClientInSession()) return OurBoxEnded(), OurMapEnded();
        g_ourBox = {}, g_ourMap = {};
        return;
    }
    OurBoxEnded();
    OurMapEnded();
    UBioSFPanel* panel = flash::FindPanel("GalaxyMap");
    if (!panel) {
        g_caught.clear();
        if (g_ourBox.valid) {
            Log("galaxy: our galaxy map went with our jump's confirm box up: out of step at its ready check");
            agree::BoxMissing(g_ourBox.key, "our galaxy map went with its confirm box up");
            g_ourBox = {};
        }
        return;
    }
    uilock::MarkShared(panel, uilock::Catch{});
    g_ourMap = panel;
    SendCaught();
}

bool HostConfirmBox(proto::AgreeBox* key, UBioSFPanel** panel, proto::AgreeBoxRule* rule) {
    if (lockstep::Driven() || !g_hostBox.valid) return false;
    UBioSFPanel* map = flash::FindPanel("GalaxyMap");
    UBioSFHandler_GalaxyMap* h = map ? Handler(map) : nullptr;
    msgbox::Box box;
    if (!h || !h->m_bWaitingForMsgBox || !ConfirmBox(h, &box)) return false;
    *key = g_hostBox.key, *panel = box.panel, *rule = proto::AgreeBoxRule::ReadyCancel;
    return true;
}

bool ClientConfirmBox(proto::AgreeBox* key, UBioSFPanel** panel, proto::AgreeBoxRule* rule) {
    if (!lockstep::Driven() || !g_ourBox.valid) return false;
    UBioSFPanel* box = g_ourBox.panel.Held();
    if (!box || !uilock::IsShared(box)) return false;
    *key = g_ourBox.key, *panel = box, *rule = proto::AgreeBoxRule::ReadyCancel;
    return true;
}

UBioSFPanel* HostMap(CrosshairPlace* out) {
    *out = {};
    UBioSFPanel* panel = flash::FindPanel("GalaxyMap");
    UBioCameraBehaviorGalaxy* camera = panel ? Camera() : nullptr;
    if (!camera) return nullptr;
    out->level = camera->m_nCurrentState, out->zooming = camera->m_fZoomTime != 0;
    out->opening = g_map.panel.Is(panel) ? g_map.openingPass : 0;
    if (AActor* crosshair = camera->m_pCrossHairObject; crosshair && !crosshair->bDeleteMe) {
        out->shown = true, out->x = crosshair->Location.X, out->y = crosshair->Location.Y, out->z = crosshair->Location.Z;
        out->pitch = crosshair->Rotation.Pitch, out->yaw = crosshair->Rotation.Yaw, out->roll = crosshair->Rotation.Roll;
    }
    return panel;
}

void OnRequest(proto::ScreenRequest const& m) {
    if (lockstep::Driven()) return;
    using K = proto::ScreenAnswerKind;
    uint8_t const command = m.calls.size() == 1 ? m.calls[0].command : 0;
    auto answer = [&](K kind, char const* why) {
        proto::ScreenAnswer a;
        a.sequence = m.sequence, a.kind = kind;
        net::SendScreenAnswer(a);
        if (g_clickLines++ >= 300) return;
        if (why)
            Log("galaxy: player %d's request %u (%s at level %u after %u level changes, selected %s) refused: %s", net::RequestSlot() + 1, m.sequence,
                CommandName(command), m.map.level, m.map.commits, m.map.selected.empty() ? "none" : m.map.selected.c_str(), why);
    };
    UBioSFPanel* panel = flash::FindPanel("GalaxyMap");
    UBioSFHandler_GalaxyMap* h = panel ? Handler(panel) : nullptr;
    UBioCameraBehaviorGalaxy* c = panel ? Camera() : nullptr;
    if (!h || !c || !g_map.panel.Is(panel)) return answer(K::Closed, "our galaxy map isn't up");
    if (m.kismetWorld != static_cast<uint8_t>(g_map.openingWorld)) return answer(K::Closed, "it was made in another world of ours");
    if (m.pass != g_map.openingPass) return answer(K::AnotherOpening, "it was made on another opening of our map");
    if (m.calls.size() != 1 || m.calls[0].call != R::MenuCall::MapCommand || (command != kClose && command != kSelect && command != kBack && command != kScan))
        return answer(K::NotAllowed, "not a command our map's movie sends");
    if (m.map.hasCursor && !(std::isfinite(m.map.cursor[0]) && std::isfinite(m.map.cursor[1]) && std::isfinite(m.map.cursor[2])))
        return answer(K::NotAllowed, "its crosshair's place isn't a number");
    if (g_testBusy) return --g_testBusy, answer(K::Busy, "a test's refusal (galaxy test busy)");
    bool const zooming = c->m_fZoomTime != 0 || h->m_bClosingPlanet;
    auto ownFirst = [&] {
        if (m.map.commits > g_map.commits) return false;
        for (uint32_t k = m.map.commits + 1; k <= g_map.commits; ++k)
            if (k >= g_map.byPartner.size() || !g_map.byPartner[k]) return false;
        return !zooming || g_map.partnerZoom;
    };
    if (c->m_nCurrentState != m.map.level || g_map.commits != m.map.commits)
        return ownFirst() ? answer(K::OwnFirst, "our map moved first, by player 2's own earlier request")
                          : answer(K::Stale, "our map moved first (another level or count)");
    if (zooming)
        return ownFirst() ? answer(K::OwnFirst, "our zoom runs, player 2's own earlier request's")
                          : answer(K::Stale, "our map moved first (our zoom, or our planet panel's close, runs)");
    if (h->m_bWaitingForMsgBox)
        return g_hostBox.valid && g_hostBox.byPartner ? answer(K::OwnFirst, "our jump's confirm box is up, player 2's own earlier request's")
                                                       : answer(K::Busy, "our jump's confirm box is up");
    if (BoxOverMap() || !panel->IsVisible) return answer(K::Busy, "a box is up over our map, or our map is hidden");
    AActor* selected = nullptr;
    if (!m.map.selected.empty()) {
        TArray<AActor*>& objects = c->m_pDynamicObjects;
        selected = m.map.index >= 0 && static_cast<unsigned>(m.map.index) < objects.Count() ? objects.GetData()[m.map.index] : nullptr;
        if (TagText(selected) != m.map.selected) return answer(K::Stale, "its selection isn't ours at its place");
    }
    AActor* const crosshair = c->m_pCrossHairObject;
    Own const own = KeepOwn(c);
    if (m.map.hasCursor && Live(crosshair)) {
        AActor_execSetLocation_Parms p;
        p.NewLocation.X = m.map.cursor[0], p.NewLocation.Y = m.map.cursor[1], p.NewLocation.Z = m.map.cursor[2];
        CallFunction(crosshair, L"SetLocation", &p, true);
    }
    c->m_pSelectedObject = selected;
    g_partnerRun = true, g_did = 0;
    PressSeen seen;
    bool ran = true;
    if (m.map.press) ran = InvokePress(panel, command, &seen);
    else {
        auto* fn = reinterpret_cast<CommandFn>((*reinterpret_cast<void***>(h))[kCommandSlot]);
        TArray<FString> arguments;
        fn(h, command, &arguments);
    }
    g_partnerRun = false;
    if (!ran) {
        Log("galaxy: WARNING our Land/Survey press for player %d's request %u (%s) sent %u commands (the last %u), not its one", net::RequestSlot() + 1,
            m.sequence, CommandName(command), seen.commands, seen.command);
        net::Diverged("our Land/Survey press didn't send a player's command");
        if (flash::FindPanel("GalaxyMap") && !(g_did & (R::kMapZoom | R::kMapClosingPlanet | R::kMapLevel | R::kMapBox))) PutBackOwn(c, own);
        return answer(K::Stale, "our Land/Survey press didn't send its command");
    }
    bool const up = flash::FindPanel("GalaxyMap") != nullptr;
    bool const restored = up && !(g_did & (R::kMapZoom | R::kMapClosingPlanet | R::kMapLevel | R::kMapBox)) && PutBackOwn(c, own);
    if (up && (g_did & R::kMapBox) && g_hostBox.valid) g_hostBox.own = own;
    if (g_clickLines++ < 300)
        Log("galaxy: player %d's request %u (%s at level %u, selected %s) run through our own %s at our frame start: did 0x%x, our map %s%s",
            net::RequestSlot() + 1, m.sequence, CommandName(command), m.map.level, m.map.selected.empty() ? "none" : m.map.selected.c_str(),
            m.map.press ? "movie's Land/Survey press" : "handler", g_did, up ? "up" : "gone", restored ? "; our own crosshair and selection back" : "");
    if (!up) Note(net::SlotName(net::RequestSlot()) + (command == kSelect ? L" landed" : L" closed the galaxy map"));
    answer(K::Accepted, nullptr);
}

namespace {
void ShowLandAgain(Out const& out) {
    UBioSFPanel* panel = flash::FindPanel("GalaxyMap");
    UBioCameraBehaviorGalaxy* c = panel ? Camera() : nullptr;
    flash::Movie const movie = panel ? flash::Movie::Of(panel) : flash::Movie();
    if (!c || !movie || !out.panel.Is(panel) || c->m_nCurrentState != out.level || g_map.commits != out.commits || g_hostPresses != out.hostPresses ||
        movie.Bool("_root.surveyButtonVisible")) {
        if (g_clickLines++ < 300)
            Log("galaxy: our refused Land/Survey press's button not shown again: our map moved on, the host's own press ran here since, or it is shown");
        return;
    }
    movie.Set("_root.planetPanelMC.surveyAnim._visible", flash::Value(true));
    movie.Set("_root.surveyButtonVisible", flash::Value(true));
    if (g_clickLines++ < 300) Log("galaxy: our Land/Survey button shown again: the host refused the press that hid it");
}
}

bool OnAnswer(proto::ScreenAnswer const& m) {
    auto it = std::find_if(g_out.begin(), g_out.end(), [&](Out const& o) { return o.sequence == m.sequence; });
    if (it == g_out.end()) return false;
    Out const out = *it;
    uint8_t const command = out.command;
    g_out.erase(it);
    if (g_clickLines++ < 300)
        Log("galaxy: the host's answer to our request %u (%s): %s (kind %u)", m.sequence, CommandName(command),
            m.kind == proto::ScreenAnswerKind::Accepted ? "accepted" : m.kind == proto::ScreenAnswerKind::OwnFirst ? "refused (our own earlier click moved the map first)" : "refused", static_cast<unsigned>(m.kind));
    if (out.hid && m.kind != proto::ScreenAnswerKind::Accepted && m.kind != proto::ScreenAnswerKind::OwnFirst) ShowLandAgain(out);
    return true;
}

void Command(std::string const& arg) {
    if (unsigned n = 0; sscanf(arg.c_str(), "test busy %u", &n) == 1) {
        g_testBusy = n;
        return Log("galaxy: test: the players' next %u map requests answered Busy", n);
    }
    if (!arg.empty() && arg != "status") return Log("usage: galaxy [status] | galaxy test busy <n>");
    UBioSFPanel* panel = flash::FindPanel("GalaxyMap");
    UBioCameraBehaviorGalaxy* c = panel ? Camera() : nullptr;
    Log("galaxy: status side=%s map=%d level=%d commits=%u opening=%u/%u shared=%d caught=%zu out=%zu hostbox=%s ourbox=%s", lockstep::Driven() ? "client" : "host",
        panel && c ? 1 : 0, c ? c->m_nCurrentState : 0, g_map.commits, g_map.openingWorld, g_map.openingPass, panel && uilock::IsShared(panel) ? 1 : 0, g_caught.size(),
        g_out.size(),
        g_hostBox.valid ? (std::to_string(g_hostBox.key.kismetWorld) + "/" + std::to_string(g_hostBox.key.gap) + "/" + std::to_string(g_hostBox.key.item)).c_str() : "-",
        g_ourBox.valid ? (std::to_string(g_ourBox.key.kismetWorld) + "/" + std::to_string(g_ourBox.key.gap) + "/" + std::to_string(g_ourBox.key.item) +
                          (g_ourBox.panel.Kept() ? "" : "(not up)"))
                             .c_str()
                       : "-");
}

void NewSession() {
    g_clickLines = 0, g_caught.clear(), g_out.clear(), g_testBusy = 0;
}

}
