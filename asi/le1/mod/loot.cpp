// Copyright © 2026 Konstantin Köppe and Dominik König (Mellow Fellows) and contributors (see CONTRIBUTORS)
// SPDX-License-Identifier: LicenseRef-MellowFellows-Noncommercial-1.0
// See LICENSE.md.
#include "loot.hpp"

#include <algorithm>
#include <cstring>
#include <string>
#include <utility>
#include <vector>

#include "LESDK/Headers.hpp"
#include "bag.hpp"
#include "common/engine.hpp"
#include "core/base/log.hpp"
#include "core/base/objref.hpp"
#include "core/base/reflect.hpp"
#include "core/base/counters.hpp"
#include "core/ui/biosf.hpp"
#include "hacks.hpp"
#include "inventory.hpp"
#include "core/lockstep/kismet.hpp"
#include "kismet_reach.hpp"
#include "core/lockstep/lockstep.hpp"
#include "msgbox.hpp"
#include "net.hpp"
#include "notice.hpp"
#include "recorder_items.hpp"
#include "screens.hpp"

using namespace mecoop;
using kismet::PathOf;
namespace R = mecoop::record;

namespace loot {

namespace {

struct Fns {
    UFunction* showLoot = nullptr;
    UFunction* enableMode = nullptr;
    UFunction* showShop = nullptr;
    UFunction* showParty = nullptr;
    UFunction* showInventory = nullptr;
    UFunction* endGame = nullptr;
    UFunction* autoSave = nullptr;
    UFunction* quickSave = nullptr;
    UFunction* clearGame = nullptr;
    UFunction* used = nullptr;
    UFunction* lootEvent = nullptr;
    UFunction* lootSalvage = nullptr;
    UFunction* lootLimits = nullptr;
    UFunction* relate = nullptr;
    UFunction* openers[11] = {};
} g_fn;
constexpr int kKeyOpeners = 5;
char const* const kOpenerPaths[11] = {
    "SFXGame.SFXGameModeBase.ShowSquadGui",      "SFXGame.SFXGameModeBase.ShowEquipmentGui",
    "SFXGame.SFXGameModeBase.ShowJournalGui",    "SFXGame.SFXGameModeBase.ShowCodexGui",
    "SFXGame.SFXGameModeBase.ShowMapGui",        "SFXGame.SFXGameModeBase.ShowMenuGui",
    "SFXGame.SFXGameModeVehicle.ShowMenuGui",    "SFXGame.SFXGameModeCommand.ShowMenuGui",
    "SFXGame.SFXGameModePowerWheel.ShowMenuGui", "SFXGame.SFXGameModeWeaponWheel.ShowMenuGui",
    "SFXGame.SFXGameModePhoto.ShowMenuGui",
};
bool g_installed = false;

enum class Rest : uint8_t {
    None,
    FrameStart,
    AfterPassScreen,
    Now,
    Done,
};
enum class Removal : uint8_t {
    FrameStart,
    NowNoHud,
    NowHud,
};

struct Screen {
    ObjRef<UBioSFPanel> panel;
    ObjRef<UBioSFHandler_Loot> handler;
    ObjRef<UBioInventory> list;
    ObjRef<ULevelStreaming> level;
    std::string crate;
    int bagAtStart = -1;
    bool running = false;
    unsigned frames = 0;
    bool levelGone = false;
    std::vector<ObjRef<UBioSFPanel>> boxes;
    bool closing = false;
    std::string why;
    Rest rest = Rest::None;
    bool removeDue = false;
    uint32_t interaction = 0;
    uint32_t request = 0;
    uint8_t requestKind = 0;
    unsigned dropped = 0;
};
Screen g_screen;
uint32_t g_opening = 0;
bool g_travelDue = false;
bool g_travelWarned = false;
unsigned g_frame = 0, g_travelFrame = 0;
std::vector<uint32_t> g_sent;

struct Partner {
    uint32_t interaction = 0;
    ObjRef<ABioArtPlaceable> crate;
    ObjRef<UBioInventory> list;
    ObjRef<ULevelStreaming> level;
    std::string path;
    int bagAtStart = -1;
    bool levelGone = false;
    bool closing = false;
    std::string why;
    uint8_t code = 0;
    Rest rest = Rest::None;
    bool closeDue = false;
    bool closeRecorded = false;
};
Partner g_partners[2];
int SlotOf(Partner const& pt) {
    return static_cast<int>(&pt - g_partners) + 1;
}
bool OursItem(R::ScreenCommand const& item) {
    return R::PersonalOwner(item) == net::OwnSlot();
}

struct CrateDue {
    ObjRef<ABioArtPlaceable> crate;
    std::string path;
    char const* why = "";
    int owner = 0;
};
std::vector<CrateDue> g_cratesDue;
struct Relate {
    FFrame* frame = nullptr;
    ObjRef<UBioArtPlaceableBehavior> behaviour;
    bool held = false;
};
std::vector<Relate> g_relates;
unsigned g_crateLines = 0;
void MarkCrate(ABioArtPlaceable* crate, char const* why, int owner = 0);
std::vector<uint32_t> g_endedUses[2];
void UseEnded(int slot, uint32_t interaction) {
    if (!interaction || slot < 1 || slot > 2) return;
    std::vector<uint32_t>& ended = g_endedUses[slot - 1];
    ended.push_back(interaction);
    if (ended.size() > 8) ended.erase(ended.begin());
}
bool g_session = false;
bool g_capDue = false;
std::vector<ObjRef<UBioInventory>> g_stranded;

struct ShowCall {
    FFrame* frame;
    UBioSFPanel* before;
};
std::vector<ShowCall> g_shows;

struct Success {
    ObjRef<ABioArtPlaceable> object;
    uint32_t interaction = 0;
    int slot = 0;
};
std::vector<Success> g_successes;

struct Redirect {
    FFrame* frame = nullptr;
    ObjRef<ABioArtPlaceable> object;
    std::string path;
    uint32_t owner = 0, interaction = 0;
    int slot = 0;
};
Redirect g_redirect;

std::vector<FFrame*> g_handlerCalls;
uint32_t g_handlerFold = 0;
std::vector<UBioSFPanel*> g_boxesBefore;

ABioWorldInfo* World() {
    APlayerController* pc = LocalPlayerController();
    return pc && pc->WorldInfo && pc->WorldInfo->IsA(ABioWorldInfo::StaticClass()) ? static_cast<ABioWorldInfo*>(pc->WorldInfo) : nullptr;
}

UMassEffectGuiManager* Gui() {
    UBioSFManager* m = flash::Manager();
    return m && m->IsA(UMassEffectGuiManager::StaticClass()) ? static_cast<UMassEffectGuiManager*>(m) : nullptr;
}

ABioPlayerController* BioPc() {
    APlayerController* pc = LocalPlayerController();
    return pc && pc->IsA(ABioPlayerController::StaticClass()) ? static_cast<ABioPlayerController*>(pc) : nullptr;
}

USFXGameModeManager* Modes() {
    ABioPlayerController* pc = BioPc();
    return pc ? pc->GameModeManager : nullptr;
}

USFXGameModeBase* ModeAt(int index) {
    USFXGameModeManager* m = Modes();
    return m && index >= 0 && static_cast<unsigned>(index) < m->GameModes.Count() ? m->GameModes.GetData()[index] : nullptr;
}

bool Session() {
    return net::HostWithPartner() || net::ClientInSession();
}

int BagCount() {
    ABioWorldInfo* w = World();
    ABioPlayerSquad* squad = w ? w->m_playerSquad : nullptr;
    return squad && squad->m_Inventory ? static_cast<int>(squad->m_Inventory->m_aItem.Count()) : -1;
}

std::string ListText(UBioInventory* list) {
    if (!list) return "none";
    char buf[160];
    snprintf(buf, sizeof buf, "%u items, credits %d, grenades %d, medi-gel %.0f, omni-gel %.1f", list->m_aItem.Count(), list->m_nResourceCredits,
             list->m_nResourceGrenades, list->m_fResourceMedigel, list->m_fResourceSalvage);
    return buf;
}

AActor* ContainerOf(UBioInventory* list) {
    UObject* outer = list ? list->Outer : nullptr;
    return outer && outer->IsA(UBioActorBehavior::StaticClass()) ? static_cast<UBioActorBehavior*>(outer)->Owner : nullptr;
}

ULevelStreaming* LevelOf(AActor* actor) {
    ABioWorldInfo* w = World();
    UObject* level = actor ? actor->Outer : nullptr;
    for (unsigned i = 0; w && level && i < w->StreamingLevels.Count(); ++i)
        if (ULevelStreaming* l = w->StreamingLevels.GetData()[i]; l && reinterpret_cast<UObject*>(l->LoadedLevel) == level) return l;
    return nullptr;
}

bool OwnBox(UBioSFPanel* panel) {
    for (ObjRef<UBioSFPanel> const& b : g_screen.boxes)
        if (b.Is(panel)) return true;
    return false;
}

std::vector<UBioSFPanel*> Boxes() {
    std::vector<UBioSFPanel*> out;
    UBioSFManager* m = flash::Manager();
    for (unsigned i = 0; m && i < m->m_lstPanels.Count(); ++i) {
        UBioSFPanel* p = m->m_lstPanels.GetData()[i];
        char const* t = p ? p->nmTag.GetName() : nullptr;
        if (t && !p->bToBeRemoved && _stricmp(t, "MessageBox") == 0) out.push_back(p);
    }
    return out;
}

bool OtherBoxUp() {
    for (UBioSFPanel* b : Boxes())
        if (!OwnBox(b)) return true;
    return false;
}

bool GuiModeOwnOnly() {
    USFXGameModeBase* mode = ModeAt(7);
    if (!mode || !mode->IsA(USFXGameModeGUI::StaticClass())) return false;
    auto* gui = static_cast<USFXGameModeGUI*>(mode);
    bool const loot = inventory::PersonalLoot() != nullptr;
    int unnamed = 1;
    for (unsigned i = 0; i < gui->StackedGuis.Count(); ++i) {
        SFXName const& n = gui->StackedGuis.GetData()[i];
        char const* text = n.GetName();
        if (loot && text && n.Number == 0 && !strcmp(text, "Loot")) continue;
        if (hacks::OwnsGuiEntry(n, &unnamed)) continue;
        bool box = false;
        for (ObjRef<UBioSFPanel> const& b : g_screen.boxes)
            if (UBioSFPanel* p = b.Get())
                if (UBioSFHandler_MessageBox* h = msgbox::HandlerOf(p); h && h->Name == n) box = true;
        if (!box) return false;
    }
    return true;
}

void Note(char const* what) {
    counters::Add("loot:", what);
}

void GiveBack(char const* why) {
    ABioWorldInfo* w = World();
    UMassEffectGuiManager* gui = Gui();
    if (!w || !gui) return;
    bool const was = w->bPlayersOnly != 0;
    w->bPlayersOnly = gui->m_bGameWasPaused;
    g_screen.running = true;
    Log("loot: our personal loot screen over %s runs the world (%s): players-only %d -> %d (the value ShowLootGui saved)", g_screen.crate.c_str(), why, was ? 1 : 0,
        w->bPlayersOnly ? 1 : 0);
}

void Freeze(char const* why) {
    ABioWorldInfo* w = World();
    if (!w) return;
    w->bPlayersOnly = 1;
    g_screen.running = false;
    Log("loot: our personal loot screen over %s holds the world again (%s): players-only on, the game alone's form", g_screen.crate.c_str(), why);
}

void Adopt(UBioSFPanel* panel, char const* how) {
    g_screen = {};
    UBioSFHandler_Loot* h = inventory::PersonalHandler();
    g_screen.panel = panel, g_screen.handler = h;
    g_screen.interaction = g_opening;
    UBioInventory* list = h ? h->m_oLootInventory : nullptr;
    g_screen.list = list;
    AActor* crate = ContainerOf(list);
    g_screen.crate = crate ? PathOf(crate) : list ? PathOf(list) : "?";
    g_screen.level = LevelOf(crate);
    g_screen.bagAtStart = BagCount();
    ABioWorldInfo* w = World();
    g_screen.running = Session() && w && !w->bPlayersOnly;
    Log("loot: our personal loot screen over %s %s: %s; the bag %d items; its level %s; %s", g_screen.crate.c_str(), how, ListText(list).c_str(), g_screen.bagAtStart,
        g_screen.level.Kept() ? PathOf(g_screen.level.Raw()).c_str() : "the persistent level's", Session() ? "a session" : "no session (the game's own freeze)");
}

bool HostHere() {
    return net::HostWithPartner();
}

bool OwnUp() {
    return g_screen.panel.Get() && !g_screen.closing && Session();
}

bool Active() {
    return OwnUp() && HostHere();
}

bool PartnerActive(Partner const& pt) {
    return pt.interaction && !pt.closing && HostHere();
}

void MoveRest() {
    if (g_screen.rest == Rest::Done || g_screen.rest == Rest::None) return;
    g_screen.rest = Rest::Done;
    UBioInventory* list = g_screen.list.Get();
    if (!list) return Log("loot: WARNING our personal loot screen's list over %s is gone before its rest went to the pending loot: its rest is lost", g_screen.crate.c_str());
    if (!list->m_aItem.Count() && !list->m_nResourceCredits && !list->m_nResourceGrenades && !list->m_fResourceMedigel && !list->m_fResourceSalvage)
        return Log("loot: our personal loot screen over %s left nothing in its list (its rest empty)", g_screen.crate.c_str());
    if (!lockstep::Driven()) net::HostLootToPending(list, (g_screen.crate + ", our personal loot screen's rest").c_str());
}

bool NoOtherUi() {
    USFXGameModeManager* m = Modes();
    return m && m->CurrentMode == 0 && Boxes().empty();
}

void ShowHud() {
    UMassEffectGuiManager* gui = Gui();
    if (!gui) return;
    UMassEffectGuiManager_eventShowHUD_Parms p{};
    CallFunction(gui, L"ShowHUD", &p, true);
}

void Remove(bool hud) {
    g_screen.removeDue = false;
    unsigned boxes = 0;
    for (ObjRef<UBioSFPanel> const& b : g_screen.boxes) {
        UBioSFPanel* p = b.Get();
        if (!p || p->bToBeRemoved || !flash::IsOpen(p)) continue;
        msgbox::Dismiss(p, g_screen.crate.c_str());
        ++boxes;
    }
    UBioSFPanel* panel = g_screen.panel.Get();
    bool const up = panel && flash::IsOpen(panel) && !panel->bToBeRemoved;
    if (up) flash::ClosePanel(panel);
    bool shown = false;
    if (hud) {
        UMassEffectGuiManager* gui = Gui();
        if (gui && !gui->m_bSFHudDisplayed && NoOtherUi()) ShowHud(), shown = true;
    }
    Log("loot: our personal loot screen over %s removed (%s): its panel %s, %u own boxes closed with no answer, the HUD %s", g_screen.crate.c_str(), g_screen.why.c_str(),
        up ? "removed" : "gone already", boxes, shown ? "shown by our close (no other UI up)" : hud ? "left to the UI up" : "left to the UI coming in this call");
}

void Close(char const* why, Rest rest, Removal removal, bool note = true) {
    if (!g_screen.panel.Kept()) return;
    if (lockstep::Driven()) rest = Rest::None;
    if (!g_screen.closing && g_screen.interaction) {
        if (g_screen.request) Log("loot: our request %u on our closing personal loot screen ends with it (its input hold too)", g_screen.request);
        g_screen.request = 0;
        if (note) notice::Interrupted(notice::Personal::Loot);
    }
    if (!g_screen.closing) {
        g_screen.closing = true, g_screen.why = why, g_screen.rest = rest, g_screen.removeDue = true;
        Note(why);
        Log("loot: our personal loot screen over %s closes: %s (its rest %s, its panel %s; its Take All and salvage refused from now)", g_screen.crate.c_str(), why,
            rest == Rest::None ? "stays (the reload or the save decides)" : rest == Rest::Now ? "to the pending loot now" : rest == Rest::AfterPassScreen
                ? "to the pending loot after the pass's screen closes" : "to the pending loot at our next frame start",
            removal == Removal::FrameStart ? "at our next frame start" : "now");
    } else if (rest == Rest::Now && g_screen.rest != Rest::Done && g_screen.rest != Rest::Now) {
        Log("loot: our closing personal loot screen over %s: its rest now (%s)", g_screen.crate.c_str(), why);
        g_screen.rest = Rest::Now;
    } else if (rest == Rest::AfterPassScreen && g_screen.rest == Rest::FrameStart) {
        g_screen.rest = Rest::AfterPassScreen;
    }
    if (g_screen.rest == Rest::Now) MoveRest();
    if (removal != Removal::FrameStart && g_screen.removeDue) Remove(removal == Removal::NowHud);
}

char const* CloseText(uint8_t code) {
    switch (code) {
        case R::kLootCloseStory: return "a story's loot screen opens";
        case R::kLootCloseScene: return "a scene's mode";
        case R::kLootCloseBox: return "a pass's paused unit";
        case R::kLootCloseShop: return "a shop or the squad screen opens";
        case R::kLootCloseMenu: return "a followed menu's opener";
        case R::kLootCloseGameOver: return "game over";
        case R::kLootCloseSave: return "a resync's or a join's save";
        case R::kLootCloseAutosave: return "the game's autosave";
        case R::kLootCloseTransition: return "a level transition";
        case R::kLootCloseLevel: return "the container's level is asked out";
        case R::kLootCloseLocker: return "the crew locker opens";
        case R::kLootCloseRefused: return "a request of its refused with no way on here";
        default: return "?";
    }
}

void PartnerRecordClose(Partner& pt) {
    if (!pt.closeDue || rec::CurrentUnit()) return;
    pt.closeDue = false;
    R::ScreenCommand item;
    item.screen = R::Screen::CharacterRecord, item.call = R::MenuCall::LootClose, item.command = pt.code, item.interaction = pt.interaction;
    item.page = static_cast<uint8_t>(SlotOf(pt));
    rec::ItemPlace const place = rec::OnScreenCommand(item);
    pt.closeRecorded = place.recorded;
    Log("loot: player %d's personal loot screen over %s (use %u): its close's item (%s) %s", SlotOf(pt) + 1, pt.path.c_str(), pt.interaction, pt.why.c_str(),
        place.recorded ? ("in gap " + std::to_string(place.gap)).c_str() : "not recorded (no records: player 2's own close or its load takes it)");
}

void PartnerMoveRest(Partner& pt) {
    if (pt.rest == Rest::Done || pt.rest == Rest::None) return;
    pt.rest = Rest::Done;
    UBioInventory* list = pt.list.Get();
    if (!list) return Log("loot: WARNING player %d's personal loot screen's list over %s is gone before its rest went to the pending loot: its rest is lost", SlotOf(pt) + 1, pt.path.c_str());
    if (!list->m_aItem.Count() && !list->m_nResourceCredits && !list->m_nResourceGrenades && !list->m_fResourceMedigel && !list->m_fResourceSalvage)
        return Log("loot: player %d's personal loot screen over %s left nothing in its list (its rest empty)", SlotOf(pt) + 1, pt.path.c_str());
    net::HostLootToPending(list, (pt.path + ", player " + std::to_string(SlotOf(pt) + 1) + "'s personal loot screen's rest").c_str());
    MarkCrate(pt.crate.Get(), "a player's screen's rest to the pending loot", SlotOf(pt));
}

bool PartnerRestOwed(Partner const& pt) {
    return pt.interaction && (!pt.closing || pt.rest == Rest::Now || pt.rest == Rest::FrameStart || pt.rest == Rest::AfterPassScreen);
}

void PartnerTidy(Partner& pt) {
    if (!pt.closing || pt.closeDue || (pt.rest != Rest::Done && pt.rest != Rest::None)) return;
    if (pt.closeRecorded) UseEnded(SlotOf(pt), pt.interaction);
    pt = {};
}

void PartnerClose(Partner& pt, char const* why, uint8_t code, Rest rest) {
    if (!pt.interaction) return;
    if (!pt.closing) {
        pt.closing = true, pt.why = why, pt.code = code, pt.rest = rest, pt.closeDue = true;
        counters::Add("loot: player 2's screen closes:", why);
        Log("loot: player %d's personal loot screen over %s (use %u) closes: %s (its rest %s; its close's item %s)", SlotOf(pt) + 1, pt.path.c_str(), pt.interaction, why,
            rest == Rest::None ? "stays (the reload or the save decides)" : rest == Rest::Now ? "to the pending loot now" : rest == Rest::AfterPassScreen
                ? "to the pending loot after the pass's screen closes" : "to the pending loot at our next frame start",
            rec::CurrentUnit() ? "at our next frame start" : "now");
    } else if (rest == Rest::Now && pt.rest != Rest::Done && pt.rest != Rest::Now) {
        pt.rest = Rest::Now;
    } else if (rest == Rest::AfterPassScreen && pt.rest == Rest::FrameStart) {
        pt.rest = Rest::AfterPassScreen;
    }
    PartnerRecordClose(pt);
    if (pt.rest == Rest::Now) PartnerMoveRest(pt);
    PartnerTidy(pt);
}

void PartnersClose(char const* why, uint8_t code, Rest rest) {
    for (Partner& pt : g_partners)
        if (PartnerActive(pt)) PartnerClose(pt, why, code, rest);
}

void Signal(char const* why, uint8_t code, Rest rest, Removal removal) {
    if (Active()) Close(why, rest, removal);
    PartnersClose(why, code, rest);
    hacks::Interrupt(why, code, rest == Rest::None ? hacks::When::Gone : rest == Rest::Now ? hacks::When::Now : hacks::When::Later);
}

bool PartnerLevelLeaves(Partner const& pt) {
    ULevelStreaming* l = pt.level.Get();
    return l && (!l->bShouldBeVisible || !l->LoadedLevel);
}

uint32_t ListFold(UBioInventory* list) {
    if (!list) return 1;
    uint32_t h = bag::Fold(2166136261u, list);
    struct {
        int32_t credits, grenades;
        float medigel, salvage;
    } const values{list->m_nResourceCredits, list->m_nResourceGrenades, list->m_fResourceMedigel, list->m_fResourceSalvage};
    auto const* bytes = reinterpret_cast<unsigned char const*>(&values);
    for (size_t k = 0; k < sizeof values; ++k) h = (h ^ bytes[k]) * 16777619u;
    return h ? h : 1;
}

bool InPass() {
    uint32_t world = 0, pass = 0;
    bool inPass = false;
    if (lockstep::Driven()) return lockstep::InUnit();
    return rec::Position(&world, &pass, &inPass) && inPass;
}

int OpenerIndex(UStruct const* f) {
    for (int i = 0; i < 11; ++i)
        if (g_fn.openers[i] && f == g_fn.openers[i]) return i;
    return -1;
}

bool HackLootTaken(FFrame* stack, UBioInventory* momentary);

void OnShowLoot(FFrame* stack) {
    UBioInventory* arg = stack->Locals ? *reinterpret_cast<UBioInventory**>(stack->Locals) : nullptr;
    ABioWorldInfo* w = World();
    UBioSFPanel* up = inventory::AnyLoot();
    g_shows.push_back({stack, up});
    if (w && arg && arg == w->m_oMomentaryLoot && HackLootTaken(stack, arg)) return;
    bool const pending = !arg || (w && arg == w->m_oPendingLoot);
    bool const story = pending || (w && arg == w->m_oMomentaryLoot);
    if (story) {
        if (pending && !InPass() && net::HostWithPartner())
            Log("loot: WARNING a loot screen over the pending loot opens outside a pass (the loot bag's, suspected dead): neither personal nor a story's; not built");
        if (OwnUp() || (g_screen.closing && g_screen.removeDue && g_screen.panel.Get())) Close("a story's loot screen opens", Rest::AfterPassScreen, Removal::NowNoHud);
        PartnersClose("a story's loot screen opens", R::kLootCloseStory, Rest::AfterPassScreen);
        hacks::Interrupt("a story's loot screen opens", R::kLootCloseStory, hacks::When::Later);
        return;
    }
    if (!up) return;
    UBioSFHandler_Loot* h = g_screen.panel.Is(up) ? g_screen.handler.Get() : inventory::PersonalHandler();
    if (h && h->m_oLootInventory == arg) {
        Note("the same container's second ShowLootGui under its screen");
        return;
    }
    Log("loot: WARNING a container's loot screen (%s) opens under another loot screen: the game would strand its loot; it goes to the pending loot",
        arg ? PathOf(arg).c_str() : "?");
    g_stranded.push_back(arg);
}

UFunction* Function(char const* path) {
    UObject* o = EngineFindObject(path);
    return o && o->IsA(UFunction::StaticClass()) ? static_cast<UFunction*>(o) : nullptr;
}

bool LevelLeaves() {
    ULevelStreaming* l = g_screen.level.Get();
    return l && (!l->bShouldBeVisible || !l->LoadedLevel);
}

void OnShowLootReturn() {
    UBioSFPanel* before = g_shows.back().before;
    if (g_redirect.frame == g_shows.back().frame) g_redirect = {};
    g_shows.pop_back();
    UBioSFPanel* now = inventory::PersonalLoot();
    if (!now || now == before) return;
    if (g_screen.closing && (g_screen.rest == Rest::FrameStart || g_screen.rest == Rest::AfterPassScreen)) g_screen.rest = Rest::Now, MoveRest();
    Adopt(now, "opened");
    if (Session()) GiveBack("its open in a session");
}

bool CapRefuses(int bagAtStart, int n, int* bag, int* over) {
    *bag = BagCount(), *over = 0;
    if (*bag < 0 || bagAtStart < 0 || *bag <= bagAtStart) return false;
    ABioWorldInfo* w = World();
    if (!w || !w->m_playerSquad) return false;
    ABioPlayerSquad_execIsInventoryFull_Parms p{};
    p.i_nItemsToAdd = n;
    CallFunction(w->m_playerSquad, L"IsInventoryFull", &p, true);
    *over = p.o_nOverBy;
    return p.ReturnValue != 0;
}

UBioInventory* TakeAllBag() {
    ABioWorldInfo* w = World();
    APawn* leader = w && w->m_playerSquad ? w->m_playerSquad->m_playerPawn : nullptr;
    UBioPawnBehavior* b = leader && leader->IsA(ABioPawn::StaticClass()) ? static_cast<ABioPawn*>(leader)->m_oBehavior : nullptr;
    if (!b) return nullptr;
    UBioPawnBehavior_execGetInventory_Parms gi{};
    CallFunction(b, L"GetInventory", &gi, true);
    return gi.ReturnValue;
}

bool HostTakeAll(Partner const& pt, UBioInventory* list) {
    UBioInventory* bag = TakeAllBag();
    ABioWorldInfo* w = World();
    if (!bag || !w || !w->EventNotifier) return Log("loot: WARNING player %d's Take All over %s: no bag or notifier here", SlotOf(pt) + 1, pt.path.c_str()), false;
    std::string const before = ListText(bag), listBefore = ListText(list);
    UBioInventory_execSubsumeResources_Parms r{};
    r.Other = list, r.notifier = w->EventNotifier, r.bUseTalentAdjustedResources = 1, r.bFlagAsNew = 0;
    CallFunction(bag, L"SubsumeResources", &r, true);
    UBioInventory_execSubsumeItems_Parms i{};
    i.Other = list, i.bFlagAsNew = 1;
    CallFunction(bag, L"SubsumeItems", &i, true);
    UBioInventory_execSort_Parms sort{};
    CallFunction(bag, L"Sort", &sort, true);
    Log("loot: player %d's Take All over %s run here with no panel: the bag %s -> %s; the crate's list %s -> %s", SlotOf(pt) + 1, pt.path.c_str(), before.c_str(),
        ListText(bag).c_str(), listBefore.c_str(), ListText(list).c_str());
    return true;
}

void HostSalvage(Partner const& pt, UBioInventory* list, int index) {
    UBioItem* item = list->m_aItem.GetData()[index];
    std::vector<UBioItemXMod*> mods;
    if (item && item->IsA(UBioItemXModdable::StaticClass())) {
        auto* x = static_cast<UBioItemXModdable*>(item);
        for (unsigned spec = 0; spec < x->m_slotSpecs.Count(); ++spec)
            for (unsigned k = 0; k < x->m_slotSpecs.GetData()[spec].m_xMods.Count(); ++k)
                if (x->m_slotSpecs.GetData()[spec].m_xMods.GetData()[k]) {
                    UBioItemXModdable_execUninstallXMod_Parms u{};
                    u.Type = x->m_slotSpecs.GetData()[spec].m_type, u.Index = static_cast<int>(k);
                    CallFunction(x, L"UninstallXMod", &u, true);
                    mods.push_back(u.ReturnValue);
                }
    }
    std::string const before = ListText(list);
    UBioInventory_execAppraise_Parms a{};
    a.nIndex = index, a.eResource = 2;
    CallFunction(list, L"Appraise", &a, true);
    UBioInventory_execAdjustInventoryResourceFloat_Parms adj{};
    adj.eInvResType = 2, adj.fAmt = a.ReturnValue, adj.bUseTalentAdjustedResources = 0, adj.bTickerResource = 0;
    CallFunction(list, L"AdjustInventoryResourceFloat", &adj, true);
    UBioInventory_execRemove_Parms rm{};
    rm.nIndex = index;
    CallFunction(list, L"Remove", &rm, true);
    for (UBioItemXMod* m : mods) {
        UBioInventory_execAdd_Parms add{};
        add.Item = m;
        CallFunction(list, L"Add", &add, true);
    }
    Log("loot: player %d's salvage of item %d over %s run here with no panel: its omni-gel %.2f (Appraise), %zu X-mods back in the list; the list %s -> %s", SlotOf(pt) + 1, index,
        pt.path.c_str(), a.ReturnValue, mods.size(), before.c_str(), ListText(list).c_str());
}

bool RecordRun(Partner const& pt, uint8_t kind, std::vector<R::ScreenRow> const& rows) {
    R::ScreenCommand item;
    item.screen = R::Screen::CharacterRecord, item.call = R::MenuCall::LootRun, item.command = kind, item.interaction = pt.interaction, item.rows = rows;
    item.page = static_cast<uint8_t>(SlotOf(pt));
    rec::ItemPlace const place = rec::OnScreenCommand(item);
    if (!place.recorded) {
        Log("loot: WARNING player %d's %s over %s ran here and its item isn't recorded: our own divergence", SlotOf(pt) + 1, kind == R::kLootTakeAll ? "Take All" : "salvage",
            pt.path.c_str());
        net::DivergedHere("player 2's loot screen's run here has no item");
        return false;
    }
    MarkCrate(pt.crate.Get(), "a player's screen's run", SlotOf(pt));
    counters::Add("loot: player 2's run", kind == R::kLootTakeAll ? "Take All" : kind == R::kLootSalvage ? "salvage" : "salvage and Take All", "use %u at gap %u",
                  pt.interaction, place.gap);
    return true;
}

void SendAnswer(uint32_t sequence, proto::ScreenAnswerKind kind) {
    proto::ScreenAnswer a;
    a.sequence = sequence, a.kind = kind;
    net::SendScreenAnswer(a);
}

char const* AnswerText(proto::ScreenAnswerKind k) {
    return k == proto::ScreenAnswerKind::Accepted ? "accepted" : k == proto::ScreenAnswerKind::Closed ? "closed" : k == proto::ScreenAnswerKind::Stale ? "stale"
           : k == proto::ScreenAnswerKind::Full ? "the bag full" : k == proto::ScreenAnswerKind::NotAllowed ? "not allowed" : "refused";
}

void SendOwnRequest(uint8_t kind, std::vector<R::ScreenRow> rows, char const* what) {
    proto::ScreenRequest r;
    r.screen = R::Screen::CharacterRecord, r.personal = g_screen.interaction;
    proto::ScreenCall c;
    c.call = R::MenuCall::LootRun, c.command = kind, c.rows = std::move(rows);
    r.calls.push_back(std::move(c));
    g_screen.request = screens::SendRequest(r), g_screen.requestKind = kind, g_screen.dropped = 0;
    g_sent.push_back(g_screen.request);
    if (g_sent.size() > 8) g_sent.erase(g_sent.begin());
    counters::Add("loot: our request", kind == R::kLootTakeAll ? "Take All" : "salvage", "%u use %u", g_screen.request, g_screen.interaction);
    Log("loot: our %s on our personal loot screen over %s (use %u): request %u to the host, our screen's input held until its answer or the host's item", what,
        g_screen.crate.c_str(), g_screen.interaction, g_screen.request);
}

void EndRequest(char const* how) {
    if (!g_screen.request) return;
    Log("loot: our request %u's input hold ends (%s; %u input events dropped meanwhile)", g_screen.request, how, g_screen.dropped);
    g_screen.request = 0, g_screen.requestKind = 0;
}

bool ShiftRow(UBioSFHandler_Loot* h, R::ScreenRow* out) {
    UBioInventoryGuiInterface* gi = h ? h->m_oInvInterface : nullptr;
    UBioInventory* list = gi ? gi->m_oInventory : nullptr;
    int const shift = h ? h->m_nShiftItemIndex : -1;
    if (!list || shift < 0 || static_cast<unsigned>(shift) >= gi->EquippableItemsList.Count()) return false;
    int const inv = gi->EquippableItemsList.GetData()[shift].InvIndex;
    if (inv < 0 || static_cast<unsigned>(inv) >= list->m_aItem.Count()) return false;
    bag::Item const it = bag::ItemOf(list->m_aItem.GetData()[inv]);
    *out = {0, inv, it.id, it.sophistication, it.manufacturer};
    return true;
}

void RunHandleEvent(UBioSFHandler_Loot* h, uint8_t command) {
    UBioSFHandler_Loot_execHandleEvent_Parms p{};
    p.nCommand = command;
    CallFunction(h, L"HandleEvent", &p, true);
}

void CleanBeforeRun(UBioSFHandler_Loot* h, bool salvageFlagExpected) {
    unsigned boxes = 0;
    for (ObjRef<UBioSFPanel> const& b : g_screen.boxes)
        if (UBioSFPanel* p = b.Get(); p && !p->bToBeRemoved && flash::IsOpen(p)) ++boxes;
    bool const flag = h->bVerifyingSalvage != 0;
    if (!boxes && flag == salvageFlagExpected) return;
    Log("loot: WARNING the host's item on our personal loot screen over %s finds %u boxes of its own up and its salvage flag %d (expected %d): closed and set first",
        g_screen.crate.c_str(), boxes, flag ? 1 : 0, salvageFlagExpected ? 1 : 0);
    for (ObjRef<UBioSFPanel> const& b : g_screen.boxes)
        if (UBioSFPanel* p = b.Get(); p && !p->bToBeRemoved && flash::IsOpen(p))
            msgbox::Dismiss(p, g_screen.crate.c_str());
    h->bVerifyingSalvage = salvageFlagExpected ? 1 : 0;
}

ABioArtPlaceable* CrateHere(std::string const& ref) {
    AActor* const o = kismet::IsExactRef(ref) ? kismet::ResolveActorRef(ref) : nullptr;
    return o && o->IsA(ABioArtPlaceable::StaticClass()) ? static_cast<ABioArtPlaceable*>(o) : nullptr;
}

ULevelStreaming* LevelOfPath(std::string const& ref) {
    if (ref.rfind("path:", 0) != 0) return nullptr;
    std::string const path = ref.substr(5);
    ABioWorldInfo* w = World();
    std::string const package = path.substr(0, path.find('.'));
    for (unsigned i = 0; w && i < w->StreamingLevels.Count(); ++i) {
        ULevelStreaming* l = w->StreamingLevels.GetData()[i];
        char const* n = l ? l->PackageName.GetName() : nullptr;
        if (n && _stricmp(n, package.c_str()) == 0) return l;
    }
    return nullptr;
}

UBioInventory* ListOf(ABioArtPlaceable* crate) {
    if (!crate || !crate->m_oBehavior) return nullptr;
    UBioActorBehavior_execGetInventory_Parms gi{};
    CallFunction(crate->m_oBehavior, L"GetInventory", &gi, true);
    return gi.ReturnValue;
}

void RunOpen(R::ScreenCommand const& item, uint32_t gap) {
    if (UBioSFPanel* up = inventory::AnyLoot()) {
        Log("loot: WARNING the host's opener of our personal loot screen over %s (use %u) at gap %u: a loot screen of ours is up (%s)", item.crate.c_str(), item.interaction,
            gap, g_screen.panel.Is(up) ? g_screen.crate.c_str() : "not ours");
        return net::Diverged("the host's opener of our personal loot screen came with a loot screen of ours up");
    }
    ABioArtPlaceable* crate = CrateHere(item.crate);
    UBioInventory* list = ListOf(crate);
    UMassEffectGuiManager* gui = Gui();
    if (!list || !gui) {
        Log("loot: WARNING the host's opener of our personal loot screen over %s (use %u) at gap %u: %s here", item.crate.c_str(), item.interaction, gap,
            !crate ? "the crate isn't" : !list ? "its list isn't" : "no GUI manager");
        return net::Diverged("the host's crate for our personal loot screen isn't here");
    }
    if (!bag::Same(list, item.loot.items) || list->m_nResourceCredits != item.loot.credits || list->m_nResourceGrenades != item.loot.grenades ||
        list->m_fResourceMedigel != item.loot.medigel || list->m_fResourceSalvage != item.loot.salvage) {
        bag::List ours;
        std::string err;
        bag::Read(list, &ours, &err);
        Log("loot: WARNING the host's opener of our personal loot screen over %s (use %u) at gap %u: our copy of its list isn't the host's (ours %s: %s; the host's "
            "credits %d, grenades %d, medi-gel %.0f, omni-gel %.1f: %s): a stamp of the host's missed, no screen",
            item.crate.c_str(), item.interaction, gap, ListText(list).c_str(), bag::Text(ours).c_str(), item.loot.credits, item.loot.grenades, item.loot.medigel,
            item.loot.salvage, bag::Text(item.loot.items).c_str());
        return net::Diverged("our copy of the crate's list wasn't the host's at its loot screen's opener");
    }
    g_opening = item.interaction;
    UMassEffectGuiManager_eventShowLootGui_Parms p{};
    p.oLootInv = list;
    CallFunction(gui, L"ShowLootGui", &p, true);
    g_opening = 0;
    if (!g_screen.panel.Is(inventory::PersonalLoot()) || g_screen.interaction != item.interaction || g_screen.list.Raw() != list) {
        Log("loot: WARNING our ShowLootGui over %s (use %u) at gap %u brought no personal loot screen of ours up", item.crate.c_str(), item.interaction, gap);
        return net::Diverged("our personal loot screen didn't open at the host's opener");
    }
    counters::Add("loot: our screen opened", {}, "use %u at gap %u", item.interaction, gap);
    Log("loot: our personal loot screen over %s opened at the host's item (use %u, gap %u): its list %s, the host's", item.crate.c_str(), item.interaction, gap,
        ListText(list).c_str());
}

void RunRun(R::ScreenCommand const& item, uint32_t gap) {
    UBioSFHandler_Loot* h = g_screen.handler.Get();
    char const* const what = item.command == R::kLootTakeAll ? "Take All" : item.command == R::kLootSalvage ? "salvage" : "salvage and Take All";
    if (!h || !g_screen.panel.Is(inventory::PersonalLoot()) || g_screen.interaction != item.interaction || g_screen.closing) {
        Log("loot: WARNING the host's %s on our personal loot screen (use %u) at gap %u: ours %s", what, item.interaction, gap,
            !g_screen.interaction ? "isn't up" : g_screen.interaction != item.interaction ? "is another use's" : "is closing or gone");
        return net::Diverged("the host's run on our personal loot screen found it closed here");
    }
    EndRequest("the host's item for it runs");
    bool const salvage = item.command != R::kLootTakeAll;
    CleanBeforeRun(h, salvage);
    if (!salvage) {
        RunHandleEvent(h, 1);
    } else {
        UBioInventoryGuiInterface* gi = h->m_oInvInterface;
        R::ScreenRow const row = item.rows.empty() ? R::ScreenRow{} : item.rows[0];
        int shift = -1;
        for (unsigned k = 0; gi && k < gi->EquippableItemsList.Count(); ++k)
            if (gi->EquippableItemsList.GetData()[k].InvIndex == row.invIndex) shift = static_cast<int>(k);
        R::ScreenRow ours;
        h->m_nShiftItemIndex = shift;
        if (shift < 0 || !ShiftRow(h, &ours) || ours.id != row.id || ours.sophistication != row.sophistication || ours.maker != row.maker) {
            Log("loot: WARNING the host's salvage on our personal loot screen over %s at gap %u: no row of ours holds its item (index %d, id %d, sophistication %d, maker %d)",
                g_screen.crate.c_str(), gap, row.invIndex, row.id, row.sophistication, row.maker);
            return net::Diverged("the host's salvage's item isn't on our personal loot screen");
        }
        UBioSFHandler_Loot_execLootSalvageItemProcessDoubleCheck_Parms p{};
        p.bConfirmedSalvageAttempt = 1;
        CallFunction(h, L"LootSalvageItemProcessDoubleCheck", &p, true);
    }
    bool const closed = !g_screen.panel.Is(inventory::PersonalLoot());
    bool const shouldClose = item.command != R::kLootSalvage;
    counters::Add("loot: our run", what, "use %u at gap %u", item.interaction, gap);
    Log("loot: the host's %s on our personal loot screen over %s run here (gap %u): our screen %s; the crate's list %s", what, g_screen.crate.c_str(), gap,
        closed ? "closed by it" : "up", ListText(g_screen.list.Get()).c_str());
    if (closed != shouldClose) {
        Log("loot: WARNING our run of the host's %s left our screen %s, the host's %s", what, closed ? "closed" : "up", shouldClose ? "closed" : "up");
        net::Diverged("our run of the host's loot screen's command didn't close it as the host's");
    }
}

void RunClose(R::ScreenCommand const& item, uint32_t gap) {
    if (g_screen.interaction != item.interaction || !g_screen.panel.Get() || g_screen.closing) {
        Log("loot: the host's close of our personal loot screen (use %u, %s) at gap %u finds it %s", item.interaction, CloseText(item.command), gap,
            g_screen.interaction == item.interaction && g_screen.closing ? "closing already (our own close came first)" : "closed already");
        return;
    }
    Close(CloseText(item.command), Rest::None, Removal::NowHud, item.command != R::kLootCloseGameOver);
}

std::string LevelText(ULevelStreaming* l) {
    if (!l) return "the persistent level's";
    char t[200];
    snprintf(t, sizeof t, "%s (loaded %d, visible %d; asked loaded %d, shown %d)", l->PackageName.GetName() ? l->PackageName.GetName() : "?", l->LoadedLevel != nullptr,
             l->bIsVisible ? 1 : 0, l->bShouldBeLoaded ? 1 : 0, l->bShouldBeVisible ? 1 : 0);
    return t;
}

std::string CrateRef(AActor* crate) {
    std::string ref = kismet::ActorRef(crate);
    if (!kismet::IsExactRef(ref)) Log("loot: WARNING crate %s has no exact name (%s): player 2 won't find it", PathOf(crate).c_str(), ref.c_str());
    return ref;
}

void MarkCrate(ABioArtPlaceable* crate, char const* why, int owner) {
    if (!crate || lockstep::Driven() || !HostHere()) return;
    for (CrateDue& d : g_cratesDue)
        if (d.crate.Is(crate)) {
            if (d.owner != owner) d.owner = 0;
            return void(d.why = why);
        }
    g_cratesDue.push_back({crate, CrateRef(crate), why, owner});
}

bool ContainsTreasure(UBioArtPlaceableBehavior const* b) {
    UBioActorType const* type = b->m_oActorType;
    if (type && type->IsA(UBioArtPlaceableType::StaticClass())) return b->m_bTreasureOverride || type->m_bGenerateTreasure;
    return b->m_bTreasureOverride;
}

void OnRelate(UObject* self, FFrame* stack) {
    auto* b = static_cast<UBioArtPlaceableBehavior*>(self);
    if (b->m_bGeneratedTreasure || !ContainsTreasure(b)) return;
    bool const hold = lockstep::Driven();
    if (!hold && !HostHere()) return;
    g_relates.push_back({stack, b, hold});
    if (hold) b->m_bGeneratedTreasure = 1;
}

void OnRelateReturn() {
    Relate const r = g_relates.back();
    g_relates.pop_back();
    UBioArtPlaceableBehavior* b = r.behaviour.Get();
    if (!b) return;
    AActor* owner = b->Owner;
    auto* crate = owner && owner->IsA(ABioArtPlaceable::StaticClass()) ? static_cast<ABioArtPlaceable*>(owner) : nullptr;
    if (r.held) {
        b->m_bGeneratedTreasure = 0;
        counters::Add("loot: our treasure draw held back", {}, "%s", crate ? PathOf(crate).c_str() : "?");
        if (g_crateLines++ < 200)
            Log("loot: our treasure draw for %s held back (its BioRelateActors; its level %s): its list %s, the host's comes by its item", crate ? PathOf(crate).c_str() : "?",
                LevelText(LevelOf(crate)).c_str(), ListText(crate ? ListOf(crate) : nullptr).c_str());
        return;
    }
    if (!b->m_bGeneratedTreasure || !crate) return;
    counters::Add("loot: our treasure drawn", {}, "%s", PathOf(crate).c_str());
    if (g_crateLines++ < 200)
        Log("loot: our treasure drawn for %s (its BioRelateActors; its level %s): %s; its stamp at our next frame start", PathOf(crate).c_str(),
            LevelText(LevelOf(crate)).c_str(), ListText(ListOf(crate)).c_str());
    MarkCrate(crate, "its treasure drawn");
}

void RunCrateList(R::ScreenCommand const& item, uint32_t gap) {
    ABioArtPlaceable* crate = CrateHere(item.crate);
    UBioInventory* list = ListOf(crate);
    if (!list) {
        Log("loot: WARNING the host's list of %s at gap %u: %s here (its level %s)", item.crate.c_str(), gap, !crate ? "the crate isn't" : "its list isn't",
            LevelText(LevelOfPath(item.crate)).c_str());
        return net::Diverged("the host's crate for its list's stamp isn't here");
    }
    UBioArtPlaceableBehavior* b = crate->m_oBehavior;
    bool const generated = item.command != 0;
    bool const flagDiffered = b && (b->m_bGeneratedTreasure != 0) != generated;
    if (b) b->m_bGeneratedTreasure = generated ? 1 : 0;
    if (g_screen.interaction && g_screen.list.Raw() == list && !g_screen.closing)
        Log("loot: WARNING the host's list of %s at gap %u comes with our personal loot screen up over it: its rows stay as they were", item.crate.c_str(), gap);
    if (char const* why = screens::ApplyListSection(list, "crate's list", item.loot, gap)) {
        Log("loot: WARNING our copy of %s's list couldn't be made the host's: %s", item.crate.c_str(), why);
        return net::Diverged("our copy of the host's crate's list couldn't be made the host's");
    }
    counters::Add("loot: the host's crate list", {}, "%s at gap %u", item.crate.c_str(), gap);
    if (g_crateLines++ < 200)
        Log("loot: the host's list of %s made ours at gap %u: %s, generated %d%s (its level %s)", item.crate.c_str(), gap, ListText(list).c_str(), generated ? 1 : 0,
            flagDiffered ? " (our flag differed)" : "", LevelText(LevelOf(crate)).c_str());
}

uint32_t HostLootOwner(UObject* step, std::string* object) {
    for (size_t k = g_successes.size(); k-- > 0;) {
        ABioArtPlaceable* o = g_successes[k].object.Get();
        if (!o) continue;
        if (!kismet::KismetReachesOp(o, UBioSeqEvt_ArtPlaceableSkillGameSuccess::StaticClass(), step)) {
            Log("loot: the hack success noted on %s doesn't reach %s through its success events: not its loot screen", PathOf(o).c_str(), PathOf(step).c_str());
            continue;
        }
        uint32_t const interaction = g_successes[k].interaction;
        int const slot = g_successes[k].slot;
        g_successes.erase(g_successes.begin() + static_cast<ptrdiff_t>(k));
        if (!ListOf(o)) {
            Log("loot: WARNING the loot screen of %s's hack success (%s) has no list of the object's to go into: the story's shared screen", PathOf(o).c_str(),
                PathOf(step).c_str());
            return R::kLootOwnerShared;
        }
        *object = CrateRef(o);
        if (!kismet::IsExactRef(*object)) {
            object->clear();
            return R::kLootOwnerShared;
        }
        if (object->size() > R::kMaxCratePath) {
            Log("loot: WARNING the loot screen of %s's hack success: its path is past the item's length: the story's shared screen", object->c_str());
            return R::kLootOwnerShared;
        }
        return interaction ? R::LootOwnerValue(R::kLootOwnerPartner, interaction, slot) : R::kLootOwnerHost;
    }
    return R::kLootOwnerShared;
}

bool HackLootTaken(FFrame* stack, UBioInventory* momentary) {
    if (!g_installed || !Session()) return false;
    uint32_t value = R::kLootOwnerShared;
    std::string path;
    UObject* step = nullptr;
    rec::LootOwnerAsk const ask = rec::OnLootOwner(&value, &path, &step, HostHere() ? &HostLootOwner : nullptr);
    if (ask == rec::LootOwnerAsk::NoPlace)
        Log("loot: a loot screen over the momentary loot outside a PopupLootGui's place in the record: shared");
    if ((ask != rec::LootOwnerAsk::Recorded && ask != rec::LootOwnerAsk::Answered) || value == R::kLootOwnerShared) return false;
    uint32_t const owner = R::LootOwnerOf(value), interaction = R::LootOwnerInteraction(value);
    ABioArtPlaceable* object = CrateHere(path);
    UBioInventory* list = ListOf(object);
    if (!list) {
        Log("loot: WARNING the host's loot screen owner at %s names %s, which %s here", PathOf(step).c_str(), path.c_str(), object ? "has no list" : "isn't");
        net::Diverged("the hacked object of a hack's loot screen isn't here");
        return false;
    }
    std::string const before = ListText(momentary);
    if (!lockstep::Driven()) {
        UBioInventory_execSubsumeItems_Parms i{};
        i.Other = momentary, i.bFlagAsNew = 0;
        CallFunction(list, L"SubsumeItems", &i, true);
        MarkCrate(object, "a hack's success's loot moved into it");
    }
    g_redirect = {stack, object, path, owner, interaction, R::LootOwnerSlot(value)};
    char const* const whose = owner == R::kLootOwnerHost ? "the host's player's" : R::LootOwnerSlot(value) == 2 ? "player 3's" : "player 2's";
    counters::Add("loot: a hack's success's loot screen", whose, "%s", path.c_str());
    Log("loot: the loot screen of %s's hack success (%s) is %s (use %u): %s; the momentary loot %s, the object's list now %s", path.c_str(), PathOf(step).c_str(),
        owner == R::kLootOwnerHost ? "the host's player's own" : R::LootOwnerSlot(value) == 2 ? "player 3's own" : "player 2's own", interaction,
        lockstep::Driven() ? "no screen of ours over the momentary loot, the host's stamp brings the object's list" : "its items moved into the object's list",
        before.c_str(), ListText(list).c_str());
    return true;
}

bool ShowRedirected() {
    Redirect const r = std::exchange(g_redirect, {});
    ABioArtPlaceable* object = r.object.Get();
    if (lockstep::Driven()) return true;
    if (r.owner == R::kLootOwnerPartner) {
        net::HostOweHackLoot(object, r.interaction, r.slot);
        return true;
    }
    UBioInventory* list = ListOf(object);
    UMassEffectGuiManager* gui = Gui();
    if (!list || !gui) {
        Log("loot: WARNING our own hack's loot screen over %s: %s: its loot goes to the pending loot", r.path.c_str(), list ? "no GUI manager" : "its list went");
        if (list) net::HostLootToPending(list, r.path.c_str());
        return true;
    }
    UMassEffectGuiManager_eventShowLootGui_Parms p{};
    p.oLootInv = list;
    CallFunction(gui, L"ShowLootGui", &p, true);
    if (!g_shows.empty() && g_shows.back().frame == r.frame) g_shows.back().before = inventory::PersonalLoot();
    if (!g_screen.panel.Is(inventory::PersonalLoot()) || g_screen.list.Raw() != list)
        Log("loot: WARNING our own hack's loot screen over %s didn't come up (another loot screen up?): the strand path moves its loot to the pending loot", r.path.c_str());
    return true;
}

}

void HostHackSucceeded(ABioArtPlaceable* object, uint32_t interaction, int slot) {
    if (!g_installed || !object || lockstep::Driven()) return;
    Log("loot: a hack's success on %s (use %u, slot %d) noted for a loot screen its Kismet may open", PathOf(object).c_str(), interaction, slot);
    std::erase_if(g_successes, [&](Success const& s) { return !s.object.Get() || s.object.Is(object); });
    g_successes.push_back({object, interaction, slot});
}

bool Install() {
    if (g_installed) return true;
    g_fn.showLoot = Function("SFXGame.MassEffectGuiManager.ShowLootGui");
    g_fn.enableMode = Function("SFXGame.SFXGameModeManager.EnableMode");
    g_fn.showShop = Function("SFXGame.MassEffectGuiManager.ShowShopGui");
    g_fn.showParty = Function("SFXGame.MassEffectGuiManager.ShowPartySelect");
    g_fn.showInventory = Function("SFXGame.MassEffectGuiManager.ShowInventoryScreen");
    g_fn.endGame = Function("SFXGame.BioWorldInfo.EndGame");
    g_fn.autoSave = Function("SFXGame.BioSeqAct_AutoSave.Activated");
    g_fn.quickSave = Function("SFXGame.BioBasePlayerController.QuickSave");
    g_fn.clearGame = Function("SFXGame.BioWorldInfo.ClearCurrentGame");
    g_fn.used = Function("SFXGame.BioArtPlaceableBehavior.OnArtPlaceableUsed");
    g_fn.lootEvent = Function("SFXGame.BioSFHandler_Loot.HandleEvent");
    g_fn.lootSalvage = Function("SFXGame.BioSFHandler_Loot.LootSalvageItemProcessDoubleCheck");
    g_fn.lootLimits = Function("SFXGame.BioSFHandler_Loot.DetermineLootConstraints");
    g_fn.relate = Function("SFXGame.BioArtPlaceableBehavior.BioRelateActors");
    bool openers = true;
    for (int i = 0; i < 11; ++i) openers &= (g_fn.openers[i] = Function(kOpenerPaths[i])) != nullptr;
    bool const all = g_fn.showLoot && g_fn.enableMode && g_fn.showShop && g_fn.showParty && g_fn.showInventory && g_fn.endGame && g_fn.autoSave &&
                     g_fn.quickSave && g_fn.clearGame && g_fn.used && g_fn.lootEvent && g_fn.lootSalvage && g_fn.lootLimits && g_fn.relate && openers;
    if (!all) return Log("loot: WARNING a function the personal loot screen watches isn't found: no personal loot screen"), false;
    g_installed = true;
    return true;
}

void Uninstall() {
    if (g_screen.closing) {
        if (g_screen.rest == Rest::FrameStart || g_screen.rest == Rest::AfterPassScreen) g_screen.rest = Rest::Now, MoveRest();
        if (g_screen.removeDue) Remove(true);
    } else if (g_screen.interaction && g_screen.panel.Is(inventory::PersonalLoot())) {
        Close("our module unloads: the session ended", Rest::None, Removal::NowHud, false);
    } else if (g_screen.running && g_screen.panel.Is(inventory::PersonalLoot())) {
        Freeze("our module unloads: the session ended");
    }
    for (Partner& pt : g_partners)
        if (PartnerRestOwed(pt)) pt.rest = Rest::Now, PartnerMoveRest(pt);
    for (ObjRef<UBioInventory> const& st : g_stranded)
        if (UBioInventory* list = st.Get(); list && !lockstep::Driven()) net::HostLootToPending(list, (PathOf(list) + ", stranded").c_str());
    g_screen = {}, g_partners[0] = {}, g_partners[1] = {}, g_opening = 0, g_sent.clear(), g_travelDue = false, g_travelWarned = false, g_endedUses[0].clear(), g_endedUses[1].clear(), g_session = false, g_shows.clear(), g_handlerCalls.clear(), g_boxesBefore.clear(), g_stranded.clear(), g_capDue = false;
    if (!g_cratesDue.empty()) Log("loot: %zu crates' lists not stamped yet at our module's unload: the check names them if they differ", g_cratesDue.size());
    g_cratesDue.clear(), g_relates.clear();
    g_installed = false;
}

void OnScriptCall(UObject* self, FFrame* stack) {
    if (!g_installed) return;
    UStruct* const f = stack->Node;
    if (f == g_fn.relate) return OnRelate(self, stack);
    if (f == g_fn.enableMode) {
        uint8_t const mode = stack->Locals ? *reinterpret_cast<uint8_t const*>(stack->Locals) : 0;
        if (mode == 1 || mode == 5 || mode == 6 || mode == 8 || mode == 9 || mode == 10) {
            char const* const names[] = {"", "the vehicle's mode", "", "", "", "a conversation's mode", "a cutscene's mode", "", "a movie's mode", "the galaxy map's mode",
                                         "a minigame's mode"};
            Signal(names[mode], R::kLootCloseScene, Rest::FrameStart, Removal::FrameStart);
        }
        return;
    }
    if (f == g_fn.showLoot) return OnShowLoot(stack);
    if (f == g_fn.lootEvent || f == g_fn.lootSalvage || f == g_fn.lootLimits) {
        if (!g_screen.handler.Kept() || !g_screen.handler.Is(self)) return;
        if (g_handlerCalls.empty()) g_boxesBefore = Boxes(), g_handlerFold = ListFold(g_screen.list.Get());
        g_handlerCalls.push_back(stack);
        return;
    }
    if (int const i = OpenerIndex(f); i >= 0) {
        bool const opens = i >= kKeyOpeners || (stack->Locals && (*reinterpret_cast<uint32_t const*>(stack->Locals) & 1));
        if (!opens) return;
        PartnersClose("a followed menu's opener", R::kLootCloseMenu, Rest::Now);
        if (self != static_cast<UObject*>(ModeAt(7))) hacks::Interrupt("a followed menu's opener", R::kLootCloseMenu, hacks::When::Now);
        if (!g_screen.panel.Get() || g_screen.closing) return;
        if (self == static_cast<UObject*>(ModeAt(7))) {
            Log("loot: WARNING under our personal loot screen an opener runs on the GUI mode (%s): mode 7 binds none (its CanPause refuses it)", PathOf(f).c_str());
            return;
        }
        if (Active()) Close("a followed menu's opener", Rest::Now, Removal::NowNoHud);
        return;
    }
    if (f == g_fn.showShop || f == g_fn.showParty) {
        Signal(f == g_fn.showShop ? "a shop opens" : "the squad screen opens", R::kLootCloseShop, Rest::FrameStart, Removal::FrameStart);
        return;
    }
    if (f == g_fn.showInventory) {
        if (OwnUp() || (g_screen.closing && g_screen.removeDue && g_screen.panel.Get())) Close("the crew locker opens", Rest::AfterPassScreen, Removal::NowNoHud);
        PartnersClose("the crew locker opens", R::kLootCloseLocker, Rest::AfterPassScreen);
        hacks::Interrupt("the crew locker opens", R::kLootCloseLocker, hacks::When::Later);
        return;
    }
    if (f == g_fn.autoSave) {
        Signal("the game's autosave", R::kLootCloseAutosave, Rest::Now, Removal::FrameStart);
        return;
    }
    if (f == g_fn.endGame) {
        Signal("game over", R::kLootCloseGameOver, Rest::None, Removal::FrameStart);
        return;
    }
    if (f == g_fn.clearGame) {
        if (g_screen.panel.Get() && !g_screen.closing && Session()) Close("a load starts", Rest::None, Removal::FrameStart, false);
        if (HostHere()) g_travelDue = true, g_travelFrame = g_frame;
        hacks::Interrupt("a load starts", R::kHackCloseLoad, hacks::When::Gone);
        for (Partner& pt : g_partners) {
            if (!pt.interaction) continue;
            Log("loot: our record of player %d's personal loot screen over %s (use %u) ends with our load (player 2's own load closes its screen)", SlotOf(pt) + 1, pt.path.c_str(),
                pt.interaction);
            UseEnded(SlotOf(pt), pt.interaction);
            pt = {};
        }
        return;
    }
    if (f == g_fn.quickSave) {
        if (inventory::PersonalLoot()) Log("loot: WARNING a quick save under our personal loot screen (a default mode's bind; mode 7 has none)");
        return;
    }
    if (f == g_fn.used && stack->Locals) {
        APlayerController* pc = LocalPlayerController();
        auto const* p = reinterpret_cast<UBioArtPlaceableBehavior_eventOnArtPlaceableUsed_Parms const*>(stack->Locals);
        if (pc && pc->Pawn && p->User == pc->Pawn && inventory::PersonalLoot())
            Log("loot: WARNING our own use (%s) under our personal loot screen: mode 7 binds no use", PathOf(self).c_str());
        return;
    }
}

void OnScriptReturn(UObject*, FFrame* stack) {
    if (!g_installed) return;
    if (!g_relates.empty() && g_relates.back().frame == stack) return OnRelateReturn();
    if (!g_shows.empty() && g_shows.back().frame == stack) return OnShowLootReturn();
    if (!g_handlerCalls.empty() && g_handlerCalls.back() == stack) {
        g_handlerCalls.pop_back();
        if (!g_handlerCalls.empty()) return;
        if (UBioInventory* list = g_screen.list.Get(); list && ListFold(list) != g_handlerFold)
            if (AActor* c = ContainerOf(list); c && c->IsA(ABioArtPlaceable::StaticClass())) MarkCrate(static_cast<ABioArtPlaceable*>(c), "our loot screen's command changed it");
        for (UBioSFPanel* b : Boxes())
            if (std::find(g_boxesBefore.begin(), g_boxesBefore.end(), b) == g_boxesBefore.end() && !OwnBox(b)) g_screen.boxes.push_back(b);
        g_boxesBefore.clear();
    }
}

bool ScriptOverride(UObject* self, FFrame* stack, void*) {
    if (!g_installed) return false;
    if (stack->Node == g_fn.showLoot && g_redirect.frame && g_redirect.frame == stack) return ShowRedirected();
    if (stack->Node != g_fn.lootSalvage || !g_screen.handler.Is(self)) return false;
    if (g_screen.closing) {
        Note("a salvage's answer refused on our closing screen");
        Log("loot: a salvage's answer on our closing personal loot screen over %s refused (%s): nothing salvaged", g_screen.crate.c_str(), g_screen.why.c_str());
        return true;
    }
    if (!g_screen.interaction || !lockstep::Driven() || screens::Applying() || !stack->Locals) return false;
    auto const* p = reinterpret_cast<UBioSFHandler_Loot_execLootSalvageItemProcessDoubleCheck_Parms const*>(stack->Locals);
    if (!p->bConfirmedSalvageAttempt) return false;
    auto* h = static_cast<UBioSFHandler_Loot*>(self);
    R::ScreenRow row;
    if (g_screen.request || !ShiftRow(h, &row)) {
        Log("loot: WARNING our salvage's yes on our personal loot screen over %s with %s: not sent, the salvage put back", g_screen.crate.c_str(),
            g_screen.request ? "a request of ours out (our input hold should have dropped it)" : "no row of ours at its shift");
        h->bVerifyingSalvage = 0;
        return true;
    }
    SendOwnRequest(R::kLootSalvage, {row}, "salvage's yes");
    return true;
}

bool OnDispatch(UBioSFHandler* handler, uint8_t command) {
    if (!g_installed || !handler || !g_screen.panel.Kept() || !g_screen.handler.Is(handler)) return false;
    if (screens::Applying()) return false;
    if (g_screen.closing && (command == 1 || command == 9)) {
        Note(command == 1 ? "a Take All refused on our closing screen" : "a salvage refused on our closing screen");
        Log("loot: our closing personal loot screen's %s refused (%s)", command == 1 ? "Take All" : "salvage", g_screen.why.c_str());
        return true;
    }
    if (command != 1 || g_screen.closing || !Session()) return false;
    if (lockstep::Driven()) {
        if (!g_screen.interaction || static_cast<UBioSFHandler_Loot*>(handler)->bVerifyingSalvage) return false;
        if (g_screen.request) {
            Log("loot: our Take All on our personal loot screen over %s while our request %u is out: dropped (our input hold should have)", g_screen.crate.c_str(),
                g_screen.request);
            return true;
        }
        SendOwnRequest(R::kLootTakeAll, {}, "Take All");
        return true;
    }
    auto* loot = static_cast<UBioSFHandler_Loot*>(handler);
    int const n = loot->m_oInvInterface ? static_cast<int>(loot->m_oInvInterface->EquippableItemsList.Count()) : 0;
    int bag = 0, over = 0;
    if (!CapRefuses(g_screen.bagAtStart, n, &bag, &over)) return false;
    g_capDue = true;
    Log("loot: Shepard's Take All on our personal loot screen over %s refused: the bag grew from %d to %d items since the screen's start and can't take "
        "its %d (over by %d): the game's own full-bag box at our next frame start", g_screen.crate.c_str(), g_screen.bagAtStart, bag, n, over);
    return true;
}

bool OnMovieEvent(void* movie, void const* event) {
    if (!g_screen.request || !movie || !event) return true;
    UBioSFPanel* p = g_screen.panel.Get();
    if (!p || flash::Movie::Of(p).Raw() != movie) return true;
    int type = 0;
    memcpy(&type, event, sizeof type);
    if (type == 1 || type == 3 || type == 6 || type == 7 || type == 8 || type == 9) return true;
    ++g_screen.dropped;
    return false;
}

bool HostScreenOver(ABioArtPlaceable* crate, int slot) {
    if (!g_installed || !crate) return false;
    UBioInventory* const list = ListOf(crate);
    if (!list) return false;
    if (g_screen.panel.Kept() && !g_screen.closing && g_screen.list.Get() == list) return true;
    for (Partner const& pt : g_partners)
        if (SlotOf(pt) != slot && pt.interaction && !pt.closing && pt.list.Get() == list) return true;
    return false;
}

bool HostPartnerOpens(int slot, ABioArtPlaceable* crate, UBioInventory* list, uint32_t interaction) {
    if (!g_installed || !HostHere() || !crate || !list || slot < 1 || slot > 2) return false;
    Partner& pt = g_partners[slot - 1];
    std::string const path = CrateRef(crate);
    if (pt.interaction && pt.closing) {
        PartnerRecordClose(pt);
        if (PartnerRestOwed(pt)) pt.rest = Rest::Now, PartnerMoveRest(pt);
        if (pt.closeRecorded) UseEnded(SlotOf(pt), pt.interaction);
        pt = {};
    }
    ABioWorldInfo* w = World();
    char const* why = nullptr;
    if (!w) why = "no world";
    else if (pt.interaction) why = "player 2's own loot screen is up already (the strand: no path known under its mode 7)";
    else if (w->bPlayersOnly) why = "our world is held (players-only: a screen, a box or a menu of ours)";
    else if (g_travelDue) {
        why = "a level transition or a load is under way (its travel queued)";
        if (g_frame > g_travelFrame + 2 && !std::exchange(g_travelWarned, true))
            Log("loot: WARNING a travel queued %u frames ago hasn't come: player 2's crates give their loot pending until our next map load", g_frame - g_travelFrame);
    }
    else if (path.size() > R::kMaxCratePath) why = "its path is past the item's length";
    else if (rec::CurrentUnit()) why = "we are inside a pass (no item records it)";
    for (int m : {1, 5, 6, 8, 9, 10})
        if (!why && ModeAt(m) && ModeAt(m)->bIsActive) why = "a scene's mode is on (the vehicle, a conversation, a cutscene, a movie, the galaxy map, a minigame)";
    uint8_t world = 0;
    uint32_t pass = 0, opener = 0;
    if (!why && screens::HostPausedUnit(&world, &pass, &opener) != proto::PausedUnit::None) why = "a followed menu of ours is up";
    R::ScreenCommand item;
    std::string err;
    if (!why && (!bag::Read(list, &item.loot.items, &err) || item.loot.items.size() > R::kMaxLootItems)) why = "its list is past the item's maxima";
    if (why) {
        if (pt.interaction) Log("loot: WARNING player %d's loot screen over %s (use %u) not opened: %s: its loot goes to the pending loot", SlotOf(pt) + 1, path.c_str(), interaction, why);
        else Log("loot: player %d's loot screen over %s (use %u) not opened: %s: its loot goes to the pending loot", SlotOf(pt) + 1, path.c_str(), interaction, why);
        return false;
    }
    net::HostProgressionCompare();
    HostStampCrates();
    item.screen = R::Screen::CharacterRecord, item.call = R::MenuCall::LootOpen, item.interaction = interaction, item.crate = path;
    item.page = static_cast<uint8_t>(slot);
    item.loot.credits = list->m_nResourceCredits, item.loot.grenades = list->m_nResourceGrenades, item.loot.medigel = list->m_fResourceMedigel;
    item.loot.salvage = list->m_fResourceSalvage, item.loot.cacheNormal = list->m_fNormalRandom2, item.loot.cacheUseLast = list->m_bUseLast ? 1 : 0;
    rec::ItemPlace const place = rec::OnScreenCommand(item);
    if (!place.recorded) {
        Log("loot: player %d's loot screen over %s (use %u) not opened: its opener item isn't recorded (no records): its loot goes to the pending loot", SlotOf(pt) + 1, path.c_str(), interaction);
        return false;
    }
    pt = {};
    pt.interaction = interaction, pt.crate = crate, pt.list = list, pt.level = LevelOf(crate), pt.path = path;
    pt.bagAtStart = BagCount();
    counters::Add("loot: player 2's screen opens", {}, "use %u at gap %u", interaction, place.gap);
    Log("loot: player %d's personal loot screen over %s opens (use %u): its opener item in gap %u: %s; the bag %d items; its level %s", SlotOf(pt) + 1, path.c_str(), interaction, place.gap,
        ListText(list).c_str(), pt.bagAtStart, pt.level.Kept() ? PathOf(pt.level.Raw()).c_str() : "the persistent level's");
    return true;
}

void HostOnRequest(proto::ScreenRequest const& m) {
    auto refuse = [&](proto::ScreenAnswerKind kind, char const* why) {
        counters::Add("loot: player 2's request refused", AnswerText(kind), "%u: %s", m.sequence, why);
        Log("loot: player %d's request %u on its personal loot screen (use %u) refused: %s (%s)", net::RequestSlot() + 1, m.sequence, m.personal, why, AnswerText(kind));
        SendAnswer(m.sequence, kind);
    };
    if (!g_installed || m.calls.size() != 1 || m.calls[0].call != R::MenuCall::LootRun) return refuse(proto::ScreenAnswerKind::NotAllowed, "not one call of its screen's");
    int const slot = net::RequestSlot();
    if (slot < 1 || slot > 2) return refuse(proto::ScreenAnswerKind::NotAllowed, "not a player's request");
    Partner& pt = g_partners[slot - 1];
    proto::ScreenCall const& c = m.calls[0];
    if (!pt.interaction || pt.interaction != m.personal) {
        if (std::find(g_endedUses[slot - 1].begin(), g_endedUses[slot - 1].end(), m.personal) != g_endedUses[slot - 1].end())
            return refuse(proto::ScreenAnswerKind::Stale, "its screen's close or closing run is in our records already");
        return refuse(proto::ScreenAnswerKind::Closed, "no screen of that use is open here");
    }
    if (pt.closing) return refuse(proto::ScreenAnswerKind::Stale, pt.why.c_str());
    UBioInventory* list = pt.list.Get();
    if (!list) {
        PartnerClose(pt, "its crate's list is gone here", R::kLootCloseRefused, Rest::None);
        return refuse(proto::ScreenAnswerKind::Stale, "its crate's list is gone here");
    }
    if (c.command == R::kLootTakeAll) {
        int const n = static_cast<int>(list->m_aItem.Count());
        int bag = 0, over = 0;
        if (CapRefuses(pt.bagAtStart, n, &bag, &over)) {
            Log("loot: player %d's Take All on its personal loot screen over %s: the bag grew from %d to %d items since its screen's start and can't take its %d (over by %d)", SlotOf(pt) + 1,
                pt.path.c_str(), pt.bagAtStart, bag, n, over);
            return refuse(proto::ScreenAnswerKind::Full, "the bag can't take its list now");
        }
        if (!HostTakeAll(pt, list)) {
            PartnerClose(pt, "no bag here for its Take All", R::kLootCloseRefused, Rest::FrameStart);
            return refuse(proto::ScreenAnswerKind::Stale, "no bag here");
        }
        RecordRun(pt, R::kLootTakeAll, {});
        Log("loot: player %d's request %u (Take All) on its personal loot screen over %s (use %u) run at our frame start: its screen closes by it", SlotOf(pt) + 1, m.sequence,
            pt.path.c_str(), pt.interaction);
        UseEnded(SlotOf(pt), pt.interaction);
        pt = {};
        return SendAnswer(m.sequence, proto::ScreenAnswerKind::Accepted);
    }
    if (c.command != R::kLootSalvage || c.rows.size() != 1) return refuse(proto::ScreenAnswerKind::NotAllowed, "not a Take All or a salvage's yes with its row");
    R::ScreenRow const& row = c.rows[0];
    if (row.invIndex < 0 || static_cast<unsigned>(row.invIndex) >= list->m_aItem.Count()) return refuse(proto::ScreenAnswerKind::Stale, "its row's index isn't in the crate's list");
    bag::Item const it = bag::ItemOf(list->m_aItem.GetData()[row.invIndex]);
    if (it.id != row.id || it.sophistication != row.sophistication || it.manufacturer != row.maker)
        return refuse(proto::ScreenAnswerKind::Stale, "the crate's item at its row isn't the one it names");
    HostSalvage(pt, list, row.invIndex);
    bool const empty = list->m_aItem.Count() == 0;
    if (empty) HostTakeAll(pt, list);
    RecordRun(pt, empty ? R::kLootSalvageTakeAll : R::kLootSalvage, {row});
    Log("loot: player %d's request %u (a salvage of item %d) on its personal loot screen over %s (use %u) run at our frame start%s", SlotOf(pt) + 1, m.sequence, row.invIndex,
        pt.path.c_str(), pt.interaction, empty ? ", its list emptied: the Take All it sends run too, the screen closes by it" : "");
    if (empty) UseEnded(SlotOf(pt), pt.interaction), pt = {};
    SendAnswer(m.sequence, proto::ScreenAnswerKind::Accepted);
}

bool OnAnswer(proto::ScreenAnswer const& m) {
    if (!g_installed) return false;
    auto const sent = std::find(g_sent.begin(), g_sent.end(), m.sequence);
    if (sent == g_sent.end()) return false;
    g_sent.erase(sent);
    if (!g_screen.request || m.sequence != g_screen.request) {
        Log("loot: the host's answer to our request %u (%s) comes after its request ended here (its item ran or its screen closed): nothing to do", m.sequence,
            AnswerText(m.kind));
        return true;
    }
    UBioSFHandler_Loot* h = g_screen.handler.Get();
    uint8_t const kind = g_screen.requestKind;
    Log("loot: the host's answer to our request %u (%s) on our personal loot screen over %s: %s", m.sequence, kind == R::kLootTakeAll ? "Take All" : "salvage",
        g_screen.crate.c_str(), AnswerText(m.kind));
    if (m.kind == proto::ScreenAnswerKind::Accepted) return true;
    EndRequest("refused");
    if (!h || !g_screen.panel.Is(inventory::PersonalLoot())) return true;
    if (m.kind == proto::ScreenAnswerKind::Closed) {
        Log("loot: WARNING the host has no record of our personal loot screen over %s (use %u): a close we missed; it closes here", g_screen.crate.c_str(),
            g_screen.interaction);
        Close("the host's answer: no record there", Rest::None, Removal::NowHud);
        return true;
    }
    if (kind == R::kLootSalvage) {
        UBioSFHandler_Loot_execLootSalvageItemProcessDoubleCheck_Parms p{};
        CallFunction(h, L"LootSalvageItemProcessDoubleCheck", &p, true);
    }
    if (m.kind == proto::ScreenAnswerKind::Full) {
        UBioSFHandler_Loot_execDetermineLootConstraints_Parms p{};
        CallFunction(h, L"DetermineLootConstraints", &p, true);
        Log("loot: the game's own full-bag box on our personal loot screen over %s (DetermineLootConstraints)", g_screen.crate.c_str());
    }
    return true;
}

std::string HoldFor(R::ScreenCommand const& item) {
    if (item.call != R::MenuCall::LootOpen && item.call != R::MenuCall::CrateList) return {};
    if (item.call == R::MenuCall::LootOpen && !OursItem(item)) return {};
    ULevelStreaming* l = LevelOfPath(item.crate);
    if (!CrateHere(item.crate)) return l && l->bShouldBeLoaded && !l->LoadedLevel ? "the host's crate's level is still loading here" : std::string();
    if (item.call == R::MenuCall::CrateList && l && l->bShouldBeVisible && !l->bIsVisible) return "the host's crate's level isn't shown here yet";
    return {};
}

void OnHostItem(R::ScreenCommand const& item, uint32_t gap) {
    if (!g_installed) return;
    if (item.call != R::MenuCall::CrateList && !OursItem(item)) return counters::Add("loot: another player's screen's item passed");
    if (item.call == R::MenuCall::CrateList && item.page >= 1 && item.page != 0xFF && item.page == net::OwnSlot()) return counters::Add("loot: a stamp of our own screen's change passed");
    if (item.call == R::MenuCall::LootOpen) return RunOpen(item, gap);
    if (item.call == R::MenuCall::LootRun) return RunRun(item, gap);
    if (item.call == R::MenuCall::CrateList) return RunCrateList(item, gap);
    RunClose(item, gap);
}

void HostCrateChanged(UBioInventory* list, char const* why) {
    if (!g_installed) return;
    if (AActor* c = ContainerOf(list); c && c->IsA(ABioArtPlaceable::StaticClass())) MarkCrate(static_cast<ABioArtPlaceable*>(c), why);
}

void HostCrateSubsumed(UBioInventory* list, char const* why) {
    if (!g_installed || !list) return;
    if (g_screen.list.Get() == list) return;
    for (Partner const& pt : g_partners)
        if (pt.interaction && pt.list.Get() == list) return;
    HostCrateChanged(list, why);
}

void HostStampCrates() {
    if (!g_installed || g_cratesDue.empty()) return;
    if (!HostHere()) return g_cratesDue.clear();
    if (rec::CurrentUnit()) return;
    std::vector<CrateDue> due = std::move(g_cratesDue);
    g_cratesDue.clear();
    for (CrateDue& d : due) {
        ABioArtPlaceable* crate = d.crate.Get();
        UBioInventory* list = ListOf(crate);
        R::ScreenCommand item;
        std::string err;
        char const* fail = !list                                    ? "the crate or its list is gone (its level left before the stamp)"
                           : d.path.size() > R::kMaxCratePath       ? "its path is past the item's length"
                           : !bag::Read(list, &item.loot.items, &err) || item.loot.items.size() > R::kMaxLootItems ? "its list is past the item's maxima"
                                                                    : nullptr;
        if (fail) {
            Log("loot: WARNING %s's list (%s) can't be stamped: %s: player 2's copy keeps its own", d.path.c_str(), d.why, fail);
            net::DivergedHere("a crate's list our game changed couldn't be stamped for player 2");
            continue;
        }
        item.screen = R::Screen::CharacterRecord, item.call = R::MenuCall::CrateList, item.crate = d.path;
        item.page = static_cast<uint8_t>(d.owner);
        item.command = crate->m_oBehavior && crate->m_oBehavior->m_bGeneratedTreasure ? 1 : 0;
        item.loot.credits = list->m_nResourceCredits, item.loot.grenades = list->m_nResourceGrenades, item.loot.medigel = list->m_fResourceMedigel;
        item.loot.salvage = list->m_fResourceSalvage, item.loot.cacheNormal = list->m_fNormalRandom2, item.loot.cacheUseLast = list->m_bUseLast ? 1 : 0;
        rec::ItemPlace const place = rec::OnScreenCommand(item);
        if (!place.recorded) {
            g_cratesDue.push_back(std::move(d));
            continue;
        }
        counters::Add("loot: a crate's list stamped", d.why, "%s in gap %u", d.path.c_str(), place.gap);
        if (g_crateLines++ < 200)
            Log("loot: %s's list stamped (%s): its CrateList item in gap %u: %s, generated %u, passed by slot %d", d.path.c_str(), d.why, place.gap, ListText(list).c_str(),
                item.command, d.owner);
    }
}

bool CrateCheck(ABioArtPlaceable* crate, uint32_t* value, std::string* text) {
    UBioArtPlaceableBehavior* b = crate ? crate->m_oBehavior : nullptr;
    UBioInventory* list = b ? b->m_oInventory : nullptr;
    if (!list || (!b->m_bGeneratedTreasure && !list->m_aItem.Count() && !list->m_nResourceCredits && !list->m_nResourceGrenades && !list->m_fResourceMedigel &&
                  !list->m_fResourceSalvage))
        return false;
    bag::List items;
    std::string err;
    bag::Read(list, &items, &err);
    *text = (b->m_bGeneratedTreasure ? "generated, " : "") + ListText(list) + ": " + bag::Text(items);
    *value = ListFold(list) ^ (b->m_bGeneratedTreasure ? 0x9e3779b9u : 0u);
    return true;
}

void FillCheck(int slot, uint32_t* personal, uint32_t* list) {
    *personal = 0, *list = 0;
    if (!g_installed) return;
    if (!lockstep::Driven()) {
        if (slot < 1 || slot > 2) return;
        Partner const& pt = g_partners[slot - 1];
        if (!pt.interaction || pt.closing) return;
        *personal = pt.interaction, *list = ListFold(pt.list.Get());
        return;
    }
    if (!g_screen.interaction || g_screen.closing || !g_screen.panel.Is(inventory::PersonalLoot())) return;
    *personal = g_screen.interaction, *list = ListFold(g_screen.list.Get());
}

void FrameStart() {
    if (!g_installed) return;
    ++g_frame;
    g_shows.clear(), g_handlerCalls.clear(), g_boxesBefore.clear();
    if (g_screen.panel.Kept() && !g_screen.closing && !g_screen.panel.Is(inventory::PersonalLoot())) {
        Log("loot: our personal loot screen over %s closed by its own close (its Take All, or the GUI's own clear)", g_screen.crate.c_str());
        g_screen = {};
    }
    if (g_screen.closing) {
        if (g_screen.removeDue) Remove(true);
        if (g_screen.rest == Rest::FrameStart || (g_screen.rest == Rest::AfterPassScreen && !inventory::ScriptLoot() && !inventory::Locker())) MoveRest();
        if (!g_screen.removeDue && (g_screen.rest == Rest::Done || g_screen.rest == Rest::None)) g_screen = {};
    }
    for (Partner& pt : g_partners) {
        if (pt.interaction && HostHere() && !net::SlotConnected(SlotOf(pt))) {
            Log("loot: player %d left with its personal loot screen over %s (use %u): its rest to the pending loot now", SlotOf(pt) + 1, pt.path.c_str(), pt.interaction);
            if (PartnerRestOwed(pt)) pt.rest = Rest::Now, PartnerMoveRest(pt);
            pt = {};
            continue;
        }
        if (pt.interaction && pt.closing) {
            PartnerRecordClose(pt);
            if (pt.rest == Rest::FrameStart || (pt.rest == Rest::AfterPassScreen && !inventory::ScriptLoot() && !inventory::Locker())) PartnerMoveRest(pt);
            PartnerTidy(pt);
        }
        if (pt.interaction && !pt.closing && !pt.levelGone && (PartnerLevelLeaves(pt) || !pt.list.Get())) {
            pt.levelGone = true;
            Log("loot: WARNING player %d's personal loot screen over %s is up and its %s with no pass of ours asking it: a divergence", SlotOf(pt) + 1, pt.path.c_str(),
                pt.list.Get() ? "level is asked out or gone" : "crate's list is gone");
            net::DivergedHere("player 2's personal loot screen's container left with no pass asking it");
        }
    }
    for (ObjRef<UBioInventory> const& s : g_stranded) {
        UBioInventory* list = s.Get();
        if (!list) Log("loot: WARNING a stranded container's list is gone before its loot went to the pending loot");
        else if (!lockstep::Driven()) net::HostLootToPending(list, (PathOf(list) + ", stranded").c_str());
    }
    g_stranded.clear();
    if (std::exchange(g_capDue, false))
        if (UBioSFHandler_Loot* h = g_screen.handler.Get(); h && g_screen.panel.Is(inventory::PersonalLoot())) {
            UBioSFHandler_Loot_execDetermineLootConstraints_Parms p{};
            CallFunction(h, L"DetermineLootConstraints", &p, true);
            Log("loot: the game's own full-bag box on our personal loot screen over %s (DetermineLootConstraints)", g_screen.crate.c_str());
        }
    if (!g_screen.panel.Kept())
        if (UBioSFPanel* p = inventory::PersonalLoot()) Adopt(p, "found up");
    SessionTick();
    if (g_screen.panel.Get() && !g_screen.closing && !g_screen.levelGone && LevelLeaves()) {
        g_screen.levelGone = true;
        Log("loot: WARNING our personal loot screen over %s is up and its level %s is asked out or gone with no pass of ours asking it: a divergence",
            g_screen.crate.c_str(), PathOf(g_screen.level.Raw()).c_str());
        net::DivergedHere("a personal loot screen's container left with no pass asking it");
    }
    if (g_screen.panel.Get() && !g_screen.closing && ++g_screen.frames > 1 && Active()) {
        UBioSFPanel* focus = flash::FocusPanel();
        char const* tag = focus ? focus->nmTag.GetName() : nullptr;
        if (focus && !g_screen.panel.Is(focus) && !OwnBox(focus) && tag && strncmp(tag, "MECoop", 6) != 0) {
            Log("loot: WARNING another panel (%s) holds the GUI focus over our personal loot screen with no signal seen: it closes", tag);
            Close("another panel took the GUI focus", Rest::FrameStart, Removal::FrameStart);
        }
    }
}

void SessionTick() {
    if (!g_installed) return;
    bool const s = Session();
    if (s == g_session) return;
    g_session = s;
    g_sent.clear(), g_endedUses[0].clear(), g_endedUses[1].clear();
    for (Partner& pt : g_partners) {
        if (s || !pt.interaction) continue;
        Log("loot: player %d left with its personal loot screen over %s (use %u) %s: its rest to the pending loot now", SlotOf(pt) + 1, pt.path.c_str(), pt.interaction,
            pt.closing ? "closing" : "up");
        if (PartnerRestOwed(pt)) pt.rest = Rest::Now, PartnerMoveRest(pt);
        pt = {};
    }
    UBioSFPanel* p = inventory::PersonalLoot();
    if (!p) return;
    if (!g_screen.panel.Is(p)) Adopt(p, "found up at the session's change");
    if (g_screen.closing) return;
    if (!s && g_screen.interaction) return Close("our session ended", Rest::None, Removal::NowHud, false);
    if (s) GiveBack("the session began with it up");
    else Freeze("the session ended with it up");
}

void OnMapLoad() {
    if (!g_installed) return;
    if (inventory::PersonalLoot())
        Log("loot: WARNING a map load begins with a personal loot screen up (over %s): its close's signal didn't remove it before the travel", g_screen.crate.c_str());
    for (Partner const& pt : g_partners)
        if (pt.interaction && !pt.closing)
        Log("loot: WARNING a map load begins with our record of player %d's personal loot screen over %s (use %u) open: its close's signal didn't come", SlotOf(pt) + 1,
            pt.path.c_str(), pt.interaction);
    g_partners[0] = {}, g_partners[1] = {}, g_travelDue = false, g_travelWarned = false;
    g_successes.clear(), g_redirect = {};
    if (!g_cratesDue.empty()) Log("loot: %zu crates' list stamps dropped at our map load (the old world's; the save holds their lists)", g_cratesDue.size());
    g_cratesDue.clear(), g_relates.clear();
}

void OnMoveToArea() {
    if (!g_installed) return;
    if (HostHere()) g_travelDue = true, g_travelFrame = g_frame;
    if (OwnUp()) Close("a level transition", Rest::Now, Removal::FrameStart);
    PartnersClose("a level transition", R::kLootCloseTransition, Rest::Now);
    hacks::Interrupt("a level transition", R::kLootCloseTransition, hacks::When::Now);
}

void BeforeSave(char const* why) {
    if (g_installed) Signal(why, R::kLootCloseSave, Rest::Now, Removal::NowHud);
}

void HostTutorialBox() {
    if (g_installed) Signal("a tutorial box of the host's", R::kLootCloseMenu, Rest::Now, Removal::NowNoHud);
}

void HostPassEnded(bool turnedPlayersOnly) {
    if (!g_installed) return;
    if (turnedPlayersOnly) hacks::Interrupt("a pass's paused unit", R::kLootCloseBox, hacks::When::Later);
    for (Partner& pt : g_partners) {
        if (!PartnerActive(pt)) continue;
        if (PartnerLevelLeaves(pt)) PartnerClose(pt, "the container's level is asked out", R::kLootCloseLevel, Rest::Now);
        else if (turnedPlayersOnly) PartnerClose(pt, "a pass's paused unit", R::kLootCloseBox, Rest::FrameStart);
    }
    if (!Active()) return;
    if (LevelLeaves()) return Close("the container's level is asked out", Rest::Now, Removal::FrameStart);
    if (turnedPlayersOnly) Close("a pass's paused unit", Rest::FrameStart, Removal::FrameStart);
}

int ModeIndex() {
    USFXGameModeManager* m = Modes();
    if (!m) return -1;
    int const current = m->CurrentMode;
    if (current != 7 || !(inventory::PersonalLoot() || hacks::PersonalUp()) || !GuiModeOwnOnly()) return current;
    int best = -1;
    for (unsigned i = 0; i < m->GameModes.Count(); ++i) {
        USFXGameModeBase* mode = m->GameModes.GetData()[i];
        if (i == 7 || !mode || !mode->bIsActive) continue;
        if (best < 0 || mode->Priority >= m->GameModes.GetData()[best]->Priority) best = static_cast<int>(i);
    }
    return best < 0 ? 0 : best;
}

bool CouldPause() {
    ABioPlayerController* pc = BioPc();
    if (!pc || !pc->GameModeManager) return false;
    int const index = ModeIndex();
    if (index == pc->GameModeManager->CurrentMode) {
        USFXGameModeManager_execCanPause_Parms p{};
        CallFunction(pc->GameModeManager, L"CanPause", &p, true);
        return p.ReturnValue != 0;
    }
    USFXGameModeBase* mode = ModeAt(index);
    ABioWorldInfo* w = World();
    if (!mode || !w || !mode->bAllowPauseMenu || w->m_fNoBrowserWheelTimer > 0.0f) return false;
    ABioPlayerController_execIsAbleToInstigate_Parms able{};
    CallFunction(pc, L"IsAbleToInstigate", &able, true);
    return able.ReturnValue && !OtherBoxUp();
}

bool OwnScreenUp() {
    return OwnUp();
}

void Command(std::string const& arg) {
    if (arg.rfind("test open ", 0) == 0) {
        static uint32_t tests = 0;
        std::string path = arg.substr(10);
        bool const unmarked = path.size() > 9 && path.compare(path.size() - 9, 9, " unmarked") == 0;
        if (unmarked) path.resize(path.size() - 9);
        UObject* o = EngineFindObject(path.c_str());
        auto* crate = o && o->IsA(ABioArtPlaceable::StaticClass()) ? static_cast<ABioArtPlaceable*>(o) : nullptr;
        UBioInventory* list = nullptr;
        if (crate && crate->m_oBehavior) {
            UBioActorBehavior_execGetInventory_Parms gi{};
            CallFunction(crate->m_oBehavior, L"GetInventory", &gi, true);
            list = gi.ReturnValue;
        }
        if (!list || lockstep::Driven() || !HostHere()) return Log("loot: test: no container %s with a list here, or not the host in a session", path.c_str());
        uint32_t const interaction = 0x7E000000u + ++tests;
        if (unmarked) {
            ++list->m_nResourceCredits;
            Log("loot: test: %s's credits one up on our game alone, unmarked (a plant: a missed stamp): %s", path.c_str(), ListText(list).c_str());
        }
        bool const opened = HostPartnerOpens(net::FirstPlayerSlot(), crate, list, interaction);
        if (unmarked && !opened) {
            --list->m_nResourceCredits;
            Log("loot: test: %s's credits put back (no opener went)", path.c_str());
        }
        return Log("loot: test: player %d's personal loot screen over %s (a plant: no use of player 2's; use %u) %s", net::FirstPlayerSlot() + 1, path.c_str(), interaction,
                   opened ? "opens" : "not opened (its line says why)");
    }
    if (arg.rfind("test stamp ", 0) == 0) {
        std::string const path = arg.substr(11);
        UObject* o = EngineFindObject(path.c_str());
        auto* crate = o && o->IsA(ABioArtPlaceable::StaticClass()) ? static_cast<ABioArtPlaceable*>(o) : nullptr;
        if (!crate || !ListOf(crate) || lockstep::Driven() || !HostHere())
            return Log("loot: test: no crate %s with a list here, or not the host in a session", path.c_str());
        MarkCrate(crate, "a plant's change (loot test stamp)");
        return Log("loot: test: %s marked for its stamp (a plant)", path.c_str());
    }
    if (!arg.empty() && arg != "status") return Log("usage: loot [status] | loot test open <container path> [unmarked] | loot test stamp <crate path>");
    UBioSFPanel* p = inventory::PersonalLoot();
    ABioWorldInfo* w = World();
    Log("loot: status: personal screen %s%s%s; tracked %s, running %d, closing %d (%s), rest %d, removal due %d, own boxes %zu, bag at start %d now %d; "
        "session %d; players-only %d; mode %d (ours past it %d); could pause %d",
        p ? "up over " : "none", p ? g_screen.crate.c_str() : "", p && !g_screen.panel.Is(p) ? " (not tracked)" : "", g_screen.panel.Kept() ? "yes" : "no",
        g_screen.running ? 1 : 0, g_screen.closing ? 1 : 0, g_screen.why.c_str(), static_cast<int>(g_screen.rest), g_screen.removeDue ? 1 : 0, g_screen.boxes.size(),
        g_screen.bagAtStart, BagCount(), Session() ? 1 : 0, w && w->bPlayersOnly ? 1 : 0, Modes() ? Modes()->CurrentMode : -1, ModeIndex(), CouldPause() ? 1 : 0);
    Log("loot: status: part b: our screen's use %u, request %u (kind %u)", g_screen.interaction, g_screen.request, g_screen.requestKind);
    for (Partner const& pt : g_partners)
        Log("loot: status: the host's record of slot %d's screen: use %u over %s, closing %d (%s), rest %d, its close's item due %d, bag at start %d; its list %s",
            SlotOf(pt), pt.interaction, pt.path.empty() ? "-" : pt.path.c_str(), pt.closing ? 1 : 0, pt.why.c_str(), static_cast<int>(pt.rest), pt.closeDue ? 1 : 0,
            pt.bagAtStart, ListText(pt.list.Get()).c_str());
}

}
