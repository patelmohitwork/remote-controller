#pragma once
#include <winsock2.h>
#include <ws2tcpip.h>
#include <iphlpapi.h>
#include <algorithm>
#include <cwctype>
#include <string>
#include <vector>

namespace rc::host_ui {
struct LocalAddress {
    std::wstring adapter;
    std::wstring ipv4;
    bool tailscale;
};

inline std::wstring lower(std::wstring value) {
    for (auto& c : value) c = static_cast<wchar_t>(std::towlower(c));
    return value;
}

// Reads the Windows local adapter table only. No DNS, network probes or Tailscale CLI.
inline std::vector<LocalAddress> localAddresses() {
    constexpr ULONG flags = GAA_FLAG_SKIP_ANYCAST | GAA_FLAG_SKIP_MULTICAST |
                            GAA_FLAG_SKIP_DNS_SERVER;
    ULONG size = 16 * 1024;
    std::vector<unsigned char> buffer;
    for (int attempt = 0; attempt < 3; ++attempt) {
        if (size > 1024 * 1024) return {};
        buffer.resize(size);
        auto* interfaces = reinterpret_cast<IP_ADAPTER_ADDRESSES*>(buffer.data());
        const auto status = GetAdaptersAddresses(AF_INET, flags, nullptr, interfaces, &size);
        if (status == ERROR_BUFFER_OVERFLOW) continue;
        if (status != NO_ERROR) return {};
        std::vector<LocalAddress> rows;
        for (auto* a = interfaces; a; a = a->Next) {
            if (a->OperStatus != IfOperStatusUp || a->IfType == IF_TYPE_SOFTWARE_LOOPBACK) continue;
            const std::wstring friendly = a->FriendlyName ? a->FriendlyName : L"";
            const std::wstring description = a->Description ? a->Description : L"";
            const bool tailscale = lower(friendly + L" " + description).find(L"tailscale") != std::wstring::npos;
            const bool ethernet = a->IfType == IF_TYPE_ETHERNET_CSMACD;
            const bool wifi = a->IfType == IF_TYPE_IEEE80211;
            const auto type = tailscale ? L"Tailscale" : wifi ? L"Wi-Fi" : ethernet ? L"Ethernet" : L"Adapter";
            for (auto* u = a->FirstUnicastAddress; u; u = u->Next) {
                if (!u->Address.lpSockaddr || u->Address.iSockaddrLength < static_cast<int>(sizeof(sockaddr_in)) ||
                    u->Address.lpSockaddr->sa_family != AF_INET ||
                    (u->DadState != IpDadStatePreferred && u->DadState != IpDadStateDeprecated)) continue;
                const auto& addr = reinterpret_cast<const sockaddr_in*>(u->Address.lpSockaddr)->sin_addr;
                const auto ip = ntohl(addr.s_addr);
                if (!ip || (ip >> 24) == 127 || (ip >> 24) >= 224) continue;
                wchar_t address[INET_ADDRSTRLEN]{};
                if (!InetNtopW(AF_INET, &addr, address, INET_ADDRSTRLEN)) continue;
                std::wstring label = type;
                if((ip&0xffff0000u)==0xa9fe0000u)label+=L" (link-local)";
                else if(tailscale&&(ip&0xffc00000u)!=0x64400000u)label+=L" (non-tailnet IPv4)";
                if (!friendly.empty() && lower(friendly) != lower(label)) label += L" (" + friendly + L")";
                rows.push_back({label, address, tailscale});
            }
        }
        std::stable_sort(rows.begin(), rows.end(), [](const LocalAddress& a, const LocalAddress& b) {
            if (a.tailscale != b.tailscale) return !a.tailscale;
            if (a.adapter != b.adapter) return a.adapter < b.adapter;
            return a.ipv4 < b.ipv4;
        });
        rows.erase(std::unique(rows.begin(), rows.end(), [](const LocalAddress& a, const LocalAddress& b) {
            return a.adapter == b.adapter && a.ipv4 == b.ipv4;
        }), rows.end());
        return rows;
    }
    return {};
}
}
