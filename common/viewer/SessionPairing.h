#pragma once
#include "Crypto.h"
#include <algorithm>
#include <array>
#include <cstring>
#include <string>
#include <vector>
#ifdef _WIN32
#include <winsock2.h>
#endif

namespace rc::pairing {
inline constexpr char version[] = "RC-PAIR-3";
inline constexpr uint8_t viewerProofMessage = 0x13;
inline constexpr uint8_t hostProofMessage = 0x14;
using Digest = std::array<uint8_t, 32>;
inline bool supportedVersion(const char* field, size_t length) {
    return field && length >= sizeof(version) &&
           memcmp(field, version, sizeof(version)) == 0 &&
           std::all_of(field + sizeof(version), field + length, [](char value){ return value == 0; });
}

#ifdef _WIN32
inline bool setTimeouts(SOCKET socket, int sendMs, int receiveMs) {
    return setsockopt(socket, SOL_SOCKET, SO_SNDTIMEO, reinterpret_cast<const char*>(&sendMs), sizeof(sendMs)) == 0 &&
           setsockopt(socket, SOL_SOCKET, SO_RCVTIMEO, reinterpret_cast<const char*>(&receiveMs), sizeof(receiveMs)) == 0;
}
#endif

// Domain separation and fixed field order prevent reflected/interleaved transcripts.
// The encrypted proofs show each participant owns the corresponding ephemeral ECDH
// key; users still must compare the fingerprint over an independent trusted channel.
inline bool fingerprint(const uint8_t* init, size_t initLen,
                        const uint8_t* hostKey, size_t hostLen,
                        const uint8_t* viewerKey, size_t viewerLen,
                        Digest& result) {
    constexpr char domain[] = "RemoteExpert/session-pairing/v3";
    if (!init || initLen != 49 || !hostKey || hostLen != 65 || !viewerKey || viewerLen != 65 ||
        hostKey[0] != 4 || viewerKey[0] != 4) return false;
    const auto* prefix = reinterpret_cast<const uint8_t*>(domain);
    std::vector<uint8_t> transcript(prefix, prefix + sizeof(domain));
    transcript.insert(transcript.end(), init, init + initLen);
    transcript.insert(transcript.end(), hostKey, hostKey + hostLen);
    transcript.insert(transcript.end(), viewerKey, viewerKey + viewerLen);
    return remote_controller::crypto::SecureChannel::Sha256(transcript.data(), transcript.size(), result);
}

inline std::string display(const Digest& digest) {
    constexpr char alphabet[] = "0123456789ABCDEF";
    std::string text;
    for (size_t i = 0; i < 16; ++i) {
        if (i && i % 4 == 0) text += '-';
        text += alphabet[digest[i] >> 4];
        text += alphabet[digest[i] & 15];
    }
    return text;
}

inline bool matches(const Digest& digest, const std::vector<uint8_t>& proof) {
    return proof.size() == digest.size() && std::equal(digest.begin(), digest.end(), proof.begin());
}
}
