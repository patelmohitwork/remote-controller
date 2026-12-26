#pragma once
#include "ServiceIpc.h"
#include "ServiceConfig.h"
#include <string>
#include <vector>

#ifdef _WIN32

namespace rc::svc {

struct ServiceRuntimeStatus {
    bool installed = false;
    bool running = false;
    bool configured = false;
    bool requireTrusted = true;
    uint16_t port = 5000;
    std::size_t enrolledCount = 0;
    std::size_t allowlistCount = 0;
    std::string summary;
};

inline bool isProcessElevated() {
    HANDLE token = nullptr;
    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &token)) return false;
    TOKEN_ELEVATION elev{};
    DWORD bytes = 0;
    const BOOL ok = GetTokenInformation(token, TokenElevation, &elev, sizeof(elev), &bytes);
    CloseHandle(token);
    return ok && elev.TokenIsElevated != 0;
}

inline std::wstring siblingExePath(const wchar_t* exeName) {
    wchar_t buf[32768]{};
    const DWORD n = GetModuleFileNameW(nullptr, buf, static_cast<DWORD>(std::size(buf)));
    if (!n || n >= std::size(buf)) return L"";
    std::wstring path(buf, n);
    const auto slash = path.find_last_of(L"\\/");
    if (slash == std::wstring::npos) return L"";
    return path.substr(0, slash + 1) + exeName;
}

inline bool notifyRunningServiceReload(std::string* outMessage = nullptr) {
    HANDLE pipe = CreateFileW(kControlPipeName, GENERIC_READ | GENERIC_WRITE, 0, nullptr, OPEN_EXISTING, 0, nullptr);
    if (pipe == INVALID_HANDLE_VALUE) return false;
    const bool sent = sendIpc(pipe, IPC_CTRL_RELOAD, nullptr, 0);
    IpcHeader hdr{};
    std::vector<uint8_t> payload;
    const bool got = sent && recvIpc(pipe, hdr, payload) && hdr.type == IPC_CTRL_RESPONSE;
    if (got && outMessage) {
        outMessage->assign(reinterpret_cast<const char*>(payload.data()), payload.size());
    }
    CloseHandle(pipe);
    return got;
}

inline bool queryControlPipeStatus(std::string& outText) {
    outText.clear();
    HANDLE pipe = CreateFileW(kControlPipeName, GENERIC_READ | GENERIC_WRITE, 0, nullptr, OPEN_EXISTING, 0, nullptr);
    if (pipe == INVALID_HANDLE_VALUE) return false;
    const bool sent = sendIpc(pipe, IPC_CTRL_STATUS, nullptr, 0);
    IpcHeader hdr{};
    std::vector<uint8_t> payload;
    const bool ok = sent && recvIpc(pipe, hdr, payload) && hdr.type == IPC_CTRL_RESPONSE;
    if (ok) outText.assign(reinterpret_cast<const char*>(payload.data()), payload.size());
    CloseHandle(pipe);
    return ok;
}

inline void queryServiceRuntimeStatus(ServiceRuntimeStatus& out) {
    out = {};
    SC_HANDLE scm = OpenSCManagerW(nullptr, nullptr, SC_MANAGER_CONNECT);
    if (scm) {
        SC_HANDLE svc = OpenServiceW(scm, kServiceName, SERVICE_QUERY_STATUS);
        if (svc) {
            out.installed = true;
            SERVICE_STATUS st{};
            if (QueryServiceStatus(svc, &st)) {
                out.running = (st.dwCurrentState == SERVICE_RUNNING);
            }
            CloseServiceHandle(svc);
        }
        CloseServiceHandle(scm);
    }
    UnattendedConfig cfg{};
    if (loadProtectedServiceConfig(cfg)) {
        out.configured = true;
        out.port = cfg.port;
        out.requireTrusted = cfg.requireTrustedViewer != 0;
        out.enrolledCount = cfg.trustedViewers.size();
        out.allowlistCount = cfg.allowedViewerIPs.size();
    }
    if (out.running) {
        std::string pipeText;
        if (queryControlPipeStatus(pipeText) && !pipeText.empty()) {
            out.summary = pipeText;
        } else if (out.configured) {
            out.summary = "Running on port " + std::to_string(out.port);
        } else {
            out.summary = "Service running";
        }
    } else if (out.installed) {
        out.summary = "Installed (stopped)";
    } else {
        out.summary = "Not installed";
    }
}

inline bool waitForServiceState(SC_HANDLE svc, DWORD targetState, DWORD timeoutMs) {
    const ULONGLONG deadline = GetTickCount64() + timeoutMs;
    SERVICE_STATUS st{};
    while (GetTickCount64() < deadline) {
        if (QueryServiceStatus(svc, &st) && st.dwCurrentState == targetState) return true;
        Sleep(150);
    }
    return QueryServiceStatus(svc, &st) && st.dwCurrentState == targetState;
}

inline bool runHiddenCommand(const std::wstring& exe, std::wstring args, DWORD timeoutMs = 10000) {
    std::wstring cmd = L"\"" + exe + L"\" " + args;
    STARTUPINFOW si{};
    si.cb = sizeof(si);
    si.dwFlags = STARTF_USESHOWWINDOW;
    si.wShowWindow = SW_HIDE;
    PROCESS_INFORMATION pi{};
    if (!CreateProcessW(exe.c_str(), cmd.data(), nullptr, nullptr, FALSE,
                        CREATE_NO_WINDOW, nullptr, nullptr, &si, &pi)) {
        return false;
    }
    const DWORD waited = WaitForSingleObject(pi.hProcess, timeoutMs);
    DWORD code = 1;
    if (waited == WAIT_OBJECT_0) GetExitCodeProcess(pi.hProcess, &code);
    else TerminateProcess(pi.hProcess, 1);
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    return waited == WAIT_OBJECT_0 && code == 0;
}

inline bool allowPrivateFirewallPort(uint16_t port, std::string& outError) {
    outError.clear();
    if (!port) { outError = "Invalid port."; return false; }
    wchar_t sysDir[MAX_PATH]{};
    const UINT n = GetSystemDirectoryW(sysDir, MAX_PATH);
    if (!n || n >= MAX_PATH) { outError = "Could not locate System32."; return false; }
    const std::wstring netsh = std::wstring(sysDir) + L"\\netsh.exe";
    const std::wstring ruleName = L"Remote Expert Service (TCP " + std::to_wstring(port) + L", Private/Tailscale)";
    // Delete any prior rule with the exact same name so updates stay idempotent.
    runHiddenCommand(netsh, L"advfirewall firewall delete rule name=\"" + ruleName + L"\"");
    const std::wstring addArgs =
        L"advfirewall firewall add rule name=\"" + ruleName +
        L"\" dir=in action=allow protocol=TCP localport=" + std::to_wstring(port) +
        L" remoteip=10.0.0.0/8,172.16.0.0/12,192.168.0.0/16,100.64.0.0/10 enable=yes";
    if (!runHiddenCommand(netsh, addArgs)) {
        outError = "Windows Firewall rule could not be added (check Administrator rights).";
        return false;
    }
    return true;
}

inline bool installOrUpdateAndStartService(const std::wstring& serviceExe, std::string& outError) {
    outError.clear();
    if (!isProcessElevated()) { outError = "Administrator rights are required."; return false; }
    if (serviceExe.empty() || GetFileAttributesW(serviceExe.c_str()) == INVALID_FILE_ATTRIBUTES) {
        outError = "rc_service.exe must sit beside rc_agent.exe.";
        return false;
    }
    const std::wstring agentExe = siblingExePath(L"rc_agent.exe");
    if (agentExe.empty() || GetFileAttributesW(agentExe.c_str()) == INVALID_FILE_ATTRIBUTES) {
        outError = "rc_agent.exe must sit beside rc_service.exe.";
        return false;
    }

    SC_HANDLE scm = OpenSCManagerW(nullptr, nullptr, SC_MANAGER_ALL_ACCESS);
    if (!scm) { outError = "OpenSCManagerW failed (" + std::to_string(GetLastError()) + ")."; return false; }

    const std::wstring binPath = L"\"" + serviceExe + L"\" --service";
    SC_HANDLE svc = CreateServiceW(
        scm, kServiceName, kServiceDisplayName,
        SERVICE_ALL_ACCESS, SERVICE_WIN32_OWN_PROCESS, SERVICE_AUTO_START, SERVICE_ERROR_NORMAL,
        binPath.c_str(), nullptr, nullptr, nullptr, nullptr, nullptr);
    if (!svc && GetLastError() == ERROR_SERVICE_EXISTS) {
        svc = OpenServiceW(scm, kServiceName, SERVICE_ALL_ACCESS);
        if (svc) {
            ChangeServiceConfigW(svc, SERVICE_WIN32_OWN_PROCESS, SERVICE_AUTO_START, SERVICE_ERROR_NORMAL,
                                 binPath.c_str(), nullptr, nullptr, nullptr, nullptr, nullptr, kServiceDisplayName);
        }
    }
    if (!svc) {
        outError = "CreateServiceW/OpenServiceW failed (" + std::to_string(GetLastError()) + ").";
        CloseServiceHandle(scm);
        return false;
    }

    SERVICE_DESCRIPTIONW desc{};
    desc.lpDescription = const_cast<LPWSTR>(
        L"Provides unattended local-network/Tailscale remote desktop access for Remote Expert, including Windows sign-in, lock, and UAC prompts.");
    ChangeServiceConfig2W(svc, SERVICE_CONFIG_DESCRIPTION, &desc);

    SC_ACTION actions[3] = {
        {SC_ACTION_RESTART, 5000},
        {SC_ACTION_RESTART, 5000},
        {SC_ACTION_RESTART, 10000},
    };
    SERVICE_FAILURE_ACTIONSW fa{};
    fa.dwResetPeriod = 86400;
    fa.cActions = 3;
    fa.lpsaActions = actions;
    ChangeServiceConfig2W(svc, SERVICE_CONFIG_FAILURE_ACTIONS, &fa);

    SERVICE_STATUS st{};
    bool started = false;
    if (QueryServiceStatus(svc, &st) && st.dwCurrentState == SERVICE_RUNNING) {
        // Already running: reload config so updated port/password/allowlist apply immediately.
        notifyRunningServiceReload();
        started = true;
    } else {
        if (StartServiceW(svc, 0, nullptr) || GetLastError() == ERROR_SERVICE_ALREADY_RUNNING) {
            started = waitForServiceState(svc, SERVICE_RUNNING, 6000);
            if (!started) outError = "Service installed, but did not reach Running state in time.";
        } else {
            outError = "StartServiceW failed (" + std::to_string(GetLastError()) + ").";
        }
    }
    CloseServiceHandle(svc);
    CloseServiceHandle(scm);
    return started;
}

inline bool startInstalledService(std::string& outError) {
    outError.clear();
    if (!isProcessElevated()) { outError = "Administrator rights are required."; return false; }
    SC_HANDLE scm = OpenSCManagerW(nullptr, nullptr, SC_MANAGER_CONNECT);
    if (!scm) { outError = "OpenSCManagerW failed (" + std::to_string(GetLastError()) + ")."; return false; }
    SC_HANDLE svc = OpenServiceW(scm, kServiceName, SERVICE_START | SERVICE_QUERY_STATUS);
    if (!svc) { outError = "Service is not installed."; CloseServiceHandle(scm); return false; }
    bool ok = StartServiceW(svc, 0, nullptr) || GetLastError() == ERROR_SERVICE_ALREADY_RUNNING;
    if (ok) ok = waitForServiceState(svc, SERVICE_RUNNING, 6000);
    if (!ok) outError = "Failed to start service (" + std::to_string(GetLastError()) + ").";
    CloseServiceHandle(svc);
    CloseServiceHandle(scm);
    return ok;
}

inline bool stopInstalledService(std::string& outError) {
    outError.clear();
    if (!isProcessElevated()) { outError = "Administrator rights are required."; return false; }
    SC_HANDLE scm = OpenSCManagerW(nullptr, nullptr, SC_MANAGER_CONNECT);
    if (!scm) { outError = "OpenSCManagerW failed (" + std::to_string(GetLastError()) + ")."; return false; }
    SC_HANDLE svc = OpenServiceW(scm, kServiceName, SERVICE_STOP | SERVICE_QUERY_STATUS);
    if (!svc) { CloseServiceHandle(scm); return true; }
    SERVICE_STATUS st{};
    ControlService(svc, SERVICE_CONTROL_STOP, &st);
    const bool stopped = waitForServiceState(svc, SERVICE_STOPPED, 10000);
    if (!stopped) outError = "Service did not stop within 10 seconds.";
    CloseServiceHandle(svc);
    CloseServiceHandle(scm);
    return stopped;
}

inline bool uninstallInstalledService(std::string& outError) {
    outError.clear();
    if (!isProcessElevated()) { outError = "Administrator rights are required."; return false; }
    SC_HANDLE scm = OpenSCManagerW(nullptr, nullptr, SC_MANAGER_CONNECT);
    if (!scm) { outError = "OpenSCManagerW failed (" + std::to_string(GetLastError()) + ")."; return false; }
    SC_HANDLE svc = OpenServiceW(scm, kServiceName, SERVICE_STOP | SERVICE_QUERY_STATUS | DELETE);
    if (!svc) { CloseServiceHandle(scm); return true; }
    SERVICE_STATUS st{};
    ControlService(svc, SERVICE_CONTROL_STOP, &st);
    waitForServiceState(svc, SERVICE_STOPPED, 10000);
    const bool deleted = DeleteService(svc) != FALSE;
    if (!deleted) outError = "DeleteService failed (" + std::to_string(GetLastError()) + ").";
    CloseServiceHandle(svc);
    CloseServiceHandle(scm);
    return deleted;
}

} // namespace rc::svc

#endif
