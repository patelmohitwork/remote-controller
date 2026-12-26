#pragma once
#include <algorithm>
#include <array>
#include <cstring>
#include <cstdint>

namespace rc::video {
inline constexpr std::array<char,8> capability{'R','C','V','1','H','2','6','4'};
inline constexpr std::size_t capOffset=56;
inline constexpr std::uint8_t acceptH264=1;
inline void offerH264(char (&name)[64]) {
    name[capOffset-1]='\0';
    std::copy(capability.begin(),capability.end(),name+capOffset);
}
inline bool offeredH264(const char (&name)[64]) {
    return name[capOffset-1]=='\0' && std::equal(capability.begin(),capability.end(),name+capOffset);
}
inline bool useH264(bool available,bool preferred,bool offered) { return available && preferred && offered; }
}
