#include "../src/archolos_text.hpp"

int main() {
    using QuestBook::DecodeNativeLines;
    if (DecodeNativeLines("Title\\n\\nDescription\\nSecond line") != "Title\n\nDescription\nSecond line") return 1;
    if (DecodeNativeLines("Already\nnative\r\nand here") != "Already\nnative\r\nand here") return 2;
    if (DecodeNativeLines("Path\\folder\\") != "Path\\folder\\") return 3;
    if (DecodeNativeLines("").size() != 0) return 4;
    if (DecodeNativeLines("\\n\\n\\n") != "\n\n\n") return 5;
    return 0;
}
