#include "ServiceIpc.h"
#include "ServiceConfig.h"
#include <iostream>

static int failures = 0;
static void expect(bool ok, const char* msg) {
    if (!ok) {
        std::cerr << "FAIL: " << msg << '\n';
        ++failures;
    }
}

int main() {
    using namespace rc::svc;

    // IPC header validation
    IpcHeader h{};
    h.type = IPC_WORKER_HELLO;
    h.length = sizeof(WorkerHello);
    expect(validIpcHeader(h), "valid hello header");

    h.length = sizeof(WorkerHello) + 1;
    expect(!validIpcHeader(h), "reject oversized hello");

    h.type = IPC_FRAME_H264;
    h.length = 1024;
    expect(validIpcHeader(h), "valid h264 frame header");
    h.length = 0;
    expect(!validIpcHeader(h), "reject empty frame");
    h.length = kMaxIpcFrameBytes + 100;
    expect(!validIpcHeader(h), "reject oversized frame");

    h.type = IPC_SHUTDOWN;
    h.length = 0;
    expect(validIpcHeader(h), "valid shutdown");
    h.length = 1;
    expect(!validIpcHeader(h), "reject shutdown with payload");

    h.magic = 0x12345678u;
    h.length = 0;
    expect(!validIpcHeader(h), "reject bad magic");

    h.magic = kIpcMagic;
    h.type = 0xFE;
    h.length = 0;
    expect(!validIpcHeader(h), "reject unknown ipc type");

    expect(validDesktopName("Default"), "accept Default desktop");
    expect(validDesktopName("Winlogon"), "accept Winlogon desktop");
    expect(!validDesktopName("WinSta0"), "reject station name");
    expect(!validDesktopName(""), "reject empty desktop");
    expect(!validDesktopName("default"), "require canonical casing");

    expect(validWorkerPipePrefix(L"\\\\.\\pipe\\RemoteExpertSvc_0123456789abcdef0123456789abcdef"), "valid worker pipe name");
    expect(!validWorkerPipePrefix(L"\\\\.\\pipe\\RemoteExpertSvc_SHORT"), "reject short worker pipe");
    expect(!validWorkerPipePrefix(L"\\\\.\\pipe\\Other_0123456789abcdef0123456789abcdef"), "reject wrong prefix");
    expect(!validWorkerPipePrefix(L"\\\\.\\pipe\\RemoteExpertSvc_0123456789ABCDEF0123456789abcdef"), "reject uppercase hex");

    // Service config round-trip and validation
    UnattendedConfig cfg{};
    cfg.port = 5123;
    cfg.captureScale = 0.75f;
    cfg.jpegQuality = 80;
    cfg.targetFPS = 60;
    cfg.preferHardware = 1;
    cfg.requireTrustedViewer = 1;
    cfg.password = "CorrectHorseBattery!";
    cfg.allowedViewerIPs = {"192.168.1.50", "100.64.0.10"};
    cfg.hostId = {1,2,3,4,5,6,7,8,9,10,11,12,13,14,15,16};
    rc::trust::Credential cred{};
    cred.id = {10,11,12,13,14,15,16,17,18,19,20,21,22,23,24,25};
    for (size_t i = 0; i < cred.key.size(); ++i) cred.key[i] = static_cast<uint8_t>(i + 1);
    cfg.trustedViewers.push_back(cred);

    std::vector<uint8_t> blob;
    expect(serializeConfig(cfg, blob), "serialize valid config");

    UnattendedConfig loaded{};
    expect(deserializeConfig(blob.data(), blob.size(), loaded), "deserialize valid config");
    expect(loaded.port == 5123 && loaded.targetFPS == 60 && loaded.password == cfg.password, "config fields preserved");
    expect(loaded.allowedViewerIPs.size() == 2 && loaded.allowedViewerIPs[1] == "100.64.0.10", "IP allowlist preserved");
    expect(loaded.trustedViewers.size() == 1 && loaded.hostId == cfg.hostId, "trusted credential preserved");

    rc::trust::Credential found{};
    expect(findTrustedViewer(loaded, cred.id, found) && found.key == cred.key, "findTrustedViewer matches");

    expect(!deserializeConfig(blob.data(), blob.size() - 1, loaded), "reject truncated config");
    blob.push_back(0);
    expect(!deserializeConfig(blob.data(), blob.size(), loaded), "reject trailing bytes");

    UnattendedConfig bad = cfg;
    bad.password = "short";
    expect(!validUnattendedConfig(bad), "reject password < 12 bytes");
    bad = cfg;
    bad.allowedViewerIPs = {"8.8.8.8"};
    expect(!validUnattendedConfig(bad), "reject public IP in allowlist");

    expect(peerAllowedByService(cfg, "192.168.1.50"), "allowlisted LAN peer allowed");
    expect(!peerAllowedByService(cfg, "192.168.1.51"), "non-allowlisted LAN peer rejected");
    expect(!peerAllowedByService(cfg, "8.8.8.8"), "public peer rejected");

    UnattendedConfig openLan = cfg;
    openLan.allowedViewerIPs.clear();
    expect(peerAllowedByService(openLan, "192.168.1.51"), "private LAN allowed when allowlist empty");
    expect(peerAllowedByService(openLan, "100.64.5.6"), "Tailscale range allowed when allowlist empty");
    expect(peerAllowedByService(openLan, "127.0.0.1"), "loopback allowed for local testing");
    expect(!peerAllowedByService(openLan, "8.8.8.8"), "public IP still rejected when allowlist empty");

    if (!failures) std::cout << "Service IPC and config tests passed\n";
    return failures ? 1 : 0;
}
