// Copyright © 2026 Konstantin Köppe and Dominik König (Mellow Fellows) and contributors (see CONTRIBUTORS)
// SPDX-License-Identifier: LicenseRef-MellowFellows-Noncommercial-1.0
// See LICENSE.md.
#include "optionspage.hpp"

#include <span>
#include <string>

#include "LESDK/Headers.hpp"
#include "core/base/log.hpp"
#include "core/session/names.hpp"
#include "core/ui/biosf.hpp"
#include "net.hpp"
#include "text.hpp"

using namespace mecoop;

namespace optionspage {

namespace {

UClass* g_class = nullptr;

constexpr unsigned char kGuiCharacterCreation = 2;

struct Row {
    int option;
    int FGameOptions::*field;
    char const* row;
    char const* widget;
    int index;
    bool check;
};
constexpr Row kRows[] = {
    {0, &FGameOptions::m_nCombatDifficulty, "Option01", "DDCombatDiff", 5, false},
    {2, &FGameOptions::m_nAutoLevelUp, "Option02", "DDAutoLevelUp", 6, false},
    {40, &FGameOptions::m_nLegacyLevelUpMode, "Option03", "DDLevelScaling", 13, false},
    {24, &FGameOptions::m_nSquadPowerUse, "Option04", "DDSquadPowerUse", 8, false},
    {4, &FGameOptions::m_nTutorialFlag, "Option07", "CheckTutTutorials", 10, true},
    {15, &FGameOptions::m_nTargetingAssistMode, nullptr, nullptr, 7, false},
};
constexpr Row kOwnRows[] = {
    {5, &FGameOptions::m_nSubTitles, "Option05", "CheckCaptions", 1, true},
    {25, &FGameOptions::m_nAutoSave, "Option06", "CheckAutoSave", 9, true},
};
constexpr int kStoryRows[] = {0, 1, 2, 3, 6, 7};

UBioSFHandler_PCOptions* Handler(UBioSFPanel* panel) {
    for (unsigned i = panel ? panel->ScriptHandlers.Count() : 0; i > 0; --i)
        if (UBioSFHandler* h = panel->ScriptHandlers.GetData()[i - 1]; h && g_class && h->IsA(g_class)) return static_cast<UBioSFHandler_PCOptions*>(h);
    return nullptr;
}

std::string HelpText() {
    return text::U(text::GameId::OptionSetByHost, {names::Plain(names::Host())});
}

void RowsToProfile(flash::Movie const& movie, UBioSFHandler_PCOptions* h, std::span<Row const> rows, char const* whose) {
    bool const shown = movie.Number("_root.nCurrentPanelID", -1) == 6;
    for (Row const& r : rows) {
        int value = 0;
        if (!net::ProfileOption(r.option, &value)) return;
        int& field = h->m_oNewOptions.*r.field;
        if (field != value) {
            Log("screens: our options page's value of option %d back on %s %d (the page had %d)", r.option, whose, value, field);
            field = value;
        }
        if (!r.row || !shown) continue;
        flash::Value shownValue;
        movie.Invoke((std::string("_root.") + r.widget + (r.check ? ".GetCheckState" : ".GetSelectedIndex")).c_str(), &shownValue);
        int const now = r.check ? (shownValue.AsBool() ? 1 : 0) : static_cast<int>(shownValue.AsNumber(-1));
        if (now == (r.check ? (value != 0 ? 1 : 0) : value)) continue;
        Log("screens: our options page's %s (option %d) back on %s %d (the row showed %d)", r.widget, r.option, whose, value, now);
        flash::Value args[2] = {flash::Value(r.index), r.check ? flash::Value(value != 0) : flash::Value(value)};
        movie.Invoke(r.check ? "_root.setCheck" : "_root.setDropdown", nullptr, args, 2);
    }
}

void GreyRow(flash::Movie const& movie, char const* row, char const* widget, bool check, bool grey) {
    std::string const clip = std::string("_root.gameplayOptions.") + row;
    flash::Value mc;
    if (movie.Get(clip.c_str(), &mc)) {
        flash::Value args[2];
        args[0] = std::move(mc), args[1] = flash::Value(!grey);
        movie.Invoke("_root.adjustOptionColor", nullptr, args, 2);
    }
    if (widget) {
        flash::Value enabled(!grey);
        movie.Invoke((std::string("_root.") + widget + ".setEnabled").c_str(), nullptr, &enabled, 1);
        movie.Set((clip + (check ? ".optionButton.enabled" : ".dropDown.dropBtn.enabled")).c_str(), flash::Value(!grey));
    } else {
        movie.Set((clip + ".textBox.enabled").c_str(), flash::Value(!grey));
    }
}

void Grey(flash::Movie const& movie, bool grey) {
    bool const shown = movie.Number("_root.nCurrentPanelID", -1) == 6;
    if (shown && movie.Bool("_root.gameplayOptions.mecoop_host") != grey) {
        for (Row const& r : kRows)
            if (r.row) GreyRow(movie, r.row, r.widget, r.check, grey);
        GreyRow(movie, "Option08", nullptr, false, grey);
        movie.Set("_root.gameplayOptions.mecoop_host", flash::Value(grey));
        Log("screens: our options page's host rows %s", grey ? "greyed: set by the host" : "given back (no session)");
    }
    if (movie.Bool("_root.mecoop_stories") != grey) {
        std::string const help = HelpText();
        for (int i : kStoryRows) {
            std::string const entry = "_root.GameplayOptionStoryStrings." + std::to_string(i), kept = "_root.mecoop_story" + std::to_string(i);
            if (grey) {
                movie.Copy(entry.c_str(), kept.c_str());
                movie.Set(entry.c_str(), flash::Value(help.c_str()));
            } else {
                movie.Copy(kept.c_str(), entry.c_str());
            }
        }
        movie.Set("_root.mecoop_stories", flash::Value(grey));
        int const selected = static_cast<int>(movie.Number("_root.nSelectedEntry.6", -1));
        if (shown)
            for (int i : kStoryRows)
                if (i == selected) {
                    flash::Value text;
                    if (movie.Get(("_root.GameplayOptionStoryStrings." + std::to_string(i)).c_str(), &text))
                        movie.Invoke("_root.SetStoryBox", nullptr, &text, 1);
                }
    }
}

}

bool Install() {
    g_class = UBioSFHandler_PCOptions::StaticClass();
    if (!g_class) Log("screens: WARNING BioSFHandler_PCOptions isn't found: player 2's options page shows the host's rows as its own");
    return g_class != nullptr;
}

void FrameStart(bool session, bool ownBack) {
    UBioSFPanel* panel = flash::FindPanel("Options");
    UBioSFHandler_PCOptions* h = Handler(panel);
    if (!h || !h->bHasCalledInit) return;
    bool const creation = h->m_nGuiMode == kGuiCharacterCreation;
    flash::Movie const movie = flash::Movie::Of(panel);
    if (!movie || !movie.Defined("_root.mode")) return;
    if (session) {
        if (!creation) RowsToProfile(movie, h, kRows, "the host's");
        if (!movie.Bool("_root.mecoop_heldHost")) movie.Set("_root.mecoop_heldHost", flash::Value(true));
    } else if (ownBack && movie.Bool("_root.mecoop_heldHost")) {
        RowsToProfile(movie, h, kRows, "our own");
        RowsToProfile(movie, h, kOwnRows, "our own");
        movie.Set("_root.mecoop_heldHost", flash::Value(false));
        Log("screens: our options page left up past the session: its gameplay values our own again");
    }
    if (!creation) Grey(movie, session);
}

}
