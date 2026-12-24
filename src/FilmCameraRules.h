#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <numbers>

// Where the film camera stands. Yaw is the game's: 0 looks north and grows clockwise, so forward is (sin, cos).
// Pitch is positive looking down.
namespace fusiontools::FilmCamera {
    struct Point {
        float x, y, z;
    };
    struct Pose {
        Point at;
        float yaw, pitch;
    };

    // One shot: degrees round the player (0 behind, 90 their right, 180 in front), degrees above them, and the distance
    // as a multiple of the third-person camera's.
    struct Framing {
        float angle, height, distance;
        bool operator==(const Framing&) const = default;
    };
    inline constexpr std::array<Framing, 3> kDefaults{{{180.0F, 5.0F, 1.4F}, {0.0F, 18.0F, 1.0F}, {90.0F, 5.0F, 1.4F}}};
    inline constexpr std::array<const char*, 3> kShotNames{"Front", "Behind", "Side"};

    inline Framing Valid(Framing framing, const Framing& fallback) {
        const auto number = [](float value, float otherwise) { return std::isfinite(value) ? value : otherwise; };
        return {std::remainder(number(framing.angle, fallback.angle), 360.0F), std::clamp(number(framing.height, fallback.height), -60.0F, 85.0F),
            std::clamp(number(framing.distance, fallback.distance), 0.25F, 8.0F)};
    }

    // Each direction is -1 to 1: round to the camera's right, up, and away.
    inline Framing Adjusted(const Framing& framing, float round, float up, float away, float seconds) {
        return Valid({framing.angle + round * 60.0F * seconds, framing.height + up * 30.0F * seconds, framing.distance * std::exp2(away * seconds)}, framing);
    }

    // `eye` stays in the middle of the picture. `yaw` is the way the player's own camera looks and `reach` its distance.
    inline Pose Stand(const Framing& framing, const Point& eye, float yaw, float reach) {
        constexpr float kRadians = std::numbers::pi_v<float> / 180.0F;
        const float look = yaw - framing.angle * kRadians, pitch = framing.height * kRadians, far = reach * framing.distance;
        const float level = far * std::cos(pitch);
        return {{eye.x - std::sin(look) * level, eye.y - std::cos(look) * level, eye.z + far * std::sin(pitch)}, look, pitch};
    }

    // Raised to `floor` if below it, still looking at `eye`.
    inline Pose Above(Pose pose, const Point& eye, float floor) {
        if (pose.at.z >= floor) return pose;
        pose.at.z = floor;
        pose.pitch = std::atan2(floor - eye.z, std::hypot(pose.at.x - eye.x, pose.at.y - eye.y));
        return pose;
    }
}
