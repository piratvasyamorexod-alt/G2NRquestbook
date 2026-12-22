#include "../src/archolos_text.hpp"

int main() {
    using QuestBook::DecodeNativeLines;
    if (DecodeNativeLines("Title\\n\\nDescription\\nSecond line") != "Title\n\nDescription\nSecond line") return 1;
    if (DecodeNativeLines("Already\nnative\r\nand here") != "Already\nnative\r\nand here") return 2;
    if (DecodeNativeLines("Path\\folder\\") != "Path\\folder\\") return 3;
    if (DecodeNativeLines("").size() != 0) return 4;
    if (DecodeNativeLines("\\n\\n\\n") != "\n\n\n") return 5;
    if (DecodeNativeLines("A\\nB\\t\\x41\\r\\\\C\nD\r\nE") != "A\nB\\t\\x41\\r\\\\C\nD\r\nE") return 6;
    if (DecodeNativeLines("\xCA\xF3\xEB\\n-\xD1\xEE\xEB\xFC") != "\xCA\xF3\xEB\n-\xD1\xEE\xEB\xFC") return 7;

    auto wrapAtWidePane = [](const std::string& value) {
        std::vector<std::string> rows;
        QuestBook::ForEachDisplayLine(value, [&](std::string_view row) { rows.emplace_back(row); });
        return rows;
    };
    using QuestBook::AppendClassicLogEntry;
    std::vector<std::string> rows;
    // Shape of BUILDRECIPELOG as stored by LOG_ADDENTRY, including the space
    // before each encoded newline and items with a numeric quantity.
    AppendClassicLogEntry(rows, "Rat skewer: \\n- Heavy stick, \\n- 2x Fried rat meat, \\n- Salt, \\n- Pepper", true,
                          wrapAtWidePane);
    AppendClassicLogEntry(rows, "", true, wrapAtWidePane);
    AppendClassicLogEntry(rows, "Mushroom cutlet: \\n- 2x Dark mushroom, \\n- Pepper, \\n- Flour, \\n- Fat", true,
                          wrapAtWidePane);
    if (rows != std::vector<std::string>{"Rat skewer: ", "- Heavy stick, ", "- 2x Fried rat meat, ", "- Salt, ",
            "- Pepper", "---", "Mushroom cutlet: ", "- 2x Dark mushroom, ", "- Pepper, ", "- Flour, ", "- Fat"})
        return 8;
    // Stock/Odyssee layout keeps the existing empty separator, and real
    // LF/CRLF and interior empty paragraphs are still visible.
    rows.clear();
    AppendClassicLogEntry(rows, "First\n\nparagraph\r\n", false, wrapAtWidePane);
    AppendClassicLogEntry(rows, "Next\\tquest", false, wrapAtWidePane);
    if (rows != std::vector<std::string>{"First", "", "paragraph", "", "Next\\tquest"}) return 9;
    return 0;
}
