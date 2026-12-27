// Copyright © 2026 Konstantin Köppe and Dominik König (Mellow Fellows) and contributors (see CONTRIBUTORS)
// SPDX-License-Identifier: LicenseRef-MellowFellows-Noncommercial-1.0
// See LICENSE.md.
#include "hud_slots.hpp"

#include <windows.h>

#include <algorithm>
#include <array>
#include <cstdint>
#include <cstring>
#include <string>
#include <utility>

#include "LESDK/Headers.hpp"
#include "common/engine.hpp"
#include "core/base/log.hpp"
#include "core/base/loader_guard.hpp"
#include "core/ui/gfx.hpp"
#include "medigel.hpp"
#include "menu_lock.hpp"
#include "net.hpp"

using namespace mecoop;

namespace hud_slots {
namespace {

constexpr uintptr_t kHudVtableRvas[] = {0x1281c70, 0x12817f8};
constexpr size_t kSiftSlot = 0x3b8 / sizeof(void*);
constexpr uintptr_t kSiftRva = 0xb0f940;
constexpr size_t kDeriveIconSlot = 0x3d8 / sizeof(void*);
constexpr uintptr_t kDeriveIconRva = 0xb07700;
constexpr int kJenkinsFrame = 7;
constexpr int kWheelModes[] = {2, 3, 4};

struct PageNative {
    size_t offset;
    uintptr_t rva;
    char const* name;
};
constexpr PageNative kPageNatives[] = {
    {0x398, 0xb180e0, "UpdateWeaponSwitchWidget"}, {0x3f8, 0xb0a680, "PopulateGrenadePower"},
    {0x400, 0xb0aa90, "PopulateHealPower"},        {0x408, 0xb0ccb0, "PopulateWeaponAltPower"},
    {0x410, 0xb09fe0, "PopulateArmorEmitterPower"}, {0x418, 0xb0c490, "PopulatePowerFromPawn"},
    {0x420, 0xb0c820, "PopulatePowersFromPawn"},   {0x428, 0xb0a420, "PopulateCommandsFromPawn"},
};
constexpr size_t kPages = sizeof(kPageNatives) / sizeof(kPageNatives[0]);
constexpr size_t kPowerFromPawn = 5;

constexpr size_t kMappingSlot = 0x438 / sizeof(void*);
constexpr uintptr_t kMappingRva = 0xb11eb0;
constexpr size_t kBehaviorTypeSlot = 0x440 / sizeof(void*);
constexpr size_t kBarPercentSlot = 0x448 / sizeof(void*);
struct CallSite {
    uintptr_t at, target;
};
constexpr CallSite kIconCall{0xb12198, 0xac51d0};
constexpr CallSite kInventoryCall{0xb122f6, 0xb1af10};
constexpr CallSite kAttributeCall{0xb12310, 0xc35ed0};
constexpr uint8_t kMedigelSlot = 5;
constexpr uint8_t kNoResourceType = 9;

using SiftFn = uintptr_t(UBioSFHandler_HUD*);
using DeriveFn = int(UBioSFHandler_HUD*, int);
using PageFn = uintptr_t(UBioSFHandler_HUD*, APawn*, int);
using ItemFn = uintptr_t(UBioSFHandler_HUD*, APawn*, int, int);
SiftFn* g_sift = nullptr;
DeriveFn* g_derive = nullptr;
void* g_pageOriginal[kPages] = {};
using MappingFn = uintptr_t(UBioSFHandler_HUD*, uintptr_t, AController*, uintptr_t);
using IconFn = int(UBioPower*);
using BehaviorTypeFn = uint8_t(UBioSFHandler_HUD*, UBioPower*);
using BarPercentFn = int(UBioSFHandler_HUD*, uint32_t, UBioPower*);
using InventoryIntFn = int(ABioPlayerSquad*, uint8_t);
using AttributeFn = float(FBioComplexFloatStructAttribute const*);
MappingFn* g_mapping = nullptr;
IconFn* g_icon = nullptr;
InventoryIntFn* g_inventoryInt = nullptr;
AttributeFn* g_attribute = nullptr;
enum class Button : uint8_t { Unknown, Filled, Missing } g_button = Button::Unknown;
bool g_installed = false;

struct MedigelDraw {
    bool expected = false;
    std::string text;
    void* movie = nullptr;
};
MedigelDraw g_medigelDraw;
void* g_readyMovie = nullptr;
constexpr char kReadyToken[] = "_root.mecoopHudSlotsReady";
double const g_readyToken = static_cast<double>(GetTickCount64() % 1000000000ull) + 1;
bool g_medigelDiffered = false;
bool g_testNoFill = false;

bool MedigelText(int type, int count, std::string* out) {
    if (type == 6) return *out = std::to_string(std::max(std::min(count, 99), 0)), true;
    if (type != 1 && type != 3 && type != 4 && type != 5 && type != 7) return false;
    *out = count > -1 ? std::to_string(std::min(count, 99)) : std::string();
    return true;
}

void ExpectMedigel(UBioSFHandler_HUD* hud, int type, int count) {
    if (hud != menu_lock::HudHandler()) return;
    g_medigelDraw.movie = flash::Movie::Of(hud->oPanel).Raw();
    g_medigelDraw.expected = g_medigelDraw.movie && g_medigelDraw.movie == g_readyMovie && MedigelText(type, count, &g_medigelDraw.text);
}
constexpr char const* kMedigelText = "TeamBG.firstAid.equipMC.textMC.textBox.text";

struct {
    bool turned = false;
    APawn* companion = nullptr;
    bool applied = false;
    bool heldLogged = false;
    bool missingLogged = false;
    unsigned pagesLogged = 0;
    int shepardRole = 0;
} g_roles;

bool WriteSlot(void** slot, void* value) {
    DWORD old = 0;
    if (!VirtualProtect(slot, sizeof(void*), PAGE_READWRITE, &old)) return false;
    *slot = value;
    VirtualProtect(slot, sizeof(void*), old, &old);
    return true;
}

bool WheelOpen() {
    auto* pc = static_cast<ABioPlayerController*>(LocalPlayerController());
    if (!pc || !pc->IsA(ABioPlayerController::StaticClass()) || !pc->GameModeManager) return false;
    auto& modes = pc->GameModeManager->GameModes;
    for (int m : kWheelModes)
        if (m < static_cast<int>(modes.Count()) && modes.GetData()[m] && modes.GetData()[m]->bIsActive) return true;
    return false;
}

bool Turn(UBioSFHandler_HUD* hud, APawn* companion) {
    ABioPlayerSquad* squad = hud->m_oPlayerSquad;
    if (!squad || !companion) return false;
    int index = -1;
    for (int i = 0; i < static_cast<int>(squad->Members.Count()); ++i)
        if (squad->Members.GetData()[i].SquadMember == companion) index = i;
    int* field = index < 0 || index == hud->m_nShepardIndex ? nullptr
                 : index == hud->m_nHench1Index            ? &hud->m_nHench1Index
                 : index == hud->m_nHench2Index            ? &hud->m_nHench2Index
                                                           : nullptr;
    if (!field) {
        if (!g_roles.missingLogged) {
            g_roles.missingLogged = true;
            Log("hud: WARNING our companion holds no hench role (its squad index %d; roles %d %d %d): the roles stay the game's", index,
                hud->m_nShepardIndex, hud->m_nHench1Index, hud->m_nHench2Index);
        }
        return false;
    }
    g_roles.missingLogged = false;
    g_roles.shepardRole = field == &hud->m_nHench1Index ? 1 : 2;
    std::swap(hud->m_nShepardIndex, *field);
    return true;
}

uintptr_t SiftHook(UBioSFHandler_HUD* hud) {
    loaderguard::Frame guard;
    uintptr_t const result = g_sift(hud);
    bool const want = net::PlayingOurCompanion();
    APawn* const companion = want ? LocalPlayerController()->Pawn : nullptr;
    bool const changed = want != g_roles.turned || companion != g_roles.companion;
    if (!WheelOpen()) {
        if (changed) {
            Log("hud: the roles %s", want ? "turned: our companion in Shepard's role, Shepard in its place" : "are the game's");
            g_roles.pagesLogged = 0;
        }
        g_roles.turned = want, g_roles.companion = companion, g_roles.heldLogged = false;
    } else if (changed && !g_roles.heldLogged) {
        g_roles.heldLogged = true;
        Log("hud: WARNING the menu's layout held until no wheel is open (unreachable since a wheel pauses only while all have one open): the roles stay %s (now we'd want them %s)",
            g_roles.turned ? "turned" : "the game's", want ? "turned" : "the game's");
    }
    g_roles.applied = g_roles.turned && Turn(hud, g_roles.companion);
    if (!g_roles.applied) g_roles.shepardRole = 0;
    return result;
}

int TurnedPage(UBioSFHandler_HUD* hud, APawn* pawn, int page, size_t native) {
    ABioPlayerSquad* squad = hud->m_oPlayerSquad;
    if (!g_roles.applied || !pawn || !squad) return page;
    int const roles[3] = {hud->m_nShepardIndex, hud->m_nHench1Index, hud->m_nHench2Index};
    int const count = static_cast<int>(squad->Members.Count());
    for (int role = 0; role < 3; ++role) {
        if (roles[role] < 0 || roles[role] >= count || squad->Members.GetData()[roles[role]].SquadMember != pawn) continue;
        if (role != page && g_roles.pagesLogged < 24)
            ++g_roles.pagesLogged, Log("hud: %s page %d -> %d (%s)", kPageNatives[native].name, page, role, FullName(pawn).c_str());
        return role;
    }
    return page;
}

constexpr size_t kWeaponSwitch = 0, kPowersFromPawn = 6;
static_assert(kPageNatives[kWeaponSwitch].offset == 0x398 && kPageNatives[kPowersFromPawn].offset == 0x420, "the lock's two natives");

template <size_t I>
uintptr_t PageHook(UBioSFHandler_HUD* hud, APawn* pawn, int page) {
    loaderguard::Frame guard;
    int const turned = TurnedPage(hud, pawn, page, I);
    if constexpr (I == kWeaponSwitch || I == kPowersFromPawn) menu_lock::OnPage(hud, pawn, turned);
    return reinterpret_cast<PageFn*>(g_pageOriginal[I])(hud, pawn, turned);
}

uintptr_t ItemHook(UBioSFHandler_HUD* hud, APawn* pawn, int page, int n) {
    loaderguard::Frame guard;
    return reinterpret_cast<ItemFn*>(g_pageOriginal[kPowerFromPawn])(hud, pawn, TurnedPage(hud, pawn, page, kPowerFromPawn), n);
}

template <size_t... I>
std::array<void*, kPages> PageHooks(std::index_sequence<I...>) {
    return {(I == kPowerFromPawn ? reinterpret_cast<void*>(&ItemHook) : reinterpret_cast<void*>(&PageHook<I>))...};
}

int DeriveIconHook(UBioSFHandler_HUD* hud, int ref) {
    loaderguard::Frame guard;
    int const frame = g_derive(hud, ref);
    return g_roles.applied && frame < 0 ? kJenkinsFrame : frame;
}

uintptr_t MappingHook(UBioSFHandler_HUD* hud, uintptr_t slot, AController* controller, uintptr_t target) {
    loaderguard::Frame guard;
    uintptr_t const result = g_mapping(hud, slot, controller, target);
    if (static_cast<uint8_t>(slot) != kMedigelSlot) return result;
    g_medigelDraw = {};
    if (!hud->m_bSquadWidgetOn || !controller || !controller->Pawn || !controller->Pawn->IsA(ABioPawn::StaticClass()) || !net::ClientInSession())
        return result;
    FCustomMappingDisplayInfo* entry = nullptr;
    for (FCustomMappingDisplayInfo& e : hud->m_lstMappedPowers)
        if (e.eMapSlot == kMedigelSlot) entry = &e;
    if (!entry) return result;
    if (entry->nBarBehaviorType != 0) {
        ExpectMedigel(hud, entry->nBarBehaviorType, entry->nQtyConsumable);
        return result;
    }
    UBioPower* const power = medigel::DisplayHealPower();
    if (!power) {
        if (g_button != Button::Missing) g_button = Button::Missing, Log("hud: the medi-gel button without Shepard's heal power: the game's no-power look");
        return result;
    }
    auto** const vtable = *reinterpret_cast<void***>(hud);
    uint8_t const type = reinterpret_cast<BehaviorTypeFn*>(vtable[kBehaviorTypeSlot])(hud, power);
    bool const counted = power->m_eRequiredResourceType != kNoResourceType && hud->m_oPlayerSquad;
    int const count = counted ? g_inventoryInt(hud->m_oPlayerSquad, power->m_eRequiredResourceType) : -1;
    ExpectMedigel(hud, type, count);
    if (g_testNoFill) return result;
    entry->nIconRef = g_icon(power);
    entry->nBarBehaviorType = type;
    entry->nBarPercentage = reinterpret_cast<BarPercentFn*>(vtable[kBarPercentSlot])(hud, type, power);
    if (counted) {
        entry->nQtyConsumable = count;
        entry->nActivatable = entry->nQtyConsumable >= static_cast<int>(g_attribute(&power->m_RequiredResource)) ? 1 : 0;
    } else {
        entry->nQtyConsumable = -1, entry->nActivatable = 1;
    }
    if (g_button != Button::Filled)
        g_button = Button::Filled, Log("hud: the medi-gel button filled from Shepard's copy's heal power: bar type %d at %d, count %d, activatable %d", type,
                                       entry->nBarPercentage, entry->nQtyConsumable, entry->nActivatable);
    return result;
}

uintptr_t CallTarget(uintptr_t base, CallSite const& c) {
    auto const* p = reinterpret_cast<unsigned char const*>(base + c.at);
    int32_t rel = 0;
    memcpy(&rel, p + 1, sizeof rel);
    return p[0] == 0xe8 ? base + c.at + 5 + rel : 0;
}

}

void FrameStart() {
    if (!net::ClientInSession()) return;
    flash::Movie const movie = menu_lock::HudMovie();
    if (!movie || (movie.Raw() == g_readyMovie && movie.Number(kReadyToken, -1) == g_readyToken)) return;
    if (movie.Raw() == g_readyMovie) g_readyMovie = nullptr, g_medigelDraw = {};
    if (movie.Defined("UpdateCustomButtons")) movie.Set(kReadyToken, flash::Value(g_readyToken)), g_readyMovie = movie.Raw();
}

int ShepardRole() {
    return net::ClientInSession() && g_roles.applied ? g_roles.shepardRole : 0;
}

int RoleOf(APawn* pawn) {
    if (!pawn || (net::ClientInSession() && !g_roles.applied)) return 0;
    UBioSFHandler_HUD* hud = menu_lock::HudHandler();
    ABioPlayerSquad* squad = hud ? hud->m_oPlayerSquad : nullptr;
    if (!squad) return 0;
    int index = -1;
    for (int i = 0; i < static_cast<int>(squad->Members.Count()); ++i)
        if (squad->Members.GetData()[i].SquadMember == pawn) index = i;
    if (index < 0 || index == hud->m_nShepardIndex) return 0;
    return index == hud->m_nHench1Index ? 1 : index == hud->m_nHench2Index ? 2 : 0;
}

void OnMapLoadEntry() {
    g_medigelDraw = {}, g_readyMovie = nullptr;
    if (g_testNoFill) g_testNoFill = false, Log("hud test: our medi-gel fill back at the map load");
}

bool MedigelCheckDiffers() {
    flash::Movie const movie = menu_lock::HudMovie();
    bool const compared = g_medigelDraw.expected && g_medigelDraw.movie && movie && movie.Raw() == g_medigelDraw.movie && net::ClientInSession();
    std::string shown;
    if (compared) {
        flash::Value v;
        shown = movie.Get(kMedigelText, &v) ? v.Text() : std::string("(none)");
    }
    bool const differs = compared && shown != g_medigelDraw.text;
    if (differs && !g_medigelDiffered)
        Log("net join:   ui: the HUD's medi-gel count shows \"%s\", its last draw's count \"%s\"", shown.c_str(), g_medigelDraw.text.c_str());
    else if (!differs && g_medigelDiffered)
        Log(compared ? "hud: the HUD's medi-gel count shows its last draw's count again" : "hud: the HUD's medi-gel count no longer compared (no draw of ours to compare since)");
    g_medigelDiffered = differs;
    return differs;
}

void Command(std::string const& arg) {
    if (arg == "test nofill on" || arg == "test nofill off") {
        g_testNoFill = arg == "test nofill on";
        Log("hud test: our medi-gel fill %s", g_testNoFill ? "off until the next map load (the count's text keeps its last value)" : "back");
    } else if (arg.empty() || arg == "status") {
        flash::Movie const movie = menu_lock::HudMovie();
        UBioSFHandler_HUD* hud = menu_lock::HudHandler();
        Log("hud: status medigel expected %d count \"%s\" movie %s text \"%s\" differed %d nofill %d platform %d", g_medigelDraw.expected ? 1 : 0,
            g_medigelDraw.text.c_str(), g_medigelDraw.movie && movie.Raw() == g_medigelDraw.movie ? "drawn" : g_medigelDraw.movie ? "another" : "none",
            movie ? movie.Text(kMedigelText).c_str() : "", g_medigelDiffered ? 1 : 0, g_testNoFill ? 1 : 0,
            hud && hud->oPanel ? static_cast<int>(hud->oPanel->mPlatform) : -1);
    } else {
        Log("hud: usage: hud [status] | hud test nofill on|off");
    }
}

bool Install() {
    uintptr_t const base = reinterpret_cast<uintptr_t>(GetModuleHandleW(nullptr));
    if (!loaderguard::Available()) return false;
    for (uintptr_t rva : kHudVtableRvas) {
        auto** vtable = reinterpret_cast<void**>(base + rva);
        if (reinterpret_cast<uintptr_t>(vtable[kSiftSlot]) != base + kSiftRva || reinterpret_cast<uintptr_t>(vtable[kDeriveIconSlot]) != base + kDeriveIconRva ||
            reinterpret_cast<uintptr_t>(vtable[kMappingSlot]) != base + kMappingRva)
            return false;
        for (PageNative const& p : kPageNatives)
            if (reinterpret_cast<uintptr_t>(vtable[p.offset / sizeof(void*)]) != base + p.rva) return false;
    }
    for (CallSite const& c : {kIconCall, kInventoryCall, kAttributeCall})
        if (CallTarget(base, c) != base + c.target) return Log("hud: WARNING UpdateCustomMappingWidget's call at 0x%llx isn't this build's", c.at), false;
    g_sift = reinterpret_cast<SiftFn*>(base + kSiftRva);
    g_mapping = reinterpret_cast<MappingFn*>(base + kMappingRva);
    g_icon = reinterpret_cast<IconFn*>(base + kIconCall.target);
    g_inventoryInt = reinterpret_cast<InventoryIntFn*>(base + kInventoryCall.target);
    g_attribute = reinterpret_cast<AttributeFn*>(base + kAttributeCall.target);
    g_derive = reinterpret_cast<DeriveFn*>(base + kDeriveIconRva);
    for (size_t i = 0; i < kPages; ++i) g_pageOriginal[i] = reinterpret_cast<void*>(base + kPageNatives[i].rva);
    static auto const kHooks = PageHooks(std::make_index_sequence<kPages>());
    for (uintptr_t rva : kHudVtableRvas) {
        auto** vtable = reinterpret_cast<void**>(base + rva);
        WriteSlot(&vtable[kSiftSlot], reinterpret_cast<void*>(&SiftHook));
        WriteSlot(&vtable[kDeriveIconSlot], reinterpret_cast<void*>(&DeriveIconHook));
        WriteSlot(&vtable[kMappingSlot], reinterpret_cast<void*>(&MappingHook));
        for (size_t i = 0; i < kPages; ++i) WriteSlot(&vtable[kPageNatives[i].offset / sizeof(void*)], kHooks[i]);
    }
    g_roles = {};
    g_button = Button::Unknown;
    g_medigelDraw = {}, g_readyMovie = nullptr, g_medigelDiffered = false, g_testNoFill = false;
    g_installed = true;
    Log("hud: the sift, the face, the medi-gel button and the %zu page natives hooked", kPages);
    return true;
}

void Uninstall() {
    if (!g_installed) return;
    uintptr_t const base = reinterpret_cast<uintptr_t>(GetModuleHandleW(nullptr));
    for (uintptr_t rva : kHudVtableRvas) {
        auto** vtable = reinterpret_cast<void**>(base + rva);
        WriteSlot(&vtable[kSiftSlot], reinterpret_cast<void*>(g_sift));
        WriteSlot(&vtable[kDeriveIconSlot], reinterpret_cast<void*>(g_derive));
        WriteSlot(&vtable[kMappingSlot], reinterpret_cast<void*>(g_mapping));
        for (size_t i = 0; i < kPages; ++i) WriteSlot(&vtable[kPageNatives[i].offset / sizeof(void*)], g_pageOriginal[i]);
    }
    g_installed = false;
}

}
