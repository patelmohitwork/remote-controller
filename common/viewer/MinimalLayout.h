#pragma once
#include <algorithm>
namespace rc::ui {
inline int chatWidth(int width, bool open) {
    return open ? std::clamp(width / 3, 230, 330) : 0;
}
inline int videoWidth(int width, bool open) {
    return std::max(0, width - chatWidth(width, open));
}
}
