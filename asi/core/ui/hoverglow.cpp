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
constexpr Names kNames[kChannels] = {
    {"mecoopPartnerHover", "_root.mecoopPartnerHoverAt", "_root.mecoopPartnerHoverOf", "_root.mecoopPartnerHoverColor", "_root.mecoopPartnerHoverTint"},
    {"mecoopPartnerHover2", "_root.mecoopPartnerHover2At", "_root.mecoopPartnerHover2Of", "_root.mecoopPartnerHover2Color", "_root.mecoopPartnerHover2Tint"},
};
constexpr double kAlpha = 50;
constexpr char const* kHandlers[] = {"onRollOver", "onRollOut", "onPress", "onRelease", "onReleaseOutside", "onDragOver", "onDragOut", "onEnterFrame"};
unsigned g_lines = 0;
UBioSFPanel* g_last[kChannels] = {};

int DepthOf(flash::Movie const& m, std::string const& path) {
    flash::Value result;
    return m.Invoke((path + ".getDepth").c_str(), &result) ? static_cast<int>(result.AsNumber(-1)) : -1;
}

flash::Value FrameValue(char const* frame) {
    bool digits = *frame != 0;
    for (char const* c = frame; *c; ++c) digits = digits && isdigit(static_cast<unsigned char>(*c));
    return digits ? flash::Value(atoi(frame)) : flash::Value(frame);
}

bool Tint(flash::Movie const& m, Names const& n, std::string const& copy, uint32_t rgb) {
    flash::Value target, object, transform;
    if (!m.Get(copy.c_str(), &target) || target.IsUndefined()) return false;
    m.CreateObject(&object, "Color", &target, 1);
    if (object.IsUndefined() || !m.Set(n.color, object)) return false;
    m.CreateObject(&transform, "Object", nullptr, 0);
    if (transform.IsUndefined() || !m.Set(n.transform, transform)) return false;
    double const r = ((rgb >> 16) & 0xFF) * 100.0 / 255, g = ((rgb >> 8) & 0xFF) * 100.0 / 255, b = (rgb & 0xFF) * 100.0 / 255;
    std::string const t(n.transform);
    m.Set((t + ".ra").c_str(), flash::Value(r)), m.Set((t + ".ga").c_str(), flash::Value(g)), m.Set((t + ".ba").c_str(), flash::Value(b));
    m.Set((t + ".aa").c_str(), flash::Value(100.0));
    m.Set((t + ".rb").c_str(), flash::Value(0.0)), m.Set((t + ".gb").c_str(), flash::Value(0.0)), m.Set((t + ".bb").c_str(), flash::Value(0.0));
    m.Set((t + ".ab").c_str(), flash::Value(0.0));
    flash::Value arg;
    if (!m.Get(n.transform, &arg)) return false;
    return m.Invoke((std::string(n.color) + ".setTransform").c_str(), nullptr, &arg, 1);
}

void RemoveCopy(flash::Movie const& m, Names const& n, char const* why) {
    if (!m.Defined(n.at)) return;
    std::string const at = m.Text(n.at);
    if (!at.empty() && m.Defined(at.c_str())) m.Invoke((at + ".removeMovieClip").c_str(), nullptr);
    m.Set(n.at, flash::Value()), m.Set(n.of, flash::Value());
    m.Set(n.color, flash::Value()), m.Set(n.transform, flash::Value());
    if (g_lines++ < 200) Log("hoverglow: the partner's hover glow gone (%s)", why);
}

}

void Remove(UBioSFPanel* panel) {
    if (flash::Movie const m = flash::Movie::Of(panel))
        for (Names const& n : kNames) RemoveCopy(m, n, "our own removal");
}

void Remove(UBioSFPanel* panel, int channel) {
    if (channel < 0 || channel >= kChannels) return;
    if (flash::Movie const m = flash::Movie::Of(panel)) RemoveCopy(m, kNames[channel], "our own removal");
}

void Show(UBioSFPanel* panel, Look const* look, uint32_t rgb, int channel) {
    flash::Movie const m = flash::Movie::Of(panel);
    if (!m || channel < 0 || channel >= kChannels) return;
    Names const& n = kNames[channel];
    if (!look) return RemoveCopy(m, n, "no partner's hover here");
    std::string const& e = look->element;
    if (!m.Defined(e.c_str()) || !m.Defined(look->holder.c_str())) return RemoveCopy(m, n, "its element isn't in our movie");
    std::string const copy = look->holder + "." + n.name;
    std::string const of = look->symbol ? look->holder + "|" + look->symbol : e;
    bool const made = !m.Defined(n.at) || m.Text(n.at) != copy || m.Text(n.of) != of || !m.Defined(copy.c_str());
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
                Log("hoverglow: WARNING %s %s couldn't be made in %s: no partner's glow", look->symbol ? "the symbol" : "a duplicate of",
                    look->symbol ? look->symbol : e.c_str(), look->holder.c_str());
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
        bool const tinted = Tint(m, n, copy, rgb);
        m.Set((copy + "._alpha").c_str(), flash::Value(kAlpha));
        m.Set(n.at, flash::Value(copy.c_str())), m.Set(n.of, flash::Value(of.c_str()));
        if (look->play) {
            flash::Value label(look->play);
            m.Invoke((copy + ".gotoAndPlay").c_str(), nullptr, &label, 1);
        }
        if (g_lines++ < 200) Log("hoverglow: the partner's hover glow made over %s (%s)", e.c_str(), tinted ? "tinted" : "WARNING not tinted");
    }
    if (DepthOf(m, copy) < DepthOf(m, e)) {
        flash::Value depth;
        m.Invoke((look->holder + ".getNextHighestDepth").c_str(), &depth);
        m.Invoke((copy + ".swapDepths").c_str(), nullptr, &depth, 1);
    }
    if (look->frame) {
        flash::Value f = FrameValue(look->frame);
        m.Invoke((copy + ".gotoAndStop").c_str(), nullptr, &f, 1);
    }
    if (look->sub && look->subFrame) {
        flash::Value f = FrameValue(look->subFrame);
        m.Invoke((copy + "." + look->sub + ".gotoAndStop").c_str(), nullptr, &f, 1);
    }
    for (size_t i = 0; i < look->hides; ++i) m.Set((copy + "." + look->hide[i] + "._visible").c_str(), flash::Value(false));
    if (look->text) {
        std::string const from = e + "." + look->text + ".text", to = copy + "." + look->text + ".text";
        std::string const t = m.Text(from.c_str());
        if (m.Text(to.c_str()) != t) m.Set(to.c_str(), flash::Value(t.c_str()));
    }
    for (char const* p : {"._x", "._y", "._xscale", "._yscale", "._rotation"})
        m.Set((copy + p).c_str(), flash::Value(look->atY && std::strcmp(p, "._y") == 0 ? look->y : m.Number((e + p).c_str(), 0)));
    m.Set((copy + "._visible").c_str(), flash::Value(look->atY || m.Bool((e + "._visible").c_str())));
    if (!made && g_lines < 200 && m.Text((copy + ".mecoopOver").c_str()) != e) ++g_lines, Log("hoverglow: the partner's hover glow over %s", e.c_str());
    m.Set((copy + ".mecoopOver").c_str(), flash::Value(e.c_str()));
}

void Turn(int channel, UBioSFPanel* panel) {
    if (channel < 0 || channel >= kChannels) return;
    if (UBioSFPanel* const last = g_last[channel]; last && last != panel && flash::IsOpen(last)) Remove(last, channel);
    g_last[channel] = panel;
}

void Uninstall() {
    for (int c = 0; c < kChannels; ++c) Turn(c, nullptr);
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
std::string g_over[kChannels];
}
void ShowUnder(int channel, UBioSFPanel* panel, float x, float y, uint32_t rgb, std::span<Screen const> screens) {
    if (channel < 0 || channel >= kChannels) return;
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
    if (under) over = l.element;
    Show(panel, under ? &l : nullptr, rgb, channel);
}
std::string const& Over(int channel) { return g_over[channel]; }

}
