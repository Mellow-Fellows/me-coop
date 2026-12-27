// Copyright © 2026 Konstantin Köppe and Dominik König (Mellow Fellows) and contributors (see CONTRIBUTORS)
// SPDX-License-Identifier: LicenseRef-MellowFellows-Noncommercial-1.0
// See LICENSE.md.
#include "partnerstatus.hpp"

#include <windows.h>

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <string>

#include "LESDK/Headers.hpp"
#include "core/base/log.hpp"
#include "core/session/names.hpp"
#include "common/protocol.hpp"
#include "core/ui/biosf.hpp"
#include "hud_slots.hpp"
#include "menu_lock.hpp"
#include "core/ui/moviedraw.hpp"
#include "net.hpp"
#include "core/ui/wheellook.hpp"
#include "text.hpp"

using namespace mecoop;

namespace partnerstatus {
namespace {

constexpr char const* kSlots[3] = {nullptr, "_root.TeamBG.squadMC2", "_root.TeamBG.squadMC3"};
constexpr char kClip[] = "mecoopPartnerStatus";
constexpr int kClipDepth = 1000;
constexpr char kToken[] = "_root.mecoopPartnerStatusToken";
constexpr char kFormat[] = "_root.mecoopPartnerStatusFormat";
constexpr char kTemp[] = "_root.mecoopPartnerStatusTemp";
double const g_token = static_cast<double>(GetTickCount64() % 1000000000ull) + 1;
constexpr char kGameStatus[] = "_root.targetMC.healthFlash.healthMode.statusText";

constexpr double kAnchorX = 84, kAnchorY = 69;
constexpr double kRotation = 2.5;
constexpr double kSize = 11, kSpacing = 1.6;
constexpr double kBackdropMinW = 140, kBackdropH = 28, kBackdropInner = 16, kBackdropTop = -6, kBackdropPad = 60, kBackdropAlpha = 55, kBackdropDrawn = 100;
constexpr int kIdleAlpha = 55;
constexpr unsigned kDotStepMs = 300;

struct Line {
    bool made = false;
    bool failed = false;
    int who = -1;
    std::string base;
    std::string text;
    uint32_t rgb = 0;
    int alpha = 100;
};
struct State {
    void* movie = nullptr;
    bool formatMissing = false;
    Line lines[3];
} g_state;

struct Want {
    int who = -1;
    proto::PartnerActivity activity = proto::PartnerActivity::None;
    std::wstring name;
    uint32_t rgb = 0;
};

std::string g_testWord;
ULONGLONG g_churnUntil = 0;
unsigned g_churnMs = 50;
unsigned g_churned = 0;
bool g_churnOff = false;
unsigned g_lines = 0;

std::string ClipPath(int role) {
    return std::string(kSlots[role]) + "." + kClip;
}

void Remove(flash::Movie const& m, int role) {
    if (role < 1 || role > 2) return;
    std::string const clip = ClipPath(role);
    if (m.Defined(clip.c_str())) m.Invoke((clip + ".removeMovieClip").c_str(), nullptr);
}

void Backdrop(flash::Movie const& m, std::string const& bg) {
    double const x = 0, w = kBackdropDrawn;
    flash::Value colors, alphas, ratios, box;
    flash::Value c2[2] = {flash::Value(0.0), flash::Value(0.0)}, a2[2] = {flash::Value(kBackdropAlpha), flash::Value(0.0)},
                 r2[2] = {flash::Value(0.0), flash::Value(255.0)};
    m.CreateObject(&colors, "Array", c2, 2), m.CreateObject(&alphas, "Array", a2, 2), m.CreateObject(&ratios, "Array", r2, 2);
    m.CreateObject(&box, nullptr);
    if (colors.IsUndefined() || alphas.IsUndefined() || ratios.IsUndefined() || box.IsUndefined() || !m.Set(kTemp, box)) return;
    std::string const t = kTemp;
    m.Set((t + ".matrixType").c_str(), flash::Value("box"));
    m.Set((t + ".x").c_str(), flash::Value(x)), m.Set((t + ".y").c_str(), flash::Value(kBackdropTop));
    m.Set((t + ".w").c_str(), flash::Value(w)), m.Set((t + ".h").c_str(), flash::Value(kBackdropH)), m.Set((t + ".r").c_str(), flash::Value(0.0));
    flash::Value filled;
    m.Get(kTemp, &filled);
    flash::Value args[5] = {flash::Value("radial"), std::move(colors), std::move(alphas), std::move(ratios), std::move(filled)};
    m.Invoke((bg + ".beginGradientFill").c_str(), nullptr, args, 5);
    double const corners[5][2] = {{x, kBackdropTop}, {x + w, kBackdropTop}, {x + w, kBackdropTop + kBackdropH}, {x, kBackdropTop + kBackdropH}, {x, kBackdropTop}};
    for (int i = 0; i < 5; ++i) {
        flash::Value xy[2] = {flash::Value(corners[i][0]), flash::Value(corners[i][1])};
        m.Invoke((bg + (i ? ".lineTo" : ".moveTo")).c_str(), nullptr, xy, 2);
    }
    m.Invoke((bg + ".endFill").c_str(), nullptr);
    m.Set(kTemp, flash::Value());
}

bool Make(flash::Movie const& m, int role) {
    std::string const slot = kSlots[role];
    if (!m.Defined(slot.c_str())) return false;
    if (!m.Defined(kFormat)) {
        flash::Value format;
        if (!m.Defined(kGameStatus) || !m.Invoke((std::string(kGameStatus) + ".getTextFormat").c_str(), &format) || format.IsUndefined() ||
            !m.Set(kFormat, format)) {
            if (!g_state.formatMissing) g_state.formatMissing = true, Log("partner status: WARNING the HUD's status line's format not found: no line");
            return false;
        }
        std::string const f = kFormat;
        double const gameSize = m.Number((f + ".size").c_str(), -1);
        m.Set((f + ".size").c_str(), flash::Value(kSize));
        m.Set((f + ".letterSpacing").c_str(), flash::Value(kSpacing));
        m.Set((f + ".bold").c_str(), flash::Value(false));
        m.Set((f + ".italic").c_str(), flash::Value(false));
        m.Set((f + ".underline").c_str(), flash::Value(false));
        Log("partner status: the HUD's status line's format taken: font %s, size %.0f -> %.0f", m.Text((f + ".font").c_str()).c_str(), gameSize, kSize);
    }
    flash::Value args[2] = {flash::Value(kClip), flash::Value(kClipDepth)};
    m.Invoke((slot + ".createEmptyMovieClip").c_str(), nullptr, args, 2);
    std::string const clip = ClipPath(role);
    if (!m.Defined(clip.c_str())) return false;
    m.Set((clip + "._x").c_str(), flash::Value(kAnchorX)), m.Set((clip + "._y").c_str(), flash::Value(kAnchorY));
    if (role == 2) m.Set((clip + "._xscale").c_str(), flash::Value(-100.0));
    m.Set((clip + "._rotation").c_str(), flash::Value(kRotation));
    flash::Value bgArgs[2] = {flash::Value("bg"), flash::Value(1)};
    m.Invoke((clip + ".createEmptyMovieClip").c_str(), nullptr, bgArgs, 2);
    flash::Value fieldArgs[6] = {flash::Value("t"), flash::Value(2), flash::Value(role == 1 ? -100.0 : 0.0), flash::Value(0.0), flash::Value(100.0),
                                 flash::Value(20.0)};
    m.Invoke((clip + ".createTextField").c_str(), nullptr, fieldArgs, 6);
    std::string const field = clip + ".t";
    if (!m.Defined(field.c_str())) return false;
    m.Set((field + ".embedFonts").c_str(), flash::Value(true));
    m.Set((field + ".selectable").c_str(), flash::Value(false));
    m.Set((field + ".autoSize").c_str(), flash::Value(role == 1 ? "right" : "left"));
    flash::Value fieldValue;
    if (m.Get(field.c_str(), &fieldValue)) m.Invoke("_root.SetShadowed", nullptr, &fieldValue, 1);
    moviedraw::NoHit(m, clip);
    Backdrop(m, clip + ".bg");
    return true;
}

void Write(flash::Movie const& m, int role, std::string const& text, uint32_t rgb, int alpha) {
    std::string const field = ClipPath(role) + ".t";
    m.Set((std::string(kFormat) + ".color").c_str(), flash::Value(static_cast<double>(rgb)));
    flash::Value format;
    if (!m.Get(kFormat, &format)) return;
    m.Invoke((field + ".setNewTextFormat").c_str(), nullptr, &format, 1);
    m.Set((field + ".text").c_str(), flash::Value(text.c_str()));
    m.Invoke((field + ".setTextFormat").c_str(), nullptr, &format, 1);
    m.Set((ClipPath(role) + "._alpha").c_str(), flash::Value(alpha));
}

void Fit(flash::Movie const& m, int role, std::string const& widest, uint32_t rgb) {
    Write(m, role, widest, rgb, 100);
    double const w = std::max(kBackdropMinW, m.Number((ClipPath(role) + ".t.textWidth").c_str()) + kBackdropPad);
    std::string const bg = ClipPath(role) + ".bg";
    m.Set((bg + "._x").c_str(), flash::Value(role == 1 ? kBackdropInner - w : -kBackdropInner));
    m.Set((bg + "._xscale").c_str(), flash::Value(w / kBackdropDrawn * 100));
}

void Wants(Want (&w)[3]) {
    if (net::ClientInSession()) {
        if (!net::PlayingOurCompanion()) return;
        if (int const r = hud_slots::ShepardRole()) w[r] = {0, net::PartnerActivity(net::kFirstPlayer), names::Host(), wheellook::kShepardRgb};
        net::OtherPlayer o;
        if (net::OtherPlayerPlaying(&o))
            if (int const r = hud_slots::RoleOf(o.companion); r && w[r].who < 0) w[r] = {o.slot, o.activity, net::SlotName(o.slot), wheellook::PlayerRgb(o.slot)};
        return;
    }
    if (!net::HostWithPartner()) return;
    for (int slot = 1; slot <= 2; ++slot)
        if (int const r = hud_slots::RoleOf(net::PartnersCompanion(slot)); r && w[r].who < 0)
            w[r] = {slot, net::PartnerActivity(slot), net::SlotName(slot), wheellook::PlayerRgb(slot)};
}

void Say(Want const& want, std::string* base, std::string* text, int* alpha) {
    proto::PartnerActivity const a = want.activity;
    std::string const word = !g_testWord.empty() ? g_testWord : a == proto::PartnerActivity::Hacking ? text::U(text::GameId::StatusHacking)
                             : a == proto::PartnerActivity::Looting                ? text::U(text::GameId::StatusLooting)
                                                                                   : std::string();
    if (!word.empty()) {
        *base = word, *alpha = 100;
        *text = word + std::string((GetTickCount64() / kDotStepMs) % 4, '.');
        return;
    }
    *base = *text = names::Plain(names::Caps(want.name));
    *alpha = kIdleAlpha;
}

char const* SideText(int role) {
    return role == 1 ? "left" : "right";
}

char const* WhoText(int who) {
    return who == 0 ? "the host's" : who == 1 ? "player 2's" : who == 2 ? "player 3's" : "nobody's";
}

void Apply(flash::Movie const& m, int role, Want const& want) {
    Line& l = g_state.lines[role];
    if (want.who < 0) {
        l.failed = false;
        if (!l.made || l.who < 0) return;
        m.Set((ClipPath(role) + "._visible").c_str(), flash::Value(false));
        l = {};
        l.made = true;
        if (g_lines++ < 40) Log("partner status: our line under the %s slot hidden", SideText(role));
        return;
    }
    if (!l.made) {
        if (l.failed) return;
        if (!Make(m, role)) {
            Remove(m, role);
            l.failed = true;
            return;
        }
        l.made = true;
        if (g_lines++ < 40) Log("partner status: our line made under the %s slot (%s)", SideText(role), WhoText(want.who));
    }
    if (l.who < 0) m.Set((ClipPath(role) + "._visible").c_str(), flash::Value(true));
    std::string base, text;
    int alpha = 100;
    Say(want, &base, &text, &alpha);
    if (base != l.base || want.rgb != l.rgb || want.who != l.who) {
        Fit(m, role, base == text && alpha != 100 ? base : base + "...", want.rgb);
        l.text.clear();
        if (g_lines++ < 40)
            Log("partner status: our line under the %s slot says %s (%s)", SideText(role), alpha == 100 ? "a busy word" : "the player's name", WhoText(want.who));
    }
    if (text != l.text || alpha != l.alpha || base != l.base || want.rgb != l.rgb) Write(m, role, text, want.rgb, alpha);
    l.who = want.who, l.base = base, l.text = text, l.rgb = want.rgb, l.alpha = alpha;
}

}

void FrameStart() {
    flash::Movie const m = menu_lock::HudMovie();
    if (!m) {
        g_state = {};
        return;
    }
    Want want[3];
    Wants(want);
    if (g_churnUntil) {
        ULONGLONG const now = GetTickCount64();
        bool const off = (now / g_churnMs) % 2 != 0;
        if (off != g_churnOff) g_churnOff = off, ++g_churned;
        g_testWord = g_churned % 4 < 2 ? "Churn" : "Churning along";
        if (off) want[1].who = want[2].who = -1;
        if (now >= g_churnUntil) {
            Log("partner status: churn ended (its time is up): %u turns", g_churned);
            g_churnUntil = 0, g_testWord.clear();
        }
    }
    if (want[1].who < 0 && want[2].who < 0 && g_state.lines[1].who < 0 && g_state.lines[2].who < 0) {
        g_state.lines[1].failed = g_state.lines[2].failed = false;
        return;
    }
    if (m.Raw() != g_state.movie || m.Number(kToken, -1) != g_token) {
        if (!m.Defined("_root.UpdateSquadStatus")) return;
        Remove(m, 1), Remove(m, 2);
        m.Set(kFormat, flash::Value());
        m.Set(kToken, flash::Value(g_token));
        g_state = {};
        g_state.movie = m.Raw();
        g_lines = 0;
    }
    for (int role = 1; role <= 2; ++role)
        if (want[role].who < 0) Apply(m, role, want[role]);
    for (int role = 1; role <= 2; ++role)
        if (want[role].who >= 0) Apply(m, role, want[role]);
}

void OnMapLoadEntry() {
    g_state = {};
}

void Uninstall() {
    for (UBioSFPanel* panel : flash::Panels("HUD")) {
        flash::Movie const m = flash::Movie::Of(panel);
        if (!m || !m.Defined(kToken)) continue;
        Remove(m, 1), Remove(m, 2);
        m.Set(kFormat, flash::Value()), m.Set(kToken, flash::Value()), m.Set(kTemp, flash::Value());
        Log("partner status: our line removed from the HUD movie");
    }
    g_state = {};
}

void Command(std::string const& arg) {
    unsigned churnFor = 0, churnMs = 50;
    if (sscanf(arg.c_str(), "churn %u %u", &churnFor, &churnMs) >= 1) {
        g_churnUntil = churnFor ? GetTickCount64() + churnFor * 1000ull : 0, g_churnMs = churnMs ? churnMs : 1, g_churned = 0;
        if (!churnFor) g_testWord.clear();
        Log("partner status: churn for %u s, a turn each %u ms", churnFor, g_churnMs);
        return;
    }
    if (arg.rfind("test word ", 0) == 0) {
        g_testWord = arg.substr(10);
        if (g_testWord == "off") g_testWord.clear();
        Log("partner status: test word %s", g_testWord.empty() ? "off" : g_testWord.c_str());
        return;
    }
    if (!arg.empty() && arg != "status") return Log("partner status: usage: partnerstatus [status] | partnerstatus test word <text>|off | partnerstatus churn <s> [ms]");
    flash::Movie const m = menu_lock::HudMovie();
    UBioSFPanel* panel = flash::FindPanel("HUD");
    bool const ours = m && m.Raw() == g_state.movie && m.Number(kToken, -1) == g_token;
    Want want[3];
    Wants(want);
    bool any = false;
    for (int role = 1; role <= 2; ++role) {
        Line const& l = g_state.lines[role];
        bool const up = l.made && l.who >= 0;
        if (want[role].who < 0 && !up) continue;
        any = true;
        std::string const slot = kSlots[role];
        std::string const shown = ours && up ? m.Text((ClipPath(role) + ".t.text").c_str()) : std::string();
        int const who = up ? l.who : want[role].who;
        Log("partnerstatus: status role %d slot %s text \"%s\" busy %d movie %d made %d visible %d teambg %d panel %d who %s rgb %06X", role,
            up ? slot.c_str() : "-", shown.c_str(), l.alpha == 100 && up ? 1 : 0, ours ? 1 : 0,
            ours && up && m.Defined(ClipPath(role).c_str()) ? 1 : 0, m && up ? (m.Bool((slot + "._visible").c_str()) ? 1 : 0) : -1,
            m ? (m.Bool("_root.TeamBG._visible") ? 1 : 0) : -1, panel ? (panel->IsVisible ? 1 : 0) : -1,
            who == 0 ? "host" : who == 1 ? "slot1" : who == 2 ? "slot2" : "-", up ? l.rgb : want[role].rgb);
    }
    if (!any)
        Log("partnerstatus: status role %d slot %s text \"%s\" busy %d movie %d made %d visible %d teambg %d panel %d who %s rgb %06X", 0, "-", "", 0, ours ? 1 : 0, 0, -1,
            m ? (m.Bool("_root.TeamBG._visible") ? 1 : 0) : -1, panel ? (panel->IsVisible ? 1 : 0) : -1, "-", 0u);
}

}
