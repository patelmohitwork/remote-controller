#pragma once
// Windows Credential Manager protects persisted secrets under the signed-in user.
// No shared app-folder files, command-line secrets, or machine-wide credentials.
#include <windows.h>
#include <wincred.h>
#include "TrustedDevice.h"
namespace rc::trust::store {
inline constexpr wchar_t identityName[]=L"RemoteExpert/v3/HostIdentity";
inline constexpr wchar_t hostPrefix[]=L"RemoteExpert/v3/TrustedViewer/";
inline constexpr wchar_t viewerPrefix[]=L"RemoteExpert/v3/TrustedHost/";
inline constexpr wchar_t startupName[]=L"RemoteExpert/v3/StartupProfile";
inline bool read(const std::wstring& name,void* data,size_t n){
 PCREDENTIALW c=nullptr;if(!CredReadW(name.c_str(),CRED_TYPE_GENERIC,0,&c))return false;
 const bool ok=c->CredentialBlobSize==n&&c->CredentialBlob;
 if(ok)memcpy(data,c->CredentialBlob,n);
 if(c->CredentialBlob)SecureZeroMemory(c->CredentialBlob,c->CredentialBlobSize);
 CredFree(c);return ok;
}
inline bool write(const std::wstring& name,const void* data,size_t n){
 if(!data||!n||n>CRED_MAX_CREDENTIAL_BLOB_SIZE)return false;
 CREDENTIALW c{};c.Type=CRED_TYPE_GENERIC;c.TargetName=const_cast<wchar_t*>(name.c_str());
 c.CredentialBlobSize=static_cast<DWORD>(n);c.CredentialBlob=const_cast<BYTE*>(static_cast<const BYTE*>(data));
 c.Persist=CRED_PERSIST_LOCAL_MACHINE;c.UserName=const_cast<wchar_t*>(L"Remote Expert");return CredWriteW(&c,0)!=FALSE;
}
inline bool remove(const std::wstring& name){return CredDeleteW(name.c_str(),CRED_TYPE_GENERIC,0)||GetLastError()==ERROR_NOT_FOUND;}
inline bool enumerate(const wchar_t* prefix,DWORD& count,bool erase=false){
 std::wstring filter=std::wstring(prefix)+L"*";PCREDENTIALW* rows=nullptr;count=0;
 if(!CredEnumerateW(filter.c_str(),0,&count,&rows))return GetLastError()==ERROR_NOT_FOUND;
 bool ok=true;for(DWORD i=0;i<count;++i){auto* c=rows[i];if(c&&c->Type==CRED_TYPE_GENERIC&&c->TargetName&&std::wstring(c->TargetName).rfind(prefix,0)==0){if(erase&&!remove(c->TargetName))ok=false;}if(c&&c->CredentialBlob)SecureZeroMemory(c->CredentialBlob,c->CredentialBlobSize);}
 CredFree(rows);return ok;
}
inline bool hostIdentity(Id& id){
 if(read(identityName,id.data(),id.size()))return nonzero(id);
 id={};if(!Crypto::RandomBytes(id.data(),id.size())||!nonzero(id)||!write(identityName,id.data(),id.size())){id={};return false;}return true;
}
inline bool load(const wchar_t* prefix,const Id& target,Credential& c){
 std::array<uint8_t,recordSize> bytes{};const bool saved=read(std::wstring(prefix)+hex(target),bytes.data(),bytes.size());
 const bool ok=saved&&decodeRecord(bytes.data(),bytes.size(),c);wipe(bytes.data(),bytes.size());return ok;
}
inline bool save(const wchar_t* prefix,const Id& target,const Credential& c){
 if(!c.valid()||!nonzero(target))return false;auto bytes=encodeRecord(c.id,c.key);const bool ok=write(std::wstring(prefix)+hex(target),bytes.data(),bytes.size());wipe(bytes.data(),bytes.size());return ok;
}
inline bool enroll(Credential& c){DWORD n=0;return enumerate(hostPrefix,n)&&n<maxViewers&&c.generate()&&save(hostPrefix,c.id,c);}
inline bool hasViewers(){DWORD n=0;return enumerate(hostPrefix,n)&&n>0;}
}
