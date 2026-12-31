// Copyright © 2026 Konstantin Köppe and Dominik König (Mellow Fellows) and contributors (see CONTRIBUTORS)
// SPDX-License-Identifier: LicenseRef-MellowFellows-Noncommercial-1.0
// See LICENSE.md.
#pragma once

#include <cstdint>
#include <string>

#include "core/ui/gfx.hpp"
#include "core/ui/place.hpp"
#include "core/ui/pointer_glide.hpp"

class UBioSFPanel;
class UCanvas;
class UFunction;
class UObject;

namespace pointers {

struct Game {
    uintptr_t arrowIdRva = 0, instanceRva = 0;
    UFunction* (*findFunction)(UObject* object, wchar_t const* name) = nullptr;
    void (*processEvent)(UObject* object, UFunction* function, void* parms) = nullptr;
};
void SetGame(Game const& game);
Game const& TheGame();
bool Ready();

constexpr uint32_t kShepardRgb = 0xFFD778, kPlayer2Rgb = 0x6EE66E, kPlayer3Rgb = 0x78C3FF;
constexpr uint32_t Rgb(int slot) { return slot == 0 ? kShepardRgb : slot == 2 ? kPlayer3Rgb : kPlayer2Rgb; }

struct MoviePlace {
    flash::StageTransform t{};
    flash::MovieViewport v{};
    bool Valid() const { return t.Valid() && v.Valid(); }
    float PixelX(float stage) const { return t.PixelX(stage) + static_cast<float>(v.left); }
    float PixelY(float stage) const { return t.PixelY(stage) + static_cast<float>(v.top); }
};
MoviePlace PlaceOf(UBioSFPanel* panel);

struct Pointer {
    std::string panel;
    bool shown = false;
    place::Place where;
};

struct Drawn {
    bool draw = false;
    float x = 0, y = 0;
    float stage[2] = {};
    MoviePlace place{};
    place::Place where;
    Glide glide;
    std::string panel;
    bool showing = false;
    unsigned frames = 0;
    bool badPlaceLogged = false;
    float clipX = 0, clipY = 0;
};

bool OwnOver(UBioSFPanel* panel, place::Place* where, int* pixelX, int* pixelY);
bool Over(Drawn* d, char const* whose, UBioSFPanel* panel, Pointer const& p, char const* gone, char const* hides);
void EndDrawn(Drawn* d, char const* whose, char const* why);
bool UnderBox(char const* panel);
constexpr char const* kUnderBox = "a box covers that screen here";
bool Place(Drawn* d, char const* whose, Pointer const& p, float clipX, float clipY, float* x, float* y);
void ReadView();
float ViewW();
float ViewH();
void CanvasOrigin(float clipX, float clipY, float* x, float* y);
void Draw(UCanvas* canvas, float x, float y, uint32_t rgb);

}
