#pragma once
#include <array>
#include <cstdint>
#include <string_view>

namespace rc::consent {

// User-side password is optional, but when configured it must match even
// after fingerprint verification. Local approval is independently required.
inline bool matchesConfiguredPassword(std::string_view configured, std::string_view presented) {
    if (configured.empty()) return true;
    if (configured.size() != presented.size()) return false;
    unsigned difference = 0;
    for (size_t i = 0; i < configured.size(); ++i)
        difference |= static_cast<unsigned char>(configured[i]) ^ static_cast<unsigned char>(presented[i]);
    return difference == 0;
}

enum class LocalSessionChoice { reject, screenAndFiles, screenOnly };
// Native permission dialog button results are local-only; unknown results
// and UI failure must never authorize the session.
inline LocalSessionChoice localSessionChoice(bool shown, int button) {
    if (!shown) return LocalSessionChoice::reject;
    if (button == 100) return LocalSessionChoice::screenAndFiles;
    if (button == 101) return LocalSessionChoice::screenOnly;
    return LocalSessionChoice::reject;
}

class SessionAccess {
    bool paired_ = false, control_ = false, files_ = false;
public:
    void reset() { paired_ = control_ = files_ = false; }
    void markPaired() { reset(); paired_ = true; }
    bool authorizeControl(bool passwordAccepted, bool localApproval) {
        control_ = paired_ && passwordAccepted && localApproval;
        files_ = false;
        return control_;
    }
    bool authorizeFiles(bool elevated, bool localOptIn) {
        files_ = control_ && !elevated && localOptIn;
        return files_;
    }
    bool controlAllowed() const { return control_; }
    bool filesAllowed() const { return files_; }
};

// The entire reserved file operation range is protected, including future
// file protocol extensions and packets that do not begin with a request.
inline bool fileMessage(uint8_t type) { return type >= 0x50 && type <= 0x6f; }

struct AcceptSession {
    bool h264 = false;
    bool files = false;
};

inline constexpr std::array<uint8_t,2> encodeAccept(bool h264, bool files) {
    return {static_cast<uint8_t>(h264), static_cast<uint8_t>(files)};
}
inline bool decodeAccept(const uint8_t* data, size_t length, bool h264Offered, AcceptSession& result) {
    result = {};
    if (!data || length != 2 || data[0] > 1 || data[1] > 1 || (data[0] && !h264Offered)) return false;
    result = {data[0] != 0, data[1] != 0};
    return true;
}
}
