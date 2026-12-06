#pragma once
#include <algorithm>
#include <cmath>
namespace fusiontools::console {
    inline float HeightRatio(float ratio) { return std::isfinite(ratio) ? std::clamp(ratio, 0.2F, 0.85F) : 0.30F; }
    struct Layout { float top{}, height{}, footer{}, editor{}, completionHeight{}; };
    inline Layout BottomLayout(float viewportHeight, float scale, float ratio, bool batch) {
        viewportHeight = std::max(120.0F, viewportHeight);
        scale = std::max(0.7F, scale);
        const auto maxHeight = viewportHeight * 0.85F;
        const auto minHeight = std::min(maxHeight, scale * (batch ? 320.0F : 292.0F));
        const auto height = std::clamp(viewportHeight * HeightRatio(ratio), minHeight, maxHeight);
        const auto footer = batch ? std::min(scale * 150.0F, height * 0.53F) : scale * 38.0F;
        return {viewportHeight - height, height, footer, std::max(32.0F, footer - scale * 44),
            std::max(0.0F, std::min(viewportHeight - height - scale * 8, scale * 220))};
    }
}
