// Copyright © 2026 Konstantin Köppe and Dominik König (Mellow Fellows) and contributors (see CONTRIBUTORS)
// SPDX-License-Identifier: LicenseRef-MellowFellows-Noncommercial-1.0
// See LICENSE.md.
#include "areamap.hpp"

#include <windows.h>

#include <intrin.h>

#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>
#include <utility>
#include <vector>

#include "LESDK/Headers.hpp"
#include "agree.hpp"
#include "common/engine.hpp"
#include "core/base/loader_guard.hpp"
#include "core/base/log.hpp"
#include "core/base/objref.hpp"
#include "core/base/reflect.hpp"
#include "core/ui/biosf.hpp"
#include "core/base/levels.hpp"
#include "core/lockstep/lockstep.hpp"
#include "msgbox.hpp"
#include "net.hpp"
#include "readscreen.hpp"
#include "screens.hpp"
#include "uilock.hpp"
#include "core/base/wrap.hpp"

using namespace mecoop;
namespace R = mecoop::record;
using readscreen::ArgsText;
using readscreen::Counting;
using readscreen::Int;
using readscreen::Invoke;
using readscreen::ParseInt;
using readscreen::PictureScope;
using readscreen::SameSent;
using readscreen::Sent;
using readscreen::SentText;

namespace areamap {

namespace {

constexpr uintptr_t kCommandSlotRva = 0x126cd18;
constexpr uintptr_t kCommandRva = 0xaf8bd0;
constexpr int kAreaMapId = 19;
enum : uint8_t { kStart = 1, kDestination = 2, kJournal = 3, kReturn = 4, kHidePointer = 5, kShowPointer = 6, kZoom = 7 };
constexpr uint8_t kSharedClose = 2, kSharedBack = 1;
constexpr int kDestinationType = 6;
constexpr char const* kReturnText = "$163126";

constexpr uintptr_t kPanelInputSlotRva = 0xfdd508;
constexpr uintptr_t kPanelInputRva = 0x1a3fb0;
using PanelInputFn = void (*)(void* panel, uint8_t event, float value);

UClass* g_mapClass = nullptr;
UClass* g_noteClass = nullptr;
unsigned g_lines = 0, g_commandLines = 0;

ABioWorldInfo* World() {
    return readscreen::World();
}

char const* CommandName(unsigned command) {
    static char const* const names[] = {"none", "start", "destination", "journal", "Return to the Normandy", "pointer hidden", "pointer shown", "zoom"};
    return command < std::size(names) ? names[command] : "?";
}

UBioSFHandler_AreaMap* Handler(UBioSFPanel* panel) {
    return static_cast<UBioSFHandler_AreaMap*>(readscreen::Handler(panel, kAreaMapId, g_mapClass));
}

bool Own(uint8_t command) {
    return command == kHidePointer || command == kShowPointer || command == kZoom;
}

PanelInputFn g_panelInput = nullptr;
void** g_panelSlot = nullptr;
struct Input {
    void* panel = nullptr;
    unsigned depth = 0;
    uint64_t serial = 0;
} g_input;
uint64_t g_lastClick = 0;

ObjRef<UBioSFPanel> g_mapPanel;

void PanelInputHook(void* panel, uint8_t event, float value) {
    loaderguard::Frame frame;
    if (!g_mapPanel.Is(static_cast<UObject*>(panel))) return g_panelInput(panel, event, value);
    Input const outer = g_input;
    g_input.panel = panel, ++g_input.depth, ++g_input.serial;
    g_panelInput(panel, event, value);
    g_input.panel = outer.panel, g_input.depth = outer.depth;
}

bool Double(UBioSFPanel* panel) {
    if (!g_input.depth || g_input.panel != panel) return false;
    if (g_input.serial == g_lastClick) return true;
    g_lastClick = g_input.serial;
    return false;
}

struct Dest {
    bool shown = false;
    double x = 0, y = 0;
    bool operator==(Dest const&) const = default;
};

std::string Num(double v) {
    char b[40];
    snprintf(b, sizeof b, "%.17g", v);
    return b;
}

std::string DestText(Dest const& d) {
    return d.shown ? Num(d.x) + "/" + Num(d.y) : std::string("none");
}

bool DestOf(std::vector<std::string> const& args, Dest* out) {
    if (args.size() < 2) return false;
    char* e0 = nullptr;
    char* e1 = nullptr;
    double const x = strtod(args[0].c_str(), &e0), y = strtod(args[1].c_str(), &e1);
    if (!e0 || *e0 || !e1 || *e1) return false;
    *out = x < 0 || y < 0 ? Dest{} : Dest{true, x, y};
    return true;
}

int DestinationNote(flash::Movie const& m) {
    int const n = Int(m, "_root.map.nMapNotes", 0);
    char path[96];
    for (int i = 0; i < n && i < 256; ++i) {
        snprintf(path, sizeof path, "_root.map.aMapNotesType.%d", i);
        if (Int(m, path, -1) == kDestinationType) return i;
    }
    return -1;
}

Dest StartDestination(flash::Movie const& m) {
    int const i = DestinationNote(m);
    if (i < 0) return {};
    char path[96];
    snprintf(path, sizeof path, "_root.map.aMapNotesObject.%d._visible", i);
    if (!m.Bool(path)) return {};
    char px[96], py[96];
    snprintf(px, sizeof px, "_root.map.aMapNotesPositionX.%d", i);
    snprintf(py, sizeof py, "_root.map.aMapNotesPositionY.%d", i);
    return {true, m.Number(px, 0), m.Number(py, 0)};
}

bool ReturnShown(flash::Movie const& m) {
    return Int(m, "_root.map.nReturnToNormandy", 0) != 0;
}

void ShowDestination(flash::Movie const& m, Dest const& d) {
    double const w = m.Number("_root.map.ORIG_W", 0), h = m.Number("_root.map.ORIG_H", 0);
    if (w <= 0 || h <= 0) return;
    int const note = DestinationNote(m);
    char visible[96];
    snprintf(visible, sizeof visible, "_root.map.aMapNotesObject.%d._visible", note);
    if (!d.shown && (note < 0 || !m.Bool(visible))) return;
    double const cx = m.Number("_root.map.cursorPosition._x", 0), cy = m.Number("_root.map.cursorPosition._y", 0);
    double const selected = m.Number("_root.map.nSelected", -1);
    auto twip = [](double v) { return (std::round(v * 20) + 0.25) / 20; };
    PictureScope picture;
    if (d.shown) {
        m.Set("_root.map.nSelected", flash::Value(-1));
        m.Set("_root.map.cursorPosition._x", flash::Value(twip(d.x * w)));
        m.Set("_root.map.cursorPosition._y", flash::Value(twip(d.y * h)));
    } else {
        m.Set("_root.map.nSelected", flash::Value(note));
    }
    Invoke(m, "_root.map.setDestination");
    m.Set("_root.map.cursorPosition._x", flash::Value(cx));
    m.Set("_root.map.cursorPosition._y", flash::Value(cy));
    m.Set("_root.map.nSelected", flash::Value(selected));
}

void ShowReturn(flash::Movie const& m, int value) {
    m.Set("_root.map.nReturnToNormandy", flash::Value(value));
    flash::Value args[2] = {flash::Value(Int(m, "_root.map.BUTTON_RETURN", -1)), flash::Value(value != 0)};
    m.Invoke("_root.map.buttonManager.setElementVisible", nullptr, args, 2);
    if (value != 0) {
        flash::Value text[2] = {flash::Value("X"), flash::Value(kReturnText)};
        m.Invoke("_root.map.xConnection._xController.setButtonText", nullptr, text, 2);
    } else {
        flash::Value active[2] = {flash::Value("X"), flash::Value(false)};
        m.Invoke("_root.map.xConnection._xController.setButtonActive", nullptr, active, 2);
    }
}

uint32_t DestinationHash(ABioWorldInfo* w) {
    uint32_t x = 2166136261u;
    auto mix = [&](uint32_t v) {
        for (int b = 0; b < 4; ++b) x = (x ^ ((v >> (8 * b)) & 0xff)) * 16777619u;
    };
    if (!w) return 0;
    float const v[3] = {w->m_vDestination.X, w->m_vDestination.Y, w->m_vDestination.Z};
    for (float f : v) {
        uint32_t bits;
        memcpy(&bits, &f, sizeof bits);
        mix(bits);
    }
    FString const& s = w->m_sDestinationAreaMap;
    for (size_t i = 0; i < static_cast<size_t>(s.Length()); ++i) mix(static_cast<uint16_t>((*s)[i]));
    return x;
}

std::string WorldText(ABioWorldInfo* w) {
    if (!w) return "-";
    FString const& s = w->m_sDestinationAreaMap;
    char b[160];
    snprintf(b, sizeof b, "%.9g/%.9g/%.9g/%s", w->m_vDestination.X, w->m_vDestination.Y, w->m_vDestination.Z,
             s.Length() ? ToUtf8(std::wstring_view(*s, s.Length())).c_str() : "");
    return b;
}

bool FindBox(UObject* handler, msgbox::Box* out) {
    return handler && msgbox::Find([handler](UObject* object, char const* function) { return object == handler && strcmp(function, "RTNConfirm") == 0; }, out);
}

struct HostBox {
    bool valid = false;
    proto::AgreeBox key;
    ObjRef<UObject> handler;
} g_hostBox;
struct Answer {
    bool due = false;
    UObject* handler = nullptr;
    bool a = false;
    bool followed = false;
    bool readyCheck = false;
} g_answer;
UFunction* g_rtnFunction = nullptr;
wrap::Wrapped g_rtn{L"Function SFXGame.BioSFHandler_AreaMap.RTNConfirm"};

struct OurBox {
    bool valid = false;
    proto::AgreeBox key;
    ObjRef<UBioSFPanel> panel;
    ObjRef<UObject> handler;
} g_ourBox;

std::string KeyText(proto::AgreeBox const& k) {
    char b[48];
    snprintf(b, sizeof b, "%u/%u/%u", k.kismetWorld, k.gap, k.item);
    return b;
}

struct Start {
    ObjRef<UBioSFPanel> panel;
    bool read = false;
    Dest dest;
    bool returnShown = false;
} g_start;
ObjRef<UBioSFPanel> g_followedPanel;
Dest g_followed, g_movie;
bool g_followedKnown = false;

void EnsureStart(UBioSFPanel* panel, flash::Movie const& m) {
    if (g_start.panel.Is(panel) && g_start.read) return;
    g_start = {};
    g_start.panel = panel, g_start.read = true, g_start.dest = StartDestination(m), g_start.returnShown = ReturnShown(m);
    g_followedPanel = panel, g_followed = g_start.dest, g_movie = g_start.dest, g_followedKnown = true;
    if (g_lines++ < 300)
        Log("areamap: our start's view: the destination %s, Return to the Normandy %s (our own IsAbleToSave's answer)", DestText(g_start.dest).c_str(),
            g_start.returnShown ? "shown" : "hidden");
}

bool CatchClick(UBioSFHandler* h, uint8_t command, std::vector<std::string> const& args) {
    UBioSFPanel* const panel = h ? h->oPanel : nullptr;
    if (!screens::ReadingCopy(panel, R::kMenuMap)) return false;
    if (command == kDestination && Double(panel)) {
        if (g_commandLines++ < 2000) Log("areamap: our copy's 2 (%s) again in the same input event: our click's double, caught with it", ArgsText(args).c_str());
        return true;
    }
    proto::ScreenCall call;
    call.call = R::MenuCall::AreaMap, call.command = command, call.arguments = args;
    if (command == kDestination) call.destination = DestinationHash(World());
    if (!screens::CatchReading(panel, R::kMenuMap, call)) return false;
    if (Dest d; command == kDestination && DestOf(args, &d)) g_movie = d;
    if (g_commandLines++ < 2000)
        Log("areamap: our copy's command %u (%s, %s) caught%s: our click, a request at our next frame start", command, CommandName(command),
            ArgsText(args).c_str(), command == kDestination ? (" on the destination " + WorldText(World())).c_str() : "");
    return true;
}

bool Recordable(UBioSFHandler* h, uint8_t command, std::vector<std::string> const& args) {
    if (command != kDestination || !Double(h ? h->oPanel : nullptr)) return true;
    if (g_commandLines++ < 2000) Log("areamap: our 2 (%s) again in the same input event: our click's double, no item of its own", ArgsText(args).c_str());
    return false;
}

void Recorded(UBioSFHandler* h, uint8_t command, std::vector<std::string> const&, bool done, uint8_t world, uint32_t gap, uint32_t item) {
    if (command != kReturn || !done) return;
    msgbox::Box box;
    if (!FindBox(h, &box)) {
        Log("areamap: our 4 opened no Return to the Normandy box (%s): no ready check", msgbox::BoxesText().c_str());
        return;
    }
    g_hostBox = {};
    g_hostBox.valid = true, g_hostBox.key = {proto::AgreeBoxKind::AreaMapReturn, world, gap, item}, g_hostBox.handler = h;
    if (g_lines++ < 300) Log("areamap: our Return to the Normandy box up (its key %s): the ready check's", KeyText(g_hostBox.key).c_str());
}

void Ran(UBioSFHandler* h, uint8_t command, std::vector<std::string> const&, bool driven) {
    if (command != kStart) return;
    g_lastClick = 0;
    g_mapPanel = h ? h->oPanel : nullptr;
    if (driven) g_start = {};
}

readscreen::Screen g_screen = [] {
    readscreen::Screen s;
    s.slot.name = "map", s.slot.slotRva = kCommandSlotRva, s.slot.fnRva = kCommandRva;
    s.page = R::kMenuMap, s.call = R::MenuCall::AreaMap, s.start = kStart, s.own = &Own;
    s.name = &CommandName, s.catchClick = &CatchClick, s.ran = &Ran, s.recordable = &Recordable, s.recorded = &Recorded;
    return s;
}();

void CommandHook(UObject* handlerObject, uint8_t command, TArray<FString>* arguments) {
    loaderguard::Frame frame;
    readscreen::OnCommand(g_screen, handlerObject, command, arguments, readscreen::FromDispatch(_ReturnAddress()));
}

void RtnWrapper(UObject* self, FFrame* stack, void* result) {
    loaderguard::Frame frame;
    g_rtn.original(self, stack, result);
    if (lockstep::Driven() || !g_answer.due || g_answer.handler != self) return;
    Answer const a = std::exchange(g_answer, Answer{});
    g_hostBox = {};
    screens::Recorded const r =
        screens::RecordReading(R::kMenuMap, R::MenuCall::AreaMapReturn, a.a ? msgbox::kA : msgbox::kB, {}, a.followed, a.readyCheck);
    if (g_lines++ < 300)
        Log("areamap: our Return to the Normandy box answered %s: %s", a.a ? "yes" : "no",
            r.done ? (a.followed ? "an item" : "an item (the ready check's, with no followed map)") : "no item (no ready check, no followed map)");
}

bool WriteSlot(void** slot, void* fn) {
    DWORD old;
    if (!VirtualProtect(slot, sizeof(void*), PAGE_READWRITE, &old)) return false;
    *slot = fn;
    VirtualProtect(slot, sizeof(void*), old, &old);
    return true;
}

constexpr char const* kPartnerClips[kPartnerChannels] = {"_root.map.mapLoader.playerPositionContainer.mecoopPartner",
                                                         "_root.map.mapLoader.playerPositionContainer.mecoopPartner2"};
constexpr char const* kPartnerNames[kPartnerChannels] = {"mecoopPartner", "mecoopPartner2"};
struct PartnerClip {
    bool made = false, failed = false, shown = false;
    uint32_t rgb = 0;
    double x = -1e9, y = -1e9, sx = -1e9, sy = -1e9;
    bool logged = false;
} g_partner[kPartnerChannels];
flash::MovieMark g_partnerMarks[kPartnerChannels] = {flash::MovieMark("_root.mecoopPartnerMark"), flash::MovieMark("_root.mecoopPartnerMark2")};

bool Tint(flash::Movie const& m, char const* clip, uint32_t rgb) {
    flash::Value target, object;
    if (!m.Get(clip, &target) || target.IsUndefined()) return false;
    m.CreateObject(&object, "Color", &target, 1);
    std::string const color = std::string(clip) + "Color";
    if (object.IsUndefined() || !m.Set(color.c_str(), object)) return false;
    flash::Value arg(static_cast<double>(rgb));
    return m.Invoke((color + ".setRGB").c_str(), nullptr, &arg, 1);
}

UBioSFPanel* SharedMap() {
    UBioSFPanel* panel = Panel();
    if (!panel || !Started()) return nullptr;
    if (lockstep::Driven() ? !screens::ReadingCopy(panel, R::kMenuMap) : !screens::Follows(R::kMenuMap)) return nullptr;
    return panel;
}

}

bool Install() {
    g_mapClass = UBioSFHandler_PCAreaMap::StaticClass();
    g_noteClass = ABioMapNote::StaticClass();
    if (!g_mapClass || !g_noteClass || !UBioSFHandler_AreaMap::StaticClass() || !ABioWorldInfo::StaticClass())
        return Log("areamap: WARNING the area map's classes aren't found: not wrapped"), false;
    UObject* rtn = EngineFindObject("SFXGame.BioSFHandler_AreaMap.RTNConfirm");
    if (!rtn || !rtn->IsA(UFunction::StaticClass())) return Log("areamap: WARNING BioSFHandler_AreaMap.RTNConfirm not found: not wrapped"), false;
    g_rtnFunction = static_cast<UFunction*>(rtn);
    if (!readscreen::Install(g_screen.slot, &CommandHook)) return false;
    if (!g_panelSlot) {
        auto const base = reinterpret_cast<uintptr_t>(GetModuleHandleW(nullptr));
        auto** slot = reinterpret_cast<void**>(base + kPanelInputSlotRva);
        if (reinterpret_cast<uintptr_t>(*slot) != base + kPanelInputRva)
            return Log("areamap: WARNING the panels' input dispatch slot holds rva 0x%llx, not the supported build's 0x%llx: not wrapped",
                       static_cast<unsigned long long>(reinterpret_cast<uintptr_t>(*slot) - base), static_cast<unsigned long long>(kPanelInputRva)),
                   false;
        g_panelInput = reinterpret_cast<PanelInputFn>(*slot);
        if (!WriteSlot(slot, reinterpret_cast<void*>(&PanelInputHook))) return Log("areamap: WARNING the panels' input dispatch slot couldn't be written"), false;
        g_panelSlot = slot;
    }
    if (!wrap::Wrap(g_rtn, &RtnWrapper) || wrap::IndexMissed(g_rtn)) return Log("areamap: WARNING RTNConfirm not wrapped: the box's answer can't be an item"), false;
    Log("areamap: the panels' input dispatch (rva 0x%llx) and RTNConfirm wrapped", static_cast<unsigned long long>(kPanelInputSlotRva));
    return true;
}

void Uninstall() {
    readscreen::Uninstall(g_screen.slot, &CommandHook);
    if (g_panelSlot) {
        if (*g_panelSlot == reinterpret_cast<void*>(&PanelInputHook)) WriteSlot(g_panelSlot, reinterpret_cast<void*>(g_panelInput));
        else Log("areamap: WARNING the panels' input dispatch slot holds another wrap than ours at our unwrap: left as it is");
        g_panelSlot = nullptr;
    }
    wrap::Unwrap(g_rtn);
}

UBioSFPanel* Panel() {
    return readscreen::Panel("Map");
}

bool Started() {
    UBioSFPanel* panel = Panel();
    flash::Movie const m = panel && Handler(panel) ? flash::Movie::Of(panel) : flash::Movie();
    return m && m.Number("_root.map.ORIG_W", 0) > 0;
}

void HostFrameStart(bool followed) {
    if (!followed) return;
    if (g_hostBox.valid && !FindBox(g_hostBox.handler.Get(), nullptr)) {
        if (g_lines++ < 300) Log("areamap: our Return to the Normandy box %s is gone", KeyText(g_hostBox.key).c_str());
        g_hostBox = {};
    }
}

std::vector<std::string> ViewArguments() {
    UBioSFPanel* panel = Panel();
    flash::Movie const m = panel ? flash::Movie::Of(panel) : flash::Movie();
    Dest const d = m ? StartDestination(m) : Dest{};
    return {std::to_string(m ? Int(m, "_root.map.nReturnToNormandy", 0) : 0), d.shown ? "1" : "0", Num(d.x), Num(d.y)};
}

char const* RunRequest(proto::ScreenRequest const& m, proto::ScreenAnswerKind* kind) {
    using K = proto::ScreenAnswerKind;
    bool firstDestination = true;
    bool closedByIt = false;
    for (proto::ScreenCall const& c : m.calls) {
        UBioSFPanel* panel = Panel();
        UBioSFHandler_AreaMap* h = Handler(panel);
        if (closedByIt && (!panel || !h)) {
            if (g_lines++ < 300) Log("areamap: player %d's %s after its close: our map gone by it, nothing more (as the game alone's)", net::RequestSlot() + 1,
                                     R::MenuCallName(c.call));
            return nullptr;
        }
        if (!panel || !h || !Started()) return *kind = K::Closed, "our area map isn't up (an earlier click of the request closed it)";
        if (char const* why = screens::UnderBox(c, kind)) return why;
        flash::Movie const movie = flash::Movie::Of(panel);
        std::vector<Sent> expect;
        char const* in = nullptr;
        char const* what = "";
        Counting counting;
        if (c.call == R::MenuCall::SharedIGG) {
            if (c.command != kSharedClose && c.command != kSharedBack) return *kind = K::NotAllowed, "a SharedIGG command the area map's movie doesn't send";
            Invoke(movie, c.command == kSharedClose ? "_root.map.ExitMap" : "_root.map.onButtonB");
            what = c.command == kSharedClose ? "close (ExitMap)" : "back (onButtonB)";
            closedByIt = true;
        } else if (c.call == R::MenuCall::AreaMap && c.command == kDestination) {
            Dest d;
            if (!DestOf(c.arguments, &d)) return *kind = K::NotAllowed, "a destination without its two numbers";
            if (firstDestination && c.destination != DestinationHash(World())) return *kind = K::Stale, "our destination isn't the one its click was made on";
            firstDestination = false;
            readscreen::ToSlot(h, kDestination, c.arguments);
            expect = {{kDestination, c.arguments}};
            ShowDestination(movie, d);
            what = "destination";
        } else if (c.call == R::MenuCall::AreaMap && c.command == kJournal) {
            readscreen::ToSlot(h, kJournal, c.arguments);
            expect = {{kJournal, c.arguments}};
            what = "journal";
        } else if (c.call == R::MenuCall::AreaMap && c.command == kReturn) {
            if (g_hostBox.valid && FindBox(g_hostBox.handler.Get(), nullptr)) {
                in = "our Return to the Normandy box up";
            } else {
                if (!ReturnShown(movie)) return *kind = K::NotAllowed, "our area map doesn't offer Return to the Normandy";
                Invoke(movie, "_root.map.returnOnPress");
                expect = {{kReturn, {}}};
            }
            what = "Return to the Normandy";
        } else {
            return *kind = K::NotAllowed, "an area map command its movie's clicks don't send";
        }
        char const* differs = nullptr;
        if (!in && !SameSent(expect, &differs)) {
            Log("areamap: WARNING our run of player %d's %s sent %s, a click's would send %s (%s)", net::RequestSlot() + 1, what, SentText(readscreen::SentNow()).c_str(),
                SentText(expect).c_str(), differs);
            return *kind = K::Stale, "our run of it didn't send what its click would (its own guard)";
        }
        if (g_lines++ < 300)
            Log("areamap: player %d's %s (%s) %s", net::RequestSlot() + 1, what, ArgsText(c.arguments).c_str(),
                in ? (std::string("found our map in its state already (") + in + "): nothing run").c_str()
                   : ("run by our handler's slot or our movie's own function: " + SentText(readscreen::SentNow())).c_str());
    }
    return nullptr;
}

bool AsksBoxUp(proto::ScreenCall const& c) {
    return c.call == R::MenuCall::AreaMap && c.command == kReturn && !lockstep::Driven() && g_hostBox.valid && FindBox(g_hostBox.handler.Get(), nullptr);
}

void ClientFrameStart() {
    UBioSFPanel* panel = Panel();
    if (!panel || !screens::ReadingCopy(panel, R::kMenuMap) || !Started()) return;
    EnsureStart(panel, flash::Movie::Of(panel));
}

std::string HoldFor(R::ScreenCommand const& item) {
    if (item.call != R::MenuCall::AreaMap && item.call != R::MenuCall::AreaMapView) return {};
    return Panel() && !Started() ? "our area map copy's movie hasn't run its start and loaded its map yet" : std::string();
}

namespace {

char const* RunAnswer(R::ScreenCommand const& item) {
    bool const yes = item.command == msgbox::kA;
    msgbox::Box box;
    if (!g_ourBox.valid || !FindBox(g_ourBox.handler.Get(), &box)) {
        Log("areamap: WARNING the host answered its Return to the Normandy box %s, and ours isn't up (%s)", yes ? "yes" : "no", msgbox::BoxesText().c_str());
        g_ourBox = {};
        return "the host answered its Return to the Normandy box, and ours isn't up";
    }
    UBioSFPanel* map = screens::ReadingCopy(Panel(), R::kMenuMap) ? Panel() : nullptr;
    g_ourBox = {};
    msgbox::Press(box.handler, msgbox::kB);
    if (yes && map) {
        UMassEffectGuiManager* gui = flash::Manager() && flash::Manager()->IsA(UMassEffectGuiManager::StaticClass())
                                         ? static_cast<UMassEffectGuiManager*>(flash::Manager())
                                         : nullptr;
        if (!gui) return "the host's yes to its Return to the Normandy box: our GUI manager isn't there to close our map";
        UMassEffectGuiManager_eventHideBrowserWheel_Parms p{};
        p.oCurrentPanel = map, p.bUnpauseSound = 1;
        CallFunction(gui, L"HideBrowserWheel", &p, true);
    }
    bool const boxGone = !FindBox(box.object, nullptr);
    if (!boxGone || (yes && Panel() == map && map)) {
        Log("areamap: WARNING the host's %s to its Return to the Normandy box did otherwise here: our box %s, our map %s", yes ? "yes" : "no",
            boxGone ? "gone" : "still up", Panel() ? "up" : "gone");
        return "our Return to the Normandy box did otherwise than the host's answer";
    }
    Log("areamap: the host answered its Return to the Normandy box %s: ours too (its B, %s)", yes ? "yes" : "no",
        !map ? "no copy of the map here" : yes ? "then the A body's close of our map: its travel is the host's, replayed" : "our map stays");
    return nullptr;
}

}

char const* RunItem(R::ScreenCommand const& item) {
    if (item.call == R::MenuCall::AreaMapReturn) return RunAnswer(item);
    UBioSFPanel* panel = Panel();
    UBioSFHandler_AreaMap* h = Handler(panel);
    if (!panel || !h || !Started()) return "our area map copy isn't up and started at the host's map call";
    flash::Movie const movie = flash::Movie::Of(panel);
    EnsureStart(panel, movie);
    if (item.call == R::MenuCall::AreaMapView) {
        int ret = 0;
        if (item.arguments.size() < 4 || !ParseInt(item.arguments[0], &ret)) return "the host's area map view has no Return or destination";
        ShowReturn(movie, ret);
        Dest host;
        host.shown = item.arguments[1] == "1";
        if (host.shown) host.x = strtod(item.arguments[2].c_str(), nullptr), host.y = strtod(item.arguments[3].c_str(), nullptr);
        g_followed = host, g_followedKnown = true;
        if (host == g_start.dest) {
            if (g_lines++ < 300)
                Log("areamap: the host's map view: Return to the Normandy %s (the host's answer, ours now), the destination %s: ours the same",
                    ret ? "offered" : "not offered", DestText(host).c_str());
            return nullptr;
        }
        Log("areamap: WARNING the host's map view's destination %s differs from our start's %s", DestText(host).c_str(), DestText(g_start.dest).c_str());
        return "our area map copy's start shows the destination otherwise than the host's";
    }
    if (item.call != R::MenuCall::AreaMap) return "the host's area map call isn't one we follow";
    std::vector<Sent> const expect = {{item.command, item.arguments}};
    char const* how = "the slot";
    char const* differs = nullptr;
    {
        Counting counting;
        readscreen::ToSlot(h, item.command, item.arguments);
        if (!SameSent(expect, &differs)) {
            Log("areamap: WARNING our run of the host's area map command %u (%s) sent our handler %s (%s)", item.command, ArgsText(item.arguments).c_str(),
                SentText(readscreen::SentNow()).c_str(), differs);
            return "our run of the host's area map command reached our handler otherwise than the host's";
        }
    }
    if (item.command == kDestination) {
        Dest d;
        if (DestOf(item.arguments, &d)) {
            g_followed = d, g_followedKnown = true;
            if (!(g_movie == d)) ShowDestination(movie, d), how = "the slot, our marker by our movie's setDestination";
            g_movie = d;
        }
    } else if (item.command == kReturn) {
        screens::ItemKey const k = screens::RunningItem();
        proto::AgreeBox const key{proto::AgreeBoxKind::AreaMapReturn, k.world, k.gap, k.item};
        msgbox::Box box;
        if (!FindBox(h, &box)) {
            Log("areamap: WARNING the host's Return to the Normandy (its item %s) opened no box here (%s)", KeyText(key).c_str(), msgbox::BoxesText().c_str());
            agree::BoxMissing(key, "our run of the host's Return to the Normandy opened no box here");
            return "our run of the host's Return to the Normandy opened no box";
        }
        g_ourBox = {};
        g_ourBox.valid = true, g_ourBox.key = key, g_ourBox.panel = box.panel, g_ourBox.handler = h;
        uilock::MarkShared(box.panel, agree::BoxCatch());
        how = "the slot, our box shared for the ready check";
    }
    if (g_lines++ < 300)
        Log("areamap: the host's area map command %u (%s, %s) run here by %s", item.command, CommandName(item.command), ArgsText(item.arguments).c_str(), how);
    return nullptr;
}

void Restore(char const* why) {
    UBioSFPanel* panel = Panel();
    if (!panel || !Handler(panel) || !Started() || !g_followedKnown || !g_followedPanel.Is(panel)) return;
    flash::Movie const movie = flash::Movie::Of(panel);
    if (g_movie == g_followed) return;
    Dest const was = g_movie;
    ShowDestination(movie, g_followed);
    g_movie = g_followed;
    if (g_lines++ < 300)
        Log("areamap: our marker put back to the host's destination (%s): from %s to %s", why, DestText(was).c_str(), DestText(g_followed).c_str());
}

void CloseBox(char const* why) {
    msgbox::Box box;
    if (!g_ourBox.valid || !FindBox(g_ourBox.handler.Get(), &box)) return void(g_ourBox = {});
    g_ourBox = {};
    uilock::Owned owned("the area map's closer of our Return to the Normandy box");
    msgbox::Press(box.handler, msgbox::kB);
    Log("areamap: our Return to the Normandy box answered No by our closer (%s)", why);
}

void BoxFrameStart() {
    if (!g_ourBox.valid) return;
    if (!lockstep::Driven()) return void(g_ourBox = {});
    if (uilock::IsShared(g_ourBox.panel.Held())) return;
    uilock::End end{};
    if (!uilock::TakeEnd(g_ourBox.panel.Raw(), &end)) {
        Log("areamap: WARNING our Return to the Normandy box's mark ended with no end kept (a read our frame starts missed): our box reset");
    } else if (end == uilock::End::Unowned) {
        Log("areamap: WARNING our Return to the Normandy box went with no decision of the host's (%s): a divergence", msgbox::BoxesText().c_str());
        agree::BoxMissing(g_ourBox.key, "our Return to the Normandy box went with no decision of the host's");
        net::Diverged("player 2's Return to the Normandy box went with no decision of the host's");
    } else {
        Log("areamap: our Return to the Normandy box went: %s", uilock::EndName(end));
    }
    g_ourBox = {};
}

bool HostReturnBox(proto::AgreeBox* key, UBioSFPanel** panel, proto::AgreeBoxRule* rule) {
    if (lockstep::Driven() || !g_hostBox.valid) return false;
    msgbox::Box box;
    if (!FindBox(g_hostBox.handler.Get(), &box)) return false;
    *key = g_hostBox.key, *panel = box.panel, *rule = proto::AgreeBoxRule::ReadyCancel;
    return true;
}

bool ClientReturnBox(proto::AgreeBox* key, UBioSFPanel** panel, proto::AgreeBoxRule* rule) {
    if (!lockstep::Driven() || !g_ourBox.valid) return false;
    UBioSFPanel* box = g_ourBox.panel.Held();
    if (!box || !uilock::IsShared(box)) return false;
    *key = g_ourBox.key, *panel = box, *rule = proto::AgreeBoxRule::ReadyCancel;
    return true;
}

void OnProcessEvent(UObject* self, UFunction* function, void* parms) {
    if (!function || function != g_rtnFunction || !self || !parms) return;
    auto const* p = static_cast<UBioSFHandler_AreaMap_execRTNConfirm_Parms const*>(parms);
    bool const a = p->bAPressed != 0;
    if (!lockstep::Driven()) {
        if (g_hostBox.valid && g_hostBox.handler.Is(self)) agree::OnHostBoxAnswer(g_hostBox.key, a);
        g_answer = {true, self, a, screens::Follows(R::kMenuMap), g_hostBox.valid && g_hostBox.handler.Is(self)};
        return;
    }
    if (screens::Applying()) return;
    Log("areamap: WARNING our own answer %s to our copy of the host's Return to the Normandy box: a divergence", a ? "yes" : "no");
    net::Diverged("player 2's own answer to its copy of the host's Return to the Normandy box");
}

bool OwnReticle(bool* shown, float* x, float* y) {
    UBioSFPanel* panel = SharedMap();
    if (!panel) return false;
    flash::Movie const m = flash::Movie::Of(panel);
    double const w = m.Number("_root.map.ORIG_W", 0), h = m.Number("_root.map.ORIG_H", 0);
    *shown = w > 0 && h > 0 && m.Bool("_root.map.cursorPosition._visible");
    *x = *shown ? static_cast<float>(m.Number("_root.map.cursorPosition._x", 0) / w) : 0;
    *y = *shown ? static_cast<float>(m.Number("_root.map.cursorPosition._y", 0) / h) : 0;
    return true;
}

void ShowPartner(int channel, bool have, bool shown, float x, float y, uint32_t rgb, char const* whose) {
    if (channel < 0 || channel >= kPartnerChannels) return;
    PartnerClip& c = g_partner[channel];
    std::string const clip = kPartnerClips[channel];
    UBioSFPanel* panel = SharedMap();
    flash::Movie const m = panel ? flash::Movie::Of(panel) : flash::Movie();
    if (!m) {
        if (c.shown && c.logged) Log("areamap: %s reticle no longer shows (our map is gone)", whose);
        c = {}, g_partnerMarks[channel].Forget();
        return;
    }
    if (!g_partnerMarks[channel].On(m)) {
        c = {};
        if (!g_partnerMarks[channel].Put(m)) return;
    }
    bool const want = have && shown && !c.failed;
    if (!want) {
        if (c.shown) m.Set((clip + "._visible").c_str(), flash::Value(false)), c.shown = false;
        return;
    }
    if (!c.made) {
        if (!m.Defined(clip.c_str())) {
            flash::Value args[3] = {flash::Value("MapTarget"), flash::Value(kPartnerNames[channel]), flash::Value(9000 + channel)};
            m.Invoke("_root.map.mapLoader.playerPositionContainer.attachMovie", nullptr, args, 3);
        }
        bool const made = m.Defined(clip.c_str()) && m.Set((clip + "._visible").c_str(), flash::Value(false));
        if (!made || !Tint(m, clip.c_str(), rgb)) {
            c.failed = true;
            return Log("areamap: WARNING the partner's reticle couldn't be %s in our map's movie: it doesn't show on this map", made ? "tinted" : "copied");
        }
        c.made = true, c.rgb = rgb;
    }
    double const w = m.Number("_root.map.ORIG_W", 0), h = m.Number("_root.map.ORIG_H", 0);
    double const px = x * w, py = y * h;
    double const sx = m.Number("_root.map.cursorPosition._xscale", 50), sy = m.Number("_root.map.cursorPosition._yscale", 50);
    if (px != c.x) m.Set((clip + "._x").c_str(), flash::Value(px)), c.x = px;
    if (py != c.y) m.Set((clip + "._y").c_str(), flash::Value(py)), c.y = py;
    if (sx != c.sx) m.Set((clip + "._xscale").c_str(), flash::Value(sx)), c.sx = sx;
    if (sy != c.sy) m.Set((clip + "._yscale").c_str(), flash::Value(sy)), c.sy = sy;
    if (rgb != c.rgb && Tint(m, clip.c_str(), rgb)) c.rgb = rgb;
    if (!c.shown) {
        m.Set((clip + "._visible").c_str(), flash::Value(true)), c.shown = true;
        if (!c.logged && g_lines++ < 300)
            Log("areamap: %s reticle shows on our map at %.4f %.4f (our map's %.1f %.1f)", whose, x, y, px, py), c.logged = true;
    }
}

void FillCheck(proto::AreaMapCheck* out) {
    *out = {};
    ABioWorldInfo* w = World();
    if (!w) return;
    out->world = true;
    float const v[3] = {w->m_vDestination.X, w->m_vDestination.Y, w->m_vDestination.Z};
    for (int i = 0; i < 3; ++i) memcpy(&out->destination[i], &v[i], 4);
    FString const& s = w->m_sDestinationAreaMap;
    out->map = s.Length() ? ToUtf8(std::wstring_view(*s, s.Length())) : std::string();
    levels::ForEachActor(w, [&](AActor* a) {
        if (a->bDeleteMe || !a->IsA(g_noteClass) || a->m_eRadarType != kDestinationType) return;
        auto* n = static_cast<ABioMapNote*>(a);
        proto::DestinationNote d;
        d.path = FullName(a);
        float const at[3] = {a->Location.X, a->Location.Y, a->Location.Z};
        for (int k = 0; k < 3; ++k) memcpy(&d.at[k], &at[k], 4);
        d.flags = static_cast<uint8_t>((n->m_bShowOnRadar ? 1 : 0) | (n->m_bShowOnAreamap ? 2 : 0));
        out->notes.push_back(std::move(d));
    });
}

bool CheckDiffers(proto::AreaMapCheck const& host) {
    proto::AreaMapCheck ours;
    FillCheck(&ours);
    if (!ours.world && !host.world) return false;
    std::string differ;
    if (ours.world != host.world) differ = "a world on one game only";
    auto text = [](uint32_t const b[3], std::string const& map) {
        float v[3];
        memcpy(v, b, sizeof v);
        char t[160];
        snprintf(t, sizeof t, "%.3f %.3f %.3f (%08x %08x %08x) on \"%s\"", v[0], v[1], v[2], b[0], b[1], b[2], map.c_str());
        return std::string(t);
    };
    if (ours.world && host.world && (memcmp(ours.destination, host.destination, sizeof ours.destination) || ours.map != host.map))
        differ += (differ.empty() ? "" : ", ") + std::string("the destination ours ") + text(ours.destination, ours.map) + ", the host's " + text(host.destination, host.map);
    for (proto::DestinationNote const& h : host.notes)
        for (proto::DestinationNote const& o : ours.notes) {
            if (o.path != h.path || o == h) continue;
            char t[64];
            snprintf(t, sizeof t, " flags %u, the host's flags %u", o.flags, h.flags);
            differ += (differ.empty() ? "" : ", ") + std::string("the note ") + o.path + " at ours " + text(o.at, "") + ", the host's " + text(h.at, "") + t;
        }
    if (differ.empty()) return false;
    static unsigned lines = 0;
    if (lines++ < 40) Log("net join:   area map: %s", differ.c_str());
    return true;
}

void Command(std::string const& arg) {
    if (!arg.empty() && arg != "status") return Log("usage: areamap [status]");
    UBioSFPanel* panel = Panel();
    flash::Movie const m = panel ? flash::Movie::Of(panel) : flash::Movie();
    bool const started = Started();
    Dest shown;
    if (m && started) {
        int const note = DestinationNote(m);
        char v[96], px[96], py[96];
        snprintf(v, sizeof v, "_root.map.aMapNotesObject.%d._visible", note);
        snprintf(px, sizeof px, "_root.map.aMapNotesObject.%d._x", note);
        snprintf(py, sizeof py, "_root.map.aMapNotesObject.%d._y", note);
        double const w = m.Number("_root.map.ORIG_W", 1), h = m.Number("_root.map.ORIG_H", 1);
        if (note >= 0 && m.Bool(v)) shown = {true, m.Number(px, 0) / w, m.Number(py, 0) / h};
    }
    int button = -1;
    if (m && started) {
        char b[96];
        snprintf(b, sizeof b, "_root.map.buttonManager.aElements.%d.visible", Int(m, "_root.map.BUTTON_RETURN", -1));
        flash::Value value;
        button = m.Get(b, &value) && !value.IsUndefined() ? (value.AsBool() ? 1 : 0) : (m.Bool("_root.PCButtons.returnNormandy._visible") ? 1 : 0);
    }
    proto::AgreeBox key;
    UBioSFPanel* boxPanel = nullptr;
    proto::AgreeBoxRule rule{};
    bool const box = lockstep::Driven() ? ClientReturnBox(&key, &boxPanel, &rule) : HostReturnBox(&key, &boxPanel, &rule);
    Log("areamap: status side=%s up=%d started=%d shared=%d ret=%d button=%d dest=%s followed=%s world=%s box=%s", lockstep::Driven() ? "p2" : "host", panel ? 1 : 0,
        started ? 1 : 0, panel && screens::ReadingCopy(panel, R::kMenuMap) ? 1 : 0, m && started ? Int(m, "_root.map.nReturnToNormandy", 0) : -1, button,
        DestText(shown).c_str(), g_followedKnown ? DestText(g_followed).c_str() : "-", WorldText(World()).c_str(), box ? KeyText(key).c_str() : "-");
    bool ownShown = false;
    float ox = 0, oy = 0;
    bool const own = OwnReticle(&ownShown, &ox, &oy);
    double const w = m ? m.Number("_root.map.ORIG_W", 1) : 1, h = m ? m.Number("_root.map.ORIG_H", 1) : 1;
    PartnerClip const& a = g_partner[0];
    Log("areamap: reticle ours=%s partner=%d/%d/%.4f/%.4f", own ? (std::string(ownShown ? "1/" : "0/") + Num(ox) + "/" + Num(oy)).c_str() : "-", a.made ? 1 : 0,
        a.shown ? 1 : 0, a.made && w > 0 ? a.x / w : 0.0, a.made && h > 0 ? a.y / h : 0.0);
    if (PartnerClip const& b = g_partner[1]; b.made)
        Log("areamap: reticle other=%d/%.4f/%.4f", b.shown ? 1 : 0, w > 0 ? b.x / w : 0.0, h > 0 ? b.y / h : 0.0);
}

void NewSession() {
    g_lines = g_commandLines = 0;
}

}
