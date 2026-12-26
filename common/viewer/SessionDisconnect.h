#pragma once
#include <cstdint>
#include <cstddef>
#include <string>
namespace rc::session {
inline constexpr uint8_t protectedDesktopReason=1;
inline bool protectedDesktopDisconnect(const uint8_t* data,std::size_t n) {
    return data&&n==1&&data[0]==protectedDesktopReason;
}
inline std::string connectFailure(int error) {
    switch(error) {
    case 10060: return "Host did not respond (10060). Check its power, LAN/Tailscale and port.";
    case 10061: return "Connection refused (10061). Start sharing on the host and check the port.";
    case 10065: return "No route to the host (10065). Check LAN/Tailscale connectivity.";
    case 10051: return "Network unreachable (10051). Check your network connection.";
    default: return "Connection failed ("+std::to_string(error)+"). Check the host address, port and network.";
    }
}
inline std::string disconnectNotice(const uint8_t* data,std::size_t n) {
    return protectedDesktopDisconnect(data,n)
        ? "Session ended for Windows lock/UAC. Reconnect after local unlock or approval."
        : "The host disconnected normally.";
}
}
