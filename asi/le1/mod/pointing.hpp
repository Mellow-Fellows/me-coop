// Copyright © 2026 Konstantin Köppe and Dominik König (Mellow Fellows) and contributors (see CONTRIBUTORS)
// SPDX-License-Identifier: LicenseRef-MellowFellows-Noncommercial-1.0
// See LICENSE.md.
#pragma once

#include <cstdint>
#include <string>

#include "wheellook.hpp"

class UBioSFPanel;

namespace mecoop::proto {
struct Pointing;
struct ClientPointer;
}

namespace pointing {

constexpr int kChannels = 2;

bool HostDue(uint32_t conversationRun, bool partner, mecoop::proto::Pointing* out);
void OnHost(mecoop::proto::Pointing const& m);
unsigned PicturesTaken();
bool ClientDue(bool partner, mecoop::proto::ClientPointer* out);
void OnPartner(int slot, mecoop::proto::ClientPointer const& m);
void PlayerGone(int slot);
bool PartnerWheel(int slot, wheellook::Arrow* arrow);
bool OtherPlayerWheel(wheellook::Arrow* arrow, uint32_t* rgb);

void CanvasOrigin(float clipX, float clipY, float* x, float* y);

uint32_t HostMapOpening();
struct CrosshairMark {
    float at[3] = {};
    float armX[3] = {1, 0, 0}, armY[3] = {0, 1, 0};
    float scale = 1;
    uint32_t rgb = 0;
};
bool PartnerCrosshair(int channel, CrosshairMark* out);
void NoteCrosshairDrawn(int channel, float x, float y, float clipX, float clipY);
void FrameStart();
bool SharedScreenUp();
bool SharedPanel(UBioSFPanel const* panel);
bool DrawPlace(int channel, float clipX, float clipY, float* x, float* y, uint32_t* rgb);
bool OwnPointerOver(UBioSFPanel* panel, float* stageX, float* stageY, int* pixelX, int* pixelY);
bool HackDrawPlace(float clipX, float clipY, float* x, float* y, uint32_t* rgb);

bool CreationDrawPlace(unsigned i, float clipX, float clipY, float* x, float* y, uint32_t* rgb);

void Command(std::string const& arg);

}
