#pragma once

#include "console/SelectionOutline.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <limits>
#include <optional>

namespace fusiontools::console {
    struct WorldBox {
        Point3 center;
        std::array<Point3, 3> axes{{{1, 0, 0}, {0, 1, 0}, {0, 0, 1}}};  // world directions of local x, y, z
        Point3 half;                                                    // half extents along each axis
    };

    inline Point3 Add(Point3 a, Point3 b) { return {a.x + b.x, a.y + b.y, a.z + b.z}; }
    inline Point3 Scale(Point3 a, float s) { return {a.x * s, a.y * s, a.z * s}; }
    inline float Dot(Point3 a, Point3 b) { return a.x * b.x + a.y * b.y + a.z * b.z; }

    // Creation Engine reference angles are clockwise radians, applied about X, then Y, then Z.
    inline WorldBox RefBox(Point3 position, Point3 angle, float scale, Point3 localMin, Point3 localMax) {
        const float cx = std::cos(angle.x), sx = std::sin(angle.x);
        const float cy = std::cos(angle.y), sy = std::sin(angle.y);
        const float cz = std::cos(angle.z), sz = std::sin(angle.z);
        const auto rotate = [&](Point3 v) {
            v = {v.x, cx * v.y + sx * v.z, -sx * v.y + cx * v.z};
            v = {cy * v.x - sy * v.z, v.y, sy * v.x + cy * v.z};
            return Point3{cz * v.x + sz * v.y, -sz * v.x + cz * v.y, v.z};
        };
        WorldBox box;
        box.axes = {rotate({1, 0, 0}), rotate({0, 1, 0}), rotate({0, 0, 1})};
        const Point3 localCenter{(localMin.x + localMax.x) / 2, (localMin.y + localMax.y) / 2, (localMin.z + localMax.z) / 2};
        box.center = Add(position, Scale(rotate(localCenter), scale));
        box.half = {std::abs(localMax.x - localMin.x) / 2 * scale, std::abs(localMax.y - localMin.y) / 2 * scale,
            std::abs(localMax.z - localMin.z) / 2 * scale};
        return box;
    }

    inline std::array<Point3, 8> Corners(const WorldBox& box) {
        std::array<Point3, 8> corners;
        for (unsigned i = 0; i < corners.size(); ++i) {
            auto p = box.center;
            p = Add(p, Scale(box.axes[0], i & 1 ? box.half.x : -box.half.x));
            p = Add(p, Scale(box.axes[1], i & 2 ? box.half.y : -box.half.y));
            p = Add(p, Scale(box.axes[2], i & 4 ? box.half.z : -box.half.z));
            corners[i] = p;
        }
        return corners;
    }

    // Distance along a unit ray to where it enters the box, or 0 when it starts inside.
    inline std::optional<float> RayHit(const WorldBox& box, Point3 origin, Point3 direction) {
        const Point3 offset{origin.x - box.center.x, origin.y - box.center.y, origin.z - box.center.z};
        const std::array<float, 3> half{box.half.x, box.half.y, box.half.z};
        float enter = 0, leave = std::numeric_limits<float>::max();
        for (unsigned i = 0; i < 3; ++i) {
            const float start = Dot(box.axes[i], offset), speed = Dot(box.axes[i], direction);
            if (std::abs(speed) < 1e-6F) {
                if (std::abs(start) > half[i]) return std::nullopt;
                continue;
            }
            float entry = (-half[i] - start) / speed, exit = (half[i] - start) / speed;
            if (entry > exit) std::swap(entry, exit);
            enter = std::max(enter, entry);
            leave = std::min(leave, exit);
            if (enter > leave) return std::nullopt;
        }
        return enter;
    }
}
