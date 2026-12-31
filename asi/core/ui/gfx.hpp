// Copyright © 2026 Konstantin Köppe and Dominik König (Mellow Fellows) and contributors (see CONTRIBUTORS)
// SPDX-License-Identifier: LicenseRef-MellowFellows-Noncommercial-1.0
// See LICENSE.md.
#pragma once

#include <cstdint>
#include <string>

class UBioSFPanel;
class UClass;
class UObject;

namespace flash {

struct Value;

struct Gfx {
    void (*releaseValue)(void* iface, Value* value, void* data) = nullptr;
    UObject* (*construct)(UClass* cls, UObject* outer, std::string const& name) = nullptr;
    UObject* (*find)(std::string const& path) = nullptr;
    bool (*call)(UObject* object, wchar_t const* function, void* parms) = nullptr;
    enum class Fontlib { Unset, No, Yes } fontlib = Fontlib::Unset;
};
void SetGfx(Gfx const& gfx);
Gfx const& TheGfx();
bool GfxSet();

struct Value {
    enum Type : uint32_t {
        Undefined = 0, Null = 1, Boolean = 2, Number = 3, String = 4, StringW = 5, Object = 6, Array = 7,
        DisplayObject = 8, TypeMask = 0x8f, Managed = 0x40,
    };
    void* iface = nullptr;
    uint32_t type = Undefined, pad = 0;
    union {
        double number;
        bool boolean;
        char const* text;
        void* data;
    };

    Value() : data(nullptr) {}
    explicit Value(double n) : type(Number), number(n) {}
    explicit Value(int n) : type(Number), number(n) {}
    explicit Value(bool b) : type(Boolean), boolean(b) {}
    explicit Value(char const* t) : type(String), text(t) {}
    ~Value() { Release(); }
    Value(Value const&) = delete;
    Value& operator=(Value const&) = delete;
    Value(Value&& o) noexcept : iface(o.iface), type(o.type), data(o.data) { o.type = Undefined, o.data = nullptr; }
    Value& operator=(Value&& o) noexcept {
        if (this != &o) Release(), iface = o.iface, type = o.type, data = o.data, o.type = Undefined, o.data = nullptr;
        return *this;
    }

    Type Kind() const { return static_cast<Type>(type & TypeMask); }
    bool IsUndefined() const { return Kind() == Undefined; }
    std::string Text() const;
    double AsNumber(double fallback = 0) const { return Kind() == Number ? number : fallback; }
    bool AsBool() const { return Kind() == Boolean ? boolean : Kind() == Number ? number != 0 : false; }
    void Release();
};
static_assert(sizeof(Value) == 24);

class Movie;

struct StageTransform {
    float sx = 0, sy = 0, ox = 0, oy = 0;
    bool Valid() const { return sx != 0 && sy != 0; }
    float StageX(float pixel) const { return sx * pixel + ox; }
    float StageY(float pixel) const { return sy * pixel + oy; }
    float PixelX(float stage) const { return (stage - ox) / sx; }
    float PixelY(float stage) const { return (stage - oy) / sy; }
};

struct MovieViewport {
    int left = 0, top = 0, width = 0, height = 0;
    bool Valid() const { return width > 0 && height > 0; }
};

struct CallParams {
    Value* result;
    void* movie;
    Value* self;
    Value* argsWithThis;
    Value* args;
    unsigned count;
    void* userData;
};

using FunctionBody = void (*)(Movie const& movie, CallParams const& call);

class Function {
public:
    explicit Function(FunctionBody body) : body_(body) {}
    virtual ~Function() = default;
    virtual void Call(CallParams const& call);

private:
    [[maybe_unused]] volatile long refs_ = 1;
    FunctionBody body_;
};

class Movie {
public:
    Movie() = default;
    explicit Movie(void* raw) : raw_(raw) {}
    static Movie Of(UBioSFPanel* panel);
    explicit operator bool() const { return raw_ != nullptr; }
    void* Raw() const { return raw_; }

    bool Get(char const* path, Value* out) const;
    bool Set(char const* path, Value const& value) const;
    bool Invoke(char const* path, Value* result, Value const* args = nullptr, unsigned count = 0) const;
    void CreateFunction(Value* out, Function* function) const;
    void CreateObject(Value* out, char const* className, Value const* args = nullptr, unsigned count = 0) const;

    double Number(char const* path, double fallback = 0) const;
    bool Bool(char const* path) const;
    std::string Text(char const* path) const;
    bool Defined(char const* path) const;
    bool Copy(char const* from, char const* to) const;
    StageTransform Transform() const;
    MovieViewport Viewport() const;
    struct Bounds {
        float left = 0, top = 0, right = 0, bottom = 0;
    };
    bool HitBounds(char const* clip, float x, float y, float range, Bounds* out) const;

private:
    void* raw_ = nullptr;
};

double LoadToken();

class MovieMark {
public:
    constexpr explicit MovieMark(char const* variable) : variable_(variable) {}
    bool On(Movie const& movie) const;
    [[nodiscard]] bool Put(Movie const& movie);
    void Wipe(Movie const& movie) const;
    bool Anyones(Movie const& movie) const { return movie.Defined(variable_); }
    void Forget() { raw_ = nullptr; }
    void* Raw() const { return raw_; }

private:
    char const* variable_;
    void* raw_ = nullptr;
    mutable bool told_ = false;
};

bool ViewMouse(int* x, int* y);

}
