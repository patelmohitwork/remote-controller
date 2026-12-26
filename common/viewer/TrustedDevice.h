#pragma once
#include "SessionPairing.h"
#include <string_view>
namespace rc::trust {
using Id=std::array<uint8_t,16>;
using Key=remote_controller::crypto::SessionKey;
using Crypto=remote_controller::crypto::SecureChannel;
inline constexpr uint8_t hostIdentityMessage=0x15,requestMessage=0x16,grantMessage=0x17;
inline constexpr size_t recordSize=48;
inline constexpr size_t maxViewers=16;
inline bool nonzero(const Id& id){return std::any_of(id.begin(),id.end(),[](uint8_t x){return x!=0;});}
inline std::wstring hex(const Id& id){constexpr wchar_t digits[]=L"0123456789abcdef";std::wstring s;for(auto x:id){s+=digits[x>>4];s+=digits[x&15];}return s;}
inline void wipe(void* ptr,size_t n){volatile uint8_t* p=static_cast<volatile uint8_t*>(ptr);while(n--)*p++=0;}
struct Credential {
 Id id{}; Key key{};
 ~Credential(){wipe(key.data(),key.size());}
 bool valid()const{return nonzero(id)&&std::any_of(key.begin(),key.end(),[](uint8_t x){return x!=0;});}
 bool generate(){return Crypto::RandomBytes(id.data(),id.size())&&Crypto::RandomBytes(key.data(),key.size())&&valid();}
};
inline bool equal(const uint8_t* a,const uint8_t* b,size_t n){unsigned diff=0;for(size_t i=0;i<n;++i)diff|=a[i]^b[i];return diff==0;}
inline bool proof(const Credential& c,const Id& host,const rc::pairing::Digest& transcript,bool fromViewer,Key& out){
 if(!c.valid()||!nonzero(host))return false;
 constexpr char domain[]="RemoteExpert/trusted-viewer/v3";
 std::array<uint8_t,sizeof(domain)+16+16+32+1> message{};
 size_t p=0;memcpy(message.data()+p,domain,sizeof(domain));p+=sizeof(domain);
 memcpy(message.data()+p,host.data(),host.size());p+=host.size();memcpy(message.data()+p,c.id.data(),c.id.size());p+=c.id.size();
 memcpy(message.data()+p,transcript.data(),transcript.size());p+=transcript.size();message[p]=fromViewer?1:2;
 return Crypto::HmacSha256(c.key,message.data(),message.size(),out);
}
inline bool decodeRecord(const uint8_t* bytes,size_t n,Credential& c){
 if(!bytes||n!=recordSize)return false;memcpy(c.id.data(),bytes,c.id.size());memcpy(c.key.data(),bytes+c.id.size(),c.key.size());return c.valid();
}
inline std::array<uint8_t,recordSize> encodeRecord(const Id& id,const Key& key){std::array<uint8_t,recordSize> bytes{};memcpy(bytes.data(),id.data(),id.size());memcpy(bytes.data()+id.size(),key.data(),key.size());return bytes;}
inline bool eligible(bool elevated,bool localNetwork,bool interactive,std::string_view password){return !elevated&&localNetwork&&interactive&&password.size()>=12&&password.size()<=63;}
}
