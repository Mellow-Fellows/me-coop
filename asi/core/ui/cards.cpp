// Copyright © 2026 Konstantin Köppe and Dominik König (Mellow Fellows) and contributors (see CONTRIBUTORS)
// SPDX-License-Identifier: LicenseRef-MellowFellows-Noncommercial-1.0
// See LICENSE.md.
#include "core/ui/cards.hpp"

#include <algorithm>
#include <iterator>

#include "core/base/log.hpp"
#include "core/session/game_build.hpp"
#include "core/session/names.hpp"
#include "core/session/protocol.hpp"
#include "core/session/version.hpp"
#include "core/ui/clipboard.hpp"
#include "core/ui/text.hpp"

using namespace mecoop;

namespace cards {
namespace {

using flash::Value;
using text::U;

constexpr char const* kElements[] = {"card", "brand", "bar", "chip", "choosing", "edit"};
static_assert(std::size(kElements) == Builds::kCount);

double Made(Movie const& overlay, size_t element) {
    return overlay.Number((std::string("overlayBuilds.") + kElements[element]).c_str(), 0);
}

}

void Area(Movie const& overlay, double left, double top, double right, double bottom) {
    Value area[4];
    area[0] = Value(left), area[1] = Value(top), area[2] = Value(right), area[3] = Value(bottom);
    overlay.Invoke("area", nullptr, area, 4);
}

void Row(Movie const& overlay, std::string const& label, std::string const& value, RowStyle style) {
    Value args[3];
    args[0] = Value(label.c_str());
    args[1] = Value(value.c_str());
    args[2] = Value(static_cast<int>(style));
    overlay.Invoke("row", nullptr, args, 3);
}

void Card(Movie const& overlay, std::string const& title, std::string const& sub, bool pending, bool warn) {
    Value args[4];
    args[0] = Value(title.c_str());
    args[1] = Value(sub.c_str());
    args[2] = Value(pending);
    args[3] = Value(warn);
    overlay.Invoke("card", nullptr, args, 4);
}

void Hint(Movie const& overlay, std::string const& text) {
    Value hint(text.c_str());
    overlay.Invoke("hint", nullptr, &hint, 1);
}

void Footer(Movie const& overlay) {
    std::string text = U(Id::FooterMod, {kModVersion}) + kDot + U(Id::ByMellowFellows);
    Value args[2];
    args[0] = Value(text.c_str());
    args[1] = Value("mellow-fellows.eu");
    overlay.Invoke("footer", nullptr, args, 2);
}

void Show(Movie const& overlay) {
    overlay.Invoke("show", nullptr);
}

std::string Connected(int pingMs) {
    return pingMs < 0 ? U(Id::CardConnected) : U(Id::CardConnected) + kDot + U(Id::PingMs, {std::to_string(pingMs)});
}

std::string Named(std::wstring const& name, std::string const& value) {
    return name.empty() ? value : ToUtf8(name) + kDot + value;
}

std::string OwnRow() {
    std::wstring const own = names::Own();
    return own.empty() ? U(Id::CardYou) : U(Id::CardNameYou, {ToUtf8(own)});
}

std::string NameHint(Id role) {
    return U(Id::NameHint, {U(role)});
}

std::string PlayerCount(int in, int admitted) {
    return "\xc2\xb7 " + U(Id::CardPlayerCount, {std::to_string(in), std::to_string(1 + admitted)});
}

std::string PlayerLabel(int slot, int admitted) {
    return admitted == 1 ? U(Id::CardPartnerSquadmate) : U(Id::CardPlayerNSquadmate, {std::to_string(slot + 1)});
}

StartErrorWords WordsOf(session::StartError why, bool hosting) {
    using E = session::StartError;
    switch (why) {
        case E::LoaderOld:
            return {U(Id::ErrLoaderOld), U(Id::ErrLoaderOldHint)};
        case E::UnsupportedBuild:
            switch (game_build::Build const& build = game_build::Current(); build.mismatch) {
                case game_build::Mismatch::Version:
                    return {U(Id::ErrUnsupportedVersion),
                            U(Id::ErrUnsupportedVersionHint, {game_build::VersionText(build.version), game_build::SupportedVersions()})};
                case game_build::Mismatch::Unread: return {U(Id::ErrGameFileUnread), U(Id::ErrGameFileUnreadHint)};
                default: return {U(Id::ErrGameFileDiffers), U(Id::ErrGameFileDiffersHint)};
            }
        case E::HooksMissing: return {U(Id::ErrHooksMissing), U(Id::AnotherModChangedIt)};
        case E::BadAddress: return {U(Id::ErrBadAddress), U(Id::ErrBadAddressHint)};
        case E::NoSocket:
            return hosting ? StartErrorWords{U(Id::ErrPortInUse, {std::to_string(proto::kDefaultPort)}), U(Id::ErrPortInUseHint)}
                           : StartErrorWords{U(Id::ErrNoConnection), U(Id::ErrNoConnectionHint)};
        case E::None: break;
    }
    return {};
}

std::string UnknownRelease(handshake::RefusedJoin const& r) {
    return U(r.theirsOlder ? Id::AnOlderRelease : Id::AnotherRelease);
}

std::string NoPath() {
    return U(Id::HintNoPath);
}

std::string Listed(std::vector<std::string> const& names) {
    std::string out;
    for (size_t i = 0; i < names.size(); ++i) out = i == 0 ? names[i] : i + 1 == names.size() ? U(Id::ListAnd, {out, names[i]}) : out + ", " + names[i];
    return out;
}

std::string CodeLinkText(reach::CodeView const& c, std::string const& idle) {
    using L = reach::CodeView::Link;
    return c.link == L::Connecting ? U(Id::CardConnecting) + kEllipsis
           : c.link == L::Trying   ? U(Id::CardTryingAnotherWay) + kEllipsis
           : c.link == L::Failed   ? U(Id::CardNoDirectConnection)
                                   : idle;
}

RowStyle CodeLinkStyle(reach::CodeView const& c) {
    using L = reach::CodeView::Link;
    return c.link == L::Connecting || c.link == L::Trying ? kPending : c.link == L::Failed ? kErrorLine : kDim;
}

void PlayerRows(Movie const& overlay, session::LobbyInfo const& lobby, reach::CodeView const& code, std::string const& refused) {
    Row(overlay, U(Id::RowHostShepard), OwnRow());
    if (!refused.empty()) return Row(overlay, PlayerLabel(1, lobby.admitted), refused, kWarn);
    size_t waiting = 0;
    for (int slot = 1; slot <= lobby.admitted; ++slot) {
        auto in = std::find_if(lobby.others.begin(), lobby.others.end(), [slot](session::LobbyInfo::Player const& p) { return p.slot == slot; });
        if (in != lobby.others.end()) Row(overlay, PlayerLabel(slot, lobby.admitted), Named(in->name, Connected(in->pingMs)));
        else Row(overlay, PlayerLabel(slot, lobby.admitted),
                 (waiting < code.waiting.size() ? U(Id::WaitingFor, {code.waiting[waiting]}) : U(Id::WaitingForPlayer)) + kEllipsis, kPending),
            ++waiting;
    }
}

std::string RefusedRow(session::LobbyInfo const& lobby) {
    using K = handshake::RefusedJoin::Kind;
    if (lobby.partner || lobby.refused.kind == K::None) return {};
    return U(Id::CouldntJoin) + kDot + U(lobby.refused.kind == K::Release       ? Id::RowDifferentRelease
                                          : lobby.refused.kind == K::GameVersion ? Id::RowDifferentGameVersion
                                          : lobby.refused.kind == K::OtherGame   ? Id::RowDifferentGame
                                          : lobby.refused.kind == K::GameFileUnread ? Id::RowGameFileUnread
                                                                                    : Id::RowGameFileDiffers);
}

void PasteIntoField(Movie const& overlay) {
    std::string text = clipboard::Text();
    if (size_t const end = text.find_first_of("\r\n"); end != std::string::npos) text.resize(end);
    size_t const a = text.find_first_not_of(" \t"), b = text.find_last_not_of(" \t");
    text = a == std::string::npos ? "" : text.substr(a, b - a + 1);
    Value arg(text.c_str());
    overlay.Invoke("editInsert", nullptr, &arg, 1);
    Log("menu: pasted into the text field (%zu characters)", text.size());
}

void Builds::Take(Movie const& overlay) {
    for (size_t i = 0; i < kCount; ++i) made[i] = Made(overlay, i);
}

void Builds::NewPanel() {
    for (double& m : made) m = 0;
}

void Builds::Check(Movie const& overlay) {
    for (size_t i = 0; i < kCount; ++i) {
        double const now = Made(overlay, i);
        if (now == made[i]) continue;
        made[i] = now;
        if (now > 1) Log("menu: WARNING the overlay movie made its %s clips again (%.0f times in this panel): they should be made once", kElements[i], now);
        else if (now == 1) Log("menu: the overlay movie made its %s clips (once per panel)", kElements[i]);
    }
    if (double const now = overlay.Number("cardDropped", 0); now != dropped) {
        dropped = now;
        if (now > 0) Log("menu: WARNING the overlay's card had %.0f rows more than its movie's slots: not shown", now);
    }
}

}
