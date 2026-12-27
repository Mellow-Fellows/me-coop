// Copyright © 2026 Konstantin Köppe and Dominik König (Mellow Fellows) and contributors (see CONTRIBUTORS)
// SPDX-License-Identifier: LicenseRef-MellowFellows-Noncommercial-1.0
// See LICENSE.md.
#include "core/lockstep/check.hpp"

#include <windows.h>

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <deque>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

#include "core/base/log.hpp"
#include "core/lockstep/game.hpp"
#include "core/lockstep/ladder.hpp"
#include "core/lockstep/lockstep.hpp"
#include "core/session/protocol.hpp"

using namespace mecoop;

namespace check {
namespace {

constexpr size_t kKeptChecks = 30;
uint32_t g_sequence = 0;
std::deque<std::pair<uint32_t, Items>> g_kept;
std::deque<std::pair<uint32_t, Items>> g_asked;
int g_askedWorld = -1;
unsigned g_testRed = 0;

void NoteKept(Items const& items) {
    static size_t most = 0;
    if (items.size() <= most + most / 4) return;
    most = items.size();
    size_t texts = 0;
    for (Item const& item : items) texts += item.text.size();
    LARGE_INTEGER perSecond, from, to;
    QueryPerformanceFrequency(&perSecond), QueryPerformanceCounter(&from);
    Items const again = items;
    QueryPerformanceCounter(&to);
    Log("net host: a check's %zu items are kept for a red one's names (%zu KB, %.0f us, of the last %zu checks)", again.size(), (items.size() * sizeof(Item) + texts) / 1024,
        static_cast<double>(to.QuadPart - from.QuadPart) * 1e6 / static_cast<double>(perSecond.QuadPart), kKeptChecks);
}

Item const* Find(Items const& items, uint32_t id, std::string* text) {
    Item const* found = nullptr;
    for (Item const& item : items)
        if (item.id == id) *text += (found ? " and " : "") + item.text, found = &item;
    return found;
}

void AskNames(uint32_t check, uint8_t world, Items&& items) {
    g_askedWorld = world;
    if (items.size() > proto::kMaxRedItems)
        return Log("net join: what differs at check %u isn't named: %zu items here, over the %zu one message takes", check, items.size(), proto::kMaxRedItems);
    proto::RedItems m;
    m.check = check;
    m.items.reserve(items.size());
    for (Item const& item : items) m.items.push_back({item.id, item.value});
    g_asked.emplace_back(check, std::move(items));
    if (g_asked.size() > kKeptChecks) g_asked.pop_front();
    net::SendToHost(m);
}

bool g_dump = false;
void WriteCheckItems(uint32_t sequence, char const* side, Items const& items) {
    std::vector<std::string> lines;
    for (Item const& item : items) lines.push_back(std::string(item.part == proto::kPartObjects ? "object " : item.part == proto::kPartScripts ? "item " : "judged ") + *item.name + " " + item.what + " = " + item.text);
    std::sort(lines.begin(), lines.end());
    std::wstring path = DataDir(L"dumps") + L"check-" + std::to_wstring(sequence) + L"-" + FromUtf8(side) + L".txt";
    FILE* f = _wfopen(path.c_str(), L"wb");
    if (!f) return Log("net: cannot write check %u's items (%s)", sequence, side);
    for (std::string const& l : lines) fprintf(f, "%s\n", l.c_str());
    fclose(f);
    Log("net: check %u's %zu items here -> dumps\\check-%u-%s.txt", sequence, lines.size(), sequence, side);
}

char const* Nothing(Walked const& walked, Hashes const& hashes) {
    return NothingCompared(walked, hashes.Missing(net::HashedParts() | proto::kPartScripts | proto::kPartObjects));
}

}

void Send() {
    net::BeforeCheck();
    Walked walked;
    Items items;
    if (!g_kept.empty()) items.reserve(g_kept.back().second.size());
    Hashes const hashes = Measure(&walked, &items);
    if (char const* const nothing = Nothing(walked, hashes)) ladder::HostDiverged(nothing);
    proto::StateCheck m;
    m.sequence = ++g_sequence;
    for (int i = 0; i < proto::kStateParts; ++i) m.hash[i] = hashes[i];
    ForEachTimer([&](uint32_t id, float value, std::string const&) { m.timers.push_back({id, value}); });
    if (m.timers.size() > 0xffff) m.timers.resize(0xffff);
    net::FillCheck(m);
    m.hostDiverged = ladder::HostWhy();
    NoteKept(items);
    g_kept.emplace_back(m.sequence, std::move(items));
    if (g_kept.size() > kKeptChecks) g_kept.pop_front();
    net::StampAtPlace(m);
}

static Outcome OutcomeOf(proto::SyncStatus s) { return s == proto::SyncStatus::OutOfSync ? Outcome::Red : s == proto::SyncStatus::InSync ? Outcome::Green : Outcome::Unsettled; }

void OnCheck(proto::StateCheck const& msg) {
    Verdict& ours = net::OurVerdict();
    ++ours.checks, ours.sequence = msg.sequence;
    ours.verdictMs = net::ClockMs();
    lockstep::NotePositionedCheck();
    net::CheckComes(msg);
    Walked walked;
    Items items;
    Hashes const hashes = Measure(&walked, &items);
    if (char const* const nothing = Nothing(walked, hashes)) ladder::Diverged(nothing);
    uint32_t mismatch = hashes.Differ(msg.hash);
    std::unordered_map<uint32_t, OwnTimer> own;
    ForEachTimer([&](uint32_t id, float value, std::string const& name) { own[id] = {value, name}; });
    std::vector<std::string> const timers = TimersDiffer(msg.timers, std::move(own));
    if (!timers.empty()) mismatch |= proto::kPartTimers;
    uint32_t stays = 0;
    mismatch |= InMarkOrder([&] { return net::DifferingParts(msg, &stays); },
                            [&] {
                                if (!msg.hostDiverged.empty()) ladder::Diverged(("the host's: " + msg.hostDiverged).c_str());
                            },
                            [&] { return net::DifferingReplays(msg); });
    ladder::FirstCheck(!mismatch);
    if (ladder::Marked()) mismatch |= proto::kPartDiverged;
    if (g_testRed) --g_testRed, mismatch |= proto::kPartScripts, Log("net test: this check's scripts part taken as differing (%u more)", g_testRed);
    uint32_t const nameable = proto::kPartScripts | proto::kPartObjects | net::JudgedParts(), named = mismatch & nameable;
    bool const askNames = named && (named != (ours.mismatch & nameable) || msg.at.kismetWorld != g_askedWorld);
    if (named && g_dump) WriteCheckItems(msg.sequence, "client", items);
    bool const unsettled = !mismatch && net::Unsettled();
    proto::SyncStatus status = mismatch ? proto::SyncStatus::OutOfSync : unsettled ? proto::SyncStatus::Checking : proto::SyncStatus::InSync;
    char const* text = unsettled ? "something differs, for too short a time to tell" : !mismatch ? "in sync" : ladder::Repairing() ? "still out of sync after the host's values" : "OUT OF SYNC";
    if (mismatch || ours.status != status || ours.checks <= 2)
        Log("net join: check at pass %u of world %u: %s%s%s", msg.at.gap, static_cast<unsigned>(msg.at.kismetWorld), text, mismatch ? ": " : "",
            mismatch ? net::PartNames(mismatch).c_str() : "");
    if (mismatch && mismatch != ours.mismatch) {
        net::RedLines(msg, mismatch);
        for (size_t i = 0; i < timers.size() && i < 20; ++i) Log("net join:   %s", timers[i].c_str());
    }
    Outcome const outcome = OutcomeOf(status);
    Course::Said const said = ours.course.Next(outcome, ours.status == proto::SyncStatus::OutOfSync, ladder::Repaired());
    if (said.again) Log("net join: in sync again");
    if (said.repaired) ++ours.repairs, Log("net join: repaired: in sync again after the host's values (%u repairs)", ours.repairs);
    if (Closes(outcome)) ladder::InSync();
    bool askPlot = false, askScripts = false;
    if (mismatch & proto::kPartDiverged) {
        ladder::Resync(ladder::Why().c_str());
    } else if (mismatch) {
        uint32_t const fresh = ladder::OutOfSync(msg.sequence, msg.at.gap, mismatch, stays);
        if (fresh) {
            askPlot = (fresh & proto::kPartPlot) != 0;
            askScripts = (fresh & (proto::kPartScripts | proto::kPartObjects)) != 0;
            net::WriteParts(fresh);
            Log("lockstep: ladder step 2 at pass %u: the host's values of what differs (%s) at their place", msg.at.gap, net::PartNames(fresh).c_str());
        }
    }
    ours.status = status;
    ours.mismatch = mismatch;
    proto::SyncVerdict v{msg.sequence, status, mismatch, askPlot, askScripts, static_cast<uint16_t>(std::min(ours.repairs, 0xffffu)), msg.at.kismetWorld,
                         msg.at.gap};
    net::SendToHost(v);
    if (askNames) AskNames(msg.sequence, msg.at.kismetWorld, std::move(items));
}

void OnRedItems(proto::RedItems const& m, int slot) {
    proto::RedNames answer;
    answer.check = m.check, answer.slot = static_cast<uint8_t>(slot);
    auto const kept = std::find_if(g_kept.begin(), g_kept.end(), [&](auto const& k) { return k.first == m.check; });
    if (kept == g_kept.end()) {
        Log("net host: what differed at player %d's check %u isn't named: our items of it are gone (the last %zu checks' are kept)", slot + 1, m.check, kKeptChecks);
        return net::SendToPlayer(slot, answer);
    }
    std::vector<uint32_t> const ids = ApartIds(kept->second, m.items);
    answer.kept = true, answer.differ = static_cast<uint32_t>(ids.size());
    std::unordered_set<uint32_t> theirs;
    for (proto::RedItem const& item : m.items) theirs.insert(item.id);
    Log("net host: player %d's check %u: %u of the compared items differed", slot + 1, m.check, answer.differ);
    unsigned only = 0;
    for (size_t i = 0; i < ids.size() && i < proto::kMaxRedNames; ++i) {
        proto::RedName n;
        n.id = ids[i];
        if (Item const* const item = Find(kept->second, n.id, &n.text)) {
            n.here = true, n.name = *item->name, n.what = item->what;
            Log("net host:   at check %u: %s %s: ours %s, theirs %s", m.check, n.name.c_str(), n.what.c_str(), n.text.c_str(), theirs.count(n.id) ? "another (in their log)" : "none");
        } else {
            ++only;
        }
        answer.names.push_back(std::move(n));
    }
    if (only) Log("net host:   at check %u: %u that player %d's game alone had (in their log)", m.check, only, slot + 1);
    net::SendToPlayer(slot, answer);
}

void OnRedNames(proto::RedNames const& m) {
    auto const asked = std::find_if(g_asked.begin(), g_asked.end(), [&](auto const& a) { return a.first == m.check; });
    if (!ladder::ForUs(m.slot, net::OwnSlot()) || asked == g_asked.end()) return Log("net join: the host's names for check %u (player %u): not one we wait for", m.check, m.slot + 1u);
    Items const items = std::move(asked->second);
    g_asked.erase(asked);
    if (!m.kept) return Log("net join: what differed at check %u isn't named: the host's items of it are gone", m.check);
    Log("net join: at check %u %u of the compared items differed", m.check, m.differ);
    for (proto::RedName const& n : m.names) {
        std::string ours;
        Item const* const item = Find(items, n.id, &ours);
        Log("net join:   at check %u: %s %s: ours %s, the host's %s", m.check, item ? item->name->c_str() : n.name.c_str(), item ? item->what : n.what.c_str(), item ? ours.c_str() : "none",
            n.here ? n.text.c_str() : "none");
    }
    if (m.differ > m.names.size()) Log("net join:   at check %u: and %zu more", m.check, m.differ - m.names.size());
}

void OnVerdict(Verdict& theirs, proto::SyncVerdict const& v, int slot) {
    if (v.sequence == 0) {
        Log("net host: the client's trace differs at pass %u of Kismet world %u: out of sync until our save loads there", v.gap,
            static_cast<unsigned>(v.kismetWorld));
        theirs.status = v.status, theirs.mismatch = 0;
        theirs.course.Diverged();
        theirs.partnerAwaitsSave = true;
        return;
    }
    if (v.status != theirs.status || v.mismatch != theirs.mismatch)
        Log("net host: client reports %s (mismatch 0x%x) (slot %d)", v.status == proto::SyncStatus::InSync ? "in sync"
                                                                    : v.status == proto::SyncStatus::OutOfSync ? "OUT OF SYNC" : "checking",
            v.mismatch, slot);
    if (g_dump && v.status == proto::SyncStatus::OutOfSync && (v.mismatch & (proto::kPartScripts | proto::kPartObjects | net::JudgedParts())))
        for (auto const& [sequence, items] : g_kept)
            if (sequence == v.sequence) WriteCheckItems(sequence, "host", items);
    theirs.status = v.status;
    theirs.mismatch = v.mismatch;
    if (Closes(OutcomeOf(v.status))) theirs.partnerAwaitsSave = false;
    else if ((v.mismatch & proto::kPartDiverged)) theirs.partnerAwaitsSave = true;
    theirs.verdictMs = net::ClockMs();
    theirs.course.Next(OutcomeOf(v.status), false, false);
    ++theirs.checks, theirs.sequence = v.sequence;
    theirs.repairs = v.repairs;
    if (Closes(OutcomeOf(v.status))) net::PlayerInSync(slot);
    if (v.wantPlot) net::SendPlotToCompare();
    if (v.wantScripts) SendDetail(v.sequence, slot);
    else if (v.sequence && v.status == proto::SyncStatus::OutOfSync && v.mismatch && !(v.mismatch & proto::kPartDiverged)) {
        proto::ScriptFix none;
        none.check = v.sequence, none.slot = static_cast<uint8_t>(slot);
        net::StampAtPlace(none);
    }
}

void SetDump(bool on) { g_dump = on; }

bool TestRed(unsigned checks) {
    if (checks == g_testRed) return false;
    g_testRed = checks;
    return true;
}

uint32_t LastSent() { return g_sequence; }
void Reset() { g_sequence = 0, g_kept.clear(), g_asked.clear(), g_askedWorld = -1; }

}
