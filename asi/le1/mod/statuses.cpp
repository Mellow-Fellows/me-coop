// Copyright © 2026 Konstantin Köppe and Dominik König (Mellow Fellows) and contributors (see CONTRIBUTORS)
// SPDX-License-Identifier: LicenseRef-MellowFellows-Noncommercial-1.0
// See LICENSE.md.
#include "statuses.hpp"

#include <windows.h>

#include <algorithm>
#include <cstring>
#include <map>
#include <set>
#include <string>
#include <vector>

#include "LESDK/Headers.hpp"
#include "common/construct.hpp"
#include "common/engine.hpp"
#include "core/base/log.hpp"
#include "core/base/objref.hpp"
#include "core/base/reflect.hpp"
#include "core/base/wire.hpp"
#include "core/base/makename.hpp"
#include "casts.hpp"
#include "core/base/counters.hpp"
#include "net.hpp"

using namespace mecoop;

namespace statuses {
namespace {

constexpr uint8_t kTimed = 1, kFrame = 3;
constexpr int kTimeout = 1;
constexpr uint64_t kNative = 0x1000;

bool g_off = false;

struct RawArray {
    BYTE* data;
    int count;
    int max;
};

BYTE* Resize(BYTE* data, size_t bytes) {
    if (!bytes) {
        if (data) sdkFree(data);
        return nullptr;
    }
    return static_cast<BYTE*>(data ? sdkRealloc(data, static_cast<DWORD>(bytes)) : sdkMalloc(static_cast<DWORD>(bytes)));
}

UBioGameProperty* AsProperty(UObject* o) {
    return o && o->IsA(UBioGameProperty::StaticClass()) ? static_cast<UBioGameProperty*>(o) : nullptr;
}

bool Timed(UBioGameProperty const* gp) {
    return gp->m_ePropertyType == kTimed || gp->m_ePropertyType == kFrame;
}

APawn* PawnOf(UObject* manager, UObject* target, bool* onBehavior) {
    *onBehavior = false;
    if (target && target->IsA(APawn::StaticClass())) return static_cast<APawn*>(target);
    UObject* b = target && target->IsA(UBioActorBehavior::StaticClass()) ? target : nullptr;
    if (b) *onBehavior = true;
    if (!b && manager && manager->Outer && manager->Outer->IsA(UBioActorBehavior::StaticClass())) b = manager->Outer;
    AActor* const owner = b ? static_cast<UBioActorBehavior*>(b)->Owner : nullptr;
    return owner && owner->IsA(APawn::StaticClass()) ? static_cast<APawn*>(owner) : nullptr;
}

UBioGamePropertyManager* ManagerOf(APawn* pawn) {
    UBioBaseComponent* const c = pawn ? pawn->oBioComponent : nullptr;
    return c && c->IsA(UBioActorBehavior::StaticClass()) ? static_cast<UBioActorBehavior*>(c)->m_oAppliedGameProperties : nullptr;
}

bool TimeoutOf(UObject* manager, UBioGameProperty const* gp, float* left) {
    auto* const m = manager && manager->IsA(UBioGamePropertyManager::StaticClass()) ? static_cast<UBioGamePropertyManager*>(manager) : nullptr;
    UBioGamePropertyTimer* const t = m ? m->m_oRegisteredGPs : nullptr;
    float sum = 0;
    for (int i = t ? static_cast<int>(t->m_aTimedGPs.Count()) - 1 : -1; i >= 0; --i) {
        FBioGPTimingData const& e = t->m_aTimedGPs.GetData()[i];
        sum += e.fTime;
        if (e.oGP == gp && e.eTimingType == kTimeout) return *left = sum, true;
    }
    return *left = 0, false;
}

char const* NameText(SFXName const& n) {
    char const* const s = n.GetName();
    return s ? s : "None";
}

std::string Short(UObject const* o) {
    if (!o) return "None";
    std::string const full = FullName(o);
    size_t const dot = full.find_last_of(". ");
    return dot == std::string::npos ? full : full.substr(dot + 1);
}

std::string ClassPath(UClass const* c) {
    std::string const full = FullName(c);
    size_t const space = full.find(' ');
    return space == std::string::npos ? full : full.substr(space + 1);
}

bool InGraph(UObject const* o) {
    return o->IsA(UBioGameProperty::StaticClass()) || o->IsA(UBioGameEffect::StaticClass()) || o->IsA(UBioGamePropertyConditional::StaticClass()) ||
           o->IsA(UBioGamePropertyEventSet::StaticClass());
}

std::set<std::string> g_skippedSaid;
void Skipped(UObject const* o, UProperty* p, char const* why) {
    std::string const key = ClassPath(o->Class) + "." + NameText(p->Name);
    if (!g_skippedSaid.insert(key).second) return;
    Log("statuses: a field not carried: %s (%s): %s", key.c_str(), PropertyKind(p).c_str(), why);
}

void Describe(APawn* holder, UObject* o, proto::ObjectRef& ref) {
    if (net::DescribeItemRef(holder, o, ref) || net::DescribeControllerRef(o, ref)) return;
    net::DescribeObjectRef(o, ref);
}

bool Dying(UObject* o, proto::ObjectRef const& ref) {
    if (o->IsA(AActor::StaticClass()) && static_cast<AActor*>(o)->bDeleteMe) return true;
    for (UObject* x = o->Outer; x; x = x->Outer) {
        if (x->IsA(AActor::StaticClass())) {
            if (static_cast<AActor*>(x)->bDeleteMe) return true;
            break;
        }
        if (x->IsA(UBioActorBehavior::StaticClass()))
            if (AActor* const owner = static_cast<UBioActorBehavior*>(x)->Owner; owner && owner->bDeleteMe) return true;
    }
    switch (ref.kind) {
        case proto::RefKind::MemberOf: {
            size_t const space = ref.path.find(' ');
            proto::ObjectRef holderRef{ref.id ? proto::RefKind::Actor : proto::RefKind::Level, ref.id,
                                       ref.id || space == std::string::npos ? std::string() : ref.path.substr(space + 1), 0};
            UObject* const h = net::ResolveRef(holderRef);
            return h && h->IsA(AActor::StaticClass()) && static_cast<AActor*>(h)->bDeleteMe;
        }
        case proto::RefKind::ItemOf:
        case proto::RefKind::ModOf:
        case proto::RefKind::ControllerOf:
        case proto::RefKind::WeaponOf:
        case proto::RefKind::WeaponDamageOf: {
            proto::ObjectRef holderRef = ref;
            holderRef.kind = ref.id ? proto::RefKind::Actor : proto::RefKind::Level;
            holderRef.place = 0;
            UObject* const h = net::ResolveRef(holderRef);
            return h && h->IsA(AActor::StaticClass()) && static_cast<AActor*>(h)->bDeleteMe;
        }
        default: return false;
    }
}

struct Writer {
    proto::StatusPut& out;
    APawn* holder;
    Writer(proto::StatusPut& m, APawn* pawn) : out(m), holder(pawn) {}
    std::vector<UObject*> objects;
    std::map<UObject*, int> index;
    std::string why;

    int Node(UObject* o) {
        if (auto it = index.find(o); it != index.end()) return it->second;
        if (objects.size() >= proto::kMaxGpNodes) return why = "past the graph's nodes", -1;
        index[o] = static_cast<int>(objects.size());
        objects.push_back(o);
        return static_cast<int>(objects.size()) - 1;
    }

    bool Value(UObject* owner, UProperty* p, BYTE const* at, proto::GpValue& v) {
        std::string const kind = PropertyKind(p);
        if (kind == "IntProperty") return v.kind = proto::GpValueKind::Int, v.number = *reinterpret_cast<int32_t const*>(at), true;
        if (kind == "StringRefProperty") return v.kind = proto::GpValueKind::StrRef, v.number = *reinterpret_cast<int32_t const*>(at), true;
        if (kind == "FloatProperty") return v.kind = proto::GpValueKind::Float, v.v[0] = *reinterpret_cast<float const*>(at), true;
        if (kind == "ByteProperty") return v.kind = proto::GpValueKind::Byte, v.number = *at, true;
        if (kind == "BoolProperty") {
            v.kind = proto::GpValueKind::Bool;
            v.number = (*reinterpret_cast<DWORD const*>(at) & static_cast<UBoolProperty*>(p)->BitMask) ? 1 : 0;
            return true;
        }
        if (kind == "NameProperty") {
            SFXName const& n = *reinterpret_cast<SFXName const*>(at);
            return v.kind = proto::GpValueKind::Name, v.text = NameText(n), v.number = n.Number, true;
        }
        if (kind == "StrProperty") {
            auto const* const s = reinterpret_cast<RawArray const*>(at);
            v.kind = proto::GpValueKind::Str;
            for (int i = 0; s->data && i < s->count; ++i) {
                wchar_t const c = reinterpret_cast<wchar_t const*>(s->data)[i];
                if (c) v.text += static_cast<char>(c < 128 ? c : '?');
            }
            return true;
        }
        if (kind == "StructProperty") {
            UStruct* const st = static_cast<UStructProperty*>(p)->Struct;
            if (!st || strcmp(NameText(st->Name), "Vector") != 0) return Skipped(owner, p, "a struct other than a vector"), false;
            v.kind = proto::GpValueKind::Vector;
            std::memcpy(v.v, at, sizeof v.v);
            return true;
        }
        if (kind == "ObjectProperty" || kind == "ComponentProperty" || kind == "ClassProperty") {
            UObject* const o = *reinterpret_cast<UObject* const*>(at);
            if (!o) return v.kind = proto::GpValueKind::None, true;
            if (InGraph(o)) {
                int const n = Node(o);
                if (n < 0) return false;
                return v.kind = proto::GpValueKind::Node, v.number = n, true;
            }
            v.kind = proto::GpValueKind::Ref;
            Describe(holder, o, v.ref);
            if (Dying(o, v.ref)) {
                counters::Add("statuses host: a status's reference to an actor being destroyed, carried as None", NameText(owner->Class->Name), "%s",
                              NameText(p->Name));
                v.ref = {};
                v.kind = proto::GpValueKind::None;
            }
            return true;
        }
        return Skipped(owner, p, "a kind the record doesn't carry"), false;
    }

    void Fields(UObject* o, proto::GpNode& node) {
        node.cls = ClassPath(o->Class);
        UClass* const propertyClass = UProperty::StaticClass();
        UClass* const objectClass = UObject::StaticClass();
        for (UStruct* c = o->Class; c && c != objectClass; c = static_cast<UStruct*>(c->SuperField))
            for (UField* f = c->Children; f; f = f->Next) {
                if (!f->IsA(propertyClass)) continue;
                auto* const p = static_cast<UProperty*>(f);
                if (p->PropertyFlags & kNative) continue;
                if (node.fields.size() >= proto::kMaxGpFields) return void(why = "past a node's fields");
                proto::GpField field;
                field.name = NameText(p->Name);
                BYTE* const base = reinterpret_cast<BYTE*>(o) + p->Offset;
                bool ok = true;
                if (PropertyKind(p) == "ArrayProperty") {
                    field.array = true;
                    UProperty* const inner = static_cast<UArrayProperty*>(p)->Inner;
                    auto const* const a = reinterpret_cast<RawArray const*>(base);
                    if (!inner || a->count > static_cast<int>(proto::kMaxGpValues)) {
                        if (!inner) Skipped(o, p, "an array with no inner property");
                        else why = "past a field's values";
                        continue;
                    }
                    for (int i = 0; ok && i < a->count; ++i) {
                        proto::GpValue v;
                        ok = Value(o, inner, a->data + i * inner->ElementSize, v);
                        if (ok) field.values.push_back(std::move(v));
                    }
                } else {
                    for (int i = 0; ok && i < p->ArrayDim && i < static_cast<int>(proto::kMaxGpValues); ++i) {
                        proto::GpValue v;
                        ok = Value(o, p, base + i * p->ElementSize, v);
                        if (ok) field.values.push_back(std::move(v));
                    }
                }
                if (ok) node.fields.push_back(std::move(field));
                if (!why.empty()) return;
            }
    }

    bool Write(UBioGameProperty* gp) {
        Node(gp);
        for (size_t i = 0; i < objects.size() && why.empty(); ++i) {
            out.nodes.emplace_back();
            Fields(objects[i], out.nodes.back());
        }
        return why.empty();
    }
};

struct Sent {
    ObjRef<UObject> gp;
    uint32_t key = 0;
};
std::map<UObject*, Sent> g_sent;
uint32_t g_nextKey = 1;

uint32_t KeyOf(UBioGameProperty* gp) {
    Sent& s = g_sent[gp];
    if (!s.gp.Held() || s.key == 0) s.gp = gp, s.key = g_nextKey++;
    return s.key;
}

void Record(UBioGameProperty* gp, APawn* pawn, bool onBehavior, UObject* target, bool removed) {
    proto::StatusPut m{};
    net::DescribeActorRef(pawn, m.target);
    if (m.target.kind == proto::RefKind::None && removed)
        return counters::Add("statuses host: a take-off on a pawn player 2 can't name (gone), not sent", NameText(gp->m_nmGamePropertyName));
    if (m.target.kind == proto::RefKind::None) {
        counters::Add("statuses host: WARNING a status on a pawn player 2 can't name", NameText(gp->m_nmGamePropertyName));
        Log("statuses host: WARNING %s on %s: a pawn player 2 can't name, not sent", NameText(gp->m_nmGamePropertyName), Short(pawn).c_str());
        return net::Diverged("a status on a pawn player 2 can't name (statuses)");
    }
    m.behavior = onBehavior;
    if (!removed && target && target != pawn && !onBehavior) {
        Describe(pawn, target, m.on);
        if (m.on.kind == proto::RefKind::None) {
            counters::Add("statuses host: WARNING a status's target player 2 can't name", NameText(gp->m_nmGamePropertyName), "%s", Short(target).c_str());
            Log("statuses host: WARNING %s on %s: its target %s player 2 can't name, not sent", NameText(gp->m_nmGamePropertyName), Short(pawn).c_str(),
                FullName(target).c_str());
            return net::Diverged("a status's target player 2 can't name (statuses)");
        }
    }
    m.removed = removed;
    m.key = KeyOf(gp);
    m.name = NameText(gp->m_nmGamePropertyName);
    m.group = gp->m_nGamePropertyGroup;
    m.duration = gp->m_fDuration;
    Writer w{m, pawn};
    if (!removed && !w.Write(gp)) {
        counters::Add("statuses host: WARNING a status the record can't carry", m.name, "%s", w.why.c_str());
        Log("statuses host: WARNING %s on %s: the record can't carry it (%s): not sent", m.name.c_str(), Short(pawn).c_str(), w.why.c_str());
        return net::Diverged("a status the record can't carry (statuses)");
    }
    if (!net::StampStatus(m)) {
        if (removed) return counters::Add("statuses host: a take-off between worlds (no pass stream position), not sent", m.name);
        counters::Add("statuses host: WARNING a status not stamped", m.name);
        Log("statuses host: WARNING %s on %s %s: not stamped (no pass stream position)", m.name.c_str(), Short(pawn).c_str(), removed ? "taken off" : "put");
        return net::Diverged("a status not stamped for player 2 (statuses)");
    }
    counters::Add(removed ? "statuses host: a status's take-off sent" : "statuses host: a status sent", m.name, "key %u on %s, %zu nodes", m.key,
                  Short(pawn).c_str(), m.nodes.size());
}

uint32_t SentKey(UBioGameProperty* gp) {
    auto it = g_sent.find(gp);
    return it != g_sent.end() && it->second.gp.Held() ? it->second.key : 0;
}

UBioGameProperty* g_applying = nullptr;
struct Made {
    std::vector<ObjRef<UObject>> nodes;
    struct On {
        ObjRef<APawn> pawn;
        ObjRef<UObject> target;
    };
    std::vector<On> targets;
    On* Find(APawn* pawn) {
        for (On& o : targets)
            if (o.pawn.Held() == pawn) return &o;
        return nullptr;
    }
};
std::map<uint32_t, Made> g_made;

bool HoldsHackAI(Made const& made) {
    for (auto const& n : made.nodes)
        if (UObject* const o = n.Held(); o && o->Class && o->Class->Name.GetName() && !strcmp(o->Class->Name.GetName(), "BioGameEffectHackAI")) return true;
    return false;
}
std::string SquadText(APawn* pawn) {
    UBioBaseComponent* const c = pawn ? pawn->oBioComponent : nullptr;
    ABioBaseSquad* const squad = c && c->IsA(UBioPawnBehavior::StaticClass()) ? static_cast<UBioPawnBehavior*>(c)->Squad : nullptr;
    return squad ? Short(squad) : "None";
}

std::map<UObject const*, ObjRef<UObject>> g_refused;

UBioGameProperty* CopyOf(uint32_t key) {
    auto it = g_made.find(key);
    return it != g_made.end() && !it->second.nodes.empty() ? AsProperty(it->second.nodes[0].Held()) : nullptr;
}

bool Refused(UObject const* gp) {
    auto it = g_refused.find(gp);
    return it != g_refused.end() && it->second.Held() == gp;
}
unsigned g_madeCount = 0;

uint64_t Place(std::string const& text) {
    return mecoop::wire::PathHash("statuses " + text);
}

void Loud(proto::StatusPut const& m, char const* why) {
    counters::Add("statuses: WARNING a host's status not made here", m.name, "key %u: %s", m.key, why);
    Log("statuses: WARNING the host's %s (key %u, group %d) not made here: %s", m.name.c_str(), m.key, m.group, why);
    net::Diverged("a host's status not made on player 2 (statuses)", Place(m.name + " not made: " + why));
}

uint32_t CopyKeyOf(UObject const* gp) {
    for (auto const& [key, made] : g_made)
        if (!made.nodes.empty() && made.nodes[0].Held() == gp) return key;
    return 0;
}

constexpr uintptr_t kTimerRunOutRva = 0xb82b43;
bool g_takingOff = false;

struct Held {
    ObjRef<UObject> manager, gp;
    ULONGLONG since = 0;
};
std::map<std::pair<UObject const*, UObject const*>, Held> g_held;

Held* HoldOf(UObject const* manager, UObject const* gp) {
    auto it = g_held.find({manager, gp});
    if (it == g_held.end()) return nullptr;
    if (it->second.manager.Held() == manager && it->second.gp.Held() == gp) return &it->second;
    g_held.erase(it);
    return nullptr;
}

void HoldEnded(UObject* manager, UObject* gp, char const* name, uint32_t key, APawn* pawn, char const* by) {
    Held* const h = HoldOf(manager, gp);
    if (!h) return;
    ULONGLONG const since = h->since;
    g_held.erase({manager, gp});
    counters::Add("statuses: a copy held at its end here, ended by the host's", by);
    Log("statuses: the host's %s (key %u) on %s: held at 0 s for %llu ms since it ran out here, ended by the host's %s", name, key, Short(pawn).c_str(),
        static_cast<unsigned long long>(GetTickCount64() - since), by);
}

void Hold(UObject* manager, UBioGameProperty* gp, uint32_t key, APawn* pawn) {
    auto* const m = manager && manager->IsA(UBioGamePropertyManager::StaticClass()) ? static_cast<UBioGamePropertyManager*>(manager) : nullptr;
    UBioGamePropertyTimer* const t = m ? m->m_oRegisteredGPs : nullptr;
    float left = 0;
    if (t && !TimeoutOf(manager, gp, &left)) {
        UBioGamePropertyTimer_execInsertGameProperty_Parms p{};
        p.oGP = gp;
        p.fTime = 0;
        p.eTimingType = kTimeout;
        p.bFrameTicked = gp->m_ePropertyType == kFrame;
        CallFunction(t, L"InsertGameProperty", &p, true);
    }
    bool const fresh = !HoldOf(manager, gp);
    if (fresh) g_held[{manager, gp}] = {manager, gp, GetTickCount64()};
    if (!TimeoutOf(manager, gp, &left)) {
        counters::Add("statuses: WARNING a copy held at its end not put back in its timer", NameText(gp->m_nmGamePropertyName));
        Log("statuses: WARNING the host's %s (key %u) on %s ran out here and is held, but its timer entry wasn't put back", NameText(gp->m_nmGamePropertyName),
            key, Short(pawn).c_str());
        return net::Diverged("a held status copy not put back in its timer (statuses)", Place(std::string(NameText(gp->m_nmGamePropertyName)) + " not held"));
    }
    if (!fresh) return;
    counters::Add("statuses: a copy held at its end here (its end is the host's take-off)", NameText(gp->m_nmGamePropertyName));
    Log("statuses: the host's %s (key %u) on %s ran out here: held at 0 s until the host's take-off", NameText(gp->m_nmGamePropertyName), key,
        Short(pawn).c_str());
}

bool WriteValue(UObject* owner, UProperty* p, BYTE* at, proto::GpValue const& v, std::vector<UObject*> const& made, proto::StatusPut const& m) {
    switch (v.kind) {
        case proto::GpValueKind::None: *reinterpret_cast<UObject**>(at) = nullptr; return true;
        case proto::GpValueKind::Int:
        case proto::GpValueKind::StrRef: *reinterpret_cast<int32_t*>(at) = v.number; return true;
        case proto::GpValueKind::Float: *reinterpret_cast<float*>(at) = v.v[0]; return true;
        case proto::GpValueKind::Byte: *at = static_cast<BYTE>(v.number); return true;
        case proto::GpValueKind::Bool: {
            DWORD const mask = static_cast<UBoolProperty*>(p)->BitMask;
            auto* const d = reinterpret_cast<DWORD*>(at);
            *d = v.number ? (*d | mask) : (*d & ~mask);
            return true;
        }
        case proto::GpValueKind::Name: *reinterpret_cast<SFXName*>(at) = MakeName(v.text, v.number); return true;
        case proto::GpValueKind::Vector: std::memcpy(at, v.v, sizeof v.v); return true;
        case proto::GpValueKind::Str: {
            auto* const s = reinterpret_cast<RawArray*>(at);
            int const n = v.text.empty() ? 0 : static_cast<int>(v.text.size()) + 1;
            s->data = Resize(s->data, n * sizeof(wchar_t));
            for (int i = 0; i + 1 < n; ++i) reinterpret_cast<wchar_t*>(s->data)[i] = static_cast<wchar_t>(v.text[i]);
            if (n) reinterpret_cast<wchar_t*>(s->data)[n - 1] = 0;
            s->count = s->max = n;
            return true;
        }
        case proto::GpValueKind::Node:
            if (v.number < 0 || static_cast<size_t>(v.number) >= made.size()) return false;
            *reinterpret_cast<UObject**>(at) = made[v.number];
            return true;
        case proto::GpValueKind::Ref: {
            UObject* const o = net::ResolveRef(v.ref);
            *reinterpret_cast<UObject**>(at) = o;
            if (o) return true;
            if (v.ref.kind == proto::RefKind::ControllerOf) {
                proto::ObjectRef pawnRef = v.ref;
                pawnRef.kind = v.ref.id ? proto::RefKind::Actor : proto::RefKind::Level;
                if (net::ResolveRef(pawnRef)) {
                    counters::Add("statuses: a host's status's controller: its pawn has none here, the field None", m.name, "%s.%s", Short(owner).c_str(),
                                  NameText(p->Name));
                    return true;
                }
            }
            counters::Add("statuses: WARNING a reference in a host's status not found here", m.name, "%s.%s: %s", Short(owner).c_str(),
                          NameText(p->Name), v.ref.path.c_str());
            Log("statuses: WARNING the host's %s: %s's %s names %s (kind %u id %u), not here", m.name.c_str(), Short(owner).c_str(), NameText(p->Name),
                v.ref.path.c_str(), static_cast<unsigned>(v.ref.kind), v.ref.id);
            net::Diverged("a reference in a host's status not found on player 2 (statuses)",
                          Place(m.name + " ref " + NameText(owner->Class->Name) + "." + NameText(p->Name)));
            return true;
        }
    }
    return false;
}

bool WriteFields(UObject* o, proto::GpNode const& node, std::vector<UObject*> const& made, proto::StatusPut const& m, std::string& why) {
    for (proto::GpField const& f : node.fields) {
        UProperty* const p = FindProperty(o, f.name);
        if (!p) return why = "no field " + f.name + " here", false;
        BYTE* const base = reinterpret_cast<BYTE*>(o) + p->Offset;
        if (f.array) {
            UProperty* const inner = PropertyKind(p) == "ArrayProperty" ? static_cast<UArrayProperty*>(p)->Inner : nullptr;
            if (!inner) return why = "field " + f.name + " not an array here", false;
            auto* const a = reinterpret_cast<RawArray*>(base);
            int const n = static_cast<int>(f.values.size());
            a->data = Resize(a->data, static_cast<size_t>(n) * inner->ElementSize);
            if (n) std::memset(a->data, 0, static_cast<size_t>(n) * inner->ElementSize);
            a->count = a->max = n;
            for (int i = 0; i < n; ++i)
                if (!WriteValue(o, inner, a->data + i * inner->ElementSize, f.values[i], made, m)) return why = "a value of " + f.name, false;
        } else {
            for (size_t i = 0; i < f.values.size() && static_cast<int>(i) < p->ArrayDim; ++i)
                if (!WriteValue(o, p, base + i * p->ElementSize, f.values[i], made, m)) return why = "a value of " + f.name, false;
        }
    }
    return true;
}

UBioGameProperty* Make(proto::StatusPut const& m, APawn* pawn, std::vector<UObject*>& made, std::string& why) {
    UBioBaseComponent* const c = pawn->oBioComponent;
    UObject* const container = c && c->IsA(UBioActorBehavior::StaticClass()) ? static_cast<UObject*>(static_cast<UBioActorBehavior*>(c)->m_oGameProperties) : nullptr;
    if (!container) return why = "the pawn has no property container", nullptr;
    made.clear();
    for (size_t i = 0; i < m.nodes.size(); ++i) {
        UObject* const cls = EngineFindObject(m.nodes[i].cls);
        if (!cls || !cls->IsA(UClass::StaticClass())) return why = "no class " + m.nodes[i].cls + " here", nullptr;
        char name[64];
        snprintf(name, sizeof name, "MECoopStatus_%u_%u_%zu", m.key, g_madeCount, i);
        UObject* const o = ConstructObject(static_cast<UClass*>(cls), i == 0 ? container : made[0], name);
        if (!o) return why = "its object not made", nullptr;
        made.push_back(o);
    }
    ++g_madeCount;
    for (size_t i = 0; i < m.nodes.size(); ++i)
        if (!WriteFields(made[i], m.nodes[i], made, m, why)) return nullptr;
    return made.empty() ? nullptr : AsProperty(made[0]);
}

void PutLine(char const* side, APawn* pawn, UBioGameProperty* gp, uintptr_t callerRva, char const* outcome, float left) {
    Log("statuses: %s put on %s (id %u): %s group %d type %u for %.2f s (power %.2f) by rva 0x%llx: %s, %.2f s left", side, Short(pawn).c_str(),
        net::QuietActorId(pawn), NameText(gp->m_nmGamePropertyName), gp->m_nGamePropertyGroup, static_cast<unsigned>(gp->m_ePropertyType), gp->m_fDuration,
        gp->m_fPower, static_cast<unsigned long long>(callerRva), outcome, left);
}

}

namespace {
std::vector<UBioGameProperty*> g_adding;
}
bool Adding() { return !g_adding.empty(); }
void FrameStart() { g_adding.clear(); }

bool OnPropertyAdd(UObject* manager, UObject* property, UObject* target, uintptr_t callerRva, bool before) {
    UBioGameProperty* const gp = AsProperty(property);
    if (!gp || !Timed(gp)) return true;
    bool onBehavior = false;
    APawn* const pawn = PawnOf(manager, target, &onBehavior);
    if (!pawn) return true;
    bool const client = net::ClientInSession();
    if (before) {
        if (!client) g_adding.push_back(gp);
        if (!client || g_off) return true;
        if (gp == g_applying) return true;
        counters::Add("statuses: our own status put on a pawn not made (the host's record brings it)", NameText(gp->m_nmGamePropertyName), "rva 0x%llx",
                      static_cast<unsigned long long>(callerRva));
        PutLine("our own", pawn, gp, callerRva, "refused (the host's)", 0);
        g_refused[gp] = gp;
        return false;
    }
    if (auto const it = std::find(g_adding.begin(), g_adding.end(), gp); it != g_adding.end()) g_adding.erase(it, g_adding.end());
    float left = 0;
    bool const took = TimeoutOf(manager, gp, &left);
    if (client) {
        PutLine(gp == g_applying ? "the host's" : "our own", pawn, gp, callerRva, took ? "took" : "not taken", left);
        return true;
    }
    PutLine("our", pawn, gp, callerRva, took ? "took" : "not taken", left);
    if (took && !g_off && net::HostPartnerInOurWorld()) Record(gp, pawn, onBehavior, target, false);
    return true;
}

bool OnPropertyRemove(UObject* manager, UObject* property, UObject* target, uintptr_t callerRva, bool before) {
    UBioGameProperty* const gp = AsProperty(property);
    if (!gp || !Timed(gp)) return true;
    bool onBehavior = false;
    APawn* const pawn = PawnOf(manager, target, &onBehavior);
    if (!pawn) return true;
    bool const client = net::ClientInSession();
    float left = 0;
    if (before) {
        if (!client || g_off) return true;
        if (callerRva == kTimerRunOutRva && !g_takingOff)
            if (uint32_t const key = CopyKeyOf(gp)) return Hold(manager, gp, key, pawn), false;
        if (!Refused(gp)) return true;
        counters::Add("statuses: our own status's take-off not made (never put on: the host's record brings both)", NameText(gp->m_nmGamePropertyName),
                      "rva 0x%llx", static_cast<unsigned long long>(callerRva));
        return false;
    }
    if (client) g_held.erase({manager, gp});
    bool const was = !TimeoutOf(manager, gp, &left);
    Log("statuses: %s taken off %s (id %u): %s group %d by rva 0x%llx%s", client ? "the host's" : "our", Short(pawn).c_str(), net::QuietActorId(pawn),
        NameText(gp->m_nmGamePropertyName), gp->m_nGamePropertyGroup, static_cast<unsigned long long>(callerRva), was ? "" : " (an entry still there)");
    if (!client && !g_off && net::HostPartnerInOurWorld() && SentKey(gp)) Record(gp, pawn, onBehavior, target, true);
    return true;
}

void Apply(proto::StatusPut const& m) {
    if (m.stasis) return casts::ApplyStasisEnd(m);
    if (g_off) return counters::Add("statuses: test off: a host's status not put here", m.name);
    AActor* const actor = static_cast<AActor*>(net::ResolveRef(m.target));
    APawn* const pawn = actor && actor->IsA(APawn::StaticClass()) && !actor->bDeleteMe ? static_cast<APawn*>(actor) : nullptr;
    UBioBaseComponent* const behavior = pawn ? pawn->oBioComponent : nullptr;
    UBioGamePropertyManager* const manager =
        behavior && behavior->IsA(UBioActorBehavior::StaticClass()) ? static_cast<UBioActorBehavior*>(behavior)->m_oAppliedGameProperties : nullptr;
    float left = 0;
    if (m.removed) {
        if (!manager) return counters::Add("statuses: a host's take-off on a pawn not here (gone)", m.name);
        auto it = g_made.find(m.key);
        UBioGameProperty* const gp = CopyOf(m.key);
        if (!gp || !TimeoutOf(manager, gp, &left)) return counters::Add("statuses: a host's take-off of a status not on here", m.name);
        Made::On* const on = it->second.Find(pawn);
        if (!on) return Loud(m, "our copy is on this pawn, but not put there by the host's record");
        UObject* const target = on->target.Held();
        if (!target) return Loud(m, "the target our copy was put on is gone, so its take-off can't run");
        UBioGamePropertyManager_execUnapplyGameProperty_Parms u{};
        u.pGP = gp;
        u.pTarget = target;
        bool const hack = HoldsHackAI(it->second);
        std::string const squadBefore = hack ? SquadText(pawn) : std::string();
        HoldEnded(manager, gp, m.name.c_str(), m.key, pawn, "take-off");
        g_takingOff = true;
        bool const called = CallFunction(manager, L"UnapplyGameProperty", &u, true);
        g_takingOff = false;
        if (hack)
            Log("statuses: a hack's squad: the host's take-off of %s (key %u) on %s: its squad %s before, %s after", m.name.c_str(), m.key, Short(pawn).c_str(),
                squadBefore.c_str(), SquadText(pawn).c_str());
        if (!called) return Loud(m, "the manager's take-off not called");
        if (TimeoutOf(manager, gp, &left)) return Loud(m, "our copy stayed on after the host's take-off");
        it->second.targets.erase(it->second.targets.begin() + (on - it->second.targets.data()));
        return counters::Add("statuses: a host's status taken off", m.name, "key %u on %s", m.key, Short(pawn).c_str());
    }
    if (!pawn) return Loud(m, "its pawn not here");
    if (!manager) return Loud(m, "its pawn has no behaviour here");
    UObject* target = m.behavior ? static_cast<UObject*>(behavior) : static_cast<UObject*>(pawn);
    if (m.on.kind != proto::RefKind::None && !(target = net::ResolveRef(m.on))) return Loud(m, "its target not here");
    UBioGameProperty* gp = CopyOf(m.key);
    bool const again = gp != nullptr;
    std::string why;
    if (!gp) {
        std::vector<UObject*> made;
        gp = Make(m, pawn, made, why);
        if (!gp) return Loud(m, why.c_str());
        Made& kept = g_made[m.key];
        kept.nodes.clear();
        for (UObject* o : made) kept.nodes.emplace_back(o);
    } else {
        std::vector<UObject*> made;
        for (auto const& n : g_made[m.key].nodes) made.push_back(n.Held());
        if (made.size() != m.nodes.size() || std::find(made.begin(), made.end(), nullptr) != made.end()) return Loud(m, "our copy's graph isn't the host's");
        for (size_t i = 0; i < made.size(); ++i)
            if (!WriteFields(made[i], m.nodes[i], made, m, why)) return Loud(m, why.c_str());
    }
    {
        Made& kept = g_made[m.key];
        std::erase_if(kept.targets, [](Made::On const& o) { return !o.pawn.Held(); });
        Made::On* const on = kept.Find(pawn);
        if (on) on->target = target;
        else kept.targets.push_back({pawn, target});
    }
    UBioGameProperty_execTestConditionals_Parms tc{};
    tc.oTarget = target;
    CallFunction(gp, L"TestConditionals", &tc, true);
    if (!tc.ReturnValue) {
        counters::Add("statuses: a host's status's conditionals answer no here (put without them: the host's add took)", m.name);
        Log("statuses: the host's %s (key %u) on %s: its conditionals answer no here; put without them (the host's add took)", m.name.c_str(), m.key,
            Short(pawn).c_str());
    }
    auto* const conditionals = reinterpret_cast<RawArray*>(&gp->m_aPropConditionals);
    int const conditionalCount = conditionals->count;
    conditionals->count = 0;
    UBioGameProperty_execApply_Parms p{};
    p.pTargetObject = target;
    bool const hack = HoldsHackAI(g_made[m.key]);
    std::string const squadBefore = hack ? SquadText(pawn) : std::string();
    HoldEnded(manager, gp, m.name.c_str(), m.key, pawn, "add again");
    g_applying = gp;
    CallFunction(gp, L"Apply", &p, true);
    g_applying = nullptr;
    conditionals->count = conditionalCount;
    if (hack)
        Log("statuses: a hack's squad: the host's %s (key %u) put on %s: its squad %s before, %s after", m.name.c_str(), m.key, Short(pawn).c_str(), squadBefore.c_str(),
            SquadText(pawn).c_str());
    if (!TimeoutOf(manager, gp, &left)) return Loud(m, "our add didn't take what the host's took");
    counters::Add(again ? "statuses: a host's status applied again" : "statuses: a host's status made and applied", m.name, "key %u on %s, %.2f s left", m.key,
                  Short(pawn).c_str(), left);
}

void TimeTaken(UObject* manager, UObject* gp, float hosts) {
    if (hosts <= 0 || !net::ClientInSession()) return;
    auto* const p = AsProperty(gp);
    uint32_t const key = p ? CopyKeyOf(p) : 0;
    if (!key) return;
    APawn* pawn = nullptr;
    if (manager && manager->Outer && manager->Outer->IsA(UBioActorBehavior::StaticClass())) {
        AActor* const owner = static_cast<UBioActorBehavior*>(manager->Outer)->Owner;
        pawn = owner && owner->IsA(APawn::StaticClass()) ? static_cast<APawn*>(owner) : nullptr;
    }
    HoldEnded(manager, gp, NameText(p->m_nmGamePropertyName), key, pawn, "time left at a check");
}

void OnMapLoadEntry() {
    g_sent.clear();
    g_made.clear();
    g_refused.clear();
    g_held.clear();
}

void Command(std::string const& arg) {
    std::string const verb = arg.substr(0, arg.find(' '));
    std::string const rest = arg.size() > verb.size() ? arg.substr(verb.size() + 1) : std::string();
    if (verb == "test") {
        g_off = rest == "off";
        return Log("statuses: test: %s", g_off ? "off (the host records none; player 2 puts none of the host's and refuses none of its own)" : "on");
    }
    if (verb == "status") return Log("statuses: status: %zu keys sent, %zu made here, %u made in all, %zu of our own refused, %zu held at their end, test %s",
                                     g_sent.size(), g_made.size(), g_madeCount, g_refused.size(), g_held.size(), g_off ? "off" : "on");
    if (verb == "dump") {
        UObject* const o = rest == "ours" ? static_cast<UObject*>(LocalPlayerController() ? LocalPlayerController()->Pawn : nullptr) : FindObjectBySuffix(rest);
        APawn* const pawn = o && o->IsA(APawn::StaticClass()) ? static_cast<APawn*>(o) : nullptr;
        UBioGamePropertyManager* const m = ManagerOf(pawn);
        UBioGamePropertyTimer* const t = m ? m->m_oRegisteredGPs : nullptr;
        if (!t) return Log("statuses: dump: no pawn with an applied-property list '%s'", rest.c_str());
        Log("statuses: dump: %s: %u timer entries", Short(pawn).c_str(), t->m_aTimedGPs.Count());
        for (unsigned i = 0; i < t->m_aTimedGPs.Count(); ++i) {
            FBioGPTimingData const& e = t->m_aTimedGPs.GetData()[i];
            if (!e.oGP || e.eTimingType != kTimeout) continue;
            proto::StatusPut s{};
            Writer w{s, pawn};
            bool const ok = w.Write(e.oGP);
            Log("statuses: dump:  %s (%s) group %d type %u: %zu nodes%s%s", NameText(e.oGP->m_nmGamePropertyName), FullName(e.oGP).c_str(),
                e.oGP->m_nGamePropertyGroup, static_cast<unsigned>(e.oGP->m_ePropertyType), s.nodes.size(), ok ? "" : ", can't carry: ", w.why.c_str());
            for (size_t n = 0; n < s.nodes.size(); ++n) {
                std::string text;
                for (proto::GpField const& f : s.nodes[n].fields) {
                    text += " " + f.name + "=";
                    for (proto::GpValue const& v : f.values) {
                        char b[160];
                        switch (v.kind) {
                            case proto::GpValueKind::Float: snprintf(b, sizeof b, "%g", v.v[0]); break;
                            case proto::GpValueKind::Vector: snprintf(b, sizeof b, "(%g %g %g)", v.v[0], v.v[1], v.v[2]); break;
                            case proto::GpValueKind::Name:
                            case proto::GpValueKind::Str: snprintf(b, sizeof b, "%s", v.text.c_str()); break;
                            case proto::GpValueKind::Ref: snprintf(b, sizeof b, "ref(%u,%u,%s)", static_cast<unsigned>(v.ref.kind), v.ref.id, v.ref.path.c_str()); break;
                            case proto::GpValueKind::Node: snprintf(b, sizeof b, "node%d", v.number); break;
                            case proto::GpValueKind::None: snprintf(b, sizeof b, "None"); break;
                            default: snprintf(b, sizeof b, "%d", v.number); break;
                        }
                        text += b;
                        text += f.array ? "," : "";
                    }
                }
                Log("statuses: dump:    node %zu %s:%s", n, s.nodes[n].cls.c_str(), text.c_str());
            }
        }
        return;
    }
    Log("usage: statuses dump <pawn path>|ours | statuses test off|on | statuses status");
}

}
