// Copyright © 2026 Konstantin Köppe and Dominik König (Mellow Fellows) and contributors (see CONTRIBUTORS)
// SPDX-License-Identifier: LicenseRef-MellowFellows-Noncommercial-1.0
// See LICENSE.md.
#include "specialization.hpp"

#include <cstdio>
#include <cstring>
#include <string>
#include <utility>
#include <vector>

#include "LESDK/Headers.hpp"
#include "agree.hpp"
#include "common/engine.hpp"
#include "core/base/log.hpp"
#include "core/base/objref.hpp"
#include "core/base/counters.hpp"
#include "core/ui/biosf.hpp"
#include "core/lockstep/lockstep.hpp"
#include "msgbox.hpp"
#include "pickline.hpp"
#include "screens.hpp"
#include "core/ui/wheellook.hpp"

using namespace mecoop;

namespace specialization {

namespace {

constexpr int kHandlerId = 23;
UClass* g_handlerClass = nullptr;
UClass* g_playerClass = nullptr;
UClass* g_partyClass = nullptr;
UClass* g_worldClass = nullptr;

unsigned g_lines = 0;

struct Queued {
    UBioSFPanel* panel = nullptr;
    uint8_t button = 0;
};
std::vector<Queued> g_queue;

bool g_committing = false;
int g_commitOption = -1;
ObjRef<UBioSFPanel> g_commitPanel;
ObjRef<UBioSFPanel> g_fadedPanel;
int g_testFadePress = -1;

ABioWorldInfo* World() {
    APlayerController* pc = LocalPlayerController();
    return pc && pc->WorldInfo && g_worldClass && pc->WorldInfo->IsA(g_worldClass) ? static_cast<ABioWorldInfo*>(pc->WorldInfo) : nullptr;
}

UBioAttributesEpicPawn* ShepardAttributes() {
    ABioWorldInfo* w = World();
    ABioPawn* shepard = w && w->m_playerSquad ? w->m_playerSquad->m_playerPawn : nullptr;
    return shepard && shepard->m_oBehavior ? shepard->m_oBehavior->m_PawnAttributes : nullptr;
}

struct MovieFn {
    char const* name;
    flash::FunctionBody body;
    flash::Function* function;
};

void Original(flash::Movie const& movie, flash::CallParams const& call, char const* name) {
    std::string const original = std::string("_root.mecoop_") + name;
    movie.Invoke(original.c_str(), call.result, call.args, call.count);
}

UBioSFPanel* PanelOf(flash::Movie const& movie) {
    UBioSFPanel* panel = Panel();
    return panel && flash::Movie::Of(panel).Raw() == movie.Raw() ? panel : nullptr;
}

void AcceptBody(flash::Movie const& movie, flash::CallParams const& call) {
    if (g_committing) return Original(movie, call, "guiChangeStart");
    screens::SpecShare const share = screens::SpecializationShare();
    UBioSFPanel* panel = PanelOf(movie);
    if (share == screens::SpecShare::None || !panel) return Original(movie, call, "guiChangeStart");
    char const* side = lockstep::Driven() ? "player 2" : "the host";
    if (share == screens::SpecShare::ToBe) {
        counters::Add("screens: specialization click dropped", "Accept", "before the opener");
        if (g_lines++ < 200) Log("spec: our Accept on our specialization screen before the host's opener item marked it shared: dropped");
        return;
    }
    double const selection = movie.Number("_root.guiSelection", 0);
    uint8_t const button = selection == 1 ? msgbox::kB : msgbox::kA;
    g_queue.push_back({panel, button});
    counters::Add("spec: Accept", side, "option %d", button == msgbox::kB ? 1 : 0);
    if (g_lines++ < 200) Log("spec: %s's Accept on option %d caught: a pick for the agreement (the movie's own Accept not run)", side, button == msgbox::kB ? 1 : 0);
}

void DoneBody(flash::Movie const& movie, flash::CallParams const& call) {
    UBioSFPanel* panel = PanelOf(movie);
    if (lockstep::Driven()) {
        if (screens::SpecializationShare() != screens::SpecShare::None && panel) {
            g_fadedPanel = panel;
            counters::Add("spec: player 2's fade end dropped");
            if (g_lines++ < 200) Log("spec: WARNING a fade's end (doneFadeOut) on our copy of the host's specialization screen: dropped, its 1 not sent");
            return;
        }
        return Original(movie, call, "doneFadeOut");
    }
    if (g_commitOption >= 0 && panel && g_commitPanel.Is(panel)) {
        double const was = movie.Number("_root.guiSelection", -1);
        movie.Set("_root.guiSelection", flash::Value(g_commitOption));
        int const option = std::exchange(g_commitOption, -1);
        g_commitPanel = {};
        counters::Add("spec: commit's fade end", {}, "option %d, the highlight was %g", option, was);
        if (g_lines++ < 200)
            Log("spec: our commit's fade ends: the committed option %d on the highlight (it was %g) before the movie's doneFadeOut sends the choice", option, was);
    }
    Original(movie, call, "doneFadeOut");
}

MovieFn g_fns[] = {
    {"guiChangeStart", &AcceptBody, nullptr},
    {"doneFadeOut", &DoneBody, nullptr},
};

constexpr char kParent[] = "_root.specializationMC";
constexpr int kLineDepth = 1000;
constexpr int kWho = 3;
constexpr char kWhoLetter[kWho] = {'s', 'p', 'q'};
constexpr uint32_t kRgb[kWho] = {wheellook::kShepardRgb, wheellook::PlayerRgb(1), wheellook::PlayerRgb(2)};

struct LookState {
    ObjRef<UBioSFPanel> panel;
    void* movie = nullptr;
    bool failed[2][kWho] = {};
    unsigned logged = 0;
} g_look;

std::string LineName(int option, int who) {
    char b[32];
    snprintf(b, sizeof b, "mecoopSpecLine%d%c", option, kWhoLetter[who]);
    return b;
}

unsigned RemoveLines(flash::Movie const& m) {
    unsigned removed = 0;
    for (int option = 0; option < 2 && m; ++option)
        for (int who = 0; who < kWho; ++who) removed += pickline::Remove(m, kParent, LineName(option, who)) ? 1 : 0;
    return removed;
}

bool NameSpan(flash::Movie const& m, int option, double* left, double* right, double* bottom) {
    std::string const mc = std::string(kParent) + ".textMC" + std::to_string(option), box = mc + ".textBoxMC";
    return pickline::TextSpan(m, box + ".textBox", {box, mc}, left, right, bottom);
}

}

bool Install() {
    g_handlerClass = UBioSFHandler_Specialization::StaticClass();
    g_playerClass = UBioAttributesPawnPlayer::StaticClass();
    g_partyClass = UBioAttributesPawnParty::StaticClass();
    g_worldClass = ABioWorldInfo::StaticClass();
    if (!g_handlerClass || !g_playerClass || !g_partyClass || !g_worldClass)
        return Log("spec: WARNING the specialization screen's classes not found: the host's specialization screen can't be shared"), false;
    return true;
}

void Uninstall() {
    UBioSFPanel* panel = Panel();
    flash::Movie const movie = flash::Movie::Of(panel);
    if (!movie) return;
    if (RemoveLines(movie)) Log("spec: our lines removed from the specialization screen (the module's unload)");
    if (!movie.Defined("_root.mecoop_guiChangeStart")) return;
    for (MovieFn const& f : g_fns) {
        std::string const original = std::string("_root.mecoop_") + f.name;
        movie.Copy(original.c_str(), (std::string("_root.") + f.name).c_str());
        movie.Set(original.c_str(), flash::Value());
    }
    Log("spec: the specialization movie's own functions given back");
}

void NewSession() {
    g_lines = 0, g_queue.clear(), g_commitOption = -1, g_commitPanel = {}, g_fadedPanel = {}, g_look.logged = 0;
}

UBioSFPanel* Panel() {
    UBioSFManager* m = flash::Manager();
    UBioSFPanel* found = nullptr;
    for (unsigned i = 0; m && i < m->m_lstPanels.Count(); ++i) {
        UBioSFPanel* p = m->m_lstPanels.GetData()[i];
        char const* t = p ? p->nmTag.GetName() : nullptr;
        if (t && !p->bToBeRemoved && _stricmp(t, "Specialization") == 0) found = p;
    }
    return found;
}

UBioSFHandler_Specialization* Handler() {
    UBioSFPanel* panel = Panel();
    for (unsigned i = panel ? panel->ScriptHandlers.Count() : 0; i > 0; --i)
        if (UBioSFHandler* h = panel->ScriptHandlers.GetData()[i - 1]; h && h->nHandlerID == kHandlerId && g_handlerClass && h->IsA(g_handlerClass))
            return static_cast<UBioSFHandler_Specialization*>(h);
    return nullptr;
}

bool Ready() {
    UBioSFHandler_Specialization* h = Handler();
    return h && h->m_preInitializationSucceeded && h->m_specializationArray.Count() >= 2;
}

bool CopyFaded() {
    UBioSFPanel* const panel = Panel();
    return panel && g_fadedPanel.Is(panel);
}

bool Started() {
    flash::Movie const movie = flash::Movie::Of(Panel());
    return movie && movie.Bool("_root.bSpecializationInitialized");
}

int ShepardBonus() {
    UBioAttributesEpicPawn* a = ShepardAttributes();
    return a && g_playerClass && a->IsA(g_playerClass) ? static_cast<UBioAttributesPawnPlayer*>(a)->m_SpecializationBonusID : -9;
}

int ShepardClass() {
    UBioAttributesEpicPawn* a = ShepardAttributes();
    return a && g_partyClass && a->IsA(g_partyClass) ? static_cast<UBioAttributesPawnParty*>(a)->m_ClassBase : -1;
}

uint32_t Fold() {
    UBioSFHandler_Specialization* h = Handler();
    if (!h) return 0;
    uint32_t v = 2166136261u;
    auto fold = [&](int32_t x) {
        for (int k = 0; k < 4; ++k) v = (v ^ static_cast<uint8_t>(x >> (8 * k))) * 16777619u;
    };
    fold(h->m_preInitializationSucceeded ? 1 : 0);
    fold(static_cast<int32_t>(h->m_specializationArray.Count()));
    for (unsigned i = 0; i < h->m_specializationArray.Count() && i < 4; ++i) {
        FBioSpecializationData const& d = h->m_specializationArray.GetData()[i];
        fold(d.m_bonusID), fold(d.m_replaceTalentID);
    }
    fold(ShepardClass());
    return v ? v : 1;
}

std::string Text() {
    UBioSFHandler_Specialization* h = Handler();
    if (!h) return "no specialization screen";
    std::string options;
    for (unsigned i = 0; i < h->m_specializationArray.Count() && i < 4; ++i) {
        FBioSpecializationData const& d = h->m_specializationArray.GetData()[i];
        options += (options.empty() ? "" : " and ") + std::to_string(d.m_bonusID) + "/" + std::to_string(d.m_replaceTalentID);
    }
    char b[96];
    snprintf(b, sizeof b, ", pre %d, class %d", h->m_preInitializationSucceeded ? 1 : 0, ShepardClass());
    return "options " + (options.empty() ? std::string("none") : options) + b;
}

void WrapMovie() {
    flash::Movie const movie = flash::Movie::Of(Panel());
    if (!movie || movie.Defined("_root.mecoop_guiChangeStart")) return;
    for (MovieFn const& f : g_fns)
        if (!movie.Defined((std::string("_root.") + f.name).c_str())) return;
    for (MovieFn& f : g_fns) {
        if (!f.function) f.function = new flash::Function(f.body);
        std::string const name = std::string("_root.") + f.name, original = std::string("_root.mecoop_") + f.name;
        movie.Copy(name.c_str(), original.c_str());
        flash::Value fn;
        movie.CreateFunction(&fn, f.function);
        movie.Set(name.c_str(), fn);
    }
    counters::Add("spec: movie wrapped", lockstep::Driven() ? "player 2" : "the host");
    if (g_lines++ < 200) Log("spec: the specialization movie's guiChangeStart and doneFadeOut wrapped");
}

bool HostBox(proto::AgreeBox* key, UBioSFPanel** panel, proto::AgreeBoxRule* rule) {
    if (lockstep::Driven() || !screens::SpecializationKey(key)) return false;
    UBioSFPanel* p = Panel();
    if (!p) return false;
    *panel = p, *rule = proto::AgreeBoxRule::Pick;
    return true;
}

bool ClientBox(proto::AgreeBox* key, UBioSFPanel** panel, proto::AgreeBoxRule* rule) {
    if (!lockstep::Driven() || !screens::SpecializationKey(key)) return false;
    UBioSFPanel* p = Panel();
    if (!p) return false;
    *panel = p, *rule = proto::AgreeBoxRule::Pick;
    return true;
}

void CatchPanel(UBioSFPanel*) {
    WrapMovie();
}

void Presses(UBioSFPanel* panel, std::vector<uint8_t>* out) {
    std::vector<Queued> queue;
    queue.swap(g_queue);
    for (Queued const& q : queue) {
        if (q.panel == panel) out->push_back(q.button);
        else if (g_lines++ < 200) Log("spec: an Accept made on another specialization screen (gone since) dropped");
    }
}

char const* PressSound(uint8_t) {
    return nullptr;
}

bool Commit(UBioSFPanel* panel, uint8_t button) {
    flash::Movie const movie = flash::Movie::Of(panel);
    if (!movie || !movie.Bool("_root.bSpecializationInitialized")) return false;
    int const option = button == msgbox::kB ? 1 : 0;
    double const was = movie.Number("_root.guiSelection", -1);
    movie.Set("_root.guiSelection", flash::Value(option));
    flash::Value clip;
    if (movie.Get(kParent, &clip)) movie.Invoke("_root.setTwoWaySelection", nullptr, &clip, 1);
    g_commitOption = option, g_commitPanel = panel;
    g_committing = true;
    bool const ran = movie.Invoke("_root.guiChangeStart", nullptr);
    g_committing = false;
    if (!ran) {
        g_commitOption = -1, g_commitPanel = {};
        Log("spec: WARNING our commit of option %d: the movie's guiChangeStart didn't run", option);
        return false;
    }
    counters::Add("spec: commit", {}, "option %d, the highlight was %g", option, was);
    Log("spec: our commit of option %d: its highlight (was %g) and the movie's own Accept: its fade, then its choice", option, was);
    if (int const press = std::exchange(g_testFadePress, -1); press >= 0) {
        std::string const path = std::string(kParent) + ".textMC" + std::to_string(press) + ".onPress";
        bool const pressed = movie.Invoke(path.c_str(), nullptr);
        Log("spec: test: option %d's own press in our commit's fade (a plant): %s, the highlight now %g", press, pressed ? "run" : "not run",
            movie.Number("_root.guiSelection", -1));
    }
    return true;
}

void Look(boxlook::Look const& look) {
    if (UBioSFPanel* was = g_look.panel.Held(); was && was != look.panel) RemoveLines(flash::Movie::Of(was));
    if (g_look.panel.Raw() && g_look.panel.Raw() != look.panel) g_look = {};
    if (!look.panel) return;
    flash::Movie const m = flash::Movie::Of(look.panel);
    if (!g_look.panel.Is(look.panel) || m.Raw() != g_look.movie) g_look = {}, g_look.panel = look.panel, g_look.movie = m.Raw();
    if (!m || !m.Defined(kParent)) return;
    for (int option = 0; option < 2; ++option) {
        uint8_t const mark = option ? msgbox::kB : msgbox::kA;
        bool const marked[kWho] = {look.shepard == mark, look.players[0] == mark, look.players[1] == mark};
        double left = 0, right = 0, bottom = 0;
        bool const span = (marked[0] || marked[1] || marked[2]) && NameSpan(m, option, &left, &right, &bottom);
        int slot = 0;
        for (int who = 0; who < kWho; ++who) {
            std::string const name = LineName(option, who);
            if (!marked[who] || !span || g_look.failed[option][who]) {
                pickline::Remove(m, kParent, name);
                continue;
            }
            bool made = false;
            if (!pickline::Make(m, kParent, name, kLineDepth + kWho * option + who, kRgb[who], &made)) {
                g_look.failed[option][who] = true;
                if (g_look.logged++ < 20) Log("spec: WARNING the line %s couldn't be made in the specialization movie: not tried again on this screen", name.c_str());
                continue;
            }
            if (made && g_look.logged++ < 20)
                Log("spec: %s's line under option %d made (%s.%s)", who == 2 ? "player 3" : who ? "player 2" : "Shepard's player", option, kParent, name.c_str());
            pickline::Place(m, kParent, name, left, bottom + pickline::kGap + slot * (pickline::kHeight + pickline::kGap), right - left);
            ++slot;
        }
    }
}

void Command(std::string const& arg) {
    int option = -1;
    if (arg == "test fadepress off") return g_testFadePress = -1, void(Log("spec: test: no press in our commit's fade"));
    if (sscanf(arg.c_str(), "test fadepress %d", &option) == 1 && (option == 0 || option == 1))
        return g_testFadePress = option, void(Log("spec: test: option %d's own press in our next commit's fade (a plant)", option));
    if (!arg.empty() && arg != "status") return Log("usage: spec [status] | spec test fadepress <0|1>|off");
    UBioSFPanel* panel = Panel();
    flash::Movie const movie = flash::Movie::Of(panel);
    screens::SpecShare const share = screens::SpecializationShare();
    std::string lines;
    for (int option = 0; option < 2 && movie; ++option)
        for (int who = 0; who < kWho; ++who)
            if (pickline::Shown(movie, kParent, LineName(option, who)))
                lines += (lines.empty() ? "" : ",") + std::to_string(option) + kWhoLetter[who];
    Log("spec: status side=%s panel=%d ready=%d started=%d shared=%s wraps=%d queued=%zu commit=%d sel=%g frame=%g bonus=%d lines=%s %s",
        lockstep::Driven() ? "p2" : "host", panel ? 1 : 0, Ready() ? 1 : 0, movie && movie.Bool("_root.bSpecializationInitialized") ? 1 : 0,
        share == screens::SpecShare::Shared ? "shared" : share == screens::SpecShare::ToBe ? "tobe" : "none",
        movie && movie.Defined("_root.mecoop_guiChangeStart") ? 1 : 0, g_queue.size(), g_commitOption, movie ? movie.Number("_root.guiSelection", -1) : -1,
        movie ? movie.Number("_root.specializationMC._currentframe", -1) : -1, ShepardBonus(), lines.empty() ? "-" : lines.c_str(), Text().c_str());
}

}
