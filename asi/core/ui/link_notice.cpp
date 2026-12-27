// Copyright © 2026 Konstantin Köppe and Dominik König (Mellow Fellows) and contributors (see CONTRIBUTORS)
// SPDX-License-Identifier: LicenseRef-MellowFellows-Noncommercial-1.0
// See LICENSE.md.
#include "core/ui/link_notice.hpp"

#include <windows.h>

#include <array>
#include <string>

#include "core/session/names.hpp"
#include "core/session/players.hpp"
#include "core/session/silence.hpp"
#include "core/ui/text.hpp"

namespace notice {

namespace {

using mecoop::session::kSlots;
namespace link = mecoop::link;
namespace silence = mecoop::silence;

constexpr double kLossyPercent = 5;
constexpr unsigned kSlowMs = 200;
constexpr double kSettleMs = 5000, kGuardMs = 3000;

struct LinkNotice {
    link::Conn conn = nullptr;
    double sinceMs = 0;
    double badSinceMs = 0, fineSinceMs = 0;
    bool shown = false;
    std::wstring heading, line, hint;
    char const* icon = "link";
    int kind = 0;
    bool named = false;
};
std::array<LinkNotice, kSlots> g_links;
int g_shownSlot = 0;

double NowMs() {
    return static_cast<double>(GetTickCount64());
}

bool Tick(LinkFacts const& f, bool hosting, bool named, LinkNotice& n, Words* words) {
    if (!f.conn || !link::Connected(f.conn)) return n = {}, false;
    double const now = NowMs();
    if (f.conn != n.conn) n = {}, n.conn = f.conn, n.sinceMs = now;
    if (f.settling) n.sinceMs = now;
    bool const settled = now - n.sinceMs >= kSettleMs;
    bool const slow = settled && f.pingMs > kSlowMs, lossy = settled && f.loss >= kLossyPercent;
    bool const stalled = silence::Of(f.slot).held;
    bool const bad = stalled || f.silent || slow || lossy || f.apart;
    if (bad) {
        n.fineSinceMs = 0;
        if (!n.badSinceMs) n.badSinceMs = now;
        int const kind = stalled ? 4 : f.silent ? 1 : slow || lossy ? 2 : f.resyncWaitsForLoad ? 5 : 3;
        if (n.kind == 4 && kind != 4) n.shown = false, n.badSinceMs = now, n.kind = 0;
        if (kind != n.kind || !n.shown || n.line.empty() || named != n.named) {
            n.kind = kind, n.named = named;
            if (stalled) {
                n.heading = text::W(text::Id::PlayerNotResponding, {f.who});
                n.line = text::W(hosting ? text::Id::DroppingThemIn : text::Id::SessionEndsIn);
                n.hint.clear(), n.icon = "signaloff";
            } else if (f.silent) {
                n.heading = text::W(text::Id::PlayerNotResponding, {f.who});
                n.line = text::W(text::Id::SessionEndsIfNoAnswer);
                n.hint.clear(), n.icon = "signaloff";
            } else if (slow || lossy) {
                n.heading = named ? text::W(text::Id::PlayerUnstableConnection, {f.who}) : text::W(text::Id::UnstableConnection);
                n.line = text::W(text::Id::MovementsMayLag);
                n.hint = text::W(text::Id::PingMs, {std::to_wstring((f.pingMs + 5) / 10 * 10)});
                if (lossy) n.hint += L" \u00b7 " + text::W(text::Id::PercentLost, {std::to_wstring(static_cast<int>(f.loss + 0.5))});
                n.icon = "link";
            } else if (kind == 5) {
                n.heading = named ? text::W(text::Id::PlayerOutOfSync, {f.who}) : text::W(text::Id::OutOfSync);
                n.line = hosting ? text::W(text::Id::ResyncOnYourLoad) : text::W(text::Id::ResyncOnPlayerLoad, {names::Host()});
                n.hint = text::W(text::Id::NoSaveHint);
                n.icon = "warn";
            } else {
                n.heading = named ? text::W(text::Id::PlayerOutOfSync, {f.who}) : text::W(text::Id::OutOfSync);
                n.line = text::W(text::Id::ResyncWhenSavePossible);
                n.hint = text::W(text::Id::KeepPlaying);
                n.icon = "warn";
            }
        }
        if (f.silent || kind == 3 || kind == 4 || kind == 5 || now - n.badSinceMs >= kGuardMs) n.shown = true;
    } else {
        n.badSinceMs = 0;
        if (!n.fineSinceMs) n.fineSinceMs = now;
        if (n.kind == 3 || n.kind == 4 || n.kind == 5 || now - n.fineSinceMs >= kGuardMs) n.shown = false;
    }
    if (!n.shown) return false;
    *words = {.heading = n.heading, .icon = n.icon, .line = n.line, .hint = n.hint, .centre = n.kind == 1 || n.kind == 4,
              .countdownUntilMs = n.kind == 4 ? static_cast<double>(silence::Of(f.slot).deadlineTickMs) : 0};
    return true;
}

}

bool LinkWords(bool hosting, std::span<LinkFacts const> links, Words* words) {
    std::array<Words, kSlots> each;
    std::array<bool, kSlots> shown{}, there{};
    for (LinkFacts const& f : links) {
        size_t const at = static_cast<size_t>(f.slot - 1);
        there[at] = true;
        shown[at] = Tick(f, hosting, hosting && links.size() > 1, g_links[at], &each[at]);
    }
    for (size_t at = 0; at < g_links.size(); ++at)
        if (!there[at]) g_links[at] = {};
    int pick = 0;
    for (LinkFacts const& f : links)
        if (!pick && shown[static_cast<size_t>(f.slot - 1)] && each[static_cast<size_t>(f.slot - 1)].centre) pick = f.slot;
    if (!pick && g_shownSlot && shown[static_cast<size_t>(g_shownSlot - 1)]) pick = g_shownSlot;
    for (LinkFacts const& f : links)
        if (!pick && shown[static_cast<size_t>(f.slot - 1)]) pick = f.slot;
    g_shownSlot = pick;
    if (!pick) return false;
    *words = std::move(each[static_cast<size_t>(pick - 1)]);
    return true;
}

}
