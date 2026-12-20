// Copyright © 2026 Konstantin Köppe and Dominik König (Mellow Fellows) and contributors (see CONTRIBUTORS)
// SPDX-License-Identifier: LicenseRef-MellowFellows-Noncommercial-1.0
// See LICENSE.md.
#pragma once

#include <cstdint>
#include <functional>
#include <string>
#include <vector>

class UObject;
class AActor;
class USequenceEvent;
class USequenceOp;
class USequenceObject;
class UClass;

namespace kismet {

void Command(std::string const& arg);
void Tick();

bool OnActivateEvent(UObject* event, UObject* instigator, void const* activateIndices, bool pushTop, bool fromQueued);

bool IsInternalEvent(UObject* event);
bool IsConvNodeEvent(UObject* event);
bool IsLocalEvent(UObject* event);

bool ActivationQueues(UObject* event);
using LevelEventListener = void (*)(UObject* event, std::vector<int> const* outputs, bool pushTop, bool fromQueued);
void SetLevelEventListener(LevelEventListener listener);
std::string OutputsText(std::vector<int> const* outputs);

void SuppressEvents(bool on);
void OnMapLoad();
bool BlocksOwnEvent(UObject* event);

bool FireEventObject(UObject* event, UObject* originator, UObject* instigator, std::vector<int> const* outputs, bool pushTop);

AActor* FindLevelActor(std::string const& path);
AActor* FindNamedActor(std::string const& path);
bool IsLoadedActor(UObject* o);
bool IsLevelKismet(UObject* o);
void NoteLevelKismet(UObject* level, char const* when);
void ForgetLevel(UObject* level);
void ForgetLevels();
std::string ClassShortName(UObject* o);
std::string PathOf(UObject* object);
std::string IdentityPath(UObject* object, bool* copy = nullptr);
bool IsAttachedCopy(UObject* o);
std::string ActorRef(AActor* a);
std::string ExactActorRef(AActor* a);
AActor* ResolveActorRef(std::string const& ref);
bool IsExactRef(std::string const& ref);
bool NamedSpawn(UObject* o);
std::string FieldHolding(UObject* parent, UObject* child);
bool MemberChain(UObject* o, AActor** holder, std::string* chain);
UObject* MemberAt(UObject* holder, std::string const& chain, bool make = false);
bool OwnedChain(AActor* a, AActor** owner, std::string* chain);
AActor* ResolveNamedActorRef(std::string const& ref);
struct Spawned {
    AActor* living = nullptr;
    AActor* corpse = nullptr;
    unsigned lives = 0, corpses = 0;
};
Spawned FindSpawned(uint64_t classTagHash);

void ForEachLoadedOp(std::function<bool(USequenceOp*)> const& visit);
void ForEachLoadedObject(std::function<bool(USequenceObject*)> const& visit);
void ForEachActiveOp(std::function<bool(USequenceOp*)> const& visit);

UObject* KismetReaches(AActor* actor, UClass* cls, std::vector<UObject*>* events = nullptr);
bool KismetReachesOp(AActor* actor, UClass* eventClass, UObject* target);

UObject* HackUseReaction(AActor* actor);

std::string EventSignature(UObject* event);

uintptr_t LevelsSignature();

}
