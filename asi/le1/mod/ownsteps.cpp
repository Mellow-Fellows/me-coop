// Copyright © 2026 Konstantin Köppe and Dominik König (Mellow Fellows) and contributors (see CONTRIBUTORS)
// SPDX-License-Identifier: LicenseRef-MellowFellows-Noncommercial-1.0
// See LICENSE.md.
#include "ownsteps.hpp"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <limits>
#include <optional>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include "LESDK/Headers.hpp"
#include "common/engine.hpp"
#include "core/base/counters.hpp"
#include "core/base/log.hpp"
#include "core/base/objref.hpp"
#include "core/base/reflect.hpp"
#include "core/lockstep/kismet.hpp"
#include "kismet_reach.hpp"
#include "le1/game/record_items.hpp"
#include "net.hpp"
#include "recorder_items.hpp"

using namespace mecoop;

namespace ownsteps {

namespace {

constexpr uint8_t kBack = 13;
constexpr float kFar = std::numeric_limits<float>::max();

struct {
    UFunction *bar = nullptr, *visible = nullptr, *text = nullptr, *color = nullptr, *pulsing = nullptr;
    UFunction *miniGame = nullptr, *crouch = nullptr, *key = nullptr;
    UFunction *playSound = nullptr, *stopSound = nullptr;
} g_f;

int Us() {
    return net::ClientInSession() ? net::OwnSlot() : 0;
}

APawn* OurPawn() {
    if (net::ClientInSession()) return net::OurPlayedCompanion();
    APlayerController* const pc = LocalPlayerController();
    return pc ? pc->Pawn : nullptr;
}

template <class F>
void EachObject(USequence* s, F const& f) {
    for (unsigned i = 0; s && i < s->SequenceObjects.Count(); ++i)
        if (USequenceObject* o = s->SequenceObjects.GetData()[i]) f(o);
}

template <class F>
void EachUnder(USequence* top, F const& f) {
    std::vector<USequence*> todo{top};
    std::unordered_set<USequence*> seen{top};
    while (!todo.empty()) {
        USequence* const s = todo.back();
        todo.pop_back();
        EachObject(s, [&](USequenceObject* o) {
            f(o);
            if (o->IsA(USequence::StaticClass()))
                if (auto* const n = static_cast<USequence*>(o); seen.insert(n).second) todo.push_back(n);
        });
    }
}

USequenceVariable* Var(USequenceOp* op, wchar_t const* name) {
    for (unsigned i = 0; i < op->VariableLinks.Count(); ++i) {
        auto const& link = op->VariableLinks.GetData()[i];
        if (std::wstring_view(link.LinkDesc.Chars(), link.LinkDesc.Length()) == name) return link.LinkedVariables.Count() ? link.LinkedVariables.GetData()[0] : nullptr;
    }
    return nullptr;
}

bool MeasuresPlayer(USequenceObject* o) {
    if (!o->IsA(USeqAct_GetDistance::StaticClass())) return false;
    auto* const op = static_cast<USequenceOp*>(o);
    USequenceVariable *const a = Var(op, L"A"), *const b = Var(op, L"B");
    return (a && a->IsA(USeqVar_Player::StaticClass())) || (b && b->IsA(USeqVar_Player::StaticClass()));
}

struct Field {
    ObjRef<USequence> sequence;
    ObjRef<USeqEvent_Touch> touch;
    ObjRef<AActor> volume;
    float deadly = 0, safe = 0;
    float nearest = kFar;
    float ours = kFar;
    bool byUs = false;
    int shown = -1;
    ObjRef<USeqAct_PlaySound> alarm;
    bool taken = false;
    ObjRef<AActor> levelsPlace;
    bool levelSafe = true;
    bool over = false;
    bool runs = false;
    bool warned = false;
    ObjRef<AActor> soundsAt;
};
std::vector<Field> g_fields;
struct Known {
    ObjRef<USequence> sequence;
    int field = -1;
};
std::unordered_map<USequence*, Known> g_fieldOf;

bool Distances(USequence* top, Field& f) {
    std::unordered_set<USequenceVariable*> measured;
    EachUnder(top, [&](USequenceObject* o) {
        if (MeasuresPlayer(o))
            if (USequenceVariable* const d = Var(static_cast<USequenceOp*>(o), L"Distance")) measured.insert(d);
    });
    std::unordered_map<USequence*, std::vector<float>> limits;
    EachUnder(top, [&](USequenceObject* o) {
        if (!o->IsA(USeqCond_CompareFloat::StaticClass())) return;
        auto* const op = static_cast<USequenceOp*>(o);
        USequenceVariable *const a = Var(op, L"A"), *const b = Var(op, L"B");
        if (a && measured.contains(a) && b && b->IsA(USeqVar_Float::StaticClass())) limits[op->ParentSequence].push_back(static_cast<USeqVar_Float*>(b)->FloatValue);
    });
    for (auto const& [s, v] : limits)
        if (v.size() == 2 && v[0] != v[1]) return f.deadly = std::min(v[0], v[1]), f.safe = std::max(v[0], v[1]), true;
    return false;
}

USeqAct_PlaySound* AlarmOf(USequence* top) {
    std::unordered_map<USequenceOp*, unsigned> inputs;
    std::vector<USeqAct_PlaySound*> sounds;
    EachUnder(top, [&](USequenceObject* o) {
        if (!o->IsA(USequenceOp::StaticClass())) return;
        auto* const op = static_cast<USequenceOp*>(o);
        for (unsigned i = 0; i < op->OutputLinks.Count(); ++i)
            for (unsigned k = 0; k < op->OutputLinks.GetData()[i].Links.Count(); ++k) {
                auto const& link = op->OutputLinks.GetData()[i].Links.GetData()[k];
                if (link.LinkedOp && link.InputLinkIdx >= 0 && link.InputLinkIdx < 32) inputs[link.LinkedOp] |= 1u << link.InputLinkIdx;
            }
        if (!o->IsA(USeqAct_PlaySound::StaticClass()) || !static_cast<USeqAct_PlaySound*>(o)->PlaySound) return;
        if (USequenceVariable* const at = Var(op, L"Target"); at && at->IsA(USeqVar_Player::StaticClass())) sounds.push_back(static_cast<USeqAct_PlaySound*>(o));
    });
    USeqAct_PlaySound* found = nullptr;
    unsigned count = 0;
    for (USeqAct_PlaySound* const s : sounds) {
        bool used = (inputs[s] & 3) == 3;
        for (USequence* in = s->ParentSequence; used && in && in != top; in = in->ParentSequence) used = inputs[in] != 0;
        if (used) found = s, ++count;
    }
    if (count > 1) Log("own steps: %s has %u warning sounds on the player: left as the game's own", kismet::PathOf(top).c_str(), count);
    return count == 1 ? found : nullptr;
}

int FieldOfSequence(USequence* s) {
    Known& known = g_fieldOf[s];
    if (known.sequence.Is(s)) return known.field;
    known = {s, -1};
    USeqEvent_Touch* touch = nullptr;
    EachObject(s->ParentSequence, [&](USequenceObject* o) {
        if (touch || !o->IsA(USeqEvent_Touch::StaticClass())) return;
        auto* const e = static_cast<USeqEvent_Touch*>(o);
        if (e->WhoTriggers != 0 || !e->Originator) return;
        for (unsigned i = 0; i < e->OutputLinks.Count(); ++i)
            for (unsigned k = 0; k < e->OutputLinks.GetData()[i].Links.Count(); ++k)
                if (e->OutputLinks.GetData()[i].Links.GetData()[k].LinkedOp == s) touch = e;
    });
    if (!touch) return -1;
    bool measures = false, bar = false;
    EachUnder(s, [&](USequenceObject* o) {
        measures = measures || MeasuresPlayer(o);
        bar = bar || o->IsA(UBioSeqAct_DUISetBarFillPercent::StaticClass());
    });
    if (!measures || !bar) return -1;
    Field f;
    f.sequence = s, f.touch = touch, f.volume = touch->Originator;
    if (!Distances(s, f)) {
        Log("own steps: %s measures the player and fills a bar, but not with two fixed distances: left as the game's own", kismet::PathOf(s).c_str());
        return -1;
    }
    Log("own steps: a mine field: %s (deadly at %.0f, safe from %.0f), entered through %s", kismet::PathOf(s).c_str(), f.deadly, f.safe, kismet::PathOf(touch->Originator).c_str());
    f.alarm = AlarmOf(s);
    if (USeqAct_PlaySound* const alarm = f.alarm.Get()) Log("own steps: its warning sound: %s", kismet::PathOf(alarm).c_str());
    g_fields.push_back(f);
    return g_fieldOf[s].field = static_cast<int>(g_fields.size()) - 1;
}

Field* FieldOf(USequenceOp* op) {
    for (USequence* s = op->ParentSequence; s; s = s->ParentSequence)
        if (int const i = FieldOfSequence(s); i >= 0) return g_fields[static_cast<size_t>(i)].sequence.Is(s) ? &g_fields[static_cast<size_t>(i)] : nullptr;
    return nullptr;
}

bool g_drawing = false;

bool In(APawn* pawn, AActor* volume) {
    for (unsigned i = 0; pawn && volume && i < pawn->Touching.Count(); ++i)
        if (pawn->Touching.GetData()[i] == volume) return true;
    return false;
}

float Between(AActor* a, AActor* b) {
    float const x = a->Location.X - b->Location.X, y = a->Location.Y - b->Location.Y, z = a->Location.Z - b->Location.Z;
    return std::sqrt(x * x + y * y + z * z);
}

void Measured(Field& f, USeqAct_GetDistance* op) {
    USequenceVariable *const a = Var(op, L"A"), *const b = Var(op, L"B");
    USequenceVariable* const other = a && a->IsA(USeqVar_Player::StaticClass()) ? b : a;
    UObject* const o = other && other->IsA(USeqVar_Object::StaticClass()) ? static_cast<USeqVar_Object*>(other)->ObjValue : nullptr;
    AActor* const mine = o && o->IsA(AActor::StaticClass()) ? static_cast<AActor*>(o) : nullptr;
    AActor* const volume = f.volume.Get();
    if (APawn* const us = OurPawn(); mine && In(us, volume)) f.ours = std::min(f.ours, Between(us, mine));
    if (net::ClientInSession()) return;
    std::vector<APawn*> players = net::PlayersCompanions();
    if (players.empty()) return;
    if (APlayerController* const pc = LocalPlayerController(); pc && pc->Pawn) players.push_back(pc->Pawn);
    float d = kFar;
    for (APawn* p : players)
        if (mine && In(p, volume)) d = std::min(d, Between(p, mine));
    f.nearest = std::min(f.nearest, d);
    if (!mine) d = f.nearest;
    if (d == kFar) return;
    op->Distance = d;
    if (USequenceVariable* const v = Var(op, L"Distance"); v && v->IsA(USeqVar_Float::StaticClass())) static_cast<USeqVar_Float*>(v)->FloatValue = d;
}

bool Listed(USeqEvent_Touch* touch, AActor* shepard) {
    AActor** const list = touch->TouchedList.GetData();
    return std::find(list, list + touch->TouchedList.Count(), shepard) != list + touch->TouchedList.Count();
}

void FieldTick() {
    std::vector<APawn*> const players = net::PlayersCompanions();
    for (APawn* p : players)
        for (unsigned i = 0; i < p->Touching.Count(); ++i) {
            AActor* const t = p->Touching.GetData()[i];
            for (unsigned k = 0; t && k < t->GeneratedEvents.Count(); ++k) {
                USequenceEvent* const e = t->GeneratedEvents.GetData()[k];
                if (!e || !e->IsA(USeqEvent_Touch::StaticClass()) || e->WhoTriggers != 0) continue;
                for (unsigned l = 0; l < e->OutputLinks.Count(); ++l)
                    for (unsigned n = 0; n < e->OutputLinks.GetData()[l].Links.Count(); ++n)
                        if (USequenceOp* const op = e->OutputLinks.GetData()[l].Links.GetData()[n].LinkedOp; op && op->IsA(USequence::StaticClass())) FieldOfSequence(static_cast<USequence*>(op));
            }
        }
    APlayerController* const pc = LocalPlayerController();
    APawn* const shepard = pc ? pc->Pawn : nullptr;
    for (Field& f : g_fields) {
        AActor* const volume = f.volume.Get();
        USeqEvent_Touch* const touch = f.touch.Get();
        if (!volume || !touch || !shepard) continue;
        bool const shepardIn = In(shepard, volume);
        if (shepardIn && Listed(touch, shepard)) {
            f.byUs = false;
            continue;
        }
        bool const inside = (shepardIn && (f.byUs || !players.empty())) || std::any_of(players.begin(), players.end(), [&](APawn* p) { return In(p, volume); });
        if (inside == f.byUs) continue;
        bool done = false;
        if (inside) {
            USeqEvent_Touch_execCheckTouchActivate_Parms p;
            p.InOriginator = volume, p.InInstigator = shepard;
            unsigned const overlap = touch->bForceOverlapping;
            touch->bForceOverlapping = 0;
            CallFunction(touch, L"CheckTouchActivate", &p, true);
            touch->bForceOverlapping = overlap;
            done = p.ReturnValue;
            AActor** const list = touch->TouchedList.GetData();
            unsigned const count = touch->TouchedList.Count();
            if (done) touch->TouchedList.Resize(static_cast<unsigned>(std::remove(list, list + count, static_cast<AActor*>(shepard)) - list));
        } else {
            if (!Listed(touch, shepard)) touch->TouchedList.Add(shepard);
            USeqEvent_Touch_execCheckUnTouchActivate_Parms p;
            p.InOriginator = volume, p.InInstigator = shepard;
            CallFunction(touch, L"CheckUnTouchActivate", &p, true);
            done = p.ReturnValue;
        }
        if (!done) continue;
        f.byUs = inside;
        Log("own steps: a player's companion %s the mine field %s", inside ? "entered" : "left", kismet::PathOf(volume).c_str());
    }
}

bool Measures() {
    return OurPawn() && (net::ClientInSession() || !net::PlayersCompanions().empty());
}

void SoundRound(Field& f, float ours, int levels) {
    if (!f.taken && (net::ClientInSession() || net::IsHost()) && f.alarm.Get()) {
        f.taken = true;
        USeqAct_PlaySound* const step = f.alarm.Get();
        UObject* const at = step->bActive && step->Targets.Count() ? step->Targets.GetData()[0] : nullptr;
        if (at && at->IsA(AActor::StaticClass())) f.levelsPlace = static_cast<AActor*>(at), f.soundsAt = static_cast<AActor*>(at);
    }
    f.runs = true;
    f.levelSafe = levels <= 0;
    if (f.levelSafe) f.over = false;
    if (ours == kFar) return;
    if (ours >= f.safe) f.warned = false;
    else if (ours > f.deadly) f.warned = true;
}

void BarHidden(UBioSeqAct_DUISetElementVisible* step) {
    if (step->bVisible) return;
    if (Field* const f = FieldOf(step)) f->runs = false;
}

bool LevelsSound(UStruct* f, FFrame* stack) {
    UObject* op = nullptr;
    rec::Slot slot = rec::Slot::Update;
    uint32_t j = 0;
    if (g_fields.empty() || !stack->Locals || !rec::CurrentCall(&op, &slot, &j)) return false;
    for (Field& field : g_fields) {
        if (!field.taken || !field.alarm.Is(static_cast<USeqAct_PlaySound*>(op))) continue;
        if (f == g_f.playSound) {
            field.levelsPlace = reinterpret_cast<APlayerController_eventKismet_ClientPlaySound_Parms const*>(stack->Locals)->SourceActor;
            field.over = false;
        } else {
            field.levelsPlace = nullptr;
            field.over = !field.levelSafe;
        }
        return true;
    }
    return false;
}

void SoundTick(Field& f) {
    USeqAct_PlaySound* const step = f.taken ? f.alarm.Get() : nullptr;
    APlayerController* const pc = LocalPlayerController();
    if (!step || !pc) return;
    AActor* at = f.levelsPlace.Get();
    if (Measures()) {
        APawn* const us = OurPawn();
        if (!In(us, f.volume.Get())) f.warned = false;
        at = f.warned && !f.over ? us : nullptr;
    }
    if (!f.runs) at = nullptr;
    AActor* const was = f.soundsAt.Get();
    if (at == was) return;
    if (was) {
        APlayerController_eventKismet_ClientStopSound_Parms p;
        p.ASound = step->PlaySound, p.SourceActor = was, p.FadeOutTime = step->FadeOutTime;
        CallFunction(pc, L"Kismet_ClientStopSound", &p, true);
    }
    if (at) {
        APlayerController_eventKismet_ClientPlaySound_Parms p;
        p.ASound = step->PlaySound, p.SourceActor = at, p.VolumeMultiplier = step->VolumeMultiplier, p.PitchMultiplier = step->PitchMultiplier;
        p.FadeInTime = step->FadeInTime, p.bSuppressSubtitles = step->bSuppressSubtitles;
        CallFunction(pc, L"Kismet_ClientPlaySound", &p, true);
    }
    f.soundsAt = at;
    if (at) Log("own steps: the mine field's warning sounds at %s", kismet::PathOf(at).c_str());
    else Log("own steps: the mine field's warning stops here");
}

bool OwnBar(UBioSeqAct_DUISetBarFillPercent* step) {
    Field* const f = FieldOf(step);
    if (!f) return false;
    float const ours = f->ours;
    f->ours = f->nearest = kFar;
    SoundRound(*f, ours, step->nPercent);
    if (!Measures()) return false;
    float const share = (f->safe - ours) / (f->safe - f->deadly);
    int const percent = static_cast<int>(100.0f * std::clamp(share, 0.0f, 1.0f));
    if (percent != f->shown && (percent == 0 || percent == 100 || f->shown <= 0))
        Log("own steps: the mine field's bar shows our own %d%% (the level's %d%%)", percent, step->nPercent);
    f->shown = percent;
    int const levels = step->nPercent;
    step->nPercent = percent;
    g_drawing = true;
    CallFunction(step, L"Activated", nullptr, true);
    g_drawing = false;
    step->nPercent = levels;
    return true;
}

struct Task {
    ObjRef<USequence> sequence;
    int slot = 0;
    uint32_t interaction = 0;
    bool running = false;
    bool canceled = false;
};
std::vector<Task> g_tasks;
struct Asked {
    ObjRef<USequence> sequence;
    ObjRef<AActor> object;
    ObjRef<APawn> user;
    int slot = 0;
    uint32_t interaction = 0;
};
std::vector<Asked> g_asked;

bool TimedTask(USequence* s) {
    bool starts = false, bar = false, key = false, waits = false, screen = false;
    EachObject(s, [&](USequenceObject* o) {
        starts = starts || o->IsA(UBioSeqAct_MiniGame::StaticClass());
        bar = bar || o->IsA(UBioSeqAct_DUISetBarFillPercent::StaticClass());
        key = key || o->IsA(UBioSeqEvt_PlayerInput::StaticClass());
        waits = waits || o->IsA(USeqAct_Delay::StaticClass());
        char const* const c = o->Class ? o->Class->Name.GetName() : nullptr;
        screen = screen || (c && std::string_view(c).find("Layout") != std::string_view::npos);
    });
    return starts && bar && key && waits && !screen;
}

Task* TaskOf(USequence* s) {
    for (Task& t : g_tasks)
        if (t.sequence.Is(s)) return &t;
    return nullptr;
}

bool UsedBy(AActor* object, APawn* user) {
    for (unsigned i = 0; object && user && i < object->GeneratedEvents.Count(); ++i)
        if (USequenceEvent* const e = object->GeneratedEvents.GetData()[i]; e && e->IsA(UBioSeqEvt_ArtPlaceableUsed::StaticClass()) && e->Instigator == user) return true;
    return false;
}

uint32_t HostOwner(UObject* step, void*) {
    for (size_t i = 0; i < g_asked.size(); ++i)
        if (g_asked[i].sequence.Is(static_cast<USequenceOp*>(step)->ParentSequence)) {
            bool const theirs = UsedBy(g_asked[i].object.Get(), g_asked[i].user.Get());
            uint32_t const v = theirs ? record::HackOwnerValue(g_asked[i].slot, g_asked[i].interaction, false) : 0;
            if (!theirs) Log("own steps: the timed task's object was used by somebody else since the use %u: not that player's", g_asked[i].interaction);
            g_asked.erase(g_asked.begin() + static_cast<std::ptrdiff_t>(i));
            return v;
        }
    return 0;
}

bool MiniGameStep(USequenceOp* op) {
    bool const start = op->InputLinks.Count() > 0 && op->InputLinks.GetData()[0].bHasImpulse;
    if (start) {
        uint32_t owner = 0;
        UObject* step = nullptr;
        rec::OnHackOwner(&owner, &step, net::ClientInSession() ? nullptr : &HostOwner, nullptr);
        record::HackOwnerOf const o(owner);
        if (!TimedTask(op->ParentSequence)) return false;
        Task* t = TaskOf(op->ParentSequence);
        if (!t) g_tasks.push_back({}), t = &g_tasks.back(), t->sequence = op->ParentSequence;
        t->slot = o.slot, t->interaction = o.interaction, t->running = true, t->canceled = false;
        if (net::ClientInSession() || o.slot)
            Log("own steps: the timed task %s is %s", kismet::PathOf(op->ParentSequence).c_str(), o.slot == Us() ? "our player's: played here" : "another player's: its bar and keys stay there");
    }
    Task* const t = TaskOf(op->ParentSequence);
    if (!t) return false;
    if (!start) t->running = false;
    return t->slot != Us();
}

}

bool Install() {
    auto const find = [](wchar_t const* path) { return UObject::FindObject<UFunction>(path); };
    g_f.bar = find(L"Function SFXGame.BioSeqAct_DUISetBarFillPercent.Activated");
    g_f.visible = find(L"Function SFXGame.BioSeqAct_DUISetElementVisible.Activated");
    g_f.text = find(L"Function SFXGame.BioSeqAct_DUISetTextStringRef.Activated");
    g_f.color = find(L"Function SFXGame.BioSeqAct_DUISetElementColor.Activated");
    g_f.pulsing = find(L"Function SFXGame.BioSeqAct_DUISetElementPulsing.Activated");
    g_f.miniGame = find(L"Function SFXGame.BioSeqAct_MiniGame.Activated");
    g_f.crouch = find(L"Function SFXGame.BioSeqAct_Crouch.Activated");
    g_f.key = find(L"Function SFXGame.BioSFHandler_DesignerUI.MiniGameInput");
    g_f.playSound = find(L"Function Engine.PlayerController.Kismet_ClientPlaySound");
    g_f.stopSound = find(L"Function Engine.PlayerController.Kismet_ClientStopSound");
    bool const all = g_f.playSound && g_f.stopSound && g_f.bar && g_f.visible && g_f.text && g_f.color && g_f.pulsing && g_f.miniGame && g_f.crouch && g_f.key;
    if (!all) Log("own steps: WARNING a designer step's script isn't found: a mine field's bar and sound and a timed task can't be one player's");
    return all;
}

bool g_hosted = false;

void NewWorld() {
    g_fields.clear(), g_fieldOf.clear(), g_tasks.clear(), g_asked.clear();
    g_hosted = false;
}

void FrameStart() {
    for (Field& f : g_fields) SoundTick(f);
    if (net::ClientInSession()) g_hosted = false;
    else if (net::IsHost()) g_hosted = true;
    if (!g_hosted) return;
    FieldTick();
    for (Task& t : g_tasks)
        if (t.running && !t.canceled && t.slot && !net::PlayerInOurWorld(t.slot)) {
            t.canceled = true;
            Log("own steps: the player of the timed task %s is gone: canceled", kismet::PathOf(t.sequence.Get()).c_str());
            HostKey(t.slot, t.interaction, kBack);
            break;
        }
}

bool IsTimedTask(UObject* miniGame) {
    return miniGame && miniGame->IsA(UBioSeqAct_MiniGame::StaticClass()) && TimedTask(static_cast<USequenceOp*>(miniGame)->ParentSequence);
}

void HostNoteUse(AActor* placeable, APawn* user, int slot, uint32_t interaction) {
    UObject* const step = kismet::KismetReaches(placeable, UBioSeqAct_MiniGame::StaticClass());
    if (!IsTimedTask(step)) return;
    USequence* const task = static_cast<USequenceOp*>(step)->ParentSequence;
    std::erase_if(g_asked, [&](Asked const& a) { return a.sequence.Is(task); });
    g_asked.push_back({task, placeable, user, slot, interaction});
    Log("own steps: the use %u leads to the timed task %s: it will be that player's", interaction, kismet::PathOf(task).c_str());
}

void HostKey(int slot, uint32_t interaction, uint8_t button) {
    if (button > kBack) return;
    for (Task& t : g_tasks) {
        USequence* const s = t.sequence.Get();
        if (!s || !t.running || t.slot != slot || t.interaction != interaction) continue;
        static TArray<int> buttons;
        buttons.Clear(), buttons.Add(button);
        APlayerController* const pc = LocalPlayerController();
        AWorldInfo* const world = pc ? pc->WorldInfo : nullptr;
        EachObject(s, [&](USequenceObject* o) {
            if (!o->IsA(UBioSeqEvt_PlayerInput::StaticClass())) return;
            USequenceEvent_execCheckActivate_Parms p;
            p.InOriginator = world;
            CallFunction(o, L"PublishLinkedVariableValues", nullptr, true);
            memcpy(&p.ActivateIndices, &buttons, sizeof buttons);
            CallFunction(o, L"CheckActivate", &p, true);
            Log("own steps: player %d's button %u in its timed task %s: %s", slot + 1, button, kismet::PathOf(s).c_str(), p.ReturnValue ? "heard" : "not heard");
        });
        return;
    }
    Log("own steps: player %d's button %u for the timed task of its use %u: none runs", slot + 1, button, interaction);
}

bool PlaysHere(UObject* miniGame) {
    Task const* const t = TaskOf(static_cast<USequenceOp*>(miniGame)->ParentSequence);
    return t && t->slot && t->slot == Us();
}

bool ScriptOverride(UObject* self, FFrame* stack, void*) {
    auto* const f = stack->Node;
    if (!f || !g_f.key) return false;
    if (f == g_f.playSound || f == g_f.stopSound) return LevelsSound(f, stack);
    if (f == g_f.miniGame) return MiniGameStep(static_cast<USequenceOp*>(self)) && !net::ClientInSession();
    if (f == g_f.bar || f == g_f.visible || f == g_f.text || f == g_f.color || f == g_f.pulsing) {
        if (Task const* const t = TaskOf(static_cast<USequenceOp*>(self)->ParentSequence)) return t->slot != Us();
        if (f == g_f.visible) BarHidden(static_cast<UBioSeqAct_DUISetElementVisible*>(self));
        return f == g_f.bar && !g_drawing && OwnBar(static_cast<UBioSeqAct_DUISetBarFillPercent*>(self));
    }
    if (f == g_f.crouch) {
        Task const* const t = TaskOf(static_cast<USequenceOp*>(self)->ParentSequence);
        if (!t || !t->slot) return false;
        if (APawn* const us = t->slot == Us() ? OurPawn() : nullptr) {
            APawn_execShouldCrouch_Parms p;
            p.bCrouch = static_cast<UBioSeqAct_Crouch*>(self)->m_bCrouch;
            CallFunction(us, L"ShouldCrouch", &p, true);
        }
        return true;
    }
    if (f == g_f.key && net::ClientInSession() && stack->Locals) {
        int const button = *reinterpret_cast<int const*>(stack->Locals);
        for (Task const& t : g_tasks)
            if (t.running && t.slot == Us() && button >= 0 && button < 256) {
                net::SendTaskKey(t.interaction, static_cast<uint8_t>(button));
                Log("own steps: our button %d in our timed task goes to the host", button);
                return true;
            }
    }
    return false;
}

void StepStarted(USequenceOp* op) {
    if (!op->IsA(USeqAct_GetDistance::StaticClass()) || !MeasuresPlayer(op)) return;
    if (Field* const f = FieldOf(op)) Measured(*f, static_cast<USeqAct_GetDistance*>(op));
}

}
