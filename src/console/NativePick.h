#pragma once

#include "console/WorldBox.h"

#include <optional>
#include <string_view>
#include <utility>
#include <vector>

namespace fusiontools::console {
    struct NativePick {
        RE::ObjectRefHandle reference;
        RE::NiAVObject* geometry{};
    };

    // The vanilla console click pick at a normalized screen point; geometry is set only when the nearest hit has no reference.
    NativePick NativeConsolePick(float x, float y);

    // iConsoleSelectedRefColor:Menu (0xAABBGGRR); the engine tints the console pick when non-zero.
    RE::Setting* SelectedRefColorSetting();

    struct Ray { Point3 origin, direction; };
    std::optional<Ray> ClickRay(float x, float y);

    // Nearest first.
    std::vector<RE::ObjectRefHandle> NativePickRefs();
    // Markers, trigger volumes, culled 3D and noncolliding effect-only meshes.
    bool IsInvisible(RE::TESObjectREFR& reference);

    // References with nothing of their own to see: merged into a precombine, editor markers, and
    // primitive volumes (triggers, activator boxes).
    enum class HiddenKind { Precombined, Marker, Volume };
    std::string_view HiddenKindName(HiddenKind kind);
    struct HiddenRef { RE::ObjectRefHandle handle; WorldBox box; HiddenKind kind{}; };
    std::optional<HiddenRef> ClassifyHidden(RE::TESObjectREFR& reference);
    // cell == 0 scans every loaded cell; limit caps the result for overlay drawing.
    std::vector<HiddenRef> ScanHiddenRefs(Point3 around, float radius, std::uint32_t cell, std::size_t limit);
    std::optional<WorldBox> ReferenceBox(RE::TESObjectREFR& reference);

    // Physics ray against collision, including invisible walls and collision boxes. The reference is
    // empty when the hit (terrain, a precombine's collision) has none.
    struct CollisionHit { RE::ObjectRefHandle reference; float distance{}; };
    std::optional<CollisionHit> CollisionRayPick(const Ray& ray);

}
