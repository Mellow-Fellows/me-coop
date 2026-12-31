// Copyright © 2026 Konstantin Köppe and Dominik König (Mellow Fellows) and contributors (see CONTRIBUTORS)
// SPDX-License-Identifier: LicenseRef-MellowFellows-Noncommercial-1.0
// See LICENSE.md.
#include "core/session/loading.hpp"

#include <chrono>

#include "core/base/log.hpp"
#include "core/net/signs.hpp"

namespace mecoop::loading {
namespace {

Rule g_rule;

double NowMs() {
    return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now().time_since_epoch()).count();
}

void Ended(char const* why) {
    Log("loading: off, %s", why);
    signs::SetLoading(false);
}

}

void Entry(bool counts) {
    bool const was = g_rule.on();
    g_rule.Entry(counts);
    if (counts) Log("loading: on%s", was ? " again" : ""), signs::SetLoading(true);
    else if (was) Ended("a load to the main menu or without a session");
}

void Return(bool loaded) {
    if (g_rule.Return(loaded)) Ended("the map load failed");
}

void Frame(bool past) {
    if (g_rule.Frame(NowMs(), past)) Ended("the game plays");
}

void Off(char const* why) {
    if (g_rule.Off()) Ended(why);
}

}
