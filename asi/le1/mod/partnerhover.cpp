// Copyright © 2026 Konstantin Köppe and Dominik König (Mellow Fellows) and contributors (see CONTRIBUTORS)
// SPDX-License-Identifier: LicenseRef-MellowFellows-Noncommercial-1.0
// See LICENSE.md.
#include "partnerhover.hpp"

#include <cstdio>
#include <cstring>
#include <string>
#include <utility>
#include <vector>

#include "LESDK/Headers.hpp"
#include "core/base/log.hpp"
#include "common/protocol.hpp"
#include "core/ui/biosf.hpp"
#include "core/ui/hoverglow.hpp"
#include "inventory.hpp"
#include "core/ui/padicon.hpp"
#include "core/ui/pointers.hpp"
#include "shop.hpp"

using namespace mecoop;
namespace R = mecoop::record;

namespace partnerhover {

namespace {

unsigned g_lines = 0;
uint8_t g_mismatch[hoverglow::kOwn + 1] = {proto::kNoHover, proto::kNoHover, proto::kNoHover};

int Int(flash::Movie const& m, char const* path, int fallback) {
    return m.Defined(path) ? static_cast<int>(m.Number(path, fallback)) : fallback;
}
int Int(flash::Movie const& m, std::string const& path, int fallback) {
    return Int(m, path.c_str(), fallback);
}

bool TagIs(UBioSFPanel* panel, char const* tag) {
    char const* t = panel ? panel->nmTag.GetName() : nullptr;
    return t && _stricmp(t, tag) == 0;
}

enum class Screen { None, Inventory, Shop, Loot, Journal, Codex, Character, Wheel, Specialization, Box, Squad };
Screen ScreenOf(UBioSFPanel* panel) {
    if (TagIs(panel, "Inventory")) return Screen::Inventory;
    if (TagIs(panel, "shop")) return Screen::Shop;
    if (TagIs(panel, "Loot")) return Screen::Loot;
    if (TagIs(panel, "Journal")) return Screen::Journal;
    if (TagIs(panel, "Codex")) return Screen::Codex;
    if (TagIs(panel, "CharacterRecord")) return Screen::Character;
    if (TagIs(panel, "MenuBrowser")) return Screen::Wheel;
    if (TagIs(panel, "Specialization")) return Screen::Specialization;
    if (TagIs(panel, "MessageBox")) return Screen::Box;
    if (TagIs(panel, "PartySelect")) return Screen::Squad;
    return Screen::None;
}

int SliderHovered(flash::Movie const& m, std::string const& slider) {
    int const size = Int(m, slider + ".totalBlocks", 0), hover = Int(m, slider + ".hoverIndex", -1);
    if (hover == Int(m, slider + ".activeIndex", -1)) return -1;
    return hover >= 0 && hover < size ? hover : -1;
}

hoverglow::Look RowLook(std::string const& slider, int index, char const* symbol) {
    hoverglow::Look l;
    l.holder = slider + ".contenthold";
    l.element = l.holder + ".content" + std::to_string(index);
    l.symbol = symbol;
    return l;
}

struct Element {
    int id = -1;
    std::string path, name;
    bool lit = false;
};
constexpr char kTemp[] = "_root.mecoopHoverElement";

Element ManagerElement(flash::Movie const& m, int id) {
    Element e;
    if (id < 0) return e;
    flash::Value object, arg(id);
    if (!m.Invoke("_root.buttonManager.getElement", &object, &arg, 1) || object.IsUndefined()) return e;
    m.Set(kTemp, object);
    std::string const t(kTemp);
    if (m.Defined((t + ".mc._name").c_str())) {
        e.id = id;
        e.lit = (m.Bool((t + ".enabled").c_str()) || m.Bool((t + ".bHighlightInactive").c_str())) && !m.Bool((t + ".selected").c_str());
        std::vector<std::string> names;
        std::string cur = t + ".mc";
        for (int depth = 0; depth < 12; ++depth) {
            names.push_back(m.Text((cur + "._name").c_str()));
            cur += "._parent";
            if (!m.Defined((cur + "._parent").c_str())) break;
        }
        e.name = names.front();
        e.path = "_root";
        for (auto i = names.rbegin(); i != names.rend(); ++i) e.path += "." + *i;
    }
    m.Set(kTemp, flash::Value());
    return e;
}

Element ManagerHovered(flash::Movie const& m) {
    return ManagerElement(m, Int(m, "_root.buttonManager.nElementHovered", -1));
}

int32_t PathKey(std::string const& path) {
    uint32_t h = 2166136261u;
    for (unsigned char c : path) h = (h ^ c) * 16777619u;
    return static_cast<int32_t>(h);
}

void OwnButton(Element const& e, uint8_t* kind, R::ScreenRow* row) {
    if (e.id < 0 || !e.lit) return;
    row->invIndex = e.id, row->id = PathKey(e.path), *kind = proto::kHoverButton;
}

int IndexIn(std::string const& name, char const* const* names, size_t count) {
    for (size_t i = 0; i < count; ++i)
        if (name == names[i]) return static_cast<int>(i);
    return -1;
}

char const* const kInvRowParts[] = {"ItemType", "ItemName", "JunkIcon"};
char const* const kShopRowParts[] = {"textBox", "statText", "BarShop01", "BarShop02", "BarShop03", "warningOverlay", "ItemName", "ItemType", "JunkIcon"};
char const* const kLootRowParts[] = {"ItemName"};
char const* const kReadRowParts[] = {"ItemName.ItemText", "ItemName.CheckMark", "ItemName.toggleShow", "SubIcon"};
char const* const kTalentParts[] = {"InputTalentName", "addPoint", "removePoint", "leftHover", "BlockHold"};
char const* const kTextParts[] = {"textMC"};
char const* const kMemberParts[] = {"switchChar"};
char const* const kWheelSlots[] = {"map", "save", "squad", "loadq", "journal", "codex", "inventory", "options", "exit", "menu"};
char const* const kBoxButtons[] = {"ABtn", "BBtn", "YBtn"};
char const* const kMembers[] = {"subSelector1", "subSelector2", "subSelector3"};
char const* const kButtonParts[] = {"textMC", "textBox", "TextBox", "textField", "text", "label", "switchChar", "categoryText1MC"};
char const* const kShopFrame10[] = {"storeAccept", "details", "btnFilter", "storeAcceptJunk"};

struct ReadList {
    char const* row;
    char const* sub;
};
constexpr ReadList kJournalIds{"questID", "questTaskID"}, kCodexIds{"sectionID", "entryID"};

void OwnRead(flash::Movie const& m, ReadList ids, uint8_t kind, uint8_t* out, R::ScreenRow* row) {
    bool const zoomed = m.Bool("_root.itemSlider.bZoomed");
    int const sub = zoomed ? SliderHovered(m, "_root.subSlider") : -1;
    int const main = sub < 0 ? SliderHovered(m, "_root.itemSlider") : -1;
    if (sub < 0 && main < 0) return;
    std::string const block = sub >= 0 ? "_root.subSlider.contenthold.content" + std::to_string(sub) : "_root.itemSlider.contenthold.content" + std::to_string(main);
    std::string const id = block + "." + (sub >= 0 ? ids.sub : ids.row);
    if (!m.Defined(id.c_str())) return;
    row->argument = sub >= 0 ? 1 : 0, row->invIndex = Int(m, id, -1);
    *out = kind;
}

bool ShowRead(flash::Movie const& m, ReadList ids, R::ScreenRow const& row, hoverglow::Look* l) {
    if (row.argument == 1 && !m.Bool("_root.itemSlider.bZoomed")) return false;
    std::string const slider = row.argument == 1 ? "_root.subSlider" : "_root.itemSlider";
    char const* field = row.argument == 1 ? ids.sub : ids.row;
    int const size = Int(m, slider + ".totalBlocks", 0);
    for (int i = 0; i < size; ++i) {
        std::string const id = slider + ".contenthold.content" + std::to_string(i) + "." + field;
        if (!m.Defined(id.c_str()) || Int(m, id, -1) != row.invIndex) continue;
        *l = RowLook(slider, i, row.argument == 1 ? "subDataBlock" : "DataBlock");
        l->sub = "ItemName.update", l->subFrame = "hover";
        l->hide = kReadRowParts, l->hides = sizeof kReadRowParts / sizeof kReadRowParts[0];
        return true;
    }
    return false;
}

}

namespace {

std::string TabPath(Screen screen, int i) {
    return std::string(screen == Screen::Codex ? "_root.BarGroup.tabMC.categoryMC." : "_root.tabMC.categoryMC.") + (i ? "secondaryTab" : "primaryTab");
}
char const* const kTabParts[] = {"categoryText1MC", "categoryText2MC"};

void OwnTab(flash::Movie const& m, Screen screen, uint8_t* kind, R::ScreenRow* row) {
    for (int i = 0; i < 2; ++i) {
        std::string const tab = TabPath(screen, i);
        int const frame = m.Defined(tab.c_str()) ? Int(m, tab + "._currentframe", 0) : 0;
        if (frame >= 2 && frame <= 10) return row->invIndex = i, void(*kind = proto::kHoverTab);
    }
}

void OwnElement(flash::Movie const& m, Screen screen, uint8_t* kind, R::ScreenRow* row, bool pad) {
    switch (screen) {
        case Screen::Inventory: {
            if (inventory::LootPanel()) return;
            int view = 0;
            if (inventory::SliderItem(SliderHovered(m, "_root.itemSlider"), &view, row)) *kind = static_cast<uint8_t>(view);
            return;
        }
        case Screen::Shop: {
            int const index = SliderHovered(m, "_root.itemSlider");
            if (index < 0) return;
            *row = shop::RowAt(index);
            if (row->invIndex != -1 || row->id != 0) *kind = proto::kHoverShop;
            return;
        }
        case Screen::Loot: {
            int const index = SliderHovered(m, "_root.itemSlider");
            if (index < 0) return;
            std::vector<R::ScreenRow> const rows = inventory::RowsOf(R::MenuCall::Loot, 9, {std::to_string(index)});
            if (rows.size() == 1) *row = rows[0], *kind = proto::kHoverLoot;
            return;
        }
        case Screen::Journal:
        case Screen::Codex:
            OwnRead(m, screen == Screen::Journal ? kJournalIds : kCodexIds, screen == Screen::Journal ? proto::kHoverJournal : proto::kHoverCodex, kind, row);
            if (*kind == proto::kNoHover) OwnTab(m, screen, kind, row);
            return;
        case Screen::Character: {
            int const talent = Int(m, "_root.nSelectedTalent", -1);
            if (talent >= 0 && talent < 0xFF) return row->invIndex = talent, void(*kind = proto::kHoverTalent);
            int const member = IndexIn(ManagerHovered(m).name, kMembers, 3);
            if (member >= 0) row->invIndex = member, *kind = proto::kHoverMember;
            return;
        }
        case Screen::Wheel: {
            int const slot = IndexIn(ManagerHovered(m).name, kWheelSlots, sizeof kWheelSlots / sizeof kWheelSlots[0]);
            if (slot >= 0) row->invIndex = slot, *kind = proto::kHoverWheel;
            return;
        }
        case Screen::Box: {
            int const button = IndexIn(ManagerHovered(m).name, kBoxButtons, 3);
            if (button >= 0) row->invIndex = button, *kind = proto::kHoverBox;
            return;
        }
        case Screen::Specialization: {
            int const selection = Int(m, "_root.guiSelection", -1);
            for (int i = 0; i < 2; ++i) {
                std::string const option = "_root.specializationMC.textMC" + std::to_string(i);
                if (i != selection && m.Defined(option.c_str()) && Int(m, option + "._currentframe", 0) == 1)
                    return row->invIndex = i, void(*kind = proto::kHoverSpecialization);
            }
            return;
        }
        case Screen::Squad: {
            int const card = Int(m, pad ? "_root.nSelectedIndex" : "_root.nLastHovered", -1);
            if (card >= 0 && card < 6) row->invIndex = card, *kind = proto::kHoverSquad;
            return;
        }
        case Screen::None: return;
    }
}

constexpr uint32_t kRowLight = 0xFF9142, kLockedLight = 0x808080;

void AsOwn(flash::Movie const& m, hoverglow::Look* l) {
    if (l->symbol) {
        l->inPlace = true;
        if (l->sub) l->keep = "ItemName.toggleShow";
        else l->light = l->frame && !std::strcmp(l->frame, "SelectedLocked") ? kLockedLight : kRowLight;
        return;
    }
    for (char const* label : {"textMC.textBox", "switchChar.switchChar", "categoryText1MC.flash.textBox", "categoryText2MC.flash.textBox", "textBox", "TextBox", "Text"})
        if (l->hides && m.Defined((l->element + "." + label + ".text").c_str())) {
            l->label = label;
            if (!std::strchr(label, '.')) l->light = kRowLight;
            return;
        }
}

}

void Own(UBioSFPanel* panel, uint8_t* kind, R::ScreenRow* row) {
    *kind = proto::kNoHover, *row = {};
    flash::Movie const m = flash::Movie::Of(panel);
    Screen const screen = ScreenOf(panel);
    if (!m || screen == Screen::None) return;
    OwnElement(m, screen, kind, row, padicon::Pad(panel));
    if (*kind == proto::kNoHover && screen != Screen::Box && screen != Screen::Specialization) OwnButton(ManagerHovered(m), kind, row);
}

void Partner(int channel, UBioSFPanel* panel, uint8_t kind, R::ScreenRow const& row, uint32_t rgb) {
    if (channel < 0 || channel > hoverglow::kOwn) return;
    hoverglow::Turn(channel, panel);
    flash::Movie const m = flash::Movie::Of(panel);
    if (!m) return;
    hoverglow::Look l;
    bool shown = false;
    Screen const screen = ScreenOf(panel);
    int const index = row.invIndex;
    if (kind == proto::kNoHover) {
    } else if (screen == Screen::Inventory && kind <= proto::kHoverXMods) {
        int const r = inventory::LootPanel() ? -1 : inventory::SliderIndexOf(kind, row);
        if (r >= 0) {
            l = RowLook("_root.itemSlider", r, "DataBlock");
            std::string const isEquippable = l.element + ".isEquippable";
            l.frame = m.Defined(isEquippable.c_str()) && !m.Bool(isEquippable.c_str()) ? "grayMouseOn" : "mouseOn";
            l.hide = kInvRowParts, l.hides = sizeof kInvRowParts / sizeof kInvRowParts[0], shown = true;
        }
    } else if (screen == Screen::Shop && kind == proto::kHoverShop) {
        int const r = shop::RowOf(row);
        if (r >= 0 && shop::Shown(r)) {
            l = RowLook("_root.itemSlider", r, "DataBlock"), l.frame = "mouseOn";
            l.hide = kShopRowParts, l.hides = sizeof kShopRowParts / sizeof kShopRowParts[0], shown = true;
        }
    } else if (screen == Screen::Loot && kind == proto::kHoverLoot) {
        std::vector<std::string> args = {"0"};
        if (!inventory::MapRows(R::MenuCall::Loot, {row}, &args)) {
            int const r = atoi(args[0].c_str());
            if (r >= 0 && r < Int(m, "_root.itemSlider.totalBlocks", 0)) {
                l = RowLook("_root.itemSlider", r, "DataBlock"), l.frame = "opened";
                l.hide = kLootRowParts, l.hides = sizeof kLootRowParts / sizeof kLootRowParts[0], shown = true;
            }
        }
    } else if (screen == Screen::Journal && kind == proto::kHoverJournal) {
        shown = ShowRead(m, kJournalIds, row, &l);
    } else if (screen == Screen::Codex && kind == proto::kHoverCodex) {
        shown = ShowRead(m, kCodexIds, row, &l);
    } else if (screen == Screen::Character && kind == proto::kHoverTalent && index >= 0) {
        l.holder = "_root.talentHold", l.element = "_root.talentHold.content0" + std::to_string(index), l.symbol = "TalentHilight";
        l.frame = Int(m, l.element + "._currentframe", 1) >= 3 ? "SelectedLocked" : "Selected";
        l.hide = kTalentParts, l.hides = sizeof kTalentParts / sizeof kTalentParts[0], shown = true;
    } else if (screen == Screen::Character && kind == proto::kHoverMember && index >= 0 && index < 3) {
        l.holder = "_root.switchTeam", l.element = l.holder + "." + kMembers[index], l.frame = "11";
        l.hide = kMemberParts, l.hides = sizeof kMemberParts / sizeof kMemberParts[0], shown = true;
    } else if (screen == Screen::Wheel && kind == proto::kHoverWheel && index >= 0 && index < static_cast<int>(sizeof kWheelSlots / sizeof kWheelSlots[0])) {
        l.holder = "_root", l.element = std::string("_root.") + kWheelSlots[index];
        l.frame = Int(m, l.element + "._currentframe", 1) >= 25 ? "inactiveSel" : "mouseOn";
        l.hide = kTextParts, l.hides = 1, shown = true;
    } else if (screen == Screen::Box && kind == proto::kHoverBox && index >= 0 && index < 3) {
        l.holder = "_root.windowMC.boxMC.Internal", l.element = l.holder + "." + kBoxButtons[index], l.frame = "mouseOn";
        l.hide = kTextParts, l.hides = 1, shown = true;
    } else if (screen == Screen::Specialization && kind == proto::kHoverSpecialization && index >= 0 && index < 2) {
        l.holder = "_root.specializationMC", l.element = l.holder + ".textMC" + std::to_string(index), l.frame = "1";
        l.text = "textBoxMC.textBox", shown = true;
    } else if (screen == Screen::Squad && kind == proto::kHoverSquad && index >= 0 && index < 6) {
        char card[32];
        snprintf(card, sizeof card, "_root.CharSelect0%d", index + 1);
        l.holder = card, l.element = std::string(card) + ".Ring", l.frame = "Selected", l.sub = "RingHilight", l.subFrame = "Selected", shown = true;
    } else if (kind == proto::kHoverTab && (screen == Screen::Journal || screen == Screen::Codex) && index >= 0 && index < 2) {
        std::string const tab = TabPath(screen, index);
        l.holder = tab.substr(0, tab.rfind('.')), l.element = tab, l.frame = "primaryMouseOn";
        l.hide = kTabParts, l.hides = std::size(kTabParts), shown = true;
        l.matrix = true;
    } else if (kind == proto::kHoverButton && screen != Screen::Box && screen != Screen::Specialization && screen != Screen::None) {
        Element const e = ManagerElement(m, index);
        if (e.id >= 0 && PathKey(e.path) == row.id) {
            size_t const dot = e.path.rfind('.');
            l.holder = e.path.substr(0, dot), l.element = e.path;
            if (screen == Screen::Shop && IndexIn(e.name, kShopFrame10, 4) >= 0) l.frame = "10";
            else l.play = "grow";
            l.hide = kButtonParts, l.hides = sizeof kButtonParts / sizeof kButtonParts[0], shown = true;
        }
    } else if (kind != std::exchange(g_mismatch[channel], kind) && g_lines++ < 100) {
        Log("partnerhover: the partner's hover of kind %u isn't of our %s: none shown", kind, panel && panel->nmTag.GetName() ? panel->nmTag.GetName() : "panel");
    }
    if (shown || kind == proto::kNoHover) g_mismatch[channel] = proto::kNoHover;
    if (shown && channel == hoverglow::kOwn) AsOwn(m, &l);
    hoverglow::Show(panel, shown ? &l : nullptr, rgb, channel);
}

namespace {

struct CreationPage {
    int mode;
    char const* clip;
};
constexpr CreationPage kCreationLists[] = {{1, "iconMC"},  {2, "sexMC"},   {5, "originMC"},       {6, "notorietyMC"}, {7, "classMC"},
                                           {10, "talentMC"}, {11, "customFaceMC"}, {12, "faceTitleMC"}, {13, "faceTitleMC"}};
constexpr int kCreationFaceDetail = 13;
constexpr int kCreationMaxEntries = 15;
constexpr int kCreationMaxRows = 12;
char const* const kCreationRowParts[] = {"sliderNew", "propertyDetails", "TextHilight"};
char const* const kCreationButtonParts[] = {"Text"};

using hoverglow::Hit, hoverglow::Visible;

bool CreationLook(flash::Movie const& m, float x, float y, hoverglow::Look* l) {
    int const mode = Int(m, "_root.guiMode", -1);
    if (mode == kCreationFaceDetail && Visible(m, "_root.faceDetailMC")) {
        for (int i = 1; i <= kCreationMaxRows; ++i) {
            std::string const row = "_root.faceDetailMC.Property" + std::to_string(i);
            if (!m.Defined(row.c_str())) break;
            if (!Hit(m, row, x, y)) continue;
            l->holder = "_root.faceDetailMC", l->element = row, l->frame = "10";
            l->hide = kCreationRowParts, l->hides = sizeof kCreationRowParts / sizeof kCreationRowParts[0];
            return true;
        }
        if (Hit(m, "_root.faceDetailMC", x, y)) return false;
    }
    for (CreationPage const& page : kCreationLists) {
        if (page.mode != mode) continue;
        std::string const clip = std::string("_root.") + page.clip;
        if (!Visible(m, clip)) break;
        for (int i = 0; i < kCreationMaxEntries; ++i) {
            char entry[16];
            snprintf(entry, sizeof entry, ".Text%02d", i + 1);
            if (!m.Defined((clip + entry).c_str())) break;
            if (!Hit(m, clip + entry, x, y)) continue;
            l->holder = clip + ".selectorMC", l->element = l->holder + ".subSelectorMC";
            if (!m.Defined(l->element.c_str())) return false;
            l->atY = true, l->y = m.Number((clip + entry + "._y").c_str(), 0) - m.Number((clip + ".Text01._y").c_str(), 0);
            return true;
        }
        break;
    }
    for (char const* button : {"_root.back", "_root.accept"}) {
        if (!Hit(m, button, x, y)) continue;
        l->holder = "_root", l->element = button, l->frame = "hover";
        l->light = kRowLight;
        l->hide = kCreationButtonParts, l->hides = sizeof kCreationButtonParts / sizeof kCreationButtonParts[0];
        return true;
    }
    return false;
}

bool OptionsLook(flash::Movie const& m, float x, float y, hoverglow::Look* l) {
    if (Hit(m, "_root.acceptBTN", x, y)) {
        l->holder = "_root", l->element = "_root.acceptBTN", l->play = "grow";
        l->hide = kButtonParts, l->hides = sizeof kButtonParts / sizeof kButtonParts[0];
        return true;
    }
    if (!Visible(m, "_root.gameplayOptions") || !m.Defined("_root.gameplayOptions.selector")) return false;
    for (int i = 1; i <= kCreationMaxRows; ++i) {
        char row[48];
        snprintf(row, sizeof row, "_root.gameplayOptions.Option%02d", i);
        if (!m.Defined(row)) break;
        if (!Hit(m, row, x, y)) continue;
        l->holder = "_root.gameplayOptions", l->element = "_root.gameplayOptions.selector";
        l->atY = true, l->y = m.Number((std::string(row) + "._y").c_str(), 0);
        return true;
    }
    return false;
}

}

void Creation(int channel, UBioSFPanel* panel, float stageX, float stageY, uint32_t rgb) {
    if (channel < 0 || channel > hoverglow::kOwn) return;
    hoverglow::Turn(channel, panel);
    flash::Movie const m = flash::Movie::Of(panel);
    if (!m) return;
    hoverglow::Look l;
    bool const shown = TagIs(panel, "NewCharacter") ? CreationLook(m, stageX, stageY, &l) : TagIs(panel, "Options") && OptionsLook(m, stageX, stageY, &l);
    if (shown && channel == hoverglow::kOwn) AsOwn(m, &l);
    hoverglow::Show(panel, shown ? &l : nullptr, rgb, channel);
}

void OwnFrame(uint32_t rgb) {
    UBioSFPanel* const panel = rgb ? flash::FocusPanel() : nullptr;
    if (TagIs(panel, "NewCharacter") || TagIs(panel, "Options")) {
        place::Place at;
        int px, py;
        bool const over = pointers::OwnOver(panel, &at, &px, &py);
        return Creation(hoverglow::kOwn, over ? panel : nullptr, at.stage[0], at.stage[1], rgb);
    }
    uint8_t kind;
    R::ScreenRow row;
    Own(panel, &kind, &row);
    Partner(hoverglow::kOwn, panel, kind, row, rgb);
}

void Uninstall() {
    hoverglow::Uninstall();
}

}
