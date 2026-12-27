// Copyright © 2026 Konstantin Köppe and Dominik König (Mellow Fellows) and contributors (see CONTRIBUTORS)
// SPDX-License-Identifier: LicenseRef-MellowFellows-Noncommercial-1.0
// See LICENSE.md.
#pragma once
#include <cstdint>
#include <functional>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include "core/base/objref.hpp"
#include "core/lockstep/mover_place.hpp"

class AActor;
class AInterpActor;
class ULevelStreaming;
class UObject;

namespace movers {

uint32_t KeyOfActor(AActor* actor);
bool Named(AInterpActor const* actor);
std::function<bool(AActor*)> LeftOut();

struct Entry {
    mecoop::ObjRef<AActor> actor;
    mecoop::ObjRef<ULevelStreaming> level;
};
struct Index {
    std::unordered_map<uint32_t, Entry> byKey;
    std::unordered_map<AActor*, uint32_t> keyOf;
    std::unordered_set<uint32_t> collided;
    unsigned levels = 0;
    double longestMs = 0;
};
Index const& All();
void NewWorld();
void AddLevel(UObject* level, ULevelStreaming* streaming, std::function<void(uint32_t key)> const& each = {});
void RemoveLevel(void const* streaming, std::function<void(uint32_t key)> const& each = {});
AActor* Here(uint32_t key);
uint32_t KeyOf(AActor* actor);

constexpr float kRoundingUnits = 0.1f;

std::unordered_set<AActor*> MatineeMoved();
bool MovedByPhysics(AActor const* mover);
bool Compared(AActor* mover, std::function<bool(AActor*)> const& leftOut);

void Fill(std::vector<mecoop::proto::MoverPlace>* out);

struct Difference {
    enum class What : uint8_t {
        Rest,
        Place,
        OnlyHosts,
        OnlyHere,
    } what;
    uint32_t key;
    AActor* here;
    mecoop::proto::MoverPlace const* host;
};
struct Counts {
    size_t judged = 0, moving = 0;
};
Counts Compare(std::vector<mecoop::proto::MoverPlace> const& hosts, std::function<void(Difference const&)> const& differs,
               std::function<void(uint32_t key, AActor* mover)> const& judged = {});
std::string Text(Difference const& d);

}
