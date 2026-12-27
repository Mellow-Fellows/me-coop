// Copyright © 2026 Konstantin Köppe and Dominik König (Mellow Fellows) and contributors (see CONTRIBUTORS)
// SPDX-License-Identifier: LicenseRef-MellowFellows-Noncommercial-1.0
// See LICENSE.md.
#include "gear.hpp"

#include <windows.h>

#include <vector>

#include "bag.hpp"
#include "common/engine.hpp"
#include "core/base/log.hpp"
#include "core/base/objref.hpp"

using namespace mecoop;

namespace gear {

namespace {

namespace proto = mecoop::proto;
using Item = proto::ProgressionLiveItem;

UClass* g_ranged = nullptr;
UClass* g_appearance = nullptr;
UFunction* g_initialize = nullptr;

double NowUs() {
    static LARGE_INTEGER const f = [] {
        LARGE_INTEGER q;
        QueryPerformanceFrequency(&q);
        return q;
    }();
    LARGE_INTEGER c;
    QueryPerformanceCounter(&c);
    return static_cast<double>(c.QuadPart) * 1e6 / static_cast<double>(f.QuadPart);
}

Item NullItem() {
    Item it;
    it.flags = proto::kItemNull;
    return it;
}

UBioItem* WeaponItem(UBioEquipment* e, int slot) {
    ABioWeapon* w = e->m_QuickSlotArray[slot];
    return w ? w->m_oItem : nullptr;
}

int Helmet(ABioPawn* pawn) {
    UBioInterface_Appearance* a = pawn->m_oBehavior ? pawn->m_oBehavior->m_oAppearanceType : nullptr;
    if (!a || !g_appearance || !a->IsA(g_appearance)) return -1;
    return static_cast<UBioInterface_Appearance_Pawn*>(a)->m_bHeadGearVisiblePreference ? 1 : 0;
}

bool SameItems(std::vector<Item> const& a, std::vector<Item> const& b) {
    if (a.size() != b.size()) return false;
    for (size_t i = 0; i < a.size(); ++i)
        if (!bag::SameValue(a[i], b[i])) return false;
    return true;
}

uint32_t Fnv(uint32_t h, void const* data, size_t size) {
    auto const* p = static_cast<uint8_t const*>(data);
    for (size_t i = 0; i < size; ++i) h = (h ^ p[i]) * 16777619u;
    return h;
}

std::string ItemText(Item const& it) {
    if (it.flags & proto::kItemNull) return "-";
    std::string out = std::to_string(it.id) + "/" + std::to_string(it.sophistication) + "/" + std::to_string(it.manufacturer);
    if (!it.mods.empty()) out += "+" + std::to_string(it.mods.size());
    if (it.flags & proto::kItemJunk) out += "j";
    if (it.flags & proto::kItemNew) out += "n";
    return out;
}

int InterfaceCall(UBioPawnItemInterface* iface, wchar_t const* name, int slot, int index) {
    if (!wcscmp(name, L"SetQuickSlot")) {
        UBioPawnItemInterface_execSetQuickSlot_Parms p{};
        p.Type = static_cast<unsigned char>(slot), p.nInvItem = index;
        CallFunction(iface, name, &p, true);
        return p.ReturnValue;
    }
    if (!wcscmp(name, L"Equip")) {
        UBioPawnItemInterface_execEquip_Parms p{};
        p.nItemIndex = index;
        CallFunction(iface, name, &p, true);
        return p.ReturnValue;
    }
    if (!wcscmp(name, L"ClearQuickSlot")) {
        UBioPawnItemInterface_execClearQuickSlot_Parms p{};
        p.Type = static_cast<unsigned char>(slot);
        CallFunction(iface, name, &p, true);
        return p.ReturnValue;
    }
    UBioPawnItemInterface_execUnequip_Parms p{};
    p.eSlot = static_cast<unsigned char>(slot);
    CallFunction(iface, name, &p, true);
    return p.ReturnValue;
}

struct Made {
    ObjRef<ABioWeaponRanged> weapon;
    ObjRef<UBioItem> item;
};
std::vector<Made> g_made;
struct Open {
    FFrame* stack;
    ABioWeaponRanged* weapon;
    USFXWeaponStatsBase* before;
};
std::vector<Open> g_open;
unsigned g_recordLines = 0;

}

bool Install() {
    g_ranged = ABioWeaponRanged::StaticClass(), g_appearance = UBioInterface_Appearance_Pawn::StaticClass();
    g_initialize = UObject::FindObject<UFunction>(L"Function SFXGame.BioWeaponRanged.InitializeWeapon");
    if (!g_ranged || !g_appearance || !g_initialize)
        return Log("gear: WARNING BioWeaponRanged, its InitializeWeapon or BioInterface_Appearance_Pawn isn't found: the gear isn't synced"), false;
    return true;
}

void Read(ABioPawn* pawn, proto::ProgressionMember* m) {
    m->equipment.clear(), m->weapons.clear();
    UBioEquipment* e = pawn && pawn->m_oBehavior ? pawn->m_oBehavior->m_oEquipment : nullptr;
    int const helmet = pawn ? Helmet(pawn) : -1;
    m->helmet = helmet > 0 ? 1 : 0;
    if (!e) return;
    for (int k = 1; k <= static_cast<int>(proto::kProgressionGearSlots); ++k) m->equipment.push_back(e->m_aEquipped[k] ? bag::ItemOf(e->m_aEquipped[k]) : NullItem());
    for (int k = 0; k < static_cast<int>(proto::kProgressionGearSlots); ++k) {
        UBioItem* item = WeaponItem(e, k);
        m->weapons.push_back(item ? bag::ItemOf(item) : NullItem());
    }
}

bool Same(proto::ProgressionMember const& a, proto::ProgressionMember const& b) {
    return a.helmet == b.helmet && SameItems(a.equipment, b.equipment) && SameItems(a.weapons, b.weapons);
}

uint32_t Fold(uint32_t h, proto::ProgressionMember const& m) {
    h = Fnv(h, &m.helmet, sizeof m.helmet);
    for (auto const* slots : {&m.equipment, &m.weapons}) {
        uint32_t const n = static_cast<uint32_t>(slots->size());
        h = Fnv(h, &n, sizeof n);
        for (Item const& it : *slots) {
            int32_t const ints[] = {it.id, it.manufacturer, it.plotConditional, it.flags, it.sophistication};
            h = Fnv(h, ints, sizeof ints);
            for (proto::ProgressionLiveMod const& x : it.mods) {
                int32_t const mints[] = {x.slot, x.id, x.manufacturer, x.plotConditional, x.sophistication};
                h = Fnv(h, mints, sizeof mints);
            }
        }
    }
    return h;
}

std::string Text(proto::ProgressionMember const& m) {
    std::string out = "equipment";
    for (Item const& it : m.equipment) out += " " + ItemText(it);
    out += "; weapons";
    for (size_t i = 0; i < m.weapons.size(); ++i) out += " " + ItemText(m.weapons[i]);
    return out + "; helmet " + std::to_string(m.helmet);
}

std::string Apply(ABioPawn* pawn, proto::ProgressionMember const& host, Done* d) {
    double const t0 = NowUs();
    *d = {};
    struct End {
        Done* d;
        double t0;
        ~End() { d->us = NowUs() - t0; }
    } end{d, t0};
    UBioPawnBehavior* b = pawn ? pawn->m_oBehavior : nullptr;
    UBioEquipment* e = b ? b->m_oEquipment : nullptr;
    UBioPawnItemInterface* iface = b ? b->m_oItemInterface : nullptr;
    int const helmet = pawn ? Helmet(pawn) : -1;
    if (helmet >= 0 && helmet != host.helmet) {
        ABioPawn_execSetHeadGearVisiblePreference_Parms p{};
        p.B = host.helmet ? 1 : 0;
        CallFunction(pawn, L"SetHeadGearVisiblePreference", &p, true);
        ++d->helmet;
        if (Helmet(pawn) != host.helmet) return "SetHeadGearVisiblePreference(" + std::to_string(host.helmet) + ") left our helmet preference " + std::to_string(Helmet(pawn));
    }
    if (host.equipment.size() != proto::kProgressionGearSlots || host.weapons.size() != proto::kProgressionGearSlots) {
        if (host.equipment.empty() && host.weapons.empty()) return {};
        return "the host's section holds " + std::to_string(host.equipment.size()) + " equipment and " + std::to_string(host.weapons.size()) + " weapon slots";
    }
    if (!e || !iface) return "no equipment or item interface of ours";
    UBioInventory* inv = bag::InventoryOf(b);
    if (!inv) return "no inventory of ours";
    auto one = [&](bool weapon, int k, Item const& h) -> std::string {
        auto ours = [&] { return weapon ? WeaponItem(e, k) : e->m_aEquipped[k]; };
        char const* const what = weapon ? "weapon slot " : "equipment slot ";
        UBioItem* item = ours();
        if (h.flags & proto::kItemNull) {
            if (!item) return ++d->kept, std::string();
            InterfaceCall(iface, weapon ? L"ClearQuickSlot" : L"Unequip", k, 0);
            ++d->cleared, d->bagTouched = true;
            return ours() ? std::string(weapon ? "ClearQuickSlot(" : "Unequip(") + std::to_string(k) + ") left our item in the slot" : std::string();
        }
        if (item && bag::SameItem(item, h)) return ++d->kept, std::string();
        if (item) {
            Item mine = bag::ItemOf(item);
            mine.flags = h.flags;
            if (bag::SameValue(mine, h)) {
                item->m_bNewInInventory = h.flags & proto::kItemNew ? 1 : 0;
                item->bJunkItem = h.flags & proto::kItemJunk ? 1 : 0;
                return ++d->flags, std::string();
            }
        }
        int index = bag::FindExact(inv, h);
        if (index < 0) {
            std::string why;
            UBioItem* made = bag::Make(h, inv, &why);
            if (!made) return std::string(what) + std::to_string(k) + ": " + why;
            UBioInventory_execAdd_Parms a{};
            a.Item = made;
            CallFunction(inv, L"Add", &a, true);
            if (a.ReturnValue < 0) return std::string(what) + std::to_string(k) + ": the made item's Add refused";
            index = a.ReturnValue, ++d->made;
        }
        InterfaceCall(iface, weapon ? L"SetQuickSlot" : L"Equip", k, index);
        ++d->swapped, d->bagTouched = true;
        UBioItem* now = ours();
        if (!now || !bag::SameItem(now, h))
            return std::string(weapon ? "SetQuickSlot(" : "Equip(") + std::to_string(index) + ") left our " + what + std::to_string(k) + " " +
                   (now ? ItemText(bag::ItemOf(now)) : std::string("empty")) + ", the host's " + ItemText(h);
        return std::string();
    };
    for (int k = 1; k <= static_cast<int>(proto::kProgressionGearSlots); ++k)
        if (std::string const why = one(false, k, host.equipment[k - 1]); !why.empty()) return why;
    for (int k = 0; k < static_cast<int>(proto::kProgressionGearSlots); ++k)
        if (std::string const why = one(true, k, host.weapons[k]); !why.empty()) return why;
    return {};
}

bool StatsFromItem(ABioWeaponRanged* weapon) {
    if (!weapon || !weapon->Stats) return false;
    for (Made const& m : g_made)
        if (m.weapon.Is(weapon)) return m.item.Is(weapon->m_oItem);
    return false;
}

void OnScriptCall(UObject* self, FFrame* stack) {
    if (!g_initialize || !stack || stack->Node != g_initialize || !self || !self->IsA(g_ranged)) return;
    auto* w = static_cast<ABioWeaponRanged*>(self);
    g_open.push_back({stack, w, w->Stats});
}

void OnScriptReturn(UObject*, FFrame* stack) {
    if (g_open.empty() || g_open.back().stack != stack) return;
    Open const o = g_open.back();
    g_open.pop_back();
    if (!o.weapon->Stats || o.weapon->Stats == o.before) return;
    for (Made& m : g_made)
        if (m.weapon.Is(o.weapon)) return void(m.item = o.weapon->m_oItem);
    g_made.push_back({o.weapon, o.weapon->m_oItem});
    if (g_recordLines++ < 20) Log("gear: %s's Stats made from its item (InitializeWeapon): %s", FullName(o.weapon).c_str(), FullName(o.weapon->m_oItem).c_str());
}

void FrameStart() {
    if (!g_open.empty()) {
        Log("gear: WARNING %zu InitializeWeapon calls still open at a frame start (their returns not seen): dropped", g_open.size());
        g_open.clear();
    }
    if (g_made.size() > 32)
        for (size_t i = g_made.size(); i-- > 0;)
            if (!g_made[i].weapon.Held()) g_made.erase(g_made.begin() + static_cast<std::ptrdiff_t>(i));
}

}
