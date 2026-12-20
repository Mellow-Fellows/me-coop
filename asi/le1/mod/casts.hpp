// Copyright © 2026 Konstantin Köppe and Dominik König (Mellow Fellows) and contributors (see CONTRIBUTORS)
// SPDX-License-Identifier: LicenseRef-MellowFellows-Noncommercial-1.0
// See LICENSE.md.
#pragma once

#include <string>
#include <vector>

#include "common/protocol.hpp"

class ABioPawn;
class APawn;
class UBioActivePower;
class UBioPower;
class UObject;
struct FFrame;
struct SFXName;

namespace casts {

bool Install();
void Uninstall();

uint32_t NewHostKey();
uint32_t OwnCastKey(UObject* script);
void EndModalActive(ABioPawn* caster, char const* why);

void MarkActive(UBioActivePower* a, bool skipCooldown, bool endlessWait);
void PutBackMarks(UBioActivePower* a, UObject* script);
void OrdersApplied(ABioPawn* companion, SFXName power);
struct PowerOrder {
    bool slot = false;
    uint64_t power = 0;
    float point[3]{};
};
PowerOrder OrderNow(ABioPawn* companion);
void OrderTaken(ABioPawn* companion, PowerOrder const& before);

UBioActivePower* AnsweredStart(ABioPawn* caster, UBioPower* power, int index);

class CoverStartAnswer {
public:
    explicit CoverStartAnswer(ABioPawn* caster);
    ~CoverStartAnswer();
    CoverStartAnswer(CoverStartAnswer const&) = delete;
    CoverStartAnswer& operator=(CoverStartAnswer const&) = delete;

private:
    ABioPawn* pawn_ = nullptr;
    unsigned char was_ = 0;
};

bool ScriptOverride(UObject* self, FFrame* stack, void* result);

void OnScriptCall(UObject* self, FFrame* stack);
void OnEdge(mecoop::proto::CastStart const& m);
void OnEdge(mecoop::proto::CastRelease const& m);
void OnEdge(mecoop::proto::CastEnd const& m);
void OnEdge(mecoop::proto::ProjectileEnd const& m);
void OnPartnerEdge(mecoop::proto::CastStart const& m);
void OnPartnerEdge(mecoop::proto::CastRelease const& m);
void OnPartnerEdge(mecoop::proto::CastEnd const& m);
void OnPartnerEdge(mecoop::proto::ProjectileEnd const& m);
void OnPartnerEdge(mecoop::proto::CastHit const& m);
void RefusePartnerStart(mecoop::proto::CastStart const& m);
void ApplyImpact(mecoop::proto::CastImpact const& m);
bool InReplay();
void BeforeCollection();
void OnLevelDetached(UObject* streamingLevel);
void OnScriptReturn(UObject* self, FFrame* stack);
void NoteResult(FFrame* stack, void* result);
void FrameStart(bool loading);
void OnLoadGame();
void OnLoadGameReturn(int result);
void OnMapLoadEntry();

constexpr float kStatusToleranceSeconds = 1.0f;
constexpr float kStatusTakenSeconds = 0.01f;
bool ReadStatuses(APawn* pawn, mecoop::proto::PawnStatuses& out);
unsigned TakeStatusTimes(APawn* pawn, mecoop::proto::PawnStatuses const& host);
void ApplyStasisEnd(mecoop::proto::StatusPut const& m);
template <class Name>
void CompareStatuses(std::vector<mecoop::proto::PawnStatuses> const& host, std::vector<mecoop::proto::PawnStatuses> const& ours, float tolerance,
                     Name const& name, std::vector<std::string>& issues, std::vector<std::pair<uint32_t, std::string>>* keys = nullptr);

void Command(std::string const& arg);

std::string StatusesCompareOne(mecoop::proto::PawnStatuses const& host, mecoop::proto::PawnStatuses const& ours, float tolerance,
                               std::vector<std::string>* keys = nullptr);
template <class Name>
void CompareStatuses(std::vector<mecoop::proto::PawnStatuses> const& host, std::vector<mecoop::proto::PawnStatuses> const& ours, float tolerance,
                     Name const& name, std::vector<std::string>& issues, std::vector<std::pair<uint32_t, std::string>>* keys) {
    std::vector<std::string> pawnKeys;
    for (mecoop::proto::PawnStatuses const& h : host)
        for (mecoop::proto::PawnStatuses const& o : ours)
            if (o.id == h.id) {
                pawnKeys.clear();
                if (std::string const d = StatusesCompareOne(h, o, tolerance, keys ? &pawnKeys : nullptr); !d.empty()) {
                    issues.push_back(name(h.id) + ": " + d);
                    if (keys)
                        for (std::string& k : pawnKeys) keys->emplace_back(h.id, std::move(k));
                }
            }
}

void FlushHeld();

}
