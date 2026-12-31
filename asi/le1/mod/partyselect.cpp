// Copyright © 2026 Konstantin Köppe and Dominik König (Mellow Fellows) and contributors (see CONTRIBUTORS)
// SPDX-License-Identifier: LicenseRef-MellowFellows-Noncommercial-1.0
// See LICENSE.md.
#include "partyselect.hpp"

#include <windows.h>

#include <algorithm>
#include <cstdlib>
#include <cstring>
#include <string>
#include <utility>
#include <vector>

#include "LESDK/Headers.hpp"
#include "agree.hpp"
#include "common/engine.hpp"
#include "core/base/log.hpp"
#include "core/session/names.hpp"
#include "core/base/objref.hpp"
#include "core/base/reflect.hpp"
#include "core/ui/biosf.hpp"
#include "kismetbox.hpp"
#include "core/lockstep/lockstep.hpp"
#include "menusound.hpp"
#include "msgbox.hpp"
#include "net.hpp"
#include "notice.hpp"
#include "core/ui/moviedraw.hpp"
#include "core/ui/padicon.hpp"
#include "pickline.hpp"
#include "recorder_items.hpp"
#include "screens.hpp"
#include "uilock.hpp"
#include "core/ui/wheellook.hpp"
#include "text.hpp"

using namespace mecoop;
namespace R = mecoop::record;

namespace partyselect {

namespace {

UFunction* g_handleEvent = nullptr;
UFunction* g_finalize = nullptr;
UClass* g_handlerClass = nullptr;
constexpr uint8_t kAccept = 2;
constexpr int kPartyId = 13;
constexpr bool kHostMovesMark = true;

struct AgreeBoxKey {
    bool valid = false;
    proto::AgreeBox key;
};

struct Ours {
    ObjRef<UBioSFPanel> screen;
    ObjRef<UBioSFHandler_PartySelection> handler;
    ObjRef<UBioSFPanel> box;
    ObjRef<UBioSFHandler_MessageBox> boxHandler;
    uint8_t world = 0;
    uint32_t pass = 0;
    unsigned acceptFrame = 0;
    struct Toggle {
        unsigned member = 0;
        bool in = false;
    };
    std::vector<Toggle> toggles;
    bool acceptCaught = false;
    bool fHeld = false;
    bool padMark = false;
    struct Out {
        uint32_t sequence = 0;
        std::string what;
        bool companion = false;
    };
    std::vector<Out> out;
    uint8_t hostMarks[2] = {0xFF, 0xFF};
    uint8_t ownMark = 0xFF;
    AgreeBoxKey boxKey;
} g_our;
bool g_applying = false;
unsigned g_confirmed = 0;
unsigned g_frameStarts = 0;
uint32_t g_runningRequest = 0;
std::string g_lastDiffer;

struct HostSide {
    ObjRef<UBioSFPanel> screen;
    uint8_t mark[2] = {0xFF, 0xFF};
    uint8_t shownMark[2] = {0xFF, 0xFF};
    bool fHeld = false;
    AgreeBoxKey boxKey;
} g_host;

struct Look {
    flash::MovieMark movie{"_root.mecoopSquadMark"};
    struct Mark {
        int card = -1;
        bool tagMade = false, ringMade = false;
    } marks[2];
    bool hint = false;
    bool hintPad = false;
    unsigned lines = 0, warnings = 0;
} g_look;
unsigned g_lines = 0;

UBioSFHandler_PartySelection* HandlerOf(UBioSFPanel* panel) {
    if (!panel || !g_handlerClass) return nullptr;
    if (panel->m_DefaultHandler && panel->m_DefaultHandler->IsA(g_handlerClass)) return static_cast<UBioSFHandler_PartySelection*>(panel->m_DefaultHandler);
    for (unsigned i = 0; i < panel->ScriptHandlers.Count(); ++i)
        if (UBioSFHandler* h = panel->ScriptHandlers.GetData()[i]; h && h->IsA(g_handlerClass)) return static_cast<UBioSFHandler_PartySelection*>(h);
    return nullptr;
}

bool FindBox(UObject* handler, msgbox::Box* out) {
    return msgbox::Find([handler](UObject* object, char const* function) { return object == handler && strcmp(function, "FinalizeParty") == 0; }, out);
}

std::string ArgumentsText(std::vector<std::string> const& arguments) {
    std::string out;
    for (std::string const& a : arguments) out += (out.empty() ? "\"" : " \"") + a + "\"";
    return out.empty() ? "none" : out;
}

unsigned PicksOf(std::vector<std::string> const& arguments) {
    unsigned bits = 0;
    for (std::string const& a : arguments)
        for (char const* p = a.c_str(); *p;) {
            char* end = nullptr;
            long const i = strtol(p, &end, 10);
            if (end == p) break;
            if (i >= 0 && i < 32) bits |= 1u << i;
            p = *end == ',' ? end + 1 : end;
        }
    return bits;
}

unsigned Members(UBioSFHandler_PartySelection* h) {
    return h ? std::min(h->lstMemberInfo.Count(), 6u) : 0;
}

uint8_t InPartyOf(flash::Movie const& movie, unsigned members) {
    uint8_t bits = 0;
    for (unsigned i = 0; i < members && i < 6; ++i) {
        std::string const path = "_root.lstPartyInfo." + std::to_string(i) + ".7";
        if (movie.Bool(path.c_str())) bits |= static_cast<uint8_t>(1u << i);
    }
    return bits;
}

Picture PictureOf(flash::Movie const& movie) {
    Picture p;
    double const h = movie.Number("_root.nSelectedIndex", -1);
    p.highlight = h >= 0 && h < 32 ? static_cast<uint8_t>(h) : 0xFF;
    p.examine = movie.Bool("_root.bExamineOpen");
    return p;
}

std::string TagOf(UBioSFHandler_PartySelection* h, unsigned i) {
    if (!h || i >= h->lstMemberInfo.Count()) return {};
    char const* t = h->lstMemberInfo.GetData()[i].Tag.GetName();
    return t ? t : "";
}

constexpr uint32_t kPadMarkKey = 78;

int CardUnderPointer(flash::Movie const& movie);

int CardOfOurs(UBioSFPanel const* screen, flash::Movie const& movie) {
    if (!padicon::Pad(screen)) return CardUnderPointer(movie);
    int const selected = static_cast<int>(movie.Number("_root.nSelectedIndex", -1));
    return selected >= 0 && selected < 6 ? selected : -1;
}

int CardUnderPointer(flash::Movie const& movie) {
    int const hovered = static_cast<int>(movie.Number("_root.nLastHovered", -1));
    if (hovered >= 0 && hovered < 6) return hovered;
    int const selected = static_cast<int>(movie.Number("_root.nSelectedIndex", -1));
    return selected >= 0 && selected < 6 ? selected : -1;
}

bool KeyHeld(char const* name) {
    APlayerController* pc = LocalPlayerController();
    UPlayerInput* input = pc ? pc->PlayerInput : nullptr;
    for (unsigned i = 0; input && i < input->PressedKeys.Count(); ++i)
        if (char const* n = input->PressedKeys.GetData()[i].GetName(); n && _stricmp(n, name) == 0) return true;
    return false;
}

void TogglePreservingHighlight(flash::Movie const& movie, unsigned i) {
    int const before = static_cast<int>(movie.Number("_root.nSelectedIndex", -1));
    flash::Value arg(static_cast<int>(i));
    movie.Invoke("_root.PressHenchman", nullptr, &arg, 1);
    int const now = static_cast<int>(movie.Number("_root.nSelectedIndex", -1));
    if (now == before || now < 0) return;
    flash::Value off[3] = {flash::Value(now), flash::Value(false), flash::Value(false)};
    movie.Invoke("_root.UpdateCharacter", nullptr, off, 3);
    movie.Set("_root.nSelectedIndex", flash::Value(before));
    if (before >= 0) {
        flash::Value on[3] = {flash::Value(before), flash::Value(true), flash::Value(false)};
        movie.Invoke("_root.UpdateCharacter", nullptr, on, 3);
    }
    flash::Value examining(false);
    movie.Invoke("_root.UpdateLegend", nullptr, &examining, 1);
}

void MarksShown(UBioSFHandler_PartySelection* h, flash::Movie const& movie, uint8_t out[2]) {
    out[0] = out[1] = 0xFF;
    if (!h || !movie) return;
    unsigned const members = Members(h);
    uint8_t free = InPartyOf(movie, members);
    int order[net::kPlayerSlots];
    int const players = net::SlotsByJoinOrder(order);
    for (int i = 0; i < players; ++i) {
        int const slot = order[i];
        if (!net::PlayerInOurWorld(slot) || !net::PartnerTakesCompanion(slot)) continue;
        uint8_t const explicitMark = g_host.mark[slot - 1];
        uint8_t mark = 0xFF;
        if (explicitMark < members && ((free >> explicitMark) & 1)) mark = explicitMark;
        std::string const character = net::PartnerCharacter(slot);
        for (unsigned m = 0; mark == 0xFF && m < members && !character.empty(); ++m)
            if (((free >> m) & 1) && TagOf(h, m) == character) mark = static_cast<uint8_t>(m);
        for (unsigned m = 0; mark == 0xFF && m < members; ++m)
            if ((free >> m) & 1) mark = static_cast<uint8_t>(m);
        out[slot - 1] = mark;
        if (mark != 0xFF) free = static_cast<uint8_t>(free & ~(1u << mark));
    }
}

int FirstMarkSlot() {
    int order[net::kPlayerSlots];
    int const players = net::SlotsByJoinOrder(order);
    for (int i = 0; i < players; ++i)
        if (net::PlayerInOurWorld(order[i]) && net::PartnerTakesCompanion(order[i])) return order[i];
    return 0;
}

constexpr char const* kTags[2] = {"mecoopP2Tag", "mecoopP3Tag"};
constexpr char const* kRings[2] = {"mecoopP2Ring", "mecoopP3Ring"};
constexpr char kHintName[] = "mecoopP2Hint";
constexpr char kHint[] = "_root.mecoopP2Hint";
constexpr int kTagDepths[2] = {1000, 1001};
constexpr int kRingDepths[2] = {-16382, -16381};
constexpr int kHintDepth = 1000;
constexpr double kTagFont = 12, kTagSpacing = 1.5, kTagPadX = 8, kTagPadY = 1, kTagGap = 3;
constexpr double kHintY = 676, kKey = 20, kKeyGap = 9, kHintFont = 13, kKeyFont = 11;
char const kTagFace[] = "$AeroLight";

std::string CardPath(int card) {
    return "_root.CharSelect0" + std::to_string(card + 1);
}

bool MakeTag(flash::Movie const& m, std::string const& card, int slot) {
    char const* const kTag = kTags[slot - 1];
    uint32_t const rgb = wheellook::PlayerRgb(slot);
    std::string const tag = card + "." + kTag;
    if (m.Defined(tag.c_str())) return true;
    double left = 0, right = 0, bottom = 0;
    double const scale = m.Number((card + "._xscale").c_str(), 0) / 100;
    if (scale <= 0 || !pickline::TextSpan(m, card + ".Text", {}, &left, &right, &bottom)) return false;
    double const top = bottom - m.Number((card + ".Text.textHeight").c_str()) * m.Number((card + ".Text._yscale").c_str(), 100) / 100;
    double const u = 1 / scale;
    std::wstring const name = names::Caps(net::SlotName(slot));
    char html[96];
    snprintf(html, sizeof html, "<font face='%s' size='%.0f' color='#%06X' letterspacing='%.1f'>", kTagFace, kTagFont * u, rgb,
             kTagSpacing * u);
    flash::Value args[2] = {flash::Value(kTag), flash::Value(kTagDepths[slot - 1])};
    m.Invoke((card + ".createEmptyMovieClip").c_str(), nullptr, args, 2);
    if (!m.Defined(tag.c_str())) return false;
    double w = 0, h = 0;
    moviedraw::TextIn(m, tag, "t", 1, html + moviedraw::Html(name) + "</font>", &w, &h);
    double const boxW = w + 2 * kTagPadX * u, boxH = h + 2 * kTagPadY * u;
    moviedraw::Rect(m, tag, 0, 0, boxW, boxH, u, rgb, 55, 0x06140C, 60);
    m.Set((tag + ".t._x").c_str(), flash::Value(kTagPadX * u - 2)), m.Set((tag + ".t._y").c_str(), flash::Value(kTagPadY * u - 2));
    m.Set((tag + "._x").c_str(), flash::Value((left + right) / 2 - boxW / 2));
    m.Set((tag + "._y").c_str(), flash::Value(top - kTagGap * u - boxH));
    moviedraw::NoHit(m, tag);
    return true;
}

bool MakeRing(flash::Movie const& m, std::string const& card, int slot) {
    char const* const kRing = kRings[slot - 1];
    std::string const ring = card + "." + kRing, original = card + ".Ring";
    if (m.Defined(ring.c_str())) return true;
    if (!m.Defined(original.c_str())) return false;
    flash::Value args[2] = {flash::Value(kRing), flash::Value(kRingDepths[slot - 1])};
    m.Invoke((original + ".duplicateMovieClip").c_str(), nullptr, args, 2);
    if (!m.Defined(ring.c_str())) return false;
    for (char const* p : {"._x", "._y", "._xscale", "._yscale", "._rotation"}) m.Set((ring + p).c_str(), flash::Value(m.Number((original + p).c_str(), 0)));
    flash::Value selected("Selected");
    m.Invoke((ring + ".gotoAndStop").c_str(), nullptr, &selected, 1);
    m.Invoke((ring + ".RingHilight.gotoAndStop").c_str(), nullptr, &selected, 1);
    m.Set((ring + ".Arrows._visible").c_str(), flash::Value(false));
    flash::Value target, color;
    if (m.Get(ring.c_str(), &target) && !target.IsUndefined()) {
        m.CreateObject(&color, "Color", &target, 1);
        if (!color.IsUndefined() && m.Set("_root.mecoopP2RingColor", color)) {
            flash::Value tint(static_cast<double>(wheellook::PlayerRgb(slot)));
            m.Invoke("_root.mecoopP2RingColor.setRGB", nullptr, &tint, 1);
            m.Set("_root.mecoopP2RingColor", flash::Value());
        }
    }
    moviedraw::NoHit(m, ring);
    return true;
}

bool MakeHint(flash::Movie const& m, bool pad) {
    if (m.Defined(kHint) && pad == g_look.hintPad) return true;
    if (m.Defined(kHint)) m.Invoke((std::string(kHint) + ".removeMovieClip").c_str(), nullptr);
    g_look.hintPad = pad;
    flash::Value args[2] = {flash::Value(kHintName), flash::Value(kHintDepth)};
    m.Invoke("_root.createEmptyMovieClip", nullptr, args, 2);
    if (!m.Defined(kHint)) return false;
    std::string const hint = kHint;
    m.Set((hint + "._visible").c_str(), flash::Value(false));
    char html[128];
    double kw = 0, kh = 0, w = 0, h = 0;
    if (pad) {
        moviedraw::TextIn(m, hint, "k", 2, padicon::Html(padicon::Button::RB, kKey), &kw, &kh);
    } else {
        snprintf(html, sizeof html, "<font face='$AeroLight' size='%.0f' color='#EAF7FC'>F</font>", kKeyFont);
        moviedraw::TextIn(m, hint, "k", 2, html, &kw, &kh);
    }
    snprintf(html, sizeof html, "<font face='$AeroLight' size='%.0f' color='#CFE8F2'>", kHintFont);
    moviedraw::TextIn(m, hint, "t", 3, std::string(html) + moviedraw::Html(text::W(text::GameId::ChooseSquadMember)) + "</font>", &w, &h);
    if (!pad) moviedraw::Rect(m, hint, 0, 0, kKey, kKey, 1, 0x6FB8DC, 100, 0x143C55, 85);
    m.Set((hint + ".k._x").c_str(), flash::Value((kKey - kw) / 2 - 2)), m.Set((hint + ".k._y").c_str(), flash::Value((kKey - kh) / 2 - 2));
    m.Set((hint + ".t._x").c_str(), flash::Value(kKey + kKeyGap - 2)), m.Set((hint + ".t._y").c_str(), flash::Value((kKey - h) / 2 - 2));
    m.Set((hint + "._x").c_str(), flash::Value(640 - (kKey + kKeyGap + w) / 2));
    m.Set((hint + "._y").c_str(), flash::Value(kHintY - kKey / 2));
    moviedraw::NoHit(m, hint);
    return true;
}

bool RemoveFrom(flash::Movie const& m, int card, int slot = 0) {
    bool was = false;
    for (int i = 0; i < 4; ++i) {
        if (slot && i % 2 != slot - 1) continue;
        char const* const name = i < 2 ? kTags[i] : kRings[i - 2];
        std::string const path = CardPath(card) + "." + name;
        if (!m.Defined(path.c_str())) continue;
        flash::Value at, depth;
        if (m.Invoke((path + ".getDepth").c_str(), &at) && at.AsNumber(0) < 0 && m.Invoke((CardPath(card) + ".getNextHighestDepth").c_str(), &depth))
            m.Invoke((path + ".swapDepths").c_str(), nullptr, &depth, 1);
        m.Invoke((path + ".removeMovieClip").c_str(), nullptr);
        if (m.Defined(path.c_str())) {
            if (g_look.warnings++ < 20) Log("partyselect: WARNING our %s on card %d couldn't be removed", name, card);
            continue;
        }
        was = true;
    }
    return was;
}

void RemoveLook(flash::Movie const& m) {
    for (int i = 0; i < 6; ++i) RemoveFrom(m, i);
    if (m.Defined(kHint)) m.Invoke((std::string(kHint) + ".removeMovieClip").c_str(), nullptr);
}

void ShowLook(UBioSFPanel* panel, uint8_t const marks[2], bool hint, bool pad = false) {
    flash::Movie const m = flash::Movie::Of(panel);
    if (!m) return g_look.movie.Forget();
    if (!g_look.movie.On(m)) {
        g_look = {};
        if (!g_look.movie.Put(m)) return;
        g_look.marks[0].card = g_look.marks[1].card = -2;
        g_look.hint = m.Defined(kHint) && m.Bool((std::string(kHint) + "._visible").c_str());
    }
    uint8_t const picked = InPartyOf(m, 6);
    for (int slot = 1; slot <= 2; ++slot) {
        Look::Mark& look = g_look.marks[slot - 1];
        uint8_t const mark = marks[slot - 1];
        char const* const whose = slot == 2 ? "player 3's" : "player 2's";
        int const card = mark < 6 && ((picked >> mark) & 1) && !(slot == 2 && marks[0] == mark) ? mark : -1;
        bool const same = card >= 0 && card == look.card;
        bool const tagGone = same && !m.Defined((CardPath(card) + "." + kTags[slot - 1]).c_str());
        bool const ringGone = same && !m.Defined((CardPath(card) + "." + kRings[slot - 1]).c_str());
        if (card == look.card && !tagGone && !ringGone) continue;
        bool const tagLost = tagGone && look.tagMade, ringLost = ringGone && look.ringMade;
        if ((tagLost || ringLost) && g_look.lines++ < 20)
            Log("partyselect: %s %s on card %d went with the card's step: made again", whose, tagLost && ringLost ? "tag and ring" : tagLost ? "tag" : "ring",
                card);
        if (card != look.card)
            for (int i = 0; i < 6; ++i)
                if (i != card && RemoveFrom(m, i, slot) && g_look.lines++ < 40) Log("partyselect: %s tag and ring off card %d", whose, i);
        look.tagMade = look.ringMade = false;
        if (card >= 0) {
            std::string const path = CardPath(card);
            look.tagMade = MakeTag(m, path, slot), look.ringMade = MakeRing(m, path, slot);
            if (!look.tagMade && g_look.warnings++ < 20) Log("partyselect: WARNING %s tag on card %d couldn't be made", whose, card);
            if (!look.ringMade && g_look.warnings++ < 20) Log("partyselect: WARNING %s ring on card %d couldn't be made", whose, card);
            if (look.tagMade && look.ringMade && card != look.card && g_look.lines++ < 40) Log("partyselect: %s tag and ring on card %d shown", whose, card);
        }
        look.card = card;
    }
    if (hint != g_look.hint || (hint && pad != g_look.hintPad)) {
        bool const made = !hint || MakeHint(m, pad);
        if (!made && g_look.warnings++ < 20) Log("partyselect: WARNING the F hint couldn't be made");
        if (m.Defined(kHint)) m.Set((std::string(kHint) + "._visible").c_str(), flash::Value(hint));
        if (made && g_look.lines++ < 200) Log("partyselect: the F hint %s (%s)", hint ? "shown" : "hidden", pad ? "the pad's right bumper" : "the keyboard's F");
        g_look.hint = made && hint;
    }
}

void ForgetLook() {
    if (!g_look.movie.Raw()) return;
    UBioSFPanel* screen = Screen();
    if (flash::Movie const m = flash::Movie::Of(screen); g_look.movie.On(m)) {
        RemoveLook(m), g_look.movie.Wipe(m);
        Log("partyselect: the players' tags, rings and hint out of the squad screen (no longer ours to show)");
    }
    g_look = {};
}

flash::Function* g_selectFn = nullptr;

void RecordPicks(uint8_t picks) {
    R::ScreenCommand c;
    c.screen = R::Screen::PartySelect, c.command = R::kPartyPicks;
    c.arguments = {std::to_string(picks), std::to_string(g_runningRequest)};
    rec::ItemPlace const place = rec::OnScreenCommand(c);
    if (g_lines++ < 200)
        Log("partyselect: our picks 0x%02x on the squad screen: %s%s", picks, place.recorded ? "an item" : "not recorded (the recorder's gates)",
            g_runningRequest ? (" (player " + std::to_string(net::RequestSlot() + 1) + "'s request, run by us)").c_str() : "");
}

void SelectBody(flash::Movie const& movie, flash::CallParams const& call) {
    UBioSFPanel* screen = Screen();
    UBioSFHandler_PartySelection* h = HandlerOf(screen);
    bool const ours = screen && flash::Movie::Of(screen).Raw() == movie.Raw();
    if (lockstep::Driven()) {
        UBioSFPanel* copy = g_our.screen.Held();
        int const i = static_cast<int>(movie.Number("_root.nSelectedIndex", -1));
        if (!g_applying && ours && copy == screen && uilock::IsShared(copy) && i >= 0 && i < static_cast<int>(Members(h))) {
            bool const in = (InPartyOf(movie, Members(h)) >> i) & 1;
            g_our.toggles.push_back({static_cast<unsigned>(i), !in});
            return;
        }
        movie.Invoke("_root.mecoop_SelectSquadMember", call.result, call.args, call.count);
        return;
    }
    unsigned const members = Members(h);
    uint8_t const before = ours ? InPartyOf(movie, members) : 0;
    movie.Invoke("_root.mecoop_SelectSquadMember", call.result, call.args, call.count);
    uint32_t pass = 0;
    if (!ours || !kismetbox::HostNotedScreen(&pass) || !MovieStarted(screen)) return;
    if (uint8_t const after = InPartyOf(movie, members); after != before) RecordPicks(after);
}

std::string ManagerPress(flash::Movie const& movie) {
    int const id = movie.Defined("_root.SELECT_TEAMMATE") ? static_cast<int>(movie.Number("_root.SELECT_TEAMMATE", -1)) : -1;
    return id < 0 ? std::string() : "_root.buttonManager.aElements." + std::to_string(id) + ".pressFunction";
}

void WrapMovie(UBioSFPanel* screen) {
    flash::Movie const movie = flash::Movie::Of(screen);
    if (!movie || !movie.Defined("_root.SelectSquadMember") || movie.Defined("_root.mecoop_SelectSquadMember")) return;
    if (!g_selectFn) g_selectFn = new flash::Function(&SelectBody);
    movie.Copy("_root.SelectSquadMember", "_root.mecoop_SelectSquadMember");
    flash::Value fn;
    movie.CreateFunction(&fn, g_selectFn);
    movie.Set("_root.SelectSquadMember", fn);
    std::string const press = ManagerPress(movie);
    if (!press.empty() && movie.Defined(press.c_str())) movie.Set(press.c_str(), fn);
    if (g_lines++ < 200) Log("partyselect: the squad screen movie's SelectSquadMember wrapped (its button manager's item %s)", press.empty() ? "not found" : "too");
}

void UnwrapMovie(UBioSFPanel* screen) {
    flash::Movie const movie = flash::Movie::Of(screen);
    if (!movie || !movie.Defined("_root.mecoop_SelectSquadMember")) return;
    movie.Copy("_root.mecoop_SelectSquadMember", "_root.SelectSquadMember");
    if (std::string const press = ManagerPress(movie); !press.empty() && movie.Defined(press.c_str())) movie.Copy("_root.mecoop_SelectSquadMember", press.c_str());
    movie.Set("_root.mecoop_SelectSquadMember", flash::Value());
    RemoveLook(movie);
    g_look.movie.Wipe(movie), g_look.movie.Forget();
}

uint8_t ApplyPicks(flash::Movie const& movie, unsigned picks, unsigned members) {
    int const highlight = static_cast<int>(movie.Number("_root.nSelectedIndex", -1));
    for (int pass = 0; pass < 2; ++pass)
        for (unsigned i = 0; i < members && i < 6; ++i) {
            bool const in = (InPartyOf(movie, members) >> i) & 1, want = (picks >> i) & 1;
            if (in == want || (pass == 0) != in) continue;
            movie.Set("_root.nSelectedIndex", flash::Value(static_cast<int>(i)));
            movie.Invoke("_root.SelectSquadMember", nullptr);
        }
    movie.Set("_root.nSelectedIndex", flash::Value(highlight));
    flash::Value examining(movie.Bool("_root.bExamineOpen"));
    movie.Invoke("_root.UpdateLegend", nullptr, &examining, 1);
    return InPartyOf(movie, members);
}

void HostFrame() {
    uint32_t pass = 0;
    UBioSFPanel* screen = Screen();
    UBioSFHandler_PartySelection* h = HandlerOf(screen);
    if (!screen || !h || !kismetbox::HostNotedScreen(&pass) || !MovieStarted(screen)) {
        if (g_host.screen.Kept()) g_host = {};
        ForgetLook();
        return;
    }
    if (!g_host.screen.Is(screen)) g_host = {}, g_host.screen = screen;
    WrapMovie(screen);
    flash::Movie const movie = flash::Movie::Of(screen);
    unsigned const members = Members(h);
    uint8_t const picks = InPartyOf(movie, members);
    bool const boxUp = FindBox(h, nullptr);
    for (int slot = 1; slot <= net::kPlayerSlots; ++slot)
        if (uint8_t& mark = g_host.mark[slot - 1]; mark != 0xFF && !((picks >> mark) & 1)) {
            Log("partyselect: %s mark on member %u goes: it left the squad", slot == 2 ? "player 3's" : "player 2's", mark);
            mark = 0xFF;
        }
    int const first = FirstMarkSlot();
    bool const f = KeyHeld("F");
    if (f && !std::exchange(g_host.fHeld, true) && first) {
        int const card = CardUnderPointer(movie);
        if (!kHostMovesMark) Log("partyselect: our F: player %d's mark is its own to move (not the host's to move)", first + 1);
        else if (boxUp) Log("partyselect: our F while the squad's confirm box is up: ignored");
        else if (card < 0 || !((picks >> card) & 1)) Log("partyselect: our F over card %d, not a picked member: ignored", card);
        else {
            g_host.mark[first - 1] = static_cast<uint8_t>(card);
            Log("partyselect: our F over card %d: %s plays member %d (%s) when the squad is confirmed", card, first == 2 ? "Player 3" : "Player 2", card,
                TagOf(h, card).c_str());
        }
    }
    g_host.fHeld = f;
    MarksShown(h, movie, g_host.shownMark);
    ShowLook(screen, g_host.shownMark, false);
}

std::string CallsText(std::vector<proto::ScreenCall> const& calls) {
    std::string out;
    for (proto::ScreenCall const& c : calls)
        out += std::string(out.empty() ? "" : ", ") + R::MenuCallName(c.call) + "(" + std::to_string(c.command) +
               (c.arguments.empty() ? "" : ", " + ArgumentsText(c.arguments)) + ")";
    return out.empty() ? "none" : out;
}

void ClientClicks() {
    UBioSFPanel* screen = g_our.screen.Held();
    UBioSFHandler_PartySelection* h = g_our.handler.Held();
    bool pressed = false;
    for (uilock::Kept const& k : uilock::ResolveHeld(screen))
        if (k.element.empty() && k.key == kPadMarkKey && !k.repeat) pressed = true;
    g_our.padMark = pressed && screen && h && MovieStarted(screen);
    if (!screen || !h || !MovieStarted(screen)) return;
    flash::Movie const movie = flash::Movie::Of(screen);
    uint8_t const now = InPartyOf(movie, Members(h));
    std::vector<proto::ScreenCall> calls;
    for (Ours::Toggle const& t : std::exchange(g_our.toggles, {})) {
        if (calls.size() >= proto::kMaxScreenCalls) {
            Log("partyselect: WARNING more than %zu toggles of ours in one frame: the rest dropped (never run here: nothing to put back)", proto::kMaxScreenCalls);
            break;
        }
        calls.push_back({R::MenuCall::PartyMember, static_cast<uint8_t>(t.in ? 1 : 0), {std::to_string(t.member)}});
    }
    bool companion = false;
    bool const f = KeyHeld("F");
    bool const padMark = std::exchange(g_our.padMark, false) && padicon::Pad(screen);
    if ((f && !std::exchange(g_our.fHeld, true)) || padMark) {
        int const card = CardOfOurs(screen, movie);
        if (!net::PartnerTakesCompanion(net::kFirstPlayer)) Log("partyselect: our F: we joined asking for no companion, so there's none to mark");
        else if (g_our.box.Held()) Log("partyselect: our F while the squad's confirm box is up: ignored");
        else if (card < 0 || !((now >> card) & 1)) Log("partyselect: our F over card %d, not a picked member: ignored", card);
        else calls.push_back({R::MenuCall::PartyCompanion, 0, {std::to_string(card)}}), g_our.ownMark = static_cast<uint8_t>(card), companion = true;
    }
    g_our.fHeld = f;
    if (std::exchange(g_our.acceptCaught, false)) {
        if (g_our.box.Held()) Log("partyselect: our accept dropped: the host's confirm box came first");
        else calls.push_back({R::MenuCall::PartyAccept, kAccept, {}});
    }
    if (calls.empty()) return;
    proto::ScreenRequest r;
    r.screen = R::Screen::PartySelect, r.kismetWorld = g_our.world, r.pass = g_our.pass, r.calls = std::move(calls);
    std::string const what = CallsText(r.calls);
    uint32_t const sequence = screens::SendRequest(r);
    g_our.out.push_back({sequence, what, companion});
    Log("partyselect: our click on our shared squad screen (%s), picks 0x%02x: request %u to the host", what.c_str(), now, sequence);
}

}

bool Install() {
    UObject* h = EngineFindObject("SFXGame.BioSFHandler_PartySelection.HandleEvent");
    UObject* f = EngineFindObject("SFXGame.BioSFHandler_PartySelection.FinalizeParty");
    if (!h || !h->IsA(UFunction::StaticClass()) || !f || !f->IsA(UFunction::StaticClass()))
        return Log("partyselect: WARNING the squad screen's functions not found (HandleEvent %d, FinalizeParty %d): its accept and answer can't be "
                   "recorded",
                   h != nullptr, f != nullptr),
               false;
    g_handleEvent = static_cast<UFunction*>(h), g_finalize = static_cast<UFunction*>(f);
    g_handlerClass = UBioSFHandler_PartySelection::StaticClass();
    return g_handlerClass != nullptr;
}

void Uninstall() {
    UnwrapMovie(Screen());
}

UBioSFPanel* Screen() {
    return flash::FindPanel("PartySelect");
}

bool MovieStarted(UBioSFPanel* screen) {
    UBioSFHandler_PartySelection* h = HandlerOf(screen);
    flash::Movie const movie = flash::Movie::Of(screen);
    if (!h || !movie || !h->lstMemberInfo.Count()) return false;
    return movie.Number("_root.lstPartyInfo.length", -1) == static_cast<double>(h->lstMemberInfo.Count());
}

void OnProcessEvent(UObject* self, UFunction* function, void* parms) {
    if (!function || (function != g_handleEvent && function != g_finalize) || !self || !parms) return;
    if (function == g_handleEvent && static_cast<UBioSFHandler_PartySelection_execHandleEvent_Parms const*>(parms)->nCommand != kAccept)
        return;
    if (g_applying) return;
    uint32_t pass = 0;
    bool const noted = kismetbox::HostNotedScreen(&pass) && HandlerOf(Screen()) == self;
    if (lockstep::Driven()) {
        Log("partyselect: WARNING our own %s on the squad screen (%s), not the host's: a command of player %d's own",
            function == g_handleEvent ? "accept" : "answer to its confirm box", FullName(self).c_str(), net::OwnSlot() + 1);
        net::Diverged("a player's own command on the squad screen");
        return;
    }
    uint32_t world = 0, at = 0;
    bool inPass = false;
    if (!rec::Position(&world, &at, &inPass)) return;
    if (!noted) {
        Log("partyselect: WARNING the host's %s on a squad screen that isn't its pass's paused unit (%s): not recorded, our own divergence",
            function == g_handleEvent ? "accept" : "answer", FullName(self).c_str());
        net::DivergedHere("the host's squad screen isn't its pass's paused unit");
        return;
    }
    if (function == g_handleEvent) {
        auto const* p = static_cast<UBioSFHandler_PartySelection_execHandleEvent_Parms const*>(parms);
        R::ScreenCommand c;
        c.screen = R::Screen::PartySelect, c.command = p->nCommand;
        for (unsigned i = 0; i < p->lstArguments.Count() && i < R::kMaxScreenArguments; ++i) {
            FString const& a = p->lstArguments.GetData()[i];
            std::string text = ToUtf8(std::wstring_view(*a, a.Length()));
            if (text.size() > R::kMaxScreenArgument) text.resize(R::kMaxScreenArgument);
            c.arguments.push_back(std::move(text));
        }
        rec::ItemPlace const place = rec::OnScreenCommand(c);
        g_host.boxKey = {};
        if (place.recorded) g_host.boxKey = {true, {proto::AgreeBoxKind::PartyConfirm, static_cast<uint8_t>(place.world), place.gap, place.index}};
        return;
    }
    auto const* p = static_cast<UBioSFHandler_PartySelection_execFinalizeParty_Parms const*>(parms);
    R::UiClose answer;
    answer.kind = R::UiCloseKind::PartyConfirm;
    answer.command = p->bYPressed ? msgbox::kY : p->bAPressed ? msgbox::kA : msgbox::kB;
    answer.context = p->nContext;
    if (g_host.boxKey.valid) agree::OnHostBoxAnswer(g_host.boxKey.key, p->bAPressed != 0);
    for (int slot = 1; slot <= net::kPlayerSlots && p->bAPressed; ++slot) {
        int const mark = g_host.shownMark[slot - 1];
        if (mark == 0xFF) continue;
        auto* h = static_cast<UBioSFHandler_PartySelection*>(self);
        if (mark == h->m_nPartyMember1 || mark == h->m_nPartyMember2) {
            net::ChooseCompanion(slot, TagOf(h, static_cast<unsigned>(mark)), g_host.mark[slot - 1] == mark);
        } else {
            Log("partyselect: WARNING our confirm's mark of slot %d on member %d isn't one of the members it confirms (%d and %d): no choice carried", slot,
                mark, h->m_nPartyMember1, h->m_nPartyMember2);
            net::DivergedHere("the host's squad screen mark isn't one of the members its confirm confirms");
        }
    }
    g_host.boxKey = {};
    rec::OnBoxClose(answer, nullptr, pass);
}

void ForgetOurs(char const* why) {
    if (!g_our.boxKey.valid) return;
    Log("partyselect: our confirm box's ready check forgotten without the host's answer (%s)", why);
    agree::BoxMissing(g_our.boxKey.key, why);
    g_our.boxKey = {};
}

void Mark(UBioSFPanel* screen, uint8_t world, uint32_t pass) {
    ForgetOurs("a new squad screen of ours");
    g_our = {};
    g_lines = 0;
    g_our.screen = screen, g_our.handler = HandlerOf(screen), g_our.world = world, g_our.pass = pass;
    uilock::MarkShared(screen, uilock::Catch{{}, {kPadMarkKey}});
    Log("partyselect: our squad screen from pass %u marked shared (world %u; its movie %s): our clicks go to the host as requests, the host's "
        "accept and answer move it",
        pass, world, MovieStarted(screen) ? "started" : "not started yet");
}

bool Marked() {
    UBioSFPanel* s = g_our.screen.Held();
    return lockstep::Driven() && s && uilock::IsMarked(s);
}

void FrameStart() {
    ++g_frameStarts;
    if (!lockstep::Driven()) {
        g_our = {};
        HostFrame();
        return;
    }
    g_host = {};
    if (g_our.boxKey.valid && !uilock::IsShared(g_our.box.Held())) {
        uilock::End end{};
        if (!uilock::TakeEnd(g_our.box.Raw(), &end)) {
            Log("partyselect: WARNING our confirm box's mark ended with no end kept (a read our frame starts missed): our box reset");
        } else if (end == uilock::End::Unowned) {
            Log("partyselect: WARNING our confirm box went with no decision of the host's (%s): a divergence", msgbox::BoxesText().c_str());
            agree::BoxMissing(g_our.boxKey.key, "our confirm box went with no decision of the host's");
            net::Diverged("a player's squad screen confirm box went with no decision of the host's");
        } else {
            Log("partyselect: our confirm box went: %s", uilock::EndName(end));
        }
        g_our.boxKey = {}, g_our.box = {}, g_our.boxHandler = {};
    }
    if (g_our.screen.Kept() && !Marked()) {
        uint32_t const pass = g_our.pass;
        uilock::End end{};
        bool const ended = uilock::TakeEnd(g_our.screen.Raw(), &end);
        bool const load = ended && end == uilock::End::Load;
        if (!load) ForgetOurs("our squad screen went with its confirm box up");
        ForgetLook();
        g_our = {};
        if (!ended) return Log("partyselect: WARNING our squad screen from pass %u: its mark ended with no end kept (a read our frame starts missed)", pass);
        if (end != uilock::End::Unowned) return Log("partyselect: our squad screen from pass %u went: %s", pass, uilock::EndName(end));
        Log("partyselect: WARNING our squad screen from pass %u closed without the host's close (%s)", pass, uilock::EndName(end));
        net::Diverged("our squad screen closed without the host's close");
        return;
    }
    if (!Marked()) return ForgetLook();
    WrapMovie(g_our.screen.Held());
    ClientClicks();
    UBioSFPanel* screen = g_our.screen.Held();
    bool const takes = net::PartnerTakesCompanion(net::kFirstPlayer);
    bool hint = false;
    if (takes && MovieStarted(screen) && !g_our.box.Held()) {
        flash::Movie const movie = flash::Movie::Of(screen);
        int const card = CardOfOurs(screen, movie);
        hint = card >= 0 && !movie.Bool("_root.bExamineOpen") && ((InPartyOf(movie, Members(g_our.handler.Held())) >> card) & 1);
    }
    uint8_t marks[2] = {g_our.hostMarks[0], g_our.hostMarks[1]};
    if (int const own = net::OwnSlot(); own >= 1 && own <= 2 && takes && g_our.ownMark != 0xFF) marks[own - 1] = g_our.ownMark;
    ShowLook(screen, marks, hint, padicon::Pad(screen));
}

std::string HoldFor(R::ScreenCommand const& command) {
    if (command.screen != R::Screen::PartySelect || !Marked()) return {};
    if (!MovieStarted(g_our.screen.Held())) return "our squad screen's movie hasn't run its start yet";
    return {};
}

void OnHostCommand(R::ScreenCommand const& command, uint8_t world, uint32_t gap, uint32_t item) {
    UBioSFPanel* screen = g_our.screen.Held();
    UBioSFHandler_PartySelection* h = g_our.handler.Held();
    proto::AgreeBox const key{proto::AgreeBoxKind::PartyConfirm, world, gap, item};
    char const* why = nullptr;
    if (!Marked() || !screen || !h) why = "the host's squad screen moved, and ours isn't followed";
    else if (command.command != kAccept && command.command != R::kPartyPicks) why = "the host's squad screen command isn't its accept or its picks";
    else if (!MovieStarted(screen)) why = "the host's accept came before our squad screen's movie started";
    if (why) {
        Log("partyselect: WARNING the host's command %u (%s) at gap %u: %s (ours %s)", command.command, ArgumentsText(command.arguments).c_str(), gap, why,
            screen ? (Marked() ? "marked" : "up, not marked") : "not up");
        if (command.command == kAccept) agree::BoxMissing(key, why);
        return net::Diverged(why);
    }
    flash::Movie const movie = flash::Movie::Of(screen);
    unsigned const members = Members(h);
    if (command.command == R::kPartyPicks) {
        unsigned const picks = command.arguments.empty() ? 0 : static_cast<unsigned>(strtoul(command.arguments[0].c_str(), nullptr, 10));
        uint32_t const answers = command.arguments.size() > 1 ? static_cast<uint32_t>(strtoul(command.arguments[1].c_str(), nullptr, 10)) : 0;
        uint8_t const was = InPartyOf(movie, members);
        g_applying = true;
        uint8_t const now = ApplyPicks(movie, picks, members);
        g_applying = false;
        if (g_lines++ < 200)
            Log("partyselect: the host's picks 0x%02x at gap %u on ours: 0x%02x -> 0x%02x%s", picks, gap, was, now, answers ? " (our request's answer)" : "");
        if (now != picks) {
            Log("partyselect: WARNING the host's picks 0x%02x at gap %u: our movie's own rule left 0x%02x", picks, gap, now);
            net::Diverged("our squad screen's picks aren't the host's after its picks item");
        }
        return;
    }
    if (uint8_t const ours = InPartyOf(movie, members); ours != PicksOf(command.arguments)) {
        Log("partyselect: WARNING the host's accept (%s) at gap %u: our picks 0x%02x aren't its", ArgumentsText(command.arguments).c_str(), gap, ours);
        agree::BoxMissing(key, "our squad screen's picks aren't the host's accept's");
        return net::Diverged("our squad screen's picks aren't the host's accept's");
    }
    if (movie.Bool("_root.bExamineOpen")) movie.Invoke("_root.PressCloseExamine", nullptr);
    UBioSFHandler_PartySelection_execHandleEvent_Parms parms{};
    parms.nCommand = command.command;
    for (std::string const& a : command.arguments) parms.lstArguments.Add(FString(FromUtf8(a).c_str()));
    g_applying = true;
    CallFunction(h, L"HandleEvent", &parms, true);
    g_applying = false;
    msgbox::Box box;
    if (!FindBox(h, &box)) {
        Log("partyselect: WARNING the host's accept (%s) at gap %u opened no confirm box here (%s)", ArgumentsText(command.arguments).c_str(), gap,
            msgbox::BoxesText().c_str());
        agree::BoxMissing(key, "our run of the host's accept opened no confirm box here");
        return net::Diverged("our squad screen's accept opened no confirm box");
    }
    uilock::MarkShared(box.panel, agree::BoxCatch());
    g_our.box = box.panel, g_our.boxHandler = box.handler, g_our.acceptFrame = g_frameStarts, g_our.boxKey = {true, key};
    Log("partyselect: the host's accept (%s) at gap %u: ours too (members %d and %d), our confirm box up and shared for the ready check (its key %u/%u/%u)",
        ArgumentsText(command.arguments).c_str(), gap, h->m_nPartyMember1, h->m_nPartyMember2, world, gap, item);
}

unsigned Confirmed() {
    return g_confirmed;
}

bool OnHostAnswer(R::UiClose const& answer, uint32_t gap) {
    UBioSFPanel* box = g_our.box.Held();
    UBioSFHandler_MessageBox* bh = g_our.boxHandler.Held();
    UObject* object = nullptr;
    char const* function = nullptr;
    char const* why = nullptr;
    if (!Marked() || !box || !bh || !uilock::IsMarked(box)) why = "the host answered its squad screen's confirm box, and ours isn't up";
    else if (!msgbox::DelegateOf(bh, &object, &function) || object != g_our.handler.Held() || strcmp(function, "FinalizeParty") != 0)
        why = "our squad screen's confirm box changed before the host's answer";
    else if (bh->nInputCallbackContext != answer.context) why = "our squad screen's confirm box has another context than the host's";
    else if (!msgbox::IsButton(answer.command)) why = "the host's answer isn't a box's button";
    if (why) {
        Log("partyselect: WARNING the host answered its confirm box with %u (context %d) at gap %u: %s (%s)", answer.command, answer.context, gap, why,
            msgbox::BoxesText().c_str());
        net::Diverged(why);
        return false;
    }
    g_applying = true;
    msgbox::Press(bh, answer.command);
    g_applying = false;
    bool const a = answer.command != msgbox::kB;
    UBioSFPanel* screen = g_our.screen.Held();
    if (uilock::IsMarked(box)) why = "our squad screen's confirm box stayed up after the host's answer";
    else if (a && Screen()) why = "our squad screen stayed up after the host's A";
    else if (!a && (!screen || !uilock::IsMarked(screen))) why = "our squad screen went with the host's B";
    if (why) {
        Log("partyselect: WARNING the host answered its confirm box with %u at gap %u: %s", answer.command, gap, why);
        net::Diverged(why);
        return false;
    }
    g_our.box = {}, g_our.boxHandler = {}, g_our.boxKey = {};
    unsigned const after = g_frameStarts - g_our.acceptFrame;
    if (!a) {
        Log("partyselect: the host answered its confirm box with B at gap %u: ours too, the box gone, our screen up (%u frame starts after its accept)", gap,
            after);
        return false;
    }
    ++g_confirmed;
    Log("partyselect: the host answered its confirm box with A at gap %u: ours too, our squad screen closed by its own FinalizeParty (%u frame starts after its accept); "
        "the host's mark (player 2's) was on member %d",
        gap, after, g_our.hostMarks[0] == 0xFF ? -1 : g_our.hostMarks[0]);
    return true;
}

UBioSFPanel* HostPicture(Picture* out) {
    uint32_t pass = 0;
    UBioSFPanel* screen = Screen();
    UBioSFHandler_PartySelection* h = HandlerOf(screen);
    if (!screen || !h || !kismetbox::HostNotedScreen(&pass) || !MovieStarted(screen)) return nullptr;
    flash::Movie const movie = flash::Movie::Of(screen);
    *out = PictureOf(movie);
    MarksShown(h, movie, out->marks);
    return screen;
}

void FollowPicture(Picture const& host, unsigned taken) {
    UBioSFPanel* screen = g_our.screen.Held();
    UBioSFHandler_PartySelection* h = g_our.handler.Held();
    if (!Marked() || !screen || !h || !MovieStarted(screen)) return;
    for (int slot = 1; slot <= 2; ++slot) {
        uint8_t const mark = host.marks[slot - 1];
        if (mark != g_our.hostMarks[slot - 1] && g_lines++ < 100)
            Log("partyselect: the host's mark: member %d plays as %s (was %d)", mark == 0xFF ? -1 : mark, slot == 2 ? "player 3" : "player 2",
                g_our.hostMarks[slot - 1] == 0xFF ? -1 : g_our.hostMarks[slot - 1]);
        g_our.hostMarks[slot - 1] = mark;
    }
    (void)taken;
}

bool OnDispatch(UBioSFHandler* handler, uint8_t command, void const*) {
    if (handler->nHandlerID != kPartyId || command != kAccept || !lockstep::Driven() || g_applying) return false;
    UBioSFPanel* screen = g_our.screen.Held();
    if (!screen || handler->oPanel != screen || !uilock::IsShared(screen) || !g_handlerClass || !handler->IsA(g_handlerClass)) return false;
    g_our.acceptCaught = true;
    return true;
}

void OnRequest(proto::ScreenRequest const& m) {
    if (lockstep::Driven()) return;
    using K = proto::ScreenAnswerKind;
    UBioSFPanel* screen = Screen();
    UBioSFHandler_PartySelection* h = HandlerOf(screen);
    uint8_t world = 0;
    uint32_t pass = 0;
    bool const noted = kismetbox::HostPausedUnit(&world, &pass) == proto::PausedUnit::Screen;
    flash::Movie const movie = flash::Movie::Of(screen);
    unsigned const members = Members(h);
    std::string const calls = CallsText(m.calls);
    auto answer = [&](K kind, char const* why) {
        proto::ScreenAnswer a;
        a.sequence = m.sequence, a.kind = kind;
        net::SendScreenAnswer(a);
        unsigned const picks = movie && members ? InPartyOf(movie, members) : 0;
        if (why) Log("partyselect: player %d's request %u (%s) refused: %s (our picks 0x%02x)", net::RequestSlot() + 1, m.sequence, calls.c_str(), why, picks);
        else
            Log("partyselect: player %d's request %u (%s) run by our own movie at our frame start: our picks 0x%02x", net::RequestSlot() + 1, m.sequence,
                calls.c_str(), picks);
    };
    if (!noted || !screen || !h || !MovieStarted(screen) || world != m.kismetWorld) return answer(K::Closed, "our squad screen isn't up (closed, or another world)");
    if (pass != m.pass) return answer(K::AnotherOpening, "our squad screen is another pass's");
    if (m.calls.empty()) return answer(K::NotAllowed, "no calls");
    for (proto::ScreenCall const& c : m.calls) {
        int const i = c.arguments.empty() ? -1 : atoi(c.arguments[0].c_str());
        if (msgbox::AnyUp()) return answer(K::Busy, "a box of ours is up over the screen (our confirm box: the host's, or this request's accept)");
        switch (c.call) {
            case R::MenuCall::PartyMember: {
                bool const want = c.command != 0;
                if (i < 0 || static_cast<unsigned>(i) >= members) return answer(K::NotAllowed, "a member we don't have");
                if (((InPartyOf(movie, members) >> i) & 1) == want) {
                    Log("partyselect: player %d's %s of member %d: ours is so already (first click wins)", net::RequestSlot() + 1, want ? "pick" : "drop", i);
                    continue;
                }
                if (movie.Bool("_root.bExamineOpen")) return answer(K::Busy, "our compare panel is open (the movie takes no pick then)");
                {
                    menusound::PressScope press;
                    g_runningRequest = m.sequence;
                    TogglePreservingHighlight(movie, static_cast<unsigned>(i));
                    g_runningRequest = 0;
                }
                if (((InPartyOf(movie, members) >> i) & 1) != want)
                    return answer(K::Stale, "our movie's own rule refused it (two at most, the forced member, or not available)");
                Log("partyselect: player %d %s member %d (%s)", net::RequestSlot() + 1, want ? "picked" : "dropped", i, TagOf(h, static_cast<unsigned>(i)).c_str());
                break;
            }
            case R::MenuCall::PartyAccept: {
                movie.Invoke("_root.AcceptParty", nullptr);
                if (!FindBox(h, nullptr)) return answer(K::Stale, "our movie's AcceptParty sent nothing (our squad isn't complete)");
                Log("partyselect: player %d accepted the squad (no note: the confirm box shows its ready)", net::RequestSlot() + 1);
                break;
            }
            case R::MenuCall::PartyCompanion: {
                int const slot = net::RequestSlot();
                if (slot < 1 || slot > net::kPlayerSlots) return answer(K::NotAllowed, "no player's slot sent it");
                if (!net::PartnerTakesCompanion(slot)) return answer(K::NotAllowed, "the player joined asking for no companion");
                if (i < 0 || static_cast<unsigned>(i) >= members || !((InPartyOf(movie, members) >> i) & 1))
                    return answer(K::Stale, "that member isn't picked on our screen");
                g_host.mark[slot - 1] = static_cast<uint8_t>(i);
                Log("partyselect: %s F over card %d: it plays member %d (%s) when the squad is confirmed", slot == 2 ? "player 3's" : "player 2's", i, i,
                    TagOf(h, static_cast<unsigned>(i)).c_str());
                break;
            }
            default: return answer(K::NotAllowed, "a call the squad screen's movie doesn't send");
        }
    }
    answer(K::Accepted, nullptr);
}

bool OnAnswer(proto::ScreenAnswer const& m) {
    auto it = std::find_if(g_our.out.begin(), g_our.out.end(), [&](Ours::Out const& o) { return o.sequence == m.sequence; });
    if (it == g_our.out.end()) return false;
    std::string const what = it->what;
    bool const companion = it->companion;
    g_our.out.erase(it);
    bool const ok = m.kind == proto::ScreenAnswerKind::Accepted;
    Log("partyselect: the host's answer to our request %u (%s): %s", m.sequence, what.c_str(), ok ? "accepted" : "refused");
    if (companion) g_our.ownMark = 0xFF;
    return true;
}

bool HostConfirmBox(proto::AgreeBox* key, UBioSFPanel** panel, proto::AgreeBoxRule* rule) {
    if (lockstep::Driven() || !g_host.boxKey.valid) return false;
    uint32_t pass = 0;
    UBioSFHandler_PartySelection* h = HandlerOf(Screen());
    msgbox::Box box;
    if (!h || !kismetbox::HostNotedScreen(&pass) || !FindBox(h, &box)) return false;
    *key = g_host.boxKey.key, *panel = box.panel, *rule = proto::AgreeBoxRule::ReadyCancel;
    return true;
}

bool ClientConfirmBox(proto::AgreeBox* key, UBioSFPanel** panel, proto::AgreeBoxRule* rule) {
    if (!Marked() || !g_our.boxKey.valid) return false;
    UBioSFPanel* box = g_our.box.Held();
    if (!box || !uilock::IsShared(box)) return false;
    *key = g_our.boxKey.key, *panel = box, *rule = proto::AgreeBoxRule::ReadyCancel;
    return true;
}

std::string LookText(UBioSFPanel* screen) {
    flash::Movie const m = flash::Movie::Of(screen);
    std::string out;
    for (int slot = 1; slot <= 2; ++slot) {
        std::string tag, ring;
        for (int i = 0; m && i < 6; ++i) {
            if (m.Defined((CardPath(i) + "." + kTags[slot - 1]).c_str())) tag += (tag.empty() ? "" : ",") + std::to_string(i);
            if (m.Defined((CardPath(i) + "." + kRings[slot - 1]).c_str())) ring += (ring.empty() ? "" : ",") + std::to_string(i);
        }
        char const* const n = slot == 2 ? "3" : "";
        out += std::string(out.empty() ? "" : " ") + "tag" + n + "=" + (tag.empty() ? std::string("-1") : tag) + " ring" + n + "=" + (ring.empty() ? std::string("-1") : ring);
    }
    bool const hint = m && m.Defined(kHint) && m.Bool((std::string(kHint) + "._visible").c_str());
    return out + " hint=" + (hint ? "1" : "0");
}

void Command(std::string const& arg) {
    if (!arg.empty() && arg != "status") return Log("usage: partyselect [status]");
    if (!lockstep::Driven()) {
        UBioSFPanel* screen = Screen();
        UBioSFHandler_PartySelection* h = HandlerOf(screen);
        flash::Movie const movie = flash::Movie::Of(screen);
        bool const up = screen && h && MovieStarted(screen);
        uint8_t marks[2] = {0xFF, 0xFF};
        if (up) MarksShown(h, movie, marks);
        auto n = [](uint8_t v) { return v == 0xFF ? -1 : static_cast<int>(v); };
        Log("partyselect: status side=host screen=%d picks=0x%02x mark=%d explicit=%d mark3=%d explicit3=%d box=%d key=%s %s", up ? 1 : 0,
            up ? InPartyOf(movie, Members(h)) : 0, n(marks[0]), n(g_host.mark[0]), n(marks[1]), n(g_host.mark[1]), up && FindBox(h, nullptr) ? 1 : 0,
            g_host.boxKey.valid ? (std::to_string(g_host.boxKey.key.kismetWorld) + "/" + std::to_string(g_host.boxKey.key.gap) + "/" + std::to_string(g_host.boxKey.key.item)).c_str() : "-",
            LookText(up ? screen : nullptr).c_str());
        return;
    }
    UBioSFPanel* screen = g_our.screen.Held();
    UBioSFHandler_PartySelection* h = g_our.handler.Held();
    bool const up = screen && h && MovieStarted(screen);
    Log("partyselect: status side=client screen=%d marked=%d shared=%d picks=0x%02x examine=%d hostmark=%d hostmark3=%d ownmark=%d out=%zu box=%d key=%s %s", up ? 1 : 0,
        Marked() ? 1 : 0, screen && uilock::IsShared(screen) ? 1 : 0, up ? InPartyOf(flash::Movie::Of(screen), Members(h)) : 0,
        up && flash::Movie::Of(screen).Bool("_root.bExamineOpen") ? 1 : 0, g_our.hostMarks[0] == 0xFF ? -1 : g_our.hostMarks[0], g_our.hostMarks[1] == 0xFF ? -1 : g_our.hostMarks[1], g_our.ownMark == 0xFF ? -1 : g_our.ownMark,
        g_our.out.size(), g_our.box.Held() ? 1 : 0,
        g_our.boxKey.valid ? (std::to_string(g_our.boxKey.key.kismetWorld) + "/" + std::to_string(g_our.boxKey.key.gap) + "/" + std::to_string(g_our.boxKey.key.item)).c_str() : "-",
        LookText(up ? screen : nullptr).c_str());
}

void FillCheck(proto::PartyCheck* out) {
    UBioSFPanel* screen = Screen();
    out->up = screen != nullptr;
    out->box = screen && FindBox(HandlerOf(screen), nullptr);
    UBioSFHandler_PartySelection* h = HandlerOf(screen);
    out->picks = screen && MovieStarted(screen) ? InPartyOf(flash::Movie::Of(screen), Members(h)) : 0xFF;
}

uint16_t CheckDiffers(proto::PartyCheck const& host) {
    proto::PartyCheck ours;
    FillCheck(&ours);
    std::string const now = std::to_string(host.up) + std::to_string(host.box) + std::to_string(ours.up) + std::to_string(ours.box) + "/" +
                            std::to_string(host.picks) + "/" + std::to_string(ours.picks);
    bool const changed = now != std::exchange(g_lastDiffer, now);
    bool const picks = host.picks == 0xFF || ours.picks == 0xFF || host.picks == ours.picks;
    if (ours.up == host.up && ours.box == host.box && picks) return 0;
    if (changed)
        Log("partyselect: the check's squad screen differs: the host's %s%s, ours %s%s (picks: the host's 0x%02x, ours 0x%02x)", host.up ? "up" : "not up",
            host.box ? " with its confirm box" : "", ours.up ? "up" : "not up", ours.box ? " with its confirm box" : "", host.picks, ours.picks);
    return proto::kPartUi;
}

}
