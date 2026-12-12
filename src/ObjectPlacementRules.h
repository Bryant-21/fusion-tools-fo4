#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <optional>
#include <string_view>

namespace fusiontools::placement {
    struct ObjectType {
        std::string_view type;
        const char* label;
    };

    inline constexpr std::array objectTypes{
        ObjectType{"STAT", "Statics"}, ObjectType{"MSTT", "Movable statics"},
        ObjectType{"CONT", "Containers"}, ObjectType{"ACTI", "Activators"},
        ObjectType{"FURN", "Furniture"}, ObjectType{"DOOR", "Doors"},
        ObjectType{"TERM", "Terminals"}, ObjectType{"TACT", "Talking activators"},
        ObjectType{"FLOR", "Flora"}, ObjectType{"TREE", "Trees"}, ObjectType{"LIGH", "Lights"},
    };

    inline bool IsObjectType(std::string_view type) {
        return std::ranges::any_of(objectTypes, [&](const auto& entry) { return entry.type == type; });
    }

    inline std::optional<float> HitFraction(float distance, float rayLength) {
        if (!std::isfinite(distance) || !std::isfinite(rayLength) || rayLength <= 0) return std::nullopt;
        const float fraction = distance / rayLength;
        return fraction >= 0 && fraction <= 1 ? std::optional{fraction} : std::nullopt;
    }

    inline float GroundCastTop(float playerZ, std::optional<float> ceiling) {
        return ceiling ? std::min(playerZ + 256.0F, *ceiling - 1.0F) : playerZ + 256.0F;
    }

    struct PlacementControls {
        float yawDegrees = 0;
        float distance = 250;
        float height = 0;
        bool snapToGround = true;
        float liftHeld = 0;

        void Elevate(float lower, float raise, float seconds) {
            const float step = std::clamp(seconds, 0.0F, 0.1F);
            // Fine for the first second, then ever faster, so an aircraft can be taken up high.
            liftHeld = raise == lower ? 0 : liftHeld + step;
            const float rate = std::min(64 + 320 * std::max(liftHeld - 1, 0.0F), 960.0F);
            height = std::clamp(height + (raise - lower) * rate * step, -2048.0F, 8192.0F);
        }

        void Rotate(float left, float right, float seconds) {
            yawDegrees = std::fmod(yawDegrees + (right - left) * 90 * std::clamp(seconds, 0.0F, 0.1F), 360.0F);
            if (yawDegrees < 0) yawDegrees += 360;
        }

        void Wheel(bool closer, bool raise) {
            if (raise) height = std::clamp(height + (closer ? 10 : -10), -2048.0F, 8192.0F);
            else distance = std::clamp(distance + (closer ? -20 : 20), 60.0F, 2048.0F);
        }
    };
}
