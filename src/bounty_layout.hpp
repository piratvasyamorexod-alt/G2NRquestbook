#pragma once

#include <algorithm>
#include <cstdint>

namespace QuestBook {

struct CardSize {
    int width = 0, height = 0;
    constexpr bool Available() const { return width > 0 && height > 0; }
};

inline CardSize FitCardImage(CardSize texture, CardSize maximum) {
    if (!texture.Available() || !maximum.Available()) return {};
    auto scale = [](int length, int numerator, int denominator) {
        return static_cast<int>((static_cast<std::int64_t>(length) * numerator + denominator / 2) / denominator);
    };
    if (static_cast<std::int64_t>(texture.width) * maximum.height
            > static_cast<std::int64_t>(texture.height) * maximum.width) {
        return {maximum.width, std::clamp(scale(maximum.width, texture.height, texture.width), 1, maximum.height)};
    }
    return {std::clamp(scale(maximum.height, texture.width, texture.height), 1, maximum.width), maximum.height};
}

struct BountyLayout {
    CardSize paper, art;
    int paperX = 0, paperY = 0, textX = 0, textY = 0, padding = 0;
};

// Retain the classic journal's split everywhere except a wide bounty card.
inline int BountyListSplit(int panelWidth, int line, bool hasIllustration) {
    return hasIllustration && line > 0 && panelWidth / line >= 28 ? 32 : 43;
}

inline BountyLayout LayoutBounty(CardSize pane, int line, CardSize texture, bool hasPaper) {
    if (!pane.Available() || line <= 0 || !texture.Available()) return {};
    const int gap = std::clamp(line / 2, 6, 16);
    const int padding = hasPaper ? std::clamp(line / 3, 4, 10) : 0;
    const auto fit = [&](CardSize cap) {
        BountyLayout out;
        out.art = FitCardImage(texture, {cap.width - 2 * padding, cap.height - 2 * padding});
        if (out.art.Available()) {
            out.padding = padding;
            out.paper = {out.art.width + 2 * padding, out.art.height + 2 * padding};
        }
        return out;
    };

    // The native poster gives a tall artwork slot to the left of the text.
    // Allocate only the width the aspect-fitted image actually needs, never a
    // fixed wide mat. A minimum reading measure includes the scroll gutter.
    const int minText = (std::max)(124, 9 * line);
    auto side = fit({(std::min)(pane.width * 40 / 100, pane.width - minText - gap), pane.height});
    if (side.art.width >= 2 * line && side.art.height >= 3 * line) {
        side.paperY = (pane.height - side.paper.height) / 2;
        side.textX = side.paper.width + gap;
        return side;
    }

    // On narrow screens give the text its full width and reserve several
    // whole reading rows below the image. Tiny panes can remain text-only.
    const int reservedRows = std::clamp(pane.height / (2 * line), 2, 6);
    auto stacked = fit({pane.width, (std::min)(pane.height * 55 / 100,
                        pane.height - gap - reservedRows * line)});
    if (stacked.art.width < line || stacked.art.height < 2 * line) return {};
    stacked.paperX = (pane.width - stacked.paper.width) / 2;
    stacked.textY = stacked.paper.height + gap;
    return stacked;
}

} // namespace QuestBook
