// Copyright © 2026 Konstantin Köppe and Dominik König (Mellow Fellows) and contributors (see CONTRIBUTORS)
// SPDX-License-Identifier: LicenseRef-MellowFellows-Noncommercial-1.0
// See LICENSE.md.
#include "shop.hpp"

#include <algorithm>
#include <cstdlib>
#include <cstring>
#include <string>
#include <utility>
#include <vector>

#include "LESDK/Headers.hpp"
#include "common/engine.hpp"
#include "core/base/log.hpp"
#include "bag.hpp"
#include "core/base/counters.hpp"
#include "core/ui/biosf.hpp"
#include "core/ui/hoverglow.hpp"
#include "slider.hpp"
#include "core/lockstep/kismet.hpp"
#include "screens.hpp"

using namespace mecoop;

namespace shop {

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

ABioWorldInfo* World() {
    APlayerController* pc = LocalPlayerController();
    return pc && pc->WorldInfo && pc->WorldInfo->IsA(ABioWorldInfo::StaticClass()) ? static_cast<ABioWorldInfo*>(pc->WorldInfo) : nullptr;
}

UBioInventory* ListOf(ABioShop* s, int k) {
    if (!s) return nullptr;
    return k == 0 ? s->m_inventoryPermanent : k == 1 ? s->m_inventoryPremium : k == 2 ? s->m_inventoryLimited : nullptr;
}

void KeyOf(UBioItem* item, R::ScreenRow* r) {
    r->id = item ? item->m_nID : 0;
    r->sophistication = r->maker = -1;
    if (item && item->IsA(UBioItemSophisticated::StaticClass())) {
        auto const* s = static_cast<UBioItemSophisticated const*>(item);
        r->sophistication = s->m_eSophistication, r->maker = s->m_manufacturer;
    }
}

int Int(flash::Movie const& movie, char const* path, int fallback) {
    return movie.Defined(path) ? static_cast<int>(movie.Number(path, fallback)) : fallback;
}

void HandleEvent(UBioSFHandler_Shop* h, uint8_t command, std::vector<std::string> const& arguments) {
    UBioSFHandler_Shop_execHandleEvent_Parms p{};
    p.nCommand = command;
    for (std::string const& a : arguments) p.Parameters.Add(FString(FromUtf8(a).c_str()));
    CallFunction(h, L"HandleEvent", &p, true);
}

void Factors(UBioSFHandler_Shop* h, float* buy, float* sell) {
    *buy = *sell = 0;
    ABioShop* s = h ? h->m_shop : nullptr;
    ABioWorldInfo* w = World();
    ABioPawn* shepard = w && w->m_playerSquad ? w->m_playerSquad->m_playerPawn : nullptr;
    UBioAttributesEpicPawn* a = shepard && shepard->m_oBehavior ? shepard->m_oBehavior->m_PawnAttributes : nullptr;
    if (!s || !a || !a->IsA(UBioAttributesPawnPlayer::StaticClass())) return;
    auto* p = static_cast<UBioAttributesPawnPlayer*>(a);
    float const adjustment = std::clamp(s->m_priceAdjustmentFactor, s->BIOSHOP_MINIMUM_PRICE_ADJUSTMENT, s->BIOSHOP_MAXIMUM_PRICE_ADJUSTMENT);
    *buy = std::clamp(h->DEFAULT_BUY_PRICE_FACTOR - adjustment - p->m_SkillHaggle.m_Current, h->MINIMUM_BUY_PRICE_FACTOR, h->MAXIMUM_BUY_PRICE_FACTOR);
    *sell = std::clamp(h->DEFAULT_SELL_PRICE_FACTOR + adjustment + p->m_SkillSalesman.m_Current, h->MINIMUM_SELL_PRICE_FACTOR, h->MAXIMUM_SELL_PRICE_FACTOR);
}

uint32_t Fnv(uint32_t h, void const* data, size_t n) {
    auto const* b = static_cast<unsigned char const*>(data);
    for (size_t i = 0; i < n; ++i) h = (h ^ b[i]) * 16777619u;
    return h;
}

uint32_t FoldItem(uint32_t h, R::ProgressionLiveItem const& it) {
    int32_t const ints[] = {it.id, it.manufacturer, it.plotConditional, it.flags, it.sophistication, static_cast<int32_t>(it.mods.size())};
    h = Fnv(h, ints, sizeof ints);
    for (R::ProgressionLiveMod const& m : it.mods) {
        int32_t const mints[] = {m.slot, m.id, m.manufacturer, m.plotConditional, m.sophistication};
        h = Fnv(h, mints, sizeof mints);
    }
    return h;
}

struct MovieFn {
    char const* name;
    uint8_t which;
    flash::FunctionBody body;
    flash::Function* function;
};

int BlockRow(flash::Movie const& movie, flash::CallParams const& call) {
    if (call.count < 1 || !call.args) return -1;
    movie.Set("_root.mecoop_block", call.args[0]);
    std::string const name = movie.Text("_root.mecoop_block._name");
    movie.Set("_root.mecoop_block", flash::Value());
    return name.rfind("content", 0) == 0 ? atoi(name.c_str() + 7) : -1;
}

void Run(flash::Movie const& movie, flash::CallParams const& call, uint8_t which, char const* name) {
    int const row = which == R::kShopJunk ? BlockRow(movie, call) : -1;
    if (!screens::ShopMovieBegin(which, row)) return;
    std::string const original = std::string("mecoop_") + name;
    movie.Invoke(original.c_str(), call.result, call.args, call.count);
    screens::ShopMovieEnd(which, row);
}
void BuyBody(flash::Movie const& m, flash::CallParams const& c) { Run(m, c, R::kShopBuyTab, "ClickBuyButton"); }
void SellBody(flash::Movie const& m, flash::CallParams const& c) { Run(m, c, R::kShopSellTab, "ClickSellButton"); }
void BuybackBody(flash::Movie const& m, flash::CallParams const& c) { Run(m, c, R::kShopBuybackTab, "ClickBuybackButton"); }
void SortBody(flash::Movie const& m, flash::CallParams const& c) { Run(m, c, R::kShopSort, "sortOnPress"); }
void JunkBody(flash::Movie const& m, flash::CallParams const& c) { Run(m, c, R::kShopJunk, "MarkAsJunk"); }
void SellAllBody(flash::Movie const& m, flash::CallParams const& c) { Run(m, c, R::kShopSellAllJunk, "sellAllJunk"); }
void CompareBody(flash::Movie const& m, flash::CallParams const& c) { Run(m, c, R::kShopCompare, "startComparePanelAnimation"); }

MovieFn g_fns[] = {
    {"ClickBuyButton", R::kShopBuyTab, &BuyBody, nullptr},
    {"ClickSellButton", R::kShopSellTab, &SellBody, nullptr},
    {"ClickBuybackButton", R::kShopBuybackTab, &BuybackBody, nullptr},
    {"sortOnPress", R::kShopSort, &SortBody, nullptr},
    {"MarkAsJunk", R::kShopJunk, &JunkBody, nullptr},
    {"sellAllJunk", R::kShopSellAllJunk, &SellAllBody, nullptr},
    {"startComparePanelAnimation", R::kShopCompare, &CompareBody, nullptr},
};

}

bool Install() {
    UClass* const classes[] = {UBioSFHandler_Shop::StaticClass(), ABioShop::StaticClass(), UBioItemSophisticated::StaticClass(),
                               UBioAttributesPawnPlayer::StaticClass(), ABioWorldInfo::StaticClass()};
    for (UClass* c : classes)
        if (!c) return Log("shop: WARNING a handler or shop class isn't found: the host's shop can't be shared"), false;
    return true;
}

void NewSession() {
    g_lines = 0;
}

void Uninstall() {
    hoverglow::Remove(Panel());
    flash::Movie const movie = flash::Movie::Of(Panel());
    if (movie) slider::Unwrap(movie);
    if (!movie || !movie.Defined("mecoop_ClickBuyButton")) return;
    for (MovieFn const& f : g_fns) {
        std::string const original = std::string("mecoop_") + f.name;
        movie.Copy(original.c_str(), f.name);
        movie.Set(original.c_str(), flash::Value());
    }
    Log("shop: the shop movie's own functions given back");
}

UBioSFPanel* Panel() {
    return Up("shop");
}

UBioSFHandler_Shop* Handler() {
    UBioSFPanel* panel = Panel();
    for (unsigned i = panel ? panel->ScriptHandlers.Count() : 0; i > 0; --i)
        if (UBioSFHandler* h = panel->ScriptHandlers.GetData()[i - 1]; h && h->nHandlerID == kShopId && h->IsA(UBioSFHandler_Shop::StaticClass()))
            return static_cast<UBioSFHandler_Shop*>(h);
    return nullptr;
}

std::string ShopPath() {
    UBioSFHandler_Shop* h = Handler();
    return h && h->m_shop ? kismet::PathOf(h->m_shop) : std::string();
}

bool HandlerReady() {
    UBioSFHandler_Shop* h = Handler();
    return h && h->m_preInitializationSucceeded && h->m_shop && h->m_inventoryInterface && h->m_combinedShopInventory;
}

R::ScreenRow RowAt(int row) {
    R::ScreenRow r;
    r.id = 0, r.invIndex = -1, r.sophistication = r.maker = 0;
    UBioSFHandler_Shop* h = Handler();
    UBioInventoryGuiInterface* view = h ? h->m_inventoryInterface : nullptr;
    if (!view || row < 0) return r;
    auto const& list = view->EquippableItemsList;
    if (static_cast<unsigned>(row) < list.Count()) {
        FItemInfo const& info = list.GetData()[row];
        r.invIndex = info.InvIndex;
        KeyOf(info.itemRef, &r);
        return r;
    }
    UBioInventory* combined = h->m_combinedShopInventory;
    int const plot = row - static_cast<int>(list.Count());
    if (h->m_isPlayerBuying && combined && plot >= 0 && static_cast<unsigned>(plot) < combined->m_aPlotItem.Count()) {
        r.invIndex = plot, r.id = combined->m_aPlotItem.GetData()[plot].m_exportID, r.sophistication = R::kShopPlotRow, r.maker = 0;
    }
    return r;
}

bool SameRow(R::ScreenRow const& a, R::ScreenRow const& b) {
    return a.invIndex == b.invIndex && a.id == b.id && a.sophistication == b.sophistication && a.maker == b.maker;
}

int RowOf(R::ScreenRow const& want) {
    UBioSFHandler_Shop* h = Handler();
    UBioInventoryGuiInterface* view = h ? h->m_inventoryInterface : nullptr;
    if (!view || (want.id == 0 && want.invIndex == -1)) return -1;
    auto const& list = view->EquippableItemsList;
    int const n = static_cast<int>(list.Count());
    UBioInventory* combined = h->m_combinedShopInventory;
    int const plots = h->m_isPlayerBuying && combined ? static_cast<int>(combined->m_aPlotItem.Count()) : 0;
    for (int row = 0; row < n + plots; ++row)
        if (SameRow(RowAt(row), want)) return row;
    return -1;
}

R::ShopView View() {
    R::ShopView v;
    UBioSFHandler_Shop* h = Handler();
    if (!h) return v;
    v.buying = h->m_isPlayerBuying ? 1 : 0, v.slot = h->m_currentSlot;
    if (UBioInventoryGuiInterface* view = h->m_inventoryInterface)
        v.sort = view->internalSortIndex >= 0 && view->internalSortIndex < 0xFF ? static_cast<uint8_t>(view->internalSortIndex) : 0xFF;
    v.row = RowAt(h->m_currentGUIIndex);
    return v;
}

std::string RowText(R::ScreenRow const& r) {
    if (r.id == 0 && r.invIndex == -1) return "no row";
    if (r.sophistication == R::kShopPlotRow) return "plot item " + std::to_string(r.id) + " at plot index " + std::to_string(r.invIndex);
    return "item " + std::to_string(r.id) + "/" + std::to_string(r.sophistication) + "/" + std::to_string(r.maker) + " at master index " + std::to_string(r.invIndex);
}

std::string ViewText(R::ShopView const& v) {
    if (v.buying == 0xFF) return "no shop view";
    return std::string(v.buying ? "buying" : "selling") + ", slot " + std::to_string(v.slot) + ", sort " + std::to_string(v.sort) + ", " + RowText(v.row);
}

std::vector<R::ScreenRow> RowsOf(uint8_t command, std::vector<std::string> const& arguments) {
    std::vector<R::ScreenRow> out;
    if (command != 5 || arguments.empty()) return out;
    R::ScreenRow r = RowAt(atoi(arguments[0].c_str()));
    if (r.id == 0 && r.invIndex == -1) return out;
    r.argument = 0;
    out.push_back(r);
    return out;
}

char const* MapRows(std::vector<R::ScreenRow> const& rows, std::vector<std::string>* arguments) {
    for (R::ScreenRow const& want : rows) {
        if (want.argument == R::kShopBasis) continue;
        int const row = RowOf(want);
        if (row < 0) return "the row's item isn't at its master index in our list";
        if (want.argument >= arguments->size()) return "a row names an argument the call hasn't";
        (*arguments)[want.argument] = std::to_string(row);
    }
    return nullptr;
}

int ActiveRow() {
    flash::Movie const movie = flash::Movie::Of(Panel());
    if (!movie) return -1;
    int const size = Int(movie, "_root.itemSlider.totalBlocks", 0), active = Int(movie, "_root.itemSlider.activeIndex", -1);
    return active >= 0 && active < size ? active : -1;
}

bool Shown(int row) {
    flash::Movie const movie = flash::Movie::Of(Panel());
    return movie && row >= 0 && row < Int(movie, "_root.itemSlider.totalBlocks", 0);
}

void SetActiveRow(int row) {
    if (!Shown(row)) return;
    slider::SetActive(flash::Movie::Of(Panel()), row);
}

int MovieTab() {
    flash::Movie const movie = flash::Movie::Of(Panel());
    return movie ? Int(movie, "_root.g_currentStoreState", -1) : -1;
}

bool CompareOpen() {
    flash::Movie const movie = flash::Movie::Of(Panel());
    return movie && movie.Bool("_root.g_isComparePanelOpen");
}

bool AcceptEnabled() {
    flash::Movie const movie = flash::Movie::Of(Panel());
    return movie && Int(movie, "_root.acceptBtn.mc._currentframe", 31) != 31;
}

bool ElementEnabled(char const* idVariable) {
    flash::Movie const movie = flash::Movie::Of(Panel());
    if (!movie) return false;
    flash::Value id, result;
    if (!movie.Get((std::string("_root.") + idVariable).c_str(), &id)) return false;
    movie.Invoke("_root.buttonManager.isElementEnabled", &result, &id, 1);
    return result.AsBool();
}

int JunkValue(int row) {
    flash::Movie const movie = flash::Movie::Of(Panel());
    if (!movie || row < 0) return -1;
    std::string const path = "_root.contenthold0.content" + std::to_string(row) + ".JunkIcon._currentframe";
    int const frame = Int(movie, path.c_str(), -1);
    return frame < 0 ? -1 : frame == 1 ? 0 : 1;
}

void WrapMovie() {
    flash::Movie const movie = flash::Movie::Of(Panel());
    if (movie) slider::Wrap(movie);
    if (!movie || movie.Defined("mecoop_ClickBuyButton")) return;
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
        Log("shop: the shop movie's ClickBuyButton, ClickSellButton, ClickBuybackButton, sortOnPress, MarkAsJunk, sellAllJunk and "
            "startComparePanelAnimation wrapped");
}

void CallMovie(uint8_t which, int row) {
    flash::Movie const movie = flash::Movie::Of(Panel());
    if (!movie) return;
    flash::Value result;
    if (which == R::kShopJunk) {
        flash::Value block;
        std::string const path = "_root.contenthold0.content" + std::to_string(row);
        if (row < 0 || !movie.Get(path.c_str(), &block)) return void(Log("shop: our MarkAsJunk finds no block of row %d", row));
        movie.Invoke(MovieName(which), &result, &block, 1);
        return;
    }
    movie.Invoke(MovieName(which), &result);
}

char const* MovieName(uint8_t which) {
    for (MovieFn const& f : g_fns)
        if (f.which == which) return f.name;
    return "?";
}

bool ReadSection(R::ShopSection* out, std::string* why) {
    UBioSFHandler_Shop* h = Handler();
    ABioShop* s = h ? h->m_shop : nullptr;
    ABioWorldInfo* w = World();
    if (!s || !w || !h->m_inventoryInterface) return *why = "no shop up", false;
    out->shop = kismet::PathOf(s);
    if (out->shop.size() > R::kMaxShopPath) return *why = "its path past the item's " + std::to_string(R::kMaxShopPath) + " bytes", false;
    for (int k = 0; k < 3; ++k) {
        UBioInventory* inv = ListOf(s, k);
        out->lists[k].clear(), out->plots[k].clear();
        if (!inv) continue;
        if (!bag::Read(inv, &out->lists[k], why)) return false;
        if (out->lists[k].size() > R::kMaxLootItems) return *why = "a list past the item's " + std::to_string(R::kMaxLootItems) + " items", false;
        if (inv->m_aPlotItem.Count() > R::kMaxShopPlots) return *why = "a list's plot items past the item's " + std::to_string(R::kMaxShopPlots), false;
        for (unsigned i = 0; i < inv->m_aPlotItem.Count(); ++i) {
            FBioPlotPseudoItem const& p = inv->m_aPlotItem.GetData()[i];
            out->plots[k].push_back({p.m_exportID, p.m_basePrice, p.m_LocalizedName, p.m_plotConditional});
        }
    }
    out->level = s->m_lastPlayerLevel, out->initialized = s->m_isInitialized ? 1 : 0, out->adjustment = s->m_priceAdjustmentFactor;
    out->buyback.clear();
    if (w->m_buybackItemArray.Count() > R::kMaxLootItems) return *why = "the buyback list past the item's limit", false;
    for (unsigned i = 0; i < w->m_buybackItemArray.Count(); ++i) out->buyback.push_back(bag::ItemOf(w->m_buybackItemArray.GetData()[i]));
    int const sort = h->m_inventoryInterface->internalSortIndex;
    out->sort = sort >= 0 && sort < 0xFF ? static_cast<uint8_t>(sort) : 0xFF;
    Factors(h, &out->buyFactor, &out->sellFactor);
    return true;
}

char const* ApplySection(R::ShopSection const& host, uint32_t gap) {
    UBioSFHandler_Shop* h = Handler();
    ABioShop* s = h ? h->m_shop : nullptr;
    ABioWorldInfo* w = World();
    if (!s || !w || !h->m_inventoryInterface) return "we have no shop up";
    if (kismet::PathOf(s) != host.shop) {
        Log("shop: WARNING the host's section is of %s, our shop is %s", host.shop.c_str(), kismet::PathOf(s).c_str());
        return "our shop isn't the host's";
    }
    bag::Done total;
    std::string failed;
    bool same = true;
    for (int k = 0; k < 3; ++k) {
        UBioInventory* inv = ListOf(s, k);
        if (!inv) {
            if (!host.lists[k].empty()) failed = "a list of ours is missing";
            continue;
        }
        bag::Done d;
        std::string const f = bag::Reconcile(inv, host.lists[k], &d);
        if (!f.empty() && failed.empty()) failed = f;
        same &= f.empty() && bag::Same(inv, host.lists[k]);
        total.exact += d.exact, total.fixed += d.fixed, total.made += d.made, total.removed += d.removed, total.added += d.added;
        total.reordered |= d.reordered;
    }
    bool buybackSame = w->m_buybackItemArray.Count() == host.buyback.size();
    for (size_t i = 0; buybackSame && i < host.buyback.size(); ++i) buybackSame = bag::SameItem(w->m_buybackItemArray.GetData()[i], host.buyback[i]);
    unsigned buybackMade = 0;
    bool const buybackWritten = !buybackSame;
    if (buybackWritten) {
        std::vector<UBioItem*> pool;
        while (w->m_buybackItemArray.Count()) {
            ABioWorldInfo_execRemoveBuybackItem_Parms r{};
            r.Index = static_cast<int>(w->m_buybackItemArray.Count()) - 1;
            unsigned const before = w->m_buybackItemArray.Count();
            CallFunction(w, L"RemoveBuybackItem", &r, true);
            if (w->m_buybackItemArray.Count() >= before) break;
            if (r.ReturnValue) pool.push_back(r.ReturnValue);
        }
        for (size_t i = host.buyback.size(); i-- > 0;) {
            UBioItem* item = nullptr;
            for (UBioItem*& p : pool)
                if (p && bag::SameItem(p, host.buyback[i])) {
                    item = std::exchange(p, nullptr);
                    break;
                }
            if (!item) {
                std::string why;
                item = bag::Make(host.buyback[i], bag::Bag(), &why);
                if (!item) {
                    if (failed.empty()) failed = "an item of the host's buyback list couldn't be made: " + why;
                    break;
                }
                ++buybackMade;
            }
            ABioWorldInfo_execAddBuybackItem_Parms a{};
            a.Item = item;
            CallFunction(w, L"AddBuybackItem", &a, true);
        }
        buybackSame = w->m_buybackItemArray.Count() == host.buyback.size();
        for (size_t i = 0; buybackSame && i < host.buyback.size(); ++i) buybackSame = bag::SameItem(w->m_buybackItemArray.GetData()[i], host.buyback[i]);
    }
    int const sortBefore = h->m_inventoryInterface->internalSortIndex;
    if (host.sort != 0xFF) h->m_inventoryInterface->internalSortIndex = host.sort;
    bool plotsSame = true;
    for (int k = 0; k < 3; ++k) {
        UBioInventory* inv = ListOf(s, k);
        unsigned const n = inv ? inv->m_aPlotItem.Count() : 0;
        plotsSame &= n == host.plots[k].size();
        for (unsigned i = 0; plotsSame && i < n; ++i) {
            FBioPlotPseudoItem const& p = inv->m_aPlotItem.GetData()[i];
            plotsSame = R::ShopPlot{p.m_exportID, p.m_basePrice, p.m_LocalizedName, p.m_plotConditional} == host.plots[k][i];
        }
    }
    bool const scalarsSame = s->m_lastPlayerLevel == host.level && (s->m_isInitialized ? 1 : 0) == host.initialized && s->m_priceAdjustmentFactor == host.adjustment;
    float buy = 0, sell = 0;
    Factors(h, &buy, &sell);
    bool const factorsSame = buy == host.buyFactor && sell == host.sellFactor;
    bool const changed = total.fixed || total.made || total.removed || total.added || total.reordered || buybackWritten ||
                         sortBefore != h->m_inventoryInterface->internalSortIndex;
    counters::Add("screens: shop section", changed ? "written" : "equal",
                  "%zu+%zu+%zu items, %zu bought back at gap %u: %u kept, %u fixed, %u made, %u removed, %u added%s; sort %d -> %d; the buyback %s, %u made",
                  host.lists[0].size(), host.lists[1].size(), host.lists[2].size(), host.buyback.size(), gap, total.exact, total.fixed, total.made, total.removed,
                  total.added, total.reordered ? ", reordered" : "", sortBefore, h->m_inventoryInterface->internalSortIndex,
                  !buybackWritten ? "kept" : buybackSame ? "written" : "NOT the host's", buybackMade);
    if (g_lines++ < 200)
        Log("shop: the host's shop at gap %u (%s: %s; %s; %s; buyback %s; sort %d) made ours in %s: %u kept, %u fixed, %u made, %u removed, %u added%s; the "
            "buyback %s (%u made); our sort %d -> %d; plot items %s, level %d/%d, initialized %d/%d, adjustment %.3f/%.3f, factors %.3f %.3f / %.3f %.3f",
            gap, host.shop.c_str(), bag::Text(host.lists[0]).c_str(), bag::Text(host.lists[1]).c_str(), bag::Text(host.lists[2]).c_str(),
            bag::Text(host.buyback).c_str(), host.sort, changed ? "the game's own calls" : "nothing (ours was the host's already)", total.exact, total.fixed,
            total.made, total.removed, total.added, total.reordered ? ", the host's order written" : "", buybackSame ? "the host's" : "NOT the host's", buybackMade,
            sortBefore, h->m_inventoryInterface->internalSortIndex, plotsSame ? "the same" : "DIFFERENT", s->m_lastPlayerLevel, host.level,
            s->m_isInitialized ? 1 : 0, host.initialized, s->m_priceAdjustmentFactor, host.adjustment, buy, sell, host.buyFactor, host.sellFactor);
    if (!failed.empty()) {
        Log("shop: WARNING the host's shop couldn't be made ours (%s)", failed.c_str());
        return "our shop couldn't be made the host's";
    }
    if (!same) return "our shop's lists aren't the host's after its section";
    if (!buybackSame) return "our buyback list isn't the host's after its section";
    if (!plotsSame) return "our shop's plot items aren't the host's";
    if (!scalarsSame) return "our shop's level, initialized bit or adjustment isn't the host's";
    if (!factorsSame) return "our price factors (Shepard's Haggle or Salesman) aren't the host's";
    return nullptr;
}

char const* Rebuild() {
    UBioSFHandler_Shop* h = Handler();
    if (!HandlerReady()) return "no shop up to rebuild";
    UBioSFHandler_Shop_execRebuildAndUpdateShopInventory_Parms p{};
    p.nSetGUIIndex = h->m_currentGUIIndex, p.needsFullRefresh = 0;
    CallFunction(h, L"RebuildAndUpdateShopInventory", &p, true);
    UBioSFHandler_Shop_execUpdatePartyCash_Parms c{};
    CallFunction(h, L"UpdatePartyCash", &c, true);
    if (g_lines++ < 200) Log("shop: our shop's lists rebuilt by its handler's own rebuild (row %d) and its credits shown again", h->m_currentGUIIndex);
    return nullptr;
}

char const* FollowRow(R::ScreenRow const& host, bool movie) {
    UBioSFHandler_Shop* h = Handler();
    if (!h || !HandlerReady()) return nullptr;
    if (host.id == 0 && host.invIndex == -1) return nullptr;
    if (!SameRow(RowAt(h->m_currentGUIIndex), host)) {
        int const row = RowOf(host);
        if (row < 0) return "the host's current row's item isn't in our list";
        int const was = h->m_currentGUIIndex;
        HandleEvent(h, 5, {std::to_string(row)});
        counters::Add("shop: our row put on the host's", {}, "%d -> %d (%s)", was, row, RowText(host).c_str());
        if (g_lines++ < 200) Log("shop: our handler's current row %d put on the host's item (%s): row %d", was, RowText(host).c_str(), row);
    }
    if (movie && ActiveRow() != h->m_currentGUIIndex) SetActiveRow(h->m_currentGUIIndex);
    return nullptr;
}

uint32_t Fold() {
    UBioSFHandler_Shop* h = Handler();
    ABioShop* s = h ? h->m_shop : nullptr;
    ABioWorldInfo* w = World();
    if (!s || !w) return 0;
    uint32_t f = 2166136261u;
    for (int k = 0; k < 3; ++k) {
        UBioInventory* inv = ListOf(s, k);
        f = bag::Fold(f, inv);
        for (unsigned i = 0; inv && i < inv->m_aPlotItem.Count(); ++i) {
            FBioPlotPseudoItem const& p = inv->m_aPlotItem.GetData()[i];
            int32_t const ints[] = {p.m_exportID, p.m_basePrice, p.m_LocalizedName, p.m_plotConditional};
            f = Fnv(f, ints, sizeof ints);
        }
    }
    struct {
        int32_t level, initialized;
        float adjustment;
        int32_t buyback;
    } const scalars{s->m_lastPlayerLevel, s->m_isInitialized ? 1 : 0, s->m_priceAdjustmentFactor, static_cast<int32_t>(w->m_buybackItemArray.Count())};
    f = Fnv(f, &scalars, sizeof scalars);
    for (unsigned i = 0; i < w->m_buybackItemArray.Count(); ++i) f = FoldItem(f, bag::ItemOf(w->m_buybackItemArray.GetData()[i]));
    R::ShopView const v = View();
    int32_t const view[] = {v.buying, v.slot, v.sort, v.row.invIndex, v.row.id, v.row.sophistication, v.row.maker, MovieTab(), CompareOpen() ? 1 : 0};
    f = Fnv(f, view, sizeof view);
    return f ? f : 1;
}

void SortCopy() {
    UBioSFHandler_Shop* h = Handler();
    UBioInventoryGuiInterface* view = h ? h->m_inventoryInterface : nullptr;
    if (!view || !HandlerReady()) return Log("shop: test: sortcopy: no shop up");
    R::ScreenRow const current = RowAt(h->m_currentGUIIndex);
    auto& list = view->EquippableItemsList;
    unsigned const n = list.Count();
    std::vector<unsigned char> tmp(sizeof(FItemInfo));
    for (unsigned i = 0, j = n ? n - 1 : 0; i < j; ++i, --j) {
        auto* a = reinterpret_cast<unsigned char*>(&list.GetData()[i]);
        auto* b = reinterpret_cast<unsigned char*>(&list.GetData()[j]);
        memcpy(tmp.data(), a, sizeof(FItemInfo)), memcpy(a, b, sizeof(FItemInfo)), memcpy(b, tmp.data(), sizeof(FItemInfo));
    }
    int const row = std::max(RowOf(current), 0);
    UBioSFHandler_Shop_execUpdateEntireShopList_Parms u{};
    u.nSetGUIIndex = row, u.fullRefresh = 1;
    CallFunction(h, L"UpdateEntireShopList", &u, true);
    UBioSFHandler_Shop_execUpdateCurrentIndex_Parms c{};
    c.nRequestedGUIIndex = row;
    CallFunction(h, L"UpdateCurrentIndex", &c, true);
    Log("shop: test: a plant: our shop's list reversed (%u rows, its sort index %d kept) and shown again, our current row on its item (%s) at row %d: "
        "another order than the host's",
        n, view->internalSortIndex, RowText(current).c_str(), row);
}

}
