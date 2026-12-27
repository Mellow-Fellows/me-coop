// Copyright © 2026 Konstantin Köppe and Dominik König (Mellow Fellows) and contributors (see CONTRIBUTORS)
// SPDX-License-Identifier: LicenseRef-MellowFellows-Noncommercial-1.0
// See LICENSE.md.
#pragma once

#include "LESDK/Headers.hpp"
#include "core/base/log.hpp"

namespace mecoop {

inline unsigned g_refCollections = 0;

inline void NoteRefTable(UObject* now, SFXName const& name, UObject* outer) {
    static unsigned lines = 0;
    if (lines++ >= 60) return;
    char const* was = name.GetName();
    char const* is = now->Name.GetName();
    char const* cls = now->Class ? now->Class->Name.GetName() : nullptr;
    Log("objref: another object at a kept one's table slot: kept %s (outer 0x%llx), now %s (outer 0x%llx, class %s), collections %u", was ? was : "?",
        reinterpret_cast<unsigned long long>(outer), is ? is : "?", reinterpret_cast<unsigned long long>(now->Outer), cls ? cls : "?", g_refCollections);
}
inline void NoteRefCollected(UObject* o) {
    static unsigned lines = 0;
    if (lines++ >= 60) return;
    char const* name = o->Name.GetName();
    char const* cls = o->Class ? o->Class->Name.GetName() : nullptr;
    Log("objref: %s (class %s) refused: the collector's mark, collections %u", name ? name : "?", cls ? cls : "?", g_refCollections);
}

template <class T = UObject>
class ObjRef {
public:
    ObjRef() = default;
    ObjRef(T* object) { *this = object; }
    ObjRef& operator=(T* object) {
        object_ = object;
        if (object) index_ = object->ObjectInternalInteger, outer_ = object->Outer, name_ = object->Name;
        else index_ = -1, outer_ = nullptr, name_ = {};
        return *this;
    }

    T* Held() const {
        auto& objects = *UObject::GObjObjects;
        if (!object_ || index_ < 0 || static_cast<unsigned>(index_) >= objects.Count() || objects.GetData()[index_] != object_) return nullptr;
        UObject* const o = object_;
        if (o->Outer != outer_ || !(o->Name == name_)) {
            if (!noted_) noted_ = true, NoteRefTable(o, name_, outer_);
            return nullptr;
        }
        if (o->ObjectFlags & kUnreachable) {
            if (!noted_) noted_ = true, NoteRefCollected(o);
            return nullptr;
        }
        return object_;
    }
    T* Get() const {
        T* object = Held();
        if (!object) return nullptr;
        UObject* base = object;
        return base->IsA(AActor::StaticClass()) && static_cast<AActor*>(base)->bDeleteMe ? nullptr : object;
    }
    bool Is(UObject const* live) const {
        return live && static_cast<UObject const*>(object_) == live && index_ == live->ObjectInternalInteger && outer_ == live->Outer && name_ == live->Name;
    }

    bool Kept() const { return object_ != nullptr; }

    T* Raw() const { return object_; }

private:
    static constexpr unsigned long long kUnreachable = 0x200000000ull;

    T* object_ = nullptr;
    int index_ = -1;
    UObject* outer_ = nullptr;
    SFXName name_{};
    mutable bool noted_ = false;
};

inline bool IsPendingKill(UObject const* o) {
    return (o->ObjectFlags & 0x2000000000000000ull) != 0;
}

}
