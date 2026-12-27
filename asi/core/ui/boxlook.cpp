// Copyright © 2026 Konstantin Köppe and Dominik König (Mellow Fellows) and contributors (see CONTRIBUTORS)
// SPDX-License-Identifier: LicenseRef-MellowFellows-Noncommercial-1.0
// See LICENSE.md.
#include "core/ui/boxlook.hpp"

#include <cstdio>
#include <string>
#include <vector>

#include "LESDK/Headers.hpp"
#include "core/base/log.hpp"
#include "core/base/objref.hpp"
#include "core/session/agree_box.hpp"
#include "core/session/names.hpp"
#include "core/ui/biosf.hpp"
#include "core/ui/moviedraw.hpp"
#include "core/ui/text.hpp"
#include "core/ui/wheellook.hpp"
#include "game/palette.hpp"

using namespace mecoop;

namespace boxlook {

namespace {

game::Skin const* g_skin = nullptr;

constexpr int kLineDepth = 1000;
constexpr double kLineHeight = 2.0, kLineGap = 1.0;

constexpr char kButtons[2] = {'A', 'B'};
constexpr uint8_t kMarks[2] = {agree::kBoxA, agree::kBoxB};
constexpr int kWho = 3;
constexpr char kWhoLetter[kWho] = {'s', 'p', 'q'};
constexpr uint32_t kRgb[kWho] = {wheellook::kShepardRgb, wheellook::PlayerRgb(1), wheellook::PlayerRgb(2)};

constexpr char kTabName[] = "mecoopReadyTab";
std::string TabIn(std::string const& parent) { return parent + "." + kTabName; }
std::string Tab() { return TabIn(g_skin->tab); }
std::string TabMark() { return g_skin->lines + ".mecoopTabPlaced"; }
constexpr int kTabDepth = 1000;
constexpr double kTabPad = 18, kTabSquare = 16, kTabGap = 9, kTabFont = 15, kTabSepHeight = 20;
constexpr uint32_t kTabFill = ui::kPalette.tabFill, kTabEdge = ui::kPalette.tabEdge, kTabReadyText = ui::kPalette.tabReadyText,
                   kTabWaitText = ui::kPalette.tabWaitText, kTabTick = ui::kPalette.tabTick;
constexpr double kTabFillAlpha = 94, kTabSepAlpha = 45;
struct Line {
    bool made = false;
    bool failed = false;
    double x = -1e9, y = -1e9, w = -1e9, h = -1e9;
};

struct State {
    ObjRef<UBioSFPanel> panel;
    void* movie = nullptr;
    Line lines[2][kWho];
    unsigned made = 0;
    unsigned again = 0;
    unsigned logged = 0;
    std::string tabKey;
    size_t tabSlots = 0;
    double tabW = 0;
    bool tabFailed = false;
    unsigned tabMade = 0, tabAgain = 0, tabPlaced = 0;
} g;

std::string Name(int button, int who) {
    char b[32];
    snprintf(b, sizeof b, "mecoopBoxLine%c%c", kButtons[button], kWhoLetter[who]);
    return b;
}

std::string PathOf(std::string const& name) {
    return g_skin->lines + "." + name;
}

bool Tint(flash::Movie const& m, std::string const& path, uint32_t rgb) {
    std::string const color = path + "Color";
    flash::Value target, object;
    if (!m.Get(path.c_str(), &target) || target.IsUndefined()) return false;
    m.CreateObject(&object, "Color", &target, 1);
    if (object.IsUndefined() || !m.Set(color.c_str(), object)) return false;
    flash::Value arg(static_cast<double>(rgb));
    return m.Invoke((color + ".setRGB").c_str(), nullptr, &arg, 1);
}

void RemoveClip(flash::Movie const& m, std::string const& name) {
    std::string const path = PathOf(name);
    if (m.Defined(path.c_str())) m.Invoke((path + ".removeMovieClip").c_str(), nullptr);
    if (m.Defined((path + "Color").c_str())) m.Set((path + "Color").c_str(), flash::Value());
}

bool RemoveTab(flash::Movie const& m) { return boxlook::RemoveTab(m, g_skin->tab); }

unsigned RemoveAll(flash::Movie const& m) {
    unsigned removed = 0;
    if (!m) return 0;
    game::Skin const* const now = g_skin;
    for (game::Skin const& skin : game::Skins()) {
        g_skin = &skin;
        removed += RemoveTab(m) ? 1 : 0;
        for (int button = 0; button < 2; ++button)
            for (int who = 0; who < kWho; ++who) {
                std::string const name = Name(button, who);
                if (m.Defined(PathOf(name).c_str())) ++removed;
                RemoveClip(m, name);
            }
    }
    g_skin = now;
    return removed;
}

bool LabelSpan(flash::Movie const& m, int button, double* left, double* right, double* bottom, char const** layout) {
    game::Label label;
    *layout = nullptr;
    if (!game::LabelOf(m, *g_skin, button, &label)) return false;
    *layout = label.layout;
    std::vector<std::string> at = {g_skin->lines};
    for (std::string const& part : label.path) at.push_back(at.back() + "." + part);
    auto num = [&](std::string const& clip, char const* member, double fallback) { return m.Number((clip + member).c_str(), fallback); };
    std::string const& field = at.back();
    double const tsx = num(field, "._xscale", 100) / 100, tsy = num(field, "._yscale", 100) / 100;
    double const fieldW = num(field, "._width", 0), textW = num(field, ".textWidth", 0), textH = num(field, ".textHeight", 0);
    if (fieldW <= 0 || textW <= 0 || textH <= 0) return false;
    double l = num(field, "._x", 0) + (label.centred ? fieldW / 2 - textW * tsx / 2 : 0);
    double r = l + textW * tsx;
    double b = num(field, "._y", 0) + textH * tsy;
    for (size_t i = at.size() - 2; i > 0; --i) {
        double const x = num(at[i], "._x", 0), y = num(at[i], "._y", 0), sx = num(at[i], "._xscale", 100) / 100, sy = num(at[i], "._yscale", 100) / 100;
        l = x + sx * l, r = x + sx * r, b = y + sy * b;
    }
    *left = l, *right = r, *bottom = b;
    return true;
}

bool Make(flash::Movie const& m, int button, int who) {
    std::string const name = Name(button, who), path = PathOf(name);
    Line& l = g.lines[button][who];
    bool const again = l.made;
    l = {};
    if (!m.Defined(path.c_str())) {
        flash::Value args[2] = {flash::Value(name.c_str()), flash::Value(kLineDepth + kWho * button + who)};
        m.Invoke((g_skin->lines + ".createEmptyMovieClip").c_str(), nullptr, args, 2);
        m.Set((path + "._visible").c_str(), flash::Value(false));
        flash::Value fill[2] = {flash::Value(static_cast<double>(0xFFFFFF)), flash::Value(100)};
        m.Invoke((path + ".beginFill").c_str(), nullptr, fill, 2);
        static double const kCorners[5][2] = {{0, 0}, {100, 0}, {100, 10}, {0, 10}, {0, 0}};
        for (int i = 0; i < 5; ++i) {
            flash::Value xy[2] = {flash::Value(kCorners[i][0]), flash::Value(kCorners[i][1])};
            m.Invoke((path + (i ? ".lineTo" : ".moveTo")).c_str(), nullptr, xy, 2);
        }
        m.Invoke((path + ".endFill").c_str(), nullptr);
    }
    bool const made = m.Defined(path.c_str()) && m.Set((path + "._visible").c_str(), flash::Value(false));
    if (made && Tint(m, path, kRgb[who])) {
        l.made = true, ++g.made;
        if (again) ++g.again;
        if (g.logged++ < 20)
            Log("boxlook: %s's mark under the box's %c %s (%s at depth %d)", who == 2 ? "player 3" : who ? "player 2" : "Shepard's player", kButtons[button],
                again ? "made again: its clip was gone (the box's redraw replaced its Internal)" : "made", path.c_str(), kLineDepth + kWho * button + who);
        return true;
    }
    RemoveClip(m, name);
    l.failed = true;
    if (g.logged++ < 20) Log("boxlook: WARNING the line %s couldn't be %s in our box's movie: removed, not tried again on this box", name.c_str(), made ? "tinted" : "made");
    return false;
}

std::string TabKey(Look const& look) {
    std::string key;
    for (Look::TabSlot const& t : look.slots) key += std::string(TabText(t.state)) + "|" + ToUtf8(t.name) + "|" + std::to_string(t.slot) + "|";
    return key;
}

std::string FontHtml(std::string const& face, uint32_t rgb) {
    char b[48];
    snprintf(b, sizeof b, "' size='%.0f' color='#%06X'>", kTabFont, rgb);
    return "<font face='" + face + b;
}

}

bool RemoveTab(flash::Movie const& m, std::string const& parent) {
    std::string const tab = TabIn(parent);
    if (!m || !m.Defined(tab.c_str())) return false;
    m.Invoke((tab + ".removeMovieClip").c_str(), nullptr);
    return true;
}
std::string TabPath(std::string const& parent) { return TabIn(parent); }

double MakeTab(flash::Movie const& m, std::string const& parent, std::string const& face, std::vector<Look::TabSlot> const& slots) {
    RemoveTab(m, parent);
    flash::Value args[2] = {flash::Value(kTabName), flash::Value(kTabDepth)};
    m.Invoke((parent + ".createEmptyMovieClip").c_str(), nullptr, args, 2);
    std::string const tab = TabIn(parent);
    if (!m.Defined(tab.c_str())) return 0;
    m.Set((tab + "._visible").c_str(), flash::Value(false));
    double x = 0;
    for (size_t slot = 0; slot < slots.size(); ++slot) {
        int const who = static_cast<int>(slot);
        TabState const state = slots[slot].state;
        uint32_t const rgb = kRgb[slots[slot].slot <= 2 ? slots[slot].slot : 0];
        if (who) {
            char sepName[8];
            snprintf(sepName, sizeof sepName, "sep%d", who);
            std::string const sep = tab + "." + sepName;
            flash::Value a[2] = {flash::Value(sepName), flash::Value(who)};
            m.Invoke((tab + ".createEmptyMovieClip").c_str(), nullptr, a, 2);
            moviedraw::Line(m, sep, x, (kTabHeight - kTabSepHeight) / 2, x, (kTabHeight + kTabSepHeight) / 2, 1, kTabEdge, kTabSepAlpha);
        }
        x += kTabPad;
        char q[8], n[8], t[8];
        snprintf(q, sizeof q, "q%d", who), snprintf(n, sizeof n, "n%d", who), snprintf(t, sizeof t, "t%d", who);
        std::string const square = tab + "." + q;
        flash::Value a[2] = {flash::Value(q), flash::Value(10 + 10 * who)};
        m.Invoke((tab + ".createEmptyMovieClip").c_str(), nullptr, a, 2);
        double const sy = (kTabHeight - kTabSquare) / 2;
        if (state == TabState::Ready) {
            moviedraw::Rect(m, square, x + 1, sy + 1, kTabSquare - 2, kTabSquare - 2, 0, 0, 0, rgb, 100);
            moviedraw::Line(m, square, x + 4, sy + 8.5, x + 7, sy + 11.5, 2, kTabTick, 100);
            flash::Value to[2] = {flash::Value(x + 12.5), flash::Value(sy + 5)};
            m.Invoke((square + ".lineTo").c_str(), nullptr, to, 2);
        } else {
            moviedraw::Rect(m, square, x + 1.5, sy + 1.5, kTabSquare - 3, kTabSquare - 3, 1.5, rgb, 100, 0, 0);
        }
        x += kTabSquare + kTabGap;
        double nw = 0, nh = 0, tw = 0, th = 0;
        std::wstring const name = names::Strip(slots[slot].name);
        moviedraw::TextIn(m, tab, n, 11 + 10 * who, FontHtml(face, rgb) + moviedraw::Html(name) + "</font>", &nw, &nh);
        m.Set((tab + "." + n + "._x").c_str(), flash::Value(x - 2)), m.Set((tab + "." + n + "._y").c_str(), flash::Value((kTabHeight - nh) / 2 - 2));
        x += nw + kTabGap;
        moviedraw::TextIn(m, tab, t, 12 + 10 * who, FontHtml(face, state == TabState::Ready ? kTabReadyText : kTabWaitText) + moviedraw::Html(ShownTabText(state)) + "</font>", &tw, &th);
        m.Set((tab + "." + t + "._x").c_str(), flash::Value(x - 2)), m.Set((tab + "." + t + "._y").c_str(), flash::Value((kTabHeight - th) / 2 - 2));
        x += tw + kTabPad;
        if (nw <= 0 || tw <= 0) {
            RemoveTab(m, parent);
            return 0;
        }
    }
    moviedraw::Rect(m, tab, 0, 0, x, kTabHeight, 0, 0, 0, kTabFill, kTabFillAlpha);
    flash::Value style[3] = {flash::Value(1.0), flash::Value(static_cast<double>(kTabEdge)), flash::Value(100.0)};
    m.Invoke((tab + ".lineStyle").c_str(), nullptr, style, 3);
    double const edge[4][2] = {{0, 0}, {0, kTabHeight}, {x, kTabHeight}, {x, 0}};
    for (int i = 0; i < 4; ++i) {
        flash::Value xy[2] = {flash::Value(edge[i][0]), flash::Value(edge[i][1])};
        m.Invoke((tab + (i ? ".lineTo" : ".moveTo")).c_str(), nullptr, xy, 2);
    }
    moviedraw::NoHit(m, tab);
    return x;
}

namespace {

void ApplyTab(flash::Movie const& m, Look const& look) {
    if (!look.tab) {
        if (RemoveTab(m) && g.logged++ < 20) Log("boxlook: the ready tab removed (no ready check of the box to show)");
        g.tabKey.clear();
        return;
    }
    if (g.tabFailed) return;
    std::string const key = TabKey(look);
    bool const there = m.Defined(Tab().c_str());
    bool placeIt = false;
    if (!there || key != g.tabKey) {
        bool const again = !there && !g.tabKey.empty();
        g.tabW = MakeTab(m, g_skin->tab, game::Font(m, *g_skin), look.slots);
        if (g.tabW <= 0) {
            g.tabFailed = true, g.tabKey.clear();
            if (g.logged++ < 20) Log("boxlook: WARNING the ready tab couldn't be made in our box's movie: not tried again on this box");
            return;
        }
        ++g.tabMade;
        if (again) ++g.tabAgain;
        if (g.logged++ < 40)
            Log("boxlook: the ready tab %s: %s", again ? "made again: its clip was gone" : g.tabKey.empty() ? "made" : "rebuilt", TabWords(look, ", ").c_str());
        g.tabKey = key, g.tabSlots = look.slots.size(), placeIt = true;
    }
    if (!placeIt && m.Defined(TabMark().c_str())) return;
    game::Plate plate;
    if (!game::PlateOf(m, *g_skin, &plate)) {
        if (m.Defined(g_skin->lines.c_str())) m.Set(TabMark().c_str(), flash::Value(true));
        m.Set((Tab() + "._visible").c_str(), flash::Value(false));
        if (g.logged++ < 20) Log("boxlook: WARNING the box's fill couldn't be read for the ready tab's place: not placed on this Internal");
        return;
    }
    double const xMin = plate.left, xMax = plate.right, yMax = plate.bottom;
    std::string const tab = Tab();
    m.Set((tab + "._x").c_str(), flash::Value((xMin + xMax) / 2 - g.tabW / 2));
    m.Set((tab + "._y").c_str(), flash::Value(yMax));
    m.Set((tab + "._visible").c_str(), flash::Value(true));
    m.Set(TabMark().c_str(), flash::Value(true));
    if (g.tabPlaced++ < 10 && g.logged++ < 40)
        Log("boxlook: the ready tab placed under the box at %.1f %.1f, %.1f wide (the box's plate %.1f..%.1f, its frame's bottom %.1f)", (xMin + xMax) / 2 - g.tabW / 2,
            yMax, g.tabW, xMin, xMax, yMax);
}

std::string Hex(double rgb) {
    if (!(rgb >= 0 && rgb <= 0xFFFFFF)) return "-";
    char b[16];
    snprintf(b, sizeof b, "%06x", static_cast<unsigned>(rgb));
    return b;
}

}

std::string TabWords(Look const& look, char const* separator) {
    std::string s;
    for (size_t i = 0; i < look.slots.size(); ++i)
        s += (i ? separator : "") + names::Plain(look.slots[i].name) + " " + TabText(look.slots[i].state);
    return s;
}

std::wstring ShownTabText(TabState state) {
    switch (state) {
        case TabState::Ready: return text::W(text::Id::TabReady);
        case TabState::CatchingUp: return text::W(text::Id::TabCatchingUp);
        case TabState::OutOfSync: return text::W(text::Id::TabOutOfSync);
        case TabState::NotYet: break;
    }
    return text::W(text::Id::TabNotYet);
}

char const* TabText(TabState state) {
    switch (state) {
        case TabState::Ready: return "Ready";
        case TabState::CatchingUp: return "Catching up";
        case TabState::OutOfSync: return "Out of sync";
        case TabState::NotYet: break;
    }
    return "Not yet";
}

void Apply(Look const& look) {
    if (UBioSFPanel* was = g.panel.Held(); was && was != look.panel) {
        unsigned const removed = RemoveAll(flash::Movie::Of(was));
        if (removed && g.logged++ < 20) Log("boxlook: our %u clips (lines, the tab) removed from the box we drew on (its check ended, or another box's now)", removed);
    }
    if (g.panel.Raw() && g.panel.Raw() != look.panel) g = {};
    if (!look.panel) return;
    flash::Movie const m = flash::Movie::Of(look.panel);
    if (!g.panel.Is(look.panel) || m.Raw() != g.movie) g = {}, g.panel = look.panel, g.movie = m.Raw();
    if (!m) return;
    g_skin = &game::SkinOf(m);
    ApplyTab(m, look);
    for (int button = 0; button < 2; ++button) {
        bool const marked[kWho] = {look.shepard == kMarks[button], look.players[0] == kMarks[button], look.players[1] == kMarks[button]};
        double left = 0, right = 0, bottom = 0;
        char const* layout = nullptr;
        bool const span = (marked[0] || marked[1] || marked[2]) && LabelSpan(m, button, &left, &right, &bottom, &layout);
        int slot = 0;
        for (int who = 0; who < kWho; ++who) {
            std::string const name = Name(button, who), path = PathOf(name);
            Line& l = g.lines[button][who];
            bool const there = m.Defined(path.c_str());
            if (!marked[who] || !span || l.failed) {
                if (there) RemoveClip(m, name);
                if (!l.failed) l = {};
                continue;
            }
            if (!there || !l.made) {
                if (!Make(m, button, who)) continue;
            }
            double const x = left, y = bottom + kLineGap + slot * (kLineHeight + kLineGap), w = right - left, h = kLineHeight;
            if (x != l.x) m.Set((path + "._x").c_str(), flash::Value(x)), l.x = x;
            if (y != l.y) m.Set((path + "._y").c_str(), flash::Value(y)), l.y = y;
            if (w != l.w) m.Set((path + "._width").c_str(), flash::Value(w)), l.w = w;
            if (h != l.h) {
                m.Set((path + "._height").c_str(), flash::Value(h)), l.h = h;
                m.Set((path + "._visible").c_str(), flash::Value(true));
            }
            ++slot;
        }
    }
}

unsigned ClipsIn(flash::Movie const& m) {
    unsigned clips = 0;
    game::Skin const* const now = g_skin;
    for (game::Skin const& skin : game::Skins()) {
        g_skin = &skin;
        clips += m && m.Defined(Tab().c_str()) ? 1 : 0;
        for (int button = 0; button < 2 && m; ++button)
            for (int who = 0; who < kWho; ++who) clips += m.Defined(PathOf(Name(button, who)).c_str()) ? 1 : 0;
    }
    g_skin = now;
    return clips;
}

std::string Status() {
    std::vector<UBioSFPanel*> const boxes = flash::Panels("MessageBox");
    UBioSFPanel* panel = g.panel.Held();
    bool const drawing = panel != nullptr;
    if (!panel && !boxes.empty()) panel = boxes.back();
    unsigned elsewhere = 0;
    for (UBioSFPanel* b : boxes)
        if (b != panel) elsewhere += ClipsIn(flash::Movie::Of(b));
    flash::Movie const m = panel ? flash::Movie::Of(panel) : flash::Movie();
    char p[200];
    if (!m) {
        snprintf(p, sizeof p, "boxlook: status panel=- clips=0 elsewhere=%u", elsewhere);
        return p;
    }
    auto num = [&](std::string const& path) { return m.Number(path.c_str(), -1); };
    std::string s = drawing ? "boxlook: status panel=ours" : "boxlook: status panel=top";
    g_skin = &game::SkinOf(m);
    s += game::StatusHead(m);
    for (int button = 0; button < 2; ++button) {
        double left = 0, right = 0, bottom = 0;
        char const* layout = nullptr;
        if (LabelSpan(m, button, &left, &right, &bottom, &layout)) snprintf(p, sizeof p, " %c=%s:%.1f/%.1f/%.1f", kButtons[button], layout, left, right, bottom);
        else snprintf(p, sizeof p, " %c=-", kButtons[button]);
        s += p;
        if (game::Label label; layout && layout[1] == 'c' && game::LabelOf(m, *g_skin, button, &label)) {
            flash::Value internal, bounds;
            std::string at = g_skin->lines;
            for (size_t i = 0; i + 1 < label.path.size(); ++i) at += "." + label.path[i];
            if (m.Get(g_skin->lines.c_str(), &internal) && m.Invoke((at + ".getBounds").c_str(), &bounds, &internal, 1) && !bounds.IsUndefined() &&
                m.Set("_root.mecoopBoxBounds", bounds)) {
                snprintf(p, sizeof p, "[%.1f..%.1f,%.1f..%.1f]", num("_root.mecoopBoxBounds.xMin"), num("_root.mecoopBoxBounds.xMax"),
                         num("_root.mecoopBoxBounds.yMin"), num("_root.mecoopBoxBounds.yMax"));
                s += p;
                m.Set("_root.mecoopBoxBounds", flash::Value());
            }
        }
    }
    s += " under=";
    bool any = false;
    unsigned clips = 0;
    for (int button = 0; button < 2; ++button)
        for (int who = 0; who < kWho; ++who) {
            std::string const path = PathOf(Name(button, who));
            if (!m.Defined(path.c_str())) continue;
            ++clips;
            snprintf(p, sizeof p, "%s%c%c:%s@%.1f/%.1f/%.1f/%d", any ? "," : "", kButtons[button], kWhoLetter[who], Hex(num(path + ".transform.colorTransform.rgb")).c_str(),
                     num(path + "._x"), num(path + "._y"), num(path + "._width"), m.Bool((path + "._visible").c_str()) ? 1 : 0);
            s += p, any = true;
        }
    if (!any) s += "-";
    if (m.Defined(Tab().c_str())) ++clips;
    snprintf(p, sizeof p, " clips=%u made=%u again=%u elsewhere=%u", clips, g.made, g.again, elsewhere);
    return s + p;
}

std::string TabStatus() {
    UBioSFPanel* panel = g.panel.Held();
    flash::Movie const m = panel ? flash::Movie::Of(panel) : flash::Movie();
    char p[256];
    if (m) g_skin = &game::SkinOf(m);
    if (!m || !m.Defined(Tab().c_str())) {
        snprintf(p, sizeof p, "boxlook: tab shown=0 made=%u again=%u slots=-", g.tabMade, g.tabAgain);
        return p;
    }
    std::string const tab = Tab();
    auto num = [&](char const* member) { return m.Number((tab + member).c_str(), -1); };
    snprintf(p, sizeof p, "boxlook: tab shown=%d x=%.1f y=%.1f w=%.1f h=%.1f placed=%d made=%u again=%u slots=", m.Bool((tab + "._visible").c_str()) ? 1 : 0,
             num("._x"), num("._y"), num("._width"), num("._height"), m.Defined(TabMark().c_str()) ? 1 : 0, g.tabMade, g.tabAgain);
    std::string s = p;
    for (size_t who = 0; who < g.tabSlots; ++who) {
        char n[16], t[16];
        snprintf(n, sizeof n, ".n%zu.text", who), snprintf(t, sizeof t, ".t%zu.text", who);
        s += (who ? "|" : "") + m.Text((tab + n).c_str()) + ":" + m.Text((tab + t).c_str());
    }
    return s;
}

void Remove() {
    unsigned removed = 0;
    for (UBioSFPanel* panel : flash::Panels("MessageBox")) removed += RemoveAll(flash::Movie::Of(panel));
    g = {};
    if (removed) Log("boxlook: our %u clips (lines, the tab) removed from the open boxes (the module's unload)", removed);
}

}
