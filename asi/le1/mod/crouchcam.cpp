// Copyright © 2026 Konstantin Köppe and Dominik König (Mellow Fellows) and contributors (see CONTRIBUTORS)
// SPDX-License-Identifier: LicenseRef-MellowFellows-Noncommercial-1.0
// See LICENSE.md.
#include "crouchcam.hpp"

#include <windows.h>

#include <cmath>
#include <cstdint>

#include "LESDK/Headers.hpp"
#include "common/engine.hpp"
#include "core/base/loader_guard.hpp"
#include "core/base/log.hpp"
#include "core/base/objref.hpp"
#include "net.hpp"

using namespace mecoop;

namespace crouchcam {

namespace {

constexpr uintptr_t kModeVtableRva = 0x12e5c58;
constexpr uintptr_t kHookSlotRva = kModeVtableRva + 0x2c8;
constexpr uintptr_t kHookRva = 0xcb1ce0;

constexpr size_t kSpaceBaseStride = 0x20;
constexpr size_t kSpaceBaseZ = 0x18;

constexpr uint8_t kRigidBody = 10;

using HookFn = uint32_t (*)(UObject* mode, FVector* out);
HookFn g_hook = nullptr;
void** g_slot = nullptr;

uintptr_t Base() { return reinterpret_cast<uintptr_t>(GetModuleHandleW(nullptr)); }

struct Ref {
    ObjRef<APawn> pawn;
    ObjRef<USkeletalMeshComponent> mesh;
    USkeletalMesh* skeleton = nullptr;
    int bone = -1;
    float refZ = 0;
    bool have = false;
} g_ref;

bool WriteSlot(void** slot, void* fn) {
    DWORD old;
    if (!VirtualProtect(slot, sizeof(void*), PAGE_READWRITE, &old)) return false;
    *slot = fn;
    VirtualProtect(slot, sizeof(void*), old, &old);
    return true;
}

uint32_t HookHook(UObject* mode, FVector* out) {
    loaderguard::Frame frame;
    uint32_t const ok = g_hook(mode, out);
    if (!ok || !out || !g_ref.have || !net::ClientInSession()) return ok;
    AActor* const target = static_cast<USFXCameraMode*>(mode)->ViewTarget.Target;
    APawn* const p = g_ref.pawn.Get();
    if (!p || target != p) return ok;
    USkeletalMeshComponent* const mesh = p->Mesh;
    if (!mesh || !g_ref.mesh.Is(mesh) || mesh->SkeletalMesh != g_ref.skeleton || mesh->ParentAnimComponent ||
        p->Physics == kRigidBody)
        return ok;
    if (g_ref.bone < 0 || static_cast<unsigned>(g_ref.bone) >= mesh->SpaceBases.Count()) return ok;
    auto const* const bases = reinterpret_cast<BYTE const*>(mesh->SpaceBases.GetData());
    float const z = *reinterpret_cast<float const*>(bases + g_ref.bone * kSpaceBaseStride + kSpaceBaseZ);
    float const dz = g_ref.refZ - z;
    FPlane const& up = mesh->LocalToWorld.ZPlane;
    out->X += dz * up.X, out->Y += dz * up.Y, out->Z += dz * up.Z;
    return ok;
}

}

bool Install() {
    if (!loaderguard::Available())
        return Log("crouchcam: WARNING the loader has no MECoopLoaderEnter/Leave (older loader): the camera hook not wrapped"), false;
    auto** const slot = reinterpret_cast<void**>(Base() + kHookSlotRva);
    if (reinterpret_cast<uintptr_t>(*slot) != Base() + kHookRva)
        return Log("crouchcam: WARNING the camera mode's hook slot holds rva 0x%llx, not the supported build's 0x%llx: not wrapped",
                   static_cast<unsigned long long>(reinterpret_cast<uintptr_t>(*slot) - Base()), static_cast<unsigned long long>(kHookRva)),
               false;
    g_hook = reinterpret_cast<HookFn>(Base() + kHookRva);
    if (!WriteSlot(slot, reinterpret_cast<void*>(&HookHook))) return Log("crouchcam: WARNING the camera mode's hook slot couldn't be written"), false;
    g_slot = slot;
    Log("crouchcam: the camera mode's actor hook wrapped (SFXCameraMode +0x2c8 at rva 0x%llx)", static_cast<unsigned long long>(kHookSlotRva));
    return true;
}

void Uninstall() {
    if (g_slot) WriteSlot(g_slot, reinterpret_cast<void*>(g_hook)), g_slot = nullptr;
    g_ref = {};
}

void FrameStart() {
    APlayerController* const pc = net::ClientInSession() && net::PlayingOurCompanion() ? LocalPlayerController() : nullptr;
    APawn* const p = pc ? pc->Pawn : nullptr;
    USkeletalMeshComponent* const mesh = p ? p->Mesh : nullptr;
    if (!mesh || !mesh->SkeletalMesh) {
        g_ref.have = false, g_ref.pawn = nullptr;
        return;
    }
    if (g_ref.pawn.Is(p) && g_ref.mesh.Is(mesh) && g_ref.skeleton == mesh->SkeletalMesh) return;
    g_ref = {};
    g_ref.pawn = p, g_ref.mesh = mesh, g_ref.skeleton = mesh->SkeletalMesh;
    static SFXName const kBone("Camera", 0);
    USkeletalMeshComponent_execMatchRefBone_Parms match;
    match.BoneName = kBone;
    if (!CallFunction(mesh, L"MatchRefBone", &match, true) || match.ReturnValue < 0) {
        Log("crouchcam: WARNING our companion %s's mesh %s has no Camera bone: its camera left as the game makes it", FullName(p).c_str(),
            FullName(mesh->SkeletalMesh).c_str());
        return;
    }
    float z = 0;
    int chain = 0;
    for (int i = match.ReturnValue; i >= 0 && chain < 16;) {
        ++chain;
        USkeletalMeshComponent_execGetRefPosePosition_Parms ref;
        ref.BoneIndex = i;
        if (!CallFunction(mesh, L"GetRefPosePosition", &ref, true))
            return Log("crouchcam: WARNING GetRefPosePosition not callable on %s: its camera left as the game makes it", FullName(mesh).c_str());
        z += ref.ReturnValue.Z;
        USkeletalMeshComponent_execGetParentBoneIndex_Parms parent;
        parent.BoneIndex = i;
        if (!CallFunction(mesh, L"GetParentBoneIndex", &parent, true))
            return Log("crouchcam: WARNING GetParentBoneIndex not callable on %s: its camera left as the game makes it", FullName(mesh).c_str());
        if (parent.ReturnValue == i) break;
        i = parent.ReturnValue;
    }
    float now = 0;
    if (static_cast<unsigned>(match.ReturnValue) < mesh->SpaceBases.Count())
        now = *reinterpret_cast<float const*>(reinterpret_cast<BYTE const*>(mesh->SpaceBases.GetData()) + match.ReturnValue * kSpaceBaseStride + kSpaceBaseZ);
    if (!p->bIsCrouched && std::fabs(now - z) > 1.0f) {
        Log("crouchcam: WARNING our companion %s (mesh %s): its standing camera bone sits %.2f above the mesh's origin, its reference "
            "chain's sum says %.2f (%d bones): a skeleton whose chain the sum doesn't fit; its camera left as the game makes it",
            FullName(p).c_str(), FullName(mesh->SkeletalMesh).c_str(), now, z, chain);
        return;
    }
    g_ref.bone = match.ReturnValue, g_ref.refZ = z, g_ref.have = true;
    Log("crouchcam: our companion %s (mesh %s): its camera bone (index %d, %d bones summed to the root) sits %.2f above the mesh's origin in its "
        "reference pose, %.2f now: the camera keeps the reference height",
        FullName(p).c_str(), FullName(mesh->SkeletalMesh).c_str(), g_ref.bone, chain, z, now);
}

}
