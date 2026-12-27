// Copyright © 2026 Konstantin Köppe and Dominik König (Mellow Fellows) and contributors (see CONTRIBUTORS)
// SPDX-License-Identifier: LicenseRef-MellowFellows-Noncommercial-1.0
// See LICENSE.md.
#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include "core/lockstep/record.hpp"

class UBioSFHandler_Shop;
class UBioSFPanel;

namespace shop {

namespace R = mecoop::record;

constexpr int kShopId = 6;

bool Install();
void Uninstall();
void NewSession();

UBioSFPanel* Panel();
UBioSFHandler_Shop* Handler();
std::string ShopPath();

R::ShopView View();
std::string ViewText(R::ShopView const& v);
std::string RowText(R::ScreenRow const& r);
R::ScreenRow RowAt(int row);
int RowOf(R::ScreenRow const& want);
bool SameRow(R::ScreenRow const& a, R::ScreenRow const& b);
std::vector<R::ScreenRow> RowsOf(uint8_t command, std::vector<std::string> const& arguments);
char const* MapRows(std::vector<R::ScreenRow> const& rows, std::vector<std::string>* arguments);

int ActiveRow();
bool Shown(int row);
void SetActiveRow(int row);
int MovieTab();
bool CompareOpen();
bool AcceptEnabled();
bool ElementEnabled(char const* idVariable);
int JunkValue(int row);
void WrapMovie();
void CallMovie(uint8_t which, int row = -1);
char const* MovieName(uint8_t which);
bool HandlerReady();

bool ReadSection(R::ShopSection* out, std::string* why);
char const* ApplySection(R::ShopSection const& host, uint32_t gap);
char const* Rebuild();
char const* FollowRow(R::ScreenRow const& host, bool movie);
uint32_t Fold();
void SortCopy();

}
