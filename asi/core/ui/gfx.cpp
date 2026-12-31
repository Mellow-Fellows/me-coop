// Copyright © 2026 Konstantin Köppe and Dominik König (Mellow Fellows) and contributors (see CONTRIBUTORS)
// SPDX-License-Identifier: LicenseRef-MellowFellows-Noncommercial-1.0
// See LICENSE.md.
#include "core/ui/gfx.hpp"

#include <windows.h>

#include <cstdint>
#include <cstring>
#include <optional>
#include <string>
#include <utility>

#include "LESDK/Headers.hpp"
#include "core/base/loader_guard.hpp"
#include "core/base/log.hpp"

namespace flash {
namespace {

constinit Gfx g_gfx;

constexpr size_t kCreateObject = 0x68, kCreateFunction = 0x78, kSetVariable = 0x80, kGetVariable = 0x88, kInvoke = 0xb8;
constexpr size_t kGetViewport = 0xd0, kViewportMouseX = 0x90, kViewportMouseY = 0x98;
constexpr int kSetSticky = 1;

using CreateObjectFn = void (*)(void* movie, Value* out, char const* className, Value const* args, unsigned count);
using CreateFunctionFn = void (*)(void* movie, Value* out, Function* function, void* userData);
using SetVariableFn = bool (*)(void* movie, char const* path, Value const* value, int setType);
using GetVariableFn = bool (*)(void* movie, Value* out, char const* path);
using InvokeFn = bool (*)(void* movie, char const* path, Value* result, Value const* args, unsigned count);

template <typename Fn>
Fn Slot(void* movie, size_t offset) {
    return reinterpret_cast<Fn>((*reinterpret_cast<void***>(movie))[offset / 8]);
}

}

void SetGfx(Gfx const& gfx) { g_gfx = gfx; }

Gfx const& TheGfx() { return g_gfx; }

bool GfxSet() {
    if (!g_gfx.releaseValue) mecoop::Log("flash: ERROR this game gives no function to release a movie's value");
    if (!g_gfx.construct) mecoop::Log("flash: ERROR this game gives no function to make an object");
    if (!g_gfx.find) mecoop::Log("flash: ERROR this game gives no function to find an object by its path");
    if (!g_gfx.call) mecoop::Log("flash: ERROR this game gives no function to call a script function");
    if (g_gfx.fontlib == Gfx::Fontlib::Unset) mecoop::Log("flash: ERROR this game doesn't say whether our movies use its font library");
    return g_gfx.releaseValue && g_gfx.construct && g_gfx.find && g_gfx.call && g_gfx.fontlib != Gfx::Fontlib::Unset;
}

std::string Value::Text() const {
    if (Kind() != String) return {};
    char const* t = (type & Managed) ? *reinterpret_cast<char const* const*>(data) : text;
    return t ? t : "";
}

void Value::Release() {
    if (type & Managed) g_gfx.releaseValue(iface, this, data);
    type = Undefined, data = nullptr;
}

void Function::Call(CallParams const& call) {
    std::optional<mecoop::loaderguard::Frame> guard;
    if (mecoop::loaderguard::Available()) guard.emplace();
    body_(Movie(call.userData), call);
}

Movie Movie::Of(UBioSFPanel* panel) {
    return Movie(panel ? *reinterpret_cast<void**>(reinterpret_cast<BYTE*>(panel) + 0x68) : nullptr);
}

bool Movie::Get(char const* path, Value* out) const {
    out->Release();
    return raw_ && Slot<GetVariableFn>(raw_, kGetVariable)(raw_, out, path);
}

bool Movie::Set(char const* path, Value const& value) const {
    return raw_ && Slot<SetVariableFn>(raw_, kSetVariable)(raw_, path, &value, kSetSticky);
}

bool Movie::Invoke(char const* path, Value* result, Value const* args, unsigned count) const {
    Value ignored;
    Value* r = result ? result : &ignored;
    r->Release();
    return raw_ && Slot<InvokeFn>(raw_, kInvoke)(raw_, path, r, args, count);
}

void Movie::CreateObject(Value* out, char const* className, Value const* args, unsigned count) const {
    out->Release();
    if (raw_) Slot<CreateObjectFn>(raw_, kCreateObject)(raw_, out, className, args, count);
}

void Movie::CreateFunction(Value* out, Function* function) const {
    out->Release();
    if (raw_) Slot<CreateFunctionFn>(raw_, kCreateFunction)(raw_, out, function, raw_);
}

double Movie::Number(char const* path, double fallback) const {
    Value v;
    return Get(path, &v) ? v.AsNumber(fallback) : fallback;
}

bool Movie::Bool(char const* path) const {
    Value v;
    return Get(path, &v) && v.AsBool();
}

std::string Movie::Text(char const* path) const {
    Value v;
    return Get(path, &v) ? v.Text() : std::string();
}

bool Movie::Defined(char const* path) const {
    Value v;
    return Get(path, &v) && !v.IsUndefined();
}

bool Movie::Copy(char const* from, char const* to) const {
    Value v;
    Get(from, &v);
    return Set(to, v);
}

bool Movie::HitBounds(char const* clip, float x, float y, float range, Bounds* out) const {
    if (!raw_ || !clip) return false;
    std::string const fn = std::string(clip) + ".hitTest";
    auto hit = [&](float px, float py) {
        Value args[3] = {Value(static_cast<double>(px)), Value(static_cast<double>(py)), Value(false)};
        Value r;
        return Invoke(fn.c_str(), &r, args, 3) && r.AsBool();
    };
    float hx = x, hy = y;
    bool found = hit(hx, hy);
    for (int j = -8; j <= 8 && !found; ++j)
        for (int i = -8; i <= 8 && !found; ++i)
            if (hit(x + range * static_cast<float>(i) / 8, y + range * static_cast<float>(j) / 8))
                hx = x + range * static_cast<float>(i) / 8, hy = y + range * static_cast<float>(j) / 8, found = true;
    if (!found) return false;
    auto edge = [&](float in, float outside, bool horizontal) {
        for (int k = 0; k < 13; ++k) {
            float const mid = (in + outside) / 2;
            if (horizontal ? hit(mid, hy) : hit(hx, mid)) in = mid;
            else outside = mid;
        }
        return in;
    };
    out->left = edge(hx, hx - 4000, true), out->right = edge(hx, hx + 4000, true);
    out->top = edge(hy, hy - 4000, false), out->bottom = edge(hy, hy + 4000, false);
    return true;
}

StageTransform Movie::Transform() const {
    if (!raw_) return {};
    auto const* f = reinterpret_cast<float const*>(static_cast<BYTE*>(raw_) + 0xb0);
    return {f[0], f[1], f[2], f[3]};
}

MovieViewport Movie::Viewport() const {
    if (!raw_) return {};
    alignas(8) int32_t vp[16] = {};
    vp[4] = vp[5] = 1;
    float const one = 1.0f;
    memcpy(&vp[10], &one, sizeof one);
    memcpy(&vp[11], &one, sizeof one);
    using GetViewportFn = void (*)(void* movie, void* viewport);
    Slot<GetViewportFn>(raw_, kGetViewport)(raw_, vp);
    return {vp[2], vp[3], vp[4], vp[5]};
}

double LoadToken() {
    static double const s_token = static_cast<double>(GetTickCount64() % 1000000000ull) + 1;
    return s_token;
}

bool MovieMark::On(Movie const& movie) const {
    if (!movie || movie.Raw() != raw_) return false;
    if (movie.Number(variable_, -1) == LoadToken()) return true;
    static unsigned s_lines = 0;
    if (!std::exchange(told_, true) && s_lines++ < 50) mecoop::Log("gfx: a new movie at the old one's address (%s isn't in it): what we made there is made again", variable_);
    return false;
}

bool MovieMark::Put(Movie const& movie) {
    movie.Set(variable_, Value(LoadToken()));
    bool const stuck = movie && movie.Number(variable_, -1) == LoadToken();
    raw_ = stuck ? movie.Raw() : nullptr, told_ = false;
    static bool s_said = false;
    if (!stuck && !std::exchange(s_said, true)) mecoop::Log("gfx: WARNING a movie doesn't keep our mark %s: nothing of ours is made in it", variable_);
    return stuck;
}

void MovieMark::Wipe(Movie const& movie) const { movie.Set(variable_, Value()); }

bool ViewMouse(int* x, int* y) {
    if (!GEngine || !*GEngine || !(*GEngine)->IsA(UGameEngine::StaticClass())) return false;
    UGameViewportClient* client = static_cast<UGameEngine*>(*GEngine)->GameViewport;
    void* viewport = client ? client->Viewport : nullptr;
    if (!viewport) return false;
    using MouseFn = int32_t (*)(void* viewport);
    *x = Slot<MouseFn>(viewport, kViewportMouseX)(viewport);
    *y = Slot<MouseFn>(viewport, kViewportMouseY)(viewport);
    return true;
}

}
