// Windows-native cryptography. Existing v2 wire format and KDF are unchanged.
// Windows 10/11: only BCrypt APIs, no bundled cryptography library.
#include "Crypto.h"
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <bcrypt.h>
#include <algorithm>
#include <atomic>
#include <climits>
#include <cstdio>
#include <cstring>
#include <mutex>

namespace remote_controller::crypto {
namespace {
thread_local NTSTATUS lastStatus = 0;
bool good(NTSTATUS status) { if (status < 0) lastStatus = status; return status >= 0; }
PUCHAR ptr(const void* p) { return reinterpret_cast<PUCHAR>(const_cast<void*>(p)); }

template<std::size_t N> struct Secret {
    std::array<std::uint8_t, N> bytes{};
    ~Secret() { SecureZeroMemory(bytes.data(), bytes.size()); }
};
struct Algorithm {
    BCRYPT_ALG_HANDLE handle = nullptr;
    ~Algorithm() { if (handle) BCryptCloseAlgorithmProvider(handle, 0); }
    bool open(LPCWSTR name, ULONG flags=0) { return good(BCryptOpenAlgorithmProvider(&handle,name,nullptr,flags)); }
};
struct Key {
    BCRYPT_KEY_HANDLE handle = nullptr;
    ~Key() { reset(); }
    Key()=default; Key(const Key&)=delete; Key& operator=(const Key&)=delete;
    void reset() { if(handle) BCryptDestroyKey(handle); handle=nullptr; }
};
struct Agreement {
    BCRYPT_SECRET_HANDLE handle = nullptr;
    ~Agreement() { if(handle) BCryptDestroySecret(handle); }
};
struct Hash {
    BCRYPT_HASH_HANDLE handle = nullptr;
    ~Hash(){if(handle)BCryptDestroyHash(handle);}
};

// Opening providers is relatively expensive; cache for the process. Separate
// encryption/decryption handles are generated for each authorized session.
struct Providers {
    Algorithm ecdh, aes, sha, hmac;
    bool available = false;
    Providers() {
        if(!ecdh.open(BCRYPT_ECDH_P256_ALGORITHM) || !aes.open(BCRYPT_AES_ALGORITHM) ||
           !sha.open(BCRYPT_SHA256_ALGORITHM) || !hmac.open(BCRYPT_SHA256_ALGORITHM,BCRYPT_ALG_HANDLE_HMAC_FLAG)) return;
        if(!good(BCryptSetProperty(aes.handle,BCRYPT_CHAINING_MODE,ptr(BCRYPT_CHAIN_MODE_GCM),sizeof(BCRYPT_CHAIN_MODE_GCM),0))) return;
        BCRYPT_AUTH_TAG_LENGTHS_STRUCT tags{};ULONG received=0;
        if(!good(BCryptGetProperty(aes.handle,BCRYPT_AUTH_TAG_LENGTH,ptr(&tags),sizeof(tags),&received,0)) || received!=sizeof(tags)) return;
        available=GCM_TAG_SIZE>=tags.dwMinLength && GCM_TAG_SIZE<=tags.dwMaxLength &&
            (tags.dwIncrement ? (GCM_TAG_SIZE-tags.dwMinLength)%tags.dwIncrement==0 : GCM_TAG_SIZE==tags.dwMinLength);
    }
};
Providers& providers() { static Providers p; return p; }

bool hashData(BCRYPT_HASH_HANDLE h, const std::uint8_t* data, std::size_t len) {
    if(!data && len) return false;
    while(len) {
        const ULONG n=static_cast<ULONG>(std::min<std::size_t>(len,ULONG_MAX));
        if(!good(BCryptHashData(h,ptr(data),n,0))) return false;
        data+=n;len-=n;
    }
    return true;
}
bool hashOnce(BCRYPT_ALG_HANDLE alg,const void* key,ULONG keySize,const std::uint8_t* data,std::size_t len,SessionKey& out) {
    if(!alg || (!data && len)) return false;
    Hash h;
    return good(BCryptCreateHash(alg,&h.handle,nullptr,0,ptr(key),keySize,0)) && hashData(h.handle,data,len) &&
        good(BCryptFinishHash(h.handle,out.data(),static_cast<ULONG>(out.size()),0));
}
bool hkdf(const SessionKey& raw,const Bytes& clientPub,const Bytes& hostPub,Secret<32>& c2h,Secret<32>& h2c) {
    if(clientPub.size()!=P256_PUBLIC_KEY_SIZE || hostPub.size()!=P256_PUBLIC_KEY_SIZE) return false;
    auto& p=providers();
    std::array<std::uint8_t, P256_PUBLIC_KEY_SIZE*2> transcript{};
    std::copy(clientPub.begin(),clientPub.end(),transcript.begin());
    std::copy(hostPub.begin(),hostPub.end(),transcript.begin()+P256_PUBLIC_KEY_SIZE);
    SessionKey salt{};
    Secret<32> prk;
    if(!hashOnce(p.sha.handle,nullptr,0,transcript.data(),transcript.size(),salt) ||
       !hashOnce(p.hmac.handle,salt.data(),static_cast<ULONG>(salt.size()),raw.data(),raw.size(),prk.bytes)) return false;
    // RFC 5869 extract/expand: two SHA-256 blocks, the exact v2 transcript/info.
    constexpr std::size_t infoSize=sizeof(HKDF_INFO)-1;
    std::array<std::uint8_t,infoSize+1> info1{};
    memcpy(info1.data(),HKDF_INFO,infoSize);info1.back()=1;
    if(!hashOnce(p.hmac.handle,prk.bytes.data(),static_cast<ULONG>(prk.bytes.size()),info1.data(),info1.size(),c2h.bytes)) return false;
    Secret<SESSION_KEY_SIZE+infoSize+1> info2;
    memcpy(info2.bytes.data(),c2h.bytes.data(),SESSION_KEY_SIZE);
    memcpy(info2.bytes.data()+SESSION_KEY_SIZE,HKDF_INFO,infoSize);info2.bytes.back()=2;
    return hashOnce(p.hmac.handle,prk.bytes.data(),static_cast<ULONG>(prk.bytes.size()),info2.bytes.data(),info2.bytes.size(),h2c.bytes);
}
bool makeAes(Key& key,const SessionKey& raw) {
    key.reset();auto& p=providers();
    return good(BCryptGenerateSymmetricKey(p.aes.handle,&key.handle,nullptr,0,ptr(raw.data()),static_cast<ULONG>(raw.size()),0));
}
struct PublicBlob {BCRYPT_ECCKEY_BLOB header{};std::array<std::uint8_t,64> axes{};};
static_assert(sizeof(PublicBlob)==sizeof(BCRYPT_ECCKEY_BLOB)+64,"CNG ECC blob layout");
} // namespace

struct SecureChannel::Impl {
    bool clientRole=false;
    std::atomic<bool> ready{false};
    Key privateKey, sendKey, recvKey;
    Bytes publicKey;
    mutable std::mutex sendMutex, recvMutex;
};
SecureChannel::SecureChannel(bool clientRole):impl_(new Impl()){impl_->clientRole=clientRole;}
SecureChannel::~SecureChannel(){Cleanup();delete impl_;}

void SecureChannel::Cleanup(){
    std::scoped_lock lock(impl_->sendMutex,impl_->recvMutex);
    impl_->ready=false;impl_->sendKey.reset();impl_->recvKey.reset();impl_->privateKey.reset();impl_->publicKey.clear();
}
bool SecureChannel::Initialize(){
    Cleanup();lastStatus=0;
    auto& p=providers(); if(!p.available) return false;
    if(!good(BCryptGenerateKeyPair(p.ecdh.handle,&impl_->privateKey.handle,256,0)) ||
       !good(BCryptFinalizeKeyPair(impl_->privateKey.handle,0))) {Cleanup();return false;}
    PublicBlob blob{};ULONG written=0;
    if(!good(BCryptExportKey(impl_->privateKey.handle,nullptr,BCRYPT_ECCPUBLIC_BLOB,ptr(&blob),sizeof(blob),&written,0)) ||
       written!=sizeof(blob) || blob.header.dwMagic!=BCRYPT_ECDH_PUBLIC_P256_MAGIC || blob.header.cbKey!=32) {Cleanup();return false;}
    impl_->publicKey.resize(P256_PUBLIC_KEY_SIZE);impl_->publicKey[0]=4;
    memcpy(impl_->publicKey.data()+1,blob.axes.data(),blob.axes.size());return true;
}
const Bytes& SecureChannel::GetPublicKey()const{return impl_->publicKey;}
bool SecureChannel::DeriveSharedSecret(const std::uint8_t* data,std::size_t len){
    std::scoped_lock lock(impl_->sendMutex,impl_->recvMutex);
    impl_->ready=false;impl_->sendKey.reset();impl_->recvKey.reset();lastStatus=0;
    if(!impl_->privateKey.handle || !data || len!=P256_PUBLIC_KEY_SIZE || data[0]!=4) return false;
    PublicBlob blob{};blob.header.dwMagic=BCRYPT_ECDH_PUBLIC_P256_MAGIC;blob.header.cbKey=32;
    memcpy(blob.axes.data(),data+1,blob.axes.size());Key peer;Agreement agreement;
    if(!good(BCryptImportKeyPair(providers().ecdh.handle,nullptr,BCRYPT_ECCPUBLIC_BLOB,&peer.handle,ptr(&blob),sizeof(blob),0)) ||
       !good(BCryptSecretAgreement(impl_->privateKey.handle,peer.handle,&agreement.handle,0))) return false;
    Secret<32> raw;ULONG written=0;
    if(!good(BCryptDeriveKey(agreement.handle,BCRYPT_KDF_RAW_SECRET,nullptr,raw.bytes.data(),static_cast<ULONG>(raw.bytes.size()),&written,0)) || written!=raw.bytes.size()) return false;
    // BCrypt RAW_SECRET is little-endian; the existing OpenSSL ECDH wire KDF expects big-endian x.
    std::reverse(raw.bytes.begin(),raw.bytes.end());
    if(std::all_of(raw.bytes.begin(),raw.bytes.end(),[](auto b){return b==0;}))return false;
    const Bytes peerPub(data,data+len);
    Secret<32> c2h,h2c;
    if(!hkdf(raw.bytes,impl_->clientRole?impl_->publicKey:peerPub,impl_->clientRole?peerPub:impl_->publicKey,c2h,h2c))return false;
    if(!makeAes(impl_->sendKey,impl_->clientRole?c2h.bytes:h2c.bytes) ||
       !makeAes(impl_->recvKey,impl_->clientRole?h2c.bytes:c2h.bytes)){impl_->sendKey.reset();impl_->recvKey.reset();return false;}
    // Release the agreement before destroying its originating key.
    BCryptDestroySecret(agreement.handle); agreement.handle=nullptr;
    // No persistent copy of the ECDH secret or raw session keys is kept.
    impl_->privateKey.reset();impl_->ready=true;return true;
}

Bytes SecureChannel::Encrypt(const std::uint8_t* plaintext,std::size_t size,const std::uint8_t* aad,std::size_t aadSize)const{
    std::lock_guard lock(impl_->sendMutex);lastStatus=0;
    if(!impl_->ready || (!plaintext && size) || (!aad && aadSize) || size>INT_MAX || aadSize>INT_MAX)return {};
    Bytes output(GCM_NONCE_SIZE+size+GCM_TAG_SIZE);
    if(!good(BCryptGenRandom(nullptr,output.data(),GCM_NONCE_SIZE,BCRYPT_USE_SYSTEM_PREFERRED_RNG)))return {};
    BCRYPT_AUTHENTICATED_CIPHER_MODE_INFO info{};BCRYPT_INIT_AUTH_MODE_INFO(info);
    info.pbNonce=output.data();info.cbNonce=GCM_NONCE_SIZE;
    info.pbAuthData=aadSize?ptr(aad):nullptr;info.cbAuthData=static_cast<ULONG>(aadSize);
    info.pbTag=output.data()+GCM_NONCE_SIZE+size;info.cbTag=GCM_TAG_SIZE;
    ULONG written=0;
    if(!good(BCryptEncrypt(impl_->sendKey.handle,size?ptr(plaintext):nullptr,static_cast<ULONG>(size),&info,nullptr,0,
                         size?output.data()+GCM_NONCE_SIZE:nullptr,static_cast<ULONG>(size),&written,0)) || written!=size)return {};
    return output;
}
Bytes SecureChannel::Decrypt(const std::uint8_t* encrypted,std::size_t len,const std::uint8_t* aad,std::size_t aadLen)const{
    Bytes out;TryDecrypt(encrypted,len,aad,aadLen,out);return out;
}
bool SecureChannel::TryDecrypt(const std::uint8_t* encrypted,std::size_t len,const std::uint8_t* aad,std::size_t aadLen,Bytes& out)const{
    // Never return plaintext on an authentication failure, including zero-byte commands.
    std::lock_guard lock(impl_->recvMutex);lastStatus=0;
    if(!out.empty())SecureZeroMemory(out.data(),out.size());out.clear();
    if(!impl_->ready || !encrypted || (!aad && aadLen) || aadLen>INT_MAX || len<GCM_NONCE_SIZE+GCM_TAG_SIZE)return false;
    const auto size=len-GCM_NONCE_SIZE-GCM_TAG_SIZE;if(size>INT_MAX)return false;
    Bytes plaintext(size);
    BCRYPT_AUTHENTICATED_CIPHER_MODE_INFO info{};BCRYPT_INIT_AUTH_MODE_INFO(info);
    info.pbNonce=ptr(encrypted);info.cbNonce=GCM_NONCE_SIZE;
    info.pbAuthData=aadLen?ptr(aad):nullptr;info.cbAuthData=static_cast<ULONG>(aadLen);
    info.pbTag=ptr(encrypted+GCM_NONCE_SIZE+size);info.cbTag=GCM_TAG_SIZE;
    ULONG written=0;
    if(!good(BCryptDecrypt(impl_->recvKey.handle,size?ptr(encrypted+GCM_NONCE_SIZE):nullptr,static_cast<ULONG>(size),&info,nullptr,0,
                          size?plaintext.data():nullptr,static_cast<ULONG>(size),&written,0)) || written!=size) {
        if(!plaintext.empty())SecureZeroMemory(plaintext.data(),plaintext.size());return false;
    }
    out.swap(plaintext);return true;
}
bool SecureChannel::IsReady()const{return impl_->ready.load();}
bool SecureChannel::Sha256(const std::uint8_t* data,std::size_t len,SessionKey& digest){
    digest.fill(0);return hashOnce(providers().sha.handle,nullptr,0,data,len,digest);
}
bool SecureChannel::HmacSha256(const SessionKey& key,const std::uint8_t* data,std::size_t len,SessionKey& digest){
    digest.fill(0);return hashOnce(providers().hmac.handle,key.data(),static_cast<ULONG>(key.size()),data,len,digest);
}
bool SecureChannel::RandomBytes(std::uint8_t* out,std::size_t len){
    return out && len && len<=ULONG_MAX && good(BCryptGenRandom(nullptr,out,static_cast<ULONG>(len),BCRYPT_USE_SYSTEM_PREFERRED_RNG));
}
bool SecureChannel::Sha256Stream(std::istream& file,SessionKey& digest){
    digest.fill(0);auto& p=providers();if(!p.sha.handle)return false;Hash h;
    if(!good(BCryptCreateHash(p.sha.handle,&h.handle,nullptr,0,nullptr,0,0)))return false;
    std::array<std::uint8_t,128*1024> block{};
    while(file){file.read(reinterpret_cast<char*>(block.data()),static_cast<std::streamsize>(block.size()));const auto n=file.gcount();
        if(n>0 && !hashData(h.handle,block.data(),static_cast<std::size_t>(n)))return false;}
    if(!file.eof() || file.bad())return false;
    return good(BCryptFinishHash(h.handle,digest.data(),static_cast<ULONG>(digest.size()),0));
}
std::string SecureChannel::LastError(){char b[48]{};if(lastStatus<0){std::snprintf(b,sizeof(b),"Windows CNG status 0x%08lx",static_cast<unsigned long>(lastStatus));return b;}return "Windows CNG rejected a parameter or is unavailable";}
} // namespace remote_controller::crypto
