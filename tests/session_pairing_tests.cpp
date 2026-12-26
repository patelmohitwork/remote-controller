#ifdef NDEBUG
#undef NDEBUG
#endif
#include "SessionPairing.h"
#include "TrustedDevice.h"
#include <cassert>
#include <iostream>

#ifdef RC_SELFTEST_COMBINED
int rc_session_pairing_check() {
#else
int main() {
#endif
    using namespace rc::pairing;
    using remote_controller::crypto::SecureChannel;
    SecureChannel host(false), viewer(true);
    assert(host.Initialize() && viewer.Initialize());
    auto h=host.GetPublicKey(), v=viewer.GetPublicKey();
    std::array<uint8_t,49> init{};
    memcpy(init.data(), version, sizeof(version));
    assert(supportedVersion(reinterpret_cast<const char*>(init.data()),16));
    const char oldVersion[16]="2.0";
    assert(!supportedVersion(oldVersion,sizeof(oldVersion)));
    const char previousConsentVersion[16]="RC-PAIR-1";
    assert(!supportedVersion(previousConsentVersion,sizeof(previousConsentVersion)));
    const char oldPairVersion[16]="RC-PAIR-2";assert(!supportedVersion(oldPairVersion,sizeof(oldPairVersion)));
    assert(!supportedVersion(version,sizeof(version)-1));
    Digest a{},b{},changed{},swapped{};
    assert(fingerprint(init.data(),init.size(),h.data(),h.size(),v.data(),v.size(),a));
    assert(fingerprint(init.data(),init.size(),h.data(),h.size(),v.data(),v.size(),b));
    assert(a==b && display(a).size()==35);
    assert(fingerprint(init.data(),init.size(),v.data(),v.size(),h.data(),h.size(),swapped) && a!=swapped);
    init.back()=1;
    assert(fingerprint(init.data(),init.size(),h.data(),h.size(),v.data(),v.size(),changed) && a!=changed);
    assert(!fingerprint(init.data(),init.size()-1,h.data(),h.size(),v.data(),v.size(),changed));
    assert(host.DeriveSharedSecret(v.data(),v.size()) && viewer.DeriveSharedSecret(h.data(),h.size()));
    auto enc=viewer.Encrypt(a.data(),a.size());
    std::vector<uint8_t> out;
    assert(host.TryDecrypt(enc.data(),enc.size(),nullptr,0,out) && matches(a,out));
    enc=host.Encrypt(b.data(),b.size());
    assert(viewer.TryDecrypt(enc.data(),enc.size(),nullptr,0,out) && matches(b,out));
    assert(!matches(changed,out));
    // Both roles must prove possession for this exact transcript and host identity.
    const std::array<uint8_t,32> knownHmac={0xb0,0x34,0x4c,0x61,0xd8,0xdb,0x38,0x53,0x5c,0xa8,0xaf,0xce,0xaf,0x0b,0xf1,0x2b,0x88,0x1d,0xc2,0x00,0xc9,0x83,0x3d,0xa7,0x26,0xe9,0x37,0x6c,0x2e,0x32,0xcf,0xf7};
    rc::trust::Key rfcKey{},rfcDigest{};std::fill_n(rfcKey.begin(),20,0x0b);
    const uint8_t rfcData[]={'H','i',' ','T','h','e','r','e'};
    assert(SecureChannel::HmacSha256(rfcKey,rfcData,sizeof(rfcData),rfcDigest)&&rfcDigest==knownHmac);
    rc::trust::Credential cred,other,parsed;
    rc::trust::Id hostId{};assert(cred.generate()&&other.generate()&&SecureChannel::RandomBytes(hostId.data(),hostId.size()));
    rc::trust::Key viewerMac{},hostMac{},wrong{},same{};
    assert(rc::trust::proof(cred,hostId,a,true,viewerMac)&&rc::trust::proof(cred,hostId,a,false,hostMac));
    assert(viewerMac!=hostMac&&rc::trust::proof(cred,hostId,a,true,same)&&viewerMac==same);
    assert(rc::trust::proof(cred,hostId,changed,true,wrong)&&wrong!=viewerMac);
    assert(rc::trust::proof(other,hostId,a,true,wrong)&&wrong!=viewerMac);
    auto distinctHost=hostId;distinctHost[0]^=1;assert(rc::trust::proof(cred,distinctHost,a,true,wrong)&&wrong!=viewerMac);
    auto record=rc::trust::encodeRecord(cred.id,cred.key);assert(rc::trust::decodeRecord(record.data(),record.size(),parsed)&&parsed.id==cred.id&&parsed.key==cred.key);
    assert(!rc::trust::decodeRecord(record.data(),record.size()-1,parsed));
    assert(rc::trust::eligible(false,true,true,"long-password-123")&&!rc::trust::eligible(true,true,true,"long-password-123")&&!rc::trust::eligible(false,false,true,"long-password-123")&&!rc::trust::eligible(false,true,false,"long-password-123")&&!rc::trust::eligible(false,true,true,"short"));
    rc::trust::wipe(record.data(),record.size());
    std::cout<<"Session pairing and trusted-device proof tests passed\n";
    return 0;
}
