#pragma once
#include <algorithm>
#include <cctype>
#include <string>
#include <vector>
namespace rc::fileui {
struct Entry { std::string name; bool directory = false; };
enum class Kind { all, folders, files };
inline std::string folded(std::string value) {
    for (auto& c : value) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return value;
}
inline std::vector<Entry> filter(std::vector<Entry> entries, const std::string& term, Kind kind) {
    const auto query = folded(term);
    entries.erase(std::remove_if(entries.begin(), entries.end(), [&](const Entry& entry) {
        return (kind == Kind::folders && !entry.directory) ||
               (kind == Kind::files && entry.directory) ||
               folded(entry.name).find(query) == std::string::npos;
    }), entries.end());
    std::stable_sort(entries.begin(), entries.end(), [](const Entry& a, const Entry& b) {
        if (a.directory != b.directory) return a.directory;
        return folded(a.name) < folded(b.name);
    });
    return entries;
}
inline constexpr char shareRoot[] = "C:\\RemoteControllerShare";
inline bool insideShare(std::string path) {
    std::replace(path.begin(),path.end(),'/','\\');
    while(path.size()>3 && path.back()=='\\') path.pop_back();
    const auto root = folded(shareRoot);
    path = folded(path);
    if(path == root) return true;
    if(path.size() <= root.size() || path.compare(0, root.size()+1, root+"\\") != 0) return false;
    for(size_t pos=root.size()+1; pos<path.size();) {
        size_t end=path.find('\\',pos);
        auto part=path.substr(pos,end==std::string::npos?end:end-pos);
        if(part.empty() || part=="." || part==".." || part.back()=='.' || part.back()==' ' || part.find(':')!=std::string::npos) return false;
        if(end==std::string::npos) break;
        pos=end+1;
    }
    return true;
}
}
