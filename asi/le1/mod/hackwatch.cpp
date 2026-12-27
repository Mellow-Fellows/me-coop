// Copyright © 2026 Konstantin Köppe and Dominik König (Mellow Fellows) and contributors (see CONTRIBUTORS)
// SPDX-License-Identifier: LicenseRef-MellowFellows-Noncommercial-1.0
// See LICENSE.md.
#include "hackwatch.hpp"

#include <windows.h>

#include <cmath>
#include <cstring>
#include <optional>
#include <string>
#include <variant>
#include <vector>

#include "LESDK/Headers.hpp"
#include "common/engine.hpp"
#include "core/base/log.hpp"
#include "core/session/names.hpp"
#include "core/base/objref.hpp"
#include "core/base/counters.hpp"
#include "core/ui/biosf.hpp"
#include "hacks.hpp"
#include "net.hpp"
#include "notice.hpp"
#include "core/ui/padicon.hpp"
#include "pointing.hpp"

using namespace mecoop;

namespace hackwatch {

namespace {

constexpr char kGameTag[] = "SkillGame";
constexpr char kViewTag[] = "MECoopHackView";
constexpr char kMovie[] = "GUI_SF_SkillGame.PCMiniGame";
constexpr int kZOrder = 60;
constexpr char kClock[] = "decryptWindow.decryptMC.timerMC.timer.TimeLeft";
constexpr char kDecrypt[] = "decryptWindow.decryptMC";
constexpr char kLit[] = "buttonManager.nElementHighlighted";
constexpr int kButtons = 3;
constexpr int kPlaces = 10;
constexpr int kStaticPlaces[4] = {12, 15, 19, 25};
constexpr double kSpeed = 0.4;
constexpr double kTwoPi = 6.283185307179586;
constexpr double kStateMs = 33;

double NowMs() {
    LARGE_INTEGER f, c;
    QueryPerformanceFrequency(&f), QueryPerformanceCounter(&c);
    return 1000.0 * static_cast<double>(c.QuadPart) / static_cast<double>(f.QuadPart);
}

std::string BlockPath(int ring, int place) {
    return std::string(kDecrypt) + ".Block" + std::to_string(ring) + "-" + std::to_string(place);
}
std::string StaticPath(int ring, int k) {
    return std::string(kDecrypt) + ".StaticBlock" + std::to_string(ring) + "-" + std::to_string(k);
}

double Phase(double angle, int place) {
    double p = std::fmod(angle - place * 36.0, kTwoPi);
    return p < 0 ? p + kTwoPi : p;
}

int FirstPlace(uint16_t places) {
    for (int p = 0; p < kPlaces; ++p)
        if (places & (1u << p)) return p;
    return -1;
}

struct Sender {
    ObjRef<UBioSFPanel> panel;
    UBioSFPanel* raw = nullptr;
    uint32_t id = 0;
    bool opened = false, started = false, ended = false;
    uint16_t places[4] = {};
    double lastStateMs = 0;
    unsigned states = 0;
    bool hovered = false;
    proto::HackHover hover{};
    double hoverMs = 0;
    int pixelX = 0, pixelY = 0;
};
Sender g_send;
uint32_t g_nextId = 0;
unsigned g_sent[6] = {};

uint32_t NextId() {
    if (!g_nextId) g_nextId = (static_cast<uint32_t>(GetTickCount64()) & 0xffffu) << 8;
    return ++g_nextId;
}

proto::HackStart ReadStart(flash::Movie const& movie, UBioSkillGame_Handler const* h) {
    proto::HackStart m;
    m.id = g_send.id;
    m.difficulty = h->m_GameDifficulty;
    for (int r = 0; r < 4; ++r) {
        for (int p = 0; p < kPlaces; ++p)
            if (movie.Number(("aRingSetup." + std::to_string(r) + "." + std::to_string(p)).c_str(), 0) == 1) m.places[r] |= static_cast<uint16_t>(1u << p);
        if (int const first = FirstPlace(m.places[r]); first >= 0 && movie.Number((BlockPath(r, first) + ".nCurrentAngleVelocity").c_str(), 0) < 0)
            m.reverse |= static_cast<uint8_t>(1u << r);
        for (int k = 0; m.statics.size() < proto::kMaxHackStatics; ++k) {
            std::string const angle = StaticPath(r, k) + ".nCurrentAngle";
            if (!movie.Defined(angle.c_str())) break;
            long const place = std::lround(movie.Number(angle.c_str(), 0) / (kTwoPi / kStaticPlaces[r])) % kStaticPlaces[r];
            m.statics.push_back(static_cast<uint8_t>(r << 5 | place));
        }
    }
    return m;
}

proto::HackState ReadState(flash::Movie const& movie) {
    proto::HackState m;
    m.id = g_send.id;
    m.angle = static_cast<float>(movie.Number("nCurrentPlayerAngle", 0));
    m.desired = static_cast<float>(movie.Number("nDesiredDistance", 0));
    m.current = static_cast<float>(movie.Number("nCurrentDistance", 0));
    m.timeLeft = static_cast<float>(movie.Number(kClock, 0));
    for (int r = 0; r < 4; ++r)
        if (int const first = FirstPlace(g_send.places[r]); first >= 0)
            m.phases[r] = static_cast<float>(Phase(movie.Number((BlockPath(r, first) + ".nCurrentAngle").c_str(), 0), first));
    return m;
}

bool SameHover(proto::HackHover const& a, proto::HackHover const& b) {
    return a.highlighted == b.highlighted && a.shown == b.shown && a.stageX == b.stageX && a.stageY == b.stageY && a.pad == b.pad;
}

void SendHover(flash::Movie const& movie, UBioSFPanel* panel, double now) {
    proto::HackHover m;
    m.id = g_send.id;
    double const lit = movie.Number(kLit, -1);
    m.highlighted = lit >= 0 && lit < kButtons ? static_cast<int8_t>(lit) : -1;
    m.pad = padicon::Pad(panel);
    int px = 0, py = 0;
    m.shown = !m.pad && pointing::OwnPointerOver(panel, &m.stageX, &m.stageY, &px, &py);
    if (!m.shown) m.stageX = 0, m.stageY = 0;
    if (g_send.hovered && (SameHover(m, g_send.hover) || now - g_send.hoverMs < kStateMs)) return;
    if (!net::SendHack(m)) return;
    bool const relit = !g_send.hovered || m.highlighted != g_send.hover.highlighted || m.pad != g_send.hover.pad;
    g_send.hovered = true, g_send.hover = m, g_send.hoverMs = now, g_send.pixelX = px, g_send.pixelY = py;
    ++g_sent[5];
    counters::Add("hackwatch: sent", "HackHover");
    if (relit)
        Log("hackwatch: our hack %u's intro: button %d lit, our pointer %s at stage %.1f %.1f (our view's pixel %d %d), the %s layout: HackHover sent",
            m.id, m.highlighted, m.shown ? "shown" : "hidden", m.stageX, m.stageY, px, py, m.pad ? "gamepad" : "mouse");
}

using Event = std::variant<proto::HackOpen, proto::HackStart, proto::HackState, proto::HackEnd, proto::HackClose, proto::HackHover>;
std::vector<Event> g_events;

struct View {
    ObjRef<UBioSFPanel> panel;
    bool open = false;
    uint32_t id = 0, world = 0;
    proto::HackOpen opening;
    bool init = false, texts = false;
    bool startReceived = false, started = false, endReceived = false, won = false, ended = false;
    std::optional<proto::HackStart> start;
    std::optional<proto::HackState> state;
    double startDueMs = 0;
    uint16_t places[4] = {};
    bool shown = false, pauseSeen = false;
    bool closeReceived = false;
    unsigned applied = 0, shows = 0;
    bool hoverTaken = false;
    proto::HackHover hover{};
    int lit = -1;
    int unlit = -2;
    int layout = 0;
    unsigned hovers = 0, lights = 0;
};
View g_view;
unsigned g_dropped = 0, g_droppedLines = 0, g_views = 0;
unsigned g_droppedHovers = 0;
double g_testDelayMs = 0;
enum class TestView { Real, Game, Off } g_testView = TestView::Real;
bool g_swept = false;
uint32_t g_sweptWorld = 0;
ObjRef<UBioSFPanel> g_kept;
unsigned g_panelsMade = 0, g_keptRemovedAtNew = 0, g_keptRemovedOther = 0;

struct RefText {
    uint32_t ref = 0;
    std::string text;
};
std::vector<RefText> g_refTexts;

std::string TextOf(uint32_t ref) {
    for (RefText const& r : g_refTexts)
        if (r.ref == ref) return r.text;
    UClass* game = ABioSPGame::StaticClass();
    if (!ref || !game || !game->ClassDefaultObject) return {};
    ABioSPGame_execGetSimpleString_Parms parms;
    parms.StrRef = static_cast<int>(ref), parms.bParse = 0;
    bool const called = CallFunction(game->ClassDefaultObject, L"GetSimpleString", &parms, true);
    std::string text =
        called && parms.ReturnValue.Length() ? ToUtf8(std::wstring_view(parms.ReturnValue.Chars(), parms.ReturnValue.Length())) : std::string();
    parms.ReturnValue.~FString();
    if (!text.empty()) g_refTexts.push_back({ref, text});
    return text;
}

std::string FormatSalvage(std::string const& text, int32_t salvage) {
    std::string out;
    for (size_t i = 0; i < text.size(); ++i) {
        if (text[i] == '%' && i + 1 < text.size() && (text[i + 1] == 'd' || text[i + 1] == '%')) {
            out += text[i + 1] == 'd' ? std::to_string(salvage) : "%";
            ++i;
        } else {
            out += text[i];
        }
    }
    return out;
}

constexpr char const* kLoopMusic = "SkillGameBackgroundDecoding";

bool LoopPlaying(UBioSFManager* manager) {
    char const* const active = manager ? manager->nmActiveMusic.GetName() : nullptr;
    return active && std::strcmp(active, kLoopMusic) == 0;
}

void StartLoop() {
    UBioSFManager* const manager = flash::Manager();
    if (!manager) return;
    UBioSFManager_execPlayGuiMusic_Parms p{};
    p.nmMusic = SFXName(kLoopMusic, 0);
    CallFunction(manager, L"PlayGuiMusic", &p, true);
    if (LoopPlaying(manager) && manager->oActiveMusic) manager->oActiveMusic->bNonRealtime = 1;
    counters::Add("hackwatch: our view's loop", "started");
    Log("hackwatch: our view of the partner's hack %u: its loop started as the hacker's (%s): the manager's music now %s", g_view.id, kLoopMusic,
        LoopPlaying(manager) ? "the loop" : "something else");
}

void StopLoop(char const* why) {
    UBioSFManager* const manager = flash::Manager();
    if (!LoopPlaying(manager)) return;
    UBioSFManager_execStopGuiMusic_Parms p{};
    CallFunction(manager, L"StopGuiMusic", &p, true);
    counters::Add("hackwatch: our view's loop", "stopped");
    char const* const after = manager->nmActiveMusic.GetName();
    Log("hackwatch: the partner's hack's loop stopped here (%s): the manager's music now %s", why, after && *after ? after : "none");
}

void ForgetView(char const* why) {
    if (g_view.open) {
        counters::Add("hackwatch: our view forgotten at a load");
        Log("hackwatch: our view of the partner's hack %u forgotten: %s (shown %u times, %u states applied)", g_view.id, why, g_view.shows, g_view.applied);
    }
    g_view = {};
}

void RemoveKept(char const* why) {
    UBioSFPanel* const kept = g_kept.Get();
    g_kept = {};
    if (!kept || !flash::IsOpen(kept)) return;
    flash::ClosePanel(kept);
    Log("hackwatch: the last view's kept panel removed: %s", why);
}

void CloseView(char const* why) {
    if (UBioSFPanel* panel = g_view.panel.Get(); panel && flash::IsOpen(panel)) {
        if (g_kept.Get() && g_kept.Raw() != panel) RemoveKept("a second closed view's panel (one kept at most)"), ++g_keptRemovedOther;
        panel->IsVisible = 0;
        if (flash::Movie const movie = flash::Movie::Of(panel)) movie.Set("_root._visible", flash::Value(false));
        g_kept = panel;
    }
    if (g_view.open) {
        counters::Add("hackwatch: our view closed");
        Log("hackwatch: our view of the partner's hack %u closed: %s (shown %u times, %u states applied); its panel kept hidden", g_view.id, why,
            g_view.shows, g_view.applied);
    }
    g_view = {};
}

bool HackerPauseHolds() {
    return net::RemotePausedByPauser() && net::PartnerPausedByPanel(kGameTag);
}

void OpenView(proto::HackOpen const& m) {
    if (g_testView == TestView::Off) return Log("hackwatch: test: no view of the partner's hack %u (test view off)", m.id);
    if (!flash::RegisterGamePanel(kViewTag, kMovie, kZOrder)) {
        Log("hackwatch: WARNING no panel type for our view of the partner's hack %u: not watched", m.id);
        return;
    }
    bool const shown = HackerPauseHolds();
    if (g_kept.Get()) RemoveKept("a new view of the partner's hack replaces it"), ++g_keptRemovedAtNew;
    UBioSFPanel* panel = flash::OpenBarePanel(kViewTag, shown);
    if (!panel) {
        Log("hackwatch: WARNING our view of the partner's hack %u not made: not watched", m.id);
        return;
    }
    ++g_panelsMade;
    bool const real = g_testView == TestView::Real && flash::SetRealTime(panel);
    g_view = {};
    g_view.panel = panel, g_view.open = true, g_view.id = m.id, g_view.world = net::OurWorldNumber(), g_view.opening = m, g_view.shown = shown;
    if (shown) ++g_view.shows;
    ++g_views;
    counters::Add("hackwatch: our view opened");
    Log("hackwatch: our view of the partner's hack %u opened (type %u, salvage %d, bits 0x%x, refs %u %u %u %u %u %u): %s, handler %s, %s, real "
        "time %s",
        m.id, m.type, m.salvage, m.bits, m.refs[0], m.refs[1], m.refs[2], m.refs[3], m.refs[4], m.refs[5], FullName(panel).c_str(),
        panel->m_DefaultHandler ? FullName(panel->m_DefaultHandler).c_str() : "none", shown ? "shown" : "hidden", real ? "on" : "NOT set");
}

void SetTexts(flash::Movie const& movie, proto::HackOpen const& m) {
    using V = flash::Value;
    std::string const success = TextOf(m.refs[0]), failure = TextOf(m.refs[1]), during = TextOf(m.refs[2]), a = TextOf(m.refs[3]),
                      b = TextOf(m.refs[4]);
    std::string const x = (m.bits & proto::kHackNoSalvage) ? TextOf(m.refs[5]) : FormatSalvage(TextOf(m.refs[5]), m.salvage);
    V args[9] = {V(static_cast<double>(m.salvage)), V(a.c_str()), V(b.c_str()), V(x.c_str()), V(during.c_str()), V(success.c_str()),
                 V(failure.c_str()), V((m.bits & proto::kHackNoSalvage) != 0), V((m.bits & proto::kHackFailed) != 0)};
    bool const ok = movie.Invoke("SetStartupText", nullptr, args, 9);
    Log("hackwatch: our view of the partner's hack %u: its intro set (%s): A \"%s\", X \"%s\"", g_view.id, ok ? "SetStartupText" : "SetStartupText FAILED",
        a.c_str(), x.c_str());
}

void ApplyStart(flash::Movie const& movie, proto::HackStart const& m) {
    using V = flash::Value;
    movie.Invoke("PreGameButtonAOnPress", nullptr);
    StartLoop();
    unsigned blocks = 0, statics = 0;
    for (int r = 0; r < 4; ++r) {
        double const velocity = (m.reverse & (1u << r)) ? -kSpeed : kSpeed;
        for (int p = 0; p < kPlaces; ++p) {
            if (!(m.places[r] & (1u << p))) continue;
            V args[5] = {V(static_cast<double>(r)), V(static_cast<double>(m.difficulty)), V(static_cast<double>(p)), V(velocity), V(p * 36.0)};
            movie.Invoke("CreateBlock", nullptr, args, 5);
            ++blocks;
        }
        int k = 0;
        for (uint8_t s : m.statics) {
            if ((s >> 5) != r) continue;
            int const place = s & 31;
            if (place >= kStaticPlaces[r]) {
                Log("hackwatch: our view of the partner's hack %u: a static at place %d of ring %d (of %d): left out", g_view.id, place, r, kStaticPlaces[r]);
                continue;
            }
            V args[4] = {V(static_cast<double>(r)), V(static_cast<double>(m.difficulty)), V(static_cast<double>(k)), V(1.0)};
            movie.Invoke("CreateStaticBlocker", nullptr, args, 4);
            std::string const path = StaticPath(r, k);
            movie.Set((path + ".nCurrentAngle").c_str(), V(place * kTwoPi / kStaticPlaces[r]));
            V place2[2];
            movie.Get(path.c_str(), &place2[0]);
            place2[1] = V(180.0);
            movie.Invoke("UpdateBlockPosAndRot", nullptr, place2, 2);
            ++k, ++statics;
        }
    }
    movie.Set("bUseClock", V(false));
    movie.Set("UpdatePlayerCollision", V());
    for (int r = 0; r < 4; ++r) g_view.places[r] = m.places[r];
    Log("hackwatch: our view of the partner's hack %u: its game set up as the hacker's (difficulty %u, places 0x%03x 0x%03x 0x%03x 0x%03x, "
        "reverse 0x%x: %u blocks, %u statics)",
        g_view.id, m.difficulty, m.places[0], m.places[1], m.places[2], m.places[3], m.reverse, blocks, statics);
}

void ApplyLayout(flash::Movie const& movie, bool pad) {
    flash::Value arg(pad);
    if (!movie.Invoke("RefreshButtonHelp", nullptr, &arg, 1)) {
        Log("hackwatch: WARNING our view of the partner's hack %u: its %s layout not set (the call FAILED)", g_view.id, pad ? "gamepad" : "mouse");
        g_view.layout = -2;
        return;
    }
    g_view.layout = pad ? 1 : 0, g_view.lit = -1;
    Log("hackwatch: our view of the partner's hack %u: the intro in the hacker's %s layout", g_view.id, pad ? "gamepad" : "mouse");
}

void ApplyHover(flash::Movie const& movie, int8_t want) {
    using V = flash::Value;
    V arg(static_cast<double>(want));
    bool const ok = want >= 0 ? movie.Invoke("buttonManager.highlightElement", nullptr, &arg, 1) : movie.Invoke("buttonManager.clearHighlights", nullptr);
    int const now = static_cast<int>(movie.Number(kLit, -2));
    if (!ok || now != want) {
        if (g_view.unlit != want)
            Log("hackwatch: WARNING our view of the partner's hack %u: its button %d not lit as the hacker's (%s; the movie's now %d)", g_view.id, want,
                ok ? "the call ran" : "the call FAILED", now);
        g_view.unlit = want;
        return;
    }
    g_view.lit = want, g_view.unlit = -2, ++g_view.lights;
    counters::Add("hackwatch: our view's intro button lit");
    Log("hackwatch: our view of the partner's hack %u: button %d lit as the hacker's", g_view.id, want);
}

void ApplyState(flash::Movie const& movie, proto::HackState const& m) {
    using V = flash::Value;
    movie.Set("nCurrentPlayerAngle", V(static_cast<double>(m.angle)));
    movie.Set("nDesiredDistance", V(static_cast<double>(m.desired)));
    movie.Set("nCurrentDistance", V(static_cast<double>(m.current)));
    movie.Set(kClock, V(static_cast<double>(m.timeLeft)));
    for (int r = 0; r < 4; ++r)
        for (int p = 0; p < kPlaces; ++p)
            if (g_view.places[r] & (1u << p))
                movie.Set((BlockPath(r, p) + ".nCurrentAngle").c_str(), V(std::fmod(m.phases[r] + p * 36.0, kTwoPi)));
    ++g_view.applied;
}

void Dropped(char const* what, uint32_t id) {
    ++g_dropped;
    counters::Add("hackwatch: a message of the partner's hack dropped", what);
    if (g_droppedLines++ < 20)
        Log("hackwatch: the partner's %s of hack %u dropped (our view: %s %u)", what, id, g_view.open ? "hack" : "none", g_view.id);
}

void Take(Event const& e) {
    if (auto const* m = std::get_if<proto::HackOpen>(&e)) {
        if (g_view.open) CloseView("a new hack of the partner's opened: the stale view replaced");
        return OpenView(*m);
    }
    if (auto const* m = std::get_if<proto::HackStart>(&e)) {
        if (!g_view.open || g_view.id != m->id || g_view.startReceived) return Dropped("HackStart", m->id);
        g_view.startReceived = true, g_view.start = *m, g_view.startDueMs = NowMs() + g_testDelayMs;
        return;
    }
    if (auto const* m = std::get_if<proto::HackState>(&e)) {
        if (!g_view.open || g_view.id != m->id || !g_view.startReceived || g_view.endReceived) return void(++g_dropped);
        g_view.state = *m;
        return;
    }
    if (auto const* m = std::get_if<proto::HackEnd>(&e)) {
        if (!g_view.open || g_view.id != m->id || g_view.endReceived) return Dropped("HackEnd", m->id);
        g_view.endReceived = true, g_view.won = m->won;
        return;
    }
    if (auto const* m = std::get_if<proto::HackClose>(&e)) {
        if (!g_view.open || g_view.id != m->id || g_view.closeReceived) return Dropped("HackClose", m->id);
        g_view.closeReceived = true;
        return;
    }
    if (auto const* m = std::get_if<proto::HackHover>(&e)) {
        if (!g_view.open || g_view.id != m->id || g_view.startReceived) {
            ++g_droppedHovers;
            counters::Add("hackwatch: a hover of the partner's hack dropped");
            return;
        }
        g_view.hoverTaken = true, g_view.hover = *m, ++g_view.hovers;
    }
}

bool ViewUncovered() {
    if (!g_view.open || !g_view.shown) return false;
    UBioSFPanel* loot = flash::FindPanel("Loot");
    return !(loot && loot->IsVisible);
}

}

void SenderTick() {
    bool const link = net::HackLinkUp();
    UBioSFPanel* panel = link && hacks::OwnPausedForm() ? flash::FindPanel(kGameTag) : nullptr;
    if (g_send.raw && (panel != g_send.raw || !g_send.panel.Get())) {
        if (g_send.opened && link && net::SendHack(proto::HackClose{g_send.id})) {
            ++g_sent[4];
            counters::Add("hackwatch: sent", "HackClose");
            int playersOnly = 0, sentPaused = 0;
            net::PauseReportNow(&playersOnly, &sentPaused);
            Log("hackwatch: our hack panel %u gone: HackClose sent (%u states sent); our pause reported now: players-only %d, %s", g_send.id,
                g_send.states, playersOnly, sentPaused ? "paused" : "resumed");
        }
        g_send = {};
    }
    if (!panel) return;
    if (!g_send.raw) g_send.raw = panel, g_send.panel = panel;
    flash::Movie const movie = flash::Movie::Of(panel);
    UBioSFHandler* handler = panel->m_DefaultHandler;
    if (!movie || !handler || !handler->IsA(UBioSkillGame_Handler::StaticClass())) return;
    auto const* h = static_cast<UBioSkillGame_Handler const*>(handler);
    double const now = NowMs();
    if (!g_send.opened) {
        if (!movie.Defined(kClock)) return;
        proto::HackOpen m;
        m.id = NextId();
        m.type = h->m_nSkillGameType;
        int32_t const refs[proto::kHackRefs] = {h->m_GameMessageSuccess, h->m_GameMessageFailure, h->m_GameMessageDuringGame,
                                                h->m_preGameButtonAText, h->m_preGameButtonBText, h->m_preGameButtonXText};
        for (size_t i = 0; i < proto::kHackRefs; ++i) m.refs[i] = static_cast<uint32_t>(refs[i]);
        m.salvage = h->m_nMaxSalvage;
        m.bits = static_cast<uint8_t>((h->m_bDoNotUseSalvage ? proto::kHackNoSalvage : 0) | (h->m_bSkillGameFailed ? proto::kHackFailed : 0));
        if (!net::SendHack(m)) return;
        g_send.id = m.id, g_send.opened = true;
        ++g_sent[0];
        counters::Add("hackwatch: sent", "HackOpen");
        Log("hackwatch: our hack panel %u open (type %u, salvage %d, bits 0x%x): HackOpen sent", m.id, m.type, m.salvage, m.bits);
    }
    double const state = movie.Number("nGameState", -1);
    if (!g_send.started && state == 0) SendHover(movie, panel, now);
    if (!g_send.started && state >= 1) {
        proto::HackStart m = ReadStart(movie, h);
        if (!net::SendHack(m)) return;
        g_send.started = true;
        for (int r = 0; r < 4; ++r) g_send.places[r] = m.places[r];
        ++g_sent[1];
        counters::Add("hackwatch: sent", "HackStart");
        Log("hackwatch: our hack %u started: HackStart sent (difficulty %u, places 0x%03x 0x%03x 0x%03x 0x%03x, reverse 0x%x, %zu statics)", m.id,
            m.difficulty, m.places[0], m.places[1], m.places[2], m.places[3], m.reverse, m.statics.size());
    }
    if (g_send.started && !g_send.ended && state == 1 && now - g_send.lastStateMs >= kStateMs) {
        if (net::SendHack(ReadState(movie))) ++g_send.states, ++g_sent[2], g_send.lastStateMs = now;
    }
    if (g_send.started && !g_send.ended && state >= 2) {
        bool const won = movie.Number("nPlayerWin", 0) != 0;
        if (!net::SendHack(proto::HackEnd{g_send.id, won})) return;
        g_send.ended = true;
        ++g_sent[3];
        counters::Add("hackwatch: sent", "HackEnd");
        Log("hackwatch: our hack %u ended (%s): HackEnd sent", g_send.id, won ? "won" : "lost");
    }
}

void OnMessage(proto::HackOpen const& m) { g_events.emplace_back(m); }
void OnMessage(proto::HackStart const& m) { g_events.emplace_back(m); }
void OnMessage(proto::HackState const& m) { g_events.emplace_back(m); }
void OnMessage(proto::HackEnd const& m) { g_events.emplace_back(m); }
void OnMessage(proto::HackClose const& m) { g_events.emplace_back(m); }
void OnMessage(proto::HackHover const& m) { g_events.emplace_back(m); }

static void StopStrayLoop() {
    if (!net::WorldIsLive() || g_view.open || OwnPanelUp()) return;
    StopLoop("no view of the partner's hack up, no hack of our own");
}

void FrameStart() {
    StopStrayLoop();
    if (net::WorldIsLive() && (!g_swept || g_sweptWorld != net::OurWorldNumber())) {
        g_swept = true, g_sweptWorld = net::OurWorldNumber();
        for (UBioSFPanel* stale : flash::Panels(kViewTag)) {
            if (g_view.open && g_view.panel.Raw() == stale) continue;
            if (g_kept.Raw() == stale) g_kept = {}, ++g_keptRemovedOther;
            flash::ClosePanel(stale);
            Log("hackwatch: a stale view removed at a live world's first frame start (%s)", FullName(stale).c_str());
        }
    }
    if (g_kept.Raw()) {
        if (UBioSFPanel* kept = g_kept.Get(); kept && flash::IsOpen(kept)) kept->IsVisible = 0;
        else g_kept = {};
    }
    std::vector<Event> events;
    events.swap(g_events);
    for (Event const& e : events) Take(e);
    if (!g_view.open) return;
    if (!net::WorldIsLive() || g_view.world != net::OurWorldNumber()) return ForgetView("a load began: its panel left to the load's own clear");
    if (!net::HackLinkUp()) return CloseView("our session or the partner's world went (the partner left or loads)");
    UBioSFPanel* panel = g_view.panel.Get();
    if (!panel || !flash::IsOpen(panel)) {
        Log("hackwatch: our view of the partner's hack %u went with the game's panels", g_view.id);
        g_view = {};
        return;
    }
    if (flash::FindPanel("GameOver")) return CloseView("our game over");
    if (g_view.closeReceived && !net::PartnerPausedByPanel(kGameTag)) return CloseView("the partner's hack panel closed");
    bool const shown = HackerPauseHolds();
    if (shown != g_view.shown) {
        g_view.shown = shown;
        if (shown) ++g_view.shows;
        counters::Add("hackwatch: our view", shown ? "shown" : "hidden");
    }
    panel->IsVisible = shown ? 1 : 0;
    if (net::PartnerPaused()) {
        g_view.pauseSeen = true;
    } else if (g_view.pauseSeen) {
        Log("hackwatch: WARNING the partner's pause lifted with our view of its hack %u up and no HackClose: the view closed", g_view.id);
        return CloseView("the hacker's pause lifted first");
    }
    flash::Movie const movie = flash::Movie::Of(panel);
    if (!movie) return;
    if (!g_view.init) {
        if (!movie.Defined(kClock)) return;
        g_view.init = true;
    }
    if (!g_view.texts) SetTexts(movie, g_view.opening), g_view.texts = true;
    if (g_view.hoverTaken && !g_view.startReceived && g_view.layout != -2 && (g_view.hover.pad ? 1 : 0) != g_view.layout)
        ApplyLayout(movie, g_view.hover.pad);
    if (g_view.hoverTaken && !g_view.startReceived && g_view.hover.highlighted != g_view.lit) ApplyHover(movie, g_view.hover.highlighted);
    if (g_view.start && NowMs() >= g_view.startDueMs) {
        ApplyStart(movie, *g_view.start);
        g_view.start.reset(), g_view.started = true;
    }
    if (g_view.started && !g_view.ended && g_view.state) ApplyState(movie, *g_view.state), g_view.state.reset();
    if (g_view.endReceived && g_view.started && !g_view.ended) {
        movie.Invoke(g_view.won ? "TriggerPlayerWin" : "TriggerPlayerLose", nullptr);
        StopLoop("its end");
        g_view.ended = true;
        counters::Add("hackwatch: our view's end", g_view.won ? "won" : "lost");
        Log("hackwatch: our view of the partner's hack %u: its end played (%s): its movie's state %.0f, win %.0f", g_view.id,
            g_view.won ? "won" : "lost", movie.Number("nGameState", -1), movie.Number("nPlayerWin", -1));
    }
}

void Uninstall() {
    if (g_view.open) {
        if (net::WorldIsLive()) CloseView("our module unloads");
        else ForgetView("our module unloads during a load");
    }
    if (net::WorldIsLive()) RemoveKept("our module unloads");
    g_kept = {};
    g_events.clear();
}

bool ViewUp() {
    return g_view.open;
}

bool ViewShown() {
    return g_view.open && g_view.shown;
}

bool OwnHackWatched() {
    return g_send.opened && g_send.panel.Get() && net::HackLinkUp();
}

bool PartnerPointer(UBioSFPanel** view, proto::PanelPointer* p, int* hacker) {
    if (!ViewUncovered() || !g_view.texts || !g_view.hoverTaken || g_view.startReceived) return false;
    UBioSFPanel* panel = g_view.panel.Get();
    if (!panel) return false;
    *view = panel;
    *hacker = g_view.opening.slot;
    p->panel = kViewTag, p->shown = g_view.hover.shown, p->stageX = g_view.hover.stageX, p->stageY = g_view.hover.stageY;
    return true;
}

bool OwnPanelUp() {
    return hacks::OwnHacking();
}

bool IsView(UBioSFPanel const* panel) {
    return panel && ((g_view.open && panel == g_view.panel.Raw()) || g_kept.Is(panel));
}

bool WatchedPanel(UBioSFPanel const* panel) {
    return panel && g_send.opened && panel == g_send.raw && g_send.panel.Get();
}

void Command(std::string const& arg) {
    unsigned ms = 0;
    if (arg == "test delay off") {
        g_testDelayMs = 0;
        return Log("hackwatch: test delay off");
    }
    if (sscanf(arg.c_str(), "test delay %u", &ms) == 1) {
        g_testDelayMs = ms;
        return Log("hackwatch: test delay %u ms: our view's setup applied that much after its HackStart came", ms);
    }
    if (arg == "test view off" || arg == "test view game" || arg == "test view real") {
        g_testView = arg == "test view off" ? TestView::Off : arg == "test view game" ? TestView::Game : TestView::Real;
        return Log("hackwatch: test view %s: our next view of the partner's hack %s", arg.c_str() + 10,
                   g_testView == TestView::Off ? "not opened" : g_testView == TestView::Game ? "on the game's timing" : "on real time (the build's)");
    }
    if (!arg.empty() && arg != "status") return Log("hackwatch: [status] | test delay <ms>|off | test view off|game|real");
    UBioSFPanel* panel = g_view.panel.Get();
    Log("hackwatch: sender id %u panel %s opened %d started %d ended %d states %u; view id %u open %d init %d texts %d started %d ended %d "
        "shown %d visible %d states %u; views %u, dropped %u, sent %u %u %u %u %u, test delay %.0f",
        g_send.id, g_send.raw ? "up" : "none", g_send.opened, g_send.started, g_send.ended, g_send.states, g_view.id, g_view.open, g_view.init,
        g_view.texts, g_view.started, g_view.ended, g_view.shown, panel ? static_cast<int>(panel->IsVisible) : -1, g_view.applied, g_views,
        g_dropped, g_sent[0], g_sent[1], g_sent[2], g_sent[3], g_sent[4], g_testDelayMs);
    UBioSFPanel* const kept = g_kept.Get();
    Log("hackwatch: panels: kept %s, made %u, kept removed at a new view %u, otherwise %u", !kept || !flash::IsOpen(kept) ? "none" : kept->IsVisible ? "shown" : "hidden",
        g_panelsMade, g_keptRemovedAtNew, g_keptRemovedOther);
    flash::Movie const view = panel ? flash::Movie::Of(panel) : flash::Movie();
    proto::HackHover const& o = g_send.hover;
    proto::HackHover const& h = g_view.hover;
    Log("hackwatch: hover: sent %u, the last lit %d pointer %s at stage %.1f %.1f (our view's pixel %d %d); view taken %u, lit %d (its movie's %d, %u "
        "lights), the hacker's pointer %s at stage %.1f %.1f; dropped %u",
        g_sent[5], o.highlighted, o.shown ? "shown" : "hidden", o.stageX, o.stageY, g_send.pixelX, g_send.pixelY, g_view.hovers, g_view.lit,
        view ? static_cast<int>(view.Number(kLit, -2)) : -2, g_view.lights, h.shown ? "shown" : "hidden", h.stageX, h.stageY, g_droppedHovers);
    Log("hackwatch: layout: sent %s; the hacker's %s, our view's %d", g_send.hovered ? (o.pad ? "gamepad" : "mouse") : "none",
        g_view.hoverTaken ? (h.pad ? "gamepad" : "mouse") : "none", g_view.layout);
    std::wstring heading, words;
    bool away = false;
    net::PartnerPauseNotice(&heading, &words, &away);
    Log("hackwatch: notice %s \"%s\"; the pause's words \"%s\"", notice::ShownKind(), notice::ShownLine().c_str(),
        names::Plain(heading + (words.empty() ? std::wstring() : L" \u00b7 " + words)).c_str());
}

}
