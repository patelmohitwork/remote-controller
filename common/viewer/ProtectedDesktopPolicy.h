#pragma once
#include <cstddef>
#include <cstdint>
#include <string>

namespace rc::session {

enum class ProtectedDesktopAction {
    active,
    pause,
    terminate
};

struct ProtectedDesktopState {
    bool interactiveDesktop = true;
    bool sessionEpochChanged = false;
    bool lockNotifyRegistered = false;
    bool restrictedSession = false;
};

// Decides how the host reacts to desktop/session transitions without ever
// attempting to capture or inject input on a protected Windows desktop.
//
// - Lock/logoff/console-disconnect always ends the session immediately.
// - Unlocked secure desktop transitions (e.g. UAC prompt, Ctrl+Alt+Del before
//   locking) pause capture and input until the normal Default desktop returns.
// - Restricted sessions (elevated/trusted/enrolling) fail closed if session
//   lock notifications could not be registered.
inline ProtectedDesktopAction evaluateProtectedDesktop(const ProtectedDesktopState& state) {
    if (state.sessionEpochChanged) return ProtectedDesktopAction::terminate;
    if (state.interactiveDesktop) return ProtectedDesktopAction::active;
    if (!state.lockNotifyRegistered && state.restrictedSession) return ProtectedDesktopAction::terminate;
    return ProtectedDesktopAction::pause;
}

inline bool shouldRetryDxgiAfterResume(bool dxgiWasActive, int failedRecoveries, int maxFailedRecoveries = 3) {
    return dxgiWasActive && failedRecoveries >= 0 && failedRecoveries < maxFailedRecoveries;
}

inline bool shouldMarkCompatibilityCapture(bool interactiveDesktop) {
    return interactiveDesktop;
}

inline constexpr uint8_t sessionStateActive = 0;
inline constexpr uint8_t sessionStatePaused = 1;

inline bool decodeSessionState(const uint8_t* data, std::size_t n, bool& paused) {
    paused = false;
    if (!data || n != 1 || (data[0] != sessionStateActive && data[0] != sessionStatePaused)) return false;
    paused = (data[0] == sessionStatePaused);
    return true;
}

inline std::string sessionStateNotice(bool paused) {
    return paused
        ? "Paused — Windows UAC prompt on host PC. Complete it locally to resume."
        : "Connected — interactive desktop restored.";
}

} // namespace rc::session
