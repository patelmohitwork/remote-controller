// Native Windows loopback-only integration test: no host control, file, or screen actions.
#include "rc_common.h"
#include <iostream>
#include <thread>
#include <chrono>
struct LocalSockets {
    SOCKET listener=INVALID_SOCKET, sender=INVALID_SOCKET, receiver=INVALID_SOCKET;
    ~LocalSockets(){if(receiver!=INVALID_SOCKET)closesocket(receiver);if(sender!=INVALID_SOCKET)closesocket(sender);if(listener!=INVALID_SOCKET)closesocket(listener);NetworkHelper::CleanupWinsock();}
    bool start(){
        if(!NetworkHelper::InitWinsock())return false;
        listener=NetworkHelper::CreateTCPSocket();sender=NetworkHelper::CreateTCPSocket();
        if(listener==INVALID_SOCKET || sender==INVALID_SOCKET)return false;
        sockaddr_in addr{};addr.sin_family=AF_INET;addr.sin_addr.s_addr=htonl(INADDR_LOOPBACK);
        if(bind(listener,reinterpret_cast<sockaddr*>(&addr),sizeof(addr)) || listen(listener,1))return false;
        int length=sizeof(addr);
        if(getsockname(listener,reinterpret_cast<sockaddr*>(&addr),&length) ||
           connect(sender,reinterpret_cast<sockaddr*>(&addr),sizeof(addr)))return false;
        receiver=accept(listener,nullptr,nullptr);
        return receiver!=INVALID_SOCKET && NetworkHelper::SetSocketTimeout(sender,3000,3000) && NetworkHelper::SetSocketTimeout(receiver,3000,3000);
    }
};
#ifdef RC_SELFTEST_COMBINED
int rc_socket_idle_check() {
#else
int main() {
#endif
    NetworkHelper::SetDiagnosticsEnabled(false); // Intentional negative test must not pollute session diagnostics.
    LocalSockets sockets;
    if(!sockets.start()) {std::cerr<<"Loopback socket setup failed\n";return 41;}
    SecureChannel sender(true), receiver(false);
    if(!sender.Initialize() || !receiver.Initialize()) return 42;
    const auto sKey=sender.GetPublicKey(),rKey=receiver.GetPublicKey();
    if(!sender.DeriveSharedSecret(rKey.data(),rKey.size())||!receiver.DeriveSharedSecret(sKey.data(),sKey.size()))return 43;
    PacketHeader header{};std::vector<uint8_t> payload;uint32_t expected=0;bool idle=false;
    // Poll an idle socket twice: neither poll must consume any stream data.
    for(int i=0;i<2;i++){
        if(NetworkHelper::RecvPacket(sockets.receiver,header,payload,&receiver,&expected,&idle)||!idle||expected!=0)return 44;
    }
    const uint8_t flags[2]={1,1};
    // Send the encrypted grant with deliberately fragmented header/body.
    PacketHeader wire{};wire.magic=RC_MAGIC;wire.type=MSG_CONNECT_ACCEPT;wire.sequence=0;
    wire.length=static_cast<uint32_t>(sizeof(flags)+sender.GetWireOverhead());
    auto enc=sender.Encrypt(flags,sizeof(flags),reinterpret_cast<const uint8_t*>(&wire),sizeof(wire));
    if(enc.size()!=wire.length)return 45;
    bool sent=false;
    std::thread writer([&]{
        using namespace std::chrono_literals;
        const auto* h=reinterpret_cast<const uint8_t*>(&wire);
        sent=NetworkHelper::SendAll(sockets.sender,h,3);
        std::this_thread::sleep_for(40ms);
        sent=sent&&NetworkHelper::SendAll(sockets.sender,h+3,sizeof(wire)-3);
        sent=sent&&NetworkHelper::SendAll(sockets.sender,enc.data(),5);
        std::this_thread::sleep_for(40ms);
        sent=sent&&NetworkHelper::SendAll(sockets.sender,enc.data()+5,enc.size()-5);
    });
    bool ok=NetworkHelper::RecvPacket(sockets.receiver,header,payload,&receiver,&expected,&idle);
    writer.join();
    if(!sent||!ok||idle||expected!=1||payload!=std::vector<uint8_t>({1,1}))return 46;
    if(!NetworkHelper::SendPacket(sockets.sender,MSG_PING,nullptr,0,&sender,1)||
       !NetworkHelper::RecvPacket(sockets.receiver,header,payload,&receiver,&expected,&idle)||
       idle||expected!=2||!payload.empty())return 47;
    // A wrong sequence must remain a protocol failure, never an idle poll.
    if(!NetworkHelper::SendPacket(sockets.sender,MSG_PING,nullptr,0,&sender,3)||
       NetworkHelper::RecvPacket(sockets.receiver,header,payload,&receiver,&expected,&idle)||
       idle||expected!=2||NetworkHelper::LastFailure().find("sequence mismatch")==std::string::npos)return 48;
    std::cout<<"Windows loopback: idle poll, fragmented authenticated packet, empty command and strict sequence passed.\n";
    return 0;
}
