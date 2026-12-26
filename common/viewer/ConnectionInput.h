#pragma once
#include <cstdint>
#include <optional>
#include <string_view>
namespace rc {
inline std::string_view trimEndpoint(std::string_view s) {
    while (!s.empty() && (s.front()==' ' || s.front()=='\t')) s.remove_prefix(1);
    while (!s.empty() && (s.back()==' ' || s.back()=='\t')) s.remove_suffix(1);
    return s;
}
inline std::optional<std::uint16_t> parsePort(std::string_view s) {
    s=trimEndpoint(s);
    if (s.empty() || s.size()>5) return {};
    unsigned port=0;
    for(char c:s) { if(c<'0' || c>'9') return {}; port=port*10+unsigned(c-'0'); }
    if (!port || port>65535) return {};
    return static_cast<std::uint16_t>(port);
}
inline bool validHost(std::string_view s) {
    if(s.empty() || s.size()>253) return false;
    for(char c:s) if(!((c>='a'&&c<='z') || (c>='A'&&c<='Z') ||
        (c>='0'&&c<='9') || c=='-' || c=='.')) return false;
    return s.front()!='.' && s.back()!='.';
}
}
