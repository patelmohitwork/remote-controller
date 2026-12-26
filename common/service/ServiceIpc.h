#pragma once
#include <cstddef>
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
#include <sddl.h>
#endif

namespace rc::svc {

inline constexpr uint32_t kIpcMagic = 0x52435331u; // "RCS1"
inline constexpr int kWorkerExitOk = 0;
inline constexpr int kWorkerExitDesktopChanged = 42;
inline constexpr int kWorkerExitMonitorChanged = 43;
inline constexpr int kWorkerExitFailed = 44;

inline constexpr uint32_t kMaxIpcFrameBytes = 8u * 1024u * 1024u;
inline constexpr uint32_t kMaxIpcClipboardBytes = 1000000u;
inline constexpr uint32_t kMaxIpcLogBytes = 512u;

enum IpcMsgType : uint8_t {
    // Worker -> Service
    IPC_WORKER_HELLO     = 0x01,
    IPC_FRAME_JPEG       = 0x02,
    IPC_FRAME_H264       = 0x03,
    IPC_CLIPBOARD_TEXT   = 0x04,
    IPC_WORKER_LOG       = 0x05,
    IPC_DESKTOP_CHANGED  = 0x06, // payload: "Default" or "Winlogon" (ASCII, no null)

    // Service -> Worker
    IPC_START_CONFIG     = 0x10,
    IPC_CONTROL_MOUSE    = 0x11,
    IPC_CONTROL_KEYBOARD = 0x12,
    IPC_SPECIAL_KEY      = 0x13,
    IPC_SET_CLIPBOARD    = 0x14,
    IPC_KEYFRAME_REQ     = 0x15,
    IPC_SHUTDOWN         = 0x16,

    // Control pipe (Admin CLI <-> Running Service)
    IPC_CTRL_STATUS       = 0x30,
    IPC_CTRL_RELOAD       = 0x31,
    IPC_CTRL_BEGIN_ENROLL = 0x32,
    IPC_CTRL_ENROLL_CODE  = 0x33, // Service -> CLI: 32-char pairing display string
    IPC_CTRL_ENROLL_REPLY = 0x34, // CLI -> Service: 1 byte ('Y' or 'N')
    IPC_CTRL_RESPONSE     = 0x35, // Service -> CLI: UTF-8 status message
};

#pragma pack(push, 1)
struct IpcHeader {
    uint32_t magic = kIpcMagic;
    uint8_t  type = 0;
    uint32_t length = 0;
};

struct WorkerHello {
    uint16_t width = 0;
    uint16_t height = 0;
    uint16_t fullWidth = 0;
    uint16_t fullHeight = 0;
    float    scale = 0.5f;
    uint8_t  desktopIsWinlogon = 0;
    uint8_t  h264Available = 0;
};

struct WorkerStartConfig {
    float   scale = 0.5f;
    uint8_t quality = 75;
    uint8_t fps = 30;
    uint8_t useH264 = 1;
    uint8_t preferHardware = 1;
    uint8_t bitratePercent = 100;
    uint8_t forceGdi = 0;
};
#pragma pack(pop)

inline constexpr uint32_t ipcMaxPayload(uint8_t type) {
    switch (type) {
    case IPC_WORKER_HELLO:     return sizeof(WorkerHello);
    case IPC_FRAME_JPEG:       return 64u + kMaxIpcFrameBytes;
    case IPC_FRAME_H264:       return 64u + kMaxIpcFrameBytes;
    case IPC_CLIPBOARD_TEXT:   return kMaxIpcClipboardBytes;
    case IPC_WORKER_LOG:       return kMaxIpcLogBytes;
    case IPC_DESKTOP_CHANGED:  return 32u;
    case IPC_START_CONFIG:     return sizeof(WorkerStartConfig);
    case IPC_CONTROL_MOUSE:    return 64u;
    case IPC_CONTROL_KEYBOARD: return 64u;
    case IPC_SPECIAL_KEY:      return 16u;
    case IPC_SET_CLIPBOARD:    return kMaxIpcClipboardBytes;
    case IPC_KEYFRAME_REQ:     return 0u;
    case IPC_SHUTDOWN:         return 0u;
    case IPC_CTRL_STATUS:      return 0u;
    case IPC_CTRL_RELOAD:      return 0u;
    case IPC_CTRL_BEGIN_ENROLL:return 0u;
    case IPC_CTRL_ENROLL_CODE: return 128u;
    case IPC_CTRL_ENROLL_REPLY:return 1u;
    case IPC_CTRL_RESPONSE:    return 2048u;
    default:                   return 0u;
    }
}

inline bool validIpcHeader(const IpcHeader& hdr) {
    if (hdr.magic != kIpcMagic) return false;
    switch (hdr.type) {
    case IPC_WORKER_HELLO:     return hdr.length == sizeof(WorkerHello);
    case IPC_FRAME_JPEG:
    case IPC_FRAME_H264:       return hdr.length > 0 && hdr.length <= ipcMaxPayload(hdr.type);
    case IPC_CLIPBOARD_TEXT:
    case IPC_SET_CLIPBOARD:    return hdr.length <= kMaxIpcClipboardBytes;
    case IPC_WORKER_LOG:       return hdr.length <= kMaxIpcLogBytes;
    case IPC_DESKTOP_CHANGED:  return hdr.length > 0 && hdr.length <= 32u;
    case IPC_START_CONFIG:     return hdr.length == sizeof(WorkerStartConfig);
    case IPC_CONTROL_MOUSE:
    case IPC_CONTROL_KEYBOARD: return hdr.length > 0 && hdr.length <= 64u;
    case IPC_SPECIAL_KEY:      return hdr.length > 0 && hdr.length <= 16u;
    case IPC_KEYFRAME_REQ:
    case IPC_SHUTDOWN:
    case IPC_CTRL_STATUS:
    case IPC_CTRL_RELOAD:
    case IPC_CTRL_BEGIN_ENROLL:return hdr.length == 0u;
    case IPC_CTRL_ENROLL_CODE: return hdr.length > 0 && hdr.length <= 128u;
    case IPC_CTRL_ENROLL_REPLY:return hdr.length == 1u;
    case IPC_CTRL_RESPONSE:    return hdr.length <= 2048u;
    default:                   return false;
    }
}

inline bool validDesktopName(const std::string& name) {
    return name == "Default" || name == "Winlogon";
}

inline bool validWorkerPipePrefix(const std::wstring& name) {
    constexpr const wchar_t* kPrefix = L"\\\\.\\pipe\\RemoteExpertSvc_";
    const std::wstring prefix(kPrefix);
    if (name.size() != prefix.size() + 32 || name.rfind(prefix, 0) != 0) return false;
    for (std::size_t i = prefix.size(); i < name.size(); ++i) {
        const wchar_t c = name[i];
        const bool isHex = (c >= L'0' && c <= L'9') || (c >= L'a' && c <= L'f');
        if (!isHex) return false;
    }
    return true;
}

inline constexpr const wchar_t* kControlPipeName = L"\\\\.\\pipe\\RemoteExpertSvcControl";
inline constexpr const wchar_t* kServiceName = L"RemoteExpertService";
inline constexpr const wchar_t* kServiceDisplayName = L"Remote Expert Unattended Service";

#ifdef _WIN32

inline bool pipeWriteAll(HANDLE h, const void* data, std::size_t len) {
    const auto* p = static_cast<const uint8_t*>(data);
    std::size_t sent = 0;
    while (sent < len) {
        DWORD chunk = static_cast<DWORD>((len - sent) > 65536 ? 65536 : (len - sent));
        DWORD written = 0;
        if (!WriteFile(h, p + sent, chunk, &written, nullptr) || written == 0) return false;
        sent += written;
    }
    return true;
}

inline bool pipeReadAll(HANDLE h, void* data, std::size_t len) {
    auto* p = static_cast<uint8_t*>(data);
    std::size_t got = 0;
    while (got < len) {
        DWORD chunk = static_cast<DWORD>((len - got) > 65536 ? 65536 : (len - got));
        DWORD read = 0;
        if (!ReadFile(h, p + got, chunk, &read, nullptr) || read == 0) return false;
        got += read;
    }
    return true;
}

inline bool sendIpc(HANDLE h, uint8_t type, const void* payload, std::size_t len) {
    IpcHeader hdr{};
    hdr.magic = kIpcMagic;
    hdr.type = type;
    hdr.length = static_cast<uint32_t>(len);
    if (!validIpcHeader(hdr)) return false;
    if (!pipeWriteAll(h, &hdr, sizeof(hdr))) return false;
    if (len > 0 && (!payload || !pipeWriteAll(h, payload, len))) return false;
    return true;
}

inline bool recvIpc(HANDLE h, IpcHeader& hdr, std::vector<uint8_t>& payload) {
    if (!pipeReadAll(h, &hdr, sizeof(hdr))) return false;
    if (!validIpcHeader(hdr)) return false;
    payload.resize(hdr.length);
    if (hdr.length > 0 && !pipeReadAll(h, payload.data(), hdr.length)) return false;
    return true;
}

// Create a strict SYSTEM + Administrators-only named pipe, rejecting remote clients.
inline HANDLE createSystemPipe(const std::wstring& pipeName, DWORD outBuf = 256 * 1024, DWORD inBuf = 256 * 1024) {
    PSECURITY_DESCRIPTOR sd = nullptr;
    if (!ConvertStringSecurityDescriptorToSecurityDescriptorW(
            L"D:P(A;;GA;;;SY)(A;;GA;;;BA)", SDDL_REVISION_1, &sd, nullptr)) {
        return INVALID_HANDLE_VALUE;
    }
    SECURITY_ATTRIBUTES sa{sizeof(sa), sd, FALSE};
    HANDLE h = CreateNamedPipeW(
        pipeName.c_str(),
        PIPE_ACCESS_DUPLEX,
        PIPE_TYPE_BYTE | PIPE_READMODE_BYTE | PIPE_WAIT | PIPE_REJECT_REMOTE_CLIENTS,
        1,
        outBuf, inBuf,
        5000,
        &sa);
    LocalFree(sd);
    return h;
}
#endif

} // namespace rc::svc
