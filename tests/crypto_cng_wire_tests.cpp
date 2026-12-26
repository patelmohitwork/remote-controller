// A known-peer interoperability check for the Windows build: peer private scalar
// one (test only) gives the client's public x coordinate as the ECDH secret.
// Reference HMAC calls use the documented transcript and wire layout directly.
#include "Crypto.h"
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <bcrypt.h>
#include <algorithm>
#include <array>
#include <cstring>
#include <iostream>
using namespace remote_controller::crypto;
static bool ok(NTSTATUS s){return s>=0;}
static PUCHAR ptr(const void* p){return reinterpret_cast<PUCHAR>(const_cast<void*>(p));}
static bool digest(BCRYPT_ALG_HANDLE a,const void* key,ULONG keys,const void* d,ULONG n,SessionKey& out){
    BCRYPT_HASH_HANDLE h=nullptr;
    bool result=ok(BCryptCreateHash(a,&h,nullptr,0,ptr(key),keys,0)) &&
        (!n||ok(BCryptHashData(h,ptr(d),n,0))) && ok(BCryptFinishHash(h,out.data(),32,0));
    if(h)BCryptDestroyHash(h);return result;
}
#ifdef RC_SELFTEST_COMBINED
int rc_cng_wire_check() {
#else
int main() {
#endif
    // SEC P-256 generator (d=1) fixture; never a production key.
    const unsigned char generator[]={4,0x6b,0x17,0xd1,0xf2,0xe1,0x2c,0x42,0x47,0xf8,0xbc,0xe6,0xe5,0x63,0xa4,0x40,0xf2,0x77,0x03,0x7d,0x81,0x2d,0xeb,0x33,0xa0,0xf4,0xa1,0x39,0x45,0xd8,0x98,0xc2,0x96,0x4f,0xe3,0x42,0xe2,0xfe,0x1a,0x7f,0x9b,0x8e,0xe7,0xeb,0x4a,0x7c,0x0f,0x9e,0x16,0x2b,0xce,0x33,0x57,0x6b,0x31,0x5e,0xce,0xcb,0xb6,0x40,0x68,0x37,0xbf,0x51,0xf5};
    SecureChannel client(true);if(!client.Initialize())return 1;
    Bytes pc=client.GetPublicKey();if(pc.size()!=65||!client.DeriveSharedSecret(generator,sizeof(generator)))return 2;
    BCRYPT_ALG_HANDLE sha=nullptr,mac=nullptr,aes=nullptr;BCRYPT_KEY_HANDLE key=nullptr;
    bool success=false;
    do {
        if(!ok(BCryptOpenAlgorithmProvider(&sha,BCRYPT_SHA256_ALGORITHM,nullptr,0))||!ok(BCryptOpenAlgorithmProvider(&mac,BCRYPT_SHA256_ALGORITHM,nullptr,BCRYPT_ALG_HANDLE_HMAC_FLAG))||!ok(BCryptOpenAlgorithmProvider(&aes,BCRYPT_AES_ALGORITHM,nullptr,0))) break;
        if(!ok(BCryptSetProperty(aes,BCRYPT_CHAINING_MODE,ptr(BCRYPT_CHAIN_MODE_GCM),sizeof(BCRYPT_CHAIN_MODE_GCM),0)))break;
        Bytes transcript(pc);transcript.insert(transcript.end(),generator,generator+65);
        SessionKey salt{},prk{},expected{};
        const unsigned char info[]={ 'R','e','m','o','t','e','C','o','n','t','r','o','l','l','e','r','-','v','2',1 };
        if(!digest(sha,nullptr,0,transcript.data(),130,salt)||!digest(mac,salt.data(),32,pc.data()+1,32,prk)||!digest(mac,prk.data(),32,info,sizeof(info),expected))break;
        if(!ok(BCryptGenerateSymmetricKey(aes,&key,nullptr,0,expected.data(),32,0))) break;
        const unsigned char msg[]={1,2,3,4,5,0,255};const unsigned char aad[]={9,8,7};
        auto wire=client.Encrypt(msg,sizeof(msg),aad,sizeof(aad));if(wire.size()!=12+sizeof(msg)+16)break;
        BCRYPT_AUTHENTICATED_CIPHER_MODE_INFO ci{};BCRYPT_INIT_AUTH_MODE_INFO(ci);
        ci.pbNonce=wire.data();ci.cbNonce=12;ci.pbAuthData=ptr(aad);ci.cbAuthData=sizeof(aad);ci.pbTag=wire.data()+12+sizeof(msg);ci.cbTag=16;
        unsigned char recovered[sizeof(msg)]{};ULONG got=0;
        success=ok(BCryptDecrypt(key,wire.data()+12,sizeof(msg),&ci,nullptr,0,recovered,sizeof(recovered),&got,0)) && got==sizeof(msg) && memcmp(recovered,msg,sizeof(msg))==0;
        SecureZeroMemory(prk.data(),prk.size());SecureZeroMemory(expected.data(),expected.size());
    }while(false);
    if(key)BCryptDestroyKey(key);if(aes)BCryptCloseAlgorithmProvider(aes,0);if(mac)BCryptCloseAlgorithmProvider(mac,0);if(sha)BCryptCloseAlgorithmProvider(sha,0);
    if(!success){std::cerr<<"CNG wire compatibility check failed\n";return 3;}
    std::cout<<"P-256 raw-secret byte order, transcript HKDF, AES-GCM wire format verified\n";return 0;
}
