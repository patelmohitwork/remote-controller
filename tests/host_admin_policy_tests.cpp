#include "HostAdminPolicy.h"
#include "SessionConsent.h"
#include <iostream>

int main() {
    const std::string_view valid[] = {"10.0.0.3", "172.16.0.9", "172.31.4.5", "192.168.1.20"};
    const std::string_view invalid[] = {"", "localhost", "127.0.0.1", "8.8.8.8",
        "172.15.1.2", "172.32.1.2", "192.169.0.50", "::1", "0.0.0.0", "192.168.1.*",
        "192.168.1.20/24", "192.168.001.20", "10..2.3", "10.2.3.256", "10.2.3",
        "10.2.3.4.", "10.2.3.4.5", "192.168.1.1:5000"};
    for (const auto ip : valid) {
        if (!rc::isPrivateViewerAddress(ip)) { std::cerr << "Incorrectly rejected " << ip << '\n'; return 1; }
    }
    for (const auto ip : invalid) {
        if (rc::isPrivateViewerAddress(ip)) { std::cerr << "Incorrectly accepted " << ip << '\n'; return 1; }
    }
    if(!rc::isAllowedViewerAddress("100.64.0.1") || !rc::isAllowedViewerAddress("100.127.255.254") ||
       rc::isAllowedViewerAddress("100.63.0.1") || rc::isAllowedViewerAddress("100.128.0.1") ||
       rc::isPrivateViewerAddress("100.100.1.1")) return 15;
    std::vector<std::string> ips={"192.168.1.20","100.100.1.1"};
    if(!rc::validViewerAddresses(ips)||!rc::viewerAddressListed(ips,"100.100.1.1") ||
       rc::viewerAddressListed(ips,"100.100.1.2")||rc::viewerAddressListed({},"192.168.1.20") ||
       rc::validViewerAddresses({"192.168.1.20","192.168.1.20"}) ||
       rc::validViewerAddresses({"8.8.8.8"})||rc::validViewerAddresses({"192.168.1.20/24"}))return 16;
    if(!rc::isLocalSessionPeer("127.0.0.1")||!rc::isLocalSessionPeer("192.168.1.20")||
       !rc::isLocalSessionPeer("100.100.1.2")||rc::isLocalSessionPeer("8.8.8.8")||
       rc::isLocalSessionPeer("169.254.1.2")||rc::isLocalSessionPeer("0.0.0.0")||
       rc::isAllowedViewerAddress("127.0.0.1"))return 17;
    using namespace rc::consent;
    if (localSessionChoice(false,100)!=LocalSessionChoice::reject ||
        localSessionChoice(true,2)!=LocalSessionChoice::reject ||
        localSessionChoice(true,102)!=LocalSessionChoice::reject ||
        localSessionChoice(true,100)!=LocalSessionChoice::screenAndFiles ||
        localSessionChoice(true,101)!=LocalSessionChoice::screenOnly) return 14;
    SessionAccess access;
    if (access.controlAllowed() || access.filesAllowed() || access.authorizeControl(true,true)) return 2;
    access.markPaired();
    if (access.authorizeControl(false,true) || access.authorizeFiles(false,true)) return 3;
    if (access.authorizeControl(true,false) || access.authorizeFiles(false,true)) return 4;
    if (!access.authorizeControl(true,true) || access.filesAllowed()) return 5;
    if (access.authorizeFiles(false,false) || access.authorizeFiles(true,true)) return 6;
    if (!access.authorizeFiles(false,true) || !access.filesAllowed()) return 7;
    access.reset();
    if (access.controlAllowed() || access.filesAllowed() || access.authorizeFiles(false,true)) return 8;
    access.markPaired();
    if (!access.authorizeControl(true,true) || access.filesAllowed()) return 9;

    if (!matchesConfiguredPassword("","anything") || !matchesConfiguredPassword("example","example") ||
        matchesConfiguredPassword("example","") || matchesConfiguredPassword("example","examplE") ||
        matchesConfiguredPassword("example","example1")) return 10;

    AcceptSession accept{};
    const auto on=encodeAccept(true,true), off=encodeAccept(false,false);
    if (!decodeAccept(on.data(),on.size(),true,accept) || !accept.h264 || !accept.files ||
        decodeAccept(on.data(),on.size(),false,accept) || accept.files ||
        !decodeAccept(off.data(),off.size(),false,accept) || accept.files || accept.h264) return 11;
    const std::array<uint8_t,2> invalidFlags{0,2};
    if (decodeAccept(invalidFlags.data(),invalidFlags.size(),true,accept) ||
        decodeAccept(on.data(),1,true,accept) || decodeAccept(nullptr,0,true,accept)) return 12;
    for (unsigned type=0; type<256; ++type)
        if (fileMessage(static_cast<uint8_t>(type)) != (type>=0x50 && type<=0x6f)) return 13;
    std::cout << "IP pinning, local session consent, password and wire grant checks passed\n";
}
