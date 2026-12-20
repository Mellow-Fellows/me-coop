// Copyright © 2026 Konstantin Köppe and Dominik König (Mellow Fellows) and contributors (see CONTRIBUTORS)
// SPDX-License-Identifier: LicenseRef-MellowFellows-Noncommercial-1.0
// See LICENSE.md.
#include "overlay.hpp"

#include <windows.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <new>

#include "LESDK/Headers.hpp"
#include "common/engine.hpp"
#include "common/log.hpp"
#include "common/reflect.hpp"
#include "mirror.hpp"
#include "net.hpp"
#include "notice.hpp"
#include "pointerimage.hpp"
#include "pointing.hpp"
#include "wheellook.hpp"

using namespace mecoop;

namespace overlay {

namespace {

bool g_stats = false;
UClass* g_hudClass = nullptr;
UFunction* g_postRender = nullptr;

struct {
    LONGLONG last = 0;
    LONGLONG windowStart = 0;
    unsigned frames = 0;
    double worstMs = 0;
    bool measured = false;
    double fps = 0, avgMs = 0, shownWorstMs = 0;
} g_frames;

struct {
    unsigned cap = 0;
    std::string text;
    ULONGLONG at = 0;
} g_limit;

bool LimitReported() {
    return !g_limit.text.empty() && GetTickCount64() - g_limit.at < 3000;
}

void FrameTick() {
    LARGE_INTEGER now, freq;
    QueryPerformanceCounter(&now);
    QueryPerformanceFrequency(&freq);
    auto ms = [&](LONGLONG ticks) { return ticks * 1000.0 / static_cast<double>(freq.QuadPart); };
    double frame = g_frames.last ? ms(now.QuadPart - g_frames.last) : 0;
    g_frames.last = now.QuadPart;
    if (!frame || frame > 1000) {
        if (frame) g_frames.measured = false;
        g_frames.windowStart = now.QuadPart, g_frames.frames = 0, g_frames.worstMs = 0;
        return;
    }
    if (frame > g_frames.worstMs) g_frames.worstMs = frame;
    ++g_frames.frames;
    double window = ms(now.QuadPart - g_frames.windowStart);
    if (window < 500) return;
    g_frames.fps = g_frames.frames * 1000.0 / window, g_frames.avgMs = window / g_frames.frames;
    g_frames.shownWorstMs = g_frames.worstMs, g_frames.measured = true;
    g_frames.windowStart = now.QuadPart, g_frames.frames = 0, g_frames.worstMs = 0;
}

std::string FrameLine(bool* limited) {
    char rate[64], smoothing[48], buf[256];
    if (g_frames.measured) snprintf(rate, sizeof rate, "fps %.0f (%.1f ms, worst %.1f ms)", g_frames.fps, g_frames.avgMs, g_frames.shownWorstMs);
    else snprintf(rate, sizeof rate, "fps -");
    UEngine* engine = *GEngine;
    if (engine->bSmoothFrameRate) snprintf(smoothing, sizeof smoothing, "engine smoothing to %.0f", engine->MaxSmoothedFrameRate);
    else snprintf(smoothing, sizeof smoothing, "no engine smoothing");
    bool on = LimitReported();
    *limited = on && (!g_limit.cap || (g_frames.measured && g_frames.fps >= g_limit.cap * 0.95));
    if (!on) snprintf(buf, sizeof buf, "%s, %s", rate, smoothing);
    else snprintf(buf, sizeof buf, "%s, %s, %s: %s", rate, smoothing, *limited ? "limited by us" : "our limit not reached", g_limit.text.c_str());
    return buf;
}

void Call(UCanvas* canvas, wchar_t const* name, void* parms) {
    CallFunction(canvas, name, parms, true);
}

void SetDrawColor(UCanvas* canvas, unsigned char r, unsigned char g, unsigned char b, unsigned char a) {
    UCanvas_execSetDrawColor_Parms p;
    p.R = r, p.G = g, p.B = b, p.A = a;
    Call(canvas, L"SetDrawColor", &p);
}

void SetPos(UCanvas* canvas, float x, float y) {
    UCanvas_execSetPos_Parms p;
    p.PosX = x, p.PosY = y;
    Call(canvas, L"SetPos", &p);
}

void DrawText(UCanvas* canvas, std::string const& text, float scale) {
    UCanvas_execDrawText_Parms draw;
    std::wstring wide(text.begin(), text.end());
    new (&draw.Text) FString(wide.c_str());
    draw.CR = 1, draw.XScale = scale, draw.YScale = scale;
    Call(canvas, L"DrawText", &draw);
    draw.Text.~FString();
}

struct {
    std::vector<std::string> lines;
    bool haveSync = false;
    unsigned char syncColor[3] = {};
    std::string partnerRates;
} g_box;

void Stats(UCanvas* canvas) {
    std::vector<std::string> lines = g_box.lines;
    if (lines.empty() && !LimitReported()) return;
    bool const haveSync = g_box.haveSync;
    unsigned char const* syncColor = g_box.syncColor;
    bool limited = false;
    lines.push_back(FrameLine(&limited));
    if (!lines.empty()) lines.back() += g_box.partnerRates;
    if (UFont* font = (*GEngine)->SmallFont) canvas->Font = font;
    float const scale = 1.0f, pad = 6.0f;
    float w = 0, lineH = 0;
    for (std::string const& line : lines) {
        UCanvas_execTextSize_Parms size;
        std::wstring wide(line.begin(), line.end());
        new (&size.String) FString(wide.c_str());
        Call(canvas, L"TextSize", &size);
        size.String.~FString();
        if (size.XL * scale > w) w = size.XL * scale;
        if (size.YL * scale > lineH) lineH = size.YL * scale;
    }
    float h = lineH * lines.size();
    float x = canvas->ClipX - w - 2 * pad - 10, y = 10;

    SetDrawColor(canvas, 0, 0, 0, 140);
    SetPos(canvas, x, y);
    UCanvas_execDrawTile_Parms tile;
    tile.Tex = canvas->DefaultTexture;
    tile.XL = w + 2 * pad, tile.YL = h + 2 * pad, tile.UL = 1, tile.VL = 1;
    Call(canvas, L"DrawTile", &tile);

    for (size_t i = 0; i < lines.size(); ++i) {
        if (i == 0 && i + 1 < lines.size()) SetDrawColor(canvas, 255, 215, 120, 255);
        else if (i == 1 && haveSync) SetDrawColor(canvas, syncColor[0], syncColor[1], syncColor[2], 255);
        else if (i + 1 == lines.size() && limited) SetDrawColor(canvas, 255, 150, 60, 255);
        else SetDrawColor(canvas, 220, 220, 220, 255);
        SetPos(canvas, x + pad, y + pad + lineH * i);
        DrawText(canvas, lines[i], scale);
    }
}

struct Rgb {
    unsigned char r, g, b;
};
constexpr Rgb Of(uint32_t rgb) {
    return {static_cast<unsigned char>(rgb >> 16), static_cast<unsigned char>(rgb >> 8), static_cast<unsigned char>(rgb)};
}

struct CanvasFunctions {
    UClass* cls = nullptr;
    UFunction* drawTile = nullptr;
    UFunction* project = nullptr;
    UFunction* line = nullptr;
} g_canvasFunctions;

bool FindCanvasFunctions(UCanvas* canvas) {
    CanvasFunctions& f = g_canvasFunctions;
    if (f.cls != canvas->Class)
        f.cls = canvas->Class, f.drawTile = FindFunction(canvas, L"DrawTile"), f.project = FindFunction(canvas, L"Project"),
        f.line = FindFunction(canvas, L"Draw2DLine");
    return f.drawTile;
}

void Pointer(UCanvas* canvas, float x, float y, uint32_t rgb) {
    LARGE_INTEGER t0, t1, freq;
    QueryPerformanceCounter(&t0);
    pointerimage::Image const* im = pointerimage::Tinted(rgb);
    if (!im) return;
    float const left = std::round(x) - static_cast<float>(im->hotX), top = std::round(y) - static_cast<float>(im->hotY);
    UCanvas_execDrawTile_Parms tile;
    tile.Tex = canvas->DefaultTexture, tile.U = 0, tile.V = 0, tile.UL = 1, tile.VL = 1;
    for (pointerimage::Rect const& r : im->rects) {
        canvas->DrawColor.R = r.r, canvas->DrawColor.G = r.g, canvas->DrawColor.B = r.b, canvas->DrawColor.A = r.a;
        canvas->CurX = left + r.x, canvas->CurY = top + r.y;
        tile.XL = r.w, tile.YL = r.h;
        ProcessEventAny(canvas, g_canvasFunctions.drawTile, &tile);
    }
    QueryPerformanceCounter(&t1);
    QueryPerformanceFrequency(&freq);
    pointerimage::NoteDraw(static_cast<double>(t1.QuadPart - t0.QuadPart) * 1e6 / static_cast<double>(freq.QuadPart), im->rects.size());
}

bool Project(UCanvas* canvas, float const at[3], float* x, float* y) {
    UCanvas_execProject_Parms p;
    p.Location.X = at[0], p.Location.Y = at[1], p.Location.Z = at[2];
    ProcessEventAny(canvas, g_canvasFunctions.project, &p);
    *x = p.ReturnValue.X, *y = p.ReturnValue.Y;
    return std::isfinite(*x) && std::isfinite(*y);
}

void Line(UCanvas* canvas, float x1, float y1, float x2, float y2, Rgb c) {
    UCanvas_execDraw2DLine_Parms p;
    p.X1 = x1, p.Y1 = y1, p.X2 = x2, p.Y2 = y2;
    p.LineColor.R = c.r, p.LineColor.G = c.g, p.LineColor.B = c.b, p.LineColor.A = 255;
    ProcessEventAny(canvas, g_canvasFunctions.line, &p);
}

void WideLine(UCanvas* canvas, float x1, float y1, float x2, float y2, Rgb c) {
    float const dx = x2 - x1, dy = y2 - y1, n = std::sqrt(dx * dx + dy * dy);
    if (n < 0.5f) return;
    float const px = -dy / n, py = dx / n;
    for (int k = -1; k <= 1; ++k) Line(canvas, x1 + k * px, y1 + k * py, x2 + k * px, y2 + k * py, c);
}

void PartnerCrosshair(UCanvas* canvas, int channel) {
    pointing::CrosshairMark m;
    if (!pointing::PartnerCrosshair(channel, &m) || !FindCanvasFunctions(canvas) || !g_canvasFunctions.project || !g_canvasFunctions.line) return;
    float cx = 0, cy = 0, ax = 0, ay = 0, bx = 0, by = 0;
    float const alongX[3] = {m.at[0] + m.scale * m.armX[0], m.at[1] + m.scale * m.armX[1], m.at[2] + m.scale * m.armX[2]};
    float const alongY[3] = {m.at[0] + m.scale * m.armY[0], m.at[1] + m.scale * m.armY[1], m.at[2] + m.scale * m.armY[2]};
    if (!Project(canvas, m.at, &cx, &cy) || !Project(canvas, alongX, &ax, &ay) || !Project(canvas, alongY, &bx, &by)) return;
    float const w = canvas->ClipX, h = canvas->ClipY;
    if (cx < -w || cx > 2 * w || cy < -h || cy > 2 * h) return;
    auto direction = [](float x, float y, float fx, float fy, float* ux, float* uy) {
        float const n = std::sqrt(x * x + y * y);
        if (n < 0.01f) return void((*ux = fx, *uy = fy));
        *ux = x / n, *uy = y / n;
    };
    float ux = 1, uy = 0, vx = 0, vy = 1;
    direction(ax - cx, ay - cy, 1, 0, &ux, &uy);
    direction(bx - cx, by - cy, 0, 1, &vx, &vy);
    Rgb const c = Of(m.rgb);
    float const arm = std::round(h * 0.08f), gap = std::round(h * 0.014f), ring = std::round(h * 0.011f);
    for (float s : {1.0f, -1.0f}) {
        WideLine(canvas, cx + s * gap * ux, cy + s * gap * uy, cx + s * arm * ux, cy + s * arm * uy, c);
        WideLine(canvas, cx + s * gap * vx, cy + s * gap * vy, cx + s * arm * vx, cy + s * arm * vy, c);
    }
    constexpr int kSides = 12;
    for (int i = 0; i < kSides; ++i) {
        float const a0 = 6.2831853f * i / kSides, a1 = 6.2831853f * (i + 1) / kSides;
        Line(canvas, cx + ring * std::cos(a0), cy + ring * std::sin(a0), cx + ring * std::cos(a1), cy + ring * std::sin(a1), c);
        Line(canvas, cx + (ring + 1) * std::cos(a0), cy + (ring + 1) * std::sin(a0), cx + (ring + 1) * std::cos(a1), cy + (ring + 1) * std::sin(a1), c);
    }
    pointing::NoteCrosshairDrawn(channel, cx, cy, w, h);
}

void Pointers(UCanvas* canvas, float ox, float oy) {
    float x = 0, y = 0;
    uint32_t rgb = 0;
    for (int c = 0; c < pointing::kChannels; ++c)
        if (pointing::DrawPlace(c, canvas->ClipX, canvas->ClipY, &x, &y, &rgb) && FindCanvasFunctions(canvas)) Pointer(canvas, x - ox, y - oy, rgb);
    if (pointing::HackDrawPlace(canvas->ClipX, canvas->ClipY, &x, &y, &rgb) && FindCanvasFunctions(canvas)) Pointer(canvas, x - ox, y - oy, rgb);
}

}

float FrameRate() {
    LARGE_INTEGER now, freq;
    QueryPerformanceCounter(&now);
    QueryPerformanceFrequency(&freq);
    bool drawing = g_frames.last && (now.QuadPart - g_frames.last) * 1000.0 / static_cast<double>(freq.QuadPart) < 1000;
    return g_frames.measured && drawing ? static_cast<float>(g_frames.fps) : 0.0f;
}

void FrameStart() {
    if (!g_stats) {
        g_box.lines.clear(), g_box.haveSync = false, g_box.partnerRates.clear();
        return;
    }
    g_box.lines = net::StatusLines();
    g_box.haveSync = false;
    std::string sync;
    if (!g_box.lines.empty() && net::SyncLine(&sync, g_box.syncColor)) g_box.lines.insert(g_box.lines.begin() + 1, sync), g_box.haveSync = true;
    g_box.partnerRates = net::PartnerFrameRates();
}

void Command(std::string const& arg) {
    if (arg == "limit" || arg.rfind("limit ", 0) == 0) {
        unsigned cap = 0;
        int used = 0;
        if (arg == "limit off") cap = 0, used = static_cast<int>(arg.size());
        else if (sscanf(arg.c_str(), "limit %u %n", &cap, &used) < 1 || !used || static_cast<size_t>(used) >= arg.size())
            return Log("usage: overlay limit <cap frames/s, 0: every frame> <what limits> | overlay limit off");
        std::string text = arg.substr(used);
        if (text != g_limit.text || cap != g_limit.cap) Log("overlay: frame limit by us: %s (cap %u)", text.empty() ? "none" : text.c_str(), cap);
        g_limit.cap = cap, g_limit.text = text, g_limit.at = GetTickCount64();
        return;
    }
    if (arg == "on" || arg == "off") g_stats = arg == "on";
    Log("overlay: stats %s", g_stats ? "on" : "off");
}

UFunction* g_consoleCommand = nullptr;

bool Install() {
    UObject* f = EngineFindObject("Engine.Console.ConsoleCommand");
    if (!f || !f->IsA(UFunction::StaticClass())) return Log("overlay: WARNING Engine.Console.ConsoleCommand not found: no console switch for the stats box"), false;
    g_consoleCommand = static_cast<UFunction*>(f);
    return true;
}

bool ScriptOverride(UObject*, FFrame* stack, void*) {
    if (!g_consoleCommand || !stack || stack->Node != g_consoleCommand || !stack->Locals) return false;
    FString const& command = reinterpret_cast<UConsole_execConsoleCommand_Parms*>(stack->Locals)->Command;
    std::wstring line(command.Length() ? std::wstring_view(*command, command.Length()) : std::wstring_view());
    while (!line.empty() && (line.back() == L' ' || line.back() == L'\0')) line.pop_back();
    while (!line.empty() && line.front() == L' ') line.erase(line.begin());
    if (_wcsicmp(line.c_str(), L"mecoop stats") != 0) return false;
    g_stats = !g_stats;
    Log("overlay: stats %s (the console's mecoop stats)", g_stats ? "on" : "off");
    return true;
}

void OnProcessEvent(UObject* self, UFunction* function) {
    if (!self || !self->Class) return;
    if (self->Class != g_hudClass) {
        if (!self->IsA(AHUD::StaticClass())) return;
        g_hudClass = self->Class;
        g_postRender = FindFunction(self, L"PostRender");
    }
    if (function != g_postRender) return;
    UCanvas* canvas = static_cast<AHUD*>(self)->Canvas;
    if (!canvas) return;
    FrameTick();
    if (::notice::UiHidden()) return;
    if (g_stats && !pointing::SharedScreenUp()) Stats(canvas);
    float ox = 0, oy = 0;
    pointing::CanvasOrigin(canvas->ClipX, canvas->ClipY, &ox, &oy);
    if (mirror::Following() || mirror::Leading()) {
        float x = 0, y = 0;
        uint32_t rgb = 0;
        for (unsigned i = 0; i < 3; ++i)
            if (pointing::CreationDrawPlace(i, canvas->ClipX, canvas->ClipY, &x, &y, &rgb) && FindCanvasFunctions(canvas)) Pointer(canvas, x - ox, y - oy, rgb);
        return;
    }
    for (int c = 0; c < pointing::kChannels; ++c) PartnerCrosshair(canvas, c);
    Pointers(canvas, ox, oy);
}

}
