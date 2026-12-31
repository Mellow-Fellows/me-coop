// Copyright © 2026 Konstantin Köppe and Dominik König (Mellow Fellows) and contributors (see CONTRIBUTORS)
// SPDX-License-Identifier: LicenseRef-MellowFellows-Noncommercial-1.0
// See LICENSE.md.
#pragma once

#include <cstddef>
#include <cstdint>
#include <cstring>

#include "engine_table.hpp"

namespace mecoop::engine {

class Image {
public:
    Image(uint8_t const* bytes, uintptr_t loadedAt) : bytes_(bytes), base_(loadedAt) {
        uint32_t const pe = Read<uint32_t>(0x3c);
        sections_ = pe + 24 + Read<uint16_t>(pe + 20);
        sectionCount_ = Read<uint16_t>(pe + 6);
        size_ = Read<uint32_t>(pe + 24 + 56);
        functions_ = Read<uint32_t>(pe + 24 + 112 + 3 * 8);
        functionCount_ = Read<uint32_t>(pe + 24 + 112 + 3 * 8 + 4) / 12;
    }

    bool Is(Code f) const {
        uint32_t const at = FirstFrom(f);
        return at < functionCount_ && Read<uint32_t>(functions_ + at * 12) == f && FunctionOf(f) == f;
    }

    bool Is(Leaf f) const { return f % 16 == 0 && In(f, kExecute) && In(f - 1, kExecute) && !FunctionOf(f) && (bytes_[f - 1] == 0xcc || bytes_[f - 1] == 0xc3); }

    bool Is(Return r) const { return AfterCall(r); }
    bool Is(SomeGamesReturn r) const { return !r.value || AfterCall(r.value); }
    bool AfterCall(uintptr_t r) const {
        if (!In(r, kExecute) || !In(r - 7, kExecute)) return false;
        if (bytes_[r - 5] == 0xe8) return true;
        for (size_t length : {2, 3, 4, 6, 7})
            if (bytes_[r - length] == 0xff && (bytes_[r - length + 1] >> 3 & 7) == 2 && CallLength(r - length) == length) return true;
        return false;
    }

    bool Is(Data d) const { return In(d, kWrite); }
    bool Is(Vtable v) const { return !In(v, kWrite) && !In(v, kExecute) && InImage(v) && PointsToCode(v); }

    enum class Slotted { Yes, No, Hooked };
    Slotted Is(Method const& m) const { return Holds(m); }
    Slotted Is(LeafMethod const& m) const { return Holds(m); }
    template <class M>
    Slotted Holds(M const& m) const {
        if (!Is(m.vtable) || !Is(m.function) || !InImage(m.vtable + m.slot.offset + 7)) return Slotted::No;
        uintptr_t const held = Read<uint64_t>(m.vtable + m.slot.offset) - base_;
        if (held == m.function) return Slotted::Yes;
        return held >= size_ ? Slotted::Hooked : Slotted::No;
    }

    bool Calls(Return r, Code target) const {
        return In(r, kExecute) && In(r - 5, kExecute) && bytes_[r - 5] == 0xe8 && static_cast<uintptr_t>(r + Read<int32_t>(r - 4)) == target;
    }
    bool Calls(Call const& c, Slot slot) const {
        return Is(c.in) && Is(c.at) && bytes_[c.at - 6] == 0xff && CallLength(c.at - 6) == 6 && bytes_[c.at - 5] >> 6 == 2 &&
               Read<uint32_t>(c.at - 4) == slot.offset && FunctionOf(c.at) == c.in;
    }
    bool Calls(Call const& c, Code target) const { return Is(c.in) && Calls(c.at, target) && FunctionOf(c.at) == c.in; }

private:
    uintptr_t FunctionOf(uintptr_t rva) const {
        uint32_t const after = FirstFrom(rva + 1);
        if (!after) return 0;
        size_t entry = functions_ + (after - 1) * 12;
        if (rva >= Read<uint32_t>(entry + 4)) return 0;
        for (int pieces = 0; pieces < 32; ++pieces) {
            uint32_t const unwind = Read<uint32_t>(entry + 8);
            if (!InImage(unwind + 4)) return 0;
            if (!(bytes_[unwind] >> 3 & 4)) return Read<uint32_t>(entry);
            entry = unwind + 4 + ((bytes_[unwind + 2] + 1u) & ~1u) * 2;
            if (!InImage(entry + 12)) return 0;
        }
        return 0;
    }
    uint32_t FirstFrom(uintptr_t rva) const {
        uint32_t lo = 0, hi = functionCount_;
        while (lo < hi) {
            uint32_t const mid = lo + (hi - lo) / 2;
            if (Read<uint32_t>(functions_ + mid * 12) < rva) lo = mid + 1;
            else hi = mid;
        }
        return lo;
    }

    static constexpr uint32_t kExecute = 0x20000000, kWrite = 0x80000000;

    template <class T>
    T Read(size_t rva) const {
        T value;
        memcpy(&value, bytes_ + rva, sizeof value);
        return value;
    }
    bool InImage(uintptr_t rva) const { return rva < size_; }
    bool In(uintptr_t rva, uint32_t right) const {
        for (uint32_t i = 0; i < sectionCount_; ++i) {
            size_t const s = sections_ + i * 40;
            if (rva >= Read<uint32_t>(s + 12) && rva - Read<uint32_t>(s + 12) < Read<uint32_t>(s + 8)) return (Read<uint32_t>(s + 36) & right) != 0;
        }
        return false;
    }
    size_t CallLength(uintptr_t at) const {
        uint8_t const operand = bytes_[at + 1], mode = operand >> 6, rm = operand & 7;
        if (mode == 3) return 2;
        bool const index = rm == 4;
        size_t const displacement = mode == 1 ? 1 : mode == 2 ? 4 : (rm == 5 || (index && (bytes_[at + 2] & 7) == 5)) ? 4 : 0;
        return 2 + (index ? 1 : 0) + displacement;
    }
    bool PointsToCode(uintptr_t vtable) const {
        uintptr_t const first = Read<uint64_t>(vtable) - base_;
        return first >= size_ ? Read<uint64_t>(vtable) != 0 : In(first, kExecute);
    }

    uint8_t const* bytes_;
    uintptr_t base_;
    size_t sections_, functions_, size_;
    uint32_t sectionCount_, functionCount_;
};

template <class Report>
bool CheckSync(Image const& image, Sync const& table, Report const& report) {
    bool ok = true;
    auto one = [&](char const* name, auto const& value) {
        if (image.Is(value)) return;
        ok = false;
        report(name, false);
    };
    auto held = [&](char const* name, auto const& m) {
        Image::Slotted const s = image.Is(m);
        if (s == Image::Slotted::Yes) return;
        ok = ok && s == Image::Slotted::Hooked;
        report(name, s == Image::Slotted::Hooked);
    };
    auto method = [&](char const* name, Method const& m) { held(name, m); };
    one("worldTickReturn", table.worldTickReturn);
    one("newKismetTicking", table.newKismetTicking);
    one("streamingGate", table.streamingGate);
    one("randomSeed", table.randomSeed);
    one("objectLoaderDepth", table.objectLoaderDepth);
    one("textureStreaming", table.textureStreaming);
    method("sequence", {table.queueSequenceOp.slot, table.sequence, table.queueSequenceOp.function});
    method("prefabSequence", {table.queueSequenceOp.slot, table.prefabSequence, table.queueSequenceOp.function});
    method("prefabSequenceContainer", {table.queueSequenceOp.slot, table.prefabSequenceContainer, table.queueSequenceOp.function});
    method("sequenceReference", {table.queueSequenceOp.slot, table.sequenceReference, table.queueSequenceOp.function});
    method("updateOp", table.updateOp);
    method("activated", table.activated);
    method("deActivated", table.deActivated);
    method("activateEvent", table.activateEvent);
    method("checkActivate", table.checkActivate);
    method("queueSequenceOp", table.queueSequenceOp);
    method("queueDelayed", table.queueDelayed);
    held("receivedImpulse", table.receivedImpulse);
    one("delayedImpulseReturn", table.delayedImpulseReturn);
    method("setVars", table.setVars);
    method("spawned", table.spawned);
    one("spawnedOther", table.spawnedOther);
    one("storyFloatPublish", table.storyFloatPublish);
    one("storyIntPublish", table.storyIntPublish);
    one("conversationEndUpdateReturn", table.conversationEndUpdateReturn);
    method("stepInterp", table.stepInterp);
    method("updateInterp", table.updateInterp);
    one("preloadQueueReturn", table.preloadQueueReturn);
    one("trackStepQueueReturn", table.trackStepQueueReturn);
    one("restartJumpReturn", table.restartJumpReturn);
    one("restartPlayReturn", table.restartPlayReturn);
    one("playJumpReturn", table.playJumpReturn);
    method("findInterpMoveTrack", table.findInterpMoveTrack);
    method("performPhysics", table.performPhysics);
    one("asyncQueue", table.asyncQueue);
    one("pendingUnloads", table.pendingUnloads);
    one("collectGarbage", table.collectGarbage);
    one("periodicCollectReturn", table.periodicCollectReturn);
    one("blockStepCollectReturn", table.blockStepCollectReturn);
    static_assert(sizeof(Sync) == 80 * 8);
    return ok;
}

enum class StoryHook : uint8_t { ActivateEvent, SequenceUpdate, RandomInt, RandomFloat, KismetClock, LevelVisibility, GarbageCollect,
                                 StartConversation, EndConversation, ConversationTest, StartCheck, PlayerVariable, FindByTag, FindByTagList,
                                 ConversationTransitions, DestroyActor, StartReady, Count };
inline constexpr char const* kStoryHookNames[] = {"ActivateEvent", "SequenceUpdate", "RandomInt", "RandomFloat", "KismetClock", "LevelVisibility", "GarbageCollect",
                                                 "StartConversation", "EndConversation", "ConversationTest", "StartCheck", "PlayerVariable", "FindByTag", "FindByTagList",
                                                 "ConversationTransitions", "DestroyActor", "StartReady"};
static_assert(sizeof kStoryHookNames / sizeof *kStoryHookNames == static_cast<size_t>(StoryHook::Count));

inline bool Holds(Image const& image, Sync const& sync, StoryHooks const& table, StoryHook hook) {
    auto const held = [&](Method const& m) { return image.Is(m) == Image::Slotted::Yes; };
    auto const calls = [&](auto const& sites, Code target) {
        for (auto const& site : sites)
            if (!image.Calls(site, target)) return false;
        return true;
    };
    switch (hook) {
        case StoryHook::ActivateEvent: return held(sync.activateEvent);
        case StoryHook::SequenceUpdate: return held(sync.updateOp);
        case StoryHook::RandomInt: return held(table.randomInt);
        case StoryHook::RandomFloat: return held(table.randomFloat);
        case StoryHook::KismetClock: return calls(table.kismetClock, table.getTimeSeconds);
        case StoryHook::LevelVisibility:
            return image.Is(table.addToWorld) && image.Is(table.removeFromWorld) && calls(table.addToWorldReturns, table.addToWorld) &&
                   calls(table.removeFromWorldReturns, table.removeFromWorld);
        case StoryHook::GarbageCollect: return image.Is(sync.collectGarbage) && image.Calls(sync.periodicCollectReturn, sync.collectGarbage);
        case StoryHook::StartConversation: return held(table.startConversation);
        case StoryHook::EndConversation: return held(table.endConversation);
        case StoryHook::ConversationTest:
            return !table.conversationTestReturns.empty() && image.Is(table.conversationTest) && calls(table.conversationTestReturns, table.conversationTest);
        case StoryHook::StartCheck: return held(table.releaseActive) && image.Calls(table.startCheck, table.releaseActive.slot);
        case StoryHook::PlayerVariable: return held(table.playerVariable);
        case StoryHook::FindByTag: return held(table.findByTag);
        case StoryHook::FindByTagList: return held(table.findByTagList);
        case StoryHook::ConversationTransitions:
            for (Method const& m : table.conversationTransitions)
                if (!held(m)) return false;
            return true;
        case StoryHook::DestroyActor:
            return !table.destroyActorReturns.empty() && image.Is(table.destroyActor) && calls(table.destroyActorReturns, table.destroyActor);
        case StoryHook::StartReady:
            for (CallOf const& c : table.startReady)
                if (c.function != table.startReady.front().function || !image.Is(c.function) || !image.Calls(c.at, c.function)) return false;
            return true;
        case StoryHook::Count: break;
    }
    return false;
}

}
