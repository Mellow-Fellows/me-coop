// Copyright © 2026 Konstantin Köppe and Dominik König (Mellow Fellows) and contributors (see CONTRIBUTORS)
// SPDX-License-Identifier: LicenseRef-MellowFellows-Noncommercial-1.0
// See LICENSE.md.
#include "slider.hpp"

#include <string>

#include "LESDK/Headers.hpp"
#include "core/base/log.hpp"
#include "core/ui/gfx.hpp"

using namespace mecoop;

namespace slider {

namespace {

constexpr char kSlider[] = "_root.itemSlider";
constexpr char const* kInputFns[] = {"pressFunction", "moveActive", "setActive"};
flash::Function* g_fns[3] = {};
int g_inputDepth = 0, g_activeDepth = 0;
SelectHook g_select[4] = {};
unsigned g_lines = 0;

void Run(flash::Movie const& movie, flash::CallParams const& call, char const* name) {
    std::string const original = std::string(kSlider) + ".mecoop_" + name;
    ++g_inputDepth;
    movie.Invoke(original.c_str(), call.result, call.args, call.count);
    --g_inputDepth;
}
void ActiveBody(flash::Movie const& movie, flash::CallParams const& call) {
    bool const input = g_inputDepth > 0;
    int const was = input ? static_cast<int>(movie.Number("_root.itemSlider.activeIndex", -1)) : -1;
    ++g_activeDepth;
    movie.Invoke("_root.itemSlider.mecoop_setActive", call.result, call.args, call.count);
    --g_activeDepth;
    if (input)
        for (SelectHook h : g_select)
            if (h) h(movie, was);
}
void PressBody(flash::Movie const& m, flash::CallParams const& c) { Run(m, c, "pressFunction"); }
void MoveBody(flash::Movie const& m, flash::CallParams const& c) { Run(m, c, "moveActive"); }
constexpr flash::FunctionBody kBodies[] = {&PressBody, &MoveBody, &ActiveBody};

}

void SetActive(flash::Movie const& movie, int index) {
    if (!movie) return;
    flash::Value arg(index), result;
    movie.Invoke(movie.Defined("_root.itemSlider.mecoop_setActive") ? "_root.itemSlider.mecoop_setActive" : "_root.itemSlider.setActive", &result, &arg, 1);
}

bool InPositional() {
    return g_activeDepth > 0 && g_inputDepth == 0;
}

void AddSelectHook(SelectHook hook) {
    for (SelectHook h : g_select)
        if (h == hook) return;
    for (SelectHook& h : g_select)
        if (!h) return void(h = hook);
    Log("slider: WARNING no room for another select hook");
}

void RemoveSelectHook(SelectHook hook) {
    for (SelectHook& h : g_select)
        if (h == hook) h = nullptr;
}

void Wrap(flash::Movie const& movie) {
    if (!movie || !movie.Defined("_root.itemSlider.pressFunction") || movie.Defined("_root.itemSlider.mecoop_pressFunction")) return;
    for (int i = 0; i < 3; ++i) {
        if (!g_fns[i]) g_fns[i] = new flash::Function(kBodies[i]);
        std::string const own = std::string(kSlider) + "." + kInputFns[i], original = std::string(kSlider) + ".mecoop_" + kInputFns[i];
        movie.Copy(own.c_str(), original.c_str());
        flash::Value fn;
        movie.CreateFunction(&fn, g_fns[i]);
        movie.Set(own.c_str(), fn);
    }
    if (g_lines++ < 200) Log("slider: a list's slider's pressFunction, moveActive and setActive wrapped");
}

void Unwrap(flash::Movie const& movie) {
    if (!movie || !movie.Defined("_root.itemSlider.mecoop_pressFunction")) return;
    for (char const* name : kInputFns) {
        std::string const own = std::string(kSlider) + "." + name, original = std::string(kSlider) + ".mecoop_" + name;
        movie.Copy(original.c_str(), own.c_str());
        movie.Set(original.c_str(), flash::Value());
    }
}

}
