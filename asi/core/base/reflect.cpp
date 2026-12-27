// Copyright © 2026 Konstantin Köppe and Dominik König (Mellow Fellows) and contributors (see CONTRIBUTORS)
// SPDX-License-Identifier: LicenseRef-MellowFellows-Noncommercial-1.0
// See LICENSE.md.
#include "reflect.hpp"

#include <cstdio>
#include <cstdlib>
#include <cstring>

#include "engine.hpp"
#include "core/base/log.hpp"

namespace mecoop {

namespace {

std::string Name(UObject const* object) {
    FString name = object->GetName();
    return ToUtf8(std::wstring_view(*name, name.Length()));
}

BYTE* Field(UObject* object, UProperty* property) {
    return reinterpret_cast<BYTE*>(object) + property->Offset;
}

}

UObject* EngineFindObject(std::string const& path, UClass* cls) {
    if (!EngineReady() || path.empty() || !cls) return nullptr;
    UObject* context = *GEngine;
    UObject_execFindObject_Parms p;
    std::wstring wide = FromUtf8(path);
    new (&p.ObjectName) FString(wide.c_str());
    p.ObjectClass = cls;
    CallFunction(context, L"FindObject", &p, true);
    p.ObjectName.~FString();
    return p.ReturnValue;
}

UObject* EngineFindObject(std::string const& path) {
    return EngineReady() ? EngineFindObject(path, UObject::StaticClass()) : nullptr;
}

UObject* FindObjectBySuffix(std::string const& suffix) {
    if (UObject* o = EngineFindObject(suffix)) {
        std::string full = FullName(o);
        size_t space = full.find(' ');
        std::string path = space == std::string::npos ? full : full.substr(space + 1);
        if (path == suffix && path.find("Default__") == std::string::npos) return o;
    }
    auto& objects = *UObject::GObjObjects;
    for (unsigned i = 0; i < objects.Count(); ++i) {
        UObject* o = objects.GetData()[i];
        if (!o) continue;
        std::string full = FullName(o);
        size_t space = full.find(' ');
        std::string path = space == std::string::npos ? full : full.substr(space + 1);
        if (path.find("Default__") != std::string::npos) continue;
        if (path == suffix ||
            (path.size() > suffix.size() && path.compare(path.size() - suffix.size(), suffix.size(), suffix) == 0 &&
             path[path.size() - suffix.size() - 1] == '.'))
            return o;
    }
    return nullptr;
}

std::string PropertyKind(UProperty* property) {
    return property && property->Class ? Name(property->Class) : "None";
}

UProperty* FindProperty(UObject* object, std::string const& name) {
    if (!object) return nullptr;
    UClass* propertyClass = UProperty::StaticClass();
    for (UStruct* cls = object->Class; cls; cls = static_cast<UStruct*>(cls->SuperField))
        for (UField* field = cls->Children; field; field = field->Next)
            if (field->IsA(propertyClass) && Name(field) == name) return static_cast<UProperty*>(field);
    return nullptr;
}

bool ResolvePath(UObject* root, std::string const& path, UObject** owner, UProperty** property, std::string* error) {
    UObject* current = root;
    size_t start = 0;
    while (true) {
        size_t dot = path.find('.', start);
        std::string step = path.substr(start, dot == std::string::npos ? std::string::npos : dot - start);
        UProperty* p = FindProperty(current, step);
        if (!p) {
            *error = "no property '" + step + "' on " + FullName(current);
            return false;
        }
        if (dot == std::string::npos) {
            *owner = current;
            *property = p;
            return true;
        }
        std::string kind = PropertyKind(p);
        if (kind != "ObjectProperty" && kind != "ComponentProperty" && kind != "ClassProperty") {
            *error = "'" + step + "' is a " + kind + ", can't follow it";
            return false;
        }
        current = *reinterpret_cast<UObject**>(Field(current, p));
        if (!current) {
            *error = "'" + step + "' is None";
            return false;
        }
        start = dot + 1;
    }
}

std::string FormatValue(UObject* object, UProperty* property) {
    if (property->ArrayDim <= 1) return FormatValueAt(Field(object, property), property);
    std::string out = "[";
    for (int i = 0; i < property->ArrayDim; ++i)
        out += (i ? ", " : "") + FormatValueAt(Field(object, property) + static_cast<size_t>(i) * property->ElementSize, property);
    return out + "]";
}

std::string FormatValueAt(BYTE* field, UProperty* property) {
    std::string kind = PropertyKind(property);
    char buf[256];
    if (kind == "IntProperty" || kind == "StringRefProperty") {
        snprintf(buf, sizeof buf, "%d", *reinterpret_cast<int*>(field));
    } else if (kind == "FloatProperty") {
        snprintf(buf, sizeof buf, "%g", *reinterpret_cast<float*>(field));
    } else if (kind == "BoolProperty") {
        DWORD mask = static_cast<UBoolProperty*>(property)->BitMask;
        snprintf(buf, sizeof buf, "%s", (*reinterpret_cast<DWORD*>(field) & mask) ? "true" : "false");
    } else if (kind == "ByteProperty") {
        snprintf(buf, sizeof buf, "%u", *field);
    } else if (kind == "NameProperty") {
        FString s = reinterpret_cast<SFXName*>(field)->ToString();
        return ToUtf8(std::wstring_view(*s, s.Length()));
    } else if (kind == "StrProperty") {
        auto* s = reinterpret_cast<FString*>(field);
        return "\"" + ToUtf8(std::wstring_view(s->Length() ? **s : L"", s->Length())) + "\"";
    } else if (kind == "ObjectProperty" || kind == "ComponentProperty" || kind == "ClassProperty") {
        return FullName(*reinterpret_cast<UObject**>(field));
    } else if (kind == "ArrayProperty") {
        snprintf(buf, sizeof buf, "array, count=%d", reinterpret_cast<int*>(field)[2]);
    } else if (kind == "StructProperty") {
        std::string structName = Name(static_cast<UStructProperty*>(property)->Struct);
        auto* f = reinterpret_cast<float*>(field);
        auto* i = reinterpret_cast<int*>(field);
        if (structName == "Vector") {
            snprintf(buf, sizeof buf, "(%.1f, %.1f, %.1f)", f[0], f[1], f[2]);
        } else if (structName == "Rotator") {
            snprintf(buf, sizeof buf, "(pitch %d, yaw %d, roll %d)", i[0], i[1], i[2]);
        } else if (UStruct* st = static_cast<UStructProperty*>(property)->Struct; st && st->Children) {
            std::string out = structName + " {";
            bool first = true;
            UClass* propertyClass = UProperty::StaticClass();
            for (UField* f = st->Children; f; f = f->Next) {
                if (!f->IsA(propertyClass)) continue;
                auto* p = static_cast<UProperty*>(f);
                out += (first ? "" : ", ") + Name(p) + "=" + FormatValueAt(field + p->Offset, p);
                first = false;
            }
            return out + "}";
        } else {
            std::string hex = structName + " {";
            int n = property->ElementSize < 32 ? property->ElementSize : 32;
            for (int b = 0; b < n; ++b) {
                snprintf(buf, sizeof buf, "%s%02x", b ? " " : "", field[b]);
                hex += buf;
            }
            return hex + (property->ElementSize > 32 ? " …}" : "}");
        }
    } else {
        snprintf(buf, sizeof buf, "<%s, %d bytes>", kind.c_str(), property->ElementSize);
    }
    return buf;
}

bool SetValue(UObject* object, UProperty* property, std::string const& text, std::string* error) {
    std::string kind = PropertyKind(property);
    BYTE* field = Field(object, property);
    char* end = nullptr;
    if (kind == "IntProperty") {
        long v = strtol(text.c_str(), &end, 0);
        if (*end) return *error = "not an int: " + text, false;
        *reinterpret_cast<int*>(field) = static_cast<int>(v);
    } else if (kind == "FloatProperty") {
        float v = strtof(text.c_str(), &end);
        if (*end) return *error = "not a float: " + text, false;
        *reinterpret_cast<float*>(field) = v;
    } else if (kind == "ByteProperty") {
        long v = strtol(text.c_str(), &end, 0);
        if (*end || v < 0 || v > 255) return *error = "not a byte: " + text, false;
        *field = static_cast<BYTE>(v);
    } else if (kind == "BoolProperty") {
        DWORD mask = static_cast<UBoolProperty*>(property)->BitMask;
        auto* word = reinterpret_cast<DWORD*>(field);
        if (text == "true" || text == "1") *word |= mask;
        else if (text == "false" || text == "0") *word &= ~mask;
        else return *error = "not a bool: " + text, false;
    } else if (kind == "ObjectProperty") {
        UObject* value = nullptr;
        if (text != "None") {
            value = FindObjectBySuffix(text);
            if (!value) return *error = "no object " + text, false;
        }
        *reinterpret_cast<UObject**>(field) = value;
    } else {
        *error = "can't set a " + kind;
        return false;
    }
    return true;
}

}
