#pragma once
#include "TrustedDevice.h"
#include "HostAdminPolicy.h"
#include <algorithm>
#include <cstdint>
#include <cstring>
#include <string>
#include <vector>
#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <winsock2.h>
#include <windows.h>
#include <wincrypt.h>
#include <sddl.h>
#include <shlobj.h>
#include <fstream>
#endif

namespace rc::svc {

inline constexpr uint32_t kServiceConfigVersion = 1;
inline constexpr std::size_t kMinServicePasswordLen = 12;
inline constexpr std::size_t kMaxServicePasswordLen = 63;

struct UnattendedConfig {
    uint16_t port = 5000;
    float captureScale = 0.5f;
    uint8_t jpegQuality = 75;
    uint8_t targetFPS = 30;
    uint8_t preferHardware = 1;
    uint8_t requireTrustedViewer = 1;
    std::string password;
    std::vector<std::string> allowedViewerIPs;
    rc::trust::Id hostId{};
    std::vector<rc::trust::Credential> trustedViewers;

    ~UnattendedConfig() {
        if (!password.empty()) rc::trust::wipe(password.data(), password.size());
    }
    UnattendedConfig() = default;
    UnattendedConfig(const UnattendedConfig&) = default;
    UnattendedConfig& operator=(const UnattendedConfig&) = default;
    UnattendedConfig(UnattendedConfig&&) noexcept = default;
    UnattendedConfig& operator=(UnattendedConfig&&) noexcept = default;
};

inline bool validUnattendedConfig(const UnattendedConfig& c) {
    if (c.port == 0) return false;
    if (!(c.captureScale >= 0.25f && c.captureScale <= 1.0f)) return false;
    if (c.jpegQuality < 10 || c.jpegQuality > 100) return false;
    if (c.targetFPS < 1 || c.targetFPS > 60) return false;
    if (c.password.size() < kMinServicePasswordLen || c.password.size() > kMaxServicePasswordLen) return false;
    if (!rc::validViewerAddresses(c.allowedViewerIPs)) return false;
    if (!rc::trust::nonzero(c.hostId)) return false;
    if (c.trustedViewers.size() > rc::trust::maxViewers) return false;
    for (const auto& cred : c.trustedViewers) {
        if (!cred.valid()) return false;
    }
    return true;
}

inline void appendBytes(std::vector<uint8_t>& out, const void* data, std::size_t n) {
    const auto* p = static_cast<const uint8_t*>(data);
    out.insert(out.end(), p, p + n);
}

inline bool readBytes(const uint8_t* buf, std::size_t total, std::size_t& off, void* dst, std::size_t n) {
    if (n > total || off > total - n) return false;
    memcpy(dst, buf + off, n);
    off += n;
    return true;
}

inline bool serializeConfig(const UnattendedConfig& c, std::vector<uint8_t>& out) {
    out.clear();
    if (!validUnattendedConfig(c)) return false;
    const uint32_t ver = kServiceConfigVersion;
    const uint8_t passLen = static_cast<uint8_t>(c.password.size());
    const uint8_t ipCount = static_cast<uint8_t>(c.allowedViewerIPs.size());
    const uint8_t credCount = static_cast<uint8_t>(c.trustedViewers.size());

    appendBytes(out, &ver, sizeof(ver));
    appendBytes(out, &c.port, sizeof(c.port));
    appendBytes(out, &c.captureScale, sizeof(c.captureScale));
    appendBytes(out, &c.jpegQuality, sizeof(c.jpegQuality));
    appendBytes(out, &c.targetFPS, sizeof(c.targetFPS));
    appendBytes(out, &c.preferHardware, sizeof(c.preferHardware));
    appendBytes(out, &c.requireTrustedViewer, sizeof(c.requireTrustedViewer));
    appendBytes(out, c.hostId.data(), c.hostId.size());
    appendBytes(out, &passLen, 1);
    appendBytes(out, c.password.data(), passLen);
    appendBytes(out, &ipCount, 1);
    for (const auto& ip : c.allowedViewerIPs) {
        if (ip.empty() || ip.size() > 15) { rc::trust::wipe(out.data(), out.size()); out.clear(); return false; }
        const uint8_t len = static_cast<uint8_t>(ip.size());
        appendBytes(out, &len, 1);
        appendBytes(out, ip.data(), len);
    }
    appendBytes(out, &credCount, 1);
    for (const auto& cred : c.trustedViewers) {
        const auto rec = rc::trust::encodeRecord(cred.id, cred.key);
        appendBytes(out, rec.data(), rec.size());
    }
    return true;
}

inline bool deserializeConfig(const uint8_t* data, std::size_t n, UnattendedConfig& out) {
    UnattendedConfig parsed{};
    std::size_t off = 0;
    uint32_t ver = 0;
    uint8_t passLen = 0, ipCount = 0, credCount = 0;
    if (!data || !readBytes(data, n, off, &ver, sizeof(ver)) || ver != kServiceConfigVersion) return false;
    if (!readBytes(data, n, off, &parsed.port, sizeof(parsed.port))) return false;
    if (!readBytes(data, n, off, &parsed.captureScale, sizeof(parsed.captureScale))) return false;
    if (!readBytes(data, n, off, &parsed.jpegQuality, sizeof(parsed.jpegQuality))) return false;
    if (!readBytes(data, n, off, &parsed.targetFPS, sizeof(parsed.targetFPS))) return false;
    if (!readBytes(data, n, off, &parsed.preferHardware, sizeof(parsed.preferHardware))) return false;
    if (!readBytes(data, n, off, &parsed.requireTrustedViewer, sizeof(parsed.requireTrustedViewer))) return false;
    if (parsed.preferHardware > 1 || parsed.requireTrustedViewer > 1) return false;
    if (!readBytes(data, n, off, parsed.hostId.data(), parsed.hostId.size())) return false;
    if (!readBytes(data, n, off, &passLen, 1)) return false;
    if (passLen < kMinServicePasswordLen || passLen > kMaxServicePasswordLen) return false;
    parsed.password.resize(passLen);
    if (!readBytes(data, n, off, parsed.password.data(), passLen)) return false;
    if (!readBytes(data, n, off, &ipCount, 1) || ipCount > rc::maxViewerAddresses) return false;
    for (uint8_t i = 0; i < ipCount; ++i) {
        uint8_t len = 0;
        if (!readBytes(data, n, off, &len, 1) || len == 0 || len > 15) return false;
        std::string ip(len, '\0');
        if (!readBytes(data, n, off, ip.data(), len)) return false;
        parsed.allowedViewerIPs.push_back(std::move(ip));
    }
    if (!readBytes(data, n, off, &credCount, 1) || credCount > rc::trust::maxViewers) return false;
    for (uint8_t i = 0; i < credCount; ++i) {
        uint8_t rec[rc::trust::recordSize]{};
        if (!readBytes(data, n, off, rec, sizeof(rec))) return false;
        rc::trust::Credential cred{};
        const bool ok = rc::trust::decodeRecord(rec, sizeof(rec), cred);
        rc::trust::wipe(rec, sizeof(rec));
        if (!ok) return false;
        parsed.trustedViewers.push_back(cred);
    }
    if (off != n || !validUnattendedConfig(parsed)) return false;
    out = std::move(parsed);
    return true;
}

inline bool findTrustedViewer(const UnattendedConfig& c, const rc::trust::Id& id, rc::trust::Credential& out) {
    for (const auto& cred : c.trustedViewers) {
        if (rc::trust::equal(cred.id.data(), id.data(), id.size())) {
            out = cred;
            return true;
        }
    }
    return false;
}

inline bool peerAllowedByService(const UnattendedConfig& c, const std::string& ip) {
    if (!rc::isLocalSessionPeer(ip)) return false;
    if (c.allowedViewerIPs.empty()) return true;
    return rc::viewerAddressListed(c.allowedViewerIPs, ip);
}

#ifdef _WIN32

inline bool serviceDataDir(std::wstring& dir) {
    wchar_t base[MAX_PATH]{};
    if (FAILED(SHGetFolderPathW(nullptr, CSIDL_COMMON_APPDATA, nullptr, SHGFP_TYPE_CURRENT, base))) return false;
    dir = std::wstring(base) + L"\\RemoteExpert";
    return true;
}

inline bool ensureStrictServiceDir(std::wstring& dir) {
    if (!serviceDataDir(dir)) return false;
    PSECURITY_DESCRIPTOR sd = nullptr;
    if (!ConvertStringSecurityDescriptorToSecurityDescriptorW(
            L"D:P(A;OICI;FA;;;SY)(A;OICI;FA;;;BA)", SDDL_REVISION_1, &sd, nullptr)) {
        return false;
    }
    SECURITY_ATTRIBUTES sa{sizeof(sa), sd, FALSE};
    const BOOL created = CreateDirectoryW(dir.c_str(), &sa);
    const DWORD err = GetLastError();
    if (!created && err != ERROR_ALREADY_EXISTS) {
        LocalFree(sd);
        return false;
    }
    // Enforce the strict ACL even if the directory already existed.
    SetFileSecurityW(dir.c_str(), DACL_SECURITY_INFORMATION | PROTECTED_DACL_SECURITY_INFORMATION, sd);
    LocalFree(sd);
    return true;
}

inline bool saveProtectedServiceConfig(const UnattendedConfig& cfg) {
    std::wstring dir;
    if (!ensureStrictServiceDir(dir)) return false;
    std::vector<uint8_t> plain;
    if (!serializeConfig(cfg, plain)) return false;

    DATA_BLOB inBlob{static_cast<DWORD>(plain.size()), plain.data()};
    DATA_BLOB outBlob{};
    const BOOL ok = CryptProtectData(&inBlob, L"RemoteExpertServiceConfig", nullptr, nullptr, nullptr,
                                     CRYPTPROTECT_LOCAL_MACHINE | CRYPTPROTECT_UI_FORBIDDEN, &outBlob);
    rc::trust::wipe(plain.data(), plain.size());
    if (!ok) return false;

    const std::wstring finalPath = dir + L"\\service_config.dat";
    const std::wstring tmpPath = dir + L"\\service_config.tmp";
    HANDLE h = CreateFileW(tmpPath.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS,
                           FILE_ATTRIBUTE_NORMAL | FILE_FLAG_WRITE_THROUGH, nullptr);
    bool written = false;
    if (h != INVALID_HANDLE_VALUE) {
        DWORD bytes = 0;
        written = WriteFile(h, outBlob.pbData, outBlob.cbData, &bytes, nullptr) && bytes == outBlob.cbData;
        FlushFileBuffers(h);
        CloseHandle(h);
    }
    LocalFree(outBlob.pbData);
    if (!written) { DeleteFileW(tmpPath.c_str()); return false; }
    if (!MoveFileExW(tmpPath.c_str(), finalPath.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
        DeleteFileW(tmpPath.c_str());
        return false;
    }
    return true;
}

inline bool loadProtectedServiceConfig(UnattendedConfig& cfg) {
    std::wstring dir;
    if (!serviceDataDir(dir)) return false;
    const std::wstring path = dir + L"\\service_config.dat";
    HANDLE h = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) return false;
    LARGE_INTEGER sz{};
    if (!GetFileSizeEx(h, &sz) || sz.QuadPart <= 0 || sz.QuadPart > 64 * 1024) {
        CloseHandle(h);
        return false;
    }
    std::vector<uint8_t> cipher(static_cast<std::size_t>(sz.QuadPart));
    DWORD got = 0;
    const BOOL readOk = ReadFile(h, cipher.data(), static_cast<DWORD>(cipher.size()), &got, nullptr) && got == cipher.size();
    CloseHandle(h);
    if (!readOk) return false;

    DATA_BLOB inBlob{static_cast<DWORD>(cipher.size()), cipher.data()};
    DATA_BLOB outBlob{};
    const BOOL ok = CryptUnprotectData(&inBlob, nullptr, nullptr, nullptr, nullptr,
                                       CRYPTPROTECT_UI_FORBIDDEN, &outBlob);
    if (!ok) return false;
    const bool parsed = deserializeConfig(outBlob.pbData, outBlob.cbData, cfg);
    SecureZeroMemory(outBlob.pbData, outBlob.cbData);
    LocalFree(outBlob.pbData);
    return parsed;
}
#endif

} // namespace rc::svc
