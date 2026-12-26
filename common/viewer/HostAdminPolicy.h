#pragma once

#include "ConnectionInput.h"
#include <algorithm>
#include <vector>
#include <string>

namespace rc {
// A single canonical private IPv4 address, not a wildcard, hostname or range.
inline bool viewerAddress(std::string_view ip, bool allowTailnet) {
    unsigned octets[4]{};
    for (int index = 0; index < 4; ++index) {
        const auto dot = ip.find('.');
        const auto part = ip.substr(0, dot);
        if (part.empty() || part.size() > 3 || (part.size() > 1 && part.front() == '0')) return false;
        for (char digit : part) {
            if (digit < '0' || digit > '9') return false;
            octets[index] = octets[index] * 10 + static_cast<unsigned>(digit - '0');
        }
        if (octets[index] > 255) return false;
        if (index == 3) {
            if (dot != std::string_view::npos) return false;
        } else {
            if (dot == std::string_view::npos) return false;
            ip.remove_prefix(dot + 1);
        }
    }
    return octets[0] == 10 ||
           (octets[0] == 172 && octets[1] >= 16 && octets[1] <= 31) ||
           (octets[0] == 192 && octets[1] == 168) ||
           (allowTailnet && octets[0] == 100 && octets[1] >= 64 && octets[1] <= 127);
}
inline bool isPrivateViewerAddress(std::string_view ip) { return viewerAddress(ip,false); }
inline bool isAllowedViewerAddress(std::string_view ip) { return viewerAddress(ip,true); }
// Normal console sharing is local-only, but loopback allows testing on a single PC.
inline bool isLocalSessionPeer(std::string_view ip) {
    return ip=="127.0.0.1" || isAllowedViewerAddress(ip);
}
inline constexpr size_t maxViewerAddresses = 32;
inline bool validViewerAddresses(const std::vector<std::string>& ips) {
    if (ips.size() > maxViewerAddresses) return false;
    for (size_t i=0;i<ips.size();++i)
        if (!isAllowedViewerAddress(ips[i]) || std::find(ips.begin(),ips.begin()+i,ips[i]) != ips.begin()+i) return false;
    return true;
}
inline bool viewerAddressListed(const std::vector<std::string>& ips, std::string_view ip) {
    return isAllowedViewerAddress(ip) && std::find(ips.begin(),ips.end(),ip) != ips.end();
}
}
