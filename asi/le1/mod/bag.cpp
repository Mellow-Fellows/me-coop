// Copyright © 2026 Konstantin Köppe and Dominik König (Mellow Fellows) and contributors (see CONTRIBUTORS)
// SPDX-License-Identifier: LicenseRef-MellowFellows-Noncommercial-1.0
// See LICENSE.md.
#include "bag.hpp"

#include <windows.h>

#include <algorithm>
#include <cstring>

#include "common/engine.hpp"
#include "core/base/log.hpp"

using namespace mecoop;

namespace bag {

namespace {

namespace proto = mecoop::proto;

UClass* g_sophisticated = nullptr;
UClass* g_xmoddable = nullptr;
UClass* g_xmod = nullptr;
UClass* g_world = nullptr;
UClass* g_pawn = nullptr;
UClass* g_playerSquad = nullptr;
UObject* g_importer = nullptr;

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

ABioWorldInfo* World() {
    APlayerController* pc = LocalPlayerController();
    return pc && pc->WorldInfo && g_world && pc->WorldInfo->IsA(g_world) ? static_cast<ABioWorldInfo*>(pc->WorldInfo) : nullptr;
}

struct Fields {
    int32_t id = 0, maker = 0, plot = 0;
    uint8_t flags = 0, soph = 0;
};
Fields FieldsOf(UBioItem* item) {
    Fields f;
    if (!item) return f.flags = proto::kItemNull, f;
    f.id = item->m_nID, f.plot = item->m_plotConditionalID;
    f.flags = static_cast<uint8_t>((item->m_bNewInInventory ? proto::kItemNew : 0) | (item->bJunkItem ? proto::kItemJunk : 0));
    if (item->IsA(g_sophisticated)) {
        auto* s = static_cast<UBioItemSophisticated*>(item);
        f.maker = s->m_manufacturer, f.soph = s->m_eSophistication;
    }
    return f;
}

template <class F>
void ForEachSlot(UBioItem* item, F&& f) {
    if (!item || !item->IsA(g_xmoddable)) return;
    auto* x = static_cast<UBioItemXModdable*>(item);
    int v = 0;
    for (unsigned s = 0; s < x->m_slotSpecs.Count(); ++s) {
        FBioItemXModdableSlotSpec const& spec = x->m_slotSpecs.GetData()[s];
        int before = 0;
        for (unsigned e = 0; e < s; ++e)
            if (x->m_slotSpecs.GetData()[e].m_type == spec.m_type) before += static_cast<int>(x->m_slotSpecs.GetData()[e].m_xMods.Count());
        for (unsigned k = 0; k < spec.m_xMods.Count(); ++k, ++v) f(v, spec.m_type, before + static_cast<int>(k), spec.m_xMods.GetData()[k]);
    }
}

bool SameMod(UBioItem* mod, proto::ProgressionLiveMod const& h) {
    Fields const f = FieldsOf(mod);
    return mod && f.id == h.id && f.maker == h.manufacturer && f.plot == h.plotConditional && f.soph == h.sophistication;
}

}

bool SameItem(UBioItem* item, Item const& h) {
    Fields const f = FieldsOf(item);
    if (f.flags != h.flags || f.id != h.id || f.maker != h.manufacturer || f.plot != h.plotConditional || f.soph != h.sophistication) return false;
    size_t next = 0;
    bool same = true;
    ForEachSlot(item, [&](int v, int, int, UBioItemXMod* m) {
        if (!same || !m) return;
        if (next >= h.mods.size() || h.mods[next].slot != v || !SameMod(m, h.mods[next])) same = false;
        ++next;
    });
    return same && next == h.mods.size();
}

namespace {

bool SameBase(UBioItem* item, Item const& h) {
    Fields const f = FieldsOf(item);
    return item && !(h.flags & proto::kItemNull) && f.id == h.id && f.maker == h.manufacturer && f.plot == h.plotConditional && f.soph == h.sophistication;
}

uint32_t Fnv(uint32_t h, void const* data, size_t size) {
    auto const* p = static_cast<uint8_t const*>(data);
    for (size_t i = 0; i < size; ++i) h = (h ^ p[i]) * 16777619u;
    return h;
}

UBioItem* LoadGameItem(int32_t id, uint8_t soph, int32_t maker, UBioInventory* outer) {
    UBioItemImporter_execLoadGameItem_Parms p{};
    p.nID = id, p.sophistication = soph, p.nmPackage = SFXName("None", 0), p.InOuter = outer, p.manuID = maker;
    CallFunction(g_importer, L"LoadGameItem", &p, true);
    return p.ReturnValue;
}

}

Item ItemOf(UBioItem* item) {
    Fields const f = FieldsOf(item);
    Item it;
    it.id = f.id, it.manufacturer = f.maker, it.plotConditional = f.plot, it.flags = f.flags, it.sophistication = f.soph;
    ForEachSlot(item, [&](int v, int, int, UBioItemXMod* m) {
        if (!m || v > 0xff || it.mods.size() >= proto::kMaxProgressionLiveMods) return;
        Fields const mf = FieldsOf(m);
        it.mods.push_back({static_cast<uint8_t>(v), mf.id, mf.maker, mf.plot, mf.soph});
    });
    return it;
}

bool SameValue(Item const& a, Item const& b) {
    if (a.id != b.id || a.manufacturer != b.manufacturer || a.plotConditional != b.plotConditional || a.flags != b.flags || a.sophistication != b.sophistication ||
        a.mods.size() != b.mods.size())
        return false;
    for (size_t i = 0; i < a.mods.size(); ++i)
        if (a.mods[i].slot != b.mods[i].slot || a.mods[i].id != b.mods[i].id || a.mods[i].manufacturer != b.mods[i].manufacturer ||
            a.mods[i].plotConditional != b.mods[i].plotConditional || a.mods[i].sophistication != b.mods[i].sophistication)
            return false;
    return true;
}

int FindExact(UBioInventory* inv, Item const& host) {
    for (unsigned i = 0; inv && i < inv->m_aItem.Count(); ++i)
        if (UBioItem* item = inv->m_aItem.GetData()[i]; item && SameItem(item, host)) return static_cast<int>(i);
    return -1;
}

UBioItem* Make(Item const& host, UBioInventory* outer, std::string* why) {
    if (!g_importer) return *why = "no item importer", nullptr;
    UBioItem* item = LoadGameItem(host.id, host.sophistication, host.manufacturer, outer);
    if (!item) return *why = "LoadGameItem(" + std::to_string(host.id) + ", " + std::to_string(host.sophistication) + ", maker " + std::to_string(host.manufacturer) + ") gave None", nullptr;
    item->m_plotConditionalID = host.plotConditional;
    item->m_bNewInInventory = host.flags & proto::kItemNew ? 1 : 0;
    item->bJunkItem = host.flags & proto::kItemJunk ? 1 : 0;
    for (proto::ProgressionLiveMod const& x : host.mods) {
        int type = -1, index = -1;
        ForEachSlot(item, [&](int v, int t, int k, UBioItemXMod*) {
            if (v == x.slot) type = t, index = k;
        });
        if (index < 0) return *why = "the host's mod at slot " + std::to_string(x.slot) + " has no slot of ours", nullptr;
        UBioItem* mod = LoadGameItem(x.id, x.sophistication, x.manufacturer, outer);
        if (!mod || !mod->IsA(g_xmod)) return *why = "LoadGameItem of the host's mod " + std::to_string(x.id) + " gave " + (mod ? "no X-mod" : "None"), nullptr;
        mod->m_plotConditionalID = x.plotConditional;
        if (static_cast<UBioItemXMod*>(mod)->m_type != type)
            return *why = "the host's mod " + std::to_string(x.id) + " is of type " + std::to_string(static_cast<UBioItemXMod*>(mod)->m_type) + ", its slot of type " + std::to_string(type), nullptr;
        UBioItemXModdable_execInstallXMod_Parms p{};
        p.xMod = static_cast<UBioItemXMod*>(mod), p.Index = index;
        CallFunction(item, L"InstallXMod", &p, true);
        if (p.ReturnValue != index) return *why = "InstallXMod(mod " + std::to_string(x.id) + ", " + std::to_string(index) + ") gave " + std::to_string(p.ReturnValue), nullptr;
    }
    return item;
}

UBioInventory* InventoryOf(UBioPawnBehavior* behaviour) {
    if (!behaviour) return nullptr;
    ABioBaseSquad* squad = behaviour->Squad;
    return squad && g_playerSquad && squad->IsA(g_playerSquad) ? static_cast<ABioPlayerSquad*>(squad)->m_Inventory : behaviour->m_oInventory;
}

bool Install() {
    g_sophisticated = UBioItemSophisticated::StaticClass(), g_xmoddable = UBioItemXModdable::StaticClass(), g_xmod = UBioItemXMod::StaticClass();
    g_world = ABioWorldInfo::StaticClass(), g_pawn = ABioPawn::StaticClass(), g_playerSquad = ABioPlayerSquad::StaticClass();
    UClass* importer = UBioItemImporter::StaticClass();
    g_importer = importer ? importer->ClassDefaultObject : nullptr;
    if (!g_sophisticated || !g_xmoddable || !g_xmod || !g_world || !g_pawn || !g_playerSquad || !g_importer)
        return Log("bag: WARNING an item class or BioItemImporter's default isn't loaded: the bag and the pending loot aren't synced"), false;
    return true;
}

UBioInventory* Bag() {
    ABioWorldInfo* w = World();
    return w && w->m_playerSquad ? w->m_playerSquad->m_Inventory : nullptr;
}

UBioInventory* Pending() {
    ABioWorldInfo* w = World();
    return w ? w->m_oPendingLoot : nullptr;
}

UBioInventory* Momentary() {
    ABioWorldInfo* w = World();
    return w ? w->m_oMomentaryLoot : nullptr;
}

bool InMomentary(UObject* item) {
    UBioInventory* m = item ? Momentary() : nullptr;
    for (unsigned i = 0; m && i < m->m_aItem.Count(); ++i)
        if (m->m_aItem.GetData()[i] == item) return true;
    return false;
}

bool Synced(UObject* inventory) {
    return inventory && (inventory == Bag() || inventory == Pending());
}

bool HeldBySquad(UObject* item) {
    if (!item) return false;
    for (UBioInventory* inv : {Bag(), Pending()})
        for (unsigned i = 0; inv && i < inv->m_aItem.Count(); ++i)
            if (inv->m_aItem.GetData()[i] == item) return true;
    ABioWorldInfo* w = World();
    ABioPlayerSquad* squad = w ? w->m_playerSquad : nullptr;
    for (unsigned i = 0; squad && i < squad->Members.Count(); ++i) {
        APawn* p = squad->Members.GetData()[i].SquadMember;
        UBioPawnBehavior* b = p && p->IsA(g_pawn) ? static_cast<ABioPawn*>(p)->m_oBehavior : nullptr;
        UBioEquipment* e = b ? b->m_oEquipment : nullptr;
        if (!e) continue;
        for (UBioItemEquippable* equipped : e->m_aEquipped)
            if (equipped == item) return true;
        for (ABioWeapon* weapon : e->m_QuickSlotArray)
            if (weapon && weapon->m_oItem == item) return true;
    }
    return false;
}

bool Read(UBioInventory* inv, List* out, std::string* why) {
    out->clear();
    if (!inv) return true;
    unsigned const n = inv->m_aItem.Count();
    if (n > proto::kMaxProgressionListItems) return *why = std::to_string(n) + " items, past the wire's " + std::to_string(proto::kMaxProgressionListItems), false;
    out->reserve(n);
    for (unsigned i = 0; i < n; ++i) {
        UBioItem* item = inv->m_aItem.GetData()[i];
        Fields const f = FieldsOf(item);
        Item& it = out->emplace_back();
        it.id = f.id, it.manufacturer = f.maker, it.plotConditional = f.plot, it.flags = f.flags, it.sophistication = f.soph;
        bool over = false;
        ForEachSlot(item, [&](int v, int, int, UBioItemXMod* m) {
            if (!m) return;
            if (v > 0xff || it.mods.size() >= proto::kMaxProgressionLiveMods) return void(over = true);
            Fields const mf = FieldsOf(m);
            it.mods.push_back({static_cast<uint8_t>(v), mf.id, mf.maker, mf.plot, mf.soph});
        });
        if (over) return *why = "item " + std::to_string(i) + " (id " + std::to_string(f.id) + ") holds mods past the wire's " + std::to_string(proto::kMaxProgressionLiveMods) + " slots", false;
    }
    return true;
}

bool Same(UBioInventory* inv, List const& sent) {
    unsigned const n = inv ? inv->m_aItem.Count() : 0;
    if (n != sent.size()) return false;
    for (unsigned i = 0; i < n; ++i)
        if (!SameItem(inv->m_aItem.GetData()[i], sent[i])) return false;
    return true;
}

uint32_t Fold(uint32_t h, UBioInventory* inv) {
    unsigned const n = inv ? inv->m_aItem.Count() : 0;
    h = Fnv(h, &n, sizeof n);
    for (unsigned i = 0; i < n; ++i) {
        UBioItem* item = inv->m_aItem.GetData()[i];
        Fields const f = FieldsOf(item);
        int32_t const ints[] = {f.id, f.maker, f.plot, f.flags, f.soph};
        h = Fnv(h, ints, sizeof ints);
        ForEachSlot(item, [&](int v, int, int, UBioItemXMod* m) {
            if (!m) return;
            Fields const mf = FieldsOf(m);
            int32_t const mints[] = {v, mf.id, mf.maker, mf.plot, mf.soph};
            h = Fnv(h, mints, sizeof mints);
        });
    }
    return h;
}

std::string Text(List const& list) {
    std::string out = std::to_string(list.size()) + " items";
    for (size_t i = 0; i < list.size() && i < 6; ++i) {
        Item const& it = list[i];
        out += (i ? ", " : ": ") + (it.flags & proto::kItemNull ? std::string("none") : std::to_string(it.id) + "/" + std::to_string(it.sophistication));
        if (!it.mods.empty()) out += "+" + std::to_string(it.mods.size());
        if (it.flags & proto::kItemJunk) out += "j";
        if (it.flags & proto::kItemNew) out += "n";
    }
    return out + (list.size() > 6 ? ", …" : "");
}

std::string Reconcile(UBioInventory* inv, List const& host, Done* d) {
    double const t0 = NowUs();
    *d = {};
    struct End {
        Done* d;
        double t0;
        ~End() { d->us = NowUs() - t0; }
    } end{d, t0};
    if (!inv || !g_importer) return "no inventory or no item importer";
    unsigned const n = inv->m_aItem.Count();
    unsigned ourNulls = 0, hostNulls = 0;
    for (unsigned i = 0; i < n; ++i) ourNulls += inv->m_aItem.GetData()[i] ? 0 : 1;
    for (Item const& h : host) hostNulls += h.flags & proto::kItemNull ? 1 : 0;
    if (ourNulls != hostNulls) return "our null entries (" + std::to_string(ourNulls) + ") aren't the host's (" + std::to_string(hostNulls) + "): no game call makes or removes one";
    if (Same(inv, host)) return {};

    struct Entry {
        UBioItem* item;
        int index;
        int position;
        bool asMod;
    };
    std::vector<Entry> pool;
    pool.reserve(n + 8);
    for (unsigned i = 0; i < n; ++i)
        if (UBioItem* item = inv->m_aItem.GetData()[i]) pool.push_back({item, static_cast<int>(i), -1, false});
    std::vector<int> taken(host.size(), -1);
    struct Install {
        size_t position;
        int slot;
    };
    std::vector<Install> installs;
    std::string failed;

    auto exact = [&] {
        for (size_t i = 0; i < host.size(); ++i) {
            if (taken[i] >= 0 || (host[i].flags & proto::kItemNull)) continue;
            for (size_t p = 0; p < pool.size(); ++p)
                if (pool[p].position < 0 && !pool[p].asMod && SameItem(pool[p].item, host[i])) {
                    pool[p].position = static_cast<int>(i), taken[i] = static_cast<int>(p), ++d->exact;
                    break;
                }
        }
    };
    auto base = [&] {
        for (size_t i = 0; i < host.size() && failed.empty(); ++i) {
            if (taken[i] >= 0 || (host[i].flags & proto::kItemNull)) continue;
            for (size_t p = 0; p < pool.size(); ++p) {
                if (pool[p].position >= 0 || pool[p].asMod || !SameBase(pool[p].item, host[i])) continue;
                pool[p].position = static_cast<int>(i), taken[i] = static_cast<int>(p), ++d->fixed;
                UBioItem* item = pool[p].item;
                int slots = 0;
                std::vector<std::pair<int, int>> out;
                ForEachSlot(item, [&](int v, int type, int index, UBioItemXMod* m) {
                    ++slots;
                    auto const h = std::find_if(host[i].mods.begin(), host[i].mods.end(), [&](proto::ProgressionLiveMod const& x) { return x.slot == v; });
                    bool const hostHas = h != host[i].mods.end();
                    if (m && (!hostHas || !SameMod(m, *h))) out.push_back({type, index});
                    if (hostHas && (!m || !SameMod(m, *h))) installs.push_back({i, v});
                });
                for (proto::ProgressionLiveMod const& x : host[i].mods)
                    if (x.slot >= slots) failed = "the host's item " + std::to_string(i) + " (id " + std::to_string(host[i].id) + ") has a mod at slot " + std::to_string(x.slot) + ", past ours";
                for (auto const [type, index] : out) {
                    UBioItemXModdable_execUninstallXMod_Parms u{};
                    u.Type = type, u.Index = index;
                    CallFunction(item, L"UninstallXMod", &u, true);
                    if (!u.ReturnValue) {
                        failed = "UninstallXMod(" + std::to_string(type) + ", " + std::to_string(index) + ") on our item " + std::to_string(i) + " gave None";
                        break;
                    }
                    pool.push_back({u.ReturnValue, -1, -1, false});
                    ++d->uninstalled;
                }
                break;
            }
        }
    };
    exact();
    base();
    exact();
    base();
    if (!failed.empty()) return failed;
    for (size_t i = 0; i < host.size(); ++i) {
        if (taken[i] >= 0 || (host[i].flags & proto::kItemNull)) continue;
        UBioItem* item = LoadGameItem(host[i].id, host[i].sophistication, host[i].manufacturer, inv);
        if (!item) return "LoadGameItem(" + std::to_string(host[i].id) + ", " + std::to_string(host[i].sophistication) + ", maker " + std::to_string(host[i].manufacturer) + ") gave None";
        pool.push_back({item, -1, static_cast<int>(i), false});
        taken[i] = static_cast<int>(pool.size() - 1), ++d->made;
        for (proto::ProgressionLiveMod const& x : host[i].mods) installs.push_back({i, x.slot});
    }
    for (Install const& in : installs) {
        Item const& h = host[in.position];
        UBioItem* item = pool[taken[in.position]].item;
        auto const want = std::find_if(h.mods.begin(), h.mods.end(), [&](proto::ProgressionLiveMod const& x) { return x.slot == in.slot; });
        int type = -1, index = -1;
        ForEachSlot(item, [&](int v, int t, int k, UBioItemXMod*) {
            if (v == in.slot) type = t, index = k;
        });
        if (want == h.mods.end() || index < 0) return "the host's mod at slot " + std::to_string(in.slot) + " of item " + std::to_string(in.position) + " has no slot of ours";
        UBioItem* mod = nullptr;
        for (int pass = 0; pass < 2 && !mod; ++pass)
            for (Entry& e : pool)
                if (e.position < 0 && !e.asMod && (pass == 0 ? e.index < 0 : e.index >= 0) && e.item->IsA(g_xmod) && SameMod(e.item, *want)) {
                    e.asMod = true, mod = e.item;
                    break;
                }
        if (!mod) {
            mod = LoadGameItem(want->id, want->sophistication, want->manufacturer, inv);
            if (!mod || !mod->IsA(g_xmod)) return "LoadGameItem of the host's mod " + std::to_string(want->id) + " gave " + (mod ? "no X-mod" : "None");
            mod->m_plotConditionalID = want->plotConditional;
            ++d->modsMade;
        }
        if (static_cast<UBioItemXMod*>(mod)->m_type != type)
            return "the host's mod " + std::to_string(want->id) + " is of type " + std::to_string(static_cast<UBioItemXMod*>(mod)->m_type) + ", its slot of type " + std::to_string(type);
        UBioItemXModdable_execInstallXMod_Parms p{};
        p.xMod = static_cast<UBioItemXMod*>(mod), p.Index = index;
        CallFunction(item, L"InstallXMod", &p, true);
        if (p.ReturnValue != index) return "InstallXMod(mod " + std::to_string(want->id) + ", " + std::to_string(index) + ") gave " + std::to_string(p.ReturnValue);
        ++d->installed;
    }
    std::vector<int> removes;
    for (Entry const& e : pool)
        if (e.index >= 0 && (e.position < 0 || e.asMod)) removes.push_back(e.index);
    std::sort(removes.rbegin(), removes.rend());
    for (int index : removes) {
        UBioItem* expected = inv->m_aItem.GetData()[index];
        UBioInventory_execRemove_Parms r{};
        r.nIndex = index;
        CallFunction(inv, L"Remove", &r, true);
        if (r.ReturnValue != expected) return "Remove(" + std::to_string(index) + ") gave another item";
        ++d->removed;
    }
    for (size_t i = 0; i < host.size(); ++i) {
        if (taken[i] < 0 || pool[taken[i]].index >= 0) continue;
        UBioInventory_execAdd_Parms a{};
        a.Item = pool[taken[i]].item;
        CallFunction(inv, L"Add", &a, true);
        if (a.ReturnValue < 0) return "Add of the host's item " + std::to_string(i) + " (id " + std::to_string(host[i].id) + ") refused";
        ++d->added;
    }
    std::vector<UBioItem*> target(host.size(), nullptr);
    for (size_t i = 0; i < host.size(); ++i)
        if (taken[i] >= 0) target[i] = pool[taken[i]].item;
    if (inv->m_aItem.Count() != target.size()) return "our list holds " + std::to_string(inv->m_aItem.Count()) + " entries after its changes, the host's " + std::to_string(target.size());
    std::vector<UBioItem*> have(inv->m_aItem.GetData(), inv->m_aItem.GetData() + inv->m_aItem.Count()), want = target;
    std::sort(have.begin(), have.end()), std::sort(want.begin(), want.end());
    if (have != want) return "our list's entries after its changes aren't the ones the host's positions took";
    for (size_t i = 0; i < target.size(); ++i)
        if (inv->m_aItem.GetData()[i] != target[i]) inv->m_aItem.GetData()[i] = target[i], d->reordered = true;
    for (size_t i = 0; i < host.size(); ++i) {
        UBioItem* item = target[i];
        if (!item) continue;
        item->m_plotConditionalID = host[i].plotConditional;
        item->m_bNewInInventory = host[i].flags & proto::kItemNew ? 1 : 0;
        item->bJunkItem = host[i].flags & proto::kItemJunk ? 1 : 0;
    }
    if (!Same(inv, host)) {
        for (size_t i = 0; i < host.size(); ++i)
            if (!SameItem(inv->m_aItem.GetData()[i], host[i])) return "our list still differs from the host's at position " + std::to_string(i) + " after the reconcile";
        return "our list still differs from the host's after the reconcile";
    }
    return {};
}

}
