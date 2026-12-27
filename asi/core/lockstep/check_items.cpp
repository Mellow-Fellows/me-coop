// Copyright © 2026 Konstantin Köppe and Dominik König (Mellow Fellows) and contributors (see CONTRIBUTORS)
// SPDX-License-Identifier: LicenseRef-MellowFellows-Noncommercial-1.0
// See LICENSE.md.
#include "core/lockstep/check.hpp"

#include <windows.h>

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <functional>
#include <memory>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

#include "LESDK/Headers.hpp"
#include "core/base/engine.hpp"
#include "core/base/levels.hpp"
#include "core/base/log.hpp"
#include "core/base/objref.hpp"
#include "core/lockstep/game.hpp"
#include "core/lockstep/kismet.hpp"
#include "core/lockstep/ladder.hpp"
#include "core/lockstep/levelstate.hpp"
#include "core/lockstep/lockstep.hpp"
#include "core/lockstep/matinee.hpp"
#include "core/net/link.hpp"

using namespace mecoop;

namespace check {
namespace {

using kismet::PathOf;

bool HostRole() {
    return link::CurrentRole() == link::Role::Host;
}

unsigned g_checkWalk = 0;

struct WorldLevels {
    unsigned builtAt = ~0u;
    std::unordered_set<UObject*> leaving, shown;
};

WorldLevels const& LevelsOfWalk() {
    static WorldLevels w;
    if (w.builtAt != g_checkWalk) {
        w.builtAt = g_checkWalk, w.leaving.clear(), w.shown.clear();
        APlayerController* pc = LocalPlayerController();
        AWorldInfo* world = pc ? pc->WorldInfo : nullptr;
        if (UWorld* const g = GWorld ? *GWorld : nullptr) w.shown.insert(reinterpret_cast<UObject*>(levelstate::PersistentLevel(g)));
        for (unsigned i = 0; world && i < world->StreamingLevels.Count(); ++i)
            if (ULevelStreaming* l = world->StreamingLevels.GetData()[i]; l && l->LoadedLevel) {
                (LevelCounts(l) ? w.shown : w.leaving).insert(reinterpret_cast<UObject*>(l->LoadedLevel));
            }
    }
    return w;
}

}

bool LevelCounts(ULevelStreaming* l) {
    bool known = false;
    if (!HostRole()) {
        bool const host = lockstep::HostShowsSetUp(levelstate::NameOf(l), &known);
        if (known) return host;
    }
    return levelstate::StageOf(l) == levelstate::Stage::Shown;
}
void StartWalk() { ++g_checkWalk; }
std::unordered_set<UObject*> const& ShownLevels() { return LevelsOfWalk().shown; }

bool InLeavingLevel(UObject* o) {
    WorldLevels const& w = LevelsOfWalk();
    if (w.leaving.empty()) return false;
    for (UObject* x = o; x; x = x->Outer)
        if (w.leaving.count(x)) return true;
    return false;
}

bool OutOfWorld(UObject* actor) {
    WorldLevels const& w = LevelsOfWalk();
    for (UObject* x = actor; x; x = x->Outer)
        if (x->IsA(ULevel::StaticClass())) return w.leaving.count(x) || !w.shown.count(x);
    return false;
}

std::string ScriptObjectKey(UObject* o) {
    if (!o || (o->IsA(AActor::StaticClass()) && OutOfWorld(o))) return "None";
    if (o->IsA(APlayerController::StaticClass())) return "the player's controller";
    APawn* formOf = nullptr;
    if (net::IsCompanionForm(o, &formOf)) return "controller of " + ScriptObjectKey(formOf);
    if (o->IsA(AController::StaticClass())) return "controller of " + ScriptObjectKey(static_cast<AController*>(o)->Pawn);
    if (o->IsA(AActor::StaticClass()) && !kismet::IsLoadedActor(o)) return kismet::ActorRef(static_cast<AActor*>(o));
    AActor* holder = nullptr;
    std::string chain;
    if (!o->IsA(AActor::StaticClass()) && !o->IsA(USequenceObject::StaticClass()) && !kismet::IsLoadedActor(o) && kismet::MemberChain(o, &holder, &chain))
        return "member " + chain + " of " + ScriptObjectKey(holder);
    return kismet::IdentityPath(o);
}

namespace {

std::unordered_map<UObject*, AActor*> g_attachedTo;

void NoteAttachedEvents() {
    g_attachedTo.clear();
    APlayerController* const pc = LocalPlayerController();
    levels::ForEachActor(pc ? pc->WorldInfo : nullptr, [&](AActor* a) {
        for (unsigned i = 0; i < a->GeneratedEvents.Count(); ++i)
            if (USequenceEvent* e = a->GeneratedEvents.GetData()[i]) g_attachedTo[e] = a;
    });
}

}

std::string ScriptIdentity(UObject* o) {
    if (kismet::IsAttachedCopy(o)) {
        auto owner = g_attachedTo.find(o);
        AActor* on = owner != g_attachedTo.end() ? owner->second : static_cast<USequenceEvent*>(o)->Originator;
        return (o->Class ? levelstate::NameKey(FullName(o->Class).substr(6)) : std::string("?")) + " attached to " + ScriptObjectKey(on) + ", leads to " +
               kismet::EventSignature(o);
    }
    if (o->IsA(AActor::StaticClass()) && !kismet::IsLoadedActor(o))
        if (std::string ref = kismet::ActorRef(static_cast<AActor*>(o)); ref.rfind("key:", 0) == 0) return ref;
    return kismet::IdentityPath(o);
}

namespace {

struct Identity {
    std::shared_ptr<std::string const> name;
    uint32_t hash = 0;
};
struct KeptIdentity {
    ObjRef<> self;
    Identity is;
};
std::unordered_map<UObject*, KeptIdentity> g_identities;

Identity IdentityOf(UObject* o) {
    auto const fresh = [o] {
        auto name = std::make_shared<std::string const>(ScriptIdentity(o));
        uint32_t const hash = Fnv(kFnvBasis, *name);
        return Identity{std::move(name), hash};
    };
    if (kismet::IsAttachedCopy(o)) return fresh();
    KeptIdentity& kept = g_identities[o];
    if (!kept.is.hash || !kept.self.Is(o)) kept = {o, fresh()};
    return kept.is;
}
uint32_t ItemId(Identity const& is, char const* what) { return Fnv(is.hash, std::string("#") + what); }

}

void ForgetIdentities() { g_identities.clear(); }

uint32_t ScriptItemId(UObject* o, char const* what) { return ItemId(IdentityOf(o), what); }

namespace {

bool ScriptSkipped(UObject* o) {
    std::string cls = o->Class ? FullName(o->Class) : "";
    return cls.find("BioSeqVar_StoryManager") != std::string::npos ||
           o->IsA(USeqVar_Player::StaticClass()) ||
           InLeavingLevel(o);
}

template <typename F>
Walked ForEachStateItemRaw(F&& item) {
    Walked walked;
    StartWalk();
    NoteAttachedEvents();
    net::ForEachWorldItem([&](uint8_t part, UObject* o, char const* what, uint32_t value, std::string const& text) { item(part, o, what, value, text); });
    uint8_t const part = proto::kPartScripts;
    kismet::ForEachLoadedObject([&](USequenceObject* o) {
        if (!kismet::IsLevelKismet(o)) return true;
        ++walked.objects;
        if (ScriptSkipped(o)) return true;
        if (o->IsA(USeqAct_Gate::StaticClass())) {
            auto* gate = static_cast<USeqAct_Gate*>(o);
            int left = gate->AutoCloseCount > 0 && gate->bOpen ? std::max(0, gate->CurrentCloseCount - gate->ActivateCount) : 0;
            item(part, o, "gate", (gate->bOpen ? 1u : 0u) | (static_cast<uint32_t>(left) << 1),
                 std::string(gate->bOpen ? "open" : "closed") + (left ? ", closes after " + std::to_string(left) + " more" : ""));
        } else if (o->IsA(USequenceEvent::StaticClass())) {
            auto* e = static_cast<USequenceEvent*>(o);
            item(part, o, "enabled", e->bEnabled ? 1u : 0u, e->bEnabled ? "enabled" : "disabled");
            if (e->MaxTriggerCount > 0) {
                int fired = std::min(e->TriggerCount, e->MaxTriggerCount);
                item(part, o, "fired", static_cast<uint32_t>(fired), std::to_string(fired) + " of " + std::to_string(e->MaxTriggerCount));
            }
        } else if (o->IsA(USeqVar_Bool::StaticClass())) {
            bool v = static_cast<USeqVar_Bool*>(o)->bValue != 0;
            item(part, o, "value", v ? 1u : 0u, v ? "true" : "false");
        } else if (o->IsA(USeqVar_Int::StaticClass())) {
            int v = static_cast<USeqVar_Int*>(o)->IntValue;
            item(part, o, "value", static_cast<uint32_t>(v), std::to_string(v));
        } else if (o->IsA(USeqVar_Name::StaticClass())) {
            SFXName const& n = static_cast<USeqVar_Name*>(o)->NameValue;
            std::string const v = levelstate::NameKey(levelstate::WholeName(n.GetName(), storygame::FoldsNames() ? n.Number : 0));
            item(part, o, "value", Fnv(kFnvBasis, v), v);
        } else if (o->IsA(USeqVar_String::StaticClass())) {
            FString const& str = static_cast<USeqVar_String*>(o)->StrValue;
            std::string v = str.Length() ? ToUtf8(std::wstring_view(*str, str.Length())) : "";
            item(part, o, "value", Fnv(kFnvBasis, v), "\"" + v + "\"");
        } else if (o->IsA(UBioSeqVar_StrRef::StaticClass())) {
            int v = static_cast<UBioSeqVar_StrRef*>(o)->m_srValue;
            item(part, o, "value", static_cast<uint32_t>(v), "string ref " + std::to_string(v));
        } else if (o->IsA(USeqVar_ObjectList::StaticClass())) {
            auto const& list = static_cast<USeqVar_ObjectList*>(o)->ObjList;
            uint32_t h = kFnvBasis;
            std::string text = std::to_string(list.Count()) + " objects";
            for (unsigned i = 0; i < list.Count(); ++i) {
                std::string key = ScriptObjectKey(list.GetData()[i]);
                h = Fnv(h, key + ";");
                if (i < 4) text += (i ? ", " : ": ") + key;
            }
            item(part, o, "list", h, text);
        } else if (o->IsA(USeqVar_Object::StaticClass())) {
            std::string v = ScriptObjectKey(static_cast<USeqVar_Object*>(o)->ObjValue);
            item(part, o, "value", Fnv(kFnvBasis, v), v);
        } else if (o->IsA(USeqVar_Vector::StaticClass())) {
            FVector const& v = static_cast<USeqVar_Vector*>(o)->VectValue;
            uint32_t bits[3];
            memcpy(bits, &v, sizeof bits);
            char text[96];
            snprintf(text, sizeof text, "(%g, %g, %g)", v.X, v.Y, v.Z);
            item(part, o, "vector", Fnv(kFnvBasis, bits, sizeof bits), text);
        } else if (o->IsA(USeqAct_Interp::StaticClass())) {
            auto* m = static_cast<USeqAct_Interp*>(o);
            float position = matinee::ControlPosition(o, m->Position);
            uint32_t bits;
            memcpy(&bits, &position, sizeof bits);
            char text[96];
            snprintf(text, sizeof text, "%s%s%s%s at %.6f (0x%08x)", m->bIsPlaying ? "playing" : "stopped", m->bPaused ? ", paused" : "", matinee::ControlDry(o) ? ", dry" : "",
                     m->bReversePlayback ? ", reverse" : "", position, bits);
            item(part, o, "matinee", Fnv(kFnvBasis, text), text);
        } else if (o->IsA(USequenceOp::StaticClass()) && !o->IsA(USequence::StaticClass())) {
            auto* op = static_cast<USequenceOp*>(o);
            if (op->bActive && op->bLatentExecution) {
                uint32_t v = 1;
                std::string text = "running";
                if (o->IsA(USeqAct_Delay::StaticClass())) {
                    float left = static_cast<USeqAct_Delay*>(o)->RemainingTime;
                    memcpy(&v, &left, sizeof v);
                    char t[48];
                    snprintf(t, sizeof t, "running, %.6f s left (0x%08x)", left, v);
                    text = t;
                }
                item(part, o, "running", v, text);
            }
        }
        return true;
    });
    walked.levels = static_cast<unsigned>(ShownLevels().size());
    return walked;
}

template <typename F>
Walked ForEachNamedItem(F&& named) {
    std::unordered_set<uint64_t> seen;
    unsigned items = 0;
    Walked walked = ForEachStateItemRaw([&](uint8_t part, UObject* o, char const* what, uint32_t value, std::string const& text) {
        Identity const is = IdentityOf(o);
        uint32_t const id = ItemId(is, what);
        if (!seen.insert((static_cast<uint64_t>(id) << 32) | value).second) return;
        if (part == proto::kPartScripts) ++items;
        named(part, o, is, what, id, value, text);
    });
    walked.items = items;
    return walked;
}
template <typename F>
Walked ForEachStateItem(F&& item) {
    return ForEachNamedItem([&](uint8_t part, UObject* o, Identity const&, char const* what, uint32_t id, uint32_t value, std::string const& text) { item(part, o, what, id, value, text); });
}

}

Hashes Measure(Walked* walked, Items* items) {
    Hashes h;
    StartWalk();
    net::FillHashes(h);
    Sum scripts, objects;
    Walked const w = ForEachNamedItem([&](uint8_t part, UObject*, Identity const& is, char const* what, uint32_t id, uint32_t value, std::string const& text) {
        (part == proto::kPartScripts ? scripts : objects).Add(id, value);
        if (items) items->push_back({id, value, part, what, is.name, text});
    });
    h.Set(4, scripts.Hash()), h.Set(6, objects.Hash());
    static_assert(proto::kPartScripts == 1 << 4 && proto::kPartObjects == 1 << 6);
    if (items)
        net::ForEachJudgedItem([&](uint16_t part, std::string const& name, char const* what, std::string const& text) {
            items->push_back({Fnv(Fnv(kFnvBasis, name), std::string("#") + what), Fnv(kFnvBasis, text), part, what, std::make_shared<std::string const>(name), text});
        });
    if (walked) *walked = w;
    return h;
}

void ForEachTimer(std::function<void(uint32_t id, float value, std::string const& name)> const& timer) {
    StartWalk();
    net::ForEachStoryTimer(timer);
    kismet::ForEachLoadedObject([&](USequenceObject* o) {
        if (!kismet::IsLevelKismet(o) || ScriptSkipped(o)) return true;
        if (o->IsA(USeqVar_Float::StaticClass())) {
            timer(ScriptItemId(o, "value"), static_cast<USeqVar_Float*>(o)->FloatValue, PathOf(o));
        }
        return true;
    });
}

void ListItems(std::function<void(std::string const&)> const& line) {
    std::vector<std::string> lines;
    ForEachStateItem([&](uint8_t part, UObject* o, char const* what, uint32_t, uint32_t, std::string const& text) {
        lines.push_back(std::string(part == proto::kPartObjects ? "object " : "item ") + ScriptIdentity(o) + " " + what + " = " + text);
    });
    ForEachTimer([&](uint32_t, float value, std::string const& name) {
        char v[64];
        snprintf(v, sizeof v, " = %g", value);
        lines.push_back("timer " + name + v);
    });
    std::sort(lines.begin(), lines.end());
    for (std::string const& l : lines) line(l);
    Hashes const h = Measure(nullptr);
    line("hashes: plot " + std::to_string(h[0]) + " squad " + std::to_string(h[1]) + " deaths " + std::to_string(h[2]) +
         " levels " + std::to_string(h[3]) + " scripts " + std::to_string(h[4]) + " objects " + std::to_string(h[6]));
}

void SendDetail(uint32_t check, int slot) {
    std::vector<proto::ScriptItem> items;
    ForEachStateItem([&](uint8_t, UObject*, char const*, uint32_t id, uint32_t value, std::string const&) { items.push_back({id, value}); });
    proto::ScriptDetail m;
    m.items = std::move(items), m.check = check, m.slot = static_cast<uint8_t>(slot);
    uint32_t world = net::StampAtPlace(m);
    Log("net host: our %zu script items sent for player %d to compare (Kismet world %u)", m.items.size(), slot + 1, world);
}

namespace {

std::string ScriptPlace(std::string const& path) {
    std::string level = net::LevelLabel(path.substr(0, path.find('.')));
    size_t main = path.find(levelstate::NameKey(".Main_Sequence."));
    if (main == std::string::npos) return level + " > " + path.substr(path.rfind('.') + 1);
    std::string rest = path.substr(main + 15);
    return level + " > " + rest.substr(0, rest.find('.'));
}

bool DescribeFix(UObject* o, char const* what, uint32_t id, proto::FixItem& item) {
    item.id = id;
    std::string w = what;
    if (w == "gate") {
        auto* gate = static_cast<USeqAct_Gate*>(o);
        item.kind = proto::FixKind::Gate, item.a = gate->bOpen ? 1 : 0;
        item.b = gate->AutoCloseCount > 0 && gate->bOpen ? std::max(0, gate->CurrentCloseCount - gate->ActivateCount) : 0;
    } else if (w == "enabled") {
        item.kind = proto::FixKind::Enabled, item.a = static_cast<USequenceEvent*>(o)->bEnabled ? 1 : 0;
    } else if (w == "fired") {
        auto* e = static_cast<USequenceEvent*>(o);
        item.kind = proto::FixKind::Fired, item.a = std::min(e->TriggerCount, e->MaxTriggerCount);
    } else if (w == "list") {
        auto const& list = static_cast<USeqVar_ObjectList*>(o)->ObjList;
        item.kind = proto::FixKind::ObjectList;
        for (unsigned i = 0; i < list.Count(); ++i) {
            proto::FixItem one{};
            std::string ref = net::NameObject(list.GetData()[i], &one.objectId, &one.objectPlayer);
            item.text += (i ? "\n" : "") + (one.objectId ? "#" + std::to_string(one.objectId) : one.objectPlayer ? std::string("@player") : ref);
        }
    } else if (w == "value" && o->IsA(USeqVar_Bool::StaticClass())) {
        item.kind = proto::FixKind::Bool, item.a = static_cast<USeqVar_Bool*>(o)->bValue ? 1 : 0;
    } else if (w == "value" && o->IsA(USeqVar_Int::StaticClass())) {
        item.kind = proto::FixKind::Int, item.a = static_cast<USeqVar_Int*>(o)->IntValue;
    } else if (w == "value" && o->IsA(USeqVar_Name::StaticClass())) {
        SFXName const& n = static_cast<USeqVar_Name*>(o)->NameValue;
        char const* name = n.GetName();
        item.kind = proto::FixKind::Name, item.a = n.Number, item.text = name ? name : "None";
    } else if (w == "value" && o->IsA(USeqVar_String::StaticClass())) {
        FString const& str = static_cast<USeqVar_String*>(o)->StrValue;
        item.kind = proto::FixKind::String, item.text = str.Length() ? ToUtf8(std::wstring_view(*str, str.Length())) : "";
    } else if (w == "value" && o->IsA(UBioSeqVar_StrRef::StaticClass())) {
        item.kind = proto::FixKind::StrRef, item.a = static_cast<UBioSeqVar_StrRef*>(o)->m_srValue;
    } else if (w == "value" && o->IsA(USeqVar_Object::StaticClass())) {
        item.kind = proto::FixKind::Object;
        item.text = net::NameObject(static_cast<USeqVar_Object*>(o)->ObjValue, &item.objectId, &item.objectPlayer);
    } else {
        return net::DescribeFix(o, what, item);
    }
    return true;
}

}

void OnQuery(proto::ScriptQuery const& m, int slot) {
    std::unordered_set<uint32_t> wanted(m.ids.begin(), m.ids.end());
    unsigned found = 0;
    proto::ScriptFix fix;
    fix.check = m.check, fix.slot = static_cast<uint8_t>(slot);
    ForEachStateItem([&](uint8_t, UObject* o, char const* what, uint32_t id, uint32_t, std::string const& text) {
        if (!wanted.count(id)) return;
        ++found;
        Log("net host:   script %s %s: ours %s", ScriptIdentity(o).c_str(), what, text.c_str());
        proto::FixItem item{};
        if (!DescribeFix(o, what, id, item) || fix.items.size() == 0xffff) return;
        fix.items.push_back(std::move(item));
    });
    unsigned fixes = static_cast<unsigned>(fix.items.size());
    Log("net host: player %d's %u differing script items: %u here (the others that player's alone); our values of %u sent", slot + 1,
        static_cast<unsigned>(m.ids.size()), found, fixes);
    net::StampAtPlace(fix);
}

void OnDetail(proto::ScriptDetail const& m) {
    if (!ladder::ForUs(m.slot, net::OwnSlot())) return;
    std::unordered_map<uint32_t, uint32_t> host;
    for (proto::ScriptItem const& item : m.items) host[item.id] = item.value;
    struct Diff {
        std::string path, identity, what, text;
        bool onlyOurs;
        uint32_t id, part;
    };
    std::vector<Diff> diffs;
    unsigned ours = 0;
    ForEachStateItem([&](uint8_t part, UObject* o, char const* what, uint32_t id, uint32_t value, std::string const& text) {
        ++ours;
        Against const against = Compare(host, id, value);
        if (against != Against::Same) diffs.push_back({PathOf(o), ScriptIdentity(o), what, text, against == Against::OnlyOurs, id, part});
    });
    Log("net join: scripts: %u items here, %u the host's; %zu differ, %zu only ours, %zu only the host's", ours, static_cast<unsigned>(m.items.size()),
        static_cast<size_t>(std::count_if(diffs.begin(), diffs.end(), [](Diff const& d) { return !d.onlyOurs; })),
        static_cast<size_t>(std::count_if(diffs.begin(), diffs.end(), [](Diff const& d) { return d.onlyOurs; })), host.size());
    std::vector<uint32_t> ids;
    for (size_t i = 0; i < diffs.size() && i < 30; ++i) {
        Log("net join:   script %s %s: %s%s", diffs[i].identity.c_str(), diffs[i].what.c_str(), diffs[i].onlyOurs ? "only ours, " : "ours ",
            diffs[i].text.c_str());
        ids.push_back(diffs[i].id);
    }
    for (auto it = host.begin(); it != host.end() && ids.size() < 40; ++it) ids.push_back(it->first);
    std::vector<net::ItemApart> all;
    for (Diff const& d : diffs) all.push_back({d.id, d.part, d.path});
    for (auto const& [id, value] : host) all.push_back({id, 0, {}});
    net::ItemsDiffer(all);
    proto::ScriptQuery query;
    query.ids = std::move(ids);
    query.check = m.check;
    net::SendToHost(query);
    ladder::Where() = diffs.empty() ? (host.empty() ? "" : "items only the host has") : ScriptPlace(diffs.front().path);
    if (diffs.empty() && host.empty()) ladder::EqualAt(m.check, proto::kPartScripts | proto::kPartObjects);
}

namespace {

FixResult ApplyFix(UObject* o, proto::FixItem const& item) {
    std::string const& text = item.text;
    auto set = [](auto& field, auto value) {
        if (field == value) return FixResult::Same;
        field = value;
        return FixResult::Written;
    };
    switch (item.kind) {
        case proto::FixKind::Gate: {
            if (!o->IsA(USeqAct_Gate::StaticClass())) return FixResult::NotThisKind;
            auto* gate = static_cast<USeqAct_Gate*>(o);
            unsigned long const open = item.a ? 1 : 0;
            int const close = gate->AutoCloseCount > 0 && open ? gate->ActivateCount + item.b : gate->CurrentCloseCount;
            if (gate->bOpen == open && gate->CurrentCloseCount == close) return FixResult::Same;
            gate->bOpen = open;
            gate->CurrentCloseCount = close;
            return FixResult::Written;
        }
        case proto::FixKind::Enabled: {
            if (!o->IsA(USequenceEvent::StaticClass())) return FixResult::NotThisKind;
            auto* e = static_cast<USequenceEvent*>(o);
            unsigned long const enabled = item.a ? 1 : 0;
            if (e->bEnabled == enabled) return FixResult::Same;
            e->bEnabled = enabled;
            return FixResult::Written;
        }
        case proto::FixKind::Fired:
            if (!o->IsA(USequenceEvent::StaticClass())) return FixResult::NotThisKind;
            return set(static_cast<USequenceEvent*>(o)->TriggerCount, item.a);
        case proto::FixKind::Bool: {
            if (!o->IsA(USeqVar_Bool::StaticClass())) return FixResult::NotThisKind;
            auto* b = static_cast<USeqVar_Bool*>(o);
            bool const value = item.a != 0;
            if ((b->bValue != 0) == value) return FixResult::Same;
            b->bValue = value ? 1 : 0;
            return FixResult::Written;
        }
        case proto::FixKind::Int:
            if (!o->IsA(USeqVar_Int::StaticClass())) return FixResult::NotThisKind;
            return set(static_cast<USeqVar_Int*>(o)->IntValue, item.a);
        case proto::FixKind::StrRef:
            if (!o->IsA(UBioSeqVar_StrRef::StaticClass())) return FixResult::NotThisKind;
            return set(static_cast<UBioSeqVar_StrRef*>(o)->m_srValue, item.a);
        case proto::FixKind::Name: {
            if (!o->IsA(USeqVar_Name::StaticClass())) return FixResult::NotThisKind;
            auto& name = static_cast<USeqVar_Name*>(o)->NameValue;
            SFXName const value(text.c_str(), item.a);
            if (name == value) return FixResult::Same;
            name = value;
            return FixResult::Written;
        }
        case proto::FixKind::String: {
            if (!o->IsA(USeqVar_String::StaticClass())) return FixResult::NotThisKind;
            std::wstring wide = FromUtf8(text);
            auto& str = static_cast<USeqVar_String*>(o)->StrValue;
            if (std::wstring_view(str.Length() ? str.Chars() : L"", str.Length()) == wide) return FixResult::Same;
            str = wide.c_str();
            return FixResult::Written;
        }
        case proto::FixKind::Object: {
            if (!o->IsA(USeqVar_Object::StaticClass())) return FixResult::NotThisKind;
            UObject* value = net::NamedObject(item.objectId, item.objectPlayer != 0, text);
            if (!value && (item.objectId || item.objectPlayer || !text.empty()))
                return Log("net join: the host's value %s of %s isn't here: not written", text.c_str(), PathOf(o).c_str()), FixResult::NotThisKind;
            return set(static_cast<USeqVar_Object*>(o)->ObjValue, value);
        }
        case proto::FixKind::ObjectList: {
            if (!o->IsA(USeqVar_ObjectList::StaticClass())) return FixResult::NotThisKind;
            std::vector<UObject*> members;
            size_t at = 0;
            while (at <= text.size() && !text.empty()) {
                size_t end = text.find('\n', at);
                std::string one = text.substr(at, end == std::string::npos ? std::string::npos : end - at);
                UObject* member = one.rfind("#", 0) == 0 ? net::NamedObject(static_cast<uint32_t>(std::stoul(one.substr(1))), false, "")
                                  : one == "@player"     ? net::NamedObject(0, true, "")
                                                         : net::NamedObject(0, false, one);
                if (!member && !one.empty())
                    return Log("net join: the host's list member %s of %s isn't here: not written", one.c_str(), PathOf(o).c_str()), FixResult::NotThisKind;
                if (member) members.push_back(member);
                if (end == std::string::npos) break;
                at = end + 1;
            }
            auto& list = static_cast<USeqVar_ObjectList*>(o)->ObjList;
            bool same = list.Count() == members.size();
            for (size_t i = 0; same && i < members.size(); ++i) same = list.GetData()[i] == members[i];
            if (same) return FixResult::Same;
            list.Clear();
            for (UObject* member : members) list.Add(member);
            return FixResult::Written;
        }
        default: return net::ApplyFix(o, item);
    }
}

}

void OnFix(proto::ScriptFix const& m) {
    if (!ladder::ForUs(m.slot, net::OwnSlot())) return;
    std::unordered_map<uint32_t, std::pair<proto::FixItem, bool>> wanted;
    for (proto::FixItem const& item : m.items) wanted[item.id] = {item, false};
    struct Target {
        UObject* o;
        uint32_t id;
        std::string what, ours;
    };
    std::vector<Target> targets;
    ForEachStateItemRaw([&](uint8_t, UObject* o, char const* what, uint32_t, std::string const& text) {
        uint32_t id = ScriptItemId(o, what);
        if (wanted.count(id)) targets.push_back({o, id, what, text});
    });
    unsigned applied = 0, same = 0, noWriter = 0;
    for (Target const& t : targets) {
        auto& w = wanted[t.id];
        FixResult const r = ApplyFix(t.o, w.first);
        if (r == FixResult::NotThisKind) continue;
        w.second = true;
        if (r == FixResult::NoWriter) {
            ++noWriter;
            continue;
        }
        if (r == FixResult::Same) {
            ++same;
            continue;
        }
        if (applied++ < 30)
            Log("net join: DIVERGENCE repaired: %s %s: ours %s, now the host's", ScriptIdentity(t.o).c_str(), t.what.c_str(), t.ours.c_str());
    }
    unsigned missing = 0;
    for (auto const& [id, w] : wanted) missing += w.second ? 0 : 1;
    ladder::Landed(m.check, m.at.gap, applied, same, missing);
    Log("net join: the host's values of %zu items at gap %u: %u written here, %u already the host's, %u with no writer here%s", wanted.size(),
        m.at.gap, applied, same, noWriter, missing ? (", " + std::to_string(missing) + " not here (only the host has them)").c_str() : "");
}

}
