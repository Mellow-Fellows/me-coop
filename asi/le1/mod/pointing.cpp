// Copyright © 2026 Konstantin Köppe and Dominik König (Mellow Fellows) and contributors (see CONTRIBUTORS)
// SPDX-License-Identifier: LicenseRef-MellowFellows-Noncommercial-1.0
// See LICENSE.md.
#include "pointing.hpp"

#include <windows.h>

#include <algorithm>
#include <cmath>
#include <string>
#include <utility>

#include "LESDK/Headers.hpp"
#include "agree.hpp"
#include "areamap.hpp"
#include "common/engine.hpp"
#include "common/log.hpp"
#include "common/objref.hpp"
#include "common/placement.hpp"
#include "common/protocol.hpp"
#include "conversation.hpp"
#include "flash.hpp"
#include "galaxy.hpp"
#include "hackwatch.hpp"
#include "hoverglow.hpp"
#include "kismetbox.hpp"
#include "lockstep.hpp"
#include "minigame.hpp"
#include "mirror.hpp"
#include "net.hpp"
#include "partnerhover.hpp"
#include "partyselect.hpp"
#include "pointerimage.hpp"
#include "screens.hpp"
#include "uilock.hpp"

using namespace mecoop;

namespace pointing {

namespace {

constexpr double kIntervalMs = 33;

double NowMs() {
    LARGE_INTEGER now, frequency;
    QueryPerformanceCounter(&now);
    QueryPerformanceFrequency(&frequency);
    return static_cast<double>(now.QuadPart) * 1000.0 / static_cast<double>(frequency.QuadPart);
}

char const* ScreenName(proto::PointScreen s) {
    return s == proto::PointScreen::Wheel         ? "wheel"
           : s == proto::PointScreen::GalaxyMap   ? "galaxy map"
           : s == proto::PointScreen::PartySelect ? "squad screen"
           : s == proto::PointScreen::Menu        ? "followed menu"
           : s == proto::PointScreen::Box         ? "box"
           : s == proto::PointScreen::Minigame    ? "minigame"
                                                  : "none";
}

struct MoviePlace {
    flash::StageTransform t{};
    flash::MovieViewport v{};
    bool Valid() const { return t.Valid() && v.Valid(); }
    float PixelX(float stage) const { return t.PixelX(stage) + static_cast<float>(v.left); }
    float PixelY(float stage) const { return t.PixelY(stage) + static_cast<float>(v.top); }
};

MoviePlace PlaceOf(UBioSFPanel* panel) {
    flash::Movie const movie = flash::Movie::Of(panel);
    return {movie.Transform(), movie.Viewport()};
}

struct Sent {
    bool have = false;
    proto::Pointing last{};
    ObjRef<UBioSFPanel> panel;
    double nextMs = 0;
    unsigned count = 0;
    unsigned offView = 0;
} g_sent;

struct Drawn {
    bool draw = false;
    float x = 0, y = 0;
    MoviePlace place{};
    std::string panel;
    bool showing = false;
    unsigned frames = 0;
    bool badPlaceLogged = false;
    float clipX = 0, clipY = 0;
};

struct Shown {
    bool have = false;
    proto::Pointing host{};
    unsigned taken = 0;
    Drawn d;
} g_shown;

struct Own {
    bool have = false;
    proto::PanelPointer last{};
    ObjRef<UBioSFPanel> copy;
    double nextMs = 0;
    unsigned count = 0;
    int pixelX = 0, pixelY = 0;
    bool lose = false;
    unsigned lost = 0;
    bool wheel = false;
    wheellook::Arrow arrow;
    bool map = false;
    uint8_t level = 0;
    bool crosshair = false;
    float at[3] = {};
    bool areaMap = false, reticle = false;
    float reticleX = 0, reticleY = 0;
    uint8_t hoverList = proto::kNoHover;
    record::ScreenRow hoverRow;
} g_own;

struct Partner {
    int slot = 0;
    bool have = false;
    proto::PanelPointer latest{};
    unsigned taken = 0, ignored = 0;
    std::string ignoredTag;
    Drawn d;
    bool wheel = false;
    wheellook::Arrow arrow;
    bool map = false;
    uint8_t level = 0;
    bool crosshair = false;
    float at[3] = {};
    bool areaMap = false, reticle = false;
    float reticleX = 0, reticleY = 0;
    uint8_t hoverList = proto::kNoHover;
    record::ScreenRow hoverRow;
};

constexpr int kSlots = net::kPlayerSlots;
static_assert(kChannels == kSlots && hoverglow::kChannels == kChannels && areamap::kPartnerChannels == kChannels && proto::kMaxPlayerPointing == static_cast<size_t>(kSlots),
              "a channel per other player: on the host one per slot, on a player the host and the other player");
Partner g_partners[kSlots];
Partner g_third;

char const* Whose(int slot) {
    return slot == 2 ? "player 3's" : slot == 1 ? "player 2's" : "the other player's";
}

struct HackShown {
    proto::PanelPointer p{};
    uint32_t rgb = 0;
    char const* whose = "the hacker's";
    Drawn d;
} g_hack;

struct CreationShown {
    proto::PanelPointer p{};
    uint32_t rgb = 0;
    char const* whose = "";
    Drawn d;
} g_creation[3];

struct CrosshairShown {
    bool draw = false;
    CrosshairMark mark;
    int level = 0;
    bool showing = false;
    unsigned frames = 0;
    float x = 0, y = 0, clipX = 0, clipY = 0;
    char const* why = "";
    char const* name = "";
} g_cross[kChannels];

float g_viewW = 0, g_viewH = 0;
bool g_canvasNoted = false;
UClass* g_viewportClass = nullptr;
UFunction* g_getViewportSize = nullptr;

void ReadViewSize() {
    UEngine* engine = GEngine ? *GEngine : nullptr;
    UGameViewportClient* client = engine ? engine->GameViewport : nullptr;
    if (!client) return;
    if (client->Class != g_viewportClass) g_viewportClass = client->Class, g_getViewportSize = FindFunction(client, L"GetViewportSize");
    if (!g_getViewportSize) return;
    UGameViewportClient_execGetViewportSize_Parms size{};
    ProcessEventAny(client, g_getViewportSize, &size);
    g_viewW = size.out_ViewportSize.X, g_viewH = size.out_ViewportSize.Y;
}

void DropPartner(char const* why) {
    for (int slot = 1; slot <= kSlots; ++slot) {
        Partner& p = g_partners[slot - 1];
        if (p.have && !p.latest.panel.empty())
            Log("pointing: %s pointer over our %s dropped (%s): its next comes with our next picture", Whose(slot), p.latest.panel.c_str(), why);
        p.have = false;
    }
}

void ResetView(Partner& p) {
    p.have = false, p.wheel = false, p.map = false, p.areaMap = false, p.hoverList = proto::kNoHover;
}

bool SamePoint(float ax, float ay, float bx, float by) {
    return ax == bx && ay == by;
}

bool SameArrow(wheellook::Arrow const& a, wheellook::Arrow const& b) {
    return a.frame == b.frame && a.indicator == b.indicator;
}

bool Same(proto::PanelPointer const& a, proto::PanelPointer const& b) {
    return a.panel == b.panel && a.shown == b.shown && (!a.shown || SamePoint(a.stageX, a.stageY, b.stageX, b.stageY));
}

bool Same(proto::ClientPointer const& a, proto::ClientPointer const& b) {
    std::vector<uint8_t> x, y;
    wire::Failure why;
    return proto::EncodePacket(a, 0, x, why) && proto::EncodePacket(b, 0, y, why) && x == y;
}

bool Same(proto::Pointing const& a, proto::Pointing const& b) {
    if (a.screen != b.screen || !Same(a.pointer, b.pointer)) return false;
    if (a.players.size() != b.players.size()) return false;
    for (size_t i = 0; i < a.players.size(); ++i)
        if (a.players[i].slot != b.players[i].slot || !Same(a.players[i].view, b.players[i].view)) return false;
    if (a.hoverList != b.hoverList || (a.hoverList != proto::kNoHover && !(a.hoverRow == b.hoverRow))) return false;
    if (a.screen == proto::PointScreen::Wheel) return a.run == b.run && a.arrowFrame == b.arrowFrame && a.arrowIndicator == b.arrowIndicator;
    if (a.screen == proto::PointScreen::GalaxyMap)
        return a.level == b.level && a.opening == b.opening && a.crosshair == b.crosshair &&
               (!a.crosshair || (a.crosshairX == b.crosshairX && a.crosshairY == b.crosshairY && a.crosshairZ == b.crosshairZ));
    if (a.screen == proto::PointScreen::PartySelect)
        return a.highlight == b.highlight && a.examine == b.examine && a.companion == b.companion && a.companion2 == b.companion2;
    if (a.screen == proto::PointScreen::Menu)
        return a.areaMap == b.areaMap && a.reticle == b.reticle && (!a.reticle || SamePoint(a.reticleX, a.reticleY, b.reticleX, b.reticleY));
    if (a.screen == proto::PointScreen::Minigame) return a.layout == b.layout && a.labelRef == b.labelRef;
    return true;
}

std::string TagOf(UBioSFPanel* panel) {
    char const* tag = panel ? panel->nmTag.GetName() : nullptr;
    std::string name = tag ? tag : "";
    return name.size() > proto::kMaxMenuPanel ? std::string() : name;
}

bool PointerPlace(UBioSFPanel* panel, float* stageX, float* stageY, int* pixelX, int* pixelY) {
    if (!panel || !panel->IsVisible || !panel->bMouseVisible) return false;
    MoviePlace const m = PlaceOf(panel);
    int mx = 0, my = 0;
    if (!m.Valid() || !flash::ViewMouse(&mx, &my)) return false;
    int const px = mx - m.v.left, py = my - m.v.top;
    if (px < 0 || py < 0 || px >= m.v.width || py >= m.v.height) return false;
    *pixelX = mx, *pixelY = my;
    *stageX = m.t.StageX(static_cast<float>(px)), *stageY = m.t.StageY(static_cast<float>(py));
    return true;
}

void ReadPointer(UBioSFPanel* panel, proto::PanelPointer* m) {
    m->panel = TagOf(panel);
    int px = 0, py = 0;
    if (!m->panel.empty()) m->shown = PointerPlace(panel, &m->stageX, &m->stageY, &px, &py);
}

proto::PanelPointer OwnPointer(UBioSFPanel** copy) {
    proto::PanelPointer p;
    *copy = nullptr;
    if (!g_shown.have || g_shown.host.pointer.panel.empty()) return p;
    UBioSFPanel* panel = uilock::MarkedPanel(g_shown.host.pointer.panel.c_str());
    if (!panel) return p;
    p.panel = g_shown.host.pointer.panel, *copy = panel;
    p.shown = PointerPlace(panel, &p.stageX, &p.stageY, &g_own.pixelX, &g_own.pixelY);
    return p;
}

UBioSFPanel* SharedBox() {
    if (UBioSFPanel* box = agree::HostBoxPanel(); box && flash::IsOpen(box)) return box;
    if (UBioSFPanel* box = kismetbox::HostNotedBox()) return box;
    return screens::HostNotice();
}

proto::Pointing Compose(uint32_t run, UBioSFPanel** read) {
    proto::Pointing m;
    *read = nullptr;
    wheellook::Arrow arrow;
    if (conversation::HostWheel(&arrow)) {
        m.screen = proto::PointScreen::Wheel, m.run = run, m.arrowFrame = arrow.frame, m.arrowIndicator = arrow.indicator;
        return m;
    }
    UBioSFPanel* const box = SharedBox();
    auto pointer = [&](UBioSFPanel* panel) {
        *read = panel;
        ReadPointer(panel, &m.pointer);
    };
    galaxy::CrosshairPlace c;
    if (UBioSFPanel* panel = galaxy::HostMap(&c)) {
        m.screen = proto::PointScreen::GalaxyMap;
        m.level = static_cast<uint8_t>(std::clamp(c.level, 0, 255));
        m.crosshair = c.shown, m.crosshairX = c.x, m.crosshairY = c.y, m.crosshairZ = c.z, m.opening = c.opening;
        pointer(box ? box : panel);
        return m;
    }
    partyselect::Picture p;
    if (UBioSFPanel* panel = partyselect::HostPicture(&p)) {
        m.screen = proto::PointScreen::PartySelect, m.highlight = p.highlight, m.examine = p.examine, m.companion = p.marks[0], m.companion2 = p.marks[1];
        pointer(box ? box : panel);
        return m;
    }
    if (UBioSFPanel* panel = screens::HostPanel()) {
        m.screen = proto::PointScreen::Menu;
        if (panel == areamap::Panel()) {
            m.areaMap = areamap::OwnReticle(&m.reticle, &m.reticleX, &m.reticleY);
            if (box) pointer(box);
            return m;
        }
        pointer(box ? box : panel);
        return m;
    }
    minigame::HostView v;
    if (UBioSFPanel* panel = minigame::HostPanel(&v)) {
        m.screen = proto::PointScreen::Minigame, m.layout = v.layout, m.labelRef = v.labelRef;
        pointer(box ? box : panel);
        return m;
    }
    if (box) {
        m.screen = proto::PointScreen::Box;
        pointer(box);
    }
    return m;
}

void EndDrawn(Drawn* d, char const* whose, char const* why) {
    if (d->showing) Log("pointing: %s pointer no longer shows over our %s (%s; drawn in %u frames)", whose, d->panel.c_str(), why, d->frames);
    d->showing = false, d->frames = 0;
}

bool DrawOver(Drawn* d, char const* whose, UBioSFPanel* panel, proto::PanelPointer const& p, bool mark, char const* hides) {
    if (!panel || !flash::IsOpen(panel)) return EndDrawn(d, whose, mark ? "its panel's mark ended" : "our panel is gone"), false;
    if (!p.shown) return EndDrawn(d, whose, hides), false;
    if (!panel->IsVisible) return EndDrawn(d, whose, "its panel is hidden here"), false;
    MoviePlace const m = PlaceOf(panel);
    if (!m.Valid()) {
        if (!d->badPlaceLogged)
            d->badPlaceLogged = true,
            Log("pointing: WARNING our %s's movie has no stage transform or viewport (scale %.5f %.5f, viewport %d x %d): %s pointer isn't drawn",
                p.panel.c_str(), m.t.sx, m.t.sy, m.v.width, m.v.height, whose);
        return EndDrawn(d, whose, "no stage transform or viewport"), false;
    }
    if (d->showing && d->panel != p.panel) EndDrawn(d, whose, "another panel");
    d->draw = true, d->x = m.PixelX(p.stageX), d->y = m.PixelY(p.stageY), d->place = m, d->panel = p.panel;
    return true;
}

void PointerFrame() {
    proto::Pointing const& h = g_shown.host;
    if (!g_shown.have || h.pointer.panel.empty()) return EndDrawn(&g_shown.d, "the host's", "no pointer of the host's");
    UBioSFPanel* designer = h.screen == proto::PointScreen::Minigame ? minigame::OurPanel() : nullptr;
    bool const ours = designer && TagOf(designer) == h.pointer.panel;
    DrawOver(&g_shown.d, "the host's", ours ? designer : uilock::MarkedPanel(h.pointer.panel.c_str()), h.pointer, !ours, "the host's game hides it there");
}

void PartnerFrame(int slot) {
    Partner& g = g_partners[slot - 1];
    char const* const whose = Whose(slot);
    proto::PanelPointer const& p = g.latest;
    if (!g.have || p.panel.empty())
        return EndDrawn(&g.d, whose, slot == 2 ? "no pointer of player 3's over a copy" : "no pointer of player 2's over a copy");
    if (!g_sent.have || g_sent.last.pointer.panel != p.panel) return EndDrawn(&g.d, whose, "our picture no longer names its panel");
    DrawOver(&g.d, whose, g_sent.panel.Held(), p, false,
             slot == 2 ? "player 3's game hides it there, or it is off its copy" : "player 2's game hides it there, or it is off its copy");
}

bool Place(Drawn* d, char const* whose, proto::PanelPointer const& p, float clipX, float clipY, float* x, float* y) {
    if (!d->draw) return false;
    d->clipX = clipX, d->clipY = clipY;
    if (!d->showing) {
        MoviePlace const& m = d->place;
        Log("pointing: %s pointer shows over our %s at stage %.1f %.1f: our pixel %.1f %.1f (canvas %.0f x %.0f, the movie's transform %.5f %.5f "
            "%.2f %.2f, its viewport %d %d %d x %d)",
            whose, d->panel.c_str(), p.stageX, p.stageY, d->x, d->y, clipX, clipY, m.t.sx, m.t.sy, m.t.ox, m.t.oy, m.v.left, m.v.top, m.v.width,
            m.v.height);
        d->showing = true, d->frames = 0;
    }
    ++d->frames;
    *x = d->x, *y = d->y;
    return true;
}

void RelayParts(proto::Pointing* m) {
    m->players.clear();
    int in = 0;
    for (int slot = 1; slot <= kSlots; ++slot) in += net::PlayerInOurWorld(slot);
    if (in < 2) return;
    for (int slot = 1; slot <= kSlots; ++slot) {
        Partner const& p = g_partners[slot - 1];
        if (!net::PlayerInOurWorld(slot)) continue;
        bool const pointer = p.have && !p.latest.panel.empty();
        if (!pointer && !(p.wheel && !agree::PlayerOutOfStep(static_cast<uint8_t>(slot))) && !p.map && !p.areaMap && p.hoverList == proto::kNoHover) continue;
        proto::PlayerPointing part;
        part.slot = static_cast<uint8_t>(slot);
        proto::ClientPointer& v = part.view;
        if (pointer) v.pointer = p.latest;
        bool const wheel = p.wheel && !agree::PlayerOutOfStep(static_cast<uint8_t>(slot));
        v.wheel = wheel, v.arrowFrame = p.arrow.frame, v.arrowIndicator = p.arrow.indicator;
        v.map = p.map, v.level = p.level, v.crosshair = p.crosshair, v.crosshairX = p.at[0], v.crosshairY = p.at[1], v.crosshairZ = p.at[2];
        v.areaMap = p.areaMap, v.reticle = p.reticle, v.reticleX = p.reticleX, v.reticleY = p.reticleY;
        v.hoverList = p.hoverList, v.hoverRow = p.hoverRow;
        m->players.push_back(std::move(part));
    }
}

}

bool HostDue(uint32_t conversationRun, bool partner, proto::Pointing* out) {
    if (!partner) {
        for (Partner& p : g_partners) ResetView(p);
        return g_sent.have = false, false;
    }
    UBioSFPanel* read = nullptr;
    proto::Pointing now = Compose(conversationRun, &read);
    if (read && now.screen != proto::PointScreen::Wheel) partnerhover::Own(read, &now.hoverList, &now.hoverRow);
    if (now.screen != proto::PointScreen::None) RelayParts(&now);
    if (now.screen == proto::PointScreen::None) {
        if (!g_sent.have) return false;
        DropPartner("our screen ended");
        g_sent.have = false, g_sent.panel = nullptr, ++g_sent.count;
        Log("pointing: our %s's picture ended: its end goes to player 2", ScreenName(g_sent.last.screen));
        *out = now;
        return true;
    }
    if (g_sent.have && now.pointer.panel == g_sent.last.pointer.panel) g_sent.panel = read;
    if (g_sent.have && Same(now, g_sent.last)) return false;
    double const t = NowMs();
    if (t < g_sent.nextMs) return false;
    if (g_sent.have && now.pointer.panel != g_sent.last.pointer.panel) {
        DropPartner("our picture names another panel");
        RelayParts(&now);
    }
    bool const newScreen = !g_sent.count || g_sent.last.screen != now.screen;
    if (newScreen) Log("pointing: our %s's picture goes to player 2 (when it changes, at most every %.0f ms)", ScreenName(now.screen), kIntervalMs);
    g_sent.have = true, g_sent.last = now, g_sent.panel = read, g_sent.nextMs = t + kIntervalMs, ++g_sent.count;
    if (now.pointer.shown && read) {
        MoviePlace const m = PlaceOf(read);
        float const px = m.Valid() ? m.PixelX(now.pointer.stageX) - static_cast<float>(m.v.left) : -1, py = m.Valid() ? m.PixelY(now.pointer.stageY) - static_cast<float>(m.v.top) : -1;
        if (px < 0 || py < 0 || px >= static_cast<float>(m.v.width) || py >= static_cast<float>(m.v.height)) ++g_sent.offView;
    }
    *out = now;
    return true;
}

static void TakeParts(proto::Pointing const& m);

void OnHost(proto::Pointing const& m) {
    TakeParts(m);
    if (m.screen == proto::PointScreen::None) {
        if (g_shown.have) Log("pointing: the host's %s picture ended (its end came)", ScreenName(g_shown.host.screen));
        g_shown.have = false, ++g_shown.taken;
        return;
    }
    if (!g_shown.have || g_shown.host.screen != m.screen) Log("pointing: the host's %s picture follows here", ScreenName(m.screen));
    if (g_shown.have && m.pointer.panel != g_shown.host.pointer.panel) g_own.have = false;
    g_shown.have = true, g_shown.host = m, ++g_shown.taken;
}

unsigned PicturesTaken() {
    return g_shown.taken;
}

bool OwnMap(uint8_t* level, bool* crosshair, float at[3]) {
    galaxy::CrosshairPlace c;
    UBioSFPanel* panel = galaxy::HostMap(&c);
    if (!panel || !uilock::IsShared(panel)) return false;
    *level = static_cast<uint8_t>(std::clamp(c.level, 0, 255)), *crosshair = c.shown;
    at[0] = c.shown ? c.x : 0, at[1] = c.shown ? c.y : 0, at[2] = c.shown ? c.z : 0;
    return true;
}

bool ClientDue(bool partner, proto::ClientPointer* out) {
    if (!partner || !lockstep::Driven())
        return g_own.have = false, g_own.wheel = false, g_own.map = false, g_own.areaMap = false, g_own.hoverList = proto::kNoHover, false;
    UBioSFPanel* copy = nullptr;
    proto::PanelPointer const now = OwnPointer(&copy);
    wheellook::Arrow arrow;
    bool const wheel = conversation::OwnWheel(&arrow);
    bool const wheelSame = wheel == g_own.wheel && (!wheel || SameArrow(arrow, g_own.arrow));
    uint8_t level = 0;
    bool crosshair = false;
    float at[3] = {};
    bool const map = OwnMap(&level, &crosshair, at);
    bool const mapSame = map == g_own.map && (!map || (level == g_own.level && crosshair == g_own.crosshair &&
                                                       (!crosshair || (at[0] == g_own.at[0] && at[1] == g_own.at[1] && at[2] == g_own.at[2]))));
    bool reticle = false;
    float rx = 0, ry = 0;
    bool const areaMap = areamap::OwnReticle(&reticle, &rx, &ry);
    bool const areaMapSame = areaMap == g_own.areaMap && (!areaMap || (reticle == g_own.reticle && (!reticle || SamePoint(rx, ry, g_own.reticleX, g_own.reticleY))));
    uint8_t hoverList = proto::kNoHover;
    record::ScreenRow hoverRow;
    partnerhover::Own(copy, &hoverList, &hoverRow);
    bool const hoverSame = hoverList == g_own.hoverList && (hoverList == proto::kNoHover || hoverRow == g_own.hoverRow);
    if (!g_own.have && now.panel.empty() && wheelSame && mapSame && areaMapSame && hoverSame) return false;
    if (g_own.have && Same(now, g_own.last) && (!copy || g_own.copy.Is(copy)) && wheelSame && mapSame && areaMapSame && hoverSame) return false;
    double const t = NowMs();
    if (t < g_own.nextMs) return false;
    if (wheel != g_own.wheel) Log("pointing: our wheel's arrow %s", wheel ? "goes to the host (when it changes, at most every 33 ms)" : "ends (our wheel is gone)");
    if (map != g_own.map) Log("pointing: our map's crosshair %s", map ? "goes to the host (when it changes, at most every 33 ms)" : "ends (our map is gone)");
    g_own.wheel = wheel, g_own.arrow = arrow;
    out->wheel = wheel, out->arrowFrame = arrow.frame, out->arrowIndicator = arrow.indicator;
    g_own.map = map, g_own.level = level, g_own.crosshair = crosshair, g_own.at[0] = at[0], g_own.at[1] = at[1], g_own.at[2] = at[2];
    out->map = map, out->level = level, out->crosshair = crosshair, out->crosshairX = at[0], out->crosshairY = at[1], out->crosshairZ = at[2];
    if (areaMap != g_own.areaMap) Log("pointing: our area map's reticle %s", areaMap ? "goes to the host (when it changes, at most every 33 ms)" : "ends (our map is gone)");
    g_own.areaMap = areaMap, g_own.reticle = reticle, g_own.reticleX = rx, g_own.reticleY = ry;
    out->areaMap = areaMap, out->reticle = reticle, out->reticleX = rx, out->reticleY = ry;
    if ((hoverList != proto::kNoHover) != (g_own.hoverList != proto::kNoHover))
        Log("pointing: our hovered element on our copy %s", hoverList != proto::kNoHover ? "goes to the host (when it changes, at most every 33 ms)" : "ends");
    g_own.hoverList = hoverList, g_own.hoverRow = hoverRow;
    out->hoverList = hoverList, out->hoverRow = hoverRow;
    if (now.panel != g_own.last.panel || (!g_own.have && !now.panel.empty())) {
        if (now.panel.empty()) Log("pointing: our pointer is over no copy of the host's screen now: its end goes to the host");
        else Log("pointing: our pointer over our copy of the host's %s goes to the host (when it changes, at most every %.0f ms)", now.panel.c_str(), kIntervalMs);
    }
    g_own.have = !now.panel.empty(), g_own.last = now, g_own.copy = copy, g_own.nextMs = t + kIntervalMs, ++g_own.count;
    if (g_own.lose) return ++g_own.lost, false;
    out->pointer = now;
    return true;
}

namespace {

void Take(Partner& p, proto::ClientPointer const& m, char const* whose, std::string const* named) {
    if (m.wheel != p.wheel) Log("pointing: %s wheel arrow %s", whose, m.wheel ? "follows here (its copy on our wheel)" : "ended");
    p.wheel = m.wheel, p.arrow = {m.arrowFrame, m.arrowIndicator};
    if (m.map != p.map) Log("pointing: %s map crosshair %s", whose, m.map ? "follows here (its marker on our map)" : "ended");
    p.map = m.map, p.level = m.level, p.crosshair = m.crosshair;
    p.at[0] = m.crosshairX, p.at[1] = m.crosshairY, p.at[2] = m.crosshairZ;
    if (m.areaMap != p.areaMap) Log("pointing: %s area map reticle %s", whose, m.areaMap ? "follows here (its copy on our map)" : "ended");
    p.areaMap = m.areaMap, p.reticle = m.reticle, p.reticleX = m.reticleX, p.reticleY = m.reticleY;
    if ((m.hoverList != proto::kNoHover) != (p.hoverList != proto::kNoHover))
        Log("pointing: %s hovered element %s", whose, m.hoverList != proto::kNoHover ? "follows here (its glow on our panel)" : "ended");
    p.hoverList = m.hoverList, p.hoverRow = m.hoverRow;
    if (!m.pointer.panel.empty() && (!named || *named != m.pointer.panel)) {
        if (p.ignoredTag != m.pointer.panel)
            Log("pointing: %s pointer over its copy of our %s ignored: our picture doesn't name that panel (%s)", whose, m.pointer.panel.c_str(),
                named ? named->c_str() : "no picture");
        p.ignoredTag = m.pointer.panel, ++p.ignored;
        return;
    }
    p.ignoredTag.clear();
    if (m.pointer.panel != p.latest.panel || !p.have) {
        if (m.pointer.panel.empty()) Log("pointing: %s pointer left its copies of our screen", whose);
        else Log("pointing: %s pointer over its copy of our %s follows here", whose, m.pointer.panel.c_str());
    }
    p.have = true, p.latest = m.pointer, ++p.taken;
}

}

void OnPartner(int slot, proto::ClientPointer const& m) {
    if (slot < 1 || slot > kSlots) return Log("pointing: WARNING a pointer from slot %d ignored: no player's slot", slot);
    Take(g_partners[slot - 1], m, Whose(slot), g_sent.have ? &g_sent.last.pointer.panel : nullptr);
}

void PlayerGone(int slot) {
    if (slot >= 1 && slot <= kSlots) ResetView(g_partners[slot - 1]);
}

static void TakeParts(proto::Pointing const& m) {
    int const own = net::OwnSlot();
    proto::PlayerPointing const* part = nullptr;
    for (proto::PlayerPointing const& q : m.players)
        if (q.slot >= 1 && q.slot <= kSlots && q.slot != own) {
            part = &q;
            break;
        }
    if (!part) {
        if (g_third.slot) Log("pointing: %s pointing on the host's screen ended (no part of it in the host's picture)", Whose(g_third.slot));
        ResetView(g_third), g_third.slot = 0;
        return;
    }
    if (g_third.slot != part->slot) {
        ResetView(g_third), g_third.slot = part->slot;
        Log("pointing: %s pointing on the host's screen follows here (its part of the host's picture)", Whose(part->slot));
    }
    bool const named = m.screen != proto::PointScreen::None;
    Take(g_third, part->view, Whose(part->slot), named ? &m.pointer.panel : nullptr);
}

static void Frame();

void CrosshairFrame(CrosshairShown& c, bool partnerMap, int partnerLevel, bool partnerShown, float const at[3], uint32_t rgb, char const* whose,
                    char const* name) {
    c.name = name;
    auto end = [&](char const* why) {
        if (c.showing) Log("pointing: %s crosshair no longer shows on our map (%s; drawn in %u frames)", whose, why, c.frames);
        c.draw = false, c.showing = false, c.frames = 0, c.why = why;
    };
    if (!partnerMap) return end("no map crosshair of the partner's");
    galaxy::CrosshairPlace ours;
    UBioSFPanel* panel = galaxy::HostMap(&ours);
    if (!panel || !panel->IsVisible) return end("our map isn't up or shown");
    if (lockstep::Driven() && !uilock::IsMarked(panel)) return end("our map isn't marked as the host's");
    if (!partnerShown || partnerLevel != ours.level || ours.level < 1 || ours.level > 3) return end("the partner has no crosshair at our level");
    if (ours.zooming) return end("our map is zooming");
    if (flash::FindPanel("MessageBox")) return end("a box is up over our map");
    APlayerController* pc = LocalPlayerController();
    ACamera* camera = pc ? pc->PlayerCamera : nullptr;
    if (!camera) return end("no camera");
    FTPOV const& pov = camera->CameraCache.POV;
    placement::Axes const view = placement::AxesOf(pov.Rotation.Pitch, pov.Rotation.Yaw, pov.Rotation.Roll);
    float const d[3] = {at[0] - pov.Location.X, at[1] - pov.Location.Y, at[2] - pov.Location.Z};
    float const ahead = d[0] * view.x[0] + d[1] * view.x[1] + d[2] * view.x[2];
    if (ahead <= 0) return end("behind our camera");
    CrosshairMark& m = c.mark;
    m.at[0] = at[0], m.at[1] = at[1], m.at[2] = at[2], m.rgb = rgb;
    placement::Axes const arms = ours.shown ? placement::AxesOf(ours.pitch, ours.yaw, ours.roll) : placement::AxesOf(0, 0, 0);
    for (int i = 0; i < 3; ++i) m.armX[i] = arms.x[i], m.armY[i] = arms.y[i];
    m.scale = std::sqrt(d[0] * d[0] + d[1] * d[1] + d[2] * d[2]) / 50;
    if (!c.showing || c.level != ours.level) c.frames = 0;
    c.draw = true, c.level = ours.level;
}

bool g_sharedUp = false;
std::vector<UBioSFPanel const*> g_hostShared;

void HackFrame() {
    UBioSFPanel* view = nullptr;
    proto::PanelPointer p;
    int hacker = 0;
    if (!hackwatch::PartnerPointer(&view, &p, &hacker)) return EndDrawn(&g_hack.d, g_hack.whose, "no intro of another player's hack shown here");
    g_hack.whose = hacker ? Whose(hacker) : "the host's", g_hack.rgb = hacker ? wheellook::PlayerRgb(hacker) : wheellook::kShepardRgb, g_hack.p = p;
    DrawOver(&g_hack.d, g_hack.whose, view, p, false, "the hacker's game shows none there");
}

bool CreationMirrored() {
    return mirror::Leading() || (mirror::Following() && !mirror::GaveUp());
}

void CreationFrame() {
    struct Hover {
        UBioSFPanel* panel = nullptr;
        float x = 0, y = 0;
        uint32_t rgb = 0;
    } hovers[hoverglow::kChannels];
    bool const leading = mirror::Leading();
    for (unsigned i = 0; i < std::size(g_creation); ++i) {
        CreationShown& c = g_creation[i];
        mirror::CreationPointer m;
        if (!mirror::Pointer(i, &m)) {
            EndDrawn(&c.d, c.whose, "no pointer of theirs in the new career's menus");
            continue;
        }
        c.whose = m.whose, c.rgb = m.rgb;
        c.p.panel = m.panel, c.p.shown = true, c.p.stageX = m.stageX, c.p.stageY = m.stageY;
        UBioSFPanel* const panel = flash::FindPanel(m.panel.c_str());
        DrawOver(&c.d, c.whose, panel, c.p, false, "");
        unsigned const channel = leading ? i - 1 : i == 0 ? 0 : 1;
        if (channel < std::size(hovers) && panel && flash::IsOpen(panel)) hovers[channel] = {panel, m.stageX, m.stageY, m.rgb};
    }
    if (!CreationMirrored()) return;
    for (int channel = 0; channel < hoverglow::kChannels; ++channel)
        partnerhover::Creation(channel, hovers[channel].panel, hovers[channel].x, hovers[channel].y, hovers[channel].rgb);
}

void FrameStart() {
    g_shown.d.draw = false, g_third.d.draw = false, g_hack.d.draw = false;
    for (Partner& p : g_partners) p.d.draw = false;
    for (CrosshairShown& c : g_cross) c.draw = false;
    for (CreationShown& c : g_creation) c.d.draw = false;
    ReadViewSize();
    bool const up = lockstep::Driven() ? uilock::AnySharedMark()
                                       : g_sent.have && (g_sent.last.screen == proto::PointScreen::Menu || g_sent.last.screen == proto::PointScreen::PartySelect ||
                                                         g_sent.last.screen == proto::PointScreen::GalaxyMap || g_sent.last.screen == proto::PointScreen::Box);
    if (up != std::exchange(g_sharedUp, up)) Log("pointing: %s: our status box %s", up ? "a shared screen is up" : "no shared screen up", up ? "hidden" : "shown");
    g_hostShared.clear();
    if (up && !lockstep::Driven()) {
        screens::HostSharedPanels(&g_hostShared);
        if (UBioSFPanel* read = g_sent.panel.Held()) g_hostShared.push_back(read);
    }
    Frame();
    HackFrame();
    CreationFrame();
    bool drawn = g_shown.d.draw || g_third.d.draw || g_hack.d.draw;
    for (Partner const& p : g_partners) drawn = drawn || p.d.draw;
    for (CreationShown const& c : g_creation) drawn = drawn || c.d.draw;
    if (drawn) pointerimage::FrameStart();
}

static void ThirdFrame() {
    Partner& t = g_third;
    char const* const whose = Whose(t.slot);
    uint32_t const rgb = wheellook::PlayerRgb(t.slot);
    proto::Pointing const& h = g_shown.host;
    bool const map = g_shown.have && h.screen == proto::PointScreen::GalaxyMap && t.slot && t.map;
    CrosshairFrame(g_cross[1], map, t.level, t.crosshair, t.at, rgb, whose, whose);
    bool const area = g_shown.have && h.screen == proto::PointScreen::Menu && h.areaMap && t.slot && t.areaMap;
    areamap::ShowPartner(1, area, t.reticle, t.reticleX, t.reticleY, rgb, whose);
    UBioSFPanel* const copy = g_shown.have && !h.pointer.panel.empty() ? uilock::MarkedPanel(h.pointer.panel.c_str()) : nullptr;
    partnerhover::Partner(1, copy && flash::IsOpen(copy) ? copy : nullptr, t.slot ? t.hoverList : proto::kNoHover, t.hoverRow, rgb);
    if (!t.slot || !t.have || t.latest.panel.empty()) return EndDrawn(&t.d, whose, "no pointer of the other player's over a copy");
    if (!g_shown.have || h.pointer.panel != t.latest.panel) return EndDrawn(&t.d, whose, "the host's picture no longer names its panel");
    DrawOver(&t.d, whose, copy, t.latest, true, "its game hides it there, or it is off its copy");
}

static void Frame() {
    if (!lockstep::Driven()) {
        if (g_shown.have || g_shown.d.showing) {
            EndDrawn(&g_shown.d, "the host's", "our world isn't the host's");
            g_shown = {};
        }
        if (g_third.slot || g_third.d.showing) {
            EndDrawn(&g_third.d, Whose(g_third.slot), "our world isn't the host's");
            g_third = {};
        }
        bool const ours = g_sent.have && g_sent.last.screen == proto::PointScreen::Menu && g_sent.last.areaMap;
        UBioSFPanel* const read = g_sent.have ? g_sent.panel.Held() : nullptr;
        for (int slot = 1; slot <= kSlots; ++slot) {
            Partner const& p = g_partners[slot - 1];
            uint32_t const rgb = wheellook::PlayerRgb(slot);
            CrosshairFrame(g_cross[slot - 1], p.map, p.level, p.crosshair, p.at, rgb, Whose(slot), Whose(slot));
            areamap::ShowPartner(slot - 1, ours && p.areaMap, p.reticle, p.reticleX, p.reticleY, rgb, Whose(slot));
            if (!CreationMirrored()) partnerhover::Partner(slot - 1, read && flash::IsOpen(read) ? read : nullptr, p.hoverList, p.hoverRow, rgb);
            PartnerFrame(slot);
        }
        return;
    }
    for (int slot = 1; slot <= kSlots; ++slot)
        if (Partner& p = g_partners[slot - 1]; p.have || p.d.showing) EndDrawn(&p.d, Whose(slot), "our world runs the host's passes"), p = {};
    {
        bool const map = g_shown.have && g_shown.host.screen == proto::PointScreen::GalaxyMap;
        proto::Pointing const& h = g_shown.host;
        float const at[3] = {h.crosshairX, h.crosshairY, h.crosshairZ};
        CrosshairFrame(g_cross[0], map, h.level, h.crosshair, at, wheellook::kShepardRgb, "the host's", "host's");
    }
    if (g_shown.have && g_shown.host.screen == proto::PointScreen::PartySelect) {
        proto::Pointing const& h = g_shown.host;
        partyselect::FollowPicture({h.highlight, h.examine, {h.companion, h.companion2}}, g_shown.taken);
    }
    {
        proto::Pointing const& h = g_shown.host;
        UBioSFPanel* const copy = g_shown.have && !h.pointer.panel.empty() ? uilock::MarkedPanel(h.pointer.panel.c_str()) : nullptr;
        partnerhover::Partner(0, copy && flash::IsOpen(copy) ? copy : nullptr, g_shown.have ? h.hoverList : proto::kNoHover, h.hoverRow, wheellook::kShepardRgb);
    }
    if (g_shown.have && g_shown.host.screen == proto::PointScreen::Minigame) minigame::FollowLabel(g_shown.host.layout, g_shown.host.labelRef);
    {
        proto::Pointing const& h = g_shown.host;
        bool const map = g_shown.have && h.screen == proto::PointScreen::Menu && h.areaMap;
        areamap::ShowPartner(0, map, h.reticle, h.reticleX, h.reticleY, wheellook::kShepardRgb, "the host's");
    }
    PointerFrame();
    ThirdFrame();
}

bool SharedScreenUp() {
    return g_sharedUp;
}

bool SharedPanel(UBioSFPanel const* panel) {
    if (!panel || !g_sharedUp) return false;
    if (lockstep::Driven()) return uilock::IsShared(panel);
    return std::find(g_hostShared.begin(), g_hostShared.end(), panel) != g_hostShared.end();
}

uint32_t HostMapOpening() {
    return g_shown.have && g_shown.host.screen == proto::PointScreen::GalaxyMap ? g_shown.host.opening : 0;
}

bool PartnerCrosshair(int channel, CrosshairMark* out) {
    if (channel < 0 || channel >= kChannels || !g_cross[channel].draw) return false;
    *out = g_cross[channel].mark;
    return true;
}

void NoteCrosshairDrawn(int channel, float x, float y, float clipX, float clipY) {
    if (channel < 0 || channel >= kChannels) return;
    CrosshairShown& c = g_cross[channel];
    c.x = x, c.y = y, c.clipX = clipX, c.clipY = clipY;
    if (!c.showing)
        Log("pointing: the %s crosshair shows on our map at level %d: its place %.1f %.1f %.1f, our pixel %.1f %.1f (canvas %.0f x %.0f)", c.name, c.level,
            c.mark.at[0], c.mark.at[1], c.mark.at[2], x, y, clipX, clipY);
    c.showing = true, ++c.frames;
}

bool PartnerWheel(int slot, wheellook::Arrow* arrow) {
    if (slot < 1 || slot > kSlots || !g_partners[slot - 1].wheel) return false;
    *arrow = g_partners[slot - 1].arrow;
    return true;
}

bool OtherPlayerWheel(wheellook::Arrow* arrow, uint32_t* rgb) {
    if (!lockstep::Driven() || !g_third.slot || !g_third.wheel) return false;
    *arrow = g_third.arrow, *rgb = wheellook::PlayerRgb(g_third.slot);
    return true;
}

void CanvasOrigin(float clipX, float clipY, float* x, float* y) {
    *x = g_viewW > clipX ? (g_viewW - clipX) / 2 : 0, *y = g_viewH > clipY ? (g_viewH - clipY) / 2 : 0;
    if ((*x || *y) && !g_canvasNoted)
        g_canvasNoted = true, Log("pointing: our canvas %.0f x %.0f is the view's centre (%.0f x %.0f): our draws placed in the view's pixels go %.0f, %.0f less", clipX, clipY,
                                  g_viewW, g_viewH, *x, *y);
}

bool DrawPlace(int channel, float clipX, float clipY, float* x, float* y, uint32_t* rgb) {
    if (channel < 0 || channel >= kChannels) return false;
    if (channel == 0 && g_shown.d.draw) return *rgb = wheellook::kShepardRgb, Place(&g_shown.d, "the host's", g_shown.host.pointer, clipX, clipY, x, y);
    if (channel == 1 && g_third.d.draw)
        return *rgb = wheellook::PlayerRgb(g_third.slot), Place(&g_third.d, Whose(g_third.slot), g_third.latest, clipX, clipY, x, y);
    Partner& p = g_partners[channel];
    return *rgb = wheellook::PlayerRgb(channel + 1), Place(&p.d, Whose(channel + 1), p.latest, clipX, clipY, x, y);
}

bool OwnPointerOver(UBioSFPanel* panel, float* stageX, float* stageY, int* pixelX, int* pixelY) {
    return PointerPlace(panel, stageX, stageY, pixelX, pixelY);
}

bool CreationDrawPlace(unsigned i, float clipX, float clipY, float* x, float* y, uint32_t* rgb) {
    if (i >= std::size(g_creation) || !Place(&g_creation[i].d, g_creation[i].whose, g_creation[i].p, clipX, clipY, x, y)) return false;
    *rgb = g_creation[i].rgb;
    return true;
}

bool HackDrawPlace(float clipX, float clipY, float* x, float* y, uint32_t* rgb) {
    if (!Place(&g_hack.d, g_hack.whose, g_hack.p, clipX, clipY, x, y)) return false;
    *rgb = g_hack.rgb;
    return true;
}

void Command(std::string const& arg) {
    if (arg == "test lose on" || arg == "test lose off") {
        g_own.lose = arg == "test lose on";
        if (g_own.lose) g_own.lost = 0;
        return Log("pointing: test: our pointers to the host %s (%u lost so far)", g_own.lose ? "are lost on their way from now" : "go again", g_own.lost);
    }
    if (!arg.empty() && arg != "status") return Log("usage: pointing [status] | pointing test lose on|off");
    proto::Pointing const& s = g_sent.last;
    Log("pointing: sent %u, the last: screen %s, level %u, crosshair %s at %.1f %.1f %.1f, pointer over \"%s\" %s at stage %.1f %.1f; shown off its "
        "movie's view %u",
        g_sent.count, ScreenName(g_sent.have ? s.screen : proto::PointScreen::None), s.level, s.crosshair ? "shown" : "none", s.crosshairX, s.crosshairY,
        s.crosshairZ, s.pointer.panel.c_str(), s.pointer.shown ? "shown" : "hidden", s.pointer.stageX, s.pointer.stageY, g_sent.offView);
    proto::Pointing const& h = g_shown.host;
    Drawn const& d = g_shown.d;
    Log("pointing: taken %u, the latest: screen %s, level %u, crosshair %s at %.1f %.1f %.1f, pointer over \"%s\" %s at stage %.1f %.1f; drawn %s at "
        "pixel %.1f %.1f (canvas %.0f x %.0f, %u frames this show)",
        g_shown.taken, ScreenName(g_shown.have ? h.screen : proto::PointScreen::None), h.level, h.crosshair ? "shown" : "none", h.crosshairX,
        h.crosshairY, h.crosshairZ, h.pointer.panel.c_str(), h.pointer.shown ? "shown" : "hidden", h.pointer.stageX, h.pointer.stageY,
        d.draw && d.showing ? "yes" : "no", d.x, d.y, d.clipX, d.clipY, d.frames);
    proto::PanelPointer const& o = g_own.last;
    Log("pointing: our pointer to the host: sent %u, the last over \"%s\" %s at stage %.1f %.1f (our view's pixel %d %d)", g_own.count, o.panel.c_str(),
        o.shown ? "shown" : "hidden", o.stageX, o.stageY, g_own.pixelX, g_own.pixelY);
    for (int i = 0; i <= kSlots; ++i) {
        Partner const& g = i < kSlots ? g_partners[i] : g_third;
        if (i && !g.taken && !g.ignored) continue;
        char const* const whose = i < kSlots ? Whose(i + 1) : Whose(g_third.slot);
        proto::PanelPointer const& p = g.latest;
        Drawn const& e = g.d;
        Log("pointing: %s pointer: taken %u, the latest over \"%s\" %s at stage %.1f %.1f; drawn %s at pixel %.1f %.1f (canvas %.0f x %.0f, %u "
            "frames this show)",
            whose, g.taken, p.panel.c_str(), p.shown ? "shown" : "hidden", p.stageX, p.stageY, e.draw && e.showing ? "yes" : "no", e.x, e.y, e.clipX,
            e.clipY, e.frames);
        if (g.ignored) Log("pointing: %s pointers ignored: %u (over a panel our picture didn't name)", whose, g.ignored);
    }
    for (int c = 0; c < kChannels; ++c) {
        CrosshairShown const& x = g_cross[c];
        if (c && !x.draw && !x.showing && !x.frames) continue;
        Log("pointing: the partner's crosshair: drawn %s at pixel %.1f %.1f (canvas %.0f x %.0f, level %d, %u frames this show), its place %.1f %.1f %.1f%s%s",
            x.draw && x.showing ? "yes" : "no", x.x, x.y, x.clipX, x.clipY, x.level, x.frames, x.mark.at[0], x.mark.at[1], x.mark.at[2],
            x.draw ? "" : "; not drawn: ", x.draw ? "" : x.why);
    }
    Log("pointing: the area map's reticles: ours %s %s at %.4f %.4f; the partner's %s %s at %.4f %.4f", lockstep::Driven() ? (g_own.areaMap ? "sent" : "none") : (g_sent.last.areaMap ? "sent" : "none"),
        (lockstep::Driven() ? g_own.reticle : g_sent.last.reticle) ? "shown" : "hidden", lockstep::Driven() ? g_own.reticleX : g_sent.last.reticleX,
        lockstep::Driven() ? g_own.reticleY : g_sent.last.reticleY, lockstep::Driven() ? (g_shown.host.areaMap ? "taken" : "none") : (g_partners[0].areaMap ? "taken" : "none"),
        (lockstep::Driven() ? g_shown.host.reticle : g_partners[0].reticle) ? "shown" : "hidden", lockstep::Driven() ? g_shown.host.reticleX : g_partners[0].reticleX,
        lockstep::Driven() ? g_shown.host.reticleY : g_partners[0].reticleY);
    bool const mgHave = lockstep::Driven() ? g_shown.have : g_sent.have;
    proto::Pointing const& mg = lockstep::Driven() ? g_shown.host : g_sent.last;
    if (mgHave && mg.screen == proto::PointScreen::Minigame) Log("pointing: the minigame's part: layout %u, the cure's label's string ref %u", mg.layout, mg.labelRef);
    Drawn const& k = g_hack.d;
    Log("pointing: the hacker's pointer over our %s: %s %s at stage %.1f %.1f; drawn %s at pixel %.1f %.1f (canvas %.0f x %.0f, %u frames this show), "
        "colour 0x%06x",
        g_hack.p.panel.empty() ? "hack view" : g_hack.p.panel.c_str(), g_hack.whose, g_hack.p.shown ? "shown" : "hidden", g_hack.p.stageX,
        g_hack.p.stageY, k.draw && k.showing ? "yes" : "no", k.x, k.y, k.clipX, k.clipY, k.frames, g_hack.rgb);
    Log("pointing: %s; the view %.0f x %.0f", pointerimage::Status().c_str(), g_viewW, g_viewH);
}

}
