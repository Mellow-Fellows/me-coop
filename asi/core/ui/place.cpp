// Copyright © 2026 Konstantin Köppe and Dominik König (Mellow Fellows) and contributors (see CONTRIBUTORS)
// SPDX-License-Identifier: LicenseRef-MellowFellows-Noncommercial-1.0
// See LICENSE.md.
#include "core/ui/place.hpp"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstring>
#include <utility>

#include "core/base/log.hpp"
#include "core/ui/gfx.hpp"

using namespace mecoop;

namespace place {
namespace {

constexpr char const *kOver = "_root.mecoopOver", *kOverPath = "_root.mecoopOver._target", *kPoint = "_root.mecoopPoint";
constexpr char const* kPlain = ".mecoopPlain";

void* g_failed = nullptr;

std::string Dotted(std::string path) {
    if (!path.empty() && path[0] == '/') path.erase(0, 1);
    std::replace(path.begin(), path.end(), '/', '.');
    return path;
}

std::string TopMost(flash::Movie const& m, float const stage[2], bool any) {
    bool const extensions = m.Bool("_global.gfxExtensions");
    if (!extensions) m.Set("_global.gfxExtensions", flash::Value(true));
    flash::Value const args[3] = {flash::Value(static_cast<double>(stage[0])), flash::Value(static_cast<double>(stage[1])), flash::Value(any)};
    flash::Value found;
    bool const asked = m.Invoke("_global.Mouse.getTopMostEntity", &found, args, 3);
    if (!extensions) m.Set("_global.gfxExtensions", flash::Value());
    if (!asked || found.Kind() != flash::Value::DisplayObject || !m.Set(kOver, found)) return {};
    std::string const path = Dotted(m.Text(kOverPath));
    m.Set(kOver, flash::Value());
    return path;
}

std::string Parent(std::string const& path) {
    size_t const dot = path.rfind('.');
    return dot == std::string::npos ? std::string() : path.substr(0, dot);
}

bool MadeUp(std::string const& path) {
    size_t const dot = path.rfind('.'), from = dot == std::string::npos ? 0 : dot + 1;
    constexpr size_t kWord = sizeof "instance" - 1;
    return path.compare(from, kWord, "instance") == 0 && path.size() > from + kWord &&
           std::all_of(path.begin() + static_cast<std::ptrdiff_t>(from + kWord), path.end(), [](unsigned char c) { return std::isdigit(c) != 0; });
}
std::string Named(std::string path) {
    std::string good = path;
    for (; !path.empty(); path = Parent(path))
        if (MadeUp(path)) good = Parent(path);
    return good.size() <= kMostPath ? good : std::string();
}

bool Through(flash::Movie const& m, std::string const& clip, char const* way, float const from[2], float to[2]) {
    if (!m.Defined((clip + "." + way).c_str())) return false;
    flash::Value point;
    m.CreateObject(&point, "Object");
    if (point.IsUndefined() || !m.Set(kPoint, point)) return false;
    std::string const x = std::string(kPoint) + ".x", y = std::string(kPoint) + ".y";
    m.Set(x.c_str(), flash::Value(static_cast<double>(from[0]))), m.Set(y.c_str(), flash::Value(static_cast<double>(from[1])));
    std::string const plain = clip + kPlain;
    bool const went = m.Copy((std::string("_global.MovieClip.prototype.") + way).c_str(), plain.c_str()) && m.Invoke(plain.c_str(), nullptr, &point, 1);
    m.Set(plain.c_str(), flash::Value());
    double const nx = m.Number(x.c_str(), NAN), ny = m.Number(y.c_str(), NAN);
    m.Set(kPoint, flash::Value());
    if (!went || !std::isfinite(nx) || !std::isfinite(ny)) {
        if (std::exchange(g_failed, m.Raw()) != m.Raw()) Log("place: WARNING Flash's own %s couldn't be used on %s: the mouse's places in this movie aren't exact (once per movie)", way, clip.c_str());
        return false;
    }
    to[0] = static_cast<float>(nx), to[1] = static_cast<float>(ny);
    return true;
}

bool IsClip(flash::Movie const& m, std::string const& path) {
    flash::Value v;
    return !path.empty() && m.Get(path.c_str(), &v) && v.Kind() == flash::Value::DisplayObject;
}

std::string Holder(std::string const& path) {
    std::string const parent = Parent(path);
    return parent.empty() ? "_root" : parent;
}
bool Stands(flash::Movie const& m, std::string const& clip, float at[2]) {
    double const x = m.Number((clip + "._x").c_str(), NAN), y = m.Number((clip + "._y").c_str(), NAN);
    if (!std::isfinite(x) || !std::isfinite(y)) return false;
    at[0] = static_cast<float>(x), at[1] = static_cast<float>(y);
    return true;
}

}

std::string Taker(void* movie, float const stage[2]) {
    flash::Movie const m(movie);
    return m ? TopMost(m, stage, false) : std::string();
}

Held Press(void* movie, float const stage[2], std::string const& on) {
    Held h;
    flash::Movie const m(movie);
    h.movie = movie, h.clip = m && IsClip(m, on) ? on : Taker(movie, stage);
    if (m && !h.clip.empty() && !Stands(m, h.clip, h.from)) h.from[0] = h.from[1] = 0;
    return h;
}

Place Of(void* movie, float const stage[2], Held const* held, std::string* taker) {
    Place p;
    p.stage[0] = stage[0], p.stage[1] = stage[1];
    flash::Movie const m(movie);
    if (taker) taker->clear();
    if (!m) return p;
    std::string clip = TopMost(m, stage, false);
    if (taker) *taker = clip;
    std::string const pressed = held && held->movie == movie ? held->clip : std::string();
    if (!pressed.empty() && (clip.empty() || clip == pressed || clip.starts_with(pressed + "."))) {
        if (Named(pressed) == pressed && Through(m, Holder(pressed), "globalToLocal", stage, p.at)) {
            p.clip = pressed, p.held = true, p.at[0] -= held->from[0], p.at[1] -= held->from[1];
            return p;
        }
        clip = Parent(pressed);
    } else if (clip.empty()) clip = TopMost(m, stage, true);
    for (clip = Named(clip); !clip.empty(); clip = Parent(clip))
        if (IsClip(m, clip) && Through(m, clip, "globalToLocal", stage, p.at)) break;
    p.clip = clip;
    return p;
}

bool Inside(void* movie, std::string const& clip, float const stage[2], float at[2]) {
    flash::Movie const m(movie);
    return m && Through(m, clip, "globalToLocal", stage, at);
}

bool Here(void* movie, Place const& p, Held const& held, float stage[2]) {
    stage[0] = p.stage[0], stage[1] = p.stage[1];
    if (p.clip.empty()) return true;
    flash::Movie const m(movie);
    if (!m || !IsClip(m, p.clip)) return false;
    if (!p.held) return Through(m, p.clip, "localToGlobal", p.at, stage);
    float from[2] = {held.from[0], held.from[1]};
    if ((held.movie != movie || held.clip != p.clip) && !Stands(m, p.clip, from)) return false;
    float const in[2] = {from[0] + p.at[0], from[1] + p.at[1]};
    return Through(m, Holder(p.clip), "localToGlobal", in, stage);
}

}
