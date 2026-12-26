#include "ProtectedDesktopPolicy.h"
#include <iostream>

static int failures = 0;
static void expect(bool condition, const char* message) {
    if (!condition) {
        std::cerr << "FAIL: " << message << '\n';
        ++failures;
    }
}

int main() {
    using namespace rc::session;

    // Normal active desktop stays active in all modes.
    expect(evaluateProtectedDesktop({true, false, true, false}) == ProtectedDesktopAction::active, "normal active");
    expect(evaluateProtectedDesktop({true, false, true, true}) == ProtectedDesktopAction::active, "restricted active");
    expect(evaluateProtectedDesktop({true, false, false, true}) == ProtectedDesktopAction::active, "restricted active without notify");

    // Any lock/logoff/disconnect epoch change terminates unconditionally.
    expect(evaluateProtectedDesktop({true, true, true, false}) == ProtectedDesktopAction::terminate, "normal locked while active");
    expect(evaluateProtectedDesktop({false, true, true, false}) == ProtectedDesktopAction::terminate, "normal locked while protected");
    expect(evaluateProtectedDesktop({false, true, true, true}) == ProtectedDesktopAction::terminate, "restricted locked while protected");
    expect(evaluateProtectedDesktop({true, true, false, true}) == ProtectedDesktopAction::terminate, "restricted locked without notify");

    // UAC secure desktop while unlocked pauses when lock monitoring is registered.
    expect(evaluateProtectedDesktop({false, false, true, false}) == ProtectedDesktopAction::pause, "normal UAC pause");
    expect(evaluateProtectedDesktop({false, false, true, true}) == ProtectedDesktopAction::pause, "restricted UAC pause with lock notify");

    // Restricted sessions fail closed if lock notifications are unavailable.
    expect(evaluateProtectedDesktop({false, false, false, true}) == ProtectedDesktopAction::terminate, "restricted fails closed without notify");
    // Normal manually approved sessions still pause on UAC even without lock notifications.
    expect(evaluateProtectedDesktop({false, false, false, false}) == ProtectedDesktopAction::pause, "normal pauses without notify");

    // DXGI recovery gating after desktop resume.
    expect(!shouldRetryDxgiAfterResume(false, 0), "do not retry DXGI if it was never active");
    expect(shouldRetryDxgiAfterResume(true, 0), "retry DXGI on first recovery");
    expect(shouldRetryDxgiAfterResume(true, 2), "retry DXGI under cap");
    expect(!shouldRetryDxgiAfterResume(true, 3), "stop retrying DXGI at cap");
    expect(!shouldRetryDxgiAfterResume(true, -1), "reject negative retry count");

    // GDI compatibility fallback must never be latched while on protected desktop.
    expect(shouldMarkCompatibilityCapture(true), "allow compat fallback on Default desktop");
    expect(!shouldMarkCompatibilityCapture(false), "do not latch compat fallback on UAC desktop");

    // Session state wire decoding.
    bool paused = false;
    const uint8_t sActive = sessionStateActive, sPaused = sessionStatePaused, sInvalid = 2;
    expect(decodeSessionState(&sPaused, 1, paused) && paused, "decode paused");
    expect(decodeSessionState(&sActive, 1, paused) && !paused, "decode active");
    expect(!decodeSessionState(&sInvalid, 1, paused), "reject invalid state byte");
    expect(!decodeSessionState(&sPaused, 0, paused), "reject empty state");
    expect(!decodeSessionState(&sPaused, 2, paused), "reject oversized state");
    expect(!decodeSessionState(nullptr, 1, paused), "reject null state");
    expect(sessionStateNotice(true).find("UAC") != std::string::npos, "paused notice mentions UAC");

    if (!failures) std::cout << "Protected desktop policy tests passed\n";
    return failures ? 1 : 0;
}
