// Copyright © 2026 Konstantin Köppe and Dominik König (Mellow Fellows) and contributors (see CONTRIBUTORS)
// SPDX-License-Identifier: LicenseRef-MellowFellows-Noncommercial-1.0
// See LICENSE.md.
#pragma once

#include <cstdint>
#include <string>

#include "core/net/link.hpp"
#include "core/net/netsim.hpp"

namespace mecoop::inbox {

class Game {
public:
    virtual double NowMs() = 0;
    virtual void Servicing(link::Host h, double now) = 0;
    virtual void Sample(link::Host h, double now) = 0;
    virtual void Snapshot(link::Host h) = 0;
    virtual void Serviced(link::Host h, double now) = 0;
    virtual bool HoldArmed() = 0;
    virtual unsigned HoldFrames(link::Host h, link::Event const& e) = 0;
    virtual unsigned FrameStarts() = 0;
    virtual void HoldEnds(unsigned dueAtStart, double sinceItCameMs) = 0;
    virtual void Handle(bool host, link::Event& e, double now) = 0;

protected:
    ~Game() = default;
};
void SetGame(Game* game);

void Receive();
void Service(bool host, double now);

struct Current {
    double atMs = 0, releaseMs = 0;
    uint32_t datagramsIn = 0, simulatedLost = 0;
};
Current const& Handling();

void Drop(link::Conn conn, bool hostOnly = false);
void DropAll();

void DelayCommand(std::string const& args);
void LogDelay();
unsigned SimulatedRoundTripMs();
unsigned RoundTripMs(link::Conn conn);
void HoldOrdered(unsigned ms, unsigned skip = 0);
unsigned EndFrameHolds();

void Reset();

}
