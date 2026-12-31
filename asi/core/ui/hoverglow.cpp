// Copyright © 2026 Konstantin Köppe and Dominik König (Mellow Fellows) and contributors (see CONTRIBUTORS)
// SPDX-License-Identifier: LicenseRef-MellowFellows-Noncommercial-1.0
// See LICENSE.md.
#include "core/ui/hoverglow.hpp"

#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>

#include "LESDK/Headers.hpp"
#include "core/base/log.hpp"
#include "core/ui/biosf.hpp"

using namespace mecoop;

namespace hoverglow {

namespace {

struct Names {
    char const* name;
    char const* at;
    char const* of;
    char const* color;
    char const* transform;
};
constexpr int kBack = kOwn + 1;
constexpr Names kNames[kBack + 1] = {
    {"mecoopPartnerHover", "_root.mecoopPartnerHoverAt", "_root.mecoopPartnerHoverOf", "_root.mecoopPartnerHoverColor", "_root.mecoopPartnerHoverTint"},
    {"mecoopPartnerHover2", "_root.mecoopPartnerHover2At", "_root.mecoopPartnerHover2Of", "_root.mecoopPartnerHover2Color", "_root.mecoopPartnerHover2Tint"},
    {"mecoopOwnHover", "_root.mecoopOwnHoverAt", "_root.mecoopOwnHoverOf", "_root.mecoopOwnHoverColor", "_root.mecoopOwnHoverTint"},
    {"mecoopOwnHoverBack", "_root.mecoopOwnHoverBackAt", "_root.mecoopOwnHoverBackOf", "_root.mecoopOwnHoverBackColor", "_root.mecoopOwnHoverBackTint"},
};
bool Known(int channel) { return channel >= 0 && channel <= kOwn; }
char const* Whose(Names const& n) { return &n >= &kNames[kOwn] ? "our own" : "the partner's"; }
constexpr double kAlpha = 50;
constexpr char const* kHandlers[] = {"onRollOver", "onRollOut", "onPress", "onRelease", "onReleaseOutside", "onDragOver", "onDragOut", "onEnterFrame"};
unsigned g_lines = 0;
UBioSFPanel* g_last[kChannels + 1] = {};

int DepthOf(flash::Movie const& m, std::string const& path) {
    flash::Value result;
    return m.Invoke((path + ".getDepth").c_str(), &result) ? static_cast<int>(result.AsNumber(-1)) : -1;
}

flash::Value FrameValue(char const* frame) {
    bool digits = *frame != 0;
    for (char const* c = frame; *c; ++c) digits = digits && isdigit(static_cast<unsigned char>(*c));
    return digits ? flash::Value(atoi(frame)) : flash::Value(frame);
}

struct Tone {
    double times[3] = {1, 1, 1}, plus[3] = {}, alpha = 1;
};
constexpr double kFlat = 0.85;
Tone To(uint32_t rgb) {
    Tone t;
    for (int i = 0; i < 3; ++i) {
        double const part = (rgb >> (16 - 8 * i)) & 0xFF;
        t.times[i] = (1 - kFlat) * part / 255, t.plus[i] = kFlat * part;
    }
    return t;
}
Tone Scaled(uint32_t light, uint32_t rgb) {
    Tone t;
    for (int i = 0; i < 3; ++i) t.times[i] = static_cast<double>((rgb >> (16 - 8 * i)) & 0xFF) / ((light >> (16 - 8 * i)) & 0xFF);
    return t;
}
Tone Undoing(Tone const& t) {
    Tone u;
    for (int i = 0; i < 3; ++i) u.times[i] = 1 / t.times[i], u.plus[i] = -t.plus[i] / t.times[i];
    return u;
}
Tone InkWithin() {
    constexpr double kDark = 0.1;
    Tone t;
    for (int i = 0; i < 3; ++i) t.times[i] = 0, t.plus[i] = 255 * (kDark - kFlat) / (1 - kFlat);
    return t;
}
constexpr double kSolid = 4;
Tone WithWords(uint32_t light, uint32_t rgb) {
    constexpr double kPart = 0.35;
    Tone t = Scaled(light, rgb);
    for (int i = 0; i < 3; ++i) t.times[i] *= 1 - kPart, t.plus[i] = kPart * ((rgb >> (16 - 8 * i)) & 0xFF);
    t.alpha = kSolid;
    return t;
}
Tone UnderWords(uint32_t rgb) {
    constexpr double kDim = 0.36;
    Tone t = To(rgb);
    for (int i = 0; i < 3; ++i) t.times[i] *= kDim, t.plus[i] *= kDim;
    t.alpha = kSolid;
    return t;
}
Tone BackOf(uint32_t rgb) {
    constexpr double kDark = 0.6;
    Tone t;
    for (int i = 0; i < 3; ++i) t.times[i] = 0, t.plus[i] = kDark * ((rgb >> (16 - 8 * i)) & 0xFF);
    t.alpha = kSolid;
    return t;
}
bool Tint(flash::Movie const& m, Names const& n, std::string const& clip, Tone const& by) {
    flash::Value target, object, transform;
    if (!m.Get(clip.c_str(), &target) || target.IsUndefined()) return false;
    m.CreateObject(&object, "Color", &target, 1);
    if (object.IsUndefined() || !m.Set(n.color, object)) return false;
    m.CreateObject(&transform, "Object", nullptr, 0);
    if (transform.IsUndefined() || !m.Set(n.transform, transform)) return false;
    std::string const t(n.transform);
    constexpr char kChannel[] = {'r', 'g', 'b'};
    for (int i = 0; i < 3; ++i) {
        m.Set((t + "." + kChannel[i] + "a").c_str(), flash::Value(100 * by.times[i]));
        m.Set((t + "." + kChannel[i] + "b").c_str(), flash::Value(by.plus[i]));
    }
    m.Set((t + ".aa").c_str(), flash::Value(100 * by.alpha)), m.Set((t + ".ab").c_str(), flash::Value(0.0));
    flash::Value arg;
    if (!m.Get(n.transform, &arg)) return false;
    return m.Invoke((std::string(n.color) + ".setTransform").c_str(), nullptr, &arg, 1);
}

constexpr char kMoved[] = ".mecoopBar";

void OverBar(flash::Movie const& m, std::string const& holder, std::string const& bar, std::string const& copy) {
    int const at = DepthOf(m, bar);
    if (DepthOf(m, copy) == at + 1) return;
    flash::Value above, to(static_cast<double>(at + 1)), down(static_cast<double>(at - 1));
    if (m.Invoke((holder + ".getInstanceAtDepth").c_str(), &above, &to, 1) && !above.IsUndefined() && above.Kind() != flash::Value::Null) {
        m.Invoke((bar + ".swapDepths").c_str(), nullptr, &down, 1);
        m.Set((copy + kMoved).c_str(), flash::Value(bar.c_str()));
        to = flash::Value(static_cast<double>(at));
    }
    m.Invoke((copy + ".swapDepths").c_str(), nullptr, &to, 1);
}

constexpr char kInPlace[] = "in place";
constexpr char kKept[] = ".mecoopKept";
constexpr char kTinted[] = ".mecoopRgb";

void RemoveCopy(flash::Movie const& m, Names const& n, char const* why) {
    if (!m.Defined(n.at)) return;
    std::string const at = m.Text(n.at);
    if (!at.empty() && m.Defined(at.c_str())) {
        if (m.Text(n.of) == kInPlace) {
            if (m.Defined((at + kTinted).c_str())) {
                if (std::string const kept = at + kKept; m.Defined(kept.c_str())) Tint(m, n, at + "." + m.Text(kept.c_str()), {}), m.Set(kept.c_str(), flash::Value());
                Tint(m, n, at, {}), m.Set((at + kTinted).c_str(), flash::Value());
            }
        } else {
            flash::Value depth(static_cast<double>(DepthOf(m, at)));
            if (std::string const bar = m.Defined((at + kMoved).c_str()) ? m.Text((at + kMoved).c_str()) : ""; !bar.empty() && m.Defined(bar.c_str()))
                m.Invoke((bar + ".swapDepths").c_str(), nullptr, &depth, 1);
            if (DepthOf(m, at) < 0 && m.Invoke((at.substr(0, at.rfind('.')) + ".getNextHighestDepth").c_str(), &depth)) m.Invoke((at + ".swapDepths").c_str(), nullptr, &depth, 1);
            m.Invoke((at + ".removeMovieClip").c_str(), nullptr);
        }
    }
    m.Set(n.at, flash::Value()), m.Set(n.of, flash::Value());
    m.Set(n.color, flash::Value()), m.Set(n.transform, flash::Value());
    if (g_lines++ < 200) Log("hoverglow: %s hover glow gone (%s)", Whose(n), why);
}

}

void Remove(UBioSFPanel* panel) {
    if (flash::Movie const m = flash::Movie::Of(panel))
        for (Names const& n : kNames) RemoveCopy(m, n, "our own removal");
}

void Remove(UBioSFPanel* panel, int channel) {
    if (!Known(channel)) return;
    flash::Movie const m = flash::Movie::Of(panel);
    if (!m) return;
    RemoveCopy(m, kNames[channel], "our own removal");
    if (channel == kOwn) RemoveCopy(m, kNames[kBack], "our own removal");
}

namespace {
void ShowOne(UBioSFPanel* panel, flash::Movie const& m, Look const* look, uint32_t rgb, int channel) {
    Names const& n = kNames[channel];
    bool const own = channel >= kOwn, worded = own && look && look->light, whole = own && look && (look->label || worded);
    if (!look || !rgb) return RemoveCopy(m, n, "no hover here");
    std::string const& e = look->element;
    if (!m.Defined(e.c_str()) || !m.Defined(look->holder.c_str())) return RemoveCopy(m, n, "its element isn't in our movie");
    if (own && look->inPlace) {
        double const as = static_cast<double>((uint64_t{look->light} << 24) | rgb);
        if (m.Text(n.of) == kInPlace && m.Text(n.at) == e && m.Number((e + kTinted).c_str(), 0) == as) return;
        RemoveCopy(m, n, "another element");
        Tone const tone = look->light ? Scaled(look->light, rgb) : To(rgb);
        if (look->keep && Tint(m, n, e + "." + look->keep, Undoing(tone))) m.Set((e + kKept).c_str(), flash::Value(look->keep));
        bool const tinted = Tint(m, n, e, tone);
        m.Set(n.at, flash::Value(e.c_str())), m.Set(n.of, flash::Value(kInPlace)), m.Set((e + kTinted).c_str(), flash::Value(as));
        if (g_lines++ < 200) Log("hoverglow: %s hover in our colour on %s itself (%s)", Whose(n), e.c_str(), tinted ? "tinted" : "WARNING not tinted");
        return;
    }
    std::string const copy = look->holder + "." + n.name;
    std::string const of = look->symbol ? look->holder + "|" + look->symbol : e;
    bool const made = !m.Defined(n.at) || m.Text(n.at) != copy || m.Text(n.of) != of || !m.Defined(copy.c_str()) || m.Number((copy + kTinted).c_str(), 0) != rgb;
    if (made) {
        RemoveCopy(m, n, "made again for another element");
        flash::Value depth;
        m.Invoke((look->holder + ".getNextHighestDepth").c_str(), &depth);
        if (look->symbol) {
            flash::Value args[3] = {flash::Value(look->symbol), flash::Value(n.name), flash::Value(depth.AsNumber(0))};
            m.Invoke((look->holder + ".attachMovie").c_str(), nullptr, args, 3);
        } else {
            flash::Value args[2] = {flash::Value(n.name), flash::Value(depth.AsNumber(0))};
            m.Invoke((e + ".duplicateMovieClip").c_str(), nullptr, args, 2);
        }
        if (!m.Defined(copy.c_str())) {
            if (g_lines++ < 200)
                Log("hoverglow: WARNING %s %s couldn't be made in %s: %s glow isn't shown", look->symbol ? "the symbol" : "a duplicate of",
                    look->symbol ? look->symbol : e.c_str(), look->holder.c_str(), Whose(n));
            return;
        }
        for (char const* h : kHandlers) m.Set((copy + "." + h).c_str(), flash::Value());
        bool const extensions = m.Bool("_global.gfxExtensions");
        if (!extensions) m.Set("_global.gfxExtensions", flash::Value(true));
        m.Set((copy + ".hitTestDisable").c_str(), flash::Value(true));
        if (!extensions) {
            m.Set("_global.gfxExtensions", flash::Value());
            char const* tag = panel->nmTag.GetName();
            if (g_lines++ < 200)
                Log("hoverglow: the GFx extensions on in %s's movie for the copy's hitTestDisable, then off again (the movie hadn't set them)", tag ? tag : "a panel");
        }
        Tone tone = channel == kBack ? BackOf(rgb) : own && look->atY ? UnderWords(rgb) : worded ? WithWords(look->light, rgb) : To(rgb);
        if (!own || (!whole && look->hides)) tone.alpha = kAlpha / 100;
        if (whole && !worded && channel == kOwn) {
            std::string const label = look->label;
            if (size_t const dot = label.rfind('.'); dot != std::string::npos) Tint(m, n, copy + "." + label.substr(0, dot), InkWithin());
        }
        bool const tinted = Tint(m, n, copy, tone);
        m.Set((copy + kTinted).c_str(), flash::Value(static_cast<double>(rgb)));
        m.Set(n.at, flash::Value(copy.c_str())), m.Set(n.of, flash::Value(of.c_str()));
        if (look->play) {
            flash::Value label(look->play);
            m.Invoke((copy + ".gotoAndPlay").c_str(), nullptr, &label, 1);
            m.Set((copy + ".mecoopFirst").c_str(), flash::Value(m.Number((copy + "._currentframe").c_str(), 0)));
        }
        if (g_lines++ < 200) Log("hoverglow: %s hover glow made over %s (%s)", Whose(n), e.c_str(), tinted ? "tinted" : "WARNING not tinted");
    }
    if (own && look->play && !made && m.Number((copy + "._currentframe").c_str(), 0) == m.Number((copy + ".mecoopFirst").c_str(), -1)) m.Invoke((copy + ".play").c_str(), nullptr);
    if (own && look->atY) {
        OverBar(m, look->holder, e, copy);
    } else if (DepthOf(m, copy) < DepthOf(m, e)) {
        flash::Value depth;
        m.Invoke((look->holder + ".getNextHighestDepth").c_str(), &depth);
        m.Invoke((copy + ".swapDepths").c_str(), nullptr, &depth, 1);
    }
    if (own)
        for (int c = channel == kBack ? kOwn : 0; c < kOwn + (channel == kBack); ++c) {
            std::string const other = look->holder + "." + kNames[c].name;
            flash::Value clip;
            if (m.Defined(other.c_str()) && DepthOf(m, other) < DepthOf(m, copy) && m.Get(other.c_str(), &clip)) m.Invoke((copy + ".swapDepths").c_str(), nullptr, &clip, 1);
        }
    if (look->frame) {
        flash::Value f = FrameValue(look->frame);
        m.Invoke((copy + ".gotoAndStop").c_str(), nullptr, &f, 1);
    }
    if (look->sub && look->subFrame) {
        flash::Value f = FrameValue(look->subFrame);
        m.Invoke((copy + "." + look->sub + ".gotoAndStop").c_str(), nullptr, &f, 1);
    }
    for (size_t i = 0; !whole && i < look->hides; ++i) m.Set((copy + "." + look->hide[i] + "._visible").c_str(), flash::Value(false));
    if (char const* const field = whole ? look->label : look->text) {
        std::string const from = e + "." + field + ".text", to = copy + "." + field + ".text";
        std::string const t = m.Text(from.c_str());
        if (m.Text(to.c_str()) != t) m.Set(to.c_str(), flash::Value(t.c_str()));
    }
    if (flash::Value matrix; look->matrix) {
        if (m.Get((e + ".transform.matrix").c_str(), &matrix)) m.Set((copy + ".transform.matrix").c_str(), matrix);
    } else {
        for (char const* p : {"._x", "._y", "._xscale", "._yscale", "._rotation"})
            m.Set((copy + p).c_str(), flash::Value(look->atY && std::strcmp(p, "._y") == 0 ? look->y : m.Number((e + p).c_str(), 0)));
    }
    m.Set((copy + "._visible").c_str(), flash::Value(look->atY || m.Bool((e + "._visible").c_str())));
    if (!made && g_lines < 200 && m.Text((copy + ".mecoopOver").c_str()) != e) ++g_lines, Log("hoverglow: %s hover glow over %s", Whose(n), e.c_str());
    m.Set((copy + ".mecoopOver").c_str(), flash::Value(e.c_str()));
}
}

void Show(UBioSFPanel* panel, Look const* look, uint32_t rgb, int channel) {
    flash::Movie const m = flash::Movie::Of(panel);
    if (!m || !Known(channel)) return;
    if (channel == kOwn) ShowOne(panel, m, look && look->label && !look->light ? look : nullptr, rgb, kBack);
    ShowOne(panel, m, look, rgb, channel);
}

void Turn(int channel, UBioSFPanel* panel) {
    if (!Known(channel)) return;
    if (UBioSFPanel* const last = g_last[channel]; last && last != panel && flash::IsOpen(last)) Remove(last, channel);
    g_last[channel] = panel;
}

void Uninstall() {
    for (int c = 0; c <= kOwn; ++c) Turn(c, nullptr);
}

bool Visible(flash::Movie const& m, std::string const& path) {
    return m.Defined(path.c_str()) && m.Bool((path + "._visible").c_str());
}

bool Hit(flash::Movie const& m, std::string const& path, float x, float y) {
    if (!Visible(m, path)) return false;
    flash::Value result, args[3] = {flash::Value(static_cast<double>(x)), flash::Value(static_cast<double>(y)), flash::Value(true)};
    return m.Invoke((path + ".hitTest").c_str(), &result, args, 3) && result.AsBool();
}

namespace {
std::string g_over[kChannels + 1];
}
void ShowUnder(int channel, UBioSFPanel* panel, float x, float y, uint32_t rgb, std::span<Screen const> screens) {
    if (!Known(channel)) return;
    Turn(channel, panel);
    std::string& over = g_over[channel];
    over.clear();
    if (!panel) return;
    flash::Movie const m = flash::Movie::Of(panel);
    if (!m) return;
    char const* const tag = panel->nmTag.GetName();
    Look l;
    bool under = false;
    for (Screen const& s : screens)
        if (tag && _stricmp(tag, s.panel) == 0) {
            under = s.under(m, x, y, &l);
            break;
        }
    if (channel == kOwn && l.off) under = false;
    if (under) over = l.element;
    Show(panel, under ? &l : nullptr, rgb, channel);
}
std::string const& Over(int channel) { return g_over[channel]; }

}
