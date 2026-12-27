// Copyright © 2026 Konstantin Köppe and Dominik König (Mellow Fellows) and contributors (see CONTRIBUTORS)
// SPDX-License-Identifier: LicenseRef-MellowFellows-Noncommercial-1.0
// See LICENSE.md.
#include "journal.hpp"

#include <windows.h>

#include <intrin.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <vector>

#include "LESDK/Headers.hpp"
#include "common/engine.hpp"
#include "core/base/loader_guard.hpp"
#include "core/base/log.hpp"
#include "core/base/objref.hpp"
#include "core/ui/gfx.hpp"
#include "core/lockstep/lockstep.hpp"
#include "net.hpp"
#include "readscreen.hpp"
#include "screens.hpp"

using namespace mecoop;
namespace R = mecoop::record;
using readscreen::ArgsText;
using readscreen::Counting;
using readscreen::Int;
using readscreen::Invoke;
using readscreen::ParseInt;
using readscreen::PictureScope;
using readscreen::SameSent;
using readscreen::Sent;
using readscreen::SentText;

namespace journal {

namespace {

constexpr uintptr_t kCommandSlotRva = 0x123b240;
constexpr uintptr_t kCommandRva = 0xa5c740;
constexpr int kJournalId = 11;
enum : uint8_t { kStart = 1, kExpand = 3, kTask = 4, kCycle = 5, kSwap = 6, kQuest = 7, kMarkAll = 8, kLastMission = 9, kLastAssignment = 10, kSort = 11 };
enum ViewArgument : size_t { kViewTab, kViewSort, kViewMissions, kViewAssignments, kViewRows, kViewSelected, kViewRowsHash, kViewExpanded, kViewArguments };
static_assert(kViewArguments <= mecoop::record::kMaxScreenArguments, "the journal's view item carries more arguments than a screen item holds");

UClass* g_journalClass = nullptr;
flash::Function* g_collapseFn = nullptr;
struct View {
    int active = -1, zoom = -1, sub = -1;
    bool missions = true;
    bool tabs = true;
};
ObjRef<UBioSFPanel> g_followedPanel;
View g_followed;
struct Marks {
    std::vector<bool> copies;
    int counts[2] = {0, 0};
    bool countsKnown = false;
    bool markAll = true;
    bool markAllKnown = false;
};
Marks g_marks;
unsigned g_lines = 0, g_commandLines = 0;

ABioWorldInfo* World() {
    return readscreen::World();
}

bool WorldMissions() {
    ABioWorldInfo* w = World();
    return w && w->m_bJournalShowingMissions;
}

uint8_t WorldSort() {
    ABioWorldInfo* w = World();
    return w ? w->m_nJournalSortMethod : 0;
}

int RowOf(uint8_t command, std::vector<std::string> const& args) {
    if (args.empty() || (command != kExpand && command != kQuest && command != kTask && command != 0)) return -1;
    int row = -1;
    return ParseInt(args[0], &row) ? row : -1;
}

int TaskOf(std::vector<std::string> const& args) {
    int task = -1;
    return args.size() >= 2 && ParseInt(args[1], &task) ? task : -1;
}

UBioSFHandler_Journal* Handler(UBioSFPanel* panel) {
    return static_cast<UBioSFHandler_Journal*>(readscreen::Handler(panel, kJournalId, g_journalClass));
}

int QuestAt(UBioSFHandler* handler, int row) {
    if (!handler || !g_journalClass || !handler->IsA(g_journalClass) || row < 0) return -1;
    auto const& list = static_cast<UBioSFHandler_Journal*>(handler)->lstQuests;
    return static_cast<unsigned>(row) < list.Count() ? list.GetData()[row].nID : -1;
}

char const* CommandName(unsigned command) {
    static char const* const names[] = {"none",       "start",        "?",    "expand", "task", "cycle sort", "swap tabs", "quest",
                                        "mark all read", "last mission", "last assignment", "sort"};
    return command < std::size(names) ? names[command] : "?";
}

struct Look {
    bool ok = false;
    int active = -1, zoom = -1, sub = -1, rows = 0, subRows = 0, sort = -1;
    bool missions = true, realEntries = false;
};

Look Read(UBioSFPanel* panel) {
    Look v;
    flash::Movie const m = flash::Movie::Of(panel);
    if (!m) return v;
    v.ok = true;
    v.active = Int(m, "_root.itemSlider.activeIndex");
    v.zoom = m.Bool("_root.itemSlider.bZoomed") ? Int(m, "_root.itemSlider.zoomIndex") : -1;
    v.sub = Int(m, "_root.subSlider.activeIndex");
    v.rows = Int(m, "_root.itemSlider.totalBlocks", 0);
    v.subRows = Int(m, "_root.subSlider.totalBlocks", 0);
    v.missions = m.Bool("_root.bInMissions");
    v.sort = Int(m, "_root.SortType");
    v.realEntries = m.Defined("_root.bNoRealEntries") && !m.Bool("_root.bNoRealEntries");
    return v;
}

std::string LookText(Look const& v) {
    char buf[160];
    snprintf(buf, sizeof buf, "selected %d, expanded %d, task %d, %d rows, %s, sort %d", v.active, v.zoom, v.sub, v.rows, v.missions ? "missions" : "assignments",
             v.sort);
    return buf;
}

std::string ViewText(View const& v) {
    char buf[120];
    snprintf(buf, sizeof buf, "selected %d, expanded %d, task %d, %s", v.active, v.zoom, v.sub, v.missions ? "missions" : "assignments");
    return buf;
}

int SubRowOf(flash::Movie const& m, int subRows, int task) {
    char path[96];
    for (int k = 0; k < subRows && k < 64; ++k) {
        snprintf(path, sizeof path, "_root.subSlider.blocks.%d.questTaskID", k);
        if (Int(m, path, INT32_MIN) == task) return k;
    }
    return -1;
}

bool RowMarked(flash::Movie const& m, int row) {
    char path[96];
    snprintf(path, sizeof path, "_root.itemSlider.blocks.%d.questUpdated", row);
    return m.Bool(path);
}

void Slot(UBioSFHandler* h, uint8_t command, std::vector<std::string> const& args) {
    readscreen::ToSlot(h, command, args);
}

template <typename Fn>
bool ForEachQuest(ABioWorldInfo* w, Fn fn) {
    UObject* o = w ? reinterpret_cast<UObject*>(w->m_oQuestProgress) : nullptr;
    if (!o || !o->IsA(UBioQuestProgressionMap::StaticClass())) return false;
    using readscreen::At;
    return readscreen::ForEachElement(reinterpret_cast<BYTE const*>(o) + 0x60, 0x30, 0x28, [&](BYTE const* e) { fn(At<int>(e, 0), At<int>(e, 0x14) != 0); });
}

uint32_t RowsHash(UBioSFHandler_Journal* h) {
    uint32_t x = 2166136261u;
    for (unsigned i = 0; h && i < h->lstQuests.Count(); ++i) {
        int32_t const id = h->lstQuests.GetData()[i].nID;
        for (int b = 0; b < 4; ++b) x = (x ^ ((static_cast<uint32_t>(id) >> (8 * b)) & 0xff)) * 16777619u;
    }
    return x;
}

std::vector<bool> CopiesOf(UBioSFHandler_Journal* h) {
    std::vector<bool> copies;
    for (unsigned i = 0; h && i < h->lstQuests.Count(); ++i) copies.push_back(h->lstQuests.GetData()[i].bUpdated != 0);
    return copies;
}

void Basis(UBioSFHandler* h, proto::ScreenCall* c) {
    ABioWorldInfo* w = World();
    c->tab = w && w->m_bJournalShowingMissions ? 1 : 0;
    c->sort = w ? w->m_nJournalSortMethod : 0;
    int const row = c->call == R::MenuCall::JournalCollapse ? RowOf(0, c->arguments) : RowOf(c->command, c->arguments);
    c->quest = QuestAt(h, row);
}

bool CatchClick(UBioSFHandler* h, uint8_t command, std::vector<std::string> const& args) {
    UBioSFPanel* const panel = h ? h->oPanel : nullptr;
    proto::ScreenCall call;
    call.call = R::MenuCall::Journal, call.command = command, call.arguments = args;
    Basis(h, &call);
    if (!screens::CatchReading(panel, R::kMenuJournal, call)) return false;
    if (g_commandLines++ < 2000)
        Log("journal: our copy's command %u (%s, %s) caught on quest %d (%s, sort %u): our click, a request at our next frame start", command, CommandName(command),
            ArgsText(args).c_str(), call.quest, call.tab ? "missions" : "assignments", call.sort);
    return true;
}

void Ran(UBioSFHandler* h, uint8_t command, std::vector<std::string> const& args, bool driven) {
    UBioSFPanel* const panel = h ? h->oPanel : nullptr;
    (void)args;
    if (command == kStart) {
        if (driven && screens::ReadingCopy(panel, R::kMenuJournal)) {
            g_followedPanel = panel;
            g_followed = {};
            g_followed.active = QuestAt(h, 0) >= 0 ? 0 : -1, g_followed.missions = WorldMissions();
            g_marks = {};
            g_marks.copies = CopiesOf(static_cast<UBioSFHandler_Journal*>(h));
        }
    }
}

void CollapseBody(flash::Movie const& movie, flash::CallParams const& call) {
    int const row = call.count >= 1 && call.args ? static_cast<int>(call.args[0].AsNumber(-1)) : -1;
    UBioSFPanel* panel = Panel();
    char path[96];
    snprintf(path, sizeof path, "_root.itemSlider.blocks.%d.bDoNotExpand", row);
    bool const collapse = panel && flash::Movie::Of(panel).Raw() == movie.Raw() && row >= 0 && movie.Bool("_root.itemSlider.bZoomed") &&
                          Int(movie, "_root.itemSlider.zoomIndex") == row && !movie.Bool(path);
    if (collapse && lockstep::Driven() && !screens::Applying() && screens::ReadingCopy(panel, R::kMenuJournal)) {
        proto::ScreenCall c;
        c.call = R::MenuCall::JournalCollapse, c.arguments = {std::to_string(row)};
        Basis(Handler(panel), &c);
        if (screens::CatchReading(panel, R::kMenuJournal, c)) {
            if (g_lines++ < 300) Log("journal: our collapse of our expanded quest (row %d, quest %d) caught at our movie's doExpandCollapseItem: our click, a request", row, c.quest);
            return;
        }
    }
    movie.Invoke("_root.mecoop_doExpandCollapseItem", call.result, call.args, call.count);
    if (collapse && !lockstep::Driven() && !movie.Bool("_root.itemSlider.bZoomed")) {
        screens::Recorded const r = screens::RecordReading(R::kMenuJournal, R::MenuCall::JournalCollapse, 0, {std::to_string(row)});
        if (r.done && g_lines++ < 300) Log("journal: our movie's collapse of its expanded quest (row %d): our item", row);
    }
}

void WrapMovie(UBioSFPanel* panel) {
    flash::Movie const movie = flash::Movie::Of(panel);
    if (!movie || !movie.Defined("_root.doExpandCollapseItem") || movie.Defined("_root.mecoop_doExpandCollapseItem")) return;
    if (!g_collapseFn) g_collapseFn = new flash::Function(&CollapseBody);
    movie.Copy("_root.doExpandCollapseItem", "_root.mecoop_doExpandCollapseItem");
    flash::Value fn;
    movie.CreateFunction(&fn, g_collapseFn);
    movie.Set("_root.doExpandCollapseItem", fn);
    if (g_lines++ < 300) Log("journal: the journal movie's doExpandCollapseItem wrapped");
}

readscreen::Screen g_screen = [] {
    readscreen::Screen s;
    s.slot.name = "journal", s.slot.slotRva = kCommandSlotRva, s.slot.fnRva = kCommandRva;
    s.page = R::kMenuJournal, s.call = R::MenuCall::Journal, s.start = kStart;
    s.name = &CommandName, s.catchClick = &CatchClick, s.ran = &Ran;
    return s;
}();

void CommandHook(UObject* handlerObject, uint8_t command, TArray<FString>* arguments) {
    loaderguard::Frame frame;
    readscreen::OnCommand(g_screen, handlerObject, command, arguments, readscreen::FromDispatch(_ReturnAddress()));
}

void TabPicture(flash::Movie const& m, Look const& v) {
    bool const missions = WorldMissions();
    if (v.missions == missions) return;
    PictureScope p;
    Invoke(m, "_root.switchCategory", missions);
}

void Tabs(flash::Movie const& m, Look const& before, int hostZoomBefore) {
    if (before.zoom != hostZoomBefore) readscreen::ShowTabs(m, g_followed.tabs);
}

}

bool Install() {
    g_journalClass = UBioSFHandler_Journal::StaticClass();
    if (!g_journalClass || !UBioQuestProgressionMap::StaticClass() || !ABioWorldInfo::StaticClass())
        return Log("journal: WARNING the journal's classes aren't found: not wrapped"), false;
    return readscreen::Install(g_screen.slot, &CommandHook);
}

void Uninstall() {
    readscreen::Uninstall(g_screen.slot, &CommandHook);
    flash::Movie const movie = flash::Movie::Of(Panel());
    if (movie && movie.Defined("_root.mecoop_doExpandCollapseItem")) {
        movie.Copy("_root.mecoop_doExpandCollapseItem", "_root.doExpandCollapseItem");
        movie.Set("_root.mecoop_doExpandCollapseItem", flash::Value());
    }
}

UBioSFPanel* Panel() {
    return readscreen::Panel("Journal");
}

bool Started() {
    UBioSFPanel* panel = Panel();
    return panel && Handler(panel) && readscreen::ListBuilt(panel);
}

void HostFrameStart(bool followed) {
    if (UBioSFPanel* panel = followed ? Panel() : nullptr; panel && Started()) WrapMovie(panel);
}

std::vector<std::string> ViewArguments() {
    UBioSFPanel* panel = Panel();
    UBioSFHandler_Journal* h = Handler(panel);
    ABioWorldInfo* w = World();
    Look const v = Read(panel);
    char hash[16];
    snprintf(hash, sizeof hash, "%08x", RowsHash(h));
    flash::Movie const m = flash::Movie::Of(panel);
    std::vector<std::string> a(kViewArguments);
    a[kViewTab] = std::to_string(w && w->m_bJournalShowingMissions ? 1 : 0);
    a[kViewSort] = std::to_string(w ? w->m_nJournalSortMethod : 0);
    a[kViewMissions] = std::to_string(m ? Int(m, "_root.m_nUpdatedMissions", 0) : 0);
    a[kViewAssignments] = std::to_string(m ? Int(m, "_root.m_nUpdatedAssignments", 0) : 0);
    a[kViewRows] = std::to_string(h ? h->lstQuests.Count() : 0);
    a[kViewSelected] = std::to_string(v.active);
    a[kViewRowsHash] = hash;
    a[kViewExpanded] = std::to_string(v.zoom);
    return a;
}

namespace {

struct Click {
    enum Kind { Row, Expand, Task, Tab, Exit, Sort, Cycle, MarkAll, Collapse } kind = Row;
    int row = -1, task = -1, sort = -1, quest = -1;
    uint8_t last = 0;
    uint8_t tab = 0, basisSort = 0;
};

char const* KindName(Click::Kind k) {
    static char const* const names[] = {"select", "expand", "task", "tab", "Exit", "sort", "cycle sort", "mark all read", "collapse"};
    return names[k];
}

char const* Parse(std::vector<proto::ScreenCall> const& calls, std::vector<Click>* out) {
    for (size_t i = 0; i < calls.size(); ++i) {
        proto::ScreenCall const& c = calls[i];
        Click k;
        k.quest = c.quest, k.tab = c.tab, k.basisSort = c.sort;
        if (c.call == R::MenuCall::JournalCollapse) {
            k.kind = Click::Collapse, k.row = RowOf(0, c.arguments);
            if (k.row < 0) return "a collapse with no row";
            out->push_back(k);
            continue;
        }
        if (c.call != R::MenuCall::Journal) return "a call of another screen's with the journal's";
        switch (c.command) {
            case kQuest:
            case kExpand:
            case kTask:
                k.kind = c.command == kQuest ? Click::Row : c.command == kExpand ? Click::Expand : Click::Task;
                k.row = RowOf(c.command, c.arguments);
                if (c.command == kTask) k.task = TaskOf(c.arguments);
                if (k.row < 0 || (c.command == kTask && k.task < 0)) return "a row's command with no row";
                break;
            case kLastMission:
            case kLastAssignment: {
                proto::ScreenCall const* next = i + 1 < calls.size() ? &calls[i + 1] : nullptr;
                k.last = c.command;
                if (next && next->call == R::MenuCall::Journal && next->command == kSwap) k.kind = Click::Tab;
                else if (next && next->call == R::MenuCall::SharedIGG && next->command == 1) k.kind = Click::Exit;
                else return "a last selected with neither a tab's swap nor the Exit after it";
                ++i;
                break;
            }
            case kSort:
                k.kind = Click::Sort;
                if (c.arguments.empty() || !ParseInt(c.arguments[0], &k.sort) || k.sort < 0 || k.sort > 2) return "a sort with no sort";
                break;
            case kCycle: k.kind = Click::Cycle; break;
            case kMarkAll: k.kind = Click::MarkAll; break;
            default: return "a journal command its movie's clicks don't send alone";
        }
        out->push_back(k);
    }
    return nullptr;
}

}

char const* RunRequest(proto::ScreenRequest const& m, proto::ScreenAnswerKind* kind) {
    using K = proto::ScreenAnswerKind;
    std::vector<Click> clicks;
    if (char const* why = Parse(m.calls, &clicks)) return *kind = K::NotAllowed, why;
    for (Click const& k : clicks) {
        UBioSFPanel* panel = Panel();
        UBioSFHandler_Journal* h = Handler(panel);
        if (!panel || !h || !Started()) return *kind = K::Closed, "our journal isn't up (an earlier click of the request closed it)";
        flash::Movie const movie = flash::Movie::Of(panel);
        Look const v = Read(panel);
        bool const rowCheck = k.kind == Click::Row || k.kind == Click::Expand || k.kind == Click::Task || k.kind == Click::Collapse;
        if (rowCheck && (k.quest < 0 || QuestAt(h, k.row) != k.quest))
            return *kind = K::Stale, "its row holds another quest in our list now";
        std::vector<Sent> expect;
        char const* in = nullptr;
        Counting counting;
        switch (k.kind) {
            case Click::Row:
                if (v.active == k.row) {
                    in = "that quest selected";
                    break;
                }
                Invoke(movie, "_root.itemSlider.setActive", k.row);
                expect = {{kQuest, {std::to_string(k.row)}}};
                break;
            case Click::Expand:
                if (v.zoom == k.row) {
                    in = "that quest expanded";
                    break;
                }
                Invoke(movie, "_root.doExpandCollapseItem", k.row);
                expect = {{kExpand, {std::to_string(k.row)}}};
                break;
            case Click::Task: {
                if (v.zoom < 0 || v.active != k.row) return *kind = K::Stale, "no quest of ours expanded, or its row isn't our selected one now";
                int const sub = SubRowOf(movie, v.subRows, k.task);
                if (sub < 0) return *kind = K::Stale, "its task isn't in our expanded quest's tasks";
                if (v.sub == sub) {
                    in = "that task selected";
                    break;
                }
                Invoke(movie, "_root.subSlider.setActive", sub);
                expect = {{kTask, {std::to_string(k.row), std::to_string(k.task)}}};
                break;
            }
            case Click::Tab: {
                bool const fromMissions = k.last == kLastMission;
                if (WorldMissions() != fromMissions) {
                    in = "our tab swapped already";
                    break;
                }
                if (v.zoom >= 0) return *kind = K::Stale, "a quest of ours is expanded (the tabs take no click then)";
                Invoke(movie, fromMissions ? "_root.SwitchToAss" : "_root.SwitchToMissions");
                expect = {{k.last, {}}, {kSwap, {}}};
                break;
            }
            case Click::Exit:
                Invoke(movie, "_root.exitOnPress");
                expect = {{WorldMissions() ? kLastMission : kLastAssignment, {}}};
                break;
            case Click::Sort:
                if (v.zoom >= 0) return *kind = K::Stale, "a quest of ours is expanded (the sorts take no click then)";
                Invoke(movie, "_root.SendSortType", k.sort);
                expect = {{kSort, {std::to_string(k.sort)}}};
                break;
            case Click::Cycle:
                if (WorldSort() != k.basisSort) return *kind = K::Stale, "our sort isn't the one player 2 cycled from";
                if (v.zoom >= 0 || !v.realEntries) return *kind = K::Stale, "a quest of ours is expanded, or our list has none";
                Invoke(movie, "_root.onButtonY");
                expect = {{kCycle, {}}};
                break;
            case Click::MarkAll:
                Invoke(movie, "_root.MarkAllViewed");
                expect = {{kMarkAll, {}}};
                break;
            case Click::Collapse:
                if (v.zoom != k.row) {
                    in = "that quest not expanded";
                    break;
                }
                Invoke(movie, "_root.doExpandCollapseItem", k.row);
                break;
        }
        char const* differs = nullptr;
        if (!in && !SameSent(expect, &differs)) {
            Log("journal: WARNING our run of player %d's %s (row %d) sent %s, a click's would send %s (%s)", net::RequestSlot() + 1, KindName(k.kind), k.row, SentText(readscreen::SentNow()).c_str(),
                SentText(expect).c_str(), differs);
            return *kind = K::Stale, "our movie's run of it didn't send what its click would (its own guard: our view changed)";
        }
        if (g_lines++ < 300)
            Log("journal: player %d's %s (row %d, quest %d) %s", net::RequestSlot() + 1, KindName(k.kind), k.row, k.quest,
                in ? (std::string("found our journal in its state already (") + in + "): nothing run").c_str()
                   : ("run by our movie's own function: " + SentText(readscreen::SentNow())).c_str());
    }
    return nullptr;
}

namespace {

bool MarkAllOn(flash::Movie const& m) {
    char path[96];
    snprintf(path, sizeof path, "_root.buttonManager.aElements.%d.enabled", Int(m, "_root.BUTTON_MARK_ALL_READ", -1));
    return m.Bool(path);
}

void StartButton(flash::Movie const& m) {
    if (g_marks.markAllKnown || !m) return;
    g_marks.markAll = MarkAllOn(m), g_marks.markAllKnown = true;
    if (g_lines++ < 300) Log("journal: our start's mark-all button %s, as the host's start's", g_marks.markAll ? "enabled" : "disabled");
}

void ApplyMarks(flash::Movie const& m) {
    if (!m) return;
    std::string changed;
    for (size_t i = 0; i < g_marks.copies.size(); ++i) {
        bool const on = g_marks.copies[i];
        if (RowMarked(m, static_cast<int>(i)) == on) continue;
        flash::Value result;
        flash::Value args[2] = {flash::Value(static_cast<int>(i)), flash::Value(on)};
        m.Invoke("_root.SetQuestUpdate", &result, args, 2);
        changed += (changed.empty() ? "" : " ") + std::to_string(i) + (on ? "+" : "-");
    }
    int const ms = Int(m, "_root.m_nUpdatedMissions", 0), as = Int(m, "_root.m_nUpdatedAssignments", 0);
    bool const counts = g_marks.countsKnown && (g_marks.counts[0] != ms || g_marks.counts[1] != as);
    if (counts) {
        m.Set("_root.m_nUpdatedMissions", flash::Value(g_marks.counts[0]));
        m.Set("_root.m_nUpdatedAssignments", flash::Value(g_marks.counts[1]));
        Invoke(m, "_root.SetUpdateStatus");
    }
    bool const buttonWas = MarkAllOn(m);
    bool const button = g_marks.markAllKnown && g_marks.markAll && !buttonWas;
    if (button) {
        flash::Value result;
        flash::Value args[2] = {flash::Value(Int(m, "_root.BUTTON_MARK_ALL_READ", -1)), flash::Value(true)};
        m.Invoke("_root.buttonManager.setButtonEnabled", &result, args, 2);
    } else if (g_marks.markAllKnown && !g_marks.markAll && buttonWas) {
        Log("journal: WARNING our movie's mark-all button is enabled, the host's disabled by its mark-all: nothing of ours explains it");
    }
    if ((!changed.empty() || counts || button) && g_lines++ < 300)
        Log("journal: our movie's marks made the host's movie's: rows %s, counts %d/%d -> %d/%d, mark-all %s", changed.empty() ? "as they were" : changed.c_str(),
            ms, as, counts ? g_marks.counts[0] : ms, counts ? g_marks.counts[1] : as,
            button ? "enabled again" : buttonWas ? "enabled as it was" : "disabled as it was");
}

}

void ClientFrameStart() {
    UBioSFPanel* panel = Panel();
    if (!panel || !screens::ReadingCopy(panel, R::kMenuJournal) || !Started()) return;
    StartButton(flash::Movie::Of(panel));
    WrapMovie(panel);
}

std::string HoldFor(R::ScreenCommand const& item) {
    if (item.call != R::MenuCall::Journal && item.call != R::MenuCall::JournalCollapse && item.call != R::MenuCall::JournalView) return {};
    return Panel() && !Started() ? "our journal copy's movie hasn't run its start yet" : std::string();
}

char const* RunItem(R::ScreenCommand const& item) {
    UBioSFPanel* panel = Panel();
    UBioSFHandler_Journal* h = Handler(panel);
    if (!panel || !h || !Started()) return "our journal copy isn't up and started at the host's journal call";
    flash::Movie const movie = flash::Movie::Of(panel);
    Look const v = Read(panel);
    if (!v.ok) return "our journal copy has no movie at the host's journal call";
    if (!g_followedPanel.Is(panel)) {
        g_followedPanel = panel, g_followed = {v.active, v.zoom, v.sub, v.missions, v.zoom < 0};
        g_marks = {};
        g_marks.copies = CopiesOf(h);
    }
    StartButton(movie);
    if (item.call == R::MenuCall::JournalView) {
        std::vector<std::string> const ours = ViewArguments();
        static char const* const names[kViewArguments] = {"tab", "sort", "missions marked", "assignments marked", "rows", "selected row", "rows' quests", "expanded row"};
        std::string differ;
        for (size_t i = 0; i < ours.size(); ++i)
            if (i != kViewMissions && i != kViewAssignments && i != kViewSelected && i != kViewExpanded && (i >= item.arguments.size() || item.arguments[i] != ours[i]))
                differ += (differ.empty() ? "" : ", ") + std::string(names[i]) + " ours " + ours[i] + ", the host's " + (i < item.arguments.size() ? item.arguments[i] : "none");
        int active = -1, zoom = -1;
        if (item.arguments.size() > kViewSelected) ParseInt(item.arguments[kViewSelected], &active);
        if (item.arguments.size() > kViewExpanded) ParseInt(item.arguments[kViewExpanded], &zoom);
        int const sub = zoom >= 0 && zoom == g_followed.zoom ? g_followed.sub : -1;
        g_followed = {active, zoom, sub, item.arguments.size() > kViewTab && item.arguments[kViewTab] == "1", zoom < 0};
        if (item.arguments.size() > kViewAssignments)
            g_marks.countsKnown = ParseInt(item.arguments[kViewMissions], &g_marks.counts[0]) &&
                                  ParseInt(item.arguments[kViewAssignments], &g_marks.counts[1]);
        if (differ.empty()) {
            if (g_lines++ < 300) Log("journal: the host's journal view (%s): ours the same", LookText(v).c_str());
            return nullptr;
        }
        Log("journal: WARNING the host's journal view differs from our start's: %s", differ.c_str());
        return "our journal copy's start shows otherwise than the host's";
    }
    std::vector<Sent> expect;
    char const* how = "the slot";
    bool marks = false;
    int const zoomBefore = g_followed.zoom;
    {
        Counting counting;
        if (item.call == R::MenuCall::JournalCollapse) {
            int const row = RowOf(0, item.arguments);
            if (v.zoom == row) Invoke(movie, "_root.doExpandCollapseItem", row), how = "our movie's collapse";
            else how = "nothing (our movie not expanded there: our own collapse, or a list built since)";
            g_followed.zoom = -1, g_followed.tabs = true;
        } else {
            expect = {{item.command, item.arguments}};
            int const row = RowOf(item.command, item.arguments);
            switch (item.command) {
                case kQuest:
                    if (v.active != row) Invoke(movie, "_root.itemSlider.setActive", row), how = "our movie's setActive";
                    else Slot(h, item.command, item.arguments);
                    g_followed.active = row;
                    break;
                case kExpand: {
                    if (v.zoom != row) Invoke(movie, "_root.doExpandCollapseItem", row), how = "our movie's doExpandCollapseItem";
                    else Slot(h, item.command, item.arguments);
                    g_followed.zoom = row, g_followed.sub = Read(panel).sub, g_followed.tabs = false;
                    if (row >= 0 && static_cast<size_t>(row) < g_marks.copies.size() && g_marks.copies[row]) {
                        g_marks.copies[row] = false;
                        if (g_marks.countsKnown) --g_marks.counts[WorldMissions() ? 0 : 1];
                    }
                    marks = true;
                    break;
                }
                case kTask: {
                    int const sub = SubRowOf(movie, v.subRows, TaskOf(item.arguments));
                    if (sub >= 0 && v.sub != sub && v.active == row) {
                        Invoke(movie, "_root.subSlider.setActive", sub), how = "our movie's subSlider.setActive";
                    } else {
                        Slot(h, item.command, item.arguments);
                        if (sub >= 0 && v.sub != sub) {
                            PictureScope p;
                            Invoke(movie, "_root.subSlider.setActive", sub);
                        }
                    }
                    g_followed.sub = sub;
                    break;
                }
                case kSwap: {
                    bool const target = !WorldMissions();
                    if (v.missions != target) Invoke(movie, "_root.switchCategory", target), how = "our movie's switchCategory";
                    else Slot(h, item.command, item.arguments);
                    Look const after = Read(panel);
                    g_followed = {after.active, after.zoom, after.sub, after.missions, g_followed.tabs};
                    Tabs(movie, v, zoomBefore);
                    g_marks.copies = CopiesOf(h), marks = true;
                    break;
                }
                case kMarkAll: {
                    TabPicture(movie, v);
                    Invoke(movie, "_root.MarkAllViewed"), how = "our movie's MarkAllViewed";
                    Look const after = Read(panel);
                    g_followed = {after.active, after.zoom, after.sub, after.missions, g_followed.tabs};
                    Tabs(movie, v, zoomBefore);
                    g_marks.copies = CopiesOf(h), g_marks.counts[0] = g_marks.counts[1] = 0, g_marks.countsKnown = true, marks = true;
                    g_marks.markAll = false, g_marks.markAllKnown = true;
                    break;
                }
                case kCycle:
                case kSort: {
                    TabPicture(movie, v);
                    Slot(h, item.command, item.arguments);
                    Look const after = Read(panel);
                    g_followed = {after.active, after.zoom, after.sub, after.missions, g_followed.tabs};
                    Tabs(movie, v, zoomBefore);
                    g_marks.copies = CopiesOf(h), marks = true;
                    break;
                }
                default: Slot(h, item.command, item.arguments); break;
            }
        }
    }
    if (marks) ApplyMarks(movie);
    char const* differs = nullptr;
    if (!SameSent(expect, &differs)) {
        Log("journal: WARNING our run of the host's journal %s %u (%s) by %s sent our handler %s (%s)", R::MenuCallName(item.call), item.command,
            ArgsText(item.arguments).c_str(), how, SentText(readscreen::SentNow()).c_str(), differs);
        return "our run of the host's journal command reached our handler otherwise than the host's";
    }
    if (g_lines++ < 300)
        Log("journal: the host's %s %u (%s) run here by %s; the host's view now %s", R::MenuCallName(item.call), item.command, ArgsText(item.arguments).c_str(), how,
            ViewText(g_followed).c_str());
    return nullptr;
}

void Restore(char const* why) {
    UBioSFPanel* panel = Panel();
    UBioSFHandler_Journal* h = Handler(panel);
    if (!panel || !h || !Started() || !g_followedPanel.Is(panel)) return;
    flash::Movie const movie = flash::Movie::Of(panel);
    StartButton(movie);
    Look const before = Read(panel);
    View const& f = g_followed;
    PictureScope p;
    if (before.missions != f.missions) Invoke(movie, "_root.switchCategory", f.missions);
    if (before.zoom != f.zoom) {
        if (f.zoom >= 0) Invoke(movie, "_root.doExpandCollapseItem", f.zoom);
        else if (before.zoom >= 0) Invoke(movie, "_root.doExpandCollapseItem", before.zoom);
    }
    if (Read(panel).active != f.active && f.active >= 0) Invoke(movie, "_root.itemSlider.setActive", f.active);
    if (f.zoom >= 0 && f.sub >= 0 && Read(panel).sub != f.sub) Invoke(movie, "_root.subSlider.setActive", f.sub);
    readscreen::ShowTabs(movie, f.tabs);
    ApplyMarks(movie);
    Look const after = Read(panel);
    if (g_lines++ < 300)
        Log("journal: our movie put back to the host's view (%s): from %s to %s; %u commands swallowed", why, LookText(before).c_str(), LookText(after).c_str(),
            readscreen::Swallowed());
}

void FillCheck(proto::JournalCheck* out) {
    *out = {};
    ABioWorldInfo* w = World();
    if (!w) return;
    std::vector<int32_t> updated;
    uint32_t quests = 0;
    if (!ForEachQuest(w, [&](int id, bool marked) {
            ++quests;
            if (marked) updated.push_back(id);
        }))
        return;
    std::sort(updated.begin(), updated.end());
    out->world = true, out->tab = w->m_bJournalShowingMissions ? 1 : 0, out->sort = w->m_nJournalSortMethod;
    out->lastMission = w->m_nJournalLastSelectedMission, out->lastAssignment = w->m_nJournalLastSelectedAssignment;
    out->quests = quests, out->updated = std::move(updated);
}

bool CheckDiffers(proto::JournalCheck const& host) {
    proto::JournalCheck ours;
    FillCheck(&ours);
    if (!ours.world && !host.world) return false;
    std::string differ;
    auto add = [&](char const* what, long long a, long long b) {
        if (a != b) differ += (differ.empty() ? "" : ", ") + std::string(what) + " ours " + std::to_string(a) + ", the host's " + std::to_string(b);
    };
    add("journal quest map", ours.world, host.world);
    if (ours.world && host.world) {
        add("tab missions", ours.tab, host.tab);
        add("sort", ours.sort, host.sort);
        add("last mission", ours.lastMission, host.lastMission);
        add("last assignment", ours.lastAssignment, host.lastAssignment);
        add("quests", ours.quests, host.quests);
        if (ours.updated != host.updated) {
            std::string a, b;
            for (int32_t q : ours.updated) a += (a.empty() ? "" : " ") + std::to_string(q);
            for (int32_t q : host.updated) b += (b.empty() ? "" : " ") + std::to_string(q);
            differ += (differ.empty() ? "" : ", ") + std::string("quests marked updated ours [") + a + "], the host's [" + b + "]";
        }
    }
    if (differ.empty()) return false;
    static unsigned lines = 0;
    if (lines++ < 40) Log("net join:   journal: %s", differ.c_str());
    return true;
}

void Command(std::string const& arg) {
    if (!arg.empty() && arg != "status") return Log("usage: journal [status]");
    UBioSFPanel* panel = Panel();
    Look const v = panel ? Read(panel) : Look{};
    ABioWorldInfo* w = World();
    Log("journal: status side=%s up=%d started=%d shared=%d active=%d zoom=%d sub=%d rows=%d missions=%d sort=%d world=%d/%d/%d/%d followed=%d/%d/%d/%d "
        "swallowed=%u",
        lockstep::Driven() ? "p2" : "host", panel ? 1 : 0, Started() ? 1 : 0, panel && screens::ReadingCopy(panel, R::kMenuJournal) ? 1 : 0, v.active, v.zoom, v.sub, v.rows,
        v.missions ? 1 : 0, v.sort, w && w->m_bJournalShowingMissions ? 1 : 0, w ? w->m_nJournalSortMethod : -1, w ? w->m_nJournalLastSelectedMission : 0,
        w ? w->m_nJournalLastSelectedAssignment : 0, g_followed.active, g_followed.zoom, g_followed.sub, g_followed.missions ? 1 : 0, readscreen::Swallowed());
    proto::JournalCheck c;
    FillCheck(&c);
    std::string marked;
    for (int32_t q : c.updated) marked += (marked.empty() ? "" : " ") + std::to_string(q);
    Log("journal: marks quests=%u updated=%zu [%s]", c.quests, c.updated.size(), marked.c_str());
}

void NewSession() {
    g_lines = g_commandLines = 0;
}

}
