// Copyright © 2026 Konstantin Köppe and Dominik König (Mellow Fellows) and contributors (see CONTRIBUTORS)
// SPDX-License-Identifier: LicenseRef-MellowFellows-Noncommercial-1.0
// See LICENSE.md.
#include "progression.hpp"

#include <windows.h>

#include <string>
#include <tuple>
#include <utility>
#include <vector>

#include "bag.hpp"
#include "core/base/counters.hpp"
#include "common/engine.hpp"
#include "gear.hpp"
#include "loot.hpp"
#include "core/base/loader_guard.hpp"
#include "core/base/log.hpp"
#include "net.hpp"
#include "screens.hpp"
#include "core/base/wrap.hpp"

using namespace mecoop;

namespace progression {
namespace {

constexpr uintptr_t kScaleToRankSlotRva = 0x1288228, kScaleToRankRva = 0xb2a480;
constexpr uintptr_t kAchievementSlotRva = 0x122ce90, kAchievementRva = 0xa0b640;
constexpr uintptr_t kResIntSlotRva = 0x1237e48, kResIntRva = 0xa44980;
constexpr uintptr_t kResFloatSlotRva = 0x1237e50, kResFloatRva = 0xa445d0;
constexpr uintptr_t kSubsumeResSlotRva = 0x1237e18, kSubsumeResRva = 0xa4f680;
constexpr uintptr_t kEmptySlotRva = 0x1237e40, kEmptyRva = 0xa46aa0;
constexpr uintptr_t kAddSlotRva = 0x1237de8, kAddRva = 0xa44340;
constexpr uintptr_t kRemoveSlotRva = 0x1237df0, kRemoveRva = 0xa4d850;
constexpr uintptr_t kSubsumeItemsSlotRva = 0x1237e10, kSubsumeItemsRva = 0xa4f450;
constexpr uintptr_t kTickerItemsSlotRva = 0x1237e28, kTickerItemsRva = 0xa4f8c0;
constexpr uintptr_t kTickerResSlotRva = 0x1237e30, kTickerResRva = 0xa4fe00;
constexpr uintptr_t kInstallRva = 0xa61060, kUninstallRva = 0xa657b0;
constexpr uintptr_t kInstallSlotRvas[] = {0x123c0d0, 0x123c488, 0x123c840, 0x123cbf8, 0x123cfb0, 0x123d380, 0x123d738, 0x123daf0, 0x123dea8};
constexpr uintptr_t kUninstallSlotRvas[] = {0x123c0d8, 0x123c490, 0x123c848, 0x123cc00, 0x123cfb8, 0x123d388, 0x123d740, 0x123daf8, 0x123deb0};

constexpr uintptr_t kEquipSlotRva = 0x12ed320, kEquipRva = 0xaa9160;
constexpr uintptr_t kUnequipSlotRva = 0x12ed328, kUnequipRva = 0xab19c0;
constexpr uintptr_t kSetQuickSlotSlotRva = 0x12ed338, kSetQuickSlotRva = 0xab02e0;
constexpr uintptr_t kClearQuickSlotSlotRva = 0x12ed340, kClearQuickSlotRva = 0xaa8090;

using ScaleToRankFn = void (*)(UBioTalent*, int);
using AchievementFn = uintptr_t (*)(UObject*, int, uint32_t, uint32_t, uint32_t, uint32_t);
using ResIntFn = void (*)(UBioInventory*, uint8_t, int, uint32_t, uint32_t);
using ResFloatFn = void (*)(UBioInventory*, uint8_t, float, uint32_t, uint32_t);
using SubsumeResFn = uint32_t (*)(UBioInventory*, UBioInventory*, UObject*, uint32_t, uint32_t);
using EmptyFn = void (*)(UBioInventory*);
using AddFn = int (*)(UBioInventory*, UBioItem*);
using RemoveFn = UBioItem* (*)(UBioInventory*, int);
using SubsumeItemsFn = uint32_t (*)(UBioInventory*, UBioInventory*, uint32_t);
using TickerFn = void (*)(UBioInventory*, UObject*);
using InstallFn = int (*)(UBioItem*, UBioItemXMod*, int);
using UninstallFn = UBioItemXMod* (*)(UBioItem*, int, int);
using EquipFn = int (*)(UBioPawnItemInterface*, int);
using SlotFn = int (*)(UBioPawnItemInterface*, uint8_t);
using SetQuickSlotFn = int (*)(UBioPawnItemInterface*, uint8_t, int);
ScaleToRankFn g_scaleToRank = nullptr;
AchievementFn g_achievement = nullptr;
ResIntFn g_resInt = nullptr;
ResFloatFn g_resFloat = nullptr;
SubsumeResFn g_subsumeRes = nullptr;
EmptyFn g_empty = nullptr;
AddFn g_add = nullptr;
RemoveFn g_remove = nullptr;
SubsumeItemsFn g_subsumeItems = nullptr;
TickerFn g_tickerItems = nullptr, g_tickerRes = nullptr;
InstallFn g_install = nullptr;
UninstallFn g_uninstall = nullptr;
EquipFn g_equip = nullptr;
SlotFn g_unequip = nullptr, g_clearQuickSlot = nullptr;
SetQuickSlotFn g_setQuickSlot = nullptr;
unsigned g_rankLines = 0, g_adderLines = 0, g_achievementLines = 0, g_resourceLines = 0, g_itemLines = 0, g_noticeLines = 0, g_gearLines = 0,
         g_tickerLines = 0;
UClass* g_bioWorld = nullptr;
UClass* g_notifierClass = nullptr;

wchar_t const* const kBoundaryNames[] = {
    L"Function SFXGame.SFXSaveGame.PostLoad",      L"Function SFXGame.SFXSaveGame.LoadPlayer",
    L"Function SFXGame.SFXSaveGame.LoadHenchman",  L"Function SFXGame.BioSaveGame.LoadHenchman",
    L"Function SFXGame.BioSPGame.SpawnPlayer",     L"Function SFXGame.BioSPGame.SpawnHenchman",
    L"Function SFXGame.BioSPGame.SpawnPlayerSquadMembers",
};
UFunction* g_boundaries[std::size(kBoundaryNames)] = {};
std::vector<FFrame*> g_inside;

bool IsBoundary(UStruct* node) {
    for (UFunction* f : g_boundaries)
        if (f && node == f) return true;
    return false;
}

UFunction* g_grantExperience = nullptr;
UFunction* g_endSkillGame = nullptr;
UFunction* g_clearNewFlags = nullptr;
struct Capture {
    int depth = 0;
    UBioEventNotifier* notifier = nullptr;
    unsigned before = 0;
    char const* call = nullptr;
} g_capture;
std::vector<FFrame*> g_grants;

UBioEventNotifier* Notifier() {
    APlayerController* pc = LocalPlayerController();
    AWorldInfo* w = pc ? pc->WorldInfo : nullptr;
    return w && g_bioWorld && w->IsA(g_bioWorld) ? static_cast<ABioWorldInfo*>(w)->EventNotifier : nullptr;
}

void CaptureBegin(char const* call, UObject* notifier = nullptr) {
    if (g_capture.depth++ > 0) return;
    g_capture.notifier = notifier && g_notifierClass && notifier->IsA(g_notifierClass) ? static_cast<UBioEventNotifier*>(notifier) : Notifier();
    g_capture.call = call;
    g_capture.before = g_capture.notifier ? g_capture.notifier->m_lstNotices.Count() : 0;
}

void CaptureEnd() {
    if (g_capture.depth <= 0 || --g_capture.depth > 0) return;
    UBioEventNotifier* n = g_capture.notifier;
    g_capture.notifier = nullptr;
    if (!n) return;
    unsigned const after = n->m_lstNotices.Count();
    if (after < g_capture.before) {
        if (g_noticeLines++ < 20)
            Log("progression: WARNING our notifier's list shrank inside our %s (%u -> %u): its notices not sent", g_capture.call, g_capture.before, after);
        return;
    }
    std::vector<proto::ProgressionNotice> out;
    for (unsigned i = g_capture.before; i < after; ++i) {
        FBioDisplayNotice const& d = n->m_lstNotices.GetData()[i];
        proto::ProgressionNotice& e = out.emplace_back();
        std::string title = d.strTitle.Length() ? ToUtf8(std::wstring_view(*d.strTitle, d.strTitle.Length())) : std::string();
        if (title.size() > proto::kMaxProgressionNoticeTitle) {
            size_t cut = proto::kMaxProgressionNoticeTitle;
            while (cut > 0 && (static_cast<unsigned char>(title[cut]) & 0xC0) == 0x80) --cut;
            title.resize(cut);
        }
        e.title = std::move(title);
        e.type = d.nEventType, e.timeToLive = d.nTimeToLive, e.icon = d.nIconIndex, e.context = d.nContext, e.titleRef = d.srTitle;
        e.quantity = d.nQuantity, e.quantityMin = d.nQuantMin, e.quantityMax = d.nQuantMax;
    }
    if (!out.empty()) net::HostNotices(std::move(out), g_capture.call);
}

struct HostCapture {
    bool on;
    explicit HostCapture(char const* call, UObject* notifier = nullptr) : on(net::HostWithPartner()) {
        if (on) CaptureBegin(call, notifier);
    }
    ~HostCapture() {
        if (on) CaptureEnd();
    }
};

void HostWrite(bool squads, char const* what) {
    if (squads && net::HostWithPartner()) screens::HostWrote(what);
}
bool Watched(UObject* inv) {
    return bag::Synced(inv) || (inv && inv == bag::Momentary());
}

bool Off() {
    return net::InHostsWorld() && !net::ProgressionApplying() && !net::InPlotSetter() && g_inside.empty() && !screens::Applying();
}
bool NoticesOff() {
    return net::InHostsWorld() && !net::ProgressionApplying() && !net::InPlotSetter() && g_inside.empty();
}

ABioPawn* PawnOf(UObject* o) {
    for (int depth = 0; o && depth < 8; o = o->Outer, ++depth)
        if (o->IsA(ABioPawn::StaticClass())) return static_cast<ABioPawn*>(o);
    return nullptr;
}

std::string Narrow(wchar_t const* w) {
    std::string out;
    for (; w && *w; ++w) out += static_cast<char>(*w < 128 ? *w : '?');
    return out;
}

bool WriteSlot(uintptr_t rva, void* fn) {
    auto** slot = reinterpret_cast<void**>(reinterpret_cast<uintptr_t>(GetModuleHandleW(nullptr)) + rva);
    DWORD old;
    if (!VirtualProtect(slot, sizeof(void*), PAGE_READWRITE, &old)) return false;
    *slot = fn;
    VirtualProtect(slot, sizeof(void*), old, &old);
    return true;
}

void* ReadSlot(uintptr_t rva) {
    return *reinterpret_cast<void**>(reinterpret_cast<uintptr_t>(GetModuleHandleW(nullptr)) + rva);
}

void ScaleToRankHook(UBioTalent* talent, int rank) {
    loaderguard::Frame frame;
    bool const off = Off();
    if (talent && (off || screens::WatchingRanks()) && net::InPlayerSquad(PawnOf(talent))) {
        if (off) {
            if (g_rankLines++ < 20)
                Log("progression: our own rank change of talent %d (%d -> %d) blocked: the host's comes as its progression", talent->m_nID, talent->m_nRank, rank);
            return;
        }
        screens::OnRank(talent->m_nID);
    }
    g_scaleToRank(talent, rank);
}

bool ResourcesOff(UObject* inventory, char const* what) {
    if (!Off() || !net::IsSquadInventory(inventory)) return false;
    if (g_resourceLines++ < 20) Log("progression: our own %s on the squad's inventory blocked: the host's resources come as its progression", what);
    return true;
}
uint32_t OwnTickerOff(uint32_t ticker, char const* what) {
    if (!ticker || !NoticesOff()) return ticker;
    if (g_resourceLines++ < 20) Log("progression: our own %s of another inventory runs without its notice: the host's notices come as its progression", what);
    return 0;
}
void ResIntHook(UBioInventory* inv, uint8_t type, int amount, uint32_t talent, uint32_t ticker) {
    loaderguard::Frame frame;
    if (ResourcesOff(inv, "AdjustInventoryResourceInt")) return;
    HostWrite(net::IsSquadInventory(inv) || inv == bag::Momentary(), "AdjustInventoryResourceInt");
    HostCapture capture("AdjustInventoryResourceInt");
    g_resInt(inv, type, amount, talent, OwnTickerOff(ticker, "AdjustInventoryResourceInt"));
}
void ResFloatHook(UBioInventory* inv, uint8_t type, float amount, uint32_t talent, uint32_t ticker) {
    loaderguard::Frame frame;
    if (ResourcesOff(inv, "AdjustInventoryResourceFloat")) return;
    HostWrite(net::IsSquadInventory(inv) || inv == bag::Momentary(), "AdjustInventoryResourceFloat");
    HostCapture capture("AdjustInventoryResourceFloat");
    g_resFloat(inv, type, amount, talent, OwnTickerOff(ticker, "AdjustInventoryResourceFloat"));
}
uint32_t SubsumeResHook(UBioInventory* inv, UBioInventory* other, UObject* notifier, uint32_t talent, uint32_t flagNew) {
    loaderguard::Frame frame;
    if (ResourcesOff(inv, "SubsumeResources")) return 0;
    HostWrite(net::IsSquadInventory(inv) || inv == bag::Momentary() || other == bag::Momentary(), "SubsumeResources");
    HostCapture capture("SubsumeResources", notifier);
    uint32_t const took = g_subsumeRes(inv, other, OwnTickerOff(notifier != nullptr, "SubsumeResources") ? notifier : nullptr, talent, flagNew);
    loot::HostCrateSubsumed(other, "its resources subsumed");
    loot::HostCrateSubsumed(inv, "resources subsumed into it");
    return took;
}

void ItemBlocked(char const* what, char const* where, void* caller) {
    counters::Add("progression: our own item write blocked", what);
    if (g_itemLines++ >= 40) return;
    if (!caller) return Log("progression: our own %s on %s blocked (a script call): the host's bag and pending loot come as its progression", what, where);
    Log("progression: our own %s on %s blocked (its native caller rva 0x%llx): the host's bag and pending loot come as its progression", what, where,
        static_cast<unsigned long long>(reinterpret_cast<uintptr_t>(caller) - reinterpret_cast<uintptr_t>(GetModuleHandleW(nullptr))));
}
char const* ListName(UObject* inv) {
    return inv == bag::Bag() ? "the squad's bag" : "the pending loot";
}
void EmptyHook(UBioInventory* inv) {
    loaderguard::Frame frame;
    if (Off() && bag::Synced(inv)) return ItemBlocked("Empty (its items and resources)", ListName(inv), _ReturnAddress());
    HostWrite(Watched(inv), "Empty");
    g_empty(inv);
}
int AddHook(UBioInventory* inv, UBioItem* item) {
    loaderguard::Frame frame;
    if (Off() && bag::Synced(inv)) return ItemBlocked("Add", ListName(inv), _ReturnAddress()), -1;
    HostWrite(Watched(inv), "Add");
    return g_add(inv, item);
}
UBioItem* RemoveHook(UBioInventory* inv, int index) {
    loaderguard::Frame frame;
    if (Off() && bag::Synced(inv)) return ItemBlocked("Remove", ListName(inv), _ReturnAddress()), nullptr;
    HostWrite(Watched(inv), "Remove");
    return g_remove(inv, index);
}
uint32_t SubsumeItemsHook(UBioInventory* inv, UBioInventory* other, uint32_t flagNew) {
    loaderguard::Frame frame;
    if (Off() && (bag::Synced(inv) || bag::Synced(other))) return ItemBlocked("SubsumeItems", ListName(bag::Synced(inv) ? inv : other), _ReturnAddress()), 0;
    HostWrite(Watched(inv) || Watched(other), "SubsumeItems");
    uint32_t const took = g_subsumeItems(inv, other, flagNew);
    loot::HostCrateSubsumed(other, "its items subsumed");
    loot::HostCrateSubsumed(inv, "items subsumed into it");
    return took;
}
void NoticeBlocked(char const* what, void* caller) {
    counters::Add("progression: our own notice blocked", what);
    if (g_tickerLines++ >= 40) return;
    Log("progression: our own %s blocked (its native caller rva 0x%llx): the host's notices come as its progression", what,
        static_cast<unsigned long long>(reinterpret_cast<uintptr_t>(caller) - reinterpret_cast<uintptr_t>(GetModuleHandleW(nullptr))));
}
void TickerItemsHook(UBioInventory* inv, UObject* notifier) {
    loaderguard::Frame frame;
    if (NoticesOff()) return NoticeBlocked("TickerItems", _ReturnAddress());
    HostCapture capture("TickerItems", notifier);
    g_tickerItems(inv, notifier);
}
void TickerResHook(UBioInventory* inv, UObject* notifier) {
    loaderguard::Frame frame;
    if (NoticesOff()) return NoticeBlocked("TickerResources", _ReturnAddress());
    HostCapture capture("TickerResources", notifier);
    g_tickerRes(inv, notifier);
}
int InstallXModHook(UBioItem* item, UBioItemXMod* mod, int index) {
    loaderguard::Frame frame;
    if (Off() && bag::HeldBySquad(item)) return ItemBlocked("InstallXMod", "an item of the squad's", _ReturnAddress()), -1;
    HostWrite(bag::HeldBySquad(item) || bag::InMomentary(item), "InstallXMod");
    return g_install(item, mod, index);
}
UBioItemXMod* UninstallXModHook(UBioItem* item, int type, int index) {
    loaderguard::Frame frame;
    if (Off() && bag::HeldBySquad(item)) return ItemBlocked("UninstallXMod", "an item of the squad's", _ReturnAddress()), nullptr;
    HostWrite(bag::HeldBySquad(item) || bag::InMomentary(item), "UninstallXMod");
    return g_uninstall(item, type, index);
}

bool GearOff(UBioPawnBehavior* behaviour) {
    return Off() && bag::Synced(bag::InventoryOf(behaviour));
}
void GearBlocked(char const* what, UBioPawnBehavior* behaviour, int slot, void* caller) {
    if (g_gearLines++ >= 40) return;
    UObject* pawn = behaviour ? behaviour->Outer : nullptr;
    char const* tag = pawn && pawn->IsA(AActor::StaticClass()) ? static_cast<AActor*>(pawn)->Tag.GetName() : nullptr;
    if (!caller) return Log("progression: our own %s(%d) on %s blocked (a script call): the host's gear comes as its progression", what, slot, tag ? tag : "?");
    Log("progression: our own %s(%d) on %s blocked (its native caller rva 0x%llx): the host's gear comes as its progression", what, slot, tag ? tag : "?",
        static_cast<unsigned long long>(reinterpret_cast<uintptr_t>(caller) - reinterpret_cast<uintptr_t>(GetModuleHandleW(nullptr))));
}
int EquipHook(UBioPawnItemInterface* iface, int index) {
    loaderguard::Frame frame;
    if (iface && GearOff(iface->m_oFriend)) return GearBlocked("Equip", iface->m_oFriend, index, _ReturnAddress()), -1;
    HostWrite(iface && bag::Synced(bag::InventoryOf(iface->m_oFriend)), "Equip");
    return g_equip(iface, index);
}
int UnequipHook(UBioPawnItemInterface* iface, uint8_t slot) {
    loaderguard::Frame frame;
    if (iface && GearOff(iface->m_oFriend)) return GearBlocked("Unequip", iface->m_oFriend, slot, _ReturnAddress()), -1;
    HostWrite(iface && bag::Synced(bag::InventoryOf(iface->m_oFriend)), "Unequip");
    return g_unequip(iface, slot);
}
int SetQuickSlotHook(UBioPawnItemInterface* iface, uint8_t type, int index) {
    loaderguard::Frame frame;
    if (iface && GearOff(iface->m_oFriend)) return GearBlocked("SetQuickSlot", iface->m_oFriend, type, _ReturnAddress()), -1;
    HostWrite(iface && bag::Synced(bag::InventoryOf(iface->m_oFriend)), "SetQuickSlot");
    return g_setQuickSlot(iface, type, index);
}
int ClearQuickSlotHook(UBioPawnItemInterface* iface, uint8_t type) {
    loaderguard::Frame frame;
    if (iface && GearOff(iface->m_oFriend)) return GearBlocked("ClearQuickSlot", iface->m_oFriend, type, _ReturnAddress()), -1;
    HostWrite(iface && bag::Synced(bag::InventoryOf(iface->m_oFriend)), "ClearQuickSlot");
    return g_clearQuickSlot(iface, type);
}

wrap::Wrapped g_helmet{L"Function SFXGame.BioPawn.SetHeadGearVisiblePreference"};
void HelmetWrapper(UObject* self, FFrame* stack, void* result) {
    auto* pawn = self && self->IsA(ABioPawn::StaticClass()) ? static_cast<ABioPawn*>(self) : nullptr;
    if (!pawn || !pawn->m_oBehavior || !GearOff(pawn->m_oBehavior)) return g_helmet.original(self, stack, result);
    UBioPawnBehavior* const behaviour = pawn->m_oBehavior;
    pawn->m_oBehavior = nullptr;
    g_helmet.original(self, stack, result);
    pawn->m_oBehavior = behaviour;
    if (g_gearLines++ < 40)
        Log("progression: our own SetHeadGearVisiblePreference on %s blocked (a script call): the host's gear comes as its progression", pawn->Tag.GetName() ? pawn->Tag.GetName() : "?");
}

wrap::Wrapped g_sort{L"Function SFXGame.BioInventory.Sort"};
void SortWrapper(UObject* self, FFrame* stack, void* result) {
    HostWrite(self && bag::Synced(self), "Sort");
    if (!self || !Off() || !bag::Synced(self)) return g_sort.original(self, stack, result);
    auto* count = reinterpret_cast<int32_t*>(reinterpret_cast<uintptr_t>(&static_cast<UBioInventory*>(self)->m_aItem) + 8);
    int32_t const n = *count;
    *count = 0;
    g_sort.original(self, stack, result);
    *count = n;
    ItemBlocked("Sort", ListName(self), nullptr);
}

wrap::Wrapped g_passives{L"Function SFXGame.BioGamerProfile.AwardAllPassiveBonusTalents"};
unsigned g_passiveLines = 0;
void PassivesWrapper(UObject* self, FFrame* stack, void* result) {
    if (!self || !self->IsA(UBioGamerProfile::StaticClass()) || !net::ClientInSession()) return g_passives.original(self, stack, result);
    auto* profile = static_cast<UBioGamerProfile*>(self);
    auto* count = reinterpret_cast<int32_t*>(reinterpret_cast<uintptr_t>(&profile->aPassiveBonusTalents) + 8);
    int32_t const n = *count;
    *count = 0;
    g_passives.original(self, stack, result);
    *count = n;
    if (g_passiveLines++ < 20)
        Log("progression: our profile's passive bonus talents not awarded (its list of %d, a script call): the host's Shepard's talents come as its progression", n);
}

uintptr_t AchievementHook(UObject* profile, int id, uint32_t earned, uint32_t plot, uint32_t award, uint32_t save) {
    loaderguard::Frame frame;
    if (award && net::InHostsWorld()) {
        if (g_achievementLines++ < 20) Log("progression: our achievement %d's bonus talent not granted (kept the achievement): the host's talents come as its progression", id);
        award = 0;
    }
    return g_achievement(profile, id, earned, plot, award, save);
}

struct Adder {
    wrap::Wrapped w;
};
Adder g_adders[] = {
    {{L"Function SFXGame.BioTalentContainer.AddTalent"}},
    {{L"Function SFXGame.BioTalentContainer.AddSimpleTalent"}},
    {{L"Function SFXGame.BioTalentContainer.RemoveTalent"}},
    {{L"Function SFXGame.BioTalentContainer.AddBonusTalents"}},
    {{L"Function SFXGame.BioTalentContainer.AddSpecialization"}},
    {{L"Function SFXGame.BioTalentContainer.IncreaseTalentMaxRank"}},
    {{L"Function SFXGame.BioTalentContainer.IncreaseTalentMaxRankByIncrement"}},
    {{L"Function SFXGame.BioTalentContainer.ScaleTalentByIncrement"}},
    {{L"Function SFXGame.BioTalentContainer.ScaleTalentToRank"}},
    {{L"Function SFXGame.BioTalentContainer.AddPrerequisiteTalent"}},
};

template <size_t I>
void AdderWrapper(UObject* self, FFrame* stack, void* result) {
    wrap::Wrapped& w = g_adders[I].w;
    if (!self || !self->IsA(UBioTalentContainer::StaticClass()) || !Off() ||
        !net::InPlayerSquad(static_cast<UBioTalentContainer*>(self)->m_Target ? static_cast<UBioTalentContainer*>(self)->m_Target : PawnOf(self)))
        return w.original(self, stack, result);
    auto* c = static_cast<UBioTalentContainer*>(self);
    ABioPawn* target = c->m_Target;
    c->m_Target = nullptr;
    w.original(self, stack, result);
    c->m_Target = target;
    if (g_adderLines++ < 20)
        Log("progression: our own %s on %s blocked: the host's talents come as its progression", Narrow(w.name + 36).c_str(), target ? FullName(target).c_str() : "None");
}

template <size_t... I>
bool WrapAll(std::index_sequence<I...>) {
    return (... && (wrap::Wrap(g_adders[I].w, &AdderWrapper<I>) && !wrap::IndexMissed(g_adders[I].w)));
}

}

void OnScriptCall(UObject*, FFrame* stack) {
    if (stack && IsBoundary(stack->Node)) g_inside.push_back(stack);
    if (stack && g_grantExperience && stack->Node == g_grantExperience && net::HostWithPartner()) {
        g_grants.push_back(stack);
        CaptureBegin("GrantExperience");
    }
    if (stack && g_endSkillGame && stack->Node == g_endSkillGame && net::HostWithPartner()) {
        g_grants.push_back(stack);
        CaptureBegin("EndSkillGame");
    }
}

void OnScriptReturn(UObject*, FFrame* stack) {
    if (!g_inside.empty() && g_inside.back() == stack) g_inside.pop_back();
    if (!g_grants.empty() && g_grants.back() == stack) {
        g_grants.pop_back();
        CaptureEnd();
    }
}

bool ScriptOverride(UObject* self, FFrame* stack, void*) {
    if (!g_clearNewFlags || !stack || stack->Node != g_clearNewFlags || !Off() || !bag::Synced(self)) return false;
    ItemBlocked("ClearNewItemFlags", ListName(self), nullptr);
    return true;
}

void FrameStart() {
    if (!g_grants.empty() || g_capture.depth) {
        Log("progression: WARNING %zu of our XP grants or hack ends (a capture of depth %d) still open at a frame start (their returns not seen): their notices not sent",
            g_grants.size(), g_capture.depth);
        g_grants.clear();
        g_capture = {};
    }
    if (g_inside.empty()) return;
    Log("progression: WARNING %zu of the game's load or spawn calls still open at a frame start (their returns not seen): cleared", g_inside.size());
    g_inside.clear();
}

void NewSession() {
    g_rankLines = g_passiveLines = g_adderLines = g_achievementLines = g_resourceLines = g_itemLines = g_noticeLines = g_gearLines = g_tickerLines = 0;
}

bool Install() {
    for (size_t i = 0; i < std::size(kBoundaryNames); ++i) {
        g_boundaries[i] = UObject::FindObject<UFunction>(kBoundaryNames[i]);
        if (!g_boundaries[i]) return Log("progression: WARNING the game's load or spawn function %s isn't found: not hooked", Narrow(kBoundaryNames[i]).c_str()), false;
    }
    g_grantExperience = UObject::FindObject<UFunction>(L"Function SFXGame.BioPlayerSquad.GrantExperience");
    if (!g_grantExperience) return Log("progression: WARNING BioPlayerSquad.GrantExperience isn't found: the host's grants' notices not sent"), false;
    g_endSkillGame = UObject::FindObject<UFunction>(L"Function SFXGame.BioSkillGame_Handler.EndSkillGame");
    if (!g_endSkillGame) return Log("progression: WARNING BioSkillGame_Handler.EndSkillGame isn't found: a bypass's omni-gel notice not sent"), false;
    g_clearNewFlags = UObject::FindObject<UFunction>(L"Function SFXGame.BioInventory.ClearNewItemFlags");
    g_bioWorld = ABioWorldInfo::StaticClass(), g_notifierClass = UBioEventNotifier::StaticClass();
    if (!g_clearNewFlags || !g_bioWorld || !g_notifierClass) return Log("progression: WARNING BioInventory.ClearNewItemFlags or the BioWorldInfo class isn't found: not hooked"), false;
    if (!bag::Install() || !gear::Install()) return false;
    if (!loaderguard::Available()) return Log("progression: WARNING no loader guard: player 2's talent writers not hooked"), false;
    uintptr_t const base = reinterpret_cast<uintptr_t>(GetModuleHandleW(nullptr));
    if (!g_scaleToRank) {
        std::vector<std::pair<uintptr_t, uintptr_t>> slots = {{kScaleToRankSlotRva, kScaleToRankRva}, {kAchievementSlotRva, kAchievementRva}, {kResIntSlotRva, kResIntRva},
                                                              {kResFloatSlotRva, kResFloatRva},     {kSubsumeResSlotRva, kSubsumeResRva},  {kEmptySlotRva, kEmptyRva},
                                                              {kAddSlotRva, kAddRva},               {kRemoveSlotRva, kRemoveRva},          {kSubsumeItemsSlotRva, kSubsumeItemsRva},
                                                              {kTickerItemsSlotRva, kTickerItemsRva}, {kTickerResSlotRva, kTickerResRva},
                                                              {kEquipSlotRva, kEquipRva},           {kUnequipSlotRva, kUnequipRva},
                                                              {kSetQuickSlotSlotRva, kSetQuickSlotRva}, {kClearQuickSlotSlotRva, kClearQuickSlotRva}};
        for (uintptr_t rva : kInstallSlotRvas) slots.push_back({rva, kInstallRva});
        for (uintptr_t rva : kUninstallSlotRvas) slots.push_back({rva, kUninstallRva});
        for (auto const& [slot, fn] : slots)
            if (reinterpret_cast<uintptr_t>(ReadSlot(slot)) != base + fn)
                return Log("progression: WARNING the slot at rva 0x%llx doesn't hold this build's 0x%llx: not hooked", static_cast<unsigned long long>(slot),
                           static_cast<unsigned long long>(fn)),
                       false;
        g_scaleToRank = reinterpret_cast<ScaleToRankFn>(base + kScaleToRankRva);
        g_achievement = reinterpret_cast<AchievementFn>(base + kAchievementRva);
        g_resInt = reinterpret_cast<ResIntFn>(base + kResIntRva), g_resFloat = reinterpret_cast<ResFloatFn>(base + kResFloatRva);
        g_subsumeRes = reinterpret_cast<SubsumeResFn>(base + kSubsumeResRva), g_empty = reinterpret_cast<EmptyFn>(base + kEmptyRva);
        g_add = reinterpret_cast<AddFn>(base + kAddRva), g_remove = reinterpret_cast<RemoveFn>(base + kRemoveRva);
        g_subsumeItems = reinterpret_cast<SubsumeItemsFn>(base + kSubsumeItemsRva);
        g_tickerItems = reinterpret_cast<TickerFn>(base + kTickerItemsRva), g_tickerRes = reinterpret_cast<TickerFn>(base + kTickerResRva);
        g_install = reinterpret_cast<InstallFn>(base + kInstallRva), g_uninstall = reinterpret_cast<UninstallFn>(base + kUninstallRva);
        g_equip = reinterpret_cast<EquipFn>(base + kEquipRva), g_unequip = reinterpret_cast<SlotFn>(base + kUnequipRva);
        g_setQuickSlot = reinterpret_cast<SetQuickSlotFn>(base + kSetQuickSlotRva), g_clearQuickSlot = reinterpret_cast<SlotFn>(base + kClearQuickSlotRva);
        bool ok = WriteSlot(kScaleToRankSlotRva, reinterpret_cast<void*>(&ScaleToRankHook)) && WriteSlot(kAchievementSlotRva, reinterpret_cast<void*>(&AchievementHook)) &&
                  WriteSlot(kResIntSlotRva, reinterpret_cast<void*>(&ResIntHook)) && WriteSlot(kResFloatSlotRva, reinterpret_cast<void*>(&ResFloatHook)) &&
                  WriteSlot(kSubsumeResSlotRva, reinterpret_cast<void*>(&SubsumeResHook)) && WriteSlot(kEmptySlotRva, reinterpret_cast<void*>(&EmptyHook)) &&
                  WriteSlot(kAddSlotRva, reinterpret_cast<void*>(&AddHook)) && WriteSlot(kRemoveSlotRva, reinterpret_cast<void*>(&RemoveHook)) &&
                  WriteSlot(kSubsumeItemsSlotRva, reinterpret_cast<void*>(&SubsumeItemsHook)) && WriteSlot(kTickerItemsSlotRva, reinterpret_cast<void*>(&TickerItemsHook)) &&
                  WriteSlot(kTickerResSlotRva, reinterpret_cast<void*>(&TickerResHook)) && WriteSlot(kEquipSlotRva, reinterpret_cast<void*>(&EquipHook)) &&
                  WriteSlot(kUnequipSlotRva, reinterpret_cast<void*>(&UnequipHook)) && WriteSlot(kSetQuickSlotSlotRva, reinterpret_cast<void*>(&SetQuickSlotHook)) &&
                  WriteSlot(kClearQuickSlotSlotRva, reinterpret_cast<void*>(&ClearQuickSlotHook));
        for (uintptr_t rva : kInstallSlotRvas) ok = ok && WriteSlot(rva, reinterpret_cast<void*>(&InstallXModHook));
        for (uintptr_t rva : kUninstallSlotRvas) ok = ok && WriteSlot(rva, reinterpret_cast<void*>(&UninstallXModHook));
        if (!ok) return Log("progression: WARNING a slot couldn't be written: not hooked"), false;
    }
    if (!WrapAll(std::make_index_sequence<std::size(g_adders)>{})) return Log("progression: WARNING the talent container's adders not all wrapped"), false;
    if (!wrap::Wrap(g_sort, &SortWrapper) || wrap::IndexMissed(g_sort)) return Log("progression: WARNING BioInventory.Sort not wrapped"), false;
    if (!wrap::Wrap(g_helmet, &HelmetWrapper) || wrap::IndexMissed(g_helmet)) return Log("progression: WARNING BioPawn.SetHeadGearVisiblePreference not wrapped"), false;
    if (!wrap::Wrap(g_passives, &PassivesWrapper) || wrap::IndexMissed(g_passives))
        return Log("progression: WARNING BioGamerProfile.AwardAllPassiveBonusTalents not wrapped"), false;
    Log("progression: player 2's own talent, resource, item and gear writers hooked (ScaleToRank, the achievement grant, %zu container adders, the squad "
        "inventory's four resource writers; the item lists' Add, Remove, SubsumeItems, Empty and Sort, both tickers, the X-mods' install and uninstall "
        "in %zu vtables, ClearNewItemFlags; the item interface's Equip, Unequip, SetQuickSlot and ClearQuickSlot, the helmet setter, the profile's "
        "passive bonus talents' award)",
        std::size(g_adders), std::size(kInstallSlotRvas));
    return true;
}

void Uninstall() {
    uintptr_t const base = reinterpret_cast<uintptr_t>(GetModuleHandleW(nullptr));
    if (g_scaleToRank && ReadSlot(kScaleToRankSlotRva) == reinterpret_cast<void*>(&ScaleToRankHook))
        WriteSlot(kScaleToRankSlotRva, reinterpret_cast<void*>(base + kScaleToRankRva));
    if (g_achievement && ReadSlot(kAchievementSlotRva) == reinterpret_cast<void*>(&AchievementHook))
        WriteSlot(kAchievementSlotRva, reinterpret_cast<void*>(base + kAchievementRva));
    std::vector<std::tuple<uintptr_t, void*, uintptr_t>> back = {
        {kResIntSlotRva, reinterpret_cast<void*>(&ResIntHook), kResIntRva},          {kResFloatSlotRva, reinterpret_cast<void*>(&ResFloatHook), kResFloatRva},
        {kSubsumeResSlotRva, reinterpret_cast<void*>(&SubsumeResHook), kSubsumeResRva}, {kEmptySlotRva, reinterpret_cast<void*>(&EmptyHook), kEmptyRva},
        {kAddSlotRva, reinterpret_cast<void*>(&AddHook), kAddRva},                   {kRemoveSlotRva, reinterpret_cast<void*>(&RemoveHook), kRemoveRva},
        {kSubsumeItemsSlotRva, reinterpret_cast<void*>(&SubsumeItemsHook), kSubsumeItemsRva},
        {kTickerItemsSlotRva, reinterpret_cast<void*>(&TickerItemsHook), kTickerItemsRva}, {kTickerResSlotRva, reinterpret_cast<void*>(&TickerResHook), kTickerResRva},
        {kEquipSlotRva, reinterpret_cast<void*>(&EquipHook), kEquipRva},             {kUnequipSlotRva, reinterpret_cast<void*>(&UnequipHook), kUnequipRva},
        {kSetQuickSlotSlotRva, reinterpret_cast<void*>(&SetQuickSlotHook), kSetQuickSlotRva},
        {kClearQuickSlotSlotRva, reinterpret_cast<void*>(&ClearQuickSlotHook), kClearQuickSlotRva}};
    for (uintptr_t rva : kInstallSlotRvas) back.push_back({rva, reinterpret_cast<void*>(&InstallXModHook), kInstallRva});
    for (uintptr_t rva : kUninstallSlotRvas) back.push_back({rva, reinterpret_cast<void*>(&UninstallXModHook), kUninstallRva});
    for (auto const& [slot, hook, original] : back)
        if (g_resInt && ReadSlot(slot) == hook) WriteSlot(slot, reinterpret_cast<void*>(base + original));
    for (Adder& a : g_adders) wrap::Unwrap(a.w);
    wrap::Unwrap(g_sort);
    wrap::Unwrap(g_helmet);
    wrap::Unwrap(g_passives);
}

}
