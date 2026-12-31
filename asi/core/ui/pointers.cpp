// Copyright © 2026 Konstantin Köppe and Dominik König (Mellow Fellows) and contributors (see CONTRIBUTORS)
// SPDX-License-Identifier: LicenseRef-MellowFellows-Noncommercial-1.0
// See LICENSE.md.
#include "core/ui/pointers.hpp"

#include <windows.h>

#include <chrono>
#include <cmath>
#include <cstring>
#include <string>
#include <utility>

#include "LESDK/Headers.hpp"
#include "core/base/log.hpp"
#include "core/ui/biosf.hpp"
#include "core/ui/menu_stream.hpp"
#include "core/ui/pointerimage.hpp"

namespace pointers {

namespace {

Game g_game;
bool g_canvasNoted = false;
float g_viewW = 0, g_viewH = 0;
UClass* g_viewportClass = nullptr;
UFunction* g_getViewportSize = nullptr;
UClass* g_canvasClass = nullptr;
UFunction* g_drawTile = nullptr;

}

void SetGame(Game const& game) { g_game = game; }
Game const& TheGame() { return g_game; }
bool Ready() {
    if (g_game.arrowIdRva && g_game.instanceRva && g_game.findFunction && g_game.processEvent) return true;
    mecoop::Log("pointing: ERROR a part of the game's side isn't set (pointers::SetGame)");
    return false;
}

void ReadView() {
    UEngine* engine = GEngine ? *GEngine : nullptr;
    UGameViewportClient* client = engine ? engine->GameViewport : nullptr;
    if (!client) return;
    if (client->Class != g_viewportClass) g_viewportClass = client->Class, g_getViewportSize = g_game.findFunction(client, L"GetViewportSize");
    if (!g_getViewportSize) return;
    UGameViewportClient_execGetViewportSize_Parms size{};
    g_game.processEvent(client, g_getViewportSize, &size);
    g_viewW = size.out_ViewportSize.X, g_viewH = size.out_ViewportSize.Y;
}
float ViewW() { return g_viewW; }
float ViewH() { return g_viewH; }

MoviePlace PlaceOf(UBioSFPanel* panel) {
    flash::Movie const movie = flash::Movie::Of(panel);
    return {movie.Transform(), movie.Viewport()};
}

bool OwnOver(UBioSFPanel* panel, place::Place* where, int* pixelX, int* pixelY) {
    if (!panel || !panel->IsVisible || !panel->bMouseVisible) return false;
    MoviePlace const m = PlaceOf(panel);
    int mx = 0, my = 0;
    if (!m.Valid() || !flash::ViewMouse(&mx, &my)) return false;
    int const px = mx - m.v.left, py = my - m.v.top;
    if (px < 0 || py < 0 || px >= m.v.width || py >= m.v.height) return false;
    *pixelX = mx, *pixelY = my;
    float const stage[2] = {m.t.StageX(static_cast<float>(px)), m.t.StageY(static_cast<float>(py))};
    *where = place::Of(flash::Movie::Of(panel).Raw(), stage);
    return true;
}

void EndDrawn(Drawn* d, char const* whose, char const* why) {
    if (d->showing) mecoop::Log("pointing: %s pointer no longer shows over our %s (%s; drawn in %u frames)", whose, d->panel.c_str(), why, d->frames);
    d->showing = false, d->frames = 0;
}

bool UnderBox(char const* panel) {
    return _stricmp(panel, flash::kBoxPanel) != 0 && flash::BoxHasInput();
}

bool Over(Drawn* d, char const* whose, UBioSFPanel* panel, Pointer const& p, char const* gone, char const* hides) {
    if (!panel || !flash::IsOpen(panel)) return EndDrawn(d, whose, gone), false;
    if (!p.shown) return EndDrawn(d, whose, hides), false;
    if (!panel->IsVisible) return EndDrawn(d, whose, "its panel is hidden here"), false;
    MoviePlace const m = PlaceOf(panel);
    if (!m.Valid()) {
        if (!d->badPlaceLogged)
            d->badPlaceLogged = true,
            mecoop::Log("pointing: WARNING our %s's movie has no stage transform or viewport (scale %.5f %.5f, viewport %d x %d): %s pointer isn't drawn",
                p.panel.c_str(), m.t.sx, m.t.sy, m.v.width, m.v.height, whose);
        return EndDrawn(d, whose, "no stage transform or viewport"), false;
    }
    if (d->showing && d->panel != p.panel) EndDrawn(d, whose, "another panel");
    place::Here(flash::Movie::Of(panel).Raw(), p.where, menustream::Pressed(), d->stage);
    double const now = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now().time_since_epoch()).count();
    d->glide.Step(!d->showing, std::exchange(d->where, p.where) != p.where, m.PixelX(d->stage[0]), m.PixelY(d->stage[1]), now);
    d->draw = true, d->x = d->glide.x, d->y = d->glide.y, d->place = m, d->panel = p.panel;
    return true;
}

bool Place(Drawn* d, char const* whose, Pointer const& p, float clipX, float clipY, float* x, float* y) {
    if (!d->draw) return false;
    d->clipX = clipX, d->clipY = clipY;
    if (!d->showing) {
        MoviePlace const& m = d->place;
        mecoop::Log("pointing: %s pointer shows over our %s at stage %.1f %.1f%s%s: our pixel %.1f %.1f (canvas %.0f x %.0f, the movie's transform %.5f %.5f "
            "%.2f %.2f, its viewport %d %d %d x %d)",
            whose, d->panel.c_str(), d->stage[0], d->stage[1], p.where.clip.empty() ? "" : " on ", p.where.clip.c_str(), d->x, d->y, clipX, clipY, m.t.sx, m.t.sy, m.t.ox, m.t.oy, m.v.left, m.v.top, m.v.width,
            m.v.height);
        d->showing = true, d->frames = 0;
    }
    ++d->frames;
    *x = d->x, *y = d->y;
    return true;
}

void CanvasOrigin(float clipX, float clipY, float* x, float* y) {
    float const viewW = g_viewW, viewH = g_viewH;
    *x = viewW > clipX ? (viewW - clipX) / 2 : 0, *y = viewH > clipY ? (viewH - clipY) / 2 : 0;
    if ((*x || *y) && !g_canvasNoted)
        g_canvasNoted = true, mecoop::Log("pointing: our canvas %.0f x %.0f is the view's centre (%.0f x %.0f): our draws placed in the view's pixels go %.0f, %.0f less", clipX, clipY,
                                  viewW, viewH, *x, *y);
}

void Draw(UCanvas* canvas, float x, float y, uint32_t rgb) {
    if (canvas->Class != g_canvasClass) g_canvasClass = canvas->Class, g_drawTile = g_game.findFunction(canvas, L"DrawTile");
    if (!g_drawTile) return;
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
        g_game.processEvent(canvas, g_drawTile, &tile);
    }
    QueryPerformanceCounter(&t1);
    QueryPerformanceFrequency(&freq);
    pointerimage::NoteDraw(static_cast<double>(t1.QuadPart - t0.QuadPart) * 1e6 / static_cast<double>(freq.QuadPart), im->rects.size());
}

}
