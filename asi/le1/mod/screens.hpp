// Copyright © 2026 Konstantin Köppe and Dominik König (Mellow Fellows) and contributors (see CONTRIBUTORS)
// SPDX-License-Identifier: LicenseRef-MellowFellows-Noncommercial-1.0
// See LICENSE.md.
#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include "common/protocol.hpp"
#include "core/lockstep/record.hpp"
#include "inventory.hpp"
#include "kismetbox.hpp"

class UBioInventory;
class UBioSFHandler;
class UBioSFPanel;
class UFunction;
class UObject;
struct FFrame;

namespace screens {

bool Install();
void Uninstall();

void OnScriptCall(UObject* self, FFrame* stack);
void OnScriptReturn(UObject* self, FFrame* stack);
void OnProcessEvent(UObject* self, UFunction* function, void* parms);
void OnRank(int32_t talent);
bool WatchingRanks();

void FrameStart();
void FrameEnd();

uint32_t NextOpener(uint32_t world);
mecoop::proto::PausedUnit HostPausedUnit(uint8_t* world, uint32_t* pass, uint32_t* opener);
bool HostPassStarts(mecoop::record::UnitRuns* runs);
UBioSFPanel* HostPanel();
bool HostMenuOn();
UBioSFPanel* HostNotice();
bool HostInCall();
bool HoldsProgression();
bool ApplyUnitRuns(mecoop::record::UnitRuns const& runs, uint32_t gap);

bool Applying();
bool Marked();
bool CharacterCopyUp();
bool InventoryCopyUp();
bool HostLootOpened(uint32_t world, uint32_t pass);
bool ReplayLootOpened(uint8_t world, uint32_t pass);
bool HostScriptLoot();
bool LootWaiting();
char const* ApplyListSection(UBioInventory* list, char const* what, mecoop::record::LootSection const& host, uint32_t gap);
bool HostShopOpened(uint32_t world, uint32_t pass);
bool ReplayShopOpened(uint8_t world, uint32_t pass);
bool HostShop();
bool ShopWaiting();
bool HostLockerOpened(uint32_t world, uint32_t pass);
bool ReplayLockerOpened(uint8_t world, uint32_t pass);
bool HostLocker();
bool LockerWaiting();
bool LockerToBe();
bool HostSpecializationOpened(uint32_t world, uint32_t pass);
bool ReplaySpecializationOpened(uint8_t world, uint32_t pass);
bool HostSpecialization();
bool SpecializationWaiting();
bool SpecializationToBe();
enum class SpecShare { None, ToBe, Shared };
SpecShare SpecializationShare();
bool SpecializationKey(mecoop::proto::AgreeBox* key);
bool ShopMovieBegin(uint8_t which, int row);
void ShopMovieEnd(uint8_t which, int row);
bool OnInventoryMovie(uint8_t which, int n);
void OnInventorySelected(inventory::Selection const& s);
void HostSharedPanels(std::vector<UBioSFPanel const*>* out);
bool InventoryBoxClosing(UBioSFPanel* panel);
void InventoryBoxClosed();
void HostWrote(char const* what);
void AsksOpenInventory();
bool AsksCloseInventory();
bool HoldsUs();
char const* PartnerPageWaited(int* slot);
uint8_t PlayerPage(int slot);
bool WheelOffersOptions();
bool InOwnPage();
void Prepare(mecoop::record::ScreenCommand const& item, uint32_t gap);
std::string HoldFor(mecoop::record::ScreenCommand const& item);
void OnHostCommand(mecoop::record::ScreenCommand const& item, uint8_t world, uint32_t gap, uint32_t index);
struct ItemKey {
    uint8_t world = 0;
    uint32_t gap = 0, item = 0;
};
ItemKey RunningItem();
void HostMenuUp(uint32_t opener, char const* panel);
kismetbox::Copy CopyOf(uint8_t world, uint32_t pass, uint32_t opener);
void Release(char const* why);
void NewSession();

void FillCheck(mecoop::proto::MenuCheck* out);
uint16_t CheckDiffers(mecoop::proto::MenuCheck const& host, uint32_t hostPersonal, uint32_t hostPersonalList);

bool OnDispatch(UBioSFHandler* handler, uint8_t command, void const* arguments);
void OnRequest(mecoop::proto::ScreenRequest const& m);
void OnAnswer(mecoop::proto::ScreenAnswer const& m);
uint32_t SendRequest(mecoop::proto::ScreenRequest r);
void AsksOpen();
bool AsksClose();
bool ScriptOverride(UObject* self, FFrame* stack, void* result);
bool ReadingCopy(UBioSFPanel* panel, uint8_t page);
bool CatchReading(UBioSFPanel* panel, uint8_t page, mecoop::proto::ScreenCall call);
bool Batched(mecoop::record::MenuCall call);
bool BatchFull();
struct Recorded {
    bool done = false;
    uint8_t world = 0;
    uint32_t gap = 0, item = 0;
};
Recorded RecordReading(uint8_t page, mecoop::record::MenuCall call, uint8_t command, std::vector<std::string> const& arguments,
                       bool followedAtStart = false, bool always = false);
char const* UnderBox(mecoop::proto::ScreenCall const& call, mecoop::proto::ScreenAnswerKind* kind);
bool Follows(uint8_t page);
void OnReadingStart(uint8_t page);

void Command(std::string const& arg);

}
