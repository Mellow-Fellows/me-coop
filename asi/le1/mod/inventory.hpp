// Copyright © 2026 Konstantin Köppe and Dominik König (Mellow Fellows) and contributors (see CONTRIBUTORS)
// SPDX-License-Identifier: LicenseRef-MellowFellows-Noncommercial-1.0
// See LICENSE.md.
#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include "core/lockstep/record.hpp"

class APawn;
class UBioSFHandler;
class UBioSFHandler_Loot;
class UBioSFPanel;
class UObject;

namespace inventory {

namespace R = mecoop::record;

constexpr int kInventoryId = 1, kXModsId = 14, kLootId = 4;

bool Install();
void Uninstall();

UBioSFPanel* Panel();
UBioSFPanel* LootPanel();
UBioSFPanel* BoxPanel(bool any = false);
uint8_t Panels();
UBioSFPanel* ScriptLoot();
uint8_t ScriptLootList();
UBioSFPanel* PersonalLoot();
UBioSFHandler_Loot* PersonalHandler();
UBioSFPanel* AnyLoot();

UBioSFPanel* Locker();
std::string LockerTag();
APawn* LockerMember();

UBioSFHandler* HandlerOf(R::MenuCall call);

struct View {
    uint8_t member = 0xFF;
    std::string tag;
    uint8_t slot = 0xFF, xmodSlot = 0xFF;
};
View ReadView();
std::string ViewText(View const& v);
bool SameView(View const& v, uint8_t member, std::string const& tag, uint8_t slot, uint8_t xmodSlot);

std::vector<R::ScreenRow> RowsOf(R::MenuCall call, uint8_t command, std::vector<std::string> const& arguments);
char const* MapRows(R::MenuCall call, std::vector<R::ScreenRow> const& rows, std::vector<std::string>* arguments);
std::string RowsText(std::vector<R::ScreenRow> const& rows);

bool Started();
bool LootStarted();
bool InXMods();
uint8_t Mode();
bool AtRest(int view);
bool SelectionRest();
bool LootSelectionRest();
bool Animating();
bool PaneOpen(bool right);
char const* InputGate(R::MenuCall call, uint8_t command);
char const* NoopClick(R::MenuCall call, uint8_t command, std::vector<std::string> const& arguments, std::vector<R::ScreenRow> const& rows);
int ActiveRow();
void SetActiveRow(int row);
constexpr int kNoSelection = -100;
constexpr int kLootView = 2;
struct Selection {
    int view = -1;
    int row = kNoSelection;
    std::vector<R::ScreenRow> rows;
};
bool ReadSelection(Selection* out);
bool ReadLootSelection(Selection* out);
bool ReadSelectionOf(int view, Selection* out);
std::vector<std::string> SelectionArguments(Selection const& s);
std::string SelectionText(Selection const& s);
std::string SelectionKey(Selection const& s);
char const* ApplySelection(std::vector<std::string> const& arguments, std::vector<R::ScreenRow> const& rows);
bool HasRow(int view, R::ScreenRow const& row);
bool SliderItem(int index, int* view, R::ScreenRow* row);
int SliderIndexOf(int view, R::ScreenRow const& row);
std::string Kept(char const* which, bool loot = false);
void Keep(char const* which, std::string const& text, bool loot = false);
bool ParseSelection(std::string const& text, std::vector<std::string>* arguments, std::vector<R::ScreenRow>* rows);
void WrapLoot();

bool KeepMovieView(char const* side);

void WrapMovie();
void CallMovie(uint8_t which, int n);
char const* MovieName(uint8_t which);
void SwitchToChar(int member);

uint8_t BoxKind(UBioSFPanel* box);
char const* BoxName(uint8_t kind);

void Redisplay(char const* why);
uint8_t RebuildParts();
char const* RebuildLists(uint8_t parts);

void PlantRow(int row);
void SortCopy();

}
