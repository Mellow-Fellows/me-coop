// Copyright © 2026 Konstantin Köppe and Dominik König (Mellow Fellows) and contributors (see CONTRIBUTORS)
// SPDX-License-Identifier: LicenseRef-MellowFellows-Noncommercial-1.0
// See LICENSE.md.
#pragma once

#include <cstddef>
#include <string>
#include <vector>

#include "core/net/reach.hpp"
#include "core/session/lobby.hpp"
#include "core/ui/gfx.hpp"
#include "core/ui/text.hpp"

namespace cards {

using flash::Movie;
using text::Id;

void Area(Movie const& overlay, double left, double top, double right, double bottom);
void Card(Movie const& overlay, std::string const& title, std::string const& sub = "", bool pending = false, bool warn = false);
enum RowStyle { kPlain = 0, kPending = 1, kAddress = 2, kDim = 3, kFieldError = 4, kErrorLine = 5, kWarn = 6, kWarnValue = 7 };
void Row(Movie const& overlay, std::string const& label, std::string const& value, RowStyle style = kPlain);
void Hint(Movie const& overlay, std::string const& text);
void Footer(Movie const& overlay);
void Show(Movie const& overlay);

inline constexpr char kDot[] = "  \xc2\xb7  ";
inline constexpr char kEllipsis[] = "\xe2\x80\xa6";
inline constexpr char kNone[] = "\xe2\x80\x94";

std::string Connected(int pingMs);
std::string Named(std::wstring const& name, std::string const& value);
std::string OwnRow();
std::string NameHint(Id role);
std::string PlayerCount(int in, int admitted);
std::string PlayerLabel(int slot, int admitted);
struct StartErrorWords {
    std::string line, hint;
};
StartErrorWords WordsOf(mecoop::session::StartError why, bool hosting);
std::string UnknownRelease(mecoop::handshake::RefusedJoin const& r);
std::string Listed(std::vector<std::string> const& names);
std::string CodeLinkText(reach::CodeView const& c, std::string const& idle);
RowStyle CodeLinkStyle(reach::CodeView const& c);
std::string NoPath();

void PlayerRows(Movie const& overlay, mecoop::session::LobbyInfo const& lobby, reach::CodeView const& code, std::string const& refused);
std::string RefusedRow(mecoop::session::LobbyInfo const& lobby);

void PasteIntoField(Movie const& overlay);

struct Builds {
    static constexpr size_t kCount = 6;
    double made[kCount] = {};
    double dropped = 0;

    void NewPanel();
    void Take(Movie const& overlay);
    void Check(Movie const& overlay);
};

}
