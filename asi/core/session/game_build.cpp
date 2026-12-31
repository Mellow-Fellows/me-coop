// Copyright © 2026 Konstantin Köppe and Dominik König (Mellow Fellows) and contributors (see CONTRIBUTORS)
// SPDX-License-Identifier: LicenseRef-MellowFellows-Noncommercial-1.0
// See LICENSE.md.
#include "core/session/game_build.hpp"

#include <windows.h>
#include <bcrypt.h>

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <vector>

#include "core/base/log.hpp"

using namespace mecoop;

namespace game_build {

namespace {

std::span<Known const> g_supported;

std::string HashText(uint8_t const sha256[32]) {
    return std::all_of(sha256, sha256 + 32, [](uint8_t b) { return b == 0; }) ? std::string() : Hex(sha256);
}

bool HashFile(std::wstring const& path, uint8_t out[32]) {
    HANDLE file = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING,
                              FILE_FLAG_SEQUENTIAL_SCAN, nullptr);
    if (file == INVALID_HANDLE_VALUE) return false;
    BCRYPT_ALG_HANDLE alg = nullptr;
    BCRYPT_HASH_HANDLE hash = nullptr;
    bool ok = BCRYPT_SUCCESS(BCryptOpenAlgorithmProvider(&alg, BCRYPT_SHA256_ALGORITHM, nullptr, 0)) &&
              BCRYPT_SUCCESS(BCryptCreateHash(alg, &hash, nullptr, 0, nullptr, 0, 0));
    std::vector<UCHAR> buf(1 << 20);
    DWORD read = 0;
    while (ok) {
        ok = ReadFile(file, buf.data(), static_cast<DWORD>(buf.size()), &read, nullptr);
        if (!ok || !read) break;
        ok = BCRYPT_SUCCESS(BCryptHashData(hash, buf.data(), read, 0));
    }
    ok = ok && BCRYPT_SUCCESS(BCryptFinishHash(hash, out, 32, 0));
    if (hash) BCryptDestroyHash(hash);
    if (alg) BCryptCloseAlgorithmProvider(alg, 0);
    CloseHandle(file);
    return ok;
}

uint64_t FileVersion() {
    HRSRC res = FindResourceW(nullptr, MAKEINTRESOURCEW(1), MAKEINTRESOURCEW(16));
    if (!res) return 0;
    auto const* data = static_cast<BYTE const*>(LockResource(LoadResource(nullptr, res)));
    DWORD size = SizeofResource(nullptr, res);
    for (DWORD off = 0; data && off + sizeof(VS_FIXEDFILEINFO) <= size; off += 4) {
        auto const* info = reinterpret_cast<VS_FIXEDFILEINFO const*>(data + off);
        if (info->dwSignature == 0xFEEF04BD) return (static_cast<uint64_t>(info->dwFileVersionMS) << 32) | info->dwFileVersionLS;
    }
    return 0;
}

}

void SetSupported(std::span<Known const> builds) { g_supported = builds; }

std::string SupportedVersions() {
    std::string out;
    for (uint64_t version : Versions(g_supported)) out += (out.empty() ? "" : " / ") + VersionText(version);
    return out;
}

std::string Hex(uint8_t const sha256[32]) {
    char text[65];
    for (int i = 0; i < 32; ++i) snprintf(text + 2 * i, 3, "%02x", sha256[i]);
    return std::string(text, 64);
}

std::string VersionText(uint64_t version) {
    char text[48];
    snprintf(text, sizeof text, "%u.%u.%u.%u", static_cast<unsigned>(version >> 48), static_cast<unsigned>(version >> 32) & 0xffff,
             static_cast<unsigned>(version >> 16) & 0xffff, static_cast<unsigned>(version) & 0xffff);
    return text;
}

char const* Supported(uint8_t const sha256[32]) {
    Known const* const known = Find(g_supported, Hex(sha256));
    return known ? known->name : nullptr;
}

Mismatch OfJoiner(uint64_t version, uint8_t const sha256[32]) { return JudgeJoiner(g_supported, version, HashText(sha256), Current().version); }
Mismatch OfRefusal(uint64_t hostVersion) { return JudgeRefused(Current().version, hostVersion); }

Build const& Current() {
    static Build const build = [] {
        Build b;
        b.version = FileVersion();
        wchar_t path[MAX_PATH];
        DWORD len = GetModuleFileNameW(nullptr, path, MAX_PATH);
        b.hashed = len > 0 && len < MAX_PATH && HashFile(std::wstring(path, len), b.sha256);
        if (!b.hashed) std::fill(std::begin(b.sha256), std::end(b.sha256), uint8_t{0});
        b.supported = Supported(b.sha256);
        b.mismatch = Judge(g_supported, b.version, HashText(b.sha256));
        std::wstring const exe(path, len);
        Log("game build: version %s, %s sha256 %s: %s", VersionText(b.version).c_str(), ToUtf8(exe.substr(exe.find_last_of(L'\\') + 1)).c_str(),
            b.hashed ? Hex(b.sha256).c_str() : "(not readable)", b.supported                       ? b.supported
            : b.mismatch == Mismatch::Version ? "NOT a supported version"
            : b.mismatch == Mismatch::Unread  ? "NOT known to be a supported build: the file couldn't be read"
                                              : "NOT a supported build's file");
        return b;
    }();
    return build;
}

}
