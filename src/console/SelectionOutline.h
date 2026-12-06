#pragma once

#include <array>
#include <cmath>
#include <optional>
#include <vector>

namespace fusiontools::console {
    struct Point3 { float x{}, y{}, z{}; };
    struct Point2 { float x{}, y{}; };
    struct Segment { Point2 from, to; };
    inline constexpr std::array<std::array<unsigned, 2>, 12> kBoundsEdges{{
        {0, 1}, {0, 2}, {0, 4}, {1, 3}, {1, 5}, {2, 3},
        {2, 6}, {3, 7}, {4, 5}, {4, 6}, {5, 7}, {6, 7}}};

    // Never mutates materials, shaders, actor flags or the scene graph; callers draw the returned normalized lines.
    template <class Project>
    std::vector<Segment> SelectionOutline(Point3 center, float radius, Project project) {
        if (!std::isfinite(radius) || radius <= 0 || !std::isfinite(center.x) ||
            !std::isfinite(center.y) || !std::isfinite(center.z)) return {};
        std::array<std::optional<Point2>, 8> corners;
        for (unsigned i = 0; i < corners.size(); ++i) {
            corners[i] = project(Point3{center.x + (i & 1 ? radius : -radius),
                center.y + (i & 2 ? radius : -radius), center.z + (i & 4 ? radius : -radius)});
        }
        std::vector<Segment> result;
        for (const auto& edge : kBoundsEdges) {
            if (!corners[edge[0]] || !corners[edge[1]]) continue;
            const auto a = *corners[edge[0]], b = *corners[edge[1]];
            if (!std::isfinite(a.x) || !std::isfinite(a.y) || !std::isfinite(b.x) || !std::isfinite(b.y)) continue;
            // Reject segments entirely outside one viewport side; ImGui performs final clipping.
            if ((a.x < 0 && b.x < 0) || (a.x > 1 && b.x > 1) ||
                (a.y < 0 && b.y < 0) || (a.y > 1 && b.y > 1)) continue;
            result.push_back({a, b});
        }
        return result;
    }
}
