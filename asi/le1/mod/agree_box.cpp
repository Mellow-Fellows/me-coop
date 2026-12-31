// Copyright © 2026 Konstantin Köppe and Dominik König (Mellow Fellows) and contributors (see CONTRIBUTORS)
// SPDX-License-Identifier: LicenseRef-MellowFellows-Noncommercial-1.0
// See LICENSE.md.
#include "agree.hpp"
#include "core/session/agree_box.hpp"
#include "core/session/agree_inner.hpp"

#include <vector>

#include "LESDK/Headers.hpp"
#include "areamap.hpp"
#include "core/base/log.hpp"
#include "core/ui/biosf.hpp"
#include "galaxy.hpp"
#include "kismetbox.hpp"
#include "mirror.hpp"
#include "msgbox.hpp"
#include "partyselect.hpp"
#include "specialization.hpp"
#include "tutorialbox.hpp"
#include "uilock.hpp"

using namespace mecoop;

namespace agree {

namespace {

uilock::Catch const kBoxCatch{{"ABtn", "BBtn"}, {65, 66}};

BoxSource const kBoxSources[] = {
    {.kind = proto::AgreeBoxKind::PartyConfirm, .host = &partyselect::HostConfirmBox, .client = &partyselect::ClientConfirmBox, .name = "the squad screen's confirm box"},
    {.kind = proto::AgreeBoxKind::MapConfirm, .host = &galaxy::HostConfirmBox, .client = &galaxy::ClientConfirmBox, .name = "the galaxy map's jump confirm box"},
    {.kind = proto::AgreeBoxKind::StoryBox, .host = &kismetbox::HostReadyBox, .client = &kismetbox::ClientReadyBox, .name = "the story box",
     .waiting = &kismetbox::HostReadyWaiting, .openedAt = [](bool host) { return host ? kismetbox::HostOpenedAt() : kismetbox::ClientOpenedAt(); },
     .copyOtherRule = &kismetbox::ClientCopyOtherRule},
    {.kind = proto::AgreeBoxKind::AreaMapReturn, .host = &areamap::HostReturnBox, .client = &areamap::ClientReturnBox, .name = "the area map's Return to the Normandy box"},
    {.kind = proto::AgreeBoxKind::Specialization, .host = &specialization::HostBox, .client = &specialization::ClientBox, .name = "the specialization screen",
     .catchPanel = &specialization::CatchPanel, .presses = &specialization::Presses, .commit = &specialization::Commit, .look = &specialization::Look,
     .pointer = false, .keepsPick = true, .pressSound = &specialization::PressSound, .alwaysPick = true},
    {.kind = proto::AgreeBoxKind::CareerStart, .host = &mirror::HostStartBox, .client = &mirror::ClientStartBox, .name = "the new career's start box",
     .commit = &mirror::CommitStartBox, .pointer = false, .follow = &mirror::FollowStartBox},
    {.kind = proto::AgreeBoxKind::ScreenTutorial, .host = &tutorialbox::HostBox, .client = &tutorialbox::ClientBox, .name = "the first-open tutorial's box"},
};

static_assert(kBoxA == msgbox::kA && kBoxB == msgbox::kB);

}

uilock::Catch const& BoxCatch() {
    return kBoxCatch;
}

namespace boxes {

std::span<BoxSource const> Sources() {
    return kBoxSources;
}

void Catch(UBioSFPanel* panel) {
    uilock::CatchOwn(panel, kBoxCatch);
}

void EndCatch(UBioSFPanel* panel, char const* why) {
    uilock::EndCatch(panel, why);
}

void Presses(UBioSFPanel* panel, char const* name, std::vector<uint8_t>* out) {
    for (uilock::Kept const& k : uilock::ResolveHeld(panel)) {
        uint8_t const pick = k.element == "ABtn" || k.key == 65 ? msgbox::kA : k.element == "BBtn" || k.key == 66 ? msgbox::kB : 0;
        if (!pick) continue;
        if (k.repeat) {
            if (g_lines++ < 300) Log("agree: our key %u on %s again with no key up since: a repeat, no press (a held key is one press)", k.key, name);
            continue;
        }
        out->push_back(pick);
    }
}

bool Press(UBioSFPanel* panel, uint8_t button) {
    bool const a = button == msgbox::kA;
    flash::Movie const movie = flash::Movie::Of(panel);
    if (!movie || !movie.Bool(a ? "_root.bAIsValidInput" : "_root.bBIsValidInput")) return false;
    flash::Value result;
    return movie.Invoke(a ? "aOnPress" : "bOnPress", &result);
}

}
}
