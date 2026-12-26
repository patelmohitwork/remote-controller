# Remote Expert

Native Windows 10/11 (x64) remote desktop built for computers you own or are authorized to manage over a **private LAN** or **Tailscale** — with a unified single-window host app (`rc_agent.exe`), an optional **unattended Windows service** (`rc_service.exe`) for UAC prompts, lock screens, and sign-in screens, and a fast H.264 viewer (`rc_viewer.exe`).

- No cloud relay or third-party account required
- No WebView or external runtime installer needed (VC++ runtime DLLs and OpenH264 are bundled)
- End-to-end encrypted (`ECDH P-256` / `HKDF` / `AES-GCM` / `SHA-256` via Windows CNG)
- Keeps Windows UAC intact (`PromptOnSecureDesktop` is never disabled)

---

## Quick Download & Setup

1. Download **`Remote-Expert-Windows-x64-V3.0.zip`** from the [Releases](https://github.com/patelmohitwork/remote-controller/releases) page.
2. Extract the **entire folder** to a permanent location (for example `C:\RemoteExpert\`).
   - Keep all `.exe` and `.dll` files together in the same folder.
   - Do **not** install the unattended service from a temporary Downloads folder.
3. Optional: verify file integrity against `SHA256SUMS.txt` in PowerShell:
   ```powershell
   Get-Content .\SHA256SUMS.txt | ForEach-Object {
     $expected, $name = $_ -split '\s+', 2
     $actual = (Get-FileHash -Algorithm SHA256 -Path $name).Hash.ToLower()
     "{0}  {1}" -f ($(if ($actual -eq $expected) { "OK  " } else { "FAIL" }), $name)
   }
   ```

---

## What's Included

| File | Purpose |
|---|---|
| `rc_agent.exe` | Host app — normal sharing, admin sharing, and the integrated **Unattended service** tab in one window |
| `rc_service.exe` | Background Windows Service (`LocalSystem`) for unattended access across UAC, lock, sign-in, and reboot |
| `rc_viewer.exe` | Viewer client to connect to and control a host PC |
| `RemoteCrypto.dll`, `RemoteImage.dll`, `openh264-7.dll` | Encryption, JPEG fallback, and H.264 codec libraries |
| `msvcp140.dll`, `vcruntime140.dll`, `vcruntime140_1.dll` | Bundled MSVC runtime DLLs (no separate installer needed) |
| `SHA256SUMS.txt`, `LICENSE.txt`, `licenses/` | Integrity checksums and open-source notices |

---

## How to Use

### Mode 1 — Unattended Access (Recommended for Remote Laptops, No Human Needed)

Use this mode when nobody is sitting at the host PC. It works across **UAC prompts**, **Windows lock screens (`Win+L`)**, **sign-in screens**, **elevated apps**, and **reboots**.

**On the host PC (the PC you want to control):**
1. Open **`rc_agent.exe`** from your permanent folder (e.g., `C:\RemoteExpert\`).
2. Click **`Unattended setup`** (or `Unattended (off)` / `Unattended: ON`) and approve the single Windows UAC prompt.
   - The app reopens as a **single window** directly on the **`Unattended service`** tab.
3. Configure:
   - **Port**: default `5000`
   - **Screen quality**: `Low (25%)`, `Medium (50%)`, `High (75%)`, or `Native (100%)`
   - **Max FPS**: `15 FPS`, `30 FPS`, or `60 FPS`
   - **Unattended password**: 12–63 characters (leave blank on later updates to keep the saved password)
   - **Allowed viewer IPs** *(optional)*: comma-separated LAN/Tailscale IPv4 addresses (leave blank to allow any private LAN or Tailscale peer)
   - **Require enrolled viewer device**: unchecked by default for fast password-only access; check this if you also want one-time device fingerprint enrollment
   - **Allow inbound TCP port in Windows Firewall (LAN / Tailscale only)**: keep checked to create a scoped firewall rule automatically
4. Click **`Save & Start Service`**.
   - The status pill turns green (**`Service ON`**) and the **Unattended service** tab shows a green dot.
   - Use the **same tab** anytime to **Start**, **Stop**, **Enroll Viewer**, **Revoke Viewers**, **Open Log**, or **Uninstall**.
5. Copy the host's IPv4 address directly from **This PC's addresses** in the same tab (double-click a row or click **Copy IP**).

> **Note:** Built-in file transfer tools stay disabled in unattended service mode. If you enable **Require enrolled viewer device**, click **Enroll Viewer**, connect once from `rc_viewer.exe` within 3 minutes, compare the 32-character fingerprint on both PCs, and click **Yes** to pair.

**On the viewer PC (the PC you are sitting at):**
1. Open **`rc_viewer.exe`**.
2. Enter the host's **IP address**, **Port** (`5000`), **Unattended password**, and pick a **Stream profile** (`Low bandwidth 15 FPS`, `Balanced H.264 30 FPS`, or `Smooth up to 60 FPS`).
3. Click **`Connect with Remote Expert`**.
   - Tip: click **Save current PC** to bookmark the IP and port (passwords are never saved in bookmarks).
4. Press **`Alt+Space`** in the viewer window for extra actions, including **`Send Ctrl+Alt+Del (unattended service)`** and **`Open connection log`**.

> **About remote Ctrl+Alt+Del:** Windows only allows software `SendSAS` when Group Policy `Computer Configuration → Administrative Templates → Windows Components → Windows Logon Options → Disable or enable software Secure Attention Sequence` (`SoftwareSASGeneration`) is enabled. Remote Expert does not modify this policy automatically.

---

### Mode 2 — Normal Signed-In Sharing (Human Present)

Use this for quick attended support while someone is signed in to Windows.

**On the host PC:**
1. Open **`rc_agent.exe`** normally (no admin required).
2. Choose **Port**, **Screen quality**, optional **Password**, and **Monitor to share**, then click **`Start sharing`**.
3. Copy the host IP from **This PC's addresses** and share it with the viewer.
4. When the viewer connects, compare the 32-character fingerprint on both screens and approve **Share screen + files** or **Share screen only**.
   - Optional: use a password of at least 12 characters and choose **Trust this viewer once** so that verified device can reconnect without clicking approve while signed in. Manage enrolled devices under **Trusted devices**.

**During a session:**
- **Chat** opens the inline session chat panel.
- **Received files** opens the local `received_files\` folder (uploads only work when file access is explicitly granted). Downloads are restricted to `C:\RemoteControllerShare`.
- **UAC / lock behavior in normal mode:** If a protected UAC prompt appears, sharing pauses safely (releases held inputs and stops capture) and resumes automatically once answered locally. Locking or signing out ends a normal session.

---

### Mode 3 — Manually Approved Admin Sharing

If you need elevated control for a single session **without** installing the unattended service:
1. Click **`Admin mode`** in `rc_agent.exe` (or right-click `rc_agent.exe` → **Run as administrator**).
2. Stay on the **`Live sharing`** tab.
3. Add the viewer's exact LAN/Tailscale IPv4 address under **Trusted IPs (allowed viewers)** and click **Save**.
4. Enter a required **Session password** (12–63 characters), pick a monitor, and click **`Start sharing`**.
5. Approve each incoming connection locally after comparing the fingerprint.

---

## Network & Security Notes

- **Private networks only:** Connections are restricted to private LAN (`10.0.0.0/8`, `172.16.0.0/12`, `192.168.0.0/16`) and Tailscale (`100.64.0.0/10`) IPv4 addresses. Public IPv4 peers are rejected. Do **not** port-forward port `5000` to the public Internet.
- **Encrypted service config:** Unattended settings and password are encrypted with Windows DPAPI (`CRYPTPROTECT_LOCAL_MACHINE`) in `%ProgramData%\RemoteExpert\service_config.dat` (readable only by `SYSTEM` and `Administrators`).
- **Logs:** Open from **`Alt+Space` → Open connection log** (host/viewer) or **Open Log** in the **Unattended service** tab (`%ProgramData%\RemoteExpert\service.log`).
- **One listener per port:** If `RemoteExpertService` is already running on port `5000`, switch to the **Unattended service** tab to stop it before starting **Live sharing** on the same port (or pick a different port).

---

## Troubleshooting

- **Can't connect / timeout:** Confirm both PCs are on the same LAN or Tailscale tailnet, the host IP matches **This PC's addresses**, and the firewall rule for port `5000` is enabled (check the firewall checkbox and click **Save & Start Service**).
- **Port 5000 already in use:** Check whether **Unattended service** is showing **`Service ON`** and stop it or change the port.
- **Black screen or lag on a VM / older GPU:** Lower **Screen quality** to `Medium (50%)`, use `Balanced H.264 (30 FPS)` on the viewer, or toggle **`Alt+Space` → Force CPU H.264 encoder** on the host.
- **Service won't start after moving files:** Stop/uninstall the service from the **Unattended service** tab, move the entire folder to its permanent location, then click **Save & Start Service** again.

---

## Build from Source

Requirements: Windows 10/11, Visual Studio 2022/2026 (Desktop development with C++), CMake 3.20+, and [vcpkg](https://github.com/microsoft/vcpkg) (for `openh264:x64-windows`).

```powershell
# Install OpenH264 (optional; pass -DRC_ENABLE_H264=OFF to skip)
C:\vcpkg\vcpkg.exe install openh264:x64-windows

# Configure, build, and test
cmake -S . -B build -DCMAKE_TOOLCHAIN_FILE=C:\vcpkg\scripts\buildsystems\vcpkg.cmake -DBUILD_TESTING=ON
cmake --build build --config Release -j 8
ctest --test-dir build -C Release --output-on-failure
```

Built executables and DLLs are placed in `build\Release\`. Keep `rc_agent.exe`, `rc_service.exe`, `rc_viewer.exe`, `RemoteCrypto.dll`, `RemoteImage.dll`, `openh264-7.dll`, and the MSVC runtime DLLs (`msvcp140.dll`, `vcruntime140.dll`, `vcruntime140_1.dll`) together when distributing.

---

## License

See [LICENSE.txt](LICENSE.txt) and [THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md). Additional notices for bundled fonts and OpenH264 are in `licenses/` inside the release archive.
