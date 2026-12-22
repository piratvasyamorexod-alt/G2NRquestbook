#pragma once

#include <iterator>
#include <string>
#include <string_view>
#include <vector>

namespace QuestBook {

// ZenGin's menu text formatter recognizes the two literal bytes 0x5C, 0x6E.
// This is not a general escape decoder: don't change slashes or other escapes.
inline std::string DecodeNativeLines(std::string_view text) {
    std::string output;
    output.reserve(text.size());
    std::size_t start = 0;
    for (std::size_t end; (end = text.find("\\n", start)) != std::string_view::npos;) {
        output.append(text.substr(start, end - start));
        output += '\n';
        start = end + 2;
    }
    output.append(text.substr(start));
    return output;
}

// Iterate logical lines before pixel wrapping; preserve intentional blank
// lines and CRLF, without inventing a final row after a terminal newline.
template<class Callback>
void ForEachDisplayLine(std::string_view text, Callback&& callback) {
    while (!text.empty()) {
        const auto end = text.find('\n');
        auto line = text.substr(0, end);
        if (!line.empty() && line.back() == '\r') line.remove_suffix(1);
        callback(line);
        if (end == std::string_view::npos) break;
        text.remove_prefix(end + 1);
    }
}

template<class Wrap>
void AppendClassicLogEntry(std::vector<std::string>& destination, std::string_view raw,
                           bool nativeNoteSeparator, Wrap&& wrap) {
    if (raw.empty()) return;
    auto lines = wrap(DecodeNativeLines(raw));
    if (lines.empty()) return;
    if (!destination.empty()) destination.emplace_back(nativeNoteSeparator ? "---" : "");
    destination.insert(destination.end(), std::make_move_iterator(lines.begin()),
                       std::make_move_iterator(lines.end()));
}

} // namespace QuestBook
