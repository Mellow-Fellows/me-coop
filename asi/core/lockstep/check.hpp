// Copyright © 2026 Konstantin Köppe and Dominik König (Mellow Fellows) and contributors (see CONTRIBUTORS)
// SPDX-License-Identifier: LicenseRef-MellowFellows-Noncommercial-1.0
// See LICENSE.md.
#pragma once

#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <unordered_set>
#include <vector>

#include "core/lockstep/check_rule.hpp"
#include "game/sync_game.hpp"

class ULevelStreaming;
class UObject;

namespace check {

struct Verdict {
    mecoop::proto::SyncStatus status = mecoop::proto::SyncStatus::Unknown;
    uint32_t mismatch = 0;
    unsigned checks = 0, repairs = 0;
    uint32_t sequence = 0;
    double verdictMs = 0;
    bool partnerAwaitsSave = false;
    Course course;
    void NotCompared() { status = mecoop::proto::SyncStatus::Checking, mismatch = 0, partnerAwaitsSave = false, course = {}; }
    bool NothingRed() const { return course.clear && status != mecoop::proto::SyncStatus::OutOfSync; }
};

class Hashes : public Parts<mecoop::proto::kStateParts> {};

void StartWalk();
std::unordered_set<UObject*> const& ShownLevels();
bool InLeavingLevel(UObject* o);
bool LevelCounts(ULevelStreaming* level);
bool OutOfWorld(UObject* actor);
std::string ScriptObjectKey(UObject* o);
std::string ScriptIdentity(UObject* o);
uint32_t ScriptItemId(UObject* o, char const* what);
void ForgetIdentities();
void ListItems(std::function<void(std::string const&)> const& line);

void Send();
uint32_t LastSent();
void OnCheck(mecoop::proto::StateCheck const& msg);
void OnDetail(mecoop::proto::ScriptDetail const& m);
void OnFix(mecoop::proto::ScriptFix const& m);
void OnQuery(mecoop::proto::ScriptQuery const& m, int slot);
void OnVerdict(Verdict& theirs, mecoop::proto::SyncVerdict const& v, int slot);
void OnRedItems(mecoop::proto::RedItems const& m, int slot);
void OnRedNames(mecoop::proto::RedNames const& m);

enum class FixResult : uint8_t { NotThisKind, Same, Written, NoWriter };

void SetDump(bool on);
bool TestRed(unsigned checks);
void Reset();

struct Item {
    uint32_t id = 0, value = 0;
    uint16_t part = 0;
    char const* what = "";
    std::shared_ptr<std::string const> name;
    std::string text;
};
using Items = std::vector<Item>;
Hashes Measure(Walked* walked, Items* items = nullptr);
void ForEachTimer(std::function<void(uint32_t id, float value, std::string const& name)> const& timer);
void SendDetail(uint32_t check, int slot);

}
