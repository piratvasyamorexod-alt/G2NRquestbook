#include "../src/bounty_layout.hpp"

#include <array>
#include <cstdlib>
#include <iostream>

using namespace QuestBook;

struct Fixture {
    int screenWidth, screenHeight, line, expectedMinArtHeight, expectedMinTextWidth;
};

void Check(bool ok, const char* message) {
    if (!ok) {
        std::cerr << message << '\n';
        std::exit(1);
    }
}

int main() {
    // Tall source aspect approximation for WP_Beast; the renderer supplies
    // real loaded texture dimensions, not a hardcoded aspect.
    constexpr CardSize portrait{512, 1024};
    constexpr std::array screens{
        Fixture{1090, 662, 23, 300, 240},
        Fixture{1456, 936, 29, 450, 377},
        Fixture{1920, 1080, 29, 545, 430},
        Fixture{2560, 1440, 37, 720, 580},
    };
    for (const auto& fixture : screens) {
        const int panelWidth = (std::min)(fixture.screenWidth * 94 / 100, fixture.screenHeight * 113 / 100);
        const int panelHeight = fixture.screenHeight * 70 / 100;
        const int inset = std::clamp(panelHeight / 32, 12, 27);
        const int line = fixture.line;
        const int split = panelWidth * BountyListSplit(panelWidth, line, true) / 100;
        const int bodyTop = 2 * (inset / 2) + 3 * line + 10;
        const int bodyBottom = panelHeight - inset / 2 - line - 7;
        const CardSize body{panelWidth - split - inset - 2 * inset / 3, bodyBottom - bodyTop};
        const auto layout = LayoutBounty(body, line, portrait, true);
        Check(layout.art.Available() && layout.textX > layout.paper.width && !layout.textY, "desktop side-by-side");
        Check(body.width - layout.textX - 12 >= fixture.expectedMinTextWidth, "desktop reading width");
        Check(layout.art.height >= fixture.expectedMinArtHeight, "substantial desktop art size");
        Check(std::abs(2 * layout.art.width - layout.art.height) <= 1, "portrait aspect preserved");
        Check(layout.paper.width == layout.art.width + 2 * layout.padding, "only small intended paper margin");
        Check(layout.paperY >= 0 && layout.paperY + layout.paper.height <= body.height, "no vertical clipping");
        Check(body.height / line >= 10, "at least one full readable page");
    }

    const auto narrow = LayoutBounty({215, 230}, 22, portrait, true);
    Check(narrow.art.Available() && !narrow.textX && narrow.textY > narrow.paper.height, "narrow stacked fallback");
    Check(narrow.paperX * 2 + narrow.paper.width <= 215, "stacked art centered");
    Check((230 - narrow.textY) / 22 >= 5, "reading rows preserved below art");

    const auto landscape = LayoutBounty({700, 430}, 23, {1024, 512}, false);
    Check(landscape.art.Available() && landscape.textX > 0 && !landscape.padding, "landscape without parchment");
    Check(std::abs(landscape.art.width - 2 * landscape.art.height) <= 1, "landscape aspect preserved");
    const auto missing = LayoutBounty({650, 400}, 29, {}, true);
    Check(!missing.art.Available() && !missing.paper.Available() && !missing.textY, "missing art keeps whole text pane");
    Check(!LayoutBounty({120, 60}, 24, portrait, true).art.Available(), "too little room falls back to text");
    Check(BountyListSplit(1057, 29, false) == 43 && BountyListSplit(480, 28, true) == 43, "other/narrow tab split");
}
