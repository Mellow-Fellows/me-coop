// Copyright © 2026 Konstantin Köppe and Dominik König (Mellow Fellows) and contributors (see CONTRIBUTORS)
// SPDX-License-Identifier: LicenseRef-MellowFellows-Noncommercial-1.0
// See LICENSE.md.
#pragma once

#include <windows.h>

#include <cstdint>
#include <cstring>
#include <string>
#include <vector>

#include "LESDK/Headers.hpp"
#include "core/lockstep/record.hpp"

namespace flash {
class Movie;
}

namespace readscreen {

using CommandFn = void (*)(UObject* handler, uint8_t command, TArray<FString>* arguments);

struct Slot {
    char const* name = "";
    uintptr_t slotRva = 0, fnRva = 0;
    CommandFn original = nullptr;
    void** slot = nullptr;
};
bool Install(Slot& s, CommandFn hook);
void Uninstall(Slot& s, CommandFn hook);
bool FromDispatch(void const* returnAddress);

struct Screen {
    Slot slot;
    uint8_t page = 0;
    mecoop::record::MenuCall call = mecoop::record::MenuCall::Journal;
    uint8_t start = 1;
    bool (*own)(uint8_t command) = nullptr;
    char const* (*name)(unsigned command) = nullptr;
    bool (*catchClick)(UBioSFHandler* h, uint8_t command, std::vector<std::string> const& args) = nullptr;
    void (*ran)(UBioSFHandler* h, uint8_t command, std::vector<std::string> const& args, bool driven) = nullptr;
    bool (*recordable)(UBioSFHandler* h, uint8_t command, std::vector<std::string> const& args) = nullptr;
    void (*recorded)(UBioSFHandler* h, uint8_t command, std::vector<std::string> const& args, bool done, uint8_t world, uint32_t gap,
                     uint32_t item) = nullptr;
    unsigned depth = 0;
    bool ownLogged = false;
};
void OnCommand(Screen& s, UObject* handler, uint8_t command, TArray<FString>* arguments, bool dispatch);
bool InCommand();

struct Sent {
    uint8_t command = 0;
    std::vector<std::string> args;
};
class Counting {
public:
    Counting();
    ~Counting();
    Counting(Counting const&) = delete;
    Counting& operator=(Counting const&) = delete;
};
std::vector<Sent> const& SentNow();
bool SameSent(std::vector<Sent> const& expect, char const** why);
std::string SentText(std::vector<Sent> const& sent);

class PictureScope {
public:
    PictureScope();
    ~PictureScope();
    PictureScope(PictureScope const&) = delete;
    PictureScope& operator=(PictureScope const&) = delete;
};
unsigned Swallowed();

void ShowTabs(flash::Movie const& m, bool show);

void NewSession();

void ToSlot(UBioSFHandler* h, uint8_t command, std::vector<std::string> const& args);

std::vector<std::string> Arguments(TArray<FString> const* list);
std::string ArgsText(std::vector<std::string> const& args);
bool ParseInt(std::string const& s, int* out);
int Int(flash::Movie const& m, char const* path, int fallback = -1);
void Invoke(flash::Movie const& m, char const* fn);
void Invoke(flash::Movie const& m, char const* fn, int arg);
void Invoke(flash::Movie const& m, char const* fn, bool arg);
ABioWorldInfo* World();
UBioSFPanel* Panel(char const* tag);
UBioSFHandler* Handler(UBioSFPanel* panel, int id, UClass* cls);
bool ListBuilt(UBioSFPanel* panel);

template <class T>
T At(BYTE const* p, size_t offset) {
    T v;
    memcpy(&v, p + offset, sizeof v);
    return v;
}

template <typename Fn>
bool ForEachElement(BYTE const* map, size_t stride, size_t next, Fn fn) {
    if (!map) return false;
    BYTE const* data = At<BYTE const*>(map, 0);
    int const count = At<int>(map, 8);
    BYTE const* hash = At<BYTE const*>(map, 0x3c);
    if (!hash) hash = map + 0x38;
    int const hashSize = At<int>(map, 0x44);
    if (count < 0 || count > 100000 || hashSize < 0 || hashSize > 65536 || (count && !data)) return false;
    unsigned seen = 0;
    for (int b = 0; b < hashSize; ++b)
        for (int id = At<int>(hash, b * 4); id >= 0 && id < count && seen < 100000; ++seen) {
            BYTE const* e = data + static_cast<size_t>(id) * stride;
            fn(e);
            id = At<int>(e, next);
        }
    return true;
}

}
