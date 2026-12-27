// Copyright © 2026 Konstantin Köppe and Dominik König (Mellow Fellows) and contributors (see CONTRIBUTORS)
// SPDX-License-Identifier: LicenseRef-MellowFellows-Noncommercial-1.0
// See LICENSE.md.
#include "codex.hpp"

#include <windows.h>

#include <intrin.h>

#include <algorithm>
#include <climits>
#include <cstdint>
#include <cstdio>
#include <map>
#include <string>
#include <utility>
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
#include "slider.hpp"

using namespace mecoop;
namespace R = mecoop::record;
using readscreen::ArgsText;
using readscreen::At;
using readscreen::Counting;
using readscreen::Int;
using readscreen::Invoke;
using readscreen::ParseInt;
using readscreen::PictureScope;
using readscreen::SameSent;
using readscreen::Sent;
using readscreen::SentText;

namespace codex {

namespace {

constexpr uintptr_t kCommandSlotRva = 0x1221638;
constexpr uintptr_t kCommandRva = 0x9db700;
constexpr int kCodexId = 16;
enum : uint8_t { kStart = 1, kExpand = 2, kMarkAll = 4, kLastPrimary = 5, kSwap = 7, kPage = 8, kCollapse = 9 };
enum ViewArgument : size_t { kViewTab, kViewPrimaries, kViewSecondaries, kViewRows, kViewSelected, kViewRowsHash, kViewExpanded, kViewButton, kViewArguments };
static_assert(kViewArguments <= mecoop::record::kMaxScreenArguments, "the codex's view item carries more arguments than a screen item holds");
constexpr int kNoSection = INT_MIN;

UClass* g_codexClass = nullptr;
unsigned g_lines = 0, g_commandLines = 0;

ABioWorldInfo* World() {
    return readscreen::World();
}

bool WorldPrimary() {
    ABioWorldInfo* w = World();
    return w && w->m_bCodexShowingPrimary;
}

char const* CommandName(unsigned command) {
    static char const* const names[] = {"none", "start", "expand", "?", "mark all read", "last primary", "?", "swap tabs", "page viewed", "collapse",
                                        "back to the main menu"};
    return command < std::size(names) ? names[command] : "?";
}

UBioSFHandler_DataCodex* Handler(UBioSFPanel* panel) {
    return static_cast<UBioSFHandler_DataCodex*>(readscreen::Handler(panel, kCodexId, g_codexClass));
}

struct Look {
    bool ok = false;
    int active = -1, zoom = -1, sub = -1, rows = 0, subRows = 0;
    bool primary = true, noEntries = false;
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
    v.primary = m.Bool("_root.bInPrimary");
    v.noEntries = m.Bool("_root.bNoRealEntries");
    return v;
}

std::string LookText(Look const& v) {
    char buf[160];
    snprintf(buf, sizeof buf, "selected %d, expanded %d, page %d, %d rows, %d pages, %s", v.active, v.zoom, v.sub, v.rows, v.subRows, v.primary ? "primary" : "secondary");
    return buf;
}

int SectionAt(flash::Movie const& m, int row) {
    if (row < 0) return kNoSection;
    char path[96];
    snprintf(path, sizeof path, "_root.itemSlider.blocks.%d.sectionID", row);
    return Int(m, path, kNoSection);
}

int RowOfSection(flash::Movie const& m, int rows, int section) {
    for (int r = 0; r < rows && r < 256; ++r)
        if (SectionAt(m, r) == section) return r;
    return -1;
}

int PageAt(flash::Movie const& m, int sub) {
    if (sub < 0) return kNoSection;
    char path[96];
    snprintf(path, sizeof path, "_root.subSlider.blocks.%d.entryID", sub);
    return Int(m, path, kNoSection);
}

int SubRowOfPage(flash::Movie const& m, int subRows, int page) {
    for (int k = 0; k < subRows && k < 256; ++k)
        if (PageAt(m, k) == page) return k;
    return -1;
}

bool RowMarked(flash::Movie const& m, int row) {
    char path[96];
    snprintf(path, sizeof path, "_root.itemSlider.blocks.%d.sectionUpdated", row);
    return m.Bool(path);
}

bool PageMarked(flash::Movie const& m, int sub) {
    char path[96];
    snprintf(path, sizeof path, "_root.subSlider.blocks.%d.pageUpdated", sub);
    return m.Bool(path);
}

bool MarkAllOn(flash::Movie const& m) {
    char path[96];
    snprintf(path, sizeof path, "_root.buttonManager.aElements.%d.enabled", Int(m, "_root.BUTTON_MARK_ALL_READ", -1));
    return m.Bool(path);
}

uint32_t RowsHash(flash::Movie const& m, int rows) {
    uint32_t x = 2166136261u;
    for (int r = 0; r < rows && r < 256; ++r) {
        int32_t const id = SectionAt(m, r);
        for (int b = 0; b < 4; ++b) x = (x ^ ((static_cast<uint32_t>(id) >> (8 * b)) & 0xff)) * 16777619u;
    }
    return x;
}

template <typename Fn>
bool ForEachSection(ABioWorldInfo* w, Fn fn) {
    UObject* o = w ? reinterpret_cast<UObject*>(w->m_oDiscoveredCodex) : nullptr;
    if (!o || !o->IsA(UBioDiscoveredCodexMap::StaticClass())) return false;
    return readscreen::ForEachElement(reinterpret_cast<BYTE const*>(o) + 0x60, 0x28, 0x20, [&](BYTE const* e) {
        int const n = At<int>(e, 0x18);
        BYTE const* pages = At<BYTE const*>(e, 0x10);
        fn(At<int>(e, 0), pages, pages ? std::clamp(n, 0, 4096) : 0);
    });
}

std::map<int, bool> PageMarks(int section) {
    std::map<int, bool> out;
    ForEachSection(World(), [&](int id, BYTE const* pages, int n) {
        if (id != section) return;
        for (int k = 0; k < n; ++k) out[At<int>(pages + k * 0x14, 0xC)] = (At<int>(pages + k * 0x14, 0x10) & 1) != 0;
    });
    return out;
}

int g_zoomedSection = kNoSection;

void NoteZoom(flash::Movie const& m) {
    int const zoom = m && m.Bool("_root.itemSlider.bZoomed") ? Int(m, "_root.itemSlider.zoomIndex") : -1;
    g_zoomedSection = zoom >= 0 ? SectionAt(m, zoom) : kNoSection;
}

struct View {
    int active = -1, zoom = -1, sub = -1;
    bool primary = true;
    bool tabs = true;
};
std::string ViewText(View const& v) {
    char buf[120];
    snprintf(buf, sizeof buf, "selected %d, expanded %d, page %d, %s", v.active, v.zoom, v.sub, v.primary ? "primary" : "secondary");
    return buf;
}

constexpr char kFollowedPath[] = "_root.mecoop_codex_followed";
ObjRef<UBioSFPanel> g_startPanel;

void KeepFollowed(flash::Movie const& m, View const& v) {
    char buf[64];
    snprintf(buf, sizeof buf, "%d,%d,%d,%d,%d", v.active, v.zoom, v.sub, v.primary ? 1 : 0, v.tabs ? 1 : 0);
    m.Set(kFollowedPath, flash::Value(buf));
}

bool Followed(UBioSFPanel* panel, flash::Movie const& m, View* out) {
    if (!m) return false;
    if (g_startPanel.Is(panel)) {
        KeepFollowed(m, {0, -1, -1, WorldPrimary(), true});
        g_startPanel = nullptr;
    }
    if (!m.Defined(kFollowedPath)) return false;
    int a = -1, z = -1, sub = -1, p = 1, t = 1;
    if (sscanf(m.Text(kFollowedPath).c_str(), "%d,%d,%d,%d,%d", &a, &z, &sub, &p, &t) != 5) return false;
    *out = {a, z, sub, p != 0, t != 0};
    return true;
}

constexpr char kAskPath[] = "_root.mecoop_codex_ask";
ObjRef<UBioSFPanel> g_backDue;

uint32_t AskOf(flash::Movie const& m) {
    return m && m.Defined(kAskPath) ? static_cast<uint32_t>(strtoul(m.Text(kAskPath).c_str(), nullptr, 10)) : 0;
}

void EndAsk(flash::Movie const& m, uint32_t answers, bool item, char const* how) {
    uint32_t const ask = AskOf(m);
    if (!ask || !answers || (item ? answers < ask : answers != ask)) return;
    m.Set(kAskPath, flash::Value());
    if (g_lines++ < 300) Log("codex: our select (request %u) no longer on its way: %s %u", ask, how, answers);
}

struct Marks {
    bool known = false;
    std::vector<bool> rows, pages;
    std::vector<int> pageIds;
    int counts[2] = {0, 0};
    bool button = true;
};
ObjRef<UBioSFPanel> g_marksPanel;
Marks g_marks;

std::string MarksText(Marks const& k) {
    std::string rows, pages;
    for (size_t i = 0; i < k.rows.size(); ++i)
        if (k.rows[i]) rows += (rows.empty() ? "" : " ") + std::to_string(i);
    for (size_t i = 0; i < k.pages.size(); ++i)
        if (k.pages[i]) pages += (pages.empty() ? "" : " ") + std::to_string(i);
    char buf[64];
    snprintf(buf, sizeof buf, "counts %d/%d, button %s", k.counts[0], k.counts[1], k.button ? "on" : "off");
    return std::string(buf) + ", rows marked [" + rows + "], pages marked [" + pages + "]";
}

Marks MovieMarks(flash::Movie const& m, Look const& v) {
    Marks k;
    k.known = true;
    for (int r = 0; r < v.rows && r < 256; ++r) k.rows.push_back(RowMarked(m, r));
    if (v.zoom >= 0)
        for (int s = 0; s < v.subRows && s < 256; ++s) k.pages.push_back(PageMarked(m, s)), k.pageIds.push_back(PageAt(m, s));
    k.counts[0] = Int(m, "_root.m_nUpdatedPrimaries", 0), k.counts[1] = Int(m, "_root.m_nUpdatedSecondaries", 0);
    k.button = MarkAllOn(m);
    return k;
}

void EnsureModel(UBioSFPanel* panel, flash::Movie const& m, Look const& v) {
    if (g_marksPanel.Is(panel) && g_marks.known) return;
    g_marksPanel = panel, g_marks = MovieMarks(m, v);
    if (g_lines++ < 300) Log("codex: our start's marks, as the host's start's: %s", MarksText(g_marks).c_str());
}

int Tab() {
    return WorldPrimary() ? 0 : 1;
}

void ReadPage(int k, bool alone = false) {
    if (k < 0 || static_cast<size_t>(k) >= g_marks.pages.size() || !g_marks.pages[k]) return;
    g_marks.pages[k] = false;
    if (alone || std::none_of(g_marks.pages.begin(), g_marks.pages.end(), [](bool b) { return b; })) --g_marks.counts[Tab()];
    if (g_marks.counts[0] + g_marks.counts[1] == 0) g_marks.button = false;
}

void ApplyMarks(UBioSFPanel* panel, flash::Movie const& m) {
    if (!m || !g_marks.known || !g_marksPanel.Is(panel)) return;
    Look const v = Read(panel);
    std::string changed;
    for (size_t i = 0; i < g_marks.rows.size() && static_cast<int>(i) < v.rows; ++i) {
        bool const on = g_marks.rows[i];
        if (RowMarked(m, static_cast<int>(i)) == on) continue;
        flash::Value result;
        flash::Value args[2] = {flash::Value(static_cast<int>(i)), flash::Value(on)};
        m.Invoke("_root.SetSectionUpdate", &result, args, 2);
        changed += (changed.empty() ? "" : " ") + std::to_string(i) + (on ? "+" : "-");
    }
    std::string pages;
    bool samePages = v.zoom >= 0 && static_cast<int>(g_marks.pageIds.size()) == v.subRows;
    for (int k = 0; samePages && k < v.subRows; ++k) samePages = PageAt(m, k) == g_marks.pageIds[k];
    if (samePages)
        for (size_t k = 0; k < g_marks.pages.size(); ++k) {
            bool const on = g_marks.pages[k];
            if (PageMarked(m, static_cast<int>(k)) == on) continue;
            char path[96];
            snprintf(path, sizeof path, "_root.subSlider.blocks.%zu.pageUpdated", k);
            m.Set(path, flash::Value(on));
            pages += (pages.empty() ? "" : " ") + std::to_string(k) + (on ? "+" : "-");
        }
    int const ps = Int(m, "_root.m_nUpdatedPrimaries", 0), ss = Int(m, "_root.m_nUpdatedSecondaries", 0);
    bool const counts = g_marks.counts[0] != ps || g_marks.counts[1] != ss;
    if (counts) {
        m.Set("_root.m_nUpdatedPrimaries", flash::Value(g_marks.counts[0]));
        m.Set("_root.m_nUpdatedSecondaries", flash::Value(g_marks.counts[1]));
        Invoke(m, "_root.SetUpdateStatus");
    }
    bool const buttonWas = MarkAllOn(m);
    bool const button = buttonWas != g_marks.button;
    if (button) {
        flash::Value result;
        if (!g_marks.button) {
            flash::Value frame("inactive");
            m.Invoke("_root.markReadMC.gotoAndStop", &result, &frame, 1);
        }
        flash::Value args[2] = {flash::Value(Int(m, "_root.BUTTON_MARK_ALL_READ", -1)), flash::Value(g_marks.button)};
        m.Invoke("_root.buttonManager.setButtonEnabled", &result, args, 2);
    }
    if ((!changed.empty() || !pages.empty() || counts || button) && g_lines++ < 300)
        Log("codex: our movie's marks made the host's movie's: rows %s, pages %s, counts %d/%d -> %d/%d, mark-all %s", changed.empty() ? "as they were" : changed.c_str(),
            pages.empty() ? "as they were" : pages.c_str(), ps, ss, g_marks.counts[0], g_marks.counts[1],
            button ? (g_marks.button ? "enabled again" : "disabled") : buttonWas ? "enabled as it was" : "disabled as it was");
}

ObjRef<UAudioComponent> g_voice;
float g_voicePlayback = -1;

void NoteVoice(UBioSFPanel* panel) {
    UBioSFHandler_DataCodex* h = Handler(panel);
    if (h && h->m_oVoiceOver && !g_voice.Is(h->m_oVoiceOver)) g_voice = h->m_oVoiceOver;
    if (UAudioComponent* a = g_voice.Get()) g_voicePlayback = a->PlaybackTime;
}

int SectionOf(uint8_t command, std::vector<std::string> const& args) {
    int section = kNoSection;
    if (command == kCollapse) return g_zoomedSection;
    if ((command == kExpand || command == kLastPrimary || command == kPage) && !args.empty() && ParseInt(args[0], &section)) return section;
    return kNoSection;
}

bool CatchClick(UBioSFHandler* h, uint8_t command, std::vector<std::string> const& args) {
    UBioSFPanel* const panel = h ? h->oPanel : nullptr;
    proto::ScreenCall call;
    call.call = R::MenuCall::Codex, call.command = command, call.arguments = args;
    int const section = SectionOf(command, args);
    call.quest = section == kNoSection ? -1 : section, call.tab = WorldPrimary() ? 1 : 0;
    if (!screens::CatchReading(panel, R::kMenuCodex, call)) return false;
    if (command == kExpand) g_zoomedSection = section;
    else if (command == kCollapse) g_zoomedSection = kNoSection;
    if (g_commandLines++ < 2000)
        Log("codex: our copy's command %u (%s, %s) caught on section %d (%s): our click, a request at our next frame start", command, CommandName(command),
            ArgsText(args).c_str(), call.quest, call.tab ? "primary" : "secondary");
    return true;
}

void SliderSelect(flash::Movie const& movie, int was) {
    UBioSFPanel* panel = Panel();
    if (!panel || flash::Movie::Of(panel).Raw() != movie.Raw() || !Started()) return;
    int const row = Int(movie, "_root.itemSlider.activeIndex");
    if (row == was) return;
    int const section = SectionAt(movie, row);
    if (!lockstep::Driven()) {
        screens::Recorded const r = screens::RecordReading(R::kMenuCodex, R::MenuCall::CodexSelect, 0, {std::to_string(row), std::to_string(section), "0"});
        if (r.done && g_lines++ < 300) Log("codex: our movie selected row %d (section %d) by our player's press or key: our item", row, section);
        return;
    }
    if (screens::Applying() || !screens::ReadingCopy(panel, R::kMenuCodex)) return;
    if (screens::BatchFull()) {
        g_backDue = panel;
        if (g_lines++ < 300) Log("codex: our movie selected row %d (section %d) with our batch full: no request, back on the host's", row, section);
        return;
    }
    proto::ScreenCall call;
    call.call = R::MenuCall::CodexSelect, call.arguments = {std::to_string(row)};
    call.quest = section == kNoSection ? -1 : section, call.tab = WorldPrimary() ? 1 : 0;
    if (screens::CatchReading(panel, R::kMenuCodex, call) && g_lines++ < 300)
        Log("codex: our movie selected row %d (section %d) by our player's press or key: our click, a request", row, call.quest);
}

void Ran(UBioSFHandler* h, uint8_t command, std::vector<std::string> const& args, bool driven) {
    UBioSFPanel* const panel = h ? h->oPanel : nullptr;
    switch (command) {
        case kStart:
            g_zoomedSection = kNoSection;
            if (driven && screens::ReadingCopy(panel, R::kMenuCodex)) {
                g_startPanel = panel;
                g_marksPanel = nullptr, g_marks = {};
            }
            break;
        case kExpand: g_zoomedSection = SectionOf(command, args); break;
        case kCollapse:
        case kSwap: g_zoomedSection = kNoSection; break;
        default: break;
    }
}

readscreen::Screen g_screen = [] {
    readscreen::Screen s;
    s.slot.name = "codex", s.slot.slotRva = kCommandSlotRva, s.slot.fnRva = kCommandRva;
    s.page = R::kMenuCodex, s.call = R::MenuCall::Codex, s.start = kStart;
    s.name = &CommandName, s.catchClick = &CatchClick, s.ran = &Ran;
    return s;
}();

void CommandHook(UObject* handlerObject, uint8_t command, TArray<FString>* arguments) {
    loaderguard::Frame frame;
    readscreen::OnCommand(g_screen, handlerObject, command, arguments, readscreen::FromDispatch(_ReturnAddress()));
}

}

bool Install() {
    g_codexClass = UBioSFHandler_DataCodex::StaticClass();
    if (!g_codexClass || !UBioDiscoveredCodexMap::StaticClass() || !UAudioComponent::StaticClass() || !ABioWorldInfo::StaticClass())
        return Log("codex: WARNING the codex's classes aren't found: not wrapped"), false;
    slider::AddSelectHook(&SliderSelect);
    return readscreen::Install(g_screen.slot, &CommandHook);
}

void Uninstall() {
    readscreen::Uninstall(g_screen.slot, &CommandHook);
    slider::RemoveSelectHook(&SliderSelect);
    if (flash::Movie const m = flash::Movie::Of(Panel())) slider::Unwrap(m);
}

UBioSFPanel* Panel() {
    return readscreen::Panel("Codex");
}

bool Started() {
    UBioSFPanel* panel = Panel();
    return panel && Handler(panel) && readscreen::ListBuilt(panel);
}

void HostFrameStart(bool followed) {
    UBioSFPanel* panel = followed ? Panel() : nullptr;
    if (!panel || !Started()) return;
    NoteVoice(panel);
    flash::Movie const m = flash::Movie::Of(panel);
    if (!m) return;
    NoteZoom(m);
    slider::Wrap(m);
}

std::vector<std::string> ViewArguments() {
    UBioSFPanel* panel = Panel();
    flash::Movie const m = flash::Movie::Of(panel);
    Look const v = Read(panel);
    char hash[16];
    snprintf(hash, sizeof hash, "%08x", m ? RowsHash(m, v.rows) : 0u);
    std::vector<std::string> a(kViewArguments);
    a[kViewTab] = WorldPrimary() ? "1" : "0";
    a[kViewPrimaries] = std::to_string(m ? Int(m, "_root.m_nUpdatedPrimaries", 0) : 0);
    a[kViewSecondaries] = std::to_string(m ? Int(m, "_root.m_nUpdatedSecondaries", 0) : 0);
    a[kViewRows] = std::to_string(v.rows);
    a[kViewSelected] = std::to_string(v.active);
    a[kViewRowsHash] = hash;
    a[kViewExpanded] = std::to_string(v.zoom);
    a[kViewButton] = m && MarkAllOn(m) ? "1" : "0";
    return a;
}

namespace {

struct Click {
    enum Kind { Select, Expand, Collapse, Page, Tab, Exit, MarkAll } kind = Select;
    int row = -1, section = kNoSection, page = kNoSection;
    bool fromPrimary = true;
};

char const* KindName(Click::Kind k) {
    static char const* const names[] = {"select", "expand", "collapse", "page", "tab", "Exit", "mark all read"};
    return names[k];
}

char const* Parse(std::vector<proto::ScreenCall> const& calls, std::vector<Click>* out) {
    for (size_t i = 0; i < calls.size(); ++i) {
        proto::ScreenCall const& c = calls[i];
        Click k;
        if (c.call == R::MenuCall::CodexSelect) {
            k.kind = Click::Select, k.section = c.quest;
            if (c.arguments.empty() || !ParseInt(c.arguments[0], &k.row)) return "a selection with no row";
            out->push_back(k);
            continue;
        }
        if (c.call == R::MenuCall::SharedIGG) {
            if (c.command != 1) return "a SharedIGG command the codex's movie doesn't send";
            k.kind = Click::Exit, k.fromPrimary = false;
            out->push_back(k);
            continue;
        }
        if (c.call != R::MenuCall::Codex) return "a call of another screen's with the codex's";
        switch (c.command) {
            case kExpand:
                k.kind = Click::Expand;
                if (c.arguments.empty() || !ParseInt(c.arguments[0], &k.section)) return "an expand with no section";
                break;
            case kCollapse:
                k.kind = Click::Collapse, k.section = c.quest;
                break;
            case kPage:
                k.kind = Click::Page;
                if (c.arguments.size() < 2 || !ParseInt(c.arguments[0], &k.section) || !ParseInt(c.arguments[1], &k.page)) return "a page's command with no page";
                break;
            case kMarkAll: k.kind = Click::MarkAll; break;
            case kLastPrimary: {
                proto::ScreenCall const* next = i + 1 < calls.size() ? &calls[i + 1] : nullptr;
                if (next && next->call == R::MenuCall::Codex && next->command == kSwap) k.kind = Click::Tab;
                else if (next && next->call == R::MenuCall::SharedIGG && next->command == 1) k.kind = Click::Exit;
                else return "a last selected with neither a tab's swap nor the Exit after it";
                k.fromPrimary = true;
                ++i;
                break;
            }
            case kSwap: k.kind = Click::Tab, k.fromPrimary = false; break;
            default: return "a codex command its movie's clicks don't send alone";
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
        if (!panel || !Handler(panel) || !Started()) return *kind = K::Closed, "our codex isn't up (an earlier click of the request closed it)";
        flash::Movie const movie = flash::Movie::Of(panel);
        Look const v = Read(panel);
        int const row = k.kind == Click::Select || k.kind == Click::Expand ? RowOfSection(movie, v.rows, k.section) : -1;
        if ((k.kind == Click::Select || k.kind == Click::Expand) && row < 0) return *kind = K::Stale, "its section isn't in our list now";
        std::vector<Sent> expect;
        char const* in = nullptr;
        Counting counting;
        switch (k.kind) {
            case Click::Select:
                if (v.active == row) {
                    in = "that section selected";
                    break;
                }
                slider::SetActive(movie, row);
                break;
            case Click::Expand:
                if (v.zoom == row) {
                    in = "that section expanded";
                    break;
                }
                slider::SetActive(movie, row);
                Invoke(movie, "_root.doExpandCollapseItem", row);
                expect = {{kExpand, {std::to_string(k.section)}}};
                break;
            case Click::Collapse:
                if (v.zoom < 0) {
                    in = "no section expanded";
                    break;
                }
                if (SectionAt(movie, v.zoom) != k.section) return *kind = K::Stale, "another section is expanded in our codex now";
                slider::SetActive(movie, v.zoom);
                Invoke(movie, "_root.doExpandCollapseItem", v.zoom);
                expect = {{kCollapse, {}}};
                break;
            case Click::Page: {
                if (v.zoom < 0) return *kind = K::Stale, "no section of ours expanded";
                int const sub = SubRowOfPage(movie, v.subRows, k.page);
                if (sub < 0) return *kind = K::Stale, "its page isn't in our expanded section's pages";
                if (SectionAt(movie, v.active) != k.section) return *kind = K::Stale, "its section isn't our selected one now";
                if (v.sub == sub) {
                    in = "that page selected";
                    break;
                }
                Invoke(movie, "_root.subSlider.setActive", sub);
                expect = {{kPage, {std::to_string(k.section), std::to_string(k.page)}}};
                break;
            }
            case Click::Tab:
                if (WorldPrimary() != k.fromPrimary) {
                    in = "our tab swapped already";
                    break;
                }
                if (v.zoom >= 0) return *kind = K::Stale, "a section of ours is expanded (the tabs take no click then)";
                Invoke(movie, k.fromPrimary ? "_root.SwitchToSecondary" : "_root.SwitchToPrimary");
                expect = k.fromPrimary ? std::vector<Sent>{{kLastPrimary, {}}, {kSwap, {}}} : std::vector<Sent>{{kSwap, {}}};
                break;
            case Click::Exit: {
                bool const primary = WorldPrimary();
                Invoke(movie, "_root.exitOnPress");
                if (primary) expect = {{kLastPrimary, {}}};
                break;
            }
            case Click::MarkAll:
                Invoke(movie, "_root.MarkAllReadonPress");
                expect = {{kMarkAll, {}}};
                break;
        }
        char const* differs = nullptr;
        if (!in && !SameSent(expect, &differs)) {
            Log("codex: WARNING our run of player %d's %s (section %d) sent %s, a click's would send %s (%s)", net::RequestSlot() + 1, KindName(k.kind), k.section,
                SentText(readscreen::SentNow()).c_str(), SentText(expect).c_str(), differs);
            return *kind = K::Stale, "our movie's run of it didn't send what its click would (its own guard: our view changed)";
        }
        if (k.kind == Click::Select &&
            !screens::RecordReading(R::kMenuCodex, R::MenuCall::CodexSelect, 0, {std::to_string(row), std::to_string(k.section), std::to_string(m.sequence)}).done)
            Log("codex: WARNING our run of player %d's select (request %u, row %d, section %d) recorded no item: its ask stays unanswered", net::RequestSlot() + 1, m.sequence, row, k.section);
        NoteZoom(movie);
        if (g_lines++ < 300)
            Log("codex: player %d's %s (section %d, page %d) %s", net::RequestSlot() + 1, KindName(k.kind), k.section == kNoSection ? -1 : k.section, k.page == kNoSection ? -1 : k.page,
                in ? (std::string("found our codex in its state already (") + in + "): nothing run").c_str()
                   : ("run by our movie's own function: " + SentText(readscreen::SentNow())).c_str());
    }
    return nullptr;
}

void ClientFrameStart() {
    UBioSFPanel* panel = Panel();
    if (!panel || !screens::ReadingCopy(panel, R::kMenuCodex) || !Started()) return;
    flash::Movie const m = flash::Movie::Of(panel);
    Look const v = Read(panel);
    if (!v.ok) return;
    EnsureModel(panel, m, v);
    NoteVoice(panel);
    NoteZoom(m);
    View f;
    Followed(panel, m, &f);
    slider::Wrap(m);
    if (g_backDue.Is(panel)) g_backDue = nullptr, Restore("our select found our batch full");
    g_backDue = nullptr;
}

std::string HoldFor(R::ScreenCommand const& item) {
    if (item.call != R::MenuCall::Codex && item.call != R::MenuCall::CodexSelect && item.call != R::MenuCall::CodexView) return {};
    return Panel() && !Started() ? "our codex copy's movie hasn't run its start yet" : std::string();
}

char const* RunItem(R::ScreenCommand const& item) {
    UBioSFPanel* panel = Panel();
    UBioSFHandler_DataCodex* h = Handler(panel);
    if (!panel || !h || !Started()) return "our codex copy isn't up and started at the host's codex call";
    flash::Movie const movie = flash::Movie::Of(panel);
    Look const v = Read(panel);
    if (!v.ok) return "our codex copy has no movie at the host's codex call";
    View followed;
    if (!Followed(panel, movie, &followed)) return "our codex copy keeps no host's view (opened before our module saw its start)";
    EnsureModel(panel, movie, v);
    if (item.call == R::MenuCall::CodexView) {
        std::vector<std::string> ours = ViewArguments();
        ours[kViewPrimaries] = std::to_string(g_marks.counts[0]), ours[kViewSecondaries] = std::to_string(g_marks.counts[1]);
        ours[kViewButton] = g_marks.button ? "1" : "0";
        static char const* const names[kViewArguments] = {"tab", "new primaries", "new secondaries", "rows", "selected row", "rows' sections", "expanded row", "mark-all button"};
        std::string differ;
        for (size_t i = 0; i < ours.size(); ++i)
            if (i != kViewSelected && i != kViewExpanded && (i >= item.arguments.size() || item.arguments[i] != ours[i]))
                differ += (differ.empty() ? "" : ", ") + std::string(names[i]) + " ours " + ours[i] + ", the host's " + (i < item.arguments.size() ? item.arguments[i] : "none");
        int active = -1, zoom = -1;
        if (item.arguments.size() > kViewSelected) ParseInt(item.arguments[kViewSelected], &active);
        if (item.arguments.size() > kViewExpanded) ParseInt(item.arguments[kViewExpanded], &zoom);
        followed = {active, zoom, zoom >= 0 && zoom == followed.zoom ? followed.sub : -1, item.arguments.size() > kViewTab && item.arguments[kViewTab] == "1",
                      zoom < 0};
        KeepFollowed(movie, followed);
        if (differ.empty()) {
            if (g_lines++ < 300) Log("codex: the host's codex view (%s): ours the same", LookText(v).c_str());
            return nullptr;
        }
        Log("codex: WARNING the host's codex view differs from our start's: %s", differ.c_str());
        return "our codex copy's start shows otherwise than the host's";
    }
    std::vector<Sent> expect;
    char const* how = "the slot";
    bool marks = false;
    char const* differs = nullptr;
    {
        Counting counting;
        if (item.call == R::MenuCall::CodexSelect) {
            int row = -1, section = kNoSection;
            if (item.arguments.size() < 2 || !ParseInt(item.arguments[0], &row) || !ParseInt(item.arguments[1], &section))
                return "the host's codex selection has no row or section";
            if (SectionAt(movie, row) != section) {
                Log("codex: WARNING the host's selection of row %d (section %d): our row %d holds section %d", row, section, row, SectionAt(movie, row));
                return "our codex copy's row holds another section than the host's";
            }
            if (v.active != row) slider::SetActive(movie, row), how = "our movie's setActive";
            else how = "nothing (our movie on that section already: our own selection)";
            followed.active = row;
            uint32_t const answers = item.arguments.size() > 2 ? static_cast<uint32_t>(strtoul(item.arguments[2].c_str(), nullptr, 10)) : 0;
            EndAsk(movie, answers, true, "the host's item answering request");
        } else {
            expect = {{item.command, item.arguments}};
            switch (item.command) {
                case kExpand: {
                    int section = kNoSection;
                    int const row = !item.arguments.empty() && ParseInt(item.arguments[0], &section) ? RowOfSection(movie, v.rows, section) : -1;
                    if (row < 0) return "the host's expanded section isn't in our codex copy's list";
                    if (static_cast<size_t>(row) < g_marks.rows.size() && g_marks.rows[row]) g_marks.rows[row] = false, --g_marks.counts[Tab()];
                    std::map<int, bool> const world = PageMarks(section);
                    if (v.active != row) slider::SetActive(movie, row);
                    if (v.zoom != row) Invoke(movie, "_root.doExpandCollapseItem", row), how = "our movie's doExpandCollapseItem";
                    else readscreen::ToSlot(h, item.command, item.arguments);
                    Look const after = Read(panel);
                    g_marks.pages.clear(), g_marks.pageIds.clear();
                    for (int k = 0; k < after.subRows && k < 256; ++k) {
                        int const id = PageAt(movie, k);
                        auto const it = world.find(id);
                        g_marks.pages.push_back(it != world.end() && it->second), g_marks.pageIds.push_back(id);
                    }
                    ReadPage(0, true);
                    followed = {row, row, after.subRows > 0 ? 0 : -1, followed.primary, false};
                    marks = true;
                    break;
                }
                case kCollapse: {
                    int const hostRow = followed.zoom >= 0 ? followed.zoom : v.zoom;
                    if (v.zoom >= 0) {
                        slider::SetActive(movie, v.zoom);
                        Invoke(movie, "_root.doExpandCollapseItem", v.zoom), how = "our movie's collapse";
                    } else {
                        readscreen::ToSlot(h, item.command, item.arguments);
                    }
                    if (hostRow >= 0 && Read(panel).active != hostRow) slider::SetActive(movie, hostRow);
                    if (hostRow >= 0) followed.active = hostRow;
                    followed.zoom = -1, followed.sub = -1, followed.tabs = true;
                    g_marks.pages.clear(), g_marks.pageIds.clear();
                    break;
                }
                case kPage: {
                    int section = kNoSection, page = kNoSection;
                    if (item.arguments.size() < 2 || !ParseInt(item.arguments[0], &section) || !ParseInt(item.arguments[1], &page))
                        return "the host's page viewed has no section or page";
                    int const sub = SubRowOfPage(movie, v.subRows, page);
                    if (sub >= 0 && v.sub != sub && SectionAt(movie, v.active) == section) {
                        Invoke(movie, "_root.subSlider.setActive", sub), how = "our movie's subSlider.setActive";
                    } else {
                        readscreen::ToSlot(h, item.command, item.arguments);
                        if (sub >= 0 && v.sub != sub) {
                            PictureScope p;
                            Invoke(movie, "_root.subSlider.setActive", sub);
                        }
                    }
                    auto const at = std::find(g_marks.pageIds.begin(), g_marks.pageIds.end(), page);
                    int const hostSub = at == g_marks.pageIds.end() ? -1 : static_cast<int>(at - g_marks.pageIds.begin());
                    ReadPage(hostSub);
                    followed.sub = hostSub >= 0 ? hostSub : sub;
                    marks = true;
                    break;
                }
                case kSwap: {
                    bool const target = !WorldPrimary();
                    if (v.primary != target) Invoke(movie, "_root.switchCategory", target), how = "our movie's switchCategory";
                    else readscreen::ToSlot(h, item.command, item.arguments);
                    if (v.zoom != followed.zoom) readscreen::ShowTabs(movie, followed.tabs);
                    Look const after = Read(panel);
                    Marks const built = MovieMarks(movie, after);
                    g_marks.rows = built.rows, g_marks.pages.clear(), g_marks.pageIds.clear();
                    g_marks.counts[0] = built.counts[0], g_marks.counts[1] = built.counts[1];
                    if (g_marks.counts[0] + g_marks.counts[1] == 0) g_marks.button = false;
                    followed = {0, -1, -1, target, followed.tabs};
                    marks = true;
                    break;
                }
                case kMarkAll:
                    Invoke(movie, "_root.MarkAllReadonPress"), how = "our movie's MarkAllReadonPress";
                    std::fill(g_marks.rows.begin(), g_marks.rows.end(), false), std::fill(g_marks.pages.begin(), g_marks.pages.end(), false);
                    g_marks.counts[0] = g_marks.counts[1] = 0, g_marks.button = false;
                    marks = true;
                    break;
                default: readscreen::ToSlot(h, item.command, item.arguments); break;
            }
        }
        if (!SameSent(expect, &differs)) {
            Log("codex: WARNING our run of the host's codex %s %u (%s) by %s sent our handler %s (%s)", R::MenuCallName(item.call), item.command,
                ArgsText(item.arguments).c_str(), how, SentText(readscreen::SentNow()).c_str(), differs);
            return "our run of the host's codex command reached our handler otherwise than the host's";
        }
    }
    KeepFollowed(movie, followed);
    NoteZoom(movie);
    if (marks) ApplyMarks(panel, movie);
    if (g_lines++ < 300)
        Log("codex: the host's %s %u (%s) run here by %s; the host's view now %s", R::MenuCallName(item.call), item.command, ArgsText(item.arguments).c_str(), how,
            ViewText(followed).c_str());
    return nullptr;
}

void Restore(char const* why) {
    UBioSFPanel* panel = Panel();
    if (!panel || !Handler(panel) || !Started()) return;
    flash::Movie const movie = flash::Movie::Of(panel);
    View f;
    if (!Followed(panel, movie, &f)) {
        if (g_lines++ < 300) Log("codex: WARNING our movie not put back (%s): our copy keeps no host's view", why);
        return;
    }
    Look const before = Read(panel);
    EnsureModel(panel, movie, before);
    {
        PictureScope p;
        if (before.primary != f.primary) Invoke(movie, "_root.switchCategory", f.primary);
        if (before.zoom != f.zoom) {
            if (f.zoom >= 0) Invoke(movie, "_root.doExpandCollapseItem", f.zoom);
            else if (before.zoom >= 0) Invoke(movie, "_root.doExpandCollapseItem", before.zoom);
        }
        if (Read(panel).active != f.active && f.active >= 0) slider::SetActive(movie, f.active);
        if (f.zoom >= 0 && f.sub >= 0 && Read(panel).sub != f.sub) Invoke(movie, "_root.subSlider.setActive", f.sub);
        if (f.zoom >= 0 && f.sub >= 0) Invoke(movie, "_root.ShowSubItem", f.sub);
        else if (f.active >= 0) Invoke(movie, "_root.ShowItem", f.active);
        readscreen::ShowTabs(movie, f.tabs);
    }
    ApplyMarks(panel, movie);
    Look const after = Read(panel);
    NoteZoom(movie);
    if (g_lines++ < 300)
        Log("codex: our movie put back to the host's view (%s): from %s to %s; %u commands swallowed", why, LookText(before).c_str(), LookText(after).c_str(),
            readscreen::Swallowed());
}

void FillCheck(proto::CodexCheck* out) {
    *out = {};
    ABioWorldInfo* w = World();
    if (!w) return;
    std::vector<std::pair<int32_t, int32_t>> fresh;
    uint32_t sections = 0, pages = 0;
    if (!ForEachSection(w, [&](int section, BYTE const* list, int n) {
            ++sections;
            for (int k = 0; k < n; ++k) {
                ++pages;
                if (At<int>(list + k * 0x14, 0x10) != 0) fresh.push_back({section, At<int>(list + k * 0x14, 0xC)});
            }
        }))
        return;
    std::sort(fresh.begin(), fresh.end());
    out->world = true, out->tab = w->m_bCodexShowingPrimary ? 1 : 0;
    out->lastPrimary = w->m_nCodexLastSelectedPrimary, out->lastSecondary = w->m_nCodexLastSelectedSecondary;
    out->sections = sections, out->pages = pages, out->fresh = std::move(fresh);
}

uint32_t SelectedFold(int* section) {
    *section = kNoSection;
    UBioSFPanel* panel = Panel();
    flash::Movie const m = panel && Started() ? flash::Movie::Of(panel) : flash::Movie();
    if (!m) return 0;
    bool const shown = lockstep::Driven() ? screens::ReadingCopy(panel, R::kMenuCodex) && !AskOf(m) && !screens::Batched(R::MenuCall::CodexSelect) && !g_backDue.Is(panel)
                                          : screens::Follows(R::kMenuCodex);
    if (!shown) return 0;
    *section = SectionAt(m, Int(m, "_root.itemSlider.activeIndex"));
    uint32_t h = 2166136261u;
    uint32_t const parts[2] = {WorldPrimary() ? 1u : 0u, static_cast<uint32_t>(*section)};
    for (uint32_t p : parts)
        for (int b = 0; b < 4; ++b) h = (h ^ ((p >> (8 * b)) & 0xff)) * 16777619u;
    return h ? h : 1;
}

bool CheckDiffers(proto::CodexCheck const& host) {
    proto::CodexCheck ours;
    FillCheck(&ours);
    if (!ours.world && !host.world) return false;
    std::string differ;
    auto add = [&](char const* what, long long a, long long b) {
        if (a != b) differ += (differ.empty() ? "" : ", ") + std::string(what) + " ours " + std::to_string(a) + ", the host's " + std::to_string(b);
    };
    add("codex map", ours.world, host.world);
    if (ours.world && host.world) {
        add("tab primary", ours.tab, host.tab);
        add("last primary", ours.lastPrimary, host.lastPrimary);
        add("last secondary", ours.lastSecondary, host.lastSecondary);
        add("sections", ours.sections, host.sections);
        add("pages", ours.pages, host.pages);
        if (ours.fresh != host.fresh) {
            auto text = [](std::vector<std::pair<int32_t, int32_t>> const& v) {
                std::string s;
                for (auto const& [section, page] : v) s += (s.empty() ? "" : " ") + std::to_string(section) + ":" + std::to_string(page);
                return s;
            };
            differ += (differ.empty() ? "" : ", ") + std::string("pages marked new ours [") + text(ours.fresh) + "], the host's [" + text(host.fresh) + "]";
        }
    }
    if (differ.empty()) return false;
    static unsigned lines = 0;
    if (lines++ < 40) Log("net join:   codex: %s", differ.c_str());
    return true;
}

void Command(std::string const& arg) {
    if (!arg.empty() && arg != "status") return Log("usage: codex [status]");
    UBioSFPanel* panel = Panel();
    flash::Movie const m = panel ? flash::Movie::Of(panel) : flash::Movie();
    Look const v = panel ? Read(panel) : Look{};
    ABioWorldInfo* w = World();
    View f{-1, -1, -1, false, false};
    bool const kept = panel && Followed(panel, m, &f);
    proto::CodexCheck c;
    FillCheck(&c);
    int checkedSection = kNoSection;
    uint32_t const fold = SelectedFold(&checkedSection);
    Log("codex: status side=%s up=%d started=%d shared=%d active=%d section=%d zoom=%d zoomed=%d sub=%d page=%d rows=%d subrows=%d primary=%d world=%d/%d/%d "
        "followed=%d/%d/%d/%d kept=%d swallowed=%u ask=%u checked=%d selected=%d",
        lockstep::Driven() ? "p2" : "host", panel ? 1 : 0, Started() ? 1 : 0, panel && screens::ReadingCopy(panel, R::kMenuCodex) ? 1 : 0, v.active,
        m ? SectionAt(m, v.active) : kNoSection, v.zoom, m && v.zoom >= 0 ? SectionAt(m, v.zoom) : -1, v.sub, m && v.zoom >= 0 ? PageAt(m, v.sub) : -1, v.rows,
        v.subRows, v.primary ? 1 : 0, w && w->m_bCodexShowingPrimary ? 1 : 0, w ? w->m_nCodexLastSelectedPrimary : 0, w ? w->m_nCodexLastSelectedSecondary : 0,
        f.active, f.zoom, f.sub, f.primary ? 1 : 0, kept ? 1 : 0, readscreen::Swallowed(), AskOf(m), fold ? 1 : 0, fold ? checkedSection : -1);
    std::string fresh;
    for (auto const& [section, page] : c.fresh) fresh += (fresh.empty() ? "" : " ") + std::to_string(section) + ":" + std::to_string(page);
    Log("codex: marks sections=%u pages=%u new=%zu [%s]", c.sections, c.pages, c.fresh.size(), fresh.c_str());
    if (m) {
        Marks const k = MovieMarks(m, v);
        std::string rows, pages;
        for (size_t i = 0; i < k.rows.size(); ++i)
            if (k.rows[i]) rows += (rows.empty() ? "" : ",") + std::to_string(i);
        for (size_t i = 0; i < k.pages.size(); ++i)
            if (k.pages[i]) pages += (pages.empty() ? "" : ",") + std::to_string(i);
        Log("codex: movie counts=%d/%d button=%d rows=[%s] pages=[%s]", k.counts[0], k.counts[1], k.button ? 1 : 0, rows.c_str(), pages.c_str());
    }
    UBioSFHandler_DataCodex* h = Handler(panel);
    UAudioComponent* a = g_voice.Get();
    char const* cue = a && a->SoundCue ? a->SoundCue->Name.GetName() : nullptr;
    Log("codex: voice page=%d wait=%.3f held=%d cue=%s finished=%u playback=%.3f was=%.3f", h ? h->m_nVoiceOverPage : -1, h ? h->m_fTimeUntilVoiceOver : 0.f,
        h && h->m_oVoiceOver ? 1 : 0, cue ? cue : "-", a ? a->bFinished : 1u, a ? a->PlaybackTime : -1.f, g_voicePlayback);
}

void Asked(uint32_t sequence) {
    UBioSFPanel* panel = Panel();
    flash::Movie const m = panel && screens::ReadingCopy(panel, R::kMenuCodex) ? flash::Movie::Of(panel) : flash::Movie();
    if (!m) return;
    m.Set(kAskPath, flash::Value(std::to_string(sequence).c_str()));
}

void Answered(uint32_t sequence) {
    UBioSFPanel* panel = Panel();
    if (flash::Movie const m = panel ? flash::Movie::Of(panel) : flash::Movie()) EndAsk(m, sequence, false, "the host's refusal of request");
}

void NewSession() {
    g_lines = g_commandLines = 0;
}

}
