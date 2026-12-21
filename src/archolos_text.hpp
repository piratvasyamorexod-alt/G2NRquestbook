#pragma once

#include <string>

namespace QuestBook {

inline std::string DecodeNativeLines(std::string text) {
    for (std::size_t offset = 0; (offset = text.find("\\n", offset)) != std::string::npos; ++offset) {
        text.replace(offset, 2, 1, '\n');
    }
    return text;
}

} // namespace QuestBook
