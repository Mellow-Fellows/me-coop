// Copyright © 2026 Konstantin Köppe and Dominik König (Mellow Fellows) and contributors (see CONTRIBUTORS)
// SPDX-License-Identifier: LicenseRef-MellowFellows-Noncommercial-1.0
// See LICENSE.md.
#pragma once

#include <cstdint>

namespace mecoop::vote {

class Check {
public:
    enum class Result : uint8_t {
        None,
        Waiting,
        Agreed,
        Cancelled,
    };

    void Open(uint32_t key) { *this = {}, key_ = key; }
    void Close() { *this = {}; }
    uint32_t Key() const { return key_; }

    void Ask(uint8_t slots) {
        slots &= static_cast<uint8_t>(~1u);
        yes_ &= static_cast<uint8_t>(~(asked_ & ~slots));
        asked_ = slots;
    }
    void Forget(int slot) {
        if (slot < 1 || slot > 7) return;
        uint8_t const others = static_cast<uint8_t>(~(1u << slot));
        yes_ &= others, asked_ &= others;
    }
    bool Answer(uint32_t key, int slot, bool yes) {
        if (!key_ || key != key_ || slot < 0 || slot > 7) return false;
        if (yes) yes_ |= static_cast<uint8_t>(1u << slot);
        else if (slot || by_ < 0) by_ = slot;
        return true;
    }

    Result Now() const { return !key_ ? Result::None : by_ >= 0 ? Result::Cancelled : Awaited() ? Result::Waiting : Result::Agreed; }
    int By() const { return by_; }
    uint8_t Yes() const { return yes_; }
    uint8_t Awaited() const { return key_ ? static_cast<uint8_t>((asked_ | 1u) & ~yes_) : uint8_t{0}; }

private:
    uint32_t key_ = 0;
    uint8_t asked_ = 0, yes_ = 0;
    int by_ = -1;
};

}
