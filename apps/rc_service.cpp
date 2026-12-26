/*
 * Remote Expert - Unattended Windows Service (Session 0 -> Active Console Bridge)
 *
 * Runs as a documented Windows SCM service under LocalSystem so an authorized
 * viewer can reach an unattended laptop across:
 *   - Pre-login / boot sign-in screen (WinSta0\Winlogon)
 *   - Lock screen / Ctrl+Alt+Del (WinSta0\Winlogon)
 *   - UAC Secure Desktop prompts (WinSta0\Winlogon)
 *   - Normal and elevated interactive apps (WinSta0\Default)
 *
 * Security model:
 *   - Never modifies Windows UAC policies (PromptOnSecureDesktop stays enabled).
 *   - Never bypasses Windows sign-in or Remote Expert authentication.
 *   - Requires a locally configured 12-63 byte password stored via DPAPI
 *     (CRYPTPROTECT_LOCAL_MACHINE) in %ProgramData%\RemoteExpert\ (SYSTEM +
 *     Administrators DACL only).
 *   - Defaults to requiring a locally enrolled trusted viewer credential
 *     (RC-PAIR-3 mutual HMAC transcript proof + password). Password-only mode
 *     requires explicit local owner opt-in during --configure.
 *   - Enforces private LAN / Tailscale IPv4 filtering and optional exact IP allowlist.
 *   - Built-in file transfer tools remain disabled in unattended service mode.
 *   - Session worker IPC uses a random-named pipe with SYSTEM + Administrators
 *     DACL and PIPE_REJECT_REMOTE_CLIENTS.
 */

#include "rc_common.h"
#include "SessionPairing.h"
#include "SessionConsent.h"
#include "SessionDisconnect.h"
#include "ProtectedDesktopPolicy.h"
#include "VideoNegotiation.h"
#include "H264.h"
#include "ServiceIpc.h"
#include "ServiceConfig.h"
#include "ServiceControl.h"
#include "ServiceLog.h"

#include <atomic>
#include <chrono>
#include <conio.h>
#include <csignal>
#include <cwchar>
#include <iostream>
#include <mutex>
#include <shellapi.h>
#include <sstream>
#include <string>
#include <thread>
#include <userenv.h>
#include <vector>
#include <wtsapi32.h>

#pragma comment(lib, "advapi32.lib")
#pragma comment(lib, "crypt32.lib")
#pragma comment(lib, "userenv.lib")
#pragma comment(lib, "wtsapi32.lib")
#pragma comment(lib, "shell32.lib")
#pragma comment(lib, "ws2_32.lib")

namespace {

static SERVICE_STATUS_HANDLE g_statusHandle = nullptr;
static SERVICE_STATUS g_serviceStatus{};
static std::atomic<bool> g_stopRequested{false};
static std::atomic<bool> g_sessionActive{false};
static std::atomic<DWORD> g_activeConsoleSession{0};
static std::mutex g_configMutex;
static rc::svc::UnattendedConfig g_svcConfig;
static bool g_configLoaded = false;

static std::mutex g_enrollMutex;
static bool g_enrollPending = false;
static HANDLE g_enrollPipe = INVALID_HANDLE_VALUE;
static std::atomic<ULONGLONG> g_enrollDeadline{0};

static bool IsCurrentProcessElevated() {
    HANDLE token = nullptr;
    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &token)) return false;
    TOKEN_ELEVATION elev{};
    DWORD bytes = 0;
    const BOOL ok = GetTokenInformation(token, TokenElevation, &elev, sizeof(elev), &bytes);
    CloseHandle(token);
    return ok && elev.TokenIsElevated != 0;
}

static void SetServiceState(DWORD state, DWORD win32Exit = NO_ERROR, DWORD waitHint = 0) {
    if (!g_statusHandle) return;
    g_serviceStatus.dwServiceType = SERVICE_WIN32_OWN_PROCESS;
    g_serviceStatus.dwCurrentState = state;
    g_serviceStatus.dwControlsAccepted = (state == SERVICE_START_PENDING) ? 0 : (SERVICE_ACCEPT_STOP | SERVICE_ACCEPT_SHUTDOWN);
    g_serviceStatus.dwWin32ExitCode = win32Exit;
    g_serviceStatus.dwWaitHint = waitHint;
    g_serviceStatus.dwCheckPoint = (state == SERVICE_RUNNING || state == SERVICE_STOPPED) ? 0 : g_serviceStatus.dwCheckPoint + 1;
    SetServiceStatus(g_statusHandle, &g_serviceStatus);
}

static std::wstring GenerateWorkerPipeName() {
    uint8_t raw[16]{};
    if (!remote_controller::crypto::SecureChannel::RandomBytes(raw, sizeof(raw))) {
        return L"";
    }
    constexpr wchar_t hex[] = L"0123456789abcdef";
    std::wstring name = L"\\\\.\\pipe\\RemoteExpertSvc_";
    for (uint8_t b : raw) {
        name.push_back(hex[b >> 4]);
        name.push_back(hex[b & 0x0F]);
    }
    return name;
}

static std::wstring ServiceExePath() {
    wchar_t buf[32768]{};
    const DWORD n = GetModuleFileNameW(nullptr, buf, static_cast<DWORD>(std::size(buf)));
    return (n && n < std::size(buf)) ? std::wstring(buf, n) : std::wstring{};
}

static std::wstring AgentExePath() {
    const std::wstring self = ServiceExePath();
    const auto slash = self.find_last_of(L"\\/");
    if (slash == std::wstring::npos) return L"";
    return self.substr(0, slash + 1) + L"rc_agent.exe";
}

static bool ReloadConfigLocked() {
    rc::svc::UnattendedConfig loaded{};
    if (!rc::svc::loadProtectedServiceConfig(loaded)) return false;
    g_svcConfig = std::move(loaded);
    g_configLoaded = true;
    return true;
}

static bool ReloadConfig() {
    std::lock_guard<std::mutex> lock(g_configMutex);
    return ReloadConfigLocked();
}

static rc::svc::UnattendedConfig SnapshotConfig(bool& ok) {
    std::lock_guard<std::mutex> lock(g_configMutex);
    ok = g_configLoaded;
    return g_svcConfig;
}

static DWORD PickActiveInteractiveSessionId() {
    const DWORD consoleId = WTSGetActiveConsoleSessionId();
    PWTS_SESSION_INFOW sessions = nullptr;
    DWORD count = 0;
    if (WTSEnumerateSessionsW(WTS_CURRENT_SERVER_HANDLE, 0, 1, &sessions, &count)) {
        DWORD activeNonZero = 0xFFFFFFFFu;
        bool consoleIsActive = false;
        for (DWORD i = 0; i < count; ++i) {
            const DWORD sid = sessions[i].SessionId;
            if (sid == 0) continue;
            if (sessions[i].State == WTSActive) {
                if (sid == consoleId) consoleIsActive = true;
                else if (activeNonZero == 0xFFFFFFFFu) activeNonZero = sid;
            }
        }
        WTSFreeMemory(sessions);
        // Prefer the physical console if it is active; otherwise follow an active
        // Hyper-V Enhanced Session / interactive session (e.g. session 2).
        if (consoleIsActive) return consoleId;
        if (activeNonZero != 0xFFFFFFFFu) return activeNonZero;
    }
    return consoleId;
}

static void TriggerSoftwareSAS() {
    HMODULE hSas = LoadLibraryW(L"sas.dll");
    if (!hSas) {
        rc::svc::serviceLog("SendSAS unavailable: sas.dll could not be loaded.");
        return;
    }
    using PfnSendSAS = void(WINAPI*)(BOOL);
    auto fn = reinterpret_cast<PfnSendSAS>(GetProcAddress(hSas, "SendSAS"));
    if (fn) {
        fn(FALSE);
        rc::svc::serviceLog("SendSAS(FALSE) invoked (requires Windows SoftwareSASGeneration policy to take effect).");
    } else {
        rc::svc::serviceLog("SendSAS export not found in sas.dll.");
    }
    FreeLibrary(hSas);
}

static bool SpawnSessionWorker(DWORD sessionId, const std::string& desktopName,
                               const std::wstring& pipeName, PROCESS_INFORMATION& outPi) {
    ZeroMemory(&outPi, sizeof(outPi));
    if (!rc::svc::validDesktopName(desktopName) || !rc::svc::validWorkerPipePrefix(pipeName)) return false;
    const std::wstring agentExe = AgentExePath();
    if (agentExe.empty() || GetFileAttributesW(agentExe.c_str()) == INVALID_FILE_ATTRIBUTES) {
        rc::svc::serviceLog("rc_agent.exe not found beside rc_service.exe.");
        return false;
    }
    const auto slash = agentExe.find_last_of(L"\\/");
    const std::wstring workDir = agentExe.substr(0, slash);

    HANDLE selfToken = nullptr;
    if (!OpenProcessToken(GetCurrentProcess(),
                          TOKEN_DUPLICATE | TOKEN_QUERY | TOKEN_ADJUST_DEFAULT | TOKEN_ASSIGN_PRIMARY,
                          &selfToken)) {
        rc::svc::serviceLog("OpenProcessToken failed: err=" + std::to_string(GetLastError()));
        return false;
    }

    HANDLE primaryToken = nullptr;
    const BOOL dupOk = DuplicateTokenEx(selfToken, MAXIMUM_ALLOWED, nullptr,
                                        SecurityIdentification, TokenPrimary, &primaryToken);
    CloseHandle(selfToken);
    if (!dupOk) {
        rc::svc::serviceLog("DuplicateTokenEx failed: err=" + std::to_string(GetLastError()));
        return false;
    }

    if (!SetTokenInformation(primaryToken, TokenSessionId, &sessionId, sizeof(sessionId))) {
        rc::svc::serviceLog("SetTokenInformation(TokenSessionId=" + std::to_string(sessionId) +
                            ") failed: err=" + std::to_string(GetLastError()));
        CloseHandle(primaryToken);
        return false;
    }

    const std::wstring desktopW(desktopName.begin(), desktopName.end());
    std::wstring cmdLine = L"\"" + agentExe + L"\" --service-worker --pipe \"" + pipeName +
                           L"\" --desktop " + desktopW;
    std::wstring desktopField = L"WinSta0\\" + desktopW;

    STARTUPINFOW si{};
    si.cb = sizeof(si);
    si.lpDesktop = desktopField.data();
    si.dwFlags = STARTF_USESHOWWINDOW;
    si.wShowWindow = SW_HIDE;

    LPVOID env = nullptr;
    CreateEnvironmentBlock(&env, primaryToken, FALSE);
    DWORD flags = CREATE_UNICODE_ENVIRONMENT | CREATE_NO_WINDOW | HIGH_PRIORITY_CLASS;

    const BOOL created = CreateProcessAsUserW(
        primaryToken,
        agentExe.c_str(),
        cmdLine.data(),
        nullptr, nullptr, FALSE,
        flags,
        env,
        workDir.c_str(),
        &si,
        &outPi);
    const DWORD err = GetLastError();
    if (env) DestroyEnvironmentBlock(env);
    CloseHandle(primaryToken);

    if (!created) {
        rc::svc::serviceLog("CreateProcessAsUserW failed (session=" + std::to_string(sessionId) +
                            " desktop=" + desktopName + " err=" + std::to_string(err) + ").");
        return false;
    }
    rc::svc::serviceLog("Spawned worker PID=" + std::to_string(outPi.dwProcessId) +
                        " session=" + std::to_string(sessionId) + " desktop=" + desktopName);
    return true;
}

static bool ConnectWorkerPipeWithWait(HANDLE pipe, HANDLE procHandle, DWORD timeoutMs = 5000) {
    // Wait asynchronously or poll safely using PeekNamedPipe / non-blocking overlapped connect.
    OVERLAPPED ov{};
    ov.hEvent = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    if (!ov.hEvent) return false;
    const BOOL connected = ConnectNamedPipe(pipe, &ov);
    bool ok = false;
    if (connected) {
        ok = true;
    } else {
        const DWORD err = GetLastError();
        if (err == ERROR_PIPE_CONNECTED) {
            ok = true;
        } else if (err == ERROR_IO_PENDING) {
            const HANDLE waitHandles[2] = {ov.hEvent, procHandle};
            const DWORD w = WaitForMultipleObjects(2, waitHandles, FALSE, timeoutMs);
            if (w == WAIT_OBJECT_0) {
                DWORD dummy = 0;
                ok = GetOverlappedResult(pipe, &ov, &dummy, FALSE) != FALSE;
            } else {
                CancelIo(pipe);
            }
        }
    }
    CloseHandle(ov.hEvent);
    return ok;
}

static HANDLE CreateOverlappedSystemPipe(const std::wstring& pipeName) {
    PSECURITY_DESCRIPTOR sd = nullptr;
    if (!ConvertStringSecurityDescriptorToSecurityDescriptorW(
            L"D:P(A;;GA;;;SY)(A;;GA;;;BA)", SDDL_REVISION_1, &sd, nullptr)) {
        return INVALID_HANDLE_VALUE;
    }
    SECURITY_ATTRIBUTES sa{sizeof(sa), sd, FALSE};
    HANDLE h = CreateNamedPipeW(
        pipeName.c_str(),
        PIPE_ACCESS_DUPLEX | FILE_FLAG_OVERLAPPED,
        PIPE_TYPE_BYTE | PIPE_READMODE_BYTE | PIPE_WAIT | PIPE_REJECT_REMOTE_CLIENTS,
        1,
        512 * 1024, 512 * 1024,
        5000,
        &sa);
    LocalFree(sd);
    return h;
}

static bool PipeWriteSync(HANDLE h, const void* data, std::size_t len, std::atomic<bool>& cancelFlag) {
    const auto* p = static_cast<const uint8_t*>(data);
    std::size_t sent = 0;
    while (sent < len && !cancelFlag.load()) {
        OVERLAPPED ov{};
        ov.hEvent = CreateEventW(nullptr, TRUE, FALSE, nullptr);
        if (!ov.hEvent) return false;
        DWORD chunk = static_cast<DWORD>((len - sent) > 65536 ? 65536 : (len - sent));
        DWORD written = 0;
        BOOL ok = WriteFile(h, p + sent, chunk, &written, &ov);
        if (!ok && GetLastError() == ERROR_IO_PENDING) {
            const DWORD w = WaitForSingleObject(ov.hEvent, 5000);
            if (w == WAIT_OBJECT_0) ok = GetOverlappedResult(h, &ov, &written, FALSE);
            else { CancelIo(h); ok = FALSE; }
        }
        CloseHandle(ov.hEvent);
        if (!ok || written == 0) return false;
        sent += written;
    }
    return sent == len;
}

static bool PipeReadSync(HANDLE h, void* data, std::size_t len, std::atomic<bool>& cancelFlag,
                         DWORD waitMs = 15000, bool* outIdle = nullptr) {
    if (outIdle) *outIdle = false;
    auto* p = static_cast<uint8_t*>(data);
    std::size_t got = 0;
    while (got < len && !cancelFlag.load() && !g_stopRequested.load()) {
        OVERLAPPED ov{};
        ov.hEvent = CreateEventW(nullptr, TRUE, FALSE, nullptr);
        if (!ov.hEvent) return false;
        DWORD chunk = static_cast<DWORD>((len - got) > 65536 ? 65536 : (len - got));
        DWORD readBytes = 0;
        BOOL ok = ReadFile(h, p + got, chunk, &readBytes, &ov);
        if (!ok && GetLastError() == ERROR_IO_PENDING) {
            const ULONGLONG deadline = GetTickCount64() + waitMs;
            while (!cancelFlag.load() && !g_stopRequested.load()) {
                const ULONGLONG now = GetTickCount64();
                if (now >= deadline) {
                    CancelIo(h);
                    if (outIdle && got == 0) *outIdle = true;
                    ok = FALSE;
                    break;
                }
                const DWORD slice = static_cast<DWORD>(std::min<ULONGLONG>(200, deadline - now));
                const DWORD w = WaitForSingleObject(ov.hEvent, slice);
                if (w == WAIT_OBJECT_0) { ok = GetOverlappedResult(h, &ov, &readBytes, FALSE); break; }
                if (w != WAIT_TIMEOUT) { CancelIo(h); ok = FALSE; break; }
            }
            if (cancelFlag.load() || g_stopRequested.load()) { CancelIo(h); ok = FALSE; }
        }
        CloseHandle(ov.hEvent);
        if (!ok || readBytes == 0) return false;
        got += readBytes;
    }
    return got == len;
}

static bool SendOvIpc(HANDLE h, uint8_t type, const void* payload, std::size_t len, std::atomic<bool>& cancelFlag) {
    rc::svc::IpcHeader hdr{rc::svc::kIpcMagic, type, static_cast<uint32_t>(len)};
    if (!rc::svc::validIpcHeader(hdr)) return false;
    if (!PipeWriteSync(h, &hdr, sizeof(hdr), cancelFlag)) return false;
    if (len > 0 && (!payload || !PipeWriteSync(h, payload, len, cancelFlag))) return false;
    return true;
}

static bool RecvOvIpc(HANDLE h, rc::svc::IpcHeader& hdr, std::vector<uint8_t>& payload,
                      std::atomic<bool>& cancelFlag, DWORD waitMs = 15000, bool* outIdle = nullptr) {
    if (!PipeReadSync(h, &hdr, sizeof(hdr), cancelFlag, waitMs, outIdle)) return false;
    if (!rc::svc::validIpcHeader(hdr)) return false;
    payload.resize(hdr.length);
    if (hdr.length > 0 && !PipeReadSync(h, payload.data(), hdr.length, cancelFlag, waitMs)) return false;
    return true;
}

static void StopWorker(HANDLE pipe, PROCESS_INFORMATION& pi, std::mutex& pipeSendMutex) {
    if (pipe != INVALID_HANDLE_VALUE) {
        std::atomic<bool> noCancel{false};
        {
            std::lock_guard<std::mutex> lock(pipeSendMutex);
            SendOvIpc(pipe, rc::svc::IPC_SHUTDOWN, nullptr, 0, noCancel);
        }
    }
    if (pi.hProcess) {
        if (WaitForSingleObject(pi.hProcess, 2000) == WAIT_TIMEOUT) {
            TerminateProcess(pi.hProcess, 1);
            WaitForSingleObject(pi.hProcess, 2000);
        }
        CloseHandle(pi.hProcess);
        pi.hProcess = nullptr;
    }
    if (pi.hThread) {
        CloseHandle(pi.hThread);
        pi.hThread = nullptr;
    }
    if (pipe != INVALID_HANDLE_VALUE) {
        CancelIoEx(pipe, nullptr);
        DisconnectNamedPipe(pipe);
        CloseHandle(pipe);
    }
}

class ServiceSession {
    SOCKET sock_;
    SecureChannel crypto_{false};
    std::atomic<uint32_t> sendSeq_{0};
    uint32_t recvSeq_ = 0;
    std::mutex sendMutex_;
    std::atomic<bool> alive_{true};
    std::atomic<bool> stopWorkerIo_{false};
    std::atomic<bool> workerActive_{false};
    std::mutex workerPipeMutex_;
    HANDLE workerPipe_ = INVALID_HANDLE_VALUE;
    std::string peerIp_;
    rc::svc::UnattendedConfig cfg_;
    bool sessionH264_ = false;
    int sessionFps_ = 30;
    int sessionQuality_ = 75;
    bool trustedSession_ = false;
    bool enrollRequested_ = false;
    HANDLE enrollPipe_ = INVALID_HANDLE_VALUE;

    bool SendNet(uint8_t type, const void* data, std::size_t len, bool encrypted = true) {
        std::lock_guard<std::mutex> lock(sendMutex_);
        if (sock_ == INVALID_SOCKET) return false;
        return NetworkHelper::SendPacket(sock_, type, data, len,
                                         encrypted ? &crypto_ : nullptr,
                                         encrypted ? sendSeq_.fetch_add(1) : 0);
    }

    bool SendToWorker(uint8_t type, const void* data, std::size_t len) {
        std::lock_guard<std::mutex> lock(workerPipeMutex_);
        if (workerPipe_ == INVALID_HANDLE_VALUE || !workerActive_.load()) return false;
        std::atomic<bool> noCancel{false};
        return SendOvIpc(workerPipe_, type, data, len, noCancel);
    }

    bool PerformAuthAndPairing() {
        PacketHeader header{};
        std::vector<uint8_t> payload;
        if (!NetworkHelper::RecvPacket(sock_, header, payload, nullptr) ||
            header.type != MSG_HANDSHAKE_INIT || payload.size() != sizeof(HandshakeInit)) {
            return false;
        }
        HandshakeInit init{};
        memcpy(&init, payload.data(), sizeof(init));
        if (!rc::pairing::supportedVersion(init.version, sizeof(init.version))) return false;
        if (!crypto_.Initialize()) return false;
        sendSeq_.store(0);
        recvSeq_ = 0;

        ECDHKeyExchange hostKey{};
        const auto& pub = crypto_.GetPublicKey();
        if (pub.size() != sizeof(hostKey.publicKey)) return false;
        memcpy(hostKey.publicKey, pub.data(), sizeof(hostKey.publicKey));
        if (!SendNet(MSG_HANDSHAKE_PUBKEY, &hostKey, sizeof(hostKey), false)) return false;

        if (!NetworkHelper::RecvPacket(sock_, header, payload, nullptr) ||
            header.type != MSG_HANDSHAKE_PUBKEY || payload.size() != sizeof(ECDHKeyExchange)) {
            return false;
        }
        ECDHKeyExchange viewerKey{};
        memcpy(&viewerKey, payload.data(), sizeof(viewerKey));
        if (!crypto_.DeriveSharedSecret(viewerKey.publicKey, sizeof(viewerKey.publicKey))) return false;

        rc::pairing::Digest fingerprint{};
        if (!rc::pairing::fingerprint(reinterpret_cast<const uint8_t*>(&init), sizeof(init),
                                      hostKey.publicKey, sizeof(hostKey.publicKey),
                                      viewerKey.publicKey, sizeof(viewerKey.publicKey), fingerprint)) {
            return false;
        }
        if (!SendNet(MSG_HANDSHAKE_OK, nullptr, 0, false)) return false;
        if (!rc::pairing::setTimeouts(sock_, 10000, 120000)) return false;

        // Send service host identity for RC-PAIR-3 trusted-device authentication.
        if (!SendNet(rc::trust::hostIdentityMessage, cfg_.hostId.data(), cfg_.hostId.size())) return false;
        if (!NetworkHelper::RecvPacket(sock_, header, payload, &crypto_, &recvSeq_) ||
            header.type != rc::trust::requestMessage) {
            return false;
        }

        // Check if an admin locally opened a one-time enrollment slot via --enroll.
        bool allowEnroll = false;
        {
            std::lock_guard<std::mutex> lock(g_enrollMutex);
            if (g_enrollPending && g_enrollPipe != INVALID_HANDLE_VALUE && GetTickCount64() < g_enrollDeadline.load()) {
                allowEnroll = true;
                enrollPipe_ = g_enrollPipe;
                g_enrollPipe = INVALID_HANDLE_VALUE;
                g_enrollPending = false;
            }
        }
        auto closeEnrollPipe = [&] {
            if (enrollPipe_ != INVALID_HANDLE_VALUE) {
                FlushFileBuffers(enrollPipe_);
                DisconnectNamedPipe(enrollPipe_);
                CloseHandle(enrollPipe_);
                enrollPipe_ = INVALID_HANDLE_VALUE;
            }
        };

        if (!payload.empty()) {
            // Enrolled trusted device authentication (zero prompts on either side).
            closeEnrollPipe();
            rc::trust::Id id{};
            rc::trust::Credential cred{};
            rc::trust::Key expected{}, response{};
            if (payload.size() == rc::trust::recordSize) memcpy(id.data(), payload.data(), id.size());
            const bool ok = payload.size() == rc::trust::recordSize &&
                            rc::trust::nonzero(id) &&
                            rc::svc::findTrustedViewer(cfg_, id, cred) &&
                            rc::trust::proof(cred, cfg_.hostId, fingerprint, true, expected) &&
                            rc::trust::equal(expected.data(), payload.data() + id.size(), expected.size()) &&
                            rc::trust::proof(cred, cfg_.hostId, fingerprint, false, response);
            if (!ok) {
                SendNet(MSG_CONNECT_REJECT, nullptr, 0);
                rc::svc::serviceLog("Rejected unknown/invalid trusted viewer proof.");
                Sleep(3000);
                return false;
            }
            if (!SendNet(rc::pairing::hostProofMessage, response.data(), response.size())) return false;
            trustedSession_ = true;
        } else if (allowEnroll) {
            // Local laptop owner explicitly ran rc_service.exe --enroll.
            const std::string code = rc::pairing::display(fingerprint);
            std::atomic<bool> noCancel{false};
            bool approved = false;
            if (SendOvIpc(enrollPipe_, rc::svc::IPC_CTRL_ENROLL_CODE, code.data(), code.size(), noCancel)) {
                rc::svc::IpcHeader ctrlHdr{};
                std::vector<uint8_t> ctrlPayload;
                if (RecvOvIpc(enrollPipe_, ctrlHdr, ctrlPayload, noCancel, 120000) &&
                    ctrlHdr.type == rc::svc::IPC_CTRL_ENROLL_REPLY && ctrlPayload.size() == 1 &&
                    ctrlPayload[0] == 'Y') {
                    approved = true;
                }
            }
            if (!approved) {
                const std::string msg = "Enrollment rejected.";
                SendOvIpc(enrollPipe_, rc::svc::IPC_CTRL_RESPONSE, msg.data(), msg.size(), noCancel);
                closeEnrollPipe();
                SendNet(MSG_CONNECT_REJECT, nullptr, 0);
                return false;
            }
            if (!NetworkHelper::RecvPacket(sock_, header, payload, &crypto_, &recvSeq_) ||
                header.type != rc::pairing::viewerProofMessage || !rc::pairing::matches(fingerprint, payload) ||
                !SendNet(rc::pairing::hostProofMessage, fingerprint.data(), fingerprint.size())) {
                const std::string msg = "Enrollment aborted: pairing proof failed.";
                SendOvIpc(enrollPipe_, rc::svc::IPC_CTRL_RESPONSE, msg.data(), msg.size(), noCancel);
                closeEnrollPipe();
                return false;
            }
            enrollRequested_ = true;
        } else if (!cfg_.requireTrustedViewer) {
            // Explicit owner opt-in: password-only unattended access (12-63 byte password checked below).
            if (!NetworkHelper::RecvPacket(sock_, header, payload, &crypto_, &recvSeq_) ||
                header.type != rc::pairing::viewerProofMessage || !rc::pairing::matches(fingerprint, payload) ||
                !SendNet(rc::pairing::hostProofMessage, fingerprint.data(), fingerprint.size())) {
                return false;
            }
        } else {
            SendNet(MSG_CONNECT_REJECT, nullptr, 0);
            rc::svc::serviceLog("Rejected un-enrolled viewer (service requires enrolled trusted device).");
            Sleep(3000);
            return false;
        }

        // Verify password (constant-time).
        if (!NetworkHelper::RecvPacket(sock_, header, payload, &crypto_, &recvSeq_) ||
            header.type != MSG_CONNECT_REQUEST || payload.size() != sizeof(ConnectRequest)) {
            closeEnrollPipe();
            return false;
        }
        ConnectRequest req{};
        memcpy(&req, payload.data(), sizeof(req));
        const auto* nameEnd = static_cast<const char*>(memchr(req.viewerName, '\0', sizeof(req.viewerName)));
        const auto* passEnd = static_cast<const char*>(memchr(req.password, '\0', sizeof(req.password)));
        if (!nameEnd || !passEnd) {
            SecureZeroMemory(req.password, sizeof(req.password));
            closeEnrollPipe();
            return false;
        }
        const bool passOk = rc::consent::matchesConfiguredPassword(
            cfg_.password, std::string_view(req.password, static_cast<std::size_t>(passEnd - req.password)));
        SecureZeroMemory(req.password, sizeof(req.password));
        if (!passOk) {
            if (enrollPipe_ != INVALID_HANDLE_VALUE) {
                std::atomic<bool> noCancel{false};
                const std::string msg = "Enrollment rejected: password mismatch.";
                SendOvIpc(enrollPipe_, rc::svc::IPC_CTRL_RESPONSE, msg.data(), msg.size(), noCancel);
                closeEnrollPipe();
            }
            SendNet(MSG_CONNECT_REJECT, nullptr, 0);
            rc::svc::serviceLog("Rejected connection: invalid unattended password.");
            Sleep(5000);
            return false;
        }

        const bool offerH264 = rc::video::offeredH264(req.viewerName);
        sessionH264_ = rc::video::useH264(rc::video::available, true, offerH264);
        sessionFps_ = std::min(static_cast<int>(cfg_.targetFPS),
                               static_cast<int>(std::clamp<uint32_t>(req.requestedFPS, 1, 60)));
        sessionQuality_ = std::min(static_cast<int>(cfg_.jpegQuality),
                                   static_cast<int>(std::clamp<uint8_t>(req.quality, 10, 100)));

        rc::trust::Credential grant{};
        bool didEnroll = false;
        if (enrollRequested_) {
            std::lock_guard<std::mutex> lock(g_configMutex);
            if (g_svcConfig.trustedViewers.size() < rc::trust::maxViewers && grant.generate()) {
                g_svcConfig.trustedViewers.push_back(grant);
                if (rc::svc::saveProtectedServiceConfig(g_svcConfig)) {
                    cfg_ = g_svcConfig;
                    didEnroll = true;
                } else {
                    g_svcConfig.trustedViewers.pop_back();
                }
            }
            std::atomic<bool> noCancel{false};
            const std::string msg = didEnroll
                ? "Viewer enrolled successfully (" + std::to_string(g_svcConfig.trustedViewers.size()) +
                  "/" + std::to_string(rc::trust::maxViewers) + " total)."
                : "Enrollment failed: could not save credential or max 16 viewers reached.";
            SendOvIpc(enrollPipe_, rc::svc::IPC_CTRL_RESPONSE, msg.data(), msg.size(), noCancel);
            closeEnrollPipe();
            if (!didEnroll) {
                SendNet(MSG_CONNECT_REJECT, nullptr, 0);
                return false;
            }
        }

        // Unattended service disables built-in file transfer tools (matches elevated mode policy).
        const auto acceptPayload = rc::consent::encodeAccept(sessionH264_, false);
        if (!SendNet(MSG_CONNECT_ACCEPT, acceptPayload.data(), acceptPayload.size())) return false;
        auto grantBytes = rc::trust::encodeRecord(grant.id, grant.key);
        const bool grantSent = SendNet(rc::trust::grantMessage,
                                       didEnroll ? grantBytes.data() : nullptr,
                                       didEnroll ? grantBytes.size() : 0);
        rc::trust::wipe(grantBytes.data(), grantBytes.size());
        if (!grantSent) return false;
        if (!rc::pairing::setTimeouts(sock_, 10000, 30000)) return false;
        rc::svc::serviceLog(std::string("Authenticated unattended session started (") +
                            (trustedSession_ ? "trusted-device" : didEnroll ? "newly-enrolled" : "password-only") +
                            ", h264=" + (sessionH264_ ? "1" : "0") + ").");
        return true;
    }

    void ViewerRecvLoop() {
        while (alive_.load() && !g_stopRequested.load()) {
            PacketHeader header{};
            std::vector<uint8_t> payload;
            bool idle = false;
            if (!NetworkHelper::RecvPacket(sock_, header, payload, &crypto_, &recvSeq_, &idle)) {
                if (idle) continue;
                break;
            }
            if (header.type == MSG_DISCONNECT) {
                rc::svc::serviceLog("Viewer disconnected normally.");
                break;
            }
            if (header.type == MSG_PING) {
                if (!SendNet(MSG_PONG, nullptr, 0)) break;
                continue;
            }
            if (rc::consent::fileMessage(header.type)) {
                // Built-in file transfer tools remain disabled in unattended service mode.
                if (header.type == MSG_FILE_TRANSFER_REQ && payload.size() == sizeof(FileTransferRequest)) {
                    FileTransferRequest req{};
                    memcpy(&req, payload.data(), sizeof(req));
                    FileTransferResponse resp{};
                    resp.transferId = req.transferId;
                    if (!SendNet(MSG_FILE_TRANSFER_ACK, &resp, sizeof(resp))) break;
                } else {
                    break;
                }
                continue;
            }
            if (header.type == MSG_CONTROL_MOUSE && payload.size() == sizeof(ControlPacket)) {
                SendToWorker(rc::svc::IPC_CONTROL_MOUSE, payload.data(), payload.size());
            } else if (header.type == MSG_CONTROL_KEYBOARD && payload.size() == sizeof(ControlPacket)) {
                SendToWorker(rc::svc::IPC_CONTROL_KEYBOARD, payload.data(), payload.size());
            } else if (header.type == MSG_SPECIAL_KEY && payload.size() == sizeof(SpecialKeyPacket)) {
                SpecialKeyPacket pkt{};
                memcpy(&pkt, payload.data(), sizeof(pkt));
                if (pkt.keyCmd == 1) {
                    TriggerSoftwareSAS();
                } else {
                    SendToWorker(rc::svc::IPC_SPECIAL_KEY, payload.data(), payload.size());
                }
            } else if (header.type == MSG_CLIPBOARD_TEXT && !payload.empty() && payload.size() <= rc::svc::kMaxIpcClipboardBytes) {
                SendToWorker(rc::svc::IPC_SET_CLIPBOARD, payload.data(), payload.size());
            }
        }
        alive_ = false;
        stopWorkerIo_ = true;
        shutdown(sock_, SD_BOTH);
    }

    void RunWorkerBridgeLoop() {
        std::string desiredDesktop = "Default";
        int consecutiveSpawnFailures = 0;

        while (alive_.load() && !g_stopRequested.load()) {
            DWORD sessionId = PickActiveInteractiveSessionId();
            g_activeConsoleSession = sessionId;
            if (sessionId == 0xFFFFFFFFu) {
                // No active console yet during early boot/switch; keep socket warm.
                SendNet(MSG_PING, nullptr, 0);
                Sleep(500);
                continue;
            }

            const std::wstring pipeName = GenerateWorkerPipeName();
            if (pipeName.empty()) { Sleep(500); continue; }
            HANDLE pipe = CreateOverlappedSystemPipe(pipeName);
            if (pipe == INVALID_HANDLE_VALUE) {
                rc::svc::serviceLog("CreateNamedPipeW failed: err=" + std::to_string(GetLastError()));
                Sleep(500);
                continue;
            }

            PROCESS_INFORMATION pi{};
            if (!SpawnSessionWorker(sessionId, desiredDesktop, pipeName, pi)) {
                CloseHandle(pipe);
                // Alternate desktop once (e.g., pre-login before WinSta0\Default exists).
                desiredDesktop = (desiredDesktop == "Default") ? "Winlogon" : "Default";
                if (++consecutiveSpawnFailures >= 10) {
                    rc::svc::serviceLog("Repeated worker spawn failures; ending session.");
                    break;
                }
                Sleep(300);
                continue;
            }

            if (!ConnectWorkerPipeWithWait(pipe, pi.hProcess, 5000)) {
                rc::svc::serviceLog("Worker did not connect to IPC pipe.");
                std::mutex dummy;
                StopWorker(pipe, pi, dummy);
                if (++consecutiveSpawnFailures >= 10) break;
                Sleep(250);
                continue;
            }

            rc::svc::WorkerStartConfig startCfg{};
            startCfg.scale = cfg_.captureScale;
            startCfg.quality = static_cast<uint8_t>(sessionQuality_);
            startCfg.fps = static_cast<uint8_t>(sessionFps_);
            startCfg.useH264 = sessionH264_ ? 1 : 0;
            startCfg.preferHardware = cfg_.preferHardware;
            startCfg.bitratePercent = 100;
            startCfg.forceGdi = (desiredDesktop == "Winlogon") ? 1 : 0;

            std::atomic<bool> workerCancel{false};
            if (!SendOvIpc(pipe, rc::svc::IPC_START_CONFIG, &startCfg, sizeof(startCfg), workerCancel)) {
                std::mutex dummy;
                StopWorker(pipe, pi, dummy);
                Sleep(200);
                continue;
            }

            {
                std::lock_guard<std::mutex> lock(workerPipeMutex_);
                workerPipe_ = pipe;
                workerActive_ = true;
            }

            // Signal viewer to reset H.264 decoder cleanly after desktop/worker switch.
            const uint8_t stateResync = rc::session::sessionStateActive;
            SendNet(MSG_SESSION_STATE, &stateResync, sizeof(stateResync));

            bool desktopSwitchRequested = false;
            std::string nextDesktop = desiredDesktop;
            bool gotFrame = false;

            while (alive_.load() && !g_stopRequested.load()) {
                // Check if console session switched (e.g., Fast User Switching / reboot transition).
                const DWORD nowSession = PickActiveInteractiveSessionId();
                if (nowSession != sessionId && nowSession != 0xFFFFFFFFu) {
                    rc::svc::serviceLog("Console session changed " + std::to_string(sessionId) +
                                        " -> " + std::to_string(nowSession) + "; respawning worker.");
                    desktopSwitchRequested = true;
                    nextDesktop = "Default";
                    break;
                }

                rc::svc::IpcHeader hdr{};
                std::vector<uint8_t> payload;
                bool idle = false;
                if (!RecvOvIpc(pipe, hdr, payload, stopWorkerIo_, 1000, &idle)) {
                    if (idle) {
                        if (WaitForSingleObject(pi.hProcess, 0) == WAIT_OBJECT_0) {
                            rc::svc::serviceLog("Worker exited while idle.");
                            break;
                        }
                        continue;
                    }
                    break;
                }

                switch (hdr.type) {
                case rc::svc::IPC_WORKER_HELLO:
                    consecutiveSpawnFailures = 0;
                    break;
                case rc::svc::IPC_FRAME_H264:
                    gotFrame = true;
                    if (!SendNet(MSG_FRAME_H264, payload.data(), payload.size())) alive_ = false;
                    break;
                case rc::svc::IPC_FRAME_JPEG:
                    gotFrame = true;
                    if (!SendNet(MSG_FRAME_DATA, payload.data(), payload.size())) alive_ = false;
                    break;
                case rc::svc::IPC_CLIPBOARD_TEXT:
                    if (desiredDesktop == "Default" && !payload.empty()) {
                        if (!SendNet(MSG_CLIPBOARD_TEXT, payload.data(), payload.size())) alive_ = false;
                    }
                    break;
                case rc::svc::IPC_WORKER_LOG:
                    rc::svc::serviceLog("Worker: " + std::string(reinterpret_cast<const char*>(payload.data()), payload.size()));
                    break;
                case rc::svc::IPC_DESKTOP_CHANGED: {
                    std::string target(reinterpret_cast<const char*>(payload.data()), payload.size());
                    if (rc::svc::validDesktopName(target)) {
                        nextDesktop = target;
                        desktopSwitchRequested = true;
                        rc::svc::serviceLog("Desktop transition requested: " + desiredDesktop + " -> " + nextDesktop);
                    }
                    goto worker_exit;
                }
                default:
                    break;
                }
            }

        worker_exit:
            {
                std::lock_guard<std::mutex> lock(workerPipeMutex_);
                workerActive_ = false;
                workerPipe_ = INVALID_HANDLE_VALUE;
            }
            std::mutex stopMutex;
            StopWorker(pipe, pi, stopMutex);

            if (!alive_.load() || g_stopRequested.load()) break;
            if (desktopSwitchRequested) {
                desiredDesktop = nextDesktop;
                consecutiveSpawnFailures = 0;
                Sleep(40);
                continue;
            }
            if (!gotFrame) {
                // Worker exited without delivering frames — try the other desktop once.
                desiredDesktop = (desiredDesktop == "Default") ? "Winlogon" : "Default";
                if (++consecutiveSpawnFailures >= 10) {
                    rc::svc::serviceLog("Worker repeatedly exited without frames; ending session.");
                    break;
                }
            }
            Sleep(150);
        }
    }

    // Adapter: PipeReadSync expects a cancelFlag that becomes true to stop.
    std::atomic<bool> stopPipe_{false};
    std::atomic<bool>& aliveInverseFlag() {
        stopPipe_.store(!alive_.load() || g_stopRequested.load());
        return stopPipe_;
    }

public:
    ServiceSession(SOCKET s, std::string ip, rc::svc::UnattendedConfig cfg)
        : sock_(s), peerIp_(std::move(ip)), cfg_(std::move(cfg)) {}

    ~ServiceSession() {
        alive_ = false;
        if (sock_ != INVALID_SOCKET) {
            closesocket(sock_);
            sock_ = INVALID_SOCKET;
        }
    }

    void Run() {
        NetworkHelper::SetSocketNoDelay(sock_);
        NetworkHelper::SetSocketKeepalive(sock_);
        NetworkHelper::SetSocketBuffers(sock_);
        NetworkHelper::SetSocketTimeout(sock_, 10000, 10000);
        if (!PerformAuthAndPairing()) return;

        g_sessionActive = true;
        std::thread rx([this] { ViewerRecvLoop(); });
        RunWorkerBridgeLoop();
        alive_ = false;
        stopWorkerIo_ = true;
        shutdown(sock_, SD_BOTH);
        if (rx.joinable()) rx.join();
        g_sessionActive = false;
        rc::svc::serviceLog("Unattended session ended.");
    }
};

static void ControlPipeServerThread() {
    while (!g_stopRequested.load()) {
        HANDLE pipe = rc::svc::createSystemPipe(rc::svc::kControlPipeName, 16384, 16384);
        if (pipe == INVALID_HANDLE_VALUE) {
            Sleep(500);
            continue;
        }
        const BOOL connected = ConnectNamedPipe(pipe, nullptr) ? TRUE : (GetLastError() == ERROR_PIPE_CONNECTED);
        if (!connected) {
            CloseHandle(pipe);
            continue;
        }
        rc::svc::IpcHeader hdr{};
        std::vector<uint8_t> payload;
        if (rc::svc::recvIpc(pipe, hdr, payload)) {
            if (hdr.type == rc::svc::IPC_CTRL_STATUS) {
                bool ok = false;
                const auto cfg = SnapshotConfig(ok);
                std::ostringstream oss;
                if (!ok) {
                    oss << "Service running, NOT CONFIGURED yet. Run Configure-Service.cmd as Administrator.";
                } else {
                    oss << "Service running\n"
                        << "  Port: " << cfg.port << "\n"
                        << "  Scale: " << static_cast<int>(cfg.captureScale * 100 + 0.5f) << "% | Max FPS: " << static_cast<int>(cfg.targetFPS) << "\n"
                        << "  Auth mode: " << (cfg.requireTrustedViewer ? "Enrolled trusted viewer + password" : "Password-only unattended (12-63 bytes)") << "\n"
                        << "  Enrolled viewers: " << cfg.trustedViewers.size() << " / " << rc::trust::maxViewers << "\n"
                        << "  IP allowlist: " << (cfg.allowedViewerIPs.empty() ? "Any private LAN/Tailscale IPv4" : std::to_string(cfg.allowedViewerIPs.size()) + " exact IP(s)") << "\n"
                        << "  Active console session: " << PickActiveInteractiveSessionId() << "\n"
                        << "  Viewer connected: " << (g_sessionActive.load() ? "Yes" : "No");
                }
                const std::string reply = oss.str();
                rc::svc::sendIpc(pipe, rc::svc::IPC_CTRL_RESPONSE, reply.data(), reply.size());
                FlushFileBuffers(pipe);
                DisconnectNamedPipe(pipe);
                CloseHandle(pipe);
            } else if (hdr.type == rc::svc::IPC_CTRL_RELOAD) {
                const bool ok = ReloadConfig();
                const std::string reply = ok ? "Configuration reloaded." : "Failed to reload service configuration.";
                rc::svc::sendIpc(pipe, rc::svc::IPC_CTRL_RESPONSE, reply.data(), reply.size());
                FlushFileBuffers(pipe);
                DisconnectNamedPipe(pipe);
                CloseHandle(pipe);
            } else if (hdr.type == rc::svc::IPC_CTRL_BEGIN_ENROLL) {
                {
                    std::lock_guard<std::mutex> lock(g_enrollMutex);
                    if (g_enrollPipe != INVALID_HANDLE_VALUE) {
                        DisconnectNamedPipe(g_enrollPipe);
                        CloseHandle(g_enrollPipe);
                    }
                    g_enrollPipe = pipe;
                    g_enrollPending = true;
                    g_enrollDeadline = GetTickCount64() + 180000; // 3-minute window
                }
                // Ownership of pipe transferred to enroll handler / deadline reaper.
            } else {
                DisconnectNamedPipe(pipe);
                CloseHandle(pipe);
            }
        } else {
            DisconnectNamedPipe(pipe);
            CloseHandle(pipe);
        }
    }
    std::lock_guard<std::mutex> lock(g_enrollMutex);
    if (g_enrollPipe != INVALID_HANDLE_VALUE) {
        DisconnectNamedPipe(g_enrollPipe);
        CloseHandle(g_enrollPipe);
        g_enrollPipe = INVALID_HANDLE_VALUE;
    }
    g_enrollPending = false;
}

static void RunServiceCore() {
    g_stopRequested = false;
    NetworkHelper::SetDiagnosticsEnabled(false);
    if (!NetworkHelper::InitWinsock()) {
        rc::svc::serviceLog("WSAStartup failed.");
        return;
    }
    if (!ReloadConfig()) {
        rc::svc::serviceLog("Service configuration missing or unreadable. Run rc_service.exe --configure as Administrator.");
    }

    std::thread ctrlThread(ControlPipeServerThread);

    SOCKET listenSock = INVALID_SOCKET;
    uint16_t boundPort = 0;

    while (!g_stopRequested.load()) {
        // Expire stale enrollment windows.
        {
            std::lock_guard<std::mutex> lock(g_enrollMutex);
            if (g_enrollPending && GetTickCount64() >= g_enrollDeadline.load()) {
                if (g_enrollPipe != INVALID_HANDLE_VALUE) {
                    const std::string msg = "Enrollment window timed out.";
                    rc::svc::sendIpc(g_enrollPipe, rc::svc::IPC_CTRL_RESPONSE, msg.data(), msg.size());
                    FlushFileBuffers(g_enrollPipe);
                    DisconnectNamedPipe(g_enrollPipe);
                    CloseHandle(g_enrollPipe);
                    g_enrollPipe = INVALID_HANDLE_VALUE;
                }
                g_enrollPending = false;
            }
        }

        bool cfgOk = false;
        const auto cfg = SnapshotConfig(cfgOk);
        if (!cfgOk) {
            if (listenSock != INVALID_SOCKET) { closesocket(listenSock); listenSock = INVALID_SOCKET; boundPort = 0; }
            Sleep(1000);
            continue;
        }
        if (listenSock == INVALID_SOCKET || boundPort != cfg.port) {
            if (listenSock != INVALID_SOCKET) { closesocket(listenSock); listenSock = INVALID_SOCKET; }
            listenSock = NetworkHelper::CreateTCPSocket();
            if (listenSock == INVALID_SOCKET) { Sleep(1000); continue; }
            int opt = 1;
            setsockopt(listenSock, SOL_SOCKET, SO_EXCLUSIVEADDRUSE, reinterpret_cast<const char*>(&opt), sizeof(opt));
            sockaddr_in addr{};
            addr.sin_family = AF_INET;
            addr.sin_addr.s_addr = INADDR_ANY;
            addr.sin_port = htons(cfg.port);
            if (bind(listenSock, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) == SOCKET_ERROR ||
                listen(listenSock, 1) == SOCKET_ERROR) {
                rc::svc::serviceLog("Failed to bind/listen on port " + std::to_string(cfg.port) +
                                    " (Winsock " + std::to_string(WSAGetLastError()) + ").");
                closesocket(listenSock);
                listenSock = INVALID_SOCKET;
                Sleep(2000);
                continue;
            }
            boundPort = cfg.port;
            rc::svc::serviceLog("Unattended service listening on port " + std::to_string(boundPort) + ".");
        }

        fd_set rd{};
        FD_SET(listenSock, &rd);
        timeval tv{0, 250000};
        const int ready = select(0, &rd, nullptr, nullptr, &tv);
        if (ready <= 0 || g_stopRequested.load()) continue;

        sockaddr_in clientAddr{};
        int addrLen = sizeof(clientAddr);
        SOCKET client = accept(listenSock, reinterpret_cast<sockaddr*>(&clientAddr), &addrLen);
        if (client == INVALID_SOCKET) continue;

        char ipBuf[64]{};
        inet_ntop(AF_INET, &clientAddr.sin_addr, ipBuf, sizeof(ipBuf));
        const std::string peerIp(ipBuf);

        bool latestOk = false;
        const auto latestCfg = SnapshotConfig(latestOk);
        if (!latestOk || !rc::svc::peerAllowedByService(latestCfg, peerIp)) {
            rc::svc::serviceLog("Rejected connection from disallowed peer IP.");
            closesocket(client);
            continue;
        }

        ServiceSession session(client, peerIp, latestCfg);
        session.Run();
    }

    if (listenSock != INVALID_SOCKET) closesocket(listenSock);
    // Wake control pipe thread cleanly.
    HANDLE wake = CreateFileW(rc::svc::kControlPipeName, GENERIC_READ | GENERIC_WRITE, 0, nullptr, OPEN_EXISTING, 0, nullptr);
    if (wake != INVALID_HANDLE_VALUE) CloseHandle(wake);
    if (ctrlThread.joinable()) ctrlThread.join();
    NetworkHelper::CleanupWinsock();
    rc::svc::serviceLog("Unattended service stopped.");
}

static DWORD WINAPI ServiceCtrlHandler(DWORD ctrl, DWORD, LPVOID, LPVOID) {
    if (ctrl == SERVICE_CONTROL_STOP || ctrl == SERVICE_CONTROL_SHUTDOWN) {
        g_stopRequested = true;
        SetServiceState(SERVICE_STOP_PENDING, NO_ERROR, 5000);
        return NO_ERROR;
    }
    return NO_ERROR;
}

static void WINAPI ServiceMain(DWORD, LPWSTR*) {
    g_statusHandle = RegisterServiceCtrlHandlerExW(rc::svc::kServiceName, ServiceCtrlHandler, nullptr);
    if (!g_statusHandle) return;
    SetServiceState(SERVICE_START_PENDING, NO_ERROR, 5000);
    rc::svc::serviceLog("ServiceMain started.");
    SetServiceState(SERVICE_RUNNING);
    RunServiceCore();
    SetServiceState(SERVICE_STOPPED);
}

static std::string ReadLine(const std::string& prompt) {
    std::cout << prompt;
    std::cout.flush();
    std::string line;
    std::getline(std::cin, line);
    while (!line.empty() && (line.back() == '\r' || line.back() == '\n' || line.back() == ' ')) line.pop_back();
    while (!line.empty() && line.front() == ' ') line.erase(line.begin());
    return line;
}

static std::string ReadHiddenPassword(const std::string& prompt) {
    std::cout << prompt;
    std::cout.flush();
    HANDLE hIn = GetStdHandle(STD_INPUT_HANDLE);
    DWORD oldMode = 0;
    const bool consoleMode = GetConsoleMode(hIn, &oldMode) != FALSE;
    if (consoleMode) SetConsoleMode(hIn, oldMode & ~ENABLE_ECHO_INPUT);
    std::string pwd;
    std::getline(std::cin, pwd);
    if (consoleMode) SetConsoleMode(hIn, oldMode);
    std::cout << "\n";
    if (!pwd.empty() && pwd.back() == '\r') pwd.pop_back();
    return pwd;
}

static void NotifyRunningServiceReload() {
    HANDLE pipe = CreateFileW(rc::svc::kControlPipeName, GENERIC_READ | GENERIC_WRITE, 0, nullptr, OPEN_EXISTING, 0, nullptr);
    if (pipe == INVALID_HANDLE_VALUE) return;
    rc::svc::sendIpc(pipe, rc::svc::IPC_CTRL_RELOAD, nullptr, 0);
    rc::svc::IpcHeader hdr{};
    std::vector<uint8_t> payload;
    if (rc::svc::recvIpc(pipe, hdr, payload) && hdr.type == rc::svc::IPC_CTRL_RESPONSE) {
        std::cout << std::string(reinterpret_cast<const char*>(payload.data()), payload.size()) << "\n";
    }
    CloseHandle(pipe);
}

static int CmdConfigure() {
    if (!IsCurrentProcessElevated()) {
        std::cerr << "ERROR: Run --configure as Administrator.\n";
        return 1;
    }
    rc::svc::UnattendedConfig cfg{};
    if (rc::svc::loadProtectedServiceConfig(cfg)) {
        std::cout << "Existing unattended configuration found (port " << cfg.port
                  << ", " << cfg.trustedViewers.size() << " enrolled viewer(s)).\n";
    }
    if (!rc::trust::nonzero(cfg.hostId)) {
        if (!remote_controller::crypto::SecureChannel::RandomBytes(cfg.hostId.data(), cfg.hostId.size()) ||
            !rc::trust::nonzero(cfg.hostId)) {
            std::cerr << "ERROR: Failed to generate host identity.\n";
            return 1;
        }
    }

    const std::string portStr = ReadLine("Listen port [" + std::to_string(cfg.port) + "]: ");
    if (!portStr.empty()) {
        const auto p = rc::parsePort(portStr);
        if (!p) { std::cerr << "Invalid port.\n"; return 1; }
        cfg.port = *p;
    }

    const std::string scaleStr = ReadLine("Quality scale (25, 50, 75, 100) [" +
                                          std::to_string(static_cast<int>(cfg.captureScale * 100 + 0.5f)) + "]: ");
    if (!scaleStr.empty()) {
        if (scaleStr == "25") cfg.captureScale = 0.25f;
        else if (scaleStr == "50") cfg.captureScale = 0.50f;
        else if (scaleStr == "75") cfg.captureScale = 0.75f;
        else if (scaleStr == "100") cfg.captureScale = 1.00f;
        else { std::cerr << "Invalid scale.\n"; return 1; }
    }

    const std::string fpsStr = ReadLine("Max FPS (15, 30, 60) [" + std::to_string(cfg.targetFPS) + "]: ");
    if (!fpsStr.empty()) {
        if (fpsStr == "15" || fpsStr == "30" || fpsStr == "60") cfg.targetFPS = static_cast<uint8_t>(std::stoi(fpsStr));
        else { std::cerr << "Invalid FPS.\n"; return 1; }
    }

    std::string p1 = ReadHiddenPassword("Unattended password (12-63 characters, required): ");
    if (p1.size() < rc::svc::kMinServicePasswordLen || p1.size() > rc::svc::kMaxServicePasswordLen) {
        std::cerr << "Password must be 12 to 63 bytes.\n";
        return 1;
    }
    std::string p2 = ReadHiddenPassword("Confirm unattended password: ");
    if (p1 != p2) {
        rc::trust::wipe(p1.data(), p1.size());
        rc::trust::wipe(p2.data(), p2.size());
        std::cerr << "Passwords do not match.\n";
        return 1;
    }
    rc::trust::wipe(p2.data(), p2.size());
    cfg.password = std::move(p1);

    const std::string ipLine = ReadLine("Allowed viewer IPv4 list (comma-separated LAN/Tailscale IPs, blank=any private LAN/Tailscale): ");
    if (!ipLine.empty()) {
        std::vector<std::string> ips;
        std::stringstream ss(ipLine);
        std::string item;
        while (std::getline(ss, item, ',')) {
            const auto trimmed = std::string(rc::trimEndpoint(item));
            if (!trimmed.empty()) ips.push_back(trimmed);
        }
        if (!rc::validViewerAddresses(ips)) {
            std::cerr << "Invalid IPv4 list. Use unique private LAN or Tailscale (100.64.0.0/10) IPv4 addresses only.\n";
            return 1;
        }
        cfg.allowedViewerIPs = std::move(ips);
    } else {
        cfg.allowedViewerIPs.clear();
    }

    std::cout << "\nAuthentication mode:\n"
              << "  [1] Require enrolled trusted viewer + password (Recommended; run Enroll-Viewer.cmd once)\n"
              << "  [2] Allow password-only unattended access (strong 12-63 byte password required)\n";
    const std::string mode = ReadLine("Choice [1]: ");
    cfg.requireTrustedViewer = (mode == "2") ? 0 : 1;

    if (!rc::svc::saveProtectedServiceConfig(cfg)) {
        std::cerr << "ERROR: Failed to save DPAPI-protected service configuration.\n";
        return 1;
    }
    std::cout << "\nSaved encrypted configuration to %ProgramData%\\RemoteExpert\\service_config.dat\n";
    if (cfg.requireTrustedViewer) {
        std::cout << "Next: install/start the service (Install-Service.cmd), then run Enroll-Viewer.cmd once to pair your viewer PC.\n";
    }
    NotifyRunningServiceReload();
    return 0;
}

static int CmdInstall() {
    if (!IsCurrentProcessElevated()) {
        std::cerr << "ERROR: Run --install as Administrator.\n";
        return 1;
    }
    rc::svc::UnattendedConfig cfg{};
    if (!rc::svc::loadProtectedServiceConfig(cfg)) {
        std::cout << "No service config found yet. Launching configuration wizard first...\n\n";
        if (CmdConfigure() != 0) return 1;
        if (!rc::svc::loadProtectedServiceConfig(cfg)) return 1;
    }
    std::string err;
    if (!rc::svc::installOrUpdateAndStartService(ServiceExePath(), err)) {
        std::cerr << "ERROR: " << err << "\n";
        return 1;
    }
    std::cout << "RemoteExpertService installed (Automatic, LocalSystem) and started.\n";
    std::cout << "Port: " << cfg.port << " | Make sure Windows Firewall allows inbound TCP " << cfg.port
              << " on Private/Tailscale networks if connecting from another PC.\n";
    std::cout << "NOTE: For remote Ctrl+Alt+Del (SendSAS), Windows requires SoftwareSASGeneration=1 via Group Policy.\n";
    return 0;
}

static int CmdStopOrStart(bool start) {
    std::string err;
    const bool ok = start ? rc::svc::startInstalledService(err) : rc::svc::stopInstalledService(err);
    std::cout << (ok ? "OK\n" : err + "\n");
    return ok ? 0 : 1;
}

static int CmdUninstall() {
    std::string err;
    const bool ok = rc::svc::uninstallInstalledService(err);
    std::cout << (ok ? "RemoteExpertService uninstalled.\n" : err + "\n");
    return ok ? 0 : 1;
}

static int CmdStatus() {
    HANDLE pipe = CreateFileW(rc::svc::kControlPipeName, GENERIC_READ | GENERIC_WRITE, 0, nullptr, OPEN_EXISTING, 0, nullptr);
    if (pipe == INVALID_HANDLE_VALUE) {
        std::cout << "RemoteExpertService is not running (or run as Administrator to inspect).\n";
        return 1;
    }
    rc::svc::sendIpc(pipe, rc::svc::IPC_CTRL_STATUS, nullptr, 0);
    rc::svc::IpcHeader hdr{};
    std::vector<uint8_t> payload;
    if (rc::svc::recvIpc(pipe, hdr, payload) && hdr.type == rc::svc::IPC_CTRL_RESPONSE) {
        std::cout << std::string(reinterpret_cast<const char*>(payload.data()), payload.size()) << "\n";
    }
    CloseHandle(pipe);
    return 0;
}

static int CmdEnroll() {
    if (!IsCurrentProcessElevated()) {
        std::cerr << "ERROR: Run --enroll as Administrator.\n";
        return 1;
    }
    HANDLE pipe = CreateFileW(rc::svc::kControlPipeName, GENERIC_READ | GENERIC_WRITE, 0, nullptr, OPEN_EXISTING, 0, nullptr);
    if (pipe == INVALID_HANDLE_VALUE) {
        std::cerr << "ERROR: RemoteExpertService is not running. Start it with Install-Service.cmd first.\n";
        return 1;
    }
    if (!rc::svc::sendIpc(pipe, rc::svc::IPC_CTRL_BEGIN_ENROLL, nullptr, 0)) {
        CloseHandle(pipe);
        return 1;
    }
    std::cout << "Enrollment window open for 3 minutes.\n"
              << "Now click Connect on your viewer PC (enter this laptop's IP, port, and unattended password)...\n";
    rc::svc::IpcHeader hdr{};
    std::vector<uint8_t> payload;
    if (!rc::svc::recvIpc(pipe, hdr, payload)) {
        std::cerr << "Enrollment ended before a viewer connected.\n";
        CloseHandle(pipe);
        return 1;
    }
    if (hdr.type == rc::svc::IPC_CTRL_RESPONSE) {
        std::cout << std::string(reinterpret_cast<const char*>(payload.data()), payload.size()) << "\n";
        CloseHandle(pipe);
        return 1;
    }
    if (hdr.type != rc::svc::IPC_CTRL_ENROLL_CODE) {
        CloseHandle(pipe);
        return 1;
    }
    const std::string code(reinterpret_cast<const char*>(payload.data()), payload.size());
    std::cout << "\nPairing fingerprint: " << code << "\n";
    const std::string ans = ReadLine("Compare with viewer PC. Enroll this viewer for unattended access? (y/N): ");
    const uint8_t decision = (ans == "y" || ans == "Y") ? 'Y' : 'N';
    rc::svc::sendIpc(pipe, rc::svc::IPC_CTRL_ENROLL_REPLY, &decision, 1);
    if (rc::svc::recvIpc(pipe, hdr, payload) && hdr.type == rc::svc::IPC_CTRL_RESPONSE) {
        std::cout << std::string(reinterpret_cast<const char*>(payload.data()), payload.size()) << "\n";
    }
    CloseHandle(pipe);
    return (decision == 'Y') ? 0 : 1;
}

static int CmdRevokeAll() {
    if (!IsCurrentProcessElevated()) {
        std::cerr << "ERROR: Run --revoke-all as Administrator.\n";
        return 1;
    }
    rc::svc::UnattendedConfig cfg{};
    if (!rc::svc::loadProtectedServiceConfig(cfg)) {
        std::cerr << "No service config found.\n";
        return 1;
    }
    cfg.trustedViewers.clear();
    if (!rc::svc::saveProtectedServiceConfig(cfg)) {
        std::cerr << "Failed to update service config.\n";
        return 1;
    }
    std::cout << "All enrolled unattended viewers revoked.\n";
    NotifyRunningServiceReload();
    return 0;
}

static void PrintUsage() {
    std::cout << "Remote Expert Unattended Service\n"
              << "Usage (run Administrator commands from an elevated prompt):\n"
              << "  rc_service.exe --configure    Set port, quality, password, allowed IPs, auth mode\n"
              << "  rc_service.exe --install      Install & start Windows Service (Automatic, LocalSystem)\n"
              << "  rc_service.exe --enroll       One-time pair/enroll a viewer PC for zero-click access\n"
              << "  rc_service.exe --status       Show service status and settings summary\n"
              << "  rc_service.exe --revoke-all   Revoke all enrolled unattended viewers\n"
              << "  rc_service.exe --start        Start service\n"
              << "  rc_service.exe --stop         Stop service\n"
              << "  rc_service.exe --uninstall    Stop and remove Windows Service\n"
              << "  rc_service.exe --console      Run in foreground for diagnostics\n";
}

static BOOL WINAPI ConsoleCtrlHandler(DWORD ctrl) {
    if (ctrl == CTRL_C_EVENT || ctrl == CTRL_BREAK_EVENT || ctrl == CTRL_CLOSE_EVENT) {
        g_stopRequested = true;
        return TRUE;
    }
    return FALSE;
}

} // namespace

int wmain(int argc, wchar_t* argv[]) {
    if (argc >= 2) {
        const std::wstring arg(argv[1]);
        if (arg == L"--service") {
            SERVICE_TABLE_ENTRYW table[] = {
                {const_cast<LPWSTR>(rc::svc::kServiceName), ServiceMain},
                {nullptr, nullptr}
            };
            return StartServiceCtrlDispatcherW(table) ? 0 : 1;
        }
        if (arg == L"--console") {
            if (!IsCurrentProcessElevated()) {
                std::cerr << "ERROR: Run --console as Administrator.\n";
                return 1;
            }
            SetConsoleCtrlHandler(ConsoleCtrlHandler, TRUE);
            std::cout << "Running Remote Expert Service in console mode (Ctrl+C to stop)...\n";
            RunServiceCore();
            return 0;
        }
        if (arg == L"--configure") return CmdConfigure();
        if (arg == L"--install") return CmdInstall();
        if (arg == L"--uninstall") return CmdUninstall();
        if (arg == L"--start") return CmdStopOrStart(true);
        if (arg == L"--stop") return CmdStopOrStart(false);
        if (arg == L"--status") return CmdStatus();
        if (arg == L"--enroll") return CmdEnroll();
        if (arg == L"--revoke-all") return CmdRevokeAll();
        PrintUsage();
        return 0;
    }

    // No arguments: if started by SCM (Session 0), dispatch service; otherwise print usage.
    DWORD sessionId = 0;
    if (ProcessIdToSessionId(GetCurrentProcessId(), &sessionId) && sessionId == 0) {
        SERVICE_TABLE_ENTRYW table[] = {
            {const_cast<LPWSTR>(rc::svc::kServiceName), ServiceMain},
            {nullptr, nullptr}
        };
        if (StartServiceCtrlDispatcherW(table)) return 0;
    }
    PrintUsage();
    return 0;
}
