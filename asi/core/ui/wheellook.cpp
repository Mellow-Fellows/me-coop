// Copyright © 2026 Konstantin Köppe and Dominik König (Mellow Fellows) and contributors (see CONTRIBUTORS)
// SPDX-License-Identifier: LicenseRef-MellowFellows-Noncommercial-1.0
// See LICENSE.md.
#include "core/ui/wheellook.hpp"

#include <algorithm>
#include <cstdio>
#include <string>

#include "LESDK/Headers.hpp"
#include "core/base/log.hpp"
#include "core/ui/biosf.hpp"

using namespace mecoop;

namespace wheellook {

namespace {

constexpr char kWheel[] = "_root.ConversationWheel";
constexpr int kArrowDepth = -16384;
constexpr int kLineDepth = 1000;
constexpr double kLineHeight = 2.0, kLineGap = 1.0;
constexpr double kGutter = 2.0;
constexpr int kWho = 3;
constexpr char kWhoLetter[kWho] = {'s', 'p', 'q'};
constexpr uint32_t kWhoRgb[kWho] = {kShepardRgb, PlayerRgb(1), PlayerRgb(2)};

struct Line {
    bool made = false, shown = false;
    bool failed = false;
    uint32_t rgb = 0;
    double x = 0, y = 0, w = 0, h = 0;
};

struct State {
    flash::MovieMark movie{"_root.mecoopWheelMark"};
    bool verify = true;
    struct ArrowCopy {
        bool made = false, shown = false;
        bool failed = false;
        Arrow frames;
        uint32_t rgb = 0;
        double place[5] = {};
    } arrows[2];
    Line lines[6][kWho];
    uint32_t ownRgb = 0;
    bool ownFailed = false;
    unsigned lines_ = 0;
} g;
bool g_testTintFail = false;

void Path(char* out, size_t size, char const* member) {
    snprintf(out, size, "%s.%s", kWheel, member);
}

constexpr char const* kArrowNames[2] = {"mecoopArrow", "mecoopArrow2"};
constexpr int kArrowDepths[2] = {kArrowDepth, -16382};

std::string LineName(int location, int who) {
    char b[32];
    snprintf(b, sizeof b, "mecoopPick%d%c", location, kWhoLetter[who]);
    return b;
}

bool Tint(flash::Movie const& m, std::string const& clip, uint32_t rgb) {
    if (g_testTintFail) return false;
    std::string const path = std::string(kWheel) + "." + clip, color = path + "Color";
    flash::Value target, object;
    if (!m.Get(path.c_str(), &target) || target.IsUndefined()) return false;
    m.CreateObject(&object, "Color", &target, 1);
    if (object.IsUndefined() || !m.Set(color.c_str(), object)) return false;
    flash::Value arg(static_cast<double>(rgb));
    return m.Invoke((color + ".setRGB").c_str(), nullptr, &arg, 1);
}

bool TintOwn(flash::Movie const& m, uint32_t rgb) {
    if (rgb) return Tint(m, "Arrow", rgb);
    std::string const color = std::string(kWheel) + ".ArrowColor";
    if (!m.Defined(color.c_str())) return true;
    flash::Value plain;
    m.CreateObject(&plain, "Object", nullptr, 0);
    std::string const held = std::string(kWheel) + ".mecoopPlain";
    if (plain.IsUndefined() || !m.Set(held.c_str(), plain)) return false;
    for (char const* k : {"ra", "ga", "ba", "aa"}) m.Set((held + "." + k).c_str(), flash::Value(100.0));
    for (char const* k : {"rb", "gb", "bb", "ab"}) m.Set((held + "." + k).c_str(), flash::Value(0.0));
    flash::Value arg;
    bool const done = m.Get(held.c_str(), &arg) && m.Invoke((color + ".setTransform").c_str(), nullptr, &arg, 1);
    m.Set(held.c_str(), flash::Value()), m.Set(color.c_str(), flash::Value());
    return done;
}

void ApplyOwn(flash::Movie const& m, uint32_t rgb) {
    if (rgb == g.ownRgb || (rgb && g.ownFailed)) return;
    bool const done = TintOwn(m, rgb);
    if (done || !rgb) g.ownRgb = rgb;
    if (done) return;
    g.ownFailed = true;
    if (!rgb) return Log("wheellook: WARNING our own arrow couldn't be put back in the game's look: this wheel keeps it in ours");
    Log("wheellook: WARNING our own arrow couldn't be put in our colour (%06X): this wheel keeps it as it is", rgb);
}

bool SetNumber(flash::Movie const& m, std::string const& path, double v) {
    return m.Set(path.c_str(), flash::Value(v));
}

bool SetShown(flash::Movie const& m, std::string const& clip, bool shown) {
    return m.Set((std::string(kWheel) + "." + clip + "._visible").c_str(), flash::Value(shown));
}

void RemoveClip(flash::Movie const& m, std::string const& clip) {
    std::string const path = std::string(kWheel) + "." + clip;
    if (m.Defined(path.c_str())) {
        flash::Value depth(1000000);
        m.Invoke((path + ".swapDepths").c_str(), nullptr, &depth, 1);
        m.Invoke((path + ".removeMovieClip").c_str(), nullptr);
    }
    m.Set((path + "Color").c_str(), flash::Value());
}

void HideAll(flash::Movie const& m) {
    auto hide = [&](std::string const& clip) {
        std::string const visible = std::string(kWheel) + "." + clip + "._visible";
        if (m.Bool(visible.c_str())) SetShown(m, clip, false);
    };
    for (char const* name : kArrowNames) hide(name);
    for (int location = 0; location < 6; ++location)
        for (int who = 0; who < kWho; ++who) hide(LineName(location, who));
    for (State::ArrowCopy& a : g.arrows) a.shown = false;
    for (auto& location : g.lines)
        for (Line& l : location) l.shown = false;
}

void ApplyArrow(flash::Movie const& m, int i, bool want, Arrow const& frames, uint32_t rgb) {
    char const* const name = kArrowNames[i];
    State::ArrowCopy& a = g.arrows[i];
    char path[96];
    Path(path, sizeof path, name);
    want = want && !a.failed;
    if (!want) {
        if (a.shown) SetShown(m, name, false), a.shown = false;
        return;
    }
    if (!a.made) {
        if (!m.Defined(path)) {
            flash::Value depth(kArrowDepths[i]), there;
            char at[96];
            Path(at, sizeof at, "getInstanceAtDepth");
            if (i > 0 && (!m.Invoke(at, &there, &depth, 1) || !there.IsUndefined())) {
                a.failed = true;
                return Log("wheellook: WARNING depth %d of our wheel's movie isn't free: the second partner's arrow doesn't show on this wheel", kArrowDepths[i]);
            }
            flash::Value args[2] = {flash::Value(name), flash::Value(kArrowDepths[i])};
            char fn[96];
            Path(fn, sizeof fn, "Arrow.duplicateMovieClip");
            m.Invoke(fn, nullptr, args, 2);
        }
        bool const made = m.Defined(path) && SetShown(m, name, false);
        if (!made || !Tint(m, name, rgb)) {
            RemoveClip(m, name);
            a.failed = true;
            return Log("wheellook: WARNING the partner's arrow couldn't be %s in our wheel's movie (%s): removed, it doesn't show on this wheel", made ? "tinted" : "copied", path);
        }
        flash::Value two(2);
        m.Invoke((std::string(path) + ".gotoAndStop").c_str(), nullptr, &two, 1);
        a.made = true, a.shown = false, a.rgb = rgb, a.frames = {2, 0}, a.place[0] = a.place[1] = a.place[2] = a.place[3] = a.place[4] = -1e9;
        if (g.lines_++ < 20) Log("wheellook: the partner's arrow copied into our wheel's movie (%s at depth %d, %s the game's own)", path, kArrowDepths[i], i ? "above" : "under");
    }
    static char const* const kProps[5] = {"_x", "_y", "_xscale", "_yscale", "_rotation"};
    for (int k = 0; k < 5; ++k) {
        char from[96];
        snprintf(from, sizeof from, "%s.Arrow.%s", kWheel, kProps[k]);
        double const v = m.Number(from, a.place[k]);
        if (v != a.place[k]) SetNumber(m, std::string(path) + "." + kProps[k], v), a.place[k] = v;
    }
    if (rgb != a.rgb && Tint(m, name, rgb)) a.rgb = rgb;
    Arrow const partner{std::clamp<uint16_t>(frames.frame, 1, 361), std::clamp<uint8_t>(frames.indicator, 1, 2)};
    if (partner.frame != a.frames.frame) {
        flash::Value f(static_cast<double>(partner.frame));
        m.Invoke((std::string(path) + ".gotoAndStop").c_str(), nullptr, &f, 1);
    }
    if (partner.indicator != a.frames.indicator || partner.frame != a.frames.frame) {
        flash::Value f(static_cast<double>(partner.indicator));
        m.Invoke((std::string(path) + ".Indicator.gotoAndStop").c_str(), nullptr, &f, 1);
    }
    a.frames = partner;
    if (!a.shown) SetShown(m, name, true), a.shown = true;
}

bool TextSpan(flash::Movie const& m, int location, double* left, double* right, double* bottom) {
    char p[96];
    auto num = [&](char const* member, double fallback) {
        snprintf(p, sizeof p, "%s.Con%d%s", kWheel, location, member);
        return m.Number(p, fallback);
    };
    double const cx = num("._x", 0), cy = num("._y", 0), csx = num("._xscale", 100) / 100, csy = num("._yscale", 100) / 100;
    double const tx = num(".Text._x", 0), ty = num(".Text._y", 0), tsx = num(".Text._xscale", 100) / 100, tsy = num(".Text._yscale", 100) / 100;
    double const fieldW = num(".Text._width", 0), textW = num(".Text.textWidth", 0), textH = num(".Text.textHeight", 0);
    if (fieldW <= 0 || textW <= 0 || textH <= 0) return false;
    bool const rightSide = location == 0 || location == 1 || location == 5;
    double const start = rightSide ? tx + kGutter * tsx : tx + fieldW - kGutter * tsx - textW * tsx;
    double const end = start + textW * tsx;
    *left = cx + csx * start, *right = cx + csx * end, *bottom = cy + csy * (ty + (kGutter + textH) * tsy);
    return true;
}

void MakeLine(flash::Movie const& m, int location, int who, uint32_t rgb) {
    std::string const name = LineName(location, who), path = std::string(kWheel) + "." + name;
    Line& l = g.lines[location][who];
    l = {};
    if (!m.Defined(path.c_str())) {
        flash::Value args[2] = {flash::Value(name.c_str()), flash::Value(kLineDepth + kWho * location + who)};
        m.Invoke((std::string(kWheel) + ".createEmptyMovieClip").c_str(), nullptr, args, 2);
        SetShown(m, name, false);
        flash::Value fill[2] = {flash::Value(static_cast<double>(0xFFFFFF)), flash::Value(100)};
        m.Invoke((path + ".beginFill").c_str(), nullptr, fill, 2);
        static double const kCorners[5][2] = {{0, 0}, {100, 0}, {100, 10}, {0, 10}, {0, 0}};
        for (int i = 0; i < 5; ++i) {
            flash::Value xy[2] = {flash::Value(kCorners[i][0]), flash::Value(kCorners[i][1])};
            m.Invoke((path + (i ? ".lineTo" : ".moveTo")).c_str(), nullptr, xy, 2);
        }
        m.Invoke((path + ".endFill").c_str(), nullptr);
    }
    bool const made = m.Defined(path.c_str()) && SetShown(m, name, false);
    if (made && Tint(m, name, rgb)) {
        l.made = true, l.rgb = rgb;
        return;
    }
    RemoveClip(m, name);
    l.failed = true;
    if (g.lines_++ < 20) Log("wheellook: WARNING the underline %s couldn't be %s in our wheel's movie: removed, not tried again on this wheel", name.c_str(), made ? "tinted" : "made");
}

void ApplyLines(flash::Movie const& m, Look const& look) {
    for (int location = 0; location < 6; ++location) {
        bool const picks[kWho] = {look.wheel && look.shepardPick == location, look.wheel && look.playerPick[0] == location,
                                  look.wheel && look.playerPick[1] == location};
        double left = 0, right = 0, bottom = 0;
        bool const span = (picks[0] || picks[1] || picks[2]) && TextSpan(m, location, &left, &right, &bottom);
        int slot = 0;
        for (int who = 0; who < kWho; ++who) {
            Line& l = g.lines[location][who];
            std::string const name = LineName(location, who);
            if (!picks[who] || !span || l.failed) {
                if (l.shown) SetShown(m, name, false), l.shown = false;
                continue;
            }
            uint32_t const rgb = kWhoRgb[who];
            if (!l.made) MakeLine(m, location, who, rgb);
            if (!l.made) continue;
            if (l.rgb != rgb && Tint(m, name, rgb)) l.rgb = rgb;
            double const x = left, y = bottom + kLineGap + slot * (kLineHeight + kLineGap), w = right - left, h = kLineHeight;
            std::string const path = std::string(kWheel) + "." + name;
            if (x != l.x) SetNumber(m, path + "._x", x), l.x = x;
            if (y != l.y) SetNumber(m, path + "._y", y), l.y = y;
            if (w != l.w) SetNumber(m, path + "._width", w), l.w = w;
            if (h != l.h) SetNumber(m, path + "._height", h), l.h = h;
            if (!l.shown) SetShown(m, name, true), l.shown = true;
            ++slot;
        }
    }
}

flash::Movie WheelMovie() {
    UBioSFPanel* panel = game::Panel();
    return panel ? flash::Movie::Of(panel) : flash::Movie();
}

std::string Hex(double rgb) {
    if (!(rgb >= 0 && rgb <= 0xFFFFFF)) return "-";
    char b[16];
    snprintf(b, sizeof b, "%06x", static_cast<unsigned>(rgb));
    return b;
}

void RemoveClips(flash::Movie const& m) {
    TintOwn(m, 0);
    for (char const* name : kArrowNames) RemoveClip(m, name);
    for (int location = 0; location < 6; ++location)
        for (int who = 0; who < kWho; ++who) RemoveClip(m, LineName(location, who));
}

}

bool OwnArrow(Arrow* out) {
    flash::Movie const m = WheelMovie();
    char p[96];
    Path(p, sizeof p, "_visible");
    if (!m || !m.Bool(p)) return false;
    Path(p, sizeof p, "Arrow._currentframe");
    double const frame = m.Number(p, 0);
    Path(p, sizeof p, "Arrow.Indicator._currentframe");
    double const indicator = m.Number(p, 0);
    if (frame < 1 || frame > 361 || indicator < 1 || indicator > 2) return false;
    out->frame = static_cast<uint16_t>(frame), out->indicator = static_cast<uint8_t>(indicator);
    return true;
}

void Apply(Look const& look) {
    flash::Movie const m = WheelMovie();
    if (!m) return void(g = {});
    if (!g.movie.On(m)) {
        g = {};
        if (!g.movie.Put(m)) return;
    }
    if (g.verify) HideAll(m), TintOwn(m, 0), g.verify = false;
    ApplyOwn(m, look.ownRgb);
    if (!look.wheel && !g.arrows[0].shown && !g.arrows[1].shown) {
        bool any = false;
        for (auto const& location : g.lines)
            for (Line const& l : location) any = any || l.shown;
        if (!any) return;
    }
    ApplyArrow(m, 0, look.wheel && look.arrow, look.partner, look.arrowRgb);
    ApplyArrow(m, 1, look.wheel && look.arrow2, look.partner2, look.arrow2Rgb);
    ApplyLines(m, look);
}

std::string Status() {
    flash::Movie const m = WheelMovie();
    if (!m) return "look: no wheel movie";
    char p[128];
    auto num = [&](char const* member) {
        snprintf(p, sizeof p, "%s.%s", kWheel, member);
        return m.Number(p, -1);
    };
    std::string s = "look: wheel=" + std::to_string(m.Bool("_root.ConversationWheel._visible") ? 1 : 0);
    char rot[32];
    snprintf(rot, sizeof rot, "/%.1f", num("Arrow.Indicator._rotation"));
    s += " own=" + std::to_string(static_cast<int>(num("Arrow._currentframe"))) + "/" + std::to_string(static_cast<int>(num("Arrow.Indicator._currentframe"))) + rot;
    Path(p, sizeof p, "mecoopArrow");
    if (m.Defined(p)) {
        bool const placed = num("mecoopArrow._x") == num("Arrow._x") && num("mecoopArrow._y") == num("Arrow._y") &&
                            num("mecoopArrow._xscale") == num("Arrow._xscale") && num("mecoopArrow._yscale") == num("Arrow._yscale") &&
                            num("mecoopArrow._rotation") == num("Arrow._rotation");
        snprintf(rot, sizeof rot, "/%.1f", num("mecoopArrow.Indicator._rotation"));
        s += " copy=" + std::to_string(m.Bool("_root.ConversationWheel.mecoopArrow._visible") ? 1 : 0) + "/" +
             std::to_string(static_cast<int>(num("mecoopArrow._currentframe"))) + "/" + std::to_string(static_cast<int>(num("mecoopArrow.Indicator._currentframe"))) +
             rot + "/" + Hex(num("mecoopArrow.transform.colorTransform.rgb")) + "/" + (placed ? "placed" : "misplaced");
    } else {
        s += " copy=-";
    }
    s += " ownrgb=" + (m.Defined("_root.ConversationWheel.ArrowColor") ? Hex(num("Arrow.transform.colorTransform.rgb")) : std::string("game"));
    s += " under=";
    bool any = false;
    for (int location = 0; location < 6; ++location)
        for (int who = 0; who < kWho; ++who) {
            std::string const name = LineName(location, who);
            snprintf(p, sizeof p, "%s.%s._visible", kWheel, name.c_str());
            if (!m.Bool(p)) continue;
            char line[128];
            snprintf(line, sizeof line, "%s%d%c:%s@%.1f/%.1f/%.1f", any ? "," : "", location, kWhoLetter[who],
                     Hex(num((name + ".transform.colorTransform.rgb").c_str())).c_str(), num((name + "._x").c_str()), num((name + "._y").c_str()),
                     num((name + "._width").c_str()));
            s += line, any = true;
        }
    if (!any) s += "-";
    unsigned clips = (m.Defined("_root.ConversationWheel.mecoopArrow") ? 1 : 0) + (m.Defined("_root.ConversationWheel.mecoopArrow2") ? 1 : 0);
    for (int location = 0; location < 6; ++location)
        for (int who = 0; who < kWho; ++who) clips += m.Defined((std::string(kWheel) + "." + LineName(location, who)).c_str()) ? 1 : 0;
    s += " clips=" + std::to_string(clips);
    if (m.Defined("_root.ConversationWheel.mecoopArrow2"))
        s += " copy2=" + std::to_string(m.Bool("_root.ConversationWheel.mecoopArrow2._visible") ? 1 : 0) + "/" +
             std::to_string(static_cast<int>(num("mecoopArrow2._currentframe"))) + "/" +
             std::to_string(static_cast<int>(num("mecoopArrow2.Indicator._currentframe"))) + "/" + Hex(num("mecoopArrow2.transform.colorTransform.rgb"));
    return s;
}

void Remove() {
    flash::Movie const m = WheelMovie();
    if (m) RemoveClips(m), g.movie.Wipe(m);
    g = {};
}

void TestNewMovie() {
    flash::Movie const m = WheelMovie();
    if (!m) return Log("wheellook: test: no wheel movie to make new");
    RemoveClips(m), g.movie.Wipe(m);
    Log("wheellook: test: our clips out of the wheel's movie behind our state's back (a plant: a new movie at the old one's address)");
}

void TestTintFail(bool on) {
    g_testTintFail = on;
    Log("wheellook: test: our clips' tints %s", on ? "fail from now (a plant: each clip removed at its making, nothing of ours shows)" : "work again");
}

}
