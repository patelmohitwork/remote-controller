#pragma once
#include <cstdint>
#include <limits>
namespace rc::transfer {
inline constexpr uint64_t maxFileBytes = 16ull * 1024 * 1024 * 1024;
inline constexpr uint32_t maxChunkBytes = 1024u * 1024;
inline constexpr uint32_t downloadChunkBytes = 64u * 1024;
inline constexpr uint64_t maxDownloadPrefixBytes = 32ull * 1024 * 1024;
inline constexpr uint64_t downloadPauseMs = 5 * 60 * 1000;
inline constexpr uint32_t downloadStoppedStatus = 2; // Distinct from legacy transfer failure.
inline bool validDownloadPrefix(uint64_t size, uint64_t offset) {
    return size <= maxFileBytes && offset && offset < size &&
        offset <= maxDownloadPrefixBytes && offset % downloadChunkBytes == 0;
}
inline uint64_t chunkCount(uint64_t size, uint32_t chunk) {
    return chunk ? size / chunk + (size % chunk != 0) : 0;
}
inline bool validOffer(uint64_t size, uint32_t chunk, uint64_t count) {
    return size<=maxFileBytes && chunk>0 && chunk<=maxChunkBytes &&
        count<=std::numeric_limits<uint32_t>::max() && count==chunkCount(size,chunk);
}
inline bool validChunk(uint64_t size, uint64_t received, uint32_t declaredChunk,
                       uint32_t expectedIndex, uint32_t index, uint32_t bytes) {
    if (!declaredChunk || declaredChunk>maxChunkBytes || index!=expectedIndex || received>=size || !bytes) return false;
    const uint64_t remaining=size-received;
    return bytes== (remaining<declaredChunk?remaining:declaredChunk);
}
}
