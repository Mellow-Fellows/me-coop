// Copyright © 2026 Konstantin Köppe and Dominik König (Mellow Fellows) and contributors (see CONTRIBUTORS)
// SPDX-License-Identifier: LicenseRef-MellowFellows-Noncommercial-1.0
// See LICENSE.md.
#include "kismet.hpp"

#include <windows.h>

#include <deque>
#include <map>
#include <set>
#include <tuple>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include "LESDK/Headers.hpp"
#include "common/engine.hpp"
#include "lockstep.hpp"
#include "net.hpp"
#include "recorder.hpp"
#include "common/log.hpp"
#include "common/objref.hpp"
#include "common/reflect.hpp"
#include "counters.hpp"

using namespace mecoop;

namespace kismet {

namespace {

struct Op {
    mecoop::ObjRef<USequenceOp> op;
    int count;
    std::string path;
};

bool g_logging = false;
std::vector<Op> g_ops;
std::unordered_map<USequenceOp*, size_t> g_byOp;
ULONGLONG g_nextDiff = 0, g_nextLevelsCheck = 0;
uintptr_t g_levelsSignature = 0;
unsigned g_logged = 0;

}

std::string PathOf(UObject* object) {
    std::string full = FullName(object);
    return full.substr(full.find(' ') + 1);
}

namespace {

bool IsReferencedSequence(UObject* o) {
    UObject* outer = o->Outer;
    return outer && outer->IsA(USequenceReference::StaticClass()) && static_cast<USequenceReference*>(outer)->oSequenceReference == o;
}

}

bool IsAttachedCopy(UObject* o) {
    if (!o || !o->Class || !o->IsA(USequenceEvent::StaticClass())) return false;
    char const* base = o->Name.GetName();
    char const* cls = o->Class->Name.GetName();
    return base && cls && std::string_view(base) == std::string(cls) + "_AttachDup";
}

std::string IdentityPath(UObject* object, bool* copy) {
    if (copy) *copy = false;
    if (!object) return "None";
    UObject* chain[64];
    size_t n = 0;
    for (UObject* o = object; o && n < std::size(chain); o = o->Outer) chain[n++] = o;
    std::string path;
    for (size_t k = n; k-- > 0;) {
        UObject* o = chain[k];
        if (k + 1 < n) path += '.';
        if (IsReferencedSequence(o)) {
            path += '@';
            continue;
        }
        char const* base = o->Name.GetName();
        path += base ? base : "None";
        if (IsAttachedCopy(o)) {
            if (copy) *copy = true;
        } else if (o->Name.Number > 0) {
            path += '_' + std::to_string(o->Name.Number - 1);
        }
    }
    return path;
}

namespace {

void Scan() {
    std::vector<Op> ops;
    std::unordered_map<USequenceOp*, size_t> byOp;
    auto& objects = *UObject::GObjObjects;
    for (unsigned i = 0; i < objects.Count(); ++i) {
        UObject* o = objects.GetData()[i];
        if (!o || !o->IsA(USequenceOp::StaticClass()) || o->IsA(USequenceEvent::StaticClass())) continue;
        auto* op = static_cast<USequenceOp*>(o);
        auto known = g_byOp.find(op);
        if (known != g_byOp.end() && g_ops[known->second].op.Is(op)) {
            ops.push_back(g_ops[known->second]);
        } else {
            std::string path = PathOf(o);
            if (path.find("Default__") != std::string::npos) continue;
            ops.push_back({op, op->ActivateCount, path});
        }
        byOp[op] = ops.size() - 1;
    }
    g_ops.swap(ops);
    g_byOp.swap(byOp);
}

void Diff() {
    for (Op& o : g_ops) {
        USequenceOp* const op = o.op.Held();
        if (!op || op->ActivateCount == o.count) continue;
        Log("kismet: +%d %s %s", op->ActivateCount - o.count, op->Class ? FullName(op->Class).c_str() + 6 : "?",
            o.path.c_str());
        o.count = op->ActivateCount;
        ++g_logged;
    }
}

LevelEventListener g_levelEventListener = nullptr;
bool g_suppress = false;
bool g_mirroring = false;
unsigned g_blocked = 0;
std::map<std::tuple<UObject*, std::string, bool>, unsigned> g_blockedBy;

std::string ClassOf(UObject* o) {
    return o && o->Class ? FullName(o->Class) : "";
}

std::vector<int> const* Outputs(void const* indices, std::vector<int>& storage) {
    auto const* array = static_cast<TArray<int> const*>(indices);
    if (!array) return nullptr;
    storage.assign(array->GetData(), array->GetData() + array->Count());
    return &storage;
}

}

uintptr_t LevelsSignature() {
    APlayerController* pc = LocalPlayerController();
    AWorldInfo* world = pc ? pc->WorldInfo : nullptr;
    if (!world) return 0;
    uintptr_t sig = reinterpret_cast<uintptr_t>(world);
    for (unsigned i = 0; i < world->StreamingLevels.Count(); ++i) {
        ULevelStreaming* l = world->StreamingLevels.GetData()[i];
        sig = sig * 31 + (l ? reinterpret_cast<uintptr_t>(l->LoadedLevel) * 2 + l->bIsVisible : 0);
    }
    return sig;
}

bool IsInternalEvent(UObject* event) {
    std::string cls = ClassOf(event);
    return cls.find("SeqEvent_SequenceActivated") != std::string::npos ||
           cls.find("SeqEvent_RemoteEvent") != std::string::npos;
}

bool IsConvNodeEvent(UObject* event) {
    if (!event) return false;
    return event->IsA(UBioSeqEvt_ConvNode::StaticClass()) || event->IsA(UBioSeqEvt_Conversation::StaticClass());
}

bool IsLocalEvent(UObject* event) {
    std::string cls = ClassOf(event);
    return cls.find("SeqEvent_LevelLoaded") != std::string::npos || cls.find("SeqEvent_LevelStartup") != std::string::npos ||
           cls.find("SeqEvent_LevelBeginning") != std::string::npos || IsConvNodeEvent(event);
}

std::string OutputsText(std::vector<int> const* outputs) {
    if (!outputs) return "-1";
    if (outputs->empty()) return "none";
    std::string text;
    for (int index : *outputs) text += (text.empty() ? "" : ",") + std::to_string(index);
    return text;
}

bool ActivationQueues(UObject* event) {
    auto* e = static_cast<USequenceEvent*>(event);
    return e->bActive && e->ParentSequence;
}

bool OnActivateEvent(UObject* event, UObject* instigator, void const* activateIndices, bool pushTop, bool fromQueued) {
    std::vector<int> storage;
    if (event && g_levelEventListener && IsLocalEvent(event) && !IsConvNodeEvent(event))
        g_levelEventListener(event, Outputs(activateIndices, storage), pushTop, fromQueued);
    if (event && g_suppress && IsConvNodeEvent(event) && lockstep::Driven() && !lockstep::InUnit()) {
        static unsigned logged = 0;
        if (logged++ < 20) Log("kismet: WARNING our own %s fired outside a driven unit: blocked (a conversation transition not held?)", PathOf(event).c_str());
        return false;
    }
    if (!event || IsInternalEvent(event) || IsConvNodeEvent(event) || !IsLevelKismet(event)) return true;
    if (g_mirroring) return true;
    std::vector<int> const* outputs = Outputs(activateIndices, storage);
    if (fromQueued) {
        if (g_suppress)
            Log("kismet: %s output %s pushTop %d replayed from its sequence's queue (instigator %s): runs (its activation was the host's)",
                PathOf(event).c_str(), OutputsText(outputs).c_str(), pushTop ? 1 : 0, FullName(instigator).c_str());
        else if (g_logging)
            Log("kismet: event %s %s output %s pushTop %d replayed from its sequence's queue (instigator %s)", ClassOf(event).c_str() + 6,
                PathOf(event).c_str(), OutputsText(outputs).c_str(), pushTop ? 1 : 0, FullName(instigator).c_str());
        return true;
    }
    bool queues = ActivationQueues(event);
    if (g_logging)
        Log("kismet: event %s %s output %s pushTop %d queues %d", ClassOf(event).c_str() + 6, PathOf(event).c_str(),
            OutputsText(outputs).c_str(), pushTop ? 1 : 0, queues ? 1 : 0);
    if (g_suppress) {
        ++g_blocked;
        std::string text = OutputsText(outputs);
        unsigned n = ++g_blockedBy[{event, text, queues}];
        if (n <= (queues ? 20u : 3u) || n % 100 == 0)
            Log("kismet: blocked our own %s output %s pushTop %d, our copy active %d, instigator %s (%u like it, %u blocked)", PathOf(event).c_str(),
                text.c_str(), pushTop ? 1 : 0, queues ? 1 : 0, FullName(instigator).c_str(), n, g_blocked);
        return false;
    }
    return true;
}

void SetLevelEventListener(LevelEventListener listener) {
    g_levelEventListener = listener;
}

bool BlocksOwnEvent(UObject* event) {
    return g_suppress && event && !IsInternalEvent(event) && !IsConvNodeEvent(event) && IsLevelKismet(event);
}

void SuppressEvents(bool on) {
    if (on == g_suppress) return;
    g_suppress = on;
    if (on) g_blockedBy.clear();
    Log("kismet: our own events %s (%u blocked so far)", on ? "blocked" : "allowed again", g_blocked);
}

void OnMapLoad() {
    g_blockedBy.clear();
}

std::string EventSignature(UObject* event) {
    if (!event || !event->IsA(USequenceOp::StaticClass())) return {};
    auto* op = static_cast<USequenceOp*>(event);
    for (unsigned i = 0; i < op->OutputLinks.Count(); ++i) {
        auto const& link = op->OutputLinks.GetData()[i];
        for (unsigned k = 0; k < link.Links.Count(); ++k)
            if (link.Links.GetData()[k].LinkedOp) return IdentityPath(link.Links.GetData()[k].LinkedOp);
    }
    return {};
}

AActor* FindNamedActor(std::string const& path) {
    UObject* o = EngineFindObject(path);
    if (!o || !o->IsA(AActor::StaticClass()) || PathOf(o) != path) return nullptr;
    return mecoop::ObjRef<AActor>(static_cast<AActor*>(o)).Held();
}

AActor* FindLevelActor(std::string const& path) {
    AActor* a = FindNamedActor(path);
    return a && !a->bDeleteMe ? a : nullptr;
}

bool IsLoadedActor(UObject* o) {
    uint64_t flags;
    memcpy(&flags, &o->ObjectFlags, sizeof flags);
    return (flags & 0x0007000000000000ull) == 0x0007000000000000ull;
}

namespace {

constexpr size_t kLevelGameSequences = 0xe8;

std::unordered_map<UObject*, mecoop::ObjRef<>> g_notedLevels;
struct Placed {
    mecoop::ObjRef<> self;
    UObject* level = nullptr;
};
std::unordered_map<UObject*, Placed> g_placedPrefabs;
std::unordered_set<UObject*> g_unnotedWarned;
std::unordered_set<UObject*> g_unnotedDiverged;

void NotePrefabsUnder(USequence* s, UObject* level, unsigned depth, unsigned* n) {
    if (!s || depth > 64) return;
    for (unsigned i = 0; i < s->SequenceObjects.Count(); ++i) {
        USequenceObject* o = s->SequenceObjects.GetData()[i];
        if (!o) continue;
        if (o->IsA(USequenceReference::StaticClass())) {
            NotePrefabsUnder(static_cast<USequenceReference*>(o)->oSequenceReference, level, depth + 1, n);
            continue;
        }
        if (!o->IsA(USequence::StaticClass())) continue;
        if (o->IsA(UPrefabSequence::StaticClass())) g_placedPrefabs[o] = {o, level}, ++*n;
        NotePrefabsUnder(static_cast<USequence*>(o), level, depth + 1, n);
    }
}

UObject* LevelOf(UObject* o) {
    for (UObject* p = o; p; p = p->Outer)
        if (p->IsA(ULevel::StaticClass())) return p;
    return nullptr;
}

bool IsNoted(UObject* level) {
    auto it = g_notedLevels.find(level);
    return it != g_notedLevels.end() && it->second.Is(level);
}

}

void NoteLevelKismet(UObject* level, char const* when) {
    if (!level || IsNoted(level)) return;
    if (!EngineReady()) return Log("kismet: WARNING level %s can't be noted yet: the engine's not ready", PathOf(level).c_str());
    g_notedLevels[level] = level;
    g_unnotedWarned.erase(level), g_unnotedDiverged.erase(level);
    auto const& roots = *reinterpret_cast<TArray<USequence*> const*>(reinterpret_cast<BYTE const*>(level) + kLevelGameSequences);
    unsigned n = 0;
    for (USequence* root : roots)
        if (root && root->IsA(USequence::StaticClass())) NotePrefabsUnder(root, level, 0, &n);
    if (n) Log("kismet: level %s: %u placed prefab sequences (level Kismet), noted %s", PathOf(level).c_str(), n, when);
}

void ForgetLevel(UObject* level) {
    if (!level || !g_notedLevels.erase(level)) return;
    for (auto it = g_placedPrefabs.begin(); it != g_placedPrefabs.end();) it = it->second.level == level ? g_placedPrefabs.erase(it) : std::next(it);
}

void ForgetLevels() {
    g_notedLevels.clear();
    g_placedPrefabs.clear();
    g_unnotedWarned.clear();
    g_unnotedDiverged.clear();
}

bool IsLevelKismet(UObject* o) {
    for (UObject* p = o; p; p = p->Outer) {
        if (!p->IsA(UPrefabSequence::StaticClass())) continue;
        UObject* level = LevelOf(p);
        if (level && !IsNoted(level)) {
            UWorld* world = GWorld ? *GWorld : nullptr;
            if (world && world->PersistentLevel == level) {
                NoteLevelKismet(level, "at its first question in the map load");
            } else {
                if (g_unnotedWarned.insert(level).second)
                    Log("kismet: WARNING %s: its level's Kismet was never noted (no attach seen): taken for an effect's copy", PathOf(p).c_str());
                if (!g_unnotedDiverged.count(level) && net::DivergedHere("a level's Kismet was never noted here")) g_unnotedDiverged.insert(level);
            }
        }
        auto it = g_placedPrefabs.find(p);
        if (it == g_placedPrefabs.end() || !it->second.self.Is(p)) return false;
    }
    return true;
}

std::string ClassShortName(UObject* o) {
    if (!o || !o->Class) return "?";
    FString n = o->Class->GetName();
    return n.Length() ? ToUtf8(std::wstring_view(*n, n.Length())) : "?";
}

constexpr uint64_t kTransientField = 0x2000;

std::string SingleFieldHolding(UObject* parent, UObject* child);

std::string ArrayHolding(UObject* parent, UObject* child) {
    std::string transient;
    UClass* const arrayProperty = UArrayProperty::StaticClass();
    UClass* const objectProperty = UObjectProperty::StaticClass();
    for (UStruct* c = parent->Class; c; c = static_cast<UStruct*>(c->SuperField))
        for (UField* f = c->Children; f; f = f->Next) {
            if (!f->IsA(arrayProperty)) continue;
            auto* const p = static_cast<UArrayProperty*>(f);
            if (!p->Inner || !p->Inner->IsA(objectProperty)) continue;
            auto const* const list = reinterpret_cast<TArray<UObject*> const*>(reinterpret_cast<BYTE const*>(parent) + p->Offset);
            for (unsigned i = 0; i < list->Count(); ++i) {
                if (list->GetData()[i] != child) continue;
                char const* const base = p->Name.GetName();
                std::string const name = std::string(base ? base : "None") + "(" + std::to_string(i) + ":" + ClassShortName(child) + ")";
                if (!(p->PropertyFlags & kTransientField)) return name;
                if (transient.empty()) transient = name;
                break;
            }
        }
    return transient;
}

std::string FieldHolding(UObject* parent, UObject* child) {
    std::string held = SingleFieldHolding(parent, child);
    return held.empty() ? ArrayHolding(parent, child) : held;
}

std::string SingleFieldHolding(UObject* parent, UObject* child) {
    std::string transient;
    UClass* const objectProperty = UObjectProperty::StaticClass();
    for (UStruct* c = parent->Class; c; c = static_cast<UStruct*>(c->SuperField))
        for (UField* f = c->Children; f; f = f->Next) {
            if (!f->IsA(objectProperty)) continue;
            auto* const p = static_cast<UProperty*>(f);
            for (int i = 0; i < p->ArrayDim; ++i) {
                if (*reinterpret_cast<UObject* const*>(reinterpret_cast<BYTE const*>(parent) + p->Offset + i * p->ElementSize) != child) continue;
                char const* const base = p->Name.GetName();
                std::string name = base ? base : "None";
                if (p->ArrayDim > 1) name += "[" + std::to_string(i) + "]";
                if (!(p->PropertyFlags & kTransientField)) return name;
                if (transient.empty()) transient = name;
            }
        }
    return transient;
}

bool MemberChain(UObject* o, AActor** holder, std::string* chain) {
    *holder = nullptr;
    chain->clear();
    UObject* steps[16];
    size_t n = 0;
    UObject* x = o;
    for (; x && !x->IsA(AActor::StaticClass()); x = x->Outer) {
        if (n == std::size(steps)) return false;
        steps[n++] = x;
    }
    if (!x || !n) return false;
    *holder = static_cast<AActor*>(x);
    std::string text;
    UObject* parent = x;
    for (size_t k = n; k-- > 0;) {
        std::string const field = FieldHolding(parent, steps[k]);
        if (field.empty()) return false;
        text += (text.empty() ? "" : ".") + field;
        parent = steps[k];
    }
    *chain = std::move(text);
    return true;
}

UObject* MemberAt(UObject* holder, std::string const& chain, bool make) {
    UObject* at = holder;
    UClass* const objectProperty = UObjectProperty::StaticClass();
    for (size_t start = 0; at;) {
        size_t const dot = chain.find('.', start);
        std::string step = chain.substr(start, dot == std::string::npos ? std::string::npos : dot - start);
        int index = 0;
        if (size_t const paren = step.find('('); paren != std::string::npos) {
            size_t const colon = step.find(':', paren);
            std::string const cls = colon == std::string::npos ? std::string() : step.substr(colon + 1, step.size() - colon - 2);
            index = atoi(step.c_str() + paren + 1);
            step.resize(paren);
            UProperty* const p = FindProperty(at, step);
            if (!p || !p->IsA(UArrayProperty::StaticClass()) || !static_cast<UArrayProperty*>(p)->Inner ||
                !static_cast<UArrayProperty*>(p)->Inner->IsA(objectProperty))
                return nullptr;
            auto const* const list = reinterpret_cast<TArray<UObject*> const*>(reinterpret_cast<BYTE const*>(at) + p->Offset);
            if (index < 0 || static_cast<unsigned>(index) >= list->Count()) return nullptr;
            UObject* const outer = at;
            at = list->GetData()[index];
            if (!at || ClassShortName(at) != cls) return nullptr;
            bool const owned = at->IsA(AActor::StaticClass()) && static_cast<AActor*>(at)->Owner == holder;
            if (at->Outer != outer && !owned) return nullptr;
            if (dot == std::string::npos) return at;
            start = dot + 1;
            continue;
        }
        if (size_t const bracket = step.find('['); bracket != std::string::npos) {
            index = atoi(step.c_str() + bracket + 1);
            step.resize(bracket);
        }
        UProperty* const p = FindProperty(at, step);
        if (!p || !p->IsA(objectProperty) || index < 0 || index >= p->ArrayDim) return nullptr;
        UObject* const outer = at;
        at = *reinterpret_cast<UObject* const*>(reinterpret_cast<BYTE const*>(at) + p->Offset + index * p->ElementSize);
        APawn* formOf = nullptr;
        if (AController* const form = step == "Controller" ? net::OurCompanionForm(&formOf) : nullptr; form && outer == formOf) {
            if (dot == std::string::npos) return form;
            at = form, start = dot + 1;
            continue;
        }
        if (!at && make && dot == std::string::npos && step == "m_pHackedSquad" && outer == holder && outer->IsA(ABioBaseSquad::StaticClass()))
            at = net::MakeHackedSquad(outer);
        bool const owned = at && at->IsA(AActor::StaticClass()) && static_cast<AActor*>(at)->Owner == holder;
        bool const paired = at && step == "Controller" && outer->IsA(APawn::StaticClass()) && at->IsA(AController::StaticClass()) &&
                            static_cast<AController*>(at)->Pawn == outer;
        if (at && at->Outer != outer && !owned && !paired) return nullptr;
        if (dot == std::string::npos) return at;
        start = dot + 1;
    }
    return nullptr;
}

namespace {
std::string ClassTagRef(AActor* a) {
    char const* tag = a->Tag.GetName();
    std::string const cls = ClassShortName(a);
    std::string members;
    if (a->IsA(ABioBaseSquad::StaticClass())) {
        auto const& list = static_cast<ABioBaseSquad*>(a)->Members;
        members = " members " + std::to_string(list.Count());
    }
    counters::Add("kismet: an actor named by its class and tag (no exact name)", cls, "%s owner %s%s", PathOf(a).c_str(),
                  a->Owner ? PathOf(a->Owner).c_str() : "None", members.c_str());
    return "spawned:" + cls + ":" + (tag ? tag : "None");
}
}

bool NamedSpawn(UObject* o) {
    if (!o || !o->IsA(AActor::StaticClass()) || IsLoadedActor(o)) return false;
    auto* const a = static_cast<AActor*>(o);
    return a->Name.Number == 0 && a->Owner && a->Owner->IsA(AWorldInfo::StaticClass());
}

namespace {
constexpr int kOwnedDepth = 4;
std::string ExactActorRefAt(AActor* a, int depth);
}

std::string ExactActorRef(AActor* a) { return ExactActorRefAt(a, 0); }

namespace {
std::string ExactActorRefAt(AActor* a, int depth) {
    if (!a) return {};
    if (IsLoadedActor(a) || NamedSpawn(a)) return "path:" + PathOf(a);
    uint64_t maker = 0;
    uint32_t pass = 0, n = 0;
    if (rec::MadeKeyOf(a, &maker, &pass, &n)) {
        char key[64];
        snprintf(key, sizeof key, "key:%016llx:%u:%u", static_cast<unsigned long long>(maker), pass, n);
        return key;
    }
    AActor* owner = nullptr;
    std::string chain;
    if (depth < kOwnedDepth && OwnedChain(a, &owner, &chain))
        if (std::string const of = ExactActorRefAt(owner, depth + 1); !of.empty()) return "owned:" + chain + "@" + of;
    return {};
}
}

std::string ActorRef(AActor* a) {
    if (!a) return {};
    std::string exact = ExactActorRef(a);
    return exact.empty() ? ClassTagRef(a) : exact;
}

bool OwnedChain(AActor* a, AActor** owner, std::string* chain) {
    *owner = nullptr;
    chain->clear();
    AActor* const o = a ? a->Owner : nullptr;
    if (!o || o == a) return false;
    if (o->IsA(AController::StaticClass()) && a->IsA(APawn::StaticClass())) return false;
    if (std::string field = FieldHolding(o, a); !field.empty()) {
        *owner = o, *chain = std::move(field);
        return true;
    }
    UClass* const objectProperty = UObjectProperty::StaticClass();
    for (UStruct* c = o->Class; c; c = static_cast<UStruct*>(c->SuperField))
        for (UField* f = c->Children; f; f = f->Next) {
            if (!f->IsA(objectProperty)) continue;
            auto* const p = static_cast<UProperty*>(f);
            if (p->ArrayDim != 1) continue;
            UObject* const sub = *reinterpret_cast<UObject* const*>(reinterpret_cast<BYTE const*>(o) + p->Offset);
            if (!sub || sub->Outer != o || sub->IsA(AActor::StaticClass())) continue;
            if (std::string field = FieldHolding(sub, a); !field.empty()) {
                std::string first = FieldHolding(o, sub);
                if (first.empty()) continue;
                *owner = o, *chain = first + "." + field;
                return true;
            }
        }
    return false;
}

namespace {
AActor* ResolveOwnedRef(std::string const& ref, AActor* (*resolve)(std::string const&));
}

AActor* ResolveNamedActorRef(std::string const& ref) {
    if (ref.rfind("path:", 0) == 0) return FindNamedActor(ref.substr(5));
    if (ref.rfind("owned:", 0) == 0) return ResolveOwnedRef(ref, &ResolveNamedActorRef);
    if (ref.rfind("key:", 0) != 0) return nullptr;
    unsigned long long maker = 0;
    unsigned pass = 0, n = 0;
    if (sscanf(ref.c_str() + 4, "%llx:%u:%u", &maker, &pass, &n) != 3) return nullptr;
    UObject* made = rec::FindMade(maker, pass, n);
    return made && made->IsA(AActor::StaticClass()) ? static_cast<AActor*>(made) : nullptr;
}

bool IsExactRef(std::string const& ref) {
    return ref.rfind("path:", 0) == 0 || ref.rfind("key:", 0) == 0 || ref.rfind("owned:", 0) == 0;
}

namespace {
AActor* ResolveOwnedRef(std::string const& ref, AActor* (*resolve)(std::string const&)) {
    size_t const at = ref.find('@');
    if (at == std::string::npos || at <= 6) return nullptr;
    AActor* const owner = resolve(ref.substr(at + 1));
    if (!owner) return nullptr;
    UObject* const o = MemberAt(owner, ref.substr(6, at - 6));
    return o && o->IsA(AActor::StaticClass()) ? static_cast<AActor*>(o) : nullptr;
}
}

namespace {
bool DeadPawn(AActor* a) {
    if (!a->IsA(ABioPawn::StaticClass())) return false;
    auto* behavior = static_cast<ABioPawn*>(a)->m_oBehavior;
    return behavior && behavior->m_bIsDead;
}
}

Spawned FindSpawned(uint64_t classTagHash) {
    Spawned found;
    APlayerController* pc = LocalPlayerController();
    AWorldInfo* world = pc ? pc->WorldInfo : nullptr;
    uint64_t maker = 0;
    uint32_t pass = 0, n = 0;
    auto level = [&](UObject* l) {
        if (!l || !l->IsA(ULevel::StaticClass())) return;
        auto const& actors = static_cast<ULevel*>(l)->Actors;
        for (unsigned i = 0; i < actors.Count(); ++i) {
            AActor* a = actors.GetData()[i];
            if (!a || a->bDeleteMe || IsLoadedActor(a) || NamedSpawn(a) || rec::MadeKeyOf(a, &maker, &pass, &n)) continue;
            char const* tag = a->Tag.GetName();
            if (record::PathHash(ClassShortName(a) + ":" + (tag ? tag : "None")) != classTagHash) continue;
            if (!ExactActorRef(a).empty()) continue;
            if (DeadPawn(a)) found.corpse = a, ++found.corpses;
            else found.living = a, ++found.lives;
        }
    };
    if (world) {
        level(world->Outer);
        for (unsigned i = 0; i < world->StreamingLevels.Count(); ++i)
            if (ULevelStreaming* l = world->StreamingLevels.GetData()[i]) level(l->LoadedLevel);
    }
    return found;
}

AActor* ResolveActorRef(std::string const& ref) {
    if (ref.rfind("path:", 0) == 0) return FindLevelActor(ref.substr(5));
    if (ref.rfind("key:", 0) == 0) {
        AActor* actor = ResolveNamedActorRef(ref);
        return actor && !actor->bDeleteMe ? actor : nullptr;
    }
    if (ref.rfind("owned:", 0) == 0) {
        AActor* actor = ResolveOwnedRef(ref, &ResolveActorRef);
        return actor && !actor->bDeleteMe ? actor : nullptr;
    }
    if (ref.rfind("spawned:", 0) != 0) return ref.empty() ? nullptr : FindLevelActor(ref);
    Spawned const found = FindSpawned(record::PathHash(ref.substr(8)));
    if (found.lives + found.corpses != 1) return nullptr;
    return found.lives ? found.living : found.corpse;
}

bool FireEventObject(UObject* event, UObject* originator, UObject* instigator, std::vector<int> const* outputs, bool pushTop) {
    auto* e = static_cast<USequenceEvent*>(event);
    if (!e || !e->ParentSequence) return false;
    using ActivateEventFn = void(UObject*, UObject*, UObject*, void*, unsigned long, unsigned long);
    auto* activate = reinterpret_cast<ActivateEventFn*>((*reinterpret_cast<void***>(e))[0x488 / 8]);
    TArray<int> indices;
    if (outputs)
        for (int index : *outputs) indices.Add(index);
    g_mirroring = true;
    activate(e, originator, instigator, outputs ? &indices : nullptr, pushTop ? 1 : 0, 0);
    g_mirroring = false;
    return true;
}

void ForEachLoadedOp(std::function<bool(USequenceOp*)> const& visit) {
    ForEachLoadedObject([&](USequenceObject* o) { return !o->IsA(USequenceOp::StaticClass()) || visit(static_cast<USequenceOp*>(o)); });
}

void ForEachActiveOp(std::function<bool(USequenceOp*)> const& visit) {
    APlayerController* pc = LocalPlayerController();
    UObject* level = pc && pc->WorldInfo ? LevelOf(pc->WorldInfo) : nullptr;
    if (!level) return;
    auto const& roots = *reinterpret_cast<TArray<USequence*> const*>(reinterpret_cast<BYTE const*>(level) + kLevelGameSequences);
    std::vector<USequence*> todo;
    std::unordered_set<USequence*> seen;
    auto push = [&](USequence* s) {
        while (s && s->IsA(USequenceReference::StaticClass())) s = static_cast<USequenceReference*>(s)->oSequenceReference;
        if (s && s->IsA(USequence::StaticClass()) && seen.insert(s).second) todo.push_back(s);
    };
    for (USequence* root : roots) push(root);
    while (!todo.empty()) {
        USequence* s = todo.back();
        todo.pop_back();
        for (unsigned i = 0; i < s->ActiveSequenceOps.Count(); ++i)
            if (USequenceOp* op = s->ActiveSequenceOps.GetData()[i]; op && !visit(op)) return;
        for (unsigned i = 0; i < s->NestedSequences.Count(); ++i) push(s->NestedSequences.GetData()[i]);
    }
}

void ForEachLoadedObject(std::function<bool(USequenceObject*)> const& visit) {
    APlayerController* pc = LocalPlayerController();
    AWorldInfo* world = pc ? pc->WorldInfo : nullptr;
    if (!world) return;
    AWorldInfo_execGetGameSequence_Parms root;
    CallFunction(world, L"GetGameSequence", &root, true);
    std::vector<USequence*> todo;
    std::unordered_set<USequence*> seen;
    auto push = [&](USequence* s) {
        if (s && seen.insert(s).second) todo.push_back(s);
    };
    if (root.ReturnValue && !visit(root.ReturnValue)) return;
    push(root.ReturnValue);
    while (!todo.empty()) {
        USequence* s = todo.back();
        todo.pop_back();
        for (unsigned i = 0; i < s->NestedSequences.Count(); ++i) push(s->NestedSequences.GetData()[i]);
        for (unsigned i = 0; i < s->SequenceObjects.Count(); ++i) {
            USequenceObject* o = s->SequenceObjects.GetData()[i];
            if (!o) continue;
            if (!visit(o)) return;
            if (o->IsA(USequenceReference::StaticClass())) {
                USequence* target = static_cast<USequenceReference*>(o)->oSequenceReference;
                if (target && !seen.count(target) && !visit(target)) return;
                push(target);
            }
            if (o->IsA(USequence::StaticClass())) push(static_cast<USequence*>(o));
        }
    }
}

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

void CmdOps(std::string const& cls) {
    std::wstring wide = FromUtf8(cls);
    auto matches = [&](UObject* o) { return cls.empty() || (o->Class && o->Class->GetName().Equals(wide.c_str())); };
    LARGE_INTEGER f, t0, t1, t2;
    QueryPerformanceFrequency(&f);
    QueryPerformanceCounter(&t0);
    std::unordered_set<UObject*> loaded;
    ForEachLoadedOp([&](USequenceOp* op) {
        if (matches(op)) loaded.insert(op);
        return true;
    });
    QueryPerformanceCounter(&t1);
    std::vector<UObject*> walked;
    auto& objects = *UObject::GObjObjects;
    for (unsigned i = 0; i < objects.Count(); ++i) {
        UObject* o = objects.GetData()[i];
        if (o && o->IsA(USequenceOp::StaticClass()) && matches(o) && PathOf(o).find("Default__") == std::string::npos) walked.push_back(o);
    }
    QueryPerformanceCounter(&t2);
    auto ms = [&](LARGE_INTEGER a, LARGE_INTEGER b) { return (b.QuadPart - a.QuadPart) * 1000.0 / f.QuadPart; };
    unsigned missing = 0, inLevels = 0;
    std::unordered_map<UObject*, unsigned> byParent;
    for (UObject* o : walked) {
        if (loaded.count(o)) continue;
        ++missing;
        if (PathOf(o).find(".TheWorld.") == std::string::npos) continue;
        ++inLevels;
        UObject* parent = static_cast<USequenceOp*>(o)->ParentSequence;
        if (!parent) Log("kismet ops:   in a level, not in the loaded sequences, no parent: %s", FullName(o).c_str());
        else ++byParent[parent];
    }
    for (auto const& [parent, count] : byParent)
        Log("kismet ops:   in a level, not in the loaded sequences: %u in %s", count, FullName(parent).c_str());
    Log("kismet ops%s%s: loaded sequences %zu (%.2f ms), walk %zu (%.1f ms), %u only in the walk (%u of them in levels)", cls.empty() ? "" : " ",
        cls.c_str(), loaded.size(), ms(t0, t1), walked.size(), ms(t1, t2), missing, inLevels);
}

void Command(std::string const& arg) {
    if (arg == "ops" || arg.rfind("ops ", 0) == 0) {
        CmdOps(arg.size() > 4 ? arg.substr(4) : "");
    } else if (arg.rfind("links ", 0) == 0) {
        UObject* target = EngineFindObject(arg.substr(6));
        if (!target || !target->IsA(USequenceOp::StaticClass())) return Log("kismet links: no op %s", arg.substr(6).c_str());
        auto* op = static_cast<USequenceOp*>(target);
        unsigned found = 0;
        ForEachLoadedOp([&](USequenceOp* from) {
            for (unsigned i = 0; i < from->OutputLinks.Count(); ++i) {
                auto const& out = from->OutputLinks.GetData()[i];
                for (unsigned k = 0; k < out.Links.Count(); ++k) {
                    auto const& link = out.Links.GetData()[k];
                    if (link.LinkedOp != op) continue;
                    int in = link.InputLinkIdx;
                    std::string inName = in >= 0 && in < static_cast<int>(op->InputLinks.Count()) ? ToUtf8(std::wstring_view(*op->InputLinks.GetData()[in].LinkDesc)) : "?";
                    std::string outName = out.LinkDesc.Length() ? ToUtf8(std::wstring_view(*out.LinkDesc)) : "?";
                    Log("kismet links: %s [%s] -> [%s] (activated %d times)", FullName(from).c_str(), outName.c_str(), inName.c_str(), from->ActivateCount);
                    ++found;
                }
            }
            return true;
        });
        Log("kismet links: %u into %s", found, FullName(op).c_str());
    } else if (arg.rfind("reaches ", 0) == 0) {
        char actorPath[512] = {}, classPath[256] = {};
        sscanf(arg.c_str() + 8, "%511s %255s", actorPath, classPath);
        UObject* cls = EngineFindObject(classPath);
        if (!cls || !cls->IsA(UClass::StaticClass())) return Log("kismet reaches: class not found");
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
            return Log("kismet reaches: %u of %u art placeables", reaching, placeables);
        }
        AActor* actor = FindLevelActor(actorPath);
        if (!actor) return Log("kismet reaches: actor not found");
        UObject* op = KismetReaches(actor, static_cast<UClass*>(cls));
        Log("kismet reaches: %s -> %s", actorPath, op ? FullName(op).c_str() : "none");
    } else if (arg == "log on") {
        g_ops.clear();
        g_byOp.clear();
        g_logging = true;
        Scan();
        g_levelsSignature = LevelsSignature();
        g_logged = 0;
        Log("kismet: log on (%zu actions watched)", g_ops.size());
    } else if (arg == "log off") {
        g_logging = false;
        Log("kismet: log off (%u activations logged)", g_logged);
    } else if (arg == "events") {
        auto& objects = *UObject::GObjObjects;
        unsigned fired = 0, total = 0;
        for (unsigned i = 0; i < objects.Count(); ++i) {
            UObject* o = objects.GetData()[i];
            if (!o || !o->IsA(USequenceEvent::StaticClass()) || FullName(o).find("Default__") != std::string::npos) continue;
            auto* e = static_cast<USequenceEvent*>(o);
            ++total;
            if (e->TriggerCount <= 0) continue;
            ++fired;
            Log("kismet event: %d %s%s", e->TriggerCount, FullName(e).c_str(), e->bEnabled ? "" : " (disabled)");
        }
        Log("kismet: %u of %u events have fired", fired, total);
    } else if (arg.rfind("actor ", 0) == 0) {
        std::string path = arg.substr(6);
        APlayerController* pc = LocalPlayerController();
        AWorldInfo* world = pc ? pc->WorldInfo : nullptr;
        if (!world) return Log("kismet actor: no world");
        UObject* outer = world->Outer;
        Log("kismet actor: world outer %s (level class %s, is level %d)", FullName(outer).c_str(), FullName(ULevel::StaticClass()).c_str(),
            outer && outer->IsA(ULevel::StaticClass()));
        if (outer && outer->IsA(ULevel::StaticClass())) Log("kismet actor:   %u actors", static_cast<ULevel*>(outer)->Actors.Count());
        for (unsigned i = 0; i < world->StreamingLevels.Count(); ++i) {
            ULevelStreaming* l = world->StreamingLevels.GetData()[i];
            UObject* level = l ? static_cast<UObject*>(l->LoadedLevel) : nullptr;
            if (!level) continue;
            Log("kismet actor:   streaming %s: %s, %u actors", FullName(l).c_str(), FullName(level).c_str(),
                level->IsA(ULevel::StaticClass()) ? static_cast<ULevel*>(level)->Actors.Count() : 0);
        }
        AActor* a = FindLevelActor(path);
        Log("kismet actor: %s -> %s", path.c_str(), a ? FullName(a).c_str() : "not found");
        if (a)
            for (unsigned i = 0; i < a->GeneratedEvents.Count(); ++i)
                if (UObject* e = a->GeneratedEvents.GetData()[i])
                    Log("kismet actor:   attached %s, leads to %s", FullName(e).c_str(), EventSignature(e).c_str());
    } else if (arg.rfind("activate ", 0) == 0) {
        char path[512] = {};
        int input = 0;
        sscanf(arg.c_str() + 9, "%511s %d", path, &input);
        UObject* o = FindObjectBySuffix(path);
        if (!o || !o->IsA(USequenceOp::StaticClass())) return Log("kismet: no sequence op %s", path);
        USequenceOp_execForceActivateInput_Parms parms;
        parms.InputIdx = input;
        CallFunction(o, L"ForceActivateInput", &parms, true);
        Log("kismet: activated input %d of %s", input, FullName(o).c_str());
    } else {
        Log("usage: kismet log on|off | kismet events | kismet activate <op path> [input] | kismet ops [class] | kismet reaches <actor> <class>");
    }
}

void Tick() {
    if (!g_logging) return;
    ULONGLONG now = GetTickCount64();
    uintptr_t sig = g_levelsSignature;
    if (now >= g_nextLevelsCheck) g_nextLevelsCheck = now + 250, sig = LevelsSignature();
    if (sig != g_levelsSignature) {
        g_levelsSignature = sig;
        LARGE_INTEGER f, t0, t1;
        QueryPerformanceFrequency(&f);
        QueryPerformanceCounter(&t0);
        Scan();
        QueryPerformanceCounter(&t1);
        double ms = (t1.QuadPart - t0.QuadPart) * 1000.0 / f.QuadPart;
        if (ms > 5) Log("kismet: activity log scan took %.1f ms", ms);
    }
    if (now >= g_nextDiff) {
        g_nextDiff = now + 100;
        Diff();
    }
}

}
