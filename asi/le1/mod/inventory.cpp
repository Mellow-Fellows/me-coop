// Copyright © 2026 Konstantin Köppe and Dominik König (Mellow Fellows) and contributors (see CONTRIBUTORS)
// SPDX-License-Identifier: LicenseRef-MellowFellows-Noncommercial-1.0
// See LICENSE.md.
#include "inventory.hpp"

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>

#include "LESDK/Headers.hpp"
#include "common/engine.hpp"
#include "core/base/log.hpp"
#include "core/base/counters.hpp"
#include "core/ui/biosf.hpp"
#include "core/lockstep/kismet.hpp"
#include "msgbox.hpp"
#include "screens.hpp"
#include "shop.hpp"
#include "core/ui/hoverglow.hpp"
#include "slider.hpp"

using namespace mecoop;

namespace inventory {

namespace {

unsigned g_lines = 0;

UBioSFPanel* Up(char const* tag) {
    UBioSFManager* m = flash::Manager();
    UBioSFPanel* found = nullptr;
    for (unsigned i = 0; m && i < m->m_lstPanels.Count(); ++i) {
        UBioSFPanel* p = m->m_lstPanels.GetData()[i];
        char const* t = p ? p->nmTag.GetName() : nullptr;
        if (t && !p->bToBeRemoved && _stricmp(t, tag) == 0) found = p;
    }
    return found;
}

UBioSFHandler* LastHandler(UBioSFPanel* panel, int id) {
    for (unsigned i = panel ? panel->ScriptHandlers.Count() : 0; i > 0; --i)
        if (UBioSFHandler* h = panel->ScriptHandlers.GetData()[i - 1]; h && h->nHandlerID == id) return h;
    return nullptr;
}

UBioSFHandler_Inventory* PcHandler() {
    UBioSFHandler* h = LastHandler(Panel(), kInventoryId);
    return h && h->IsA(UBioSFHandler_Inventory::StaticClass()) ? static_cast<UBioSFHandler_Inventory*>(h) : nullptr;
}

UBioSFHandler_XMods* XModsHandler() {
    UBioSFHandler* h = LastHandler(Panel(), kXModsId);
    return h && h->IsA(UBioSFHandler_XMods::StaticClass()) ? static_cast<UBioSFHandler_XMods*>(h) : nullptr;
}

UBioSFHandler_Loot* LootHandlerOf(UBioSFPanel* panel) {
    UBioSFHandler* h = LastHandler(panel, kLootId);
    return h && h->IsA(UBioSFHandler_Loot::StaticClass()) ? static_cast<UBioSFHandler_Loot*>(h) : nullptr;
}

ABioWorldInfo* World() {
    APlayerController* pc = LocalPlayerController();
    return pc && pc->WorldInfo && pc->WorldInfo->IsA(ABioWorldInfo::StaticClass()) ? static_cast<ABioWorldInfo*>(pc->WorldInfo) : nullptr;
}

bool IsPersonal(UBioSFPanel* panel) {
    UBioSFHandler_Loot* h = LootHandlerOf(panel);
    ABioWorldInfo* w = h ? World() : nullptr;
    return h && w && !h->m_bCreatedFromInventory && h->m_oLootInventory && h->m_oLootInventory != w->m_oMomentaryLoot &&
           h->m_oLootInventory != w->m_oPendingLoot;
}

UBioSFPanel* UpLoot(bool personal) {
    UBioSFManager* m = flash::Manager();
    UBioSFPanel* found = nullptr;
    for (unsigned i = 0; m && i < m->m_lstPanels.Count(); ++i) {
        UBioSFPanel* p = m->m_lstPanels.GetData()[i];
        char const* t = p ? p->nmTag.GetName() : nullptr;
        if (t && !p->bToBeRemoved && _stricmp(t, "Loot") == 0 && IsPersonal(p) == personal) found = p;
    }
    return found;
}

UBioSFPanel* SharedLoot() {
    return UpLoot(false);
}

UBioSFHandler_Loot* LootHandler() {
    return LootHandlerOf(SharedLoot());
}

TArray<FItemInfo> const* ListOf(R::MenuCall call, int* shift = nullptr) {
    if (shift) *shift = 0;
    UBioInventoryGuiInterface* view = nullptr;
    if (call == R::MenuCall::Inventory || call == R::MenuCall::InventoryJunk || call == R::MenuCall::InventoryMovie) {
        if (UBioSFHandler_Inventory* h = PcHandler()) view = h->m_oInvInterface;
    } else if (call == R::MenuCall::XMods) {
        if (UBioSFHandler_XMods* h = XModsHandler()) view = h->m_oInvInterface;
    } else if (call == R::MenuCall::Loot) {
        if (UBioSFHandler_Loot* h = LootHandler()) {
            view = h->m_oInvInterface;
            if (shift) *shift = h->m_nShiftItemIndex;
        }
    }
    return view ? &view->EquippableItemsList : nullptr;
}

int RowArgument(R::MenuCall call, uint8_t command) {
    if (call == R::MenuCall::Inventory) return command == 6 || command == 7 || command == 12 || command == 14 ? 0 : -1;
    if (call == R::MenuCall::InventoryJunk) return 0;
    if (call == R::MenuCall::InventoryMovie) return command == R::kInvShowDetails ? 0 : -1;
    if (call == R::MenuCall::XMods) return command == 7 || command == 15 || command == 18 ? 0 : -1;
    if (call == R::MenuCall::Loot) return command == 9 ? 0 : -1;
    return -1;
}

void KeyOf(UBioItem* item, R::ScreenRow* r) {
    r->id = item ? item->m_nID : 0;
    r->sophistication = r->maker = -1;
    if (item && item->IsA(UBioItemSophisticated::StaticClass())) {
        auto const* s = static_cast<UBioItemSophisticated const*>(item);
        r->sophistication = s->m_eSophistication, r->maker = s->m_manufacturer;
    }
}

bool SameKey(FItemInfo const& row, R::ScreenRow const& want) {
    R::ScreenRow r;
    KeyOf(row.itemRef, &r);
    return row.itemRef && row.InvIndex == want.invIndex && r.id == want.id && r.sophistication == want.sophistication && r.maker == want.maker;
}

struct MovieFn {
    char const* name;
    uint8_t which;
    flash::FunctionBody body;
    flash::Function* function;
};

void Run(flash::Movie const& movie, flash::CallParams const& call, uint8_t which, char const* name) {
    int const n = which == R::kInvShowMods && call.count >= 1 && call.args ? static_cast<int>(call.args[0].AsNumber(-1)) : -1;
    if (!screens::OnInventoryMovie(which, n)) return;
    std::string const original = std::string("mecoop_") + name;
    movie.Invoke(original.c_str(), call.result, call.args, call.count);
}
void ShowModsBody(flash::Movie const& m, flash::CallParams const& c) { Run(m, c, R::kInvShowMods, "ShowMods"); }
void CloseModsBody(flash::Movie const& m, flash::CallParams const& c) { Run(m, c, R::kInvCloseMods, "CloseMods"); }
void ShowDetailsBody(flash::Movie const& m, flash::CallParams const& c) { Run(m, c, R::kInvShowDetails, "ShowSelectedDetails"); }
void CloseDetailsBody(flash::Movie const& m, flash::CallParams const& c) { Run(m, c, R::kInvCloseDetails, "CloseRightDetails"); }
void ShowLeftBody(flash::Movie const& m, flash::CallParams const& c) { Run(m, c, R::kInvShowLeft, "ShowEquippedDetails"); }
void CloseLeftBody(flash::Movie const& m, flash::CallParams const& c) { Run(m, c, R::kInvCloseLeft, "CloseLeftDetails"); }

MovieFn g_fns[] = {
    {"ShowMods", R::kInvShowMods, &ShowModsBody, nullptr},
    {"CloseMods", R::kInvCloseMods, &CloseModsBody, nullptr},
    {"ShowSelectedDetails", R::kInvShowDetails, &ShowDetailsBody, nullptr},
    {"CloseRightDetails", R::kInvCloseDetails, &CloseDetailsBody, nullptr},
    {"ShowEquippedDetails", R::kInvShowLeft, &ShowLeftBody, nullptr},
    {"CloseLeftDetails", R::kInvCloseLeft, &CloseLeftBody, nullptr},
};

void SliderSelect(flash::Movie const& movie, int was) {
    bool const loot = movie.Raw() == flash::Movie::Of(LootPanel()).Raw();
    if (!loot && movie.Raw() != flash::Movie::Of(Panel()).Raw()) return;
    if (static_cast<int>(movie.Number("_root.itemSlider.activeIndex", -1)) == was) return;
    Selection now;
    if (loot ? ReadLootSelection(&now) : ReadSelection(&now)) screens::OnInventorySelected(now);
}

char const* const kSlotFilter[8] = {"_root.ArrowSwitch.sideList.Slot1.FilterID", "_root.ArrowSwitch.sideList.Slot2.FilterID",
                                    "_root.ArrowSwitch.sideList.Slot3.FilterID", "_root.ArrowSwitch.sideList.Slot4.FilterID",
                                    "_root.ArrowSwitch.sideList.Slot5.FilterID", "_root.ArrowSwitch.sideList.Slot6.FilterID",
                                    "_root.ArrowSwitch.sideList.Slot7.FilterID", "_root.ArrowSwitch.sideList.Slot8.FilterID"};

int Int(flash::Movie const& movie, char const* path, int fallback) {
    return movie.Defined(path) ? static_cast<int>(movie.Number(path, fallback)) : fallback;
}

}

bool Install() {
    UClass* const classes[] = {UBioSFHandler_Inventory::StaticClass(), UBioSFHandler_XMods::StaticClass(), UBioSFHandler_Loot::StaticClass(),
                               UBioItemSophisticated::StaticClass(), ABioWorldInfo::StaticClass(), UBioSFHandler_InventoryIGGOverride::StaticClass(),
                               UBioSeqAct_ShowInventory::StaticClass(), USequence::StaticClass(), USequenceReference::StaticClass(), ULevel::StaticClass()};
    for (UClass* c : classes)
        if (!c) return Log("inventory: WARNING a handler or item class isn't found: the host's inventory can't be shared"), false;
    slider::AddSelectHook(&SliderSelect);
    return true;
}

void Uninstall() {
    slider::RemoveSelectHook(&SliderSelect);
    flash::Movie const movie = flash::Movie::Of(Panel());
    if (movie) slider::Unwrap(movie);
    if (flash::Movie const loot = flash::Movie::Of(LootPanel())) slider::Unwrap(loot);
    hoverglow::Remove(Panel());
    if (!movie || !movie.Defined("mecoop_ShowMods")) return;
    for (MovieFn const& f : g_fns) {
        std::string const original = std::string("mecoop_") + f.name;
        movie.Copy(original.c_str(), f.name);
        movie.Set(original.c_str(), flash::Value());
    }
    Log("inventory: the inventory movie's own functions given back");
}

UBioSFPanel* Panel() {
    return Up("Inventory");
}

UBioSFPanel* LootPanel() {
    return SharedLoot();
}

UBioSFPanel* Locker() {
    UBioSFPanel* panel = Panel();
    UBioSFHandler_Inventory* h = panel ? PcHandler() : nullptr;
    if (!h || !h->oOverrideDisplayCharacter) return nullptr;
    UBioSFHandler* close = LastHandler(panel, 20);
    return close && close->IsA(UBioSFHandler_InventoryIGGOverride::StaticClass()) ? panel : nullptr;
}

std::string LockerTag() {
    UBioSFHandler_Inventory* h = Locker() ? PcHandler() : nullptr;
    char const* t = h && h->oOverrideDisplayCharacter ? h->oOverrideDisplayCharacter->Tag.GetName() : nullptr;
    return t ? t : "";
}

APawn* LockerMember() {
    APawn* found = nullptr;
    LARGE_INTEGER t0, t1, f;
    QueryPerformanceCounter(&t0);
    kismet::ForEachActiveOp([&](USequenceOp* op) {
        if (!op->bActive || !op->IsA(UBioSeqAct_ShowInventory::StaticClass())) return true;
        found = static_cast<UBioSeqAct_ShowInventory*>(op)->oHenchman;
        return found == nullptr;
    });
    QueryPerformanceCounter(&t1);
    QueryPerformanceFrequency(&f);
    double const us = 1e6 * static_cast<double>(t1.QuadPart - t0.QuadPart) / static_cast<double>(f.QuadPart);
    counters::Add("inventory: the crew locker's member looked up", found ? "found" : "none", "%.0f us", us);
    return found;
}

UBioSFPanel* ScriptLoot() {
    UBioSFPanel* loot = SharedLoot();
    UBioSFHandler_Loot* h = loot ? LootHandler() : nullptr;
    return h && !h->m_bCreatedFromInventory ? loot : nullptr;
}

uint8_t ScriptLootList() {
    UBioSFHandler_Loot* h = ScriptLoot() ? LootHandler() : nullptr;
    if (!h || !h->m_oLootInventory) return 0xFF;
    ABioWorldInfo* w = World();
    if (w && h->m_oLootInventory == w->m_oMomentaryLoot) return R::kLootMomentary;
    if (w && h->m_oLootInventory == w->m_oPendingLoot) return R::kLootPending;
    return 0xFF;
}

UBioSFPanel* PersonalLoot() {
    return UpLoot(true);
}

UBioSFHandler_Loot* PersonalHandler() {
    return LootHandlerOf(PersonalLoot());
}

UBioSFPanel* AnyLoot() {
    return Up("Loot");
}

UBioSFPanel* BoxPanel(bool any) {
    if (!Panel() && !ScriptLoot() && !shop::Panel()) return nullptr;
    UBioSFPanel* box = Up("MessageBox");
    if (!box || any) return box;
    return BoxKind(box) == R::kInvBoxes ? nullptr : box;
}

uint8_t Panels() {
    if (!Panel() && !ScriptLoot() && !shop::Panel()) return 0;
    return (Panel() ? R::kMenuInventory : 0) | (LootPanel() ? R::kMenuLoot : 0) | (BoxPanel() ? R::kMenuBox : 0);
}

UBioSFHandler* HandlerOf(R::MenuCall call) {
    switch (call) {
        case R::MenuCall::Inventory:
        case R::MenuCall::InventorySort:
        case R::MenuCall::InventoryJunk: return PcHandler();
        case R::MenuCall::XMods: return XModsHandler();
        case R::MenuCall::Loot: return LootHandler();
        default: return nullptr;
    }
}

View ReadView() {
    View v;
    if (UBioSFHandler_Inventory* h = PcHandler()) {
        if (h->m_nCurrentSquadMember >= 0 && h->m_nCurrentSquadMember < 0xFF) v.member = static_cast<uint8_t>(h->m_nCurrentSquadMember);
        if (h->oOverrideDisplayCharacter) v.member = R::kLockerMember;
        UBioInventoryGuiInterface* view = h->m_oInvInterface;
        char const* t = view && view->m_pawn ? view->m_pawn->Tag.GetName() : nullptr;
        v.tag = t ? t : "";
        v.slot = h->m_eCurrentSlot;
    }
    if (UBioSFHandler_XMods* x = XModsHandler(); x && x->m_nCurrentXModSlot >= 0 && x->m_nCurrentXModSlot < 0xFF)
        v.xmodSlot = static_cast<uint8_t>(x->m_nCurrentXModSlot);
    return v;
}

std::string ViewText(View const& v) {
    if (v.member == 0xFF) return "no member";
    return (v.member == R::kLockerMember ? std::string("the locker's member") : "member " + std::to_string(v.member)) + " (" + v.tag + "), slot " + std::to_string(v.slot) +
           (v.xmodSlot == 0xFF ? std::string() : ", X-mods slot " + std::to_string(v.xmodSlot));
}

bool SameView(View const& v, uint8_t member, std::string const& tag, uint8_t slot, uint8_t xmodSlot) {
    return v.member == member && v.tag == tag && v.slot == slot && (xmodSlot == 0xFF || v.xmodSlot == xmodSlot);
}

std::vector<R::ScreenRow> RowsOf(R::MenuCall call, uint8_t command, std::vector<std::string> const& arguments) {
    std::vector<R::ScreenRow> out;
    int shift = 0;
    TArray<FItemInfo> const* list = ListOf(call, &shift);
    if (!list || !list->Count()) return out;
    int const n = static_cast<int>(list->Count());
    auto add = [&](uint8_t argument, int row) {
        if (row < 0 || row >= n) return;
        FItemInfo const& info = list->GetData()[row];
        R::ScreenRow r;
        r.argument = argument, r.invIndex = info.InvIndex;
        KeyOf(info.itemRef, &r);
        out.push_back(r);
    };
    int const a = RowArgument(call, command);
    if (a >= 0 && static_cast<size_t>(a) < arguments.size()) {
        int const row = atoi(arguments[a].c_str());
        add(static_cast<uint8_t>(a), call == R::MenuCall::Loot ? (shift + row) % n : row);
    }
    return out;
}

char const* MapRows(R::MenuCall call, std::vector<R::ScreenRow> const& rows, std::vector<std::string>* arguments) {
    int shift = 0;
    TArray<FItemInfo> const* list = ListOf(call, &shift);
    for (R::ScreenRow const& want : rows) {
        int found = -1;
        for (unsigned i = 0; list && i < list->Count() && found < 0; ++i)
            if (SameKey(list->GetData()[i], want)) found = static_cast<int>(i);
        if (found < 0) return "the row's item isn't at its bag index in our list";
        if (want.argument >= arguments->size()) return "a row names an argument the call hasn't";
        int const n = static_cast<int>(list->Count());
        int const value = call == R::MenuCall::Loot ? ((found - shift) % n + n) % n : found;
        (*arguments)[want.argument] = std::to_string(value);
    }
    return nullptr;
}

std::string RowsText(std::vector<R::ScreenRow> const& rows) {
    std::string out;
    for (R::ScreenRow const& r : rows)
        out += std::string(out.empty() ? "" : ", ") + "argument " + std::to_string(r.argument) + ": item " +
               std::to_string(r.id) + "/" + std::to_string(r.sophistication) + "/" + std::to_string(r.maker) + " at bag index " + std::to_string(r.invIndex);
    return out.empty() ? "none" : out;
}

bool Started() {
    flash::Movie const movie = flash::Movie::Of(Panel());
    if (!movie || !movie.Defined("_root.CurrentSelectedChar")) return false;
    double const m = movie.Number("_root.CurrentSelectedChar", -1);
    return m >= 0 && m <= 2;
}

bool LootStarted() {
    flash::Movie const movie = flash::Movie::Of(LootPanel());
    return movie && movie.Defined("_root.ScreenLayout") && movie.Number("_root.ScreenLayout", -1) == 0;
}

bool InXMods() {
    flash::Movie const movie = flash::Movie::Of(Panel());
    return movie && movie.Number("_root.guiMode", 0) == 1;
}

uint8_t Mode() {
    flash::Movie const movie = flash::Movie::Of(Panel());
    if (!movie) return 0;
    return (movie.Number("_root.guiMode", 0) == 1 ? 1 : 0) | (movie.Bool("_root.bRightDetailsOpen") ? 2 : 0) | (movie.Bool("_root.bLeftDetailsOpen") ? 4 : 0);
}

bool AtRest(int view) {
    flash::Movie const movie = flash::Movie::Of(Panel());
    if (!movie || !Started() || movie.Bool("_root.bRightDetailsOpen") || movie.Bool("_root.bLeftDetailsOpen")) return false;
    bool const xmods = movie.Number("_root.guiMode", 0) == 1;
    if (view >= 0 && xmods != (view == 1)) return false;
    return Int(movie, "_root.ArrowSwitch._currentframe", 0) == (xmods ? 81 : 1);
}

bool SelectionRest() {
    flash::Movie const movie = flash::Movie::Of(Panel());
    return movie && AtRest(-1) && !movie.Bool("_root.itemSlider.fadeToOut");
}

bool LootSelectionRest() {
    flash::Movie const movie = flash::Movie::Of(LootPanel());
    return movie && LootStarted() && !BoxPanel(true) && !movie.Bool("_root.itemSlider.fadeToOut");
}

bool Animating() {
    flash::Movie const movie = flash::Movie::Of(Panel());
    if (!movie || !Started() || movie.Bool("_root.bRightDetailsOpen") || movie.Bool("_root.bLeftDetailsOpen")) return false;
    int const frame = Int(movie, "_root.ArrowSwitch._currentframe", 0);
    return frame != 1 && frame != 81;
}

bool PaneOpen(bool right) {
    flash::Movie const movie = flash::Movie::Of(Panel());
    return movie && movie.Bool(right ? "_root.bRightDetailsOpen" : "_root.bLeftDetailsOpen");
}

char const* InputGate(R::MenuCall call, uint8_t command) {
    if (call == R::MenuCall::Loot) {
        if (!LootStarted()) return "our Loot panel isn't up and started";
        flash::Movie const movie = flash::Movie::Of(LootPanel());
        if (command == 1 && movie.Number("_root.nItemsLeftToSalvage", 0) > 0) return "our Loot movie has items left to salvage first (its Take All refused)";
        return nullptr;
    }
    if (!Started()) return "our inventory isn't up and started";
    if (call == R::MenuCall::InventoryBox) return nullptr;
    if (LootPanel()) return "our pending-loot panel is up over our inventory (it takes every click)";
    if (call == R::MenuCall::InventoryMovie) {
        switch (command) {
            case R::kInvCloseDetails: return PaneOpen(true) ? nullptr : "our right details pane isn't open";
            case R::kInvCloseLeft: return PaneOpen(false) ? nullptr : "our left details pane isn't open";
            case R::kInvCloseMods: return AtRest(1) ? nullptr : "our X-mods view isn't up at rest";
            default: return AtRest(0) ? nullptr : "our inventory view isn't at rest (another view, a pane, an animation)";
        }
    }
    if (call == R::MenuCall::XMods) return AtRest(1) ? nullptr : "our X-mods view isn't up at rest";
    return AtRest(0) ? nullptr : "our inventory view isn't at rest (another view, a pane, an animation)";
}

char const* NoopClick(R::MenuCall call, uint8_t command, std::vector<std::string> const& arguments, std::vector<R::ScreenRow> const& rows) {
    if (call != R::MenuCall::InventoryMovie) return nullptr;
    if (command != R::kInvSelect && !Started()) return nullptr;
    switch (command) {
        case R::kInvSelect: {
            Selection now;
            if (arguments.size() < 2 || !ReadSelectionOf(atoi(arguments[0].c_str()), &now)) return nullptr;
            bool const same = rows.empty() ? now.rows.empty() && now.row == atoi(arguments[1].c_str())
                                           : !now.rows.empty() && now.rows[0].invIndex == rows[0].invIndex && now.rows[0].id == rows[0].id &&
                                                 now.rows[0].sophistication == rows[0].sophistication && now.rows[0].maker == rows[0].maker;
            return same ? "our slider has that row selected already (a no-op click)" : nullptr;
        }
        case R::kInvCloseDetails: return PaneOpen(true) ? nullptr : "our right details pane is closed already (a no-op click)";
        case R::kInvCloseLeft: return PaneOpen(false) ? nullptr : "our left details pane is closed already (a no-op click)";
        case R::kInvCloseMods: return InXMods() ? nullptr : "our X-mods view is closed already (a no-op click)";
        default: return nullptr;
    }
}

bool ReadSelection(Selection* out) {
    *out = {};
    flash::Movie const movie = flash::Movie::Of(Panel());
    if (!movie || !Started()) return false;
    int const view = movie.Number("_root.guiMode", 0) == 1 ? 1 : 0;
    TArray<FItemInfo> const* list = ListOf(view ? R::MenuCall::XMods : R::MenuCall::Inventory);
    int const size = Int(movie, "_root.itemSlider.totalBlocks", 0), active = Int(movie, "_root.itemSlider.activeIndex", -1);
    out->view = view;
    if (active < 0 || active >= size) return true;
    int const row = view ? size - 2 - active : size - 1 - active;
    out->row = row;
    int const n = list ? static_cast<int>(list->Count()) : 0;
    if (row >= 0 && row < n) {
        FItemInfo const& info = list->GetData()[row];
        R::ScreenRow r;
        r.argument = 1, r.invIndex = info.InvIndex;
        KeyOf(info.itemRef, &r);
        out->rows.push_back(r);
    }
    return true;
}

bool ReadLootSelection(Selection* out) {
    *out = {};
    flash::Movie const movie = flash::Movie::Of(LootPanel());
    if (!movie || !LootStarted()) return false;
    out->view = kLootView;
    int const size = Int(movie, "_root.itemSlider.totalBlocks", 0), active = Int(movie, "_root.itemSlider.activeIndex", -1);
    if (active < 0 || active >= size) return true;
    out->row = active;
    std::vector<R::ScreenRow> rows = RowsOf(R::MenuCall::Loot, 9, {std::to_string(active)});
    for (R::ScreenRow& r : rows) r.argument = 1;
    out->rows = std::move(rows);
    return true;
}

bool ReadSelectionOf(int view, Selection* out) {
    if (view == kLootView) return ReadLootSelection(out);
    return ReadSelection(out) && out->view == view;
}

std::vector<std::string> SelectionArguments(Selection const& s) {
    return {std::to_string(s.view), std::to_string(s.row)};
}

std::string SelectionText(Selection const& s) {
    std::string t = std::to_string(s.view) + "," + std::to_string(s.row);
    for (R::ScreenRow const& r : s.rows)
        t += "," + std::to_string(r.invIndex) + "," + std::to_string(r.id) + "," + std::to_string(r.sophistication) + "," + std::to_string(r.maker);
    return t;
}

std::string SelectionKey(Selection const& s) {
    std::string t = std::to_string(s.view);
    if (s.rows.empty()) return t + (s.row == kNoSelection ? ",nothing" : ",none");
    R::ScreenRow const& r = s.rows[0];
    return t + "," + std::to_string(r.invIndex) + "," + std::to_string(r.id) + "," + std::to_string(r.sophistication) + "," + std::to_string(r.maker);
}

bool ParseSelection(std::string const& text, std::vector<std::string>* arguments, std::vector<R::ScreenRow>* rows) {
    std::vector<std::string> parts;
    size_t start = 0;
    while (start <= text.size()) {
        size_t const comma = text.find(',', start);
        parts.push_back(text.substr(start, comma == std::string::npos ? std::string::npos : comma - start));
        if (comma == std::string::npos) break;
        start = comma + 1;
    }
    if (parts.size() != 2 && parts.size() != 6) return false;
    *arguments = {parts[0], parts[1]};
    rows->clear();
    if (parts.size() == 6) {
        R::ScreenRow r;
        r.argument = 1, r.invIndex = atoi(parts[2].c_str()), r.id = atoi(parts[3].c_str()), r.sophistication = atoi(parts[4].c_str()), r.maker = atoi(parts[5].c_str());
        rows->push_back(r);
    }
    return true;
}

namespace {

char const* ApplyLootSelection(std::vector<std::string> const& arguments, std::vector<R::ScreenRow> const& rows) {
    flash::Movie const movie = flash::Movie::Of(LootPanel());
    if (!movie || !LootStarted()) return "our Loot panel isn't up and started";
    if (BoxPanel(true)) return "a box of ours is up over our Loot panel (its list takes no selection under it)";
    int index = -1;
    if (!rows.empty()) {
        std::vector<std::string> args = {"0"};
        std::vector<R::ScreenRow> want = rows;
        want[0].argument = 0;
        if (char const* why = MapRows(R::MenuCall::Loot, want, &args)) return why;
        index = atoi(args[0].c_str());
    } else if (atoi(arguments[1].c_str()) != kNoSelection) {
        return "a Loot row with no item (every Loot row is one)";
    }
    int const size = Int(movie, "_root.itemSlider.totalBlocks", 0), active = Int(movie, "_root.itemSlider.activeIndex", -1);
    if (index >= size) return "the selected row isn't a row of our Loot slider";
    if (index == active || (index < 0 && active < 0)) return nullptr;
    slider::SetActive(movie, index);
    return nullptr;
}

}

char const* ApplySelection(std::vector<std::string> const& arguments, std::vector<R::ScreenRow> const& rows) {
    if (arguments.size() >= 2 && atoi(arguments[0].c_str()) == kLootView) return ApplyLootSelection(arguments, rows);
    flash::Movie const movie = flash::Movie::Of(Panel());
    if (!movie || !Started()) return "our inventory isn't up and started";
    if (arguments.size() < 2) return "a selection without its view and row";
    int const view = atoi(arguments[0].c_str());
    if ((movie.Number("_root.guiMode", 0) == 1 ? 1 : 0) != view) return "our inventory shows the other view (the inventory's or the X-mods')";
    if (PaneOpen(true) || PaneOpen(false)) return "a details pane of ours is open (the slider takes no selection under it)";
    int row = atoi(arguments[1].c_str());
    if (!rows.empty()) {
        TArray<FItemInfo> const* list = ListOf(view ? R::MenuCall::XMods : R::MenuCall::Inventory);
        int found = -1;
        for (unsigned i = 0; list && i < list->Count() && found < 0; ++i)
            if (SameKey(list->GetData()[i], rows[0])) found = static_cast<int>(i);
        if (found < 0) return "the selected item isn't at its bag index in our list";
        row = found;
    }
    int const size = Int(movie, "_root.itemSlider.totalBlocks", 0);
    int const index = row == kNoSelection ? -1 : view ? size - 2 - row : size - 1 - row;
    if (row != kNoSelection && (index < 0 || index >= size)) return "the selected row isn't a row of our slider";
    if (index == Int(movie, "_root.itemSlider.activeIndex", -1) || (index < 0 && Int(movie, "_root.itemSlider.activeIndex", -1) < 0)) return nullptr;
    slider::SetActive(movie, index);
    return nullptr;
}

bool HasRow(int view, R::ScreenRow const& row) {
    TArray<FItemInfo> const* list = ListOf(view == kLootView ? R::MenuCall::Loot : view == 1 ? R::MenuCall::XMods : R::MenuCall::Inventory);
    for (unsigned i = 0; list && i < list->Count(); ++i)
        if (SameKey(list->GetData()[i], row)) return true;
    return false;
}

bool SliderItem(int index, int* view, R::ScreenRow* row) {
    flash::Movie const movie = flash::Movie::Of(Panel());
    if (!movie || !Started() || index < 0) return false;
    *view = movie.Number("_root.guiMode", 0) == 1 ? 1 : 0;
    TArray<FItemInfo> const* list = ListOf(*view ? R::MenuCall::XMods : R::MenuCall::Inventory);
    int const size = Int(movie, "_root.itemSlider.totalBlocks", 0), r = *view ? size - 2 - index : size - 1 - index;
    if (!list || r < 0 || r >= static_cast<int>(list->Count())) return false;
    FItemInfo const& info = list->GetData()[r];
    *row = {};
    row->invIndex = info.InvIndex;
    KeyOf(info.itemRef, row);
    return true;
}

int SliderIndexOf(int view, R::ScreenRow const& row) {
    flash::Movie const movie = flash::Movie::Of(Panel());
    if (!movie || !Started() || (movie.Number("_root.guiMode", 0) == 1 ? 1 : 0) != view) return -1;
    TArray<FItemInfo> const* list = ListOf(view ? R::MenuCall::XMods : R::MenuCall::Inventory);
    int const size = Int(movie, "_root.itemSlider.totalBlocks", 0);
    for (unsigned i = 0; list && i < list->Count(); ++i)
        if (SameKey(list->GetData()[i], row)) return view ? size - 2 - static_cast<int>(i) : size - 1 - static_cast<int>(i);
    return -1;
}

std::string Kept(char const* which, bool loot) {
    flash::Movie const movie = flash::Movie::Of(loot ? LootPanel() : Panel());
    char path[64];
    snprintf(path, sizeof path, "_root.mecoop_sel_%s", which);
    return movie && movie.Defined(path) ? movie.Text(path) : std::string();
}

void Keep(char const* which, std::string const& text, bool loot) {
    flash::Movie const movie = flash::Movie::Of(loot ? LootPanel() : Panel());
    if (!movie) return;
    char path[64];
    snprintf(path, sizeof path, "_root.mecoop_sel_%s", which);
    movie.Set(path, text.empty() ? flash::Value() : flash::Value(text.c_str()));
}

int ActiveRow() {
    flash::Movie const movie = flash::Movie::Of(Panel());
    if (!movie) return -1;
    int const size = Int(movie, "_root.itemSlider.totalBlocks", 0), active = Int(movie, "_root.itemSlider.activeIndex", -1);
    return active >= 0 && active < size ? size - 1 - active : -1;
}

void SetActiveRow(int row) {
    flash::Movie const movie = flash::Movie::Of(Panel());
    int const size = movie ? Int(movie, "_root.itemSlider.totalBlocks", 0) : 0;
    if (row < 0 || row >= size) return;
    slider::SetActive(movie, size - 1 - row);
}

bool KeepMovieView(char const* side) {
    UBioSFHandler_Inventory* h = PcHandler();
    flash::Movie const movie = flash::Movie::Of(Panel());
    if (!h || !movie || !Started() || movie.Bool("_root.bRightDetailsOpen") || movie.Bool("_root.bLeftDetailsOpen")) return false;
    int const frame = Int(movie, "_root.ArrowSwitch._currentframe", 0);
    if (frame != 1 && frame != 81) return false;
    bool moved = false;
    flash::Value result;
    int const member = h->m_nCurrentSquadMember, shown = Int(movie, "_root.CurrentSelectedChar", -1);
    if (member >= 0 && member <= 2 && shown != member) {
        movie.Set("_root.CurrentSelectedChar", flash::Value(member));
        movie.Set("_root.SelectedCharIndex", flash::Value(member));
        flash::Value args[2] = {flash::Value(member + Int(movie, "_root.BUTTON_SELECT_CHAR_0", 4)), flash::Value(Int(movie, "_root.SELECT_GROUP_CHARS", 0))};
        movie.Invoke("_root.buttonManager.selectButton", &result, args, 2);
        moved = true;
        if (g_lines++ < 200) Log("inventory: %s movie's member highlight %d moved to its handler's %d", side, shown, member);
    }
    int want = -1;
    bool const xmods = movie.Number("_root.guiMode", 0) == 1;
    if (xmods) {
        if (UBioSFHandler_XMods* x = XModsHandler(); x && x->m_nCurrentXModSlot >= 1) want = x->m_nCurrentXModSlot;
    } else {
        int const slots = Int(movie, "_root.nNumberOfActiveSlots", 0);
        for (int k = 1; k <= slots && k <= 8 && want < 0; ++k)
            if (Int(movie, kSlotFilter[k - 1], -1) == h->m_eCurrentSlot) want = k;
    }
    int const now = Int(movie, "_root.nCurrentSlotIndex", -1);
    if (want >= 1 && now != want) {
        flash::Value off[2] = {flash::Value(now), flash::Value(false)};
        if (now >= 1) movie.Invoke("_root.UpdateSlotIconStatus", &result, off, 2);
        movie.Set("_root.nCurrentSlotIndex", flash::Value(want));
        flash::Value on[3] = {flash::Value(want), flash::Value(true), flash::Value(false)};
        movie.Invoke("_root.UpdateSlotIconStatus", &result, on, 3);
        moved = true;
        if (g_lines++ < 200) Log("inventory: %s movie's %s slot %d moved to its handler's %d", side, xmods ? "X-mods" : "inventory", now, want);
    }
    return moved;
}

void WrapLoot() {
    if (flash::Movie const movie = flash::Movie::Of(LootPanel()); movie && LootStarted()) slider::Wrap(movie);
}

void WrapMovie() {
    flash::Movie const movie = flash::Movie::Of(Panel());
    if (movie) slider::Wrap(movie);
    if (!movie || movie.Defined("mecoop_ShowMods")) return;
    for (MovieFn const& f : g_fns)
        if (!movie.Defined(f.name)) return;
    for (MovieFn& f : g_fns) {
        if (!f.function) f.function = new flash::Function(f.body);
        std::string const original = std::string("mecoop_") + f.name;
        movie.Copy(f.name, original.c_str());
        flash::Value fn;
        movie.CreateFunction(&fn, f.function);
        movie.Set(f.name, fn);
    }
    if (g_lines++ < 200)
        Log("inventory: the inventory movie's ShowMods, CloseMods, ShowSelectedDetails, CloseRightDetails, ShowEquippedDetails and CloseLeftDetails wrapped");
}

void SwitchToChar(int member) {
    flash::Movie const movie = flash::Movie::Of(Panel());
    if (!movie) return;
    flash::Value result, arg(member);
    movie.Invoke("SwitchToChar", &result, &arg, 1);
}

void CallMovie(uint8_t which, int n) {
    flash::Movie const movie = flash::Movie::Of(Panel());
    if (!movie) return;
    flash::Value result, arg(n);
    movie.Invoke(MovieName(which), &result, which == R::kInvShowMods && n >= 0 ? &arg : nullptr, which == R::kInvShowMods && n >= 0 ? 1 : 0);
}

char const* MovieName(uint8_t which) {
    for (MovieFn const& f : g_fns)
        if (f.which == which) return f.name;
    return "?";
}

uint8_t BoxKind(UBioSFPanel* box) {
    UBioSFHandler_MessageBox* h = msgbox::HandlerOf(box);
    if (!h) return R::kInvBoxes;
    if (msgbox::OnItsOwnClock(h)) return R::kInvBoxes;
    UObject* object = nullptr;
    char const* function = nullptr;
    if (!msgbox::DelegateOf(h, &object, &function) || !function) return R::kInvBoxNotice;
    if (!strcmp(function, "EquipItemProcessDoubleCheck")) return R::kInvBoxEquip;
    if (!strcmp(function, "SalvageItemProcessDoubleCheck")) return R::kInvBoxSalvage;
    if (!strcmp(function, "SalvageXModProcessDoubleCheck")) return R::kInvBoxXModSalvage;
    if (!strcmp(function, "LootSalvageItemProcessDoubleCheck")) return R::kInvBoxLootSalvage;
    if (!strcmp(function, "SellItemDelegate")) return R::kInvBoxShopSale;
    if (!strcmp(function, "ConfirmSellAllJunk")) return R::kInvBoxShopJunk;
    return R::kInvBoxes;
}

char const* BoxName(uint8_t kind) {
    switch (kind) {
        case R::kInvBoxNotice: return "the notice (no delegate)";
        case R::kInvBoxEquip: return "the equip's transfer box";
        case R::kInvBoxSalvage: return "the salvage box";
        case R::kInvBoxXModSalvage: return "the X-mods' salvage box";
        case R::kInvBoxLootSalvage: return "Loot's salvage box";
        case R::kInvBoxShopSale: return "the shop's sale box";
        case R::kInvBoxShopJunk: return "the shop's sell-all-junk box";
        default: return "another box";
    }
}

void Redisplay(char const* why) {
    flash::Movie const movie = flash::Movie::Of(Panel());
    if (!movie || !Started()) return;
    if (movie.Number("_root.guiMode", 0) == 1) {
        UBioSFHandler_XMods* x = XModsHandler();
        if (!x) return;
        UBioSFHandler_XMods_execPopulateForCharacter_Parms p{};
        p.needsRefresh = 0;
        CallFunction(x, L"PopulateForCharacter", &p, true);
    } else {
        UBioSFHandler_Inventory* h = PcHandler();
        if (!h) return;
        UBioSFHandler_Inventory_execPopulateForCharacter_Parms p{};
        p.NeedRefresh = 0;
        CallFunction(h, L"PopulateForCharacter", &p, true);
    }
    if (g_lines++ < 200) Log("inventory: our %s list's rows shown again by its handler's own populate (%s)", movie.Number("_root.guiMode", 0) == 1 ? "X-mods" : "inventory", why);
}

uint8_t RebuildParts() {
    uint8_t const loot = LootPanel() && LootStarted() && LootHandler() ? R::kInvRebuildLoot : 0;
    if (!PcHandler()) return ScriptLoot() ? loot : 0;
    uint8_t const parts = InXMods() ? (XModsHandler() ? R::kInvRebuildXMods : 0) : R::kInvRebuildList;
    return parts | loot;
}

char const* RebuildLists(uint8_t parts) {
    UBioSFHandler_Inventory* h = PcHandler();
    if (!h && (parts & (R::kInvRebuildList | R::kInvRebuildXMods))) return "our inventory has no handler to rebuild its list";
    if (!h && !ScriptLoot()) return "neither our inventory nor a script's loot screen is up to rebuild";
    if (parts & R::kInvRebuildList) {
        if (InXMods()) return "our inventory shows its X-mods view, the host's its inventory view";
        UBioSFHandler_Inventory_execFloatingReinit_Parms p;
        CallFunction(h, L"FloatingReinit", &p, true);
    }
    if (parts & R::kInvRebuildXMods) {
        UBioSFHandler_XMods* x = XModsHandler();
        if (!x || !InXMods()) return "our inventory doesn't show its X-mods view, the host's does";
        if (UBioInventoryGuiInterface* view = x->m_oInvInterface) {
            UBioInventoryGuiInterface_execSelectItemSlot_Parms sp{};
            sp.eSlot = x->m_eCurrentItemSlot;
            CallFunction(view, L"SelectItemSlot", &sp, true);
        }
        UBioSFHandler_XMods_execPopulateForCharacter_Parms p{};
        p.needsRefresh = 1;
        CallFunction(x, L"PopulateForCharacter", &p, true);
    }
    if (parts & R::kInvRebuildLoot) {
        UBioSFHandler_Loot* l = LootStarted() ? LootHandler() : nullptr;
        if (!l) return "our Loot panel isn't up and started, the host's is";
        if (UBioInventoryGuiInterface* view = l->m_oInvInterface) {
            UBioInventoryGuiInterface_execSelectItemSlot_Parms sp{};
            sp.eSlot = 11;
            CallFunction(view, L"SelectItemSlot", &sp, true);
        }
        l->m_nShiftItemIndex = 0;
        UBioSFHandler_Loot_execPopulateLootItemList_Parms lp{};
        CallFunction(l, L"PopulateLootItemList", &lp, true);
        UBioSFHandler_Loot_execPopulateResourceList_Parms rp;
        CallFunction(l, L"PopulateResourceList", &rp, true);
    }
    ABioWorldInfo* w = nullptr;
    if (APlayerController* pc = LocalPlayerController(); pc && pc->WorldInfo && pc->WorldInfo->IsA(ABioWorldInfo::StaticClass()))
        w = static_cast<ABioWorldInfo*>(pc->WorldInfo);
    if (h && w && w->m_UIWorld && h->m_oLastSpawnedPawn) {
        UBioUIWorld_execUpdateAppearance_Parms up{};
        up.a_pOriginalPawn = h->m_oLastSpawnedPawn;
        CallFunction(w->m_UIWorld, L"UpdateAppearance", &up, true);
    }
    if (g_lines++ < 200)
        Log("inventory: our lists rebuilt by their handlers' own builders (%s%s%s)", parts & R::kInvRebuildList ? "the inventory's FloatingReinit " : "",
            parts & R::kInvRebuildXMods ? "the X-mods view's populate " : "", parts & R::kInvRebuildLoot ? "the Loot panel's populate" : "");
    return nullptr;
}

void PlantRow(int row) {
    UBioSFHandler_Inventory* h = PcHandler();
    UBioInventoryGuiInterface* view = h ? h->m_oInvInterface : nullptr;
    if (!view || row < 0 || static_cast<unsigned>(row) >= view->EquippableItemsList.Count()) return Log("inventory: test: plantrow: no such row %d", row);
    FItemInfo& info = view->EquippableItemsList.GetData()[row];
    int const was = info.InvIndex;
    info.InvIndex = -100;
    Log("inventory: test: a plant: our view's row %d's bag index written %d (was %d): the row no longer names its item there", row, info.InvIndex, was);
}

void SortCopy() {
    UBioSFHandler_Inventory* h = PcHandler();
    UBioInventoryGuiInterface* view = h ? h->m_oInvInterface : nullptr;
    if (!view) return Log("inventory: test: sortcopy: no inventory view");
    int const mode = (view->internalSortIndex + 1) % 3;
    view->internalSortIndex = mode;
    UBioInventoryGuiInterface_execSortEquippableItems_Parms p{};
    p.nSortMode = mode;
    CallFunction(view, L"SortEquippableItems", &p, true);
    UBioSFHandler_Inventory_execPopulateForCharacter_Parms pp{};
    pp.NeedRefresh = 1;
    CallFunction(h, L"PopulateForCharacter", &pp, true);
    std::vector<std::string> args;
    std::vector<R::ScreenRow> rows;
    char const* why = ParseSelection(Kept("host"), &args, &rows) ? ApplySelection(args, rows) : "no host's selection yet";
    Log("inventory: test: a plant: our view's sort index written %d, its list sorted by it (the view's own sort) and refreshed: another order than the host's; "
        "the selection on the host's item again: %s",
        mode, why ? why : "done");
}

}
