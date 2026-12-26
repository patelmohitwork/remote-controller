> **Current release:** See ../START-HERE.txt and ../WINDOWS-TEST-CHECKLIST.md for native-only Remote Expert, normal/admin modes, stream profiles and memory changes. The shipped native host uses an asInvoker manifest with explicit local UAC elevation for Administrator mode. No RDP launch or configuration is included.

> This build adds the supplied white-theme host and launcher via WebView2; see [UI documentation](ui/README.md). Native video/session UI unchanged.

# Remote Expert — Lite 60 Stability Patch (Windows CNG)

Native Windows 10/11 x64 remote desktop for computers you own or are explicitly authorized to administer. This edition keeps the normal host and viewer as the main applications and shares the image and cryptographic modules between them. It is an updated copy of the previous Modular Edition, not a change to a GitHub repository. Windows defaults to native Microsoft CNG (`bcrypt.dll`, provided by Windows) instead of the bundled OpenSSL runtime. The existing ECDH/HKDF/AES-GCM/SHA-256 protocol is retained. Both endpoints **must** use this pairing-enabled build; older versions are refused instead of silently downgrading.

## Start here

1. Extract the **entire** Windows package to a folder you can write to. Keep every DLL beside the executables.
2. Run `Verify-Crypto.cmd` on both Windows computers. Only proceed if both cryptography and pairing self-checks pass.
3. On the host, run `rc_agent.exe` normally. Choose the monitor, capture quality and port (5000 by default), then click **Start sharing**. The default is the primary monitor. Configure an optional password; if set, it is required in addition to verification and local approval.
4. In **This PC's addresses**, select the appropriate active IPv4 adapter and copy the address. Wi-Fi/Ethernet works within a reachable local network; for Tailscale use the address of the host's active Tailscale adapter from a viewer in the same authorized tailnet. Refresh if adapters change. The app does not scan the network or install/configure Tailscale. IPv6 is not a supported connection transport in this edition.
5. On the viewer, run `rc_viewer.exe` and enter or paste the host address and port. The host must be reachable and the session authorized; do not expose the port to the public Internet.
6. Compare the full 32-character fingerprint shown on both computers via a trusted separate channel. Confirm on the viewer only if every character matches. On a normal host, choose Share screen + files or Share screen only in the same verification dialog. A configured password must still match after the encrypted proof. Administrator hosting keeps its separate local approval. If the code differs or cannot be compared, reject the session. No password is sent before the verified pairing proof.
7. H.264 is selected automatically when both ends support it, with JPEG fallback. Both ends now target 60 FPS by default; frame rate, quality and H.264 target bitrate can adapt to local capture/encode and send duration, within host limits. Click **Files** for transfer controls if granted, **Chat** to open the inline panel (new messages do not open a separate window), or **Disconnect** to end the session. Reconnect requires a fresh explicit pairing.

## Sharing the selected monitor

The host chooses one attached monitor before starting sharing. The primary option is selected by default. The selection locks while sharing; stop sharing before changing it. A monitor topology change cancels the capture session instead of silently switching screens. Pointer mapping accounts for scaled coordinates and negative monitor origins. Keyboard input uses the ordinary interactive desktop and is not a separate monitor-isolated keyboard sandbox. Viewer-side monitor switching and measured network bandwidth estimation remain future work. The adaptive controller uses local processing and socket-send timings, not a guaranteed network measurement or hardware encoding. Capture uses a reusable DIB buffer, a high-resolution target frame cadence, and compares complete pixel buffers to suppress identical frames. Viewer reports decoded and painted frame rates separately; these will drop on static screens. H.264 remains CPU-based; actual sustained 60 FPS depends on both devices, resolution, content, and network conditions.

## Runtime modules

| File | Responsibility |
|---|---|
| `rc_agent.exe` | Single host; normally standard user, optionally explicitly elevated, screen sharing, local approval, adapter list |
| `rc_viewer.exe` | Viewer, connection launcher, session window, file transfer UI |
| `RemoteCrypto.dll` | Shared lightweight Windows CNG channel and checksum implementation |
| `RemoteImage.dll` | Shared bounded JPEG encode/decode and buffer release |
| `rc_crypto_selftest.exe` | Optional local verification; no network activity |

Do not replace individual DLLs with a different build. `RemoteCrypto` exports a C++ interface used by the same build/toolchain; its binary ABI is not a third-party plugin contract. `RemoteImage` uses a narrow C interface and frees its own buffers. No third-party cryptographic DLL is shipped in this edition: CNG provides the primitives. AES key handles are prepared once per session and reused rather than creating a new crypto context for every encrypted packet. The raw ECDH and derived key bytes are wiped after use. The bundled OpenH264 code is statically linked into each app, not a third-party runtime DLL. The default Windows source build does not build the old service monitor or optional standalone demo. Neither is included as a running executable in this package. The optional demo is still available via the viewer's `--demo` argument for offline presentation.

## File transfer

- The normal host receives uploads in `received_files` relative to its working directory. The **Open received files** button opens that folder locally. Upload does not write into the currently selected host browse directory.
- The separate host file-browser root remains `C:\RemoteControllerShare`; it is not whole-disk access. If the directory cannot be accessed, check its local permissions rather than running file transfer elevated. Download requests outside that root are rejected; existing reparse-point paths are rejected as a precaution.
- Use the dual-pane Files window to select files. Choose a local fixed/removable drive, search and filter names in each current folder, and use explicit path labels, Refresh, New Folder, remote delete confirmation, progress bar, speed and estimated ETA, Pause/Resume and Cancel controls distinguish local versus host locations. Drag/drop sends selected local files through the same transfer worker.
- The host must grant file access explicitly for the current verified connection. Individual ordinary file transfers need no further human acceptance. Transfer metadata is validated before sending data. The sender waits for the automatic host protocol accept/reject message, then sends bounded 64 KiB chunks with ordered indices. Negative chunk acknowledgments stop the transfer. SHA-256 and expected byte count must match before a receiver renames its temporary file to the final name (without overwriting). The new host commit acknowledgment carries the transfer ID, outcome and saved filename. Success is only displayed after a matching verified acknowledgment. Protocol IDs and encrypted session handling otherwise remain intact.
- The host now has an independent download worker. **Cancel** requests that the actual sender stop, rather than just discarding incoming data locally; frames already in flight may arrive. Upload cancellation sends an abort and waits for the host confirmation. Completion already awaiting verification cannot be recalled; an unconfirmed response is not a verified save.
- **Pause/Resume (upload):** keeps the existing open sender/receiver streams for the current authenticated connection. It pauses between chunks and resumes only on explicit action within 120 seconds. Timeout, cancellation and ordinary disconnects discard the unfinished host stage; complete file size and hash still must match before save.
- **Pause/Resume (download):** pause after at least one complete chunk within the first 32 MiB, then resume explicitly within five minutes on the same authenticated connection. The saved partial and source prefix/full digest must match before continuing at exactly the verified chunk boundary. The final full SHA-256 and byte count must match before publication without overwrite. Cancelling or expiry discards the partial. Expiry can be delayed briefly by a socket read timeout. Ordinary disconnects discard the stage; forced termination/power loss can leave a temporary file. Do not rely on recovering it.
- Pausing is not persistent cross-reconnect resume: there is no trusted long-term device enrollment or retained checkpoint across sessions. Folder transfer, transfer prioritization, Unicode/long-path support and full resume after disconnection remain unimplemented. Both sides should be updated together.
- Elevated host deliberately does not support file, clipboard or chat operations. For expressly authorized elevated screen/input, use the same host executable via Windows Run as administrator and approve UAC locally. The elevated mode still requires a private viewer IP and local approval, and does not bypass the secure desktop or OS restrictions. The viewer remains unelevated.

## Build from source

Install Visual Studio Build Tools (C++ desktop workload), CMake 3.20+, and Windows 10/11 SDK. No OpenSSL dependency is needed for the Windows default. OpenH264 is optional; for vcpkg, install it from your own trusted vcpkg setup:

```cmd
C:\vcpkg\vcpkg.exe install openh264:x64-windows
set "VCPKG_ROOT=C:\vcpkg"
build.bat
```

Visual Studio binaries and project DLLs are under `build\Release`. Keep matching dependency DLLs beside executables; vcpkg normally handles app-local dependencies for the standard MSVC generator. Set `RC_OPENH264_INCLUDE_DIR` and `RC_OPENH264_LIBRARY` via CMake for manually installed OpenH264. If you explicitly need the older OpenSSL backend, set `-DRC_USE_OPENSSL=ON`; non-Windows portable unit tests continue to use that backend. The release uses a single compiler/toolchain for all modules. Example alternate configuration:

```cmd
cmake -S . -B build -DBUILD_TESTING=ON -DRC_ENABLE_H264=OFF
cmake --build build --config Release
ctest --test-dir build -C Release --output-on-failure
```

## Validation and remaining limits

- Fourteen native Linux test suites use the retained OpenSSL backend plus pairing/permission, frame pacing, chat-pane geometry, file-browser filtering, adaptive control/monitor mapping, upload pause, JPEG, transfer bounds/pause ticket/ETA, host permission policy, viewer stats and H.264. They do **not** test the Windows CNG backend.
- Windows crypto tests include bidirectional AES-GCM, rejection of tampered data and AAD, zero-length authenticated commands, SHA-256, invalid public key rejection, and a fixed test-peer wire format calculation independent of the application derivation path, and pairing transcript/proof checks. These Windows self-tests are included but have not been executed on a physical Windows machine here.
- Windows x64 host, viewer and both project DLLs were cross-compiled and linked; PE architecture, manifest and imports checked. The intended CNG wire compatibility is not established until native tests pass; use matched Lite host/viewer. No live Windows GUI, physical adapter discovery, Tailscale session or actual two-computer file transfer was executed here.
- This prototype uses the existing P-256/HKDF/AES-GCM channel and adds user-compared ephemeral session fingerprint verification. It does not establish a persistent organizational identity or saved trust, and it is not an Internet-facing audited security product. Keep it on networks you control, maintain local approval, and validate on your own machines. Do not use it to access anyone else's computer without their authorization.
- See `LICENSE.txt` and `THIRD_PARTY_NOTICES.md` before redistribution. Keep notices and inspect the separate H.264 patent terms if applicable.

Performance note: 60 FPS means a 16.67 ms frame budget. In a synthetic Linux software H.264 benchmark (separate encode/decode, no GDI or networking), a 960×540 moving test averaged roughly 11 ms encode and 7 ms decode after enabling two threads; the 95th percentile encode time was about 19 ms. Full-HD encoding was slower. These are synthetic measurements, not a verified Windows/Tailscale frame rate. Real 1080p60 may need GPU capture and hardware encoding.

Windows CNG API references: [BCryptDeriveKey](https://learn.microsoft.com/en-us/windows/win32/api/bcrypt/nf-bcrypt-bcryptderivekey) and [authenticated cipher modes](https://learn.microsoft.com/en-us/windows/win32/api/bcrypt/ns-bcrypt-bcrypt_authenticated_cipher_mode_info).

## Connection-stability patch
Active packet receive now waits for readable TCP data rather than entering a blocking receive on an idle connection. Once a packet begins, incomplete reads still fail closed after a bounded receive timeout. Keepalive probes start after 30 seconds; authenticated session partial receive timeout is 30 seconds. A failed encrypted send ends the socket rather than continuing with a corrupted stream sequence. No authentication relaxation, new listener mode, or automatic reconnection.
The host retries transient screen capture failures; if the reusable DIB capture path fails, it falls back to the earlier compatible bitmap/GetDIBits backend within the same selected monitor. The viewer and host log controlled phase/failure codes in remote_expert_connection.log. Start both updated copies, run Verify-Crypto.cmd (includes Windows localhost-only regression checks for idle and fragmented encrypted packets), then compare actual H.264 and JPEG mode separately. This patch addresses source-level failure paths; physical Windows runtime testing and the precise cause of the reported immediate disconnect remain unverified.
