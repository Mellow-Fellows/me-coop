// Copyright © 2026 Konstantin Köppe and Dominik König (Mellow Fellows) and contributors (see CONTRIBUTORS)
// SPDX-License-Identifier: LicenseRef-MellowFellows-Noncommercial-1.0
// See LICENSE.md.
#include "kismet_reach.hpp"

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <set>
#include <string>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

#include "LESDK/Headers.hpp"
#include "common/engine.hpp"
#include "core/base/log.hpp"
#include "core/base/reflect.hpp"
#include "core/lockstep/kismet.hpp"

using namespace mecoop;

namespace kismet {

namespace {

class RemoteIndex {
public:
    std::vector<USequenceOp*> const& Find(USeqAct_ActivateRemoteEvent* action) {
        static std::vector<USequenceOp*> const none;
        USequence* root = action->ParentSequence;
        while (root && root->ParentSequence) root = root->ParentSequence;
        auto [index, fresh] = index_.try_emplace(root);
        if (fresh) {
            std::vector<USequence*> sequences{root};
            std::unordered_set<USequence*> walked{root};
            while (!sequences.empty()) {
                USequence* s = sequences.back();
                sequences.pop_back();
                if (!s) continue;
                for (unsigned i = 0; i < s->SequenceObjects.Count(); ++i) {
                    USequenceObject* o = s->SequenceObjects.GetData()[i];
                    if (o && o->IsA(USeqEvent_RemoteEvent::StaticClass()))
                        index->second[Key(static_cast<USeqEvent_RemoteEvent*>(o)->EventName)].push_back(static_cast<USequenceOp*>(o));
                }
                for (unsigned i = 0; i < s->NestedSequences.Count(); ++i)
                    if (USequence* nested = s->NestedSequences.GetData()[i]; nested && walked.insert(nested).second) sequences.push_back(nested);
            }
        }
        auto it = index->second.find(Key(action->EventName));
        return it != index->second.end() ? it->second : none;
    }

private:
    static uint64_t Key(SFXName const& n) {
        static_assert(sizeof(SFXName) == sizeof(uint64_t));
        uint64_t key = 0;
        memcpy(&key, &n, sizeof key);
        return key;
    }
    std::unordered_map<USequence*, std::unordered_map<uint64_t, std::vector<USequenceOp*>>> index_;
};

}

namespace {
UObject* Reaches(AActor* actor, UClass* cls, std::vector<UObject*>* events, UClass* eventClass, UObject* target, bool plumbingOnly);
bool HackWalkPlumbing(char const* c);
}

UObject* KismetReaches(AActor* actor, UClass* cls, std::vector<UObject*>* events) {
    return Reaches(actor, cls, events, nullptr, nullptr, false);
}

bool KismetReachesOp(AActor* actor, UClass* eventClass, UObject* target) {
    return target && eventClass && Reaches(actor, target->Class, nullptr, eventClass, target, true) == target;
}

namespace {

UObject* Reaches(AActor* actor, UClass* cls, std::vector<UObject*>* events, UClass* eventClass, UObject* target, bool plumbingOnly) {
    if (!actor || !cls) return nullptr;
    std::deque<USequenceOp*> todo;
    std::unordered_set<USequenceOp*> seen;
    std::unordered_map<USequenceOp*, USequenceOp*> from;
    USequenceOp* current = nullptr;
    auto push = [&](USequenceOp* op) {
        if (op && seen.insert(op).second) todo.push_back(op), from.emplace(op, current);
    };
    RemoteIndex remotes;
    auto pushRemote = [&](USeqAct_ActivateRemoteEvent* action) {
        for (USequenceOp* event : remotes.Find(action)) push(event);
    };
    auto pushOutputs = [&](USequenceOp* op) {
        for (unsigned i = 0; i < op->OutputLinks.Count(); ++i) {
            auto const& link = op->OutputLinks.GetData()[i];
            for (unsigned k = 0; k < link.Links.Count(); ++k) push(link.Links.GetData()[k].LinkedOp);
        }
    };
    auto enter = [&](USequence* s) {
        for (unsigned i = 0; s && i < s->SequenceObjects.Count(); ++i) {
            USequenceObject* o = s->SequenceObjects.GetData()[i];
            if (o && o->IsA(USeqEvent_SequenceActivated::StaticClass())) push(static_cast<USequenceOp*>(o));
        }
    };
    for (unsigned i = 0; i < actor->GeneratedEvents.Count(); ++i)
        if (USequenceEvent* e = actor->GeneratedEvents.GetData()[i]; e && (!eventClass || e->IsA(eventClass))) push(e);
    while (!todo.empty()) {
        USequenceOp* op = todo.front();
        todo.pop_front();
        current = op;
        if (target ? op == target : op->IsA(cls)) {
            for (USequenceOp* o = from[op]; events && o; o = from[o])
                if (o->IsA(USequenceEvent::StaticClass())) events->push_back(o);
            return op;
        }
        if (plumbingOnly && !op->IsA(USequenceEvent::StaticClass())) {
            char const* c = op->Class ? op->Class->Name.GetName() : nullptr;
            if (!c || !HackWalkPlumbing(c)) continue;
        }
        if (op->IsA(USeqAct_ActivateRemoteEvent::StaticClass())) pushRemote(static_cast<USeqAct_ActivateRemoteEvent*>(op));
        if (op->IsA(USequenceReference::StaticClass())) enter(static_cast<USequenceReference*>(op)->oSequenceReference);
        else if (op->IsA(USequence::StaticClass())) enter(static_cast<USequence*>(op));
        if (op->IsA(USeqAct_FinishSequence::StaticClass()) && op->ParentSequence) {
            pushOutputs(op->ParentSequence);
            if (op->ParentSequence->Outer && op->ParentSequence->Outer->IsA(USequenceReference::StaticClass()))
                pushOutputs(static_cast<USequenceOp*>(op->ParentSequence->Outer));
        }
        pushOutputs(op);
    }
    return nullptr;
}

}

namespace {

bool StartsFullConversation(USequenceOp* op) {
    if (!op->IsA(UBioSeqAct_StartConversation::StaticClass())) return false;
    UBioConversation* conversation = static_cast<UBioSeqAct_StartConversation*>(op)->Conv;
    if (!conversation) return false;
    for (unsigned i = 0; i < conversation->m_StartingList.Count(); ++i) {
        int const entry = conversation->m_StartingList.GetData()[i];
        if (entry >= 0 && static_cast<unsigned>(entry) < conversation->m_EntryList.Count() && !conversation->m_EntryList.GetData()[entry].bAmbient)
            return true;
    }
    return false;
}

bool UseWaitsAt(USequenceOp* op) {
    return op->IsA(USeqAct_Delay::StaticClass()) || op->IsA(USeqAct_Interp::StaticClass()) || op->IsA(UBioSeqAct_StartConversation::StaticClass()) ||
           op->IsA(UBioSeqAct_ShowMessage::StaticClass()) || op->IsA(UBioSeqAct_SkillGame::StaticClass());
}

}

UObject* UseTakesEverybody(AActor* actor) {
    if (!actor || KismetReaches(actor, UBioSeqAct_ActivateGalaxyMap::StaticClass())) return nullptr;
    std::deque<std::pair<USequenceOp*, bool>> todo;
    std::unordered_set<USequenceOp*> seen[2];
    auto push = [&](USequenceOp* op, bool ride) {
        if (op && seen[ride].insert(op).second) todo.emplace_back(op, ride);
    };
    auto pushOutputs = [&](USequenceOp* op, bool ride) {
        for (unsigned i = 0; i < op->OutputLinks.Count(); ++i) {
            auto const& link = op->OutputLinks.GetData()[i];
            for (unsigned k = 0; k < link.Links.Count(); ++k) push(link.Links.GetData()[k].LinkedOp, ride);
        }
    };
    auto enter = [&](USequence* s, bool ride) {
        for (unsigned i = 0; s && i < s->SequenceObjects.Count(); ++i) {
            USequenceObject* o = s->SequenceObjects.GetData()[i];
            if (o && o->IsA(USeqEvent_SequenceActivated::StaticClass())) push(static_cast<USequenceOp*>(o), ride);
        }
    };
    for (unsigned i = 0; i < actor->GeneratedEvents.Count(); ++i)
        if (USequenceEvent* e = actor->GeneratedEvents.GetData()[i]; e && e->bEnabled && e->IsA(UBioSeqEvt_ArtPlaceableUsed::StaticClass())) push(e, false);
    USequenceOp* placed = nullptr;
    bool levels = false;
    while (!todo.empty()) {
        auto [op, ride] = todo.front();
        todo.pop_front();
        if (StartsFullConversation(op)) return op;
        if (!ride && op->IsA(UBioSeqAct_PlayLoadingMovie::StaticClass())) return op;
        if (ride && !placed && op->IsA(UBioSeqAct_PositionFSActors::StaticClass())) placed = op;
        if (op->IsA(UBioSeqAct_SetStreamingState::StaticClass())) levels = true;
        if (UseWaitsAt(op)) continue;
        if (op->IsA(UBioSeqAct_InitLoadingMovie::StaticClass())) ride = true;
        if (op->IsA(USequenceReference::StaticClass())) {
            enter(static_cast<USequenceReference*>(op)->oSequenceReference, ride);
            continue;
        }
        if (op->IsA(USequence::StaticClass())) {
            enter(static_cast<USequence*>(op), ride);
            continue;
        }
        if (op->IsA(USeqAct_FinishSequence::StaticClass()) && op->ParentSequence) {
            pushOutputs(op->ParentSequence, ride);
            if (op->ParentSequence->Outer && op->ParentSequence->Outer->IsA(USequenceReference::StaticClass()))
                pushOutputs(static_cast<USequenceOp*>(op->ParentSequence->Outer), ride);
        }
        pushOutputs(op, ride);
    }
    return levels ? nullptr : placed;
}

namespace {

bool HackWalkPlumbing(char const* c) {
    static char const* const exact[] = {"SeqAct_Gate", "SeqAct_Switch", "SeqAct_Log", "SeqAct_Delay", "BioSeqAct_Delay", "SeqAct_ActivateRemoteEvent",
                                        "SeqEvent_RemoteEvent", "SeqEvent_SequenceActivated", "SeqAct_FinishSequence", "Sequence", "SequenceReference",
                                        "PrefabSequence", "SeqAct_SetBool", "SeqAct_SetInt", "SeqAct_SetFloat", "SeqAct_SetObject", "SeqAct_AttachToEvent",
                                        "BioSeqEvt_ArtPlaceableUsed", "SeqAct_CommitMapChange", "BioSeqAct_GetUseCase", "BioSeqAct_ScalarMathUnit"};
    if (!strncmp(c, "SeqCond_", 8) || !strncmp(c, "BioSeqAct_PMCheck", 17)) return true;
    for (char const* e : exact)
        if (!strcmp(c, e)) return true;
    return false;
}

bool OtherUseCaseOutput(std::wstring_view label) {
    for (wchar_t const* l : {L"Toggle", L"State 0", L"State 1", L"Proximity", L"Proximity Enter", L"Proximity Exit"})
        if (label == l) return true;
    return false;
}

std::wstring_view View(FString const& s) {
    return s.Length() ? std::wstring_view(*s) : std::wstring_view();
}

}

UObject* HackUseReaction(AActor* actor) {
    if (!actor) return nullptr;
    std::deque<std::pair<USequenceOp*, int>> todo;
    std::set<std::pair<USequenceOp*, int>> seen;
    auto push = [&](USequenceOp* op, int input) {
        if (op && seen.emplace(op, input).second) todo.emplace_back(op, input);
    };
    auto pushOutputs = [&](USequenceOp* op, std::wstring_view only, bool filter) {
        for (unsigned i = 0; i < op->OutputLinks.Count(); ++i) {
            auto const& link = op->OutputLinks.GetData()[i];
            if (link.bDisabled || (filter && View(link.LinkDesc) != only)) continue;
            for (unsigned k = 0; k < link.Links.Count(); ++k) push(link.Links.GetData()[k].LinkedOp, link.Links.GetData()[k].InputLinkIdx);
        }
    };
    RemoteIndex remotes;
    for (unsigned i = 0; i < actor->GeneratedEvents.Count(); ++i)
        if (USequenceEvent* e = actor->GeneratedEvents.GetData()[i]; e && e->IsA(UBioSeqEvt_ArtPlaceableUsed::StaticClass()))
            pushOutputs(e, {}, false);
    while (!todo.empty()) {
        auto [op, input] = todo.front();
        todo.pop_front();
        if (op->IsA(UBioSeqAct_SkillGame::StaticClass())) continue;
        USequence* inner = op->IsA(USequenceReference::StaticClass()) ? static_cast<USequenceReference*>(op)->oSequenceReference
                           : op->IsA(USequence::StaticClass())        ? static_cast<USequence*>(op)
                                                                      : nullptr;
        if (inner) {
            std::wstring_view label = input >= 0 && static_cast<unsigned>(input) < op->InputLinks.Count() ? View(op->InputLinks.GetData()[input].LinkDesc)
                                                                                                         : std::wstring_view();
            for (unsigned i = 0; i < inner->SequenceObjects.Count(); ++i) {
                USequenceObject* o = inner->SequenceObjects.GetData()[i];
                if (!o || !o->IsA(USeqEvent_SequenceActivated::StaticClass())) continue;
                std::wstring_view in = View(static_cast<USeqEvent_SequenceActivated*>(o)->InputLabel);
                if (label.empty() || in == label || (in.empty() && label == L"In")) pushOutputs(static_cast<USequenceOp*>(o), {}, false);
            }
            continue;
        }
        if (op->IsA(USeqAct_FinishSequence::StaticClass())) {
            std::wstring_view label = View(static_cast<USeqAct_FinishSequence*>(op)->OutputLabel);
            if (label.empty()) label = L"Out";
            if (OtherUseCaseOutput(label) || !op->ParentSequence) continue;
            pushOutputs(op->ParentSequence, label, true);
            if (op->ParentSequence->Outer && op->ParentSequence->Outer->IsA(USequenceReference::StaticClass()))
                pushOutputs(static_cast<USequenceOp*>(op->ParentSequence->Outer), label, true);
            continue;
        }
        if (op->IsA(USeqAct_ActivateRemoteEvent::StaticClass()))
            for (USequenceOp* e : remotes.Find(static_cast<USeqAct_ActivateRemoteEvent*>(op))) push(e, 0);
        char const* cls = op->Class ? op->Class->Name.GetName() : nullptr;
        if (cls && !HackWalkPlumbing(cls)) return op;
        if (cls && !strcmp(cls, "SeqAct_Gate") && input != 0) continue;
        pushOutputs(op, {}, false);
    }
    return nullptr;
}

bool ReachCommand(std::string const& arg) {
    if (arg.rfind("reaches ", 0) != 0) return false;
    char actorPath[512] = {}, classPath[256] = {};
    sscanf(arg.c_str() + 8, "%511s %255s", actorPath, classPath);
    UObject* cls = EngineFindObject(classPath);
    if (!cls || !cls->IsA(UClass::StaticClass())) return Log("kismet reaches: class not found"), true;
    if (std::string(actorPath) == "all") {
        unsigned placeables = 0, reaching = 0;
        auto& objects = *UObject::GObjObjects;
        for (unsigned i = 0; i < objects.Count(); ++i) {
            UObject* o = objects.GetData()[i];
            if (!o || !o->IsA(ABioArtPlaceable::StaticClass()) || static_cast<AActor*>(o)->bDeleteMe || PathOf(o).find("Default__") != std::string::npos)
                continue;
            ++placeables;
            if (UObject* op = KismetReaches(static_cast<AActor*>(o), static_cast<UClass*>(cls)))
                ++reaching, Log("kismet reaches: %s -> %s", FullName(o).c_str(), FullName(op).c_str());
        }
        return Log("kismet reaches: %u of %u art placeables", reaching, placeables), true;
    }
    AActor* actor = FindLevelActor(actorPath);
    if (!actor) return Log("kismet reaches: actor not found"), true;
    UObject* op = KismetReaches(actor, static_cast<UClass*>(cls));
    Log("kismet reaches: %s -> %s", actorPath, op ? FullName(op).c_str() : "none");
    return true;
}

}
