# Remote Expert Windows acceptance test
Use your personally authorized VM/workstation and the same tailnet. Do not test
on a third-party device without authorization.

## Native host and viewer
- Extract a fresh folder, open both EXEs. Viewer is not elevated by default.
- Save two addresses in viewer; restart, select and remove one. Verify passwords are absent.
- Select a real LAN/Tailscale IPv4, not a link-local APIPA address.
- Confirm the viewer reports connection refused if the host is stopped, and reconnect
  after starting sharing. The host rejects non-private IPv4 peers before pairing.
- Test native screen/control in normal mode, password mismatch rejection and pairing code.
- Test normal trust enrollment and the visible Trusted devices menu; reconnect with
  the same verified device/password, reject an unknown device, revoke trust and retest.
- Use Alt+Space to enable/disable normal trusted startup; first one-time local consent is required.
- Test file upload/download, progress and SHA-256 validation in a locally approved normal
  screen+files session; confirm restricted sessions cannot perform file operations.
- Click Administrator mode, approve local Windows UAC. Add two exact viewer IP addresses,
  edit/delete one, restart, verify persistence. Set password and manually verify/approve.
- Test an already-elevated app on the normal interactive desktop. Trigger a UAC prompt
  locally (including waiting longer than 5 seconds) and verify the session pauses
  without capturing/controlling the UAC desktop and resumes cleanly once completed
  locally (DXGI recovers when available). Trigger Win+L / lock and verify the session
  ends immediately. Viewer displays the bounded authenticated disconnect reason.
- Check all 4 stream profile options; 60 FPS is a request, not a promise.

## Native-only release
- Check neither launcher nor host has a Windows remote-login action.
- Confirm no operating-system remote desktop configuration is needed.
- Camera and microphone forwarding are not provided in this release.

## Performance and diagnostics
- Run Verify-H264.cmd and Verify-Crypto.cmd. Test Verify-Hardware.cmd on physical GPU
  if available; VM may use software OpenH264.
- Open Task Manager on both authorized PCs or Alt+Space > Open connection log.
- Record 30 seconds idle, 30 seconds moving windows at 50%, then 30 seconds native quality.
  Compare workingSetMiB/privateCommitMiB with the previous release at identical settings.
- Minimize viewer and restore, check latest screen and memory. Disconnect and let the
  host listen idle; capture buffers should be released. Reconnect and verify no stale image.
- Windows UI, actual connection behavior and real hardware performance await device testing.
