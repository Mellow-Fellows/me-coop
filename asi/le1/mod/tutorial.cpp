// Copyright © 2026 Konstantin Köppe and Dominik König (Mellow Fellows) and contributors (see CONTRIBUTORS)
// SPDX-License-Identifier: LicenseRef-MellowFellows-Noncommercial-1.0
// See LICENSE.md.
#include "tutorial.hpp"

#include <cstdint>
#include <string>

#include "core/base/log.hpp"
#include "profileread.hpp"

using namespace mecoop;

namespace tutorial {

namespace {

void On(int32_t answer) {
    char const* const text = answer ? "on" : "off";
    if (profileread::TutorialGateOn() && profileread::TutorialGateAnswer() == answer) return Log("tutorial: test: the gate's knob answers %s already", text);
    if (!profileread::TutorialGate(true, answer)) return Log("tutorial: WARNING the gate's knob not turned on (the profile's GetOption slot not wrapped)");
    Log("tutorial: test: the gate's knob on: ShowTutorial's read of option 4 answers %s here, the profile's option itself untouched", text);
}

void Off(char const* why) {
    if (!profileread::TutorialGateOn()) return;
    profileread::TutorialGate(false);
    Log("tutorial: test: the gate's knob off (%s): %u reads answered", why, profileread::TutorialGateAnswers());
}

}

void Command(std::string const& arg) {
    if (arg == "test gate on") return On(1);
    if (arg == "test gate deny") return On(0);
    if (arg == "test gate off") {
        if (!profileread::TutorialGateOn()) return Log("tutorial: test: the gate's knob is off already (the slot %s)", profileread::SlotText());
        return Off("its command");
    }
    if (!arg.empty() && arg != "status") return Log("usage: tutorial [status] | tutorial test gate on|deny|off");
    Log("tutorial: status gate=%s slot=%s answered=%u", !profileread::TutorialGateOn() ? "off" : profileread::TutorialGateAnswer() ? "on" : "deny", profileread::SlotText(),
        profileread::TutorialGateAnswers());
}

void Uninstall() {
    Off("the module's unload");
}

}
