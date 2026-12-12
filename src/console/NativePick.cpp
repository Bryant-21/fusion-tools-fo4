#include "pch.h"
#include "console/NativePick.h"

#include "GameIDs.h"

#include <RE/B/BGSPrimitive.h>
#include <RE/B/BSGraphics.h>
#include <RE/B/BSGeometry.h>
#include <RE/B/BSShaderProperty.h>
#include <RE/B/BSVisit.h>
#include <RE/B/bhkPickData.h>
#include <RE/M/MenuCursor.h>
#include <RE/N/NiCamera.h>

namespace fusiontools::console {
    namespace {
        constexpr std::uint32_t kMarkerRecordFlag = 0x00800000;
        constexpr float kMarkerHalfSize = 12.0F;
        static_assert(std::to_underlying(RE::EXTRA_DATA_TYPE::kPrimitive) == 0x67);

        template <class Visit>
        void ForEachLoadedCell(Visit visit) {
            auto* tes = RE::TES::GetSingleton();
            if (!tes) return;
            if (tes->interiorCell) {
                if (tes->interiorCell->IsAttached()) visit(*tes->interiorCell);
                return;
            }
            auto* grid = tes->gridCells;
            if (!grid) return;
            for (std::uint32_t x = 0; x < grid->dimension; ++x) {
                for (std::uint32_t y = 0; y < grid->dimension; ++y) {
                    auto* cell = grid->GetCell(x, y);
                    if (cell && cell->IsAttached()) visit(*cell);
                }
            }
        }

        RE::NiAVObject* CombinedObjects(const RE::TESObjectCELL& cell) {
            return cell.loadedData ? cell.loadedData->combinedObjects.get() : nullptr;
        }

        const RE::BGSPrimitive* Primitive(const RE::TESObjectREFR& reference) {
            const auto* extra = reference.extraList ? reference.extraList->GetByType(RE::EXTRA_DATA_TYPE::kPrimitive) : nullptr;
            // ExtraPrimitive keeps its BGSPrimitive* right after the BSExtraData header.
            return extra ? *reinterpret_cast<RE::BGSPrimitive* const*>(reinterpret_cast<const std::byte*>(extra) + 0x18) : nullptr;
        }

        bool IsMarker(const RE::TESBoundObject& base) {
            switch (base.GetFormType()) {
            case RE::ENUM_FORM_ID::kSTAT:
                return (base.GetFormFlags() & kMarkerRecordFlag) != 0;
            case RE::ENUM_FORM_ID::kSCOL:
            case RE::ENUM_FORM_ID::kMSTT:
                return false;
            default:
                return true;
            }
        }

        bool Usable(RE::TESObjectREFR& reference) {
            return !reference.IsDeleted() && !reference.IsDisabled() && reference.GetObjectReference();
        }
    }

    NativePick NativeConsolePick(float x, float y) {
        auto* cursor = RE::MenuCursor::GetSingleton();
        auto* graphics = RE::BSGraphics::State::GetSingleton();
        if (!cursor || !graphics) return {};
        // The engine reads the menu cursor in back-buffer pixels while the console is open; put it back after the pick.
        const auto savedX = cursor->cursorPosX, savedY = cursor->cursorPosY;
        cursor->cursorPosX = static_cast<std::int32_t>(x * static_cast<float>(graphics->backBufferWidth));
        cursor->cursorPosY = static_cast<std::int32_t>(y * static_cast<float>(graphics->backBufferHeight));
        static REL::Relocation<void (*)()> calculate{ ids::Console::CalculateConsolePickRefs };
        calculate();
        cursor->cursorPosX = savedX;
        cursor->cursorPosY = savedY;
        static REL::Relocation<RE::NiPointer<RE::NiAVObject>*> geometry{ ids::Console::NonRefPick3D };
        return {RE::Console::GetCurrentPickREFR(), geometry->get()};
    }

    RE::Setting* SelectedRefColorSetting() {
        static REL::Relocation<RE::Setting*> setting{ ids::Console::SelectedRefColor };
        return setting.get();
    }

    std::optional<Ray> ClickRay(float x, float y) {
        auto* camera = RE::Main::WorldRootCamera();
        if (!camera) return std::nullopt;
        RE::NiPoint3 origin, direction;
        camera->ViewPointToRay(x, 1.0F - y, &origin, &direction);
        if (direction.Unitize() <= 0) return std::nullopt;
        return Ray{{origin.x, origin.y, origin.z}, {direction.x, direction.y, direction.z}};
    }

    std::vector<RE::ObjectRefHandle> NativePickRefs() {
        const auto& refs = RE::Console::GetPickRefs();
        return {refs.begin(), refs.end()};
    }

    bool IsInvisible(RE::TESObjectREFR& reference) {
        if (ClassifyHidden(reference)) return true;
        auto* root = reference.Get3D();
        if (!root) return false;
        if (root->GetAppCulled()) return true;
        // Noncolliding effect meshes (fog, smoke, beams) can cover the whole click ray, and the
        // engine's dynamic Water activator is a noncolliding plane that can sit under the terrain.
        bool hasEffect = false;
        const auto visited = RE::BSVisit::TraverseScenegraphObjects(root, [&](RE::NiAVObject* object) {
            if (object->GetCollisionObject()) return RE::BSVisitControl::kStop;
            if (object->GetAppCulled()) return RE::BSVisitControl::kContinue;
            const auto* geometry = object->IsGeometry();
            if (!geometry) return RE::BSVisitControl::kContinue;
            bool effect = false;
            for (const auto& property : geometry->properties) {
                const auto* shader = netimmerse_cast<RE::BSShaderProperty*>(property.get());
                if (!shader || !shader->material) continue;
                const auto type = shader->material->GetType();
                if (type != RE::BSShaderMaterial::Type::kEffect && type != RE::BSShaderMaterial::Type::kWater) return RE::BSVisitControl::kStop;
                effect = true;
            }
            hasEffect |= effect;
            return effect ? RE::BSVisitControl::kContinue : RE::BSVisitControl::kStop;
        });
        return hasEffect && visited != RE::BSVisitControl::kStop;
    }

    std::string_view HiddenKindName(HiddenKind kind) {
        switch (kind) {
        case HiddenKind::Precombined: return "inside precombine";
        case HiddenKind::Marker: return "marker";
        default: return "volume";
        }
    }

    std::optional<WorldBox> ReferenceBox(RE::TESObjectREFR& reference) {
        const auto* base = reference.GetObjectReference();
        if (!base) return std::nullopt;
        Point3 low{static_cast<float>(base->boundData.boundMin.x), static_cast<float>(base->boundData.boundMin.y),
            static_cast<float>(base->boundData.boundMin.z)};
        Point3 high{static_cast<float>(base->boundData.boundMax.x), static_cast<float>(base->boundData.boundMax.y),
            static_cast<float>(base->boundData.boundMax.z)};
        if (const auto* primitive = Primitive(reference)) {
            low = {-primitive->radii.x, -primitive->radii.y, -primitive->radii.z};
            high = {primitive->radii.x, primitive->radii.y, primitive->radii.z};
        }
        // Markers often carry no bounds; give them a small grabbable cube.
        if (high.x - low.x < 1 && high.y - low.y < 1 && high.z - low.z < 1) {
            low = {-kMarkerHalfSize, -kMarkerHalfSize, -kMarkerHalfSize};
            high = {kMarkerHalfSize, kMarkerHalfSize, kMarkerHalfSize};
        }
        const auto& data = reference.data;
        const float scale = reference.refScale ? reference.refScale / 100.0F : 1.0F;
        return RefBox({data.location.x, data.location.y, data.location.z}, {data.angle.x, data.angle.y, data.angle.z},
            scale, low, high);
    }

    std::optional<HiddenRef> ClassifyHidden(RE::TESObjectREFR& reference) {
        if (!Usable(reference)) return std::nullopt;
        HiddenKind kind;
        if (Primitive(reference)) kind = HiddenKind::Volume;
        else if (reference.Get3D()) return std::nullopt;
        else {
            auto* cell = reference.GetParentCell();
            const bool cellHasCombined = cell && CombinedObjects(*cell);
            kind = !IsMarker(*reference.GetObjectReference()) && cellHasCombined ? HiddenKind::Precombined : HiddenKind::Marker;
        }
        auto box = ReferenceBox(reference);
        if (!box) return std::nullopt;
        return HiddenRef{reference.GetHandle(), *box, kind};
    }

    std::vector<HiddenRef> ScanHiddenRefs(Point3 around, float radius, std::uint32_t onlyCell, std::size_t limit) {
        std::vector<HiddenRef> result;
        ForEachLoadedCell([&](RE::TESObjectCELL& cell) {
            if (onlyCell && cell.GetFormID() != onlyCell) return;
            const RE::BSAutoLock lock{ cell.spinLock };
            for (const auto& entry : cell.references) {
                if (result.size() >= limit) return;
                auto* reference = entry.get();
                if (!reference) continue;
                const auto position = reference->GetPosition();
                const Point3 offset{position.x - around.x, position.y - around.y, position.z - around.z};
                if (Dot(offset, offset) > radius * radius) continue;
                if (auto hidden = ClassifyHidden(*reference)) result.push_back(std::move(*hidden));
            }
        });
        return result;
    }

    std::optional<CollisionHit> CollisionRayPick(const Ray& ray) {
        auto* player = RE::PlayerCharacter::GetSingleton();
        auto* cell = player ? player->GetParentCell() : nullptr;
        if (!cell) return std::nullopt;
        constexpr float length = 100000.0F;
        const RE::NiPoint3 origin{ray.origin.x, ray.origin.y, ray.origin.z};
        const RE::NiPoint3 direction{ray.direction.x, ray.direction.y, ray.direction.z};
        RE::bhkPickData pick;
        pick.SetStartEnd(origin, origin + direction * length);
        pick.customCollideLayers = 0;
        for (const auto layer : {RE::COL_LAYER::kStatic, RE::COL_LAYER::kAnimStatic, RE::COL_LAYER::kClutter,
            RE::COL_LAYER::kProps, RE::COL_LAYER::kTerrain, RE::COL_LAYER::kClutterLarge,
            RE::COL_LAYER::kInvisibleWall, RE::COL_LAYER::kCollisionBox}) {
            pick.customCollideLayers |= std::uint64_t{1} << std::to_underlying(layer);
        }
        auto* hit = cell->Pick(pick);
        auto* geometry = pick.HasHit() ? (hit ? hit : pick.GetNiAVObject()) : nullptr;
        if (!pick.HasHit()) return std::nullopt;
        auto* reference = geometry ? RE::TESObjectREFR::FindReferenceFor3D(geometry) : nullptr;
        return CollisionHit{reference && Usable(*reference) ? reference->GetHandle() : RE::ObjectRefHandle{}, pick.GetHitFraction() * length};
    }
}
