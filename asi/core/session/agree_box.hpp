// Copyright © 2026 Konstantin Köppe and Dominik König (Mellow Fellows) and contributors (see CONTRIBUTORS)
// SPDX-License-Identifier: LicenseRef-MellowFellows-Noncommercial-1.0
// See LICENSE.md.
#pragma once

#include <cstdint>
#include <span>
#include <string>
#include <vector>

#include "core/session/agree_wire.hpp"

class UBioSFPanel;
namespace boxlook {
struct Look;
}

namespace agree {

constexpr uint8_t kBoxA = static_cast<uint8_t>(mecoop::proto::AgreeBoxPick::A), kBoxB = static_cast<uint8_t>(mecoop::proto::AgreeBoxPick::B);

struct BoxSource {
    mecoop::proto::AgreeBoxKind kind;
    bool (*host)(mecoop::proto::AgreeBox*, UBioSFPanel**, mecoop::proto::AgreeBoxRule*);
    bool (*client)(mecoop::proto::AgreeBox*, UBioSFPanel**, mecoop::proto::AgreeBoxRule*);
    char const* name;
    void (*waiting)(std::vector<UBioSFPanel*>*) = nullptr;
    void (*catchPanel)(UBioSFPanel*) = nullptr;
    void (*presses)(UBioSFPanel*, std::vector<uint8_t>*) = nullptr;
    bool (*commit)(UBioSFPanel*, uint8_t) = nullptr;
    void (*look)(boxlook::Look const&) = nullptr;
    bool pointer = true;
    bool keepsPick = false;
    char const* (*pressSound)(uint8_t) = nullptr;
    void (*follow)(mecoop::proto::AgreeBox const&, mecoop::proto::AgreeEvent) = nullptr;
    mecoop::proto::AgreePlace (*openedAt)(bool host) = nullptr;
    bool (*copyOtherRule)(mecoop::proto::AgreeBox const& key, mecoop::proto::AgreeBoxRule hostRule, char const** ours) = nullptr;
    bool alwaysPick = false;
};

namespace boxes {
std::span<BoxSource const> Sources();
void Catch(UBioSFPanel* panel);
void EndCatch(UBioSFPanel* panel, char const* why);
void Presses(UBioSFPanel* panel, char const* name, std::vector<uint8_t>* picks);
bool Press(UBioSFPanel* panel, uint8_t button);
}

void OnHostBoxAnswer(mecoop::proto::AgreeBox const& key, bool a);
void BoxMissing(mecoop::proto::AgreeBox const& key, char const* why);
void StoryBoxMissing(mecoop::proto::AgreeBoxKind kind, uint8_t world, uint32_t pass, char const* why);
UBioSFPanel* HostBoxPanel();
bool BoxNotice(std::wstring* heading, std::wstring* line, char const** icon);

}
