// Copyright © 2026 Konstantin Köppe and Dominik König (Mellow Fellows) and contributors (see CONTRIBUTORS)
// SPDX-License-Identifier: LicenseRef-MellowFellows-Noncommercial-1.0
// See LICENSE.md.
#include "core/ui/pointerimage.hpp"

#include <windows.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <map>
#include <tuple>
#include <utility>

#include "core/base/log.hpp"
#include "core/session/game_build.hpp"
#include "core/ui/pointers.hpp"

using namespace mecoop;

namespace pointerimage {

namespace {

constexpr int kShades = 6;
constexpr unsigned kMinAlpha = 48, kFullAlpha = 192;
constexpr ULONGLONG kRetryMs = 5000;

struct Source {
    bool read = false;
    ULONGLONG triedAt = 0;
    int width = 0, height = 0, hotX = 0, hotY = 0;
    std::vector<uint32_t> argb;
    std::string from;
    HCURSOR arrow = nullptr;
} g_source, g_drawn;
std::map<uint32_t, Image> g_tinted;

bool ReadBits(HDC dc, HBITMAP bitmap, int width, int rows, std::vector<uint32_t>* out) {
    BITMAPINFO bi{};
    bi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bi.bmiHeader.biWidth = width;
    bi.bmiHeader.biHeight = -rows;
    bi.bmiHeader.biPlanes = 1;
    bi.bmiHeader.biBitCount = 32;
    bi.bmiHeader.biCompression = BI_RGB;
    out->assign(static_cast<size_t>(width) * rows, 0);
    return GetDIBits(dc, bitmap, 0, rows, out->data(), &bi, DIB_RGB_COLORS) == rows;
}

bool ReadCursor(HCURSOR cursor, Source* out) {
    ICONINFO ii{};
    if (!GetIconInfo(cursor, &ii)) return false;
    HDC dc = CreateCompatibleDC(nullptr);
    BITMAP bm{};
    std::vector<uint32_t> color, mask;
    bool ok = false;
    if (ii.hbmColor) {
        int const w = GetObjectW(ii.hbmColor, sizeof bm, &bm) ? bm.bmWidth : 0, h = w ? bm.bmHeight : 0;
        if (w > 0 && h > 0 && ReadBits(dc, ii.hbmColor, w, h, &color) && ii.hbmMask && ReadBits(dc, ii.hbmMask, w, h, &mask)) {
            bool alpha = false;
            for (uint32_t c : color) alpha = alpha || (c >> 24) != 0;
            out->width = w, out->height = h, out->argb.resize(color.size());
            for (size_t i = 0; i < color.size(); ++i) {
                bool const clear = (mask[i] & 0xFFFFFF) != 0;
                uint32_t const rgb = color[i] & 0xFFFFFF;
                out->argb[i] = alpha ? color[i] : clear ? (rgb ? 0xFF000000u : 0u) : (0xFF000000u | rgb);
            }
            ok = true;
        }
    } else if (ii.hbmMask && GetObjectW(ii.hbmMask, sizeof bm, &bm)) {
        int const w = bm.bmWidth, h = bm.bmHeight / 2;
        if (ReadBits(dc, ii.hbmMask, w, h * 2, &mask)) {
            out->width = w, out->height = h, out->argb.resize(static_cast<size_t>(w) * h);
            for (int y = 0; y < h; ++y)
                for (int x = 0; x < w; ++x) {
                    bool const a = (mask[static_cast<size_t>(y) * w + x] & 0xFFFFFF) != 0, b = (mask[static_cast<size_t>(y + h) * w + x] & 0xFFFFFF) != 0;
                    out->argb[static_cast<size_t>(y) * w + x] = a ? (b ? 0xFF000000u : 0u) : (b ? 0xFFFFFFFFu : 0xFF000000u);
                }
            ok = true;
        }
    }
    out->hotX = static_cast<int>(ii.xHotspot), out->hotY = static_cast<int>(ii.yHotspot);
    DeleteDC(dc);
    if (ii.hbmColor) DeleteObject(ii.hbmColor);
    if (ii.hbmMask) DeleteObject(ii.hbmMask);
    return ok && out->width > 0 && out->height > 0;
}

constexpr double kOthersScale = 0.75;
Source Smaller(Source const& s) {
    Source o;
    double const step = 1 / kOthersScale;
    auto const upTo = [](double pixels) { return static_cast<int>(std::ceil(pixels * kOthersScale)); };
    o.hotX = upTo(s.hotX), o.hotY = upTo(s.hotY);
    o.width = o.hotX + upTo(s.width - s.hotX), o.height = o.hotY + upTo(s.height - s.hotY);
    o.argb.assign(static_cast<size_t>(o.width) * o.height, 0);
    for (int y = 0; y < o.height; ++y)
        for (int x = 0; x < o.width; ++x) {
            double const x0 = s.hotX + (x - o.hotX) * step, y0 = s.hotY + (y - o.hotY) * step;
            double alpha = 0, sum[3] = {};
            for (int v = std::max(0, static_cast<int>(std::floor(y0))); v < s.height && v < y0 + step; ++v)
                for (int u = std::max(0, static_cast<int>(std::floor(x0))); u < s.width && u < x0 + step; ++u) {
                    double const covered = (std::min(u + 1.0, x0 + step) - std::max<double>(u, x0)) * (std::min(v + 1.0, y0 + step) - std::max<double>(v, y0));
                    uint32_t const c = s.argb[static_cast<size_t>(v) * s.width + u];
                    double const a = covered * (c >> 24);
                    alpha += a;
                    for (int i = 0; i < 3; ++i) sum[i] += a * ((c >> (16 - 8 * i)) & 0xFF);
                }
            if (alpha <= 0) continue;
            uint32_t out = static_cast<uint32_t>(std::min(255.0, std::round(alpha / (step * step)))) << 24;
            for (int i = 0; i < 3; ++i) out |= static_cast<uint32_t>(std::min(255.0, std::round(sum[i] / alpha))) << (16 - 8 * i);
            o.argb[static_cast<size_t>(y) * o.width + x] = out;
        }
    return o;
}

double Luminance(uint32_t argb) { return (3.0 * ((argb >> 16) & 0xFF) + 6.0 * ((argb >> 8) & 0xFF) + (argb & 0xFF)) / 10; }

uint8_t Tone(uint8_t tint, double l) {
    double const v = l < 128 ? tint * l / 128 : tint + (255.0 - tint) * (l - 128) / 127 / 2;
    return static_cast<uint8_t>(std::clamp(v, 0.0, 255.0));
}

uint8_t Shade(uint8_t tint, double luminance) { return Tone(tint, std::round(luminance * (kShades - 1) / 255.0) * 255.0 / (kShades - 1)); }

Image Make(uint32_t rgb) {
    Image im;
    im.width = g_drawn.width, im.height = g_drawn.height, im.hotX = g_drawn.hotX, im.hotY = g_drawn.hotY;
    uint8_t const tr = static_cast<uint8_t>(rgb >> 16), tg = static_cast<uint8_t>(rgb >> 8), tb = static_cast<uint8_t>(rgb);
    auto colour = [&](int x, int y) -> uint32_t {
        uint32_t const c = g_drawn.argb[static_cast<size_t>(y) * im.width + x];
        unsigned const a = c >> 24;
        if (a < kMinAlpha) return 0;
        double const l = Luminance(c);
        return (a >= kFullAlpha ? 0xFFu : 0x80u) << 24 | uint32_t{Shade(tr, l)} << 16 | uint32_t{Shade(tg, l)} << 8 | Shade(tb, l);
    };
    std::map<std::tuple<int, int, uint32_t>, size_t> open;
    for (int y = 0; y < im.height; ++y) {
        std::map<std::tuple<int, int, uint32_t>, size_t> next;
        for (int x = 0; x < im.width;) {
            uint32_t const c = colour(x, y);
            int const x0 = x;
            while (x < im.width && colour(x, y) == c) ++x;
            if (!c) continue;
            auto const key = std::make_tuple(x0, x - x0, c);
            if (auto it = open.find(key); it != open.end()) {
                ++im.rects[it->second].h;
                next[key] = it->second;
            } else {
                Rect r;
                r.x = static_cast<int16_t>(x0), r.y = static_cast<int16_t>(y), r.w = static_cast<int16_t>(x - x0), r.h = 1;
                r.a = static_cast<uint8_t>(c >> 24), r.r = static_cast<uint8_t>(c >> 16), r.g = static_cast<uint8_t>(c >> 8), r.b = static_cast<uint8_t>(c);
                next[key] = im.rects.size();
                im.rects.push_back(r);
            }
        }
        open.swap(next);
    }
    std::stable_sort(im.rects.begin(), im.rects.end(), [](Rect const& a, Rect const& b) {
        return std::tie(a.r, a.g, a.b, a.a) < std::tie(b.r, b.g, b.b, b.a);
    });
    return im;
}

}

struct Cost {
    unsigned draws = 0;
    double totalUs = 0, worstUs = 0;
    size_t tiles = 0;
} g_cost;

void FrameStart() {
    if (g_source.read) return;
    ULONGLONG const now = GetTickCount64();
    if (g_source.triedAt && now - g_source.triedAt < kRetryMs) return;
    g_source.triedAt = now;
    if (!game_build::Current().supported) {
        static bool said = false;
        if (!std::exchange(said, true)) Log("pointerimage: WARNING not a supported game build: the game's pointer isn't read, our pointers draw nothing");
        return;
    }
    auto const base = reinterpret_cast<uintptr_t>(GetModuleHandleW(nullptr));
    int const id = *reinterpret_cast<int const*>(base + pointers::TheGame().arrowIdRva);
    auto const instance = *reinterpret_cast<HINSTANCE const*>(base + pointers::TheGame().instanceRva);
    HCURSOR const cursor = id != -1 ? LoadCursorW(instance, MAKEINTRESOURCEW(static_cast<WORD>(id))) : LoadCursorW(nullptr, IDC_ARROW);
    Source s;
    if (!cursor || !ReadCursor(cursor, &s)) {
        static unsigned failed = 0;
        if (failed++ < 3) Log("pointerimage: WARNING the game's pointer (resource %d of %p) couldn't be read: our pointers draw nothing until it is", id, static_cast<void*>(instance));
        return;
    }
    char from[96];
    if (id != -1) snprintf(from, sizeof from, "the game's arrow (resource %d of its exe)", id);
    else snprintf(from, sizeof from, "the system arrow (the game's arrow resource is -1)");
    s.from = from, s.read = true, s.arrow = cursor;
    g_source = std::move(s);
    g_drawn = Smaller(g_source);
    g_tinted.clear();
    Log("pointerimage: our pointers' image read: %s, %d x %d, hotspot %d %d", g_source.from.c_str(), g_source.width, g_source.height, g_source.hotX, g_source.hotY);
}

Image const* Tinted(uint32_t rgb) {
    if (!g_source.read) return nullptr;
    auto it = g_tinted.find(rgb);
    if (it == g_tinted.end()) it = g_tinted.emplace(rgb, Make(rgb)).first;
    return &it->second;
}

HCURSOR GameArrow() { return g_source.arrow; }

HCURSOR MakeCursor(uint32_t rgb) {
    if (!g_source.read) return nullptr;
    int const w = g_source.width, h = g_source.height;
    BITMAPINFO bi{};
    bi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bi.bmiHeader.biWidth = w, bi.bmiHeader.biHeight = -h;
    bi.bmiHeader.biPlanes = 1, bi.bmiHeader.biBitCount = 32, bi.bmiHeader.biCompression = BI_RGB;
    void* bits = nullptr;
    ICONINFO ii{};
    ii.xHotspot = static_cast<DWORD>(g_source.hotX), ii.yHotspot = static_cast<DWORD>(g_source.hotY);
    ii.hbmColor = CreateDIBSection(nullptr, &bi, DIB_RGB_COLORS, &bits, nullptr, 0);
    std::vector<uint8_t> const mask(static_cast<size_t>((w + 15) / 16 * 2) * h, 0);
    ii.hbmMask = CreateBitmap(w, h, 1, 1, mask.data());
    HCURSOR made = nullptr;
    if (ii.hbmColor && ii.hbmMask) {
        uint8_t const tr = static_cast<uint8_t>(rgb >> 16), tg = static_cast<uint8_t>(rgb >> 8), tb = static_cast<uint8_t>(rgb);
        auto* const out = static_cast<uint32_t*>(bits);
        for (size_t i = 0; i < g_source.argb.size(); ++i) {
            uint32_t const c = g_source.argb[i];
            double const l = Luminance(c);
            out[i] = (c & 0xFF000000u) | uint32_t{Tone(tr, l)} << 16 | uint32_t{Tone(tg, l)} << 8 | Tone(tb, l);
        }
        made = CreateIconIndirect(&ii);
    }
    if (ii.hbmColor) DeleteObject(ii.hbmColor);
    if (ii.hbmMask) DeleteObject(ii.hbmMask);
    return made;
}

void NoteDraw(double us, size_t tiles) {
    ++g_cost.draws, g_cost.totalUs += us, g_cost.worstUs = std::max(g_cost.worstUs, us), g_cost.tiles = tiles;
}

std::string Status() {
    if (!g_source.read) return "the pointers' image: not read yet";
    char b[384];
    Image const* any = g_tinted.empty() ? nullptr : &g_tinted.begin()->second;
    snprintf(b, sizeof b, "the pointers' image: %s, one's own %d x %d, %d x %d, hotspot %d %d, %zu rectangles a tint; drawn %u times, %.1f us each on average, %.1f the "
             "worst (%zu tiles)", g_source.from.c_str(), g_source.width, g_source.height, g_drawn.width, g_drawn.height, g_drawn.hotX, g_drawn.hotY,
             any ? any->rects.size() : static_cast<size_t>(0), g_cost.draws, g_cost.draws ? g_cost.totalUs / g_cost.draws : 0.0, g_cost.worstUs, g_cost.tiles);
    return b;
}

}
