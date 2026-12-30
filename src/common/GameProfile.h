#pragma once

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif

#include <windows.h>
#include <bcrypt.h>

#include <cstdint>
#include <cstring>
#include <string>
#include <vector>

#pragma comment(lib, "bcrypt.lib")

#ifndef NT_SUCCESS
#define NT_SUCCESS(status) (((NTSTATUS)(status)) >= 0)
#endif

namespace frameunlock
{
    struct GameProfile
    {
        const wchar_t* exeName;
        const wchar_t* edition;
        uint32_t imageSize;
        uint32_t timestamp;
        const char* sha256;

        // ChangeFOV is the frame-update hook anchor; SetFrameCount and
        // SetSyncCount are called directly. DisplayFog is the optional
        // fog-suppression hook.
        uint32_t changeFovRva;
        const uint8_t* changeFovSignature;
        size_t changeFovSignatureLength;

        uint32_t setFrameCountRva;
        const uint8_t* setFrameCountSignature;
        size_t setFrameCountSignatureLength;

        uint32_t setSyncCountRva;
        const uint8_t* setSyncCountSignature;
        size_t setSyncCountSignatureLength;

        uint32_t displayFogRva;
        const uint8_t* displayFogSignature;
        size_t displayFogSignatureLength;
    };

    // Verified against the installed CN 7.3 YuanShen.exe and the public
    // 7.3 UnlockerIsland source snapshot used for the analysis.
    inline constexpr uint8_t kChangeFovSignature[] = {
        0x40, 0x53, 0x48, 0x83, 0xEC, 0x60, 0x0F, 0x29, 0x74, 0x24, 0x50, 0x48, 0x8B,
        0xD9, 0x0F, 0x28, 0xF1, 0xE8, 0x2A, 0xC9, 0xD4, 0xFF, 0x48, 0x85
    };

    inline constexpr uint8_t kSetFrameCountSignatureCn[] = {
        0xE9, 0xDB, 0xF6, 0xD2, 0x00, 0xCC, 0xCC, 0xCC
    };
    inline constexpr uint8_t kSetFrameCountSignatureOs[] = {
        0xE9, 0x6B, 0xC4, 0xD2, 0x00, 0xCC, 0xCC, 0xCC
    };

    inline constexpr uint8_t kSetSyncCountSignatureCn[] = {
        0x40, 0x53, 0x48, 0x83, 0xEC, 0x20, 0x8B, 0xD9, 0xE8, 0xA3,
        0x78, 0xE3, 0x00, 0x8B, 0xD3, 0x48, 0x8B, 0xC8, 0x48, 0x83,
        0xC4, 0x20, 0x5B, 0xE9
    };
    inline constexpr uint8_t kSetSyncCountSignatureOs[] = {
        0x40, 0x53, 0x48, 0x83, 0xEC, 0x20, 0x8B, 0xD9, 0xE8, 0x73,
        0x84, 0xE3, 0x00, 0x8B, 0xD3, 0x48, 0x8B, 0xC8, 0x48, 0x83,
        0xC4, 0x20, 0x5B, 0xE9
    };
    inline constexpr uint8_t kDisplayFogSignature[] = {
        0x0F, 0xB6, 0x02, 0x88, 0x01, 0x8B, 0x42, 0x04, 0x89, 0x41, 0x04, 0xF3,
        0x0F, 0x10, 0x52, 0x14, 0xF3, 0x0F, 0x10, 0x4A, 0x10, 0xF3, 0x0F, 0x10
    };

    inline constexpr GameProfile kGameProfiles[] = {
        {
            L"YuanShen.exe",
            L"国服 7.3",
            0x164BE000u,
            0x6B0FE040u,
            "b77b586ddc5d69ec7f1f70db3c44dcf18fe2a59842f7277427215a4c99f7645e",
            0x01514310u,
            kChangeFovSignature,
            sizeof(kChangeFovSignature),
            0x004EBD70u,
            kSetFrameCountSignatureCn,
            sizeof(kSetFrameCountSignatureCn),
            0x004E46C0u,
            kSetSyncCountSignatureCn,
            sizeof(kSetSyncCountSignatureCn),
            0x0152A070u,
            kDisplayFogSignature,
            sizeof(kDisplayFogSignature),
        },
        {
            L"GenshinImpact.exe",
            L"国际服 7.3",
            0x164CB000u,
            0x6B0FEFC5u,
            "c4710d789c15879e99c9239d96ed2b8f78fe4d500bfac5e626e50dc63de8b7dc",
            0x0150C150u,
            kChangeFovSignature,
            sizeof(kChangeFovSignature),
            0x004E6E20u,
            kSetFrameCountSignatureOs,
            sizeof(kSetFrameCountSignatureOs),
            0x004DB930u,
            kSetSyncCountSignatureOs,
            sizeof(kSetSyncCountSignatureOs),
            0x01521EB0u,
            kDisplayFogSignature,
            sizeof(kDisplayFogSignature),
        },
    };

    inline constexpr size_t GetGameProfileCount() noexcept
    {
        return sizeof(kGameProfiles) / sizeof(kGameProfiles[0]);
    }

    inline const GameProfile* FindProfileByHash(const std::string& sha256) noexcept
    {
        for (const auto& profile : kGameProfiles)
        {
            if (sha256.size() == 64 && std::memcmp(sha256.data(), profile.sha256, 64) == 0)
                return &profile;
        }
        return nullptr;
    }

    inline const GameProfile* FindProfileByHeaders(const wchar_t* exeName,
                                                   uint32_t imageSize,
                                                   uint32_t timestamp) noexcept
    {
        if (exeName == nullptr) return nullptr;
        for (const auto& profile : kGameProfiles)
        {
            if (_wcsicmp(exeName, profile.exeName) == 0 &&
                imageSize == profile.imageSize &&
                timestamp == profile.timestamp)
            {
                return &profile;
            }
        }
        return nullptr;
    }

    // SHA-256 of a file using the Windows CNG API, so neither binary needs
    // a third-party crypto dependency.
    inline bool ComputeFileSha256(const wchar_t* path, std::string& hexOut, DWORD& errorOut)
    {
        hexOut.clear();
        errorOut = ERROR_SUCCESS;

        HANDLE file = CreateFileW(path, GENERIC_READ,
                                  FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                                  nullptr, OPEN_EXISTING, FILE_FLAG_SEQUENTIAL_SCAN, nullptr);
        if (file == INVALID_HANDLE_VALUE)
        {
            errorOut = GetLastError();
            return false;
        }

        BCRYPT_ALG_HANDLE algorithm = nullptr;
        BCRYPT_HASH_HANDLE hash = nullptr;
        PUCHAR hashObject = nullptr;
        std::vector<UCHAR> digest;
        bool ok = false;

        DWORD objectLength = 0;
        DWORD hashLength = 0;
        DWORD bytesWritten = 0;

        if (!NT_SUCCESS(BCryptOpenAlgorithmProvider(&algorithm, BCRYPT_SHA256_ALGORITHM,
                                                    nullptr, 0)))
            goto cleanup;
        if (!NT_SUCCESS(BCryptGetProperty(algorithm, BCRYPT_OBJECT_LENGTH,
                                         reinterpret_cast<PUCHAR>(&objectLength),
                                         sizeof(objectLength), &bytesWritten, 0)))
            goto cleanup;
        if (!NT_SUCCESS(BCryptGetProperty(algorithm, BCRYPT_HASH_LENGTH,
                                         reinterpret_cast<PUCHAR>(&hashLength),
                                         sizeof(hashLength), &bytesWritten, 0)))
            goto cleanup;

        hashObject = static_cast<PUCHAR>(HeapAlloc(GetProcessHeap(), 0, objectLength));
        digest.resize(hashLength);
        if (hashObject == nullptr)
        {
            errorOut = ERROR_NOT_ENOUGH_MEMORY;
            goto cleanup;
        }
        if (!NT_SUCCESS(BCryptCreateHash(algorithm, &hash, hashObject, objectLength,
                                         nullptr, 0, 0)))
            goto cleanup;

        {
            std::vector<UCHAR> buffer(64 * 1024);
            for (;;)
            {
                DWORD bytesRead = 0;
                if (!ReadFile(file, buffer.data(), static_cast<DWORD>(buffer.size()),
                              &bytesRead, nullptr))
                {
                    errorOut = GetLastError();
                    if (errorOut == ERROR_HANDLE_EOF)
                        break;
                    goto cleanup;
                }
                if (bytesRead == 0)
                    break;
                if (!NT_SUCCESS(BCryptHashData(hash, buffer.data(), bytesRead, 0)))
                    goto cleanup;
            }
        }

        if (!NT_SUCCESS(BCryptFinishHash(hash, digest.data(), hashLength, 0)))
            goto cleanup;

        static constexpr char kHex[] = "0123456789abcdef";
        hexOut.resize(static_cast<size_t>(hashLength) * 2);
        for (DWORD i = 0; i < hashLength; ++i)
        {
            hexOut[static_cast<size_t>(i) * 2] = kHex[digest[i] >> 4];
            hexOut[static_cast<size_t>(i) * 2 + 1] = kHex[digest[i] & 0x0F];
        }
        ok = true;

    cleanup:
        if (hash != nullptr)
            BCryptDestroyHash(hash);
        if (hashObject != nullptr)
            HeapFree(GetProcessHeap(), 0, hashObject);
        if (algorithm != nullptr)
            BCryptCloseAlgorithmProvider(algorithm, 0);
        CloseHandle(file);
        if (!ok && errorOut == ERROR_SUCCESS)
            errorOut = ERROR_GEN_FAILURE;
        return ok;
    }
}
