// Copyright © 2026 Konstantin Köppe and Dominik König (Mellow Fellows) and contributors (see CONTRIBUTORS)
// SPDX-License-Identifier: LicenseRef-MellowFellows-Noncommercial-1.0
// See LICENSE.md.
#pragma once

#include <string>
#include <vector>

#include "LESDK/Headers.hpp"
#include "common/protocol.hpp"

namespace bag {

using Item = mecoop::proto::ProgressionLiveItem;
using List = std::vector<Item>;

bool Install();

UBioInventory* Bag();
UBioInventory* Pending();
UBioInventory* Momentary();
bool InMomentary(UObject* item);
bool Synced(UObject* inventory);
bool HeldBySquad(UObject* item);

Item ItemOf(UBioItem* item);
bool SameItem(UBioItem* item, Item const& host);
bool SameValue(Item const& a, Item const& b);
int FindExact(UBioInventory* inv, Item const& host);
UBioItem* Make(Item const& host, UBioInventory* outer, std::string* why);
UBioInventory* InventoryOf(UBioPawnBehavior* behaviour);

bool Read(UBioInventory* inv, List* out, std::string* why);
bool Same(UBioInventory* inv, List const& sent);
uint32_t Fold(uint32_t h, UBioInventory* inv);
std::string Text(List const& list);

struct Done {
    unsigned exact = 0, fixed = 0, made = 0, removed = 0, added = 0, uninstalled = 0, installed = 0, modsMade = 0;
    bool reordered = false;
    double us = 0;
};
std::string Reconcile(UBioInventory* inv, List const& host, Done* done);

}
