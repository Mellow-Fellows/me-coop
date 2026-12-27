// Copyright © 2026 Konstantin Köppe and Dominik König (Mellow Fellows) and contributors (see CONTRIBUTORS)
// SPDX-License-Identifier: LicenseRef-MellowFellows-Noncommercial-1.0
// See LICENSE.md.
#include "core/lockstep/way.hpp"

#include <algorithm>
#include <unordered_map>

#include "LESDK/Headers.hpp"
#include "core/base/log.hpp"
#include "core/base/objref.hpp"

using namespace mecoop;

namespace way {

namespace {

wayrule::Ways<UObject const*> g_ways;
std::unordered_map<UObject const*, ObjRef<>> g_objects;
Use g_last = kNobodys;

USequenceOp* OpOf(UObject const* key) {
    auto const it = g_objects.find(key);
    return it == g_objects.end() ? nullptr : static_cast<USequenceOp*>(it->second.Held());
}
UObject const* Key(UObject* object) {
    auto const [it, isNew] = g_objects.try_emplace(object);
    if (isNew || !it->second.Is(object)) it->second = object;
    return object;
}

std::vector<int> Impulsed(USequenceOp const* step) {
    std::vector<int> inputs;
    for (unsigned i = 0; i < step->InputLinks.Count(); ++i)
        if (step->InputLinks.GetData()[i].bHasImpulse) inputs.push_back(static_cast<int>(i));
    return inputs;
}
FSeqOpInputLink const* InputOf(USequenceOp const* step, int input) {
    return step && input >= 0 && static_cast<unsigned>(input) < step->InputLinks.Count() ? &step->InputLinks.GetData()[input] : nullptr;
}
int Waiting(USequenceOp const* step, int input) {
    FSeqOpInputLink const* const link = InputOf(step, input);
    return link ? link->QueuedActivations + (link->bHasImpulse ? 1 : 0) : 0;
}

USequenceReference* ReferenceOf(USequence const* sequence) {
    UObject* const outer = sequence ? sequence->Outer : nullptr;
    return outer && outer->IsA(USequenceReference::StaticClass()) ? static_cast<USequenceReference*>(outer) : nullptr;
}
bool Enabled(USequence const* sequence) {
    for (int depth = 0; sequence && depth < 64; ++depth) {
        if (!sequence->bEnabled) return false;
        USequenceReference const* const reference = ReferenceOf(sequence);
        sequence = reference ? reference->ParentSequence : sequence->ParentSequence;
    }
    return true;
}
bool Lives(UObject const* key) {
    USequenceOp const* const step = OpOf(key);
    USequence const* const in = step ? step->ParentSequence : nullptr;
    if (!in || !Enabled(in)) return false;
    if (step->bLatentExecution && step->bActive) return true;
    for (unsigned i = 0; i < in->ActiveSequenceOps.Count(); ++i)
        if (in->ActiveSequenceOps.GetData()[i] == step) return true;
    for (unsigned i = 0; i < in->QueuedActivations.Count(); ++i)
        if (in->QueuedActivations.GetData()[i].ActivatedEvent == step) return true;
    return false;
}
bool IsDelayed(UObject const* key, int input) {
    USequenceOp const* const step = OpOf(key);
    USequence const* const in = step ? step->ParentSequence : nullptr;
    if (!in || !Enabled(in)) return false;
    for (unsigned i = 0; i < in->DelayedActivatedOps.Count(); ++i)
        if (FActivateOp const& d = in->DelayedActivatedOps.GetData()[i]; d.Op == step && d.InputIdx == input) return true;
    return false;
}

}

Use Begin() {
    if (++g_last == kNobodys) ++g_last;
    g_ways.Begin(g_last);
    return g_last;
}
void End() { g_ways.End(); }
bool Quiet() { return g_ways.Quiet(); }
Use Of(UObject const* step) { return g_ways.Of(step); }
Use AtWork() { return g_ways.AtWork(); }
void Each(std::function<void(USequenceOp*, Use)> const& f) {
    g_ways.Each([&](UObject const* key, Use use) {
        if (USequenceOp* const step = OpOf(key)) f(step, use);
    });
}
std::vector<Use> Sweep(bool (*shown)(USequenceOp*)) {
    if (g_ways.Quiet()) return g_objects.clear(), std::vector<Use>();
    auto const here = [&](UObject const* key) { return OpOf(key) && shown(OpOf(key)); };
    return g_ways.Sweep([&](UObject const* key) { return Lives(key) && here(key); }, [&](UObject const* key, int input) { return IsDelayed(key, input) && here(key); });
}
void Clear() { g_ways.Clear(), g_objects.clear(); }

void Impulse(USequenceOp* step, USequenceOp* by, int input, bool due) {
    if (g_ways.Quiet() || !step) return;
    FSeqOpInputLink const* const link = InputOf(step, input);
    int const before = link ? link->QueuedActivations : 0;
    if (due) g_ways.Due(Key(step), input, before);
    else g_ways.Impulse(Key(step), input, g_ways.Of(by), before);
}
void Delayed(UObject* step, int input, UObject* by) {
    if (!g_ways.Quiet() && step) g_ways.Delay(Key(step), input, g_ways.Of(by));
}
void EventActivated(UObject* event, bool fromQueued) {
    if (g_ways.Quiet() || !event || !event->IsA(USequenceEvent::StaticClass())) return;
    auto const* const e = static_cast<USequenceEvent const*>(event);
    int before = 0;
    if (USequence const* const in = e->ParentSequence)
        for (unsigned i = 0; i < in->QueuedActivations.Count(); ++i) before += in->QueuedActivations.GetData()[i].ActivatedEvent == e;
    g_ways.Activated(Key(event), e->bActive && !fromQueued, fromQueued, before);
}

Run::Run(USequenceOp* step, Part part) : part_(part) {
    if (g_ways.Quiet() || !step) return;
    step_ = step;
    UObject const* const key = Key(step);
    if (part == Part::Sequence) {
        auto const* const above = static_cast<UObject const*>(g_ways.Working());
        USequenceReference const* const reference = ReferenceOf(static_cast<USequence const*>(step));
        if (reference && reference == above) g_ways.Lends(above, key);
        else g_ways.Takes(key, Impulsed(step), true);
    } else if (part != Part::End) {
        g_ways.Takes(key, Impulsed(step), part == Part::Start);
    }
    if (part == Part::Start && step->IsA(USeqAct_FinishSequence::StaticClass()) && step->ParentSequence) {
        USequenceReference const* const reference = ReferenceOf(step->ParentSequence);
        USequenceOp const* const around = reference ? static_cast<USequenceOp const*>(reference) : step->ParentSequence;
        for (unsigned i = 0; i < around->OutputLinks.Count(); ++i) {
            auto const& links = around->OutputLinks.GetData()[i].Links;
            for (unsigned k = 0; k < links.Count(); ++k) {
                FSeqOpOutputInputLink const& to = links.GetData()[k];
                if (to.LinkedOp && std::none_of(behind_.begin(), behind_.end(), [&](Input const& b) { return b.step == to.LinkedOp && b.input == to.InputLinkIdx; }))
                    behind_.push_back({to.LinkedOp, to.InputLinkIdx, Waiting(to.LinkedOp, to.InputLinkIdx)});
            }
        }
    }
    g_ways.Enter(key);
}
Run::~Run() {
    if (!step_) return;
    g_ways.Leave();
    Use const use = g_ways.Of(step_);
    for (Input const& to : behind_)
        for (int before = to.waited, now = Waiting(to.step, to.input); before < now; ++before) g_ways.Impulse(Key(to.step), to.input, use, before);
    if (part_ == Part::Start) g_ways.Started(step_);
    if (part_ == Part::Update) g_ways.Cleared(step_, step_->bLatentExecution);
    if (part_ == Part::Sequence) g_ways.Cleared(step_, false);
}

}
