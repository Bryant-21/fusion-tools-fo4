#include "PlayerLandProbe.h"
#include "GameText.h"

#include "pch.h"

#include <RE/B/BGSMaterialType.h>
#include <RE/B/BGSTextureSet.h>
#include <RE/C/ConsoleLog.h>
#include <RE/T/TESLandTexture.h>
#include <RE/T/TESObjectCELL.h>
#include <RE/T/TESObjectLAND.h>

#include <array>
#include <cmath>

namespace fusiontools {
    namespace {
        constexpr float kCellSize = 4096.0f;
        constexpr float kLandSquareSize = kCellSize / 32.0f;
        constexpr std::size_t kRenderedOverlayCount = 5;
        constexpr std::array<const char*, 4> kQuadrantNames{ "BL", "BR", "TL", "TR" };
        constexpr std::array<int, 4> kCkQuadrantNumbers{ 1, 2, 3, 4 };
        struct CoordinateProbe {
            std::int32_t cellX{};
            std::int32_t cellY{};
            float localX{};
            float localY{};
            int cellSquareX{};
            int cellSquareY{};
            int quadrantX{};
            int quadrantY{};
            int quadrant{};
            int quadrantSquareX{};
            int quadrantSquareY{};
            int denseSampleX{};
            int denseSampleY{};
            int quadrantDenseSampleX{};
            int quadrantDenseSampleY{};
            float squareFractionX{};
            float squareFractionY{};
            const char* triangle{};
            std::array<int, 3> vertices{};
            std::array<float, 3> barycentric{};
        };

        void Emit(const std::string& a_line)
        {
            REX::INFO("{}", a_line);
            if (auto* console = RE::ConsoleLog::GetSingleton()) {
                console->PrintLine("%s", a_line.c_str());
            }
        }

        std::string PluginName(const RE::TESForm* a_form)
        {
            if (!a_form) {
                return "";
            }
            const auto* file = a_form->GetFile(0);
            return file ? std::string(file->GetFilename()) : "<dynamic>";
        }

        std::string FormLabel(const RE::TESForm* a_form)
        {
            if (!a_form) {
                return "<none>";
            }
            auto editorID = SafeText(a_form->GetFormEditorID());
            if (editorID.empty()) {
                editorID = SafeText(a_form->GetFormTypeString());
            }
            return std::format("{} (0x{:08X}, {})", editorID, a_form->GetFormID(), PluginName(a_form));
        }

        std::string TexturePath(const RE::BGSTextureSet* a_textureSet, std::size_t a_index)
        {
            if (!a_textureSet || a_index >= std::size(a_textureSet->textures)) {
                return "";
            }
            return SafeText(a_textureSet->textures[a_index].textureName.c_str());
        }

        std::string LandFlags(const RE::TESObjectLAND* a_land)
        {
            if (!a_land) {
                return "none";
            }

            using Flag = RE::OBJ_LAND::LAND;
            std::string result;
            const auto append = [&](std::string_view a_name) {
                if (!result.empty()) {
                    result += '|';
                }
                result += a_name;
            };
            if (a_land->data.flags.any(Flag::kHeightAltered)) append("height");
            if (a_land->data.flags.any(Flag::kCLRAltered)) append("color");
            if (a_land->data.flags.any(Flag::kTexAltered)) append("texture");
            if (a_land->data.flags.any(Flag::kLoaded)) append("loaded");
            if (a_land->data.flags.any(Flag::kGoodNormals)) append("normals");
            if (a_land->data.flags.any(Flag::kHiResHeightfield)) append("hires-height");
            if (a_land->data.flags.any(Flag::kRemapped)) append("remapped");
            return result.empty() ? "none" : result;
        }

        CoordinateProbe MakeCoordinateProbe(
            const RE::NiPoint3& a_position,
            const RE::TESObjectCELL* a_cell)
        {
            CoordinateProbe result;
            if (const auto* coordinates = a_cell ? a_cell->GetCoordinates() : nullptr) {
                result.cellX = coordinates->cellX;
                result.cellY = coordinates->cellY;
            } else {
                result.cellX = static_cast<std::int32_t>(std::floor(a_position.x / kCellSize));
                result.cellY = static_cast<std::int32_t>(std::floor(a_position.y / kCellSize));
            }

            result.localX = std::clamp(
                a_position.x - static_cast<float>(result.cellX) * kCellSize, 0.0f, kCellSize);
            result.localY = std::clamp(
                a_position.y - static_cast<float>(result.cellY) * kCellSize, 0.0f, kCellSize);
            result.cellSquareX = std::clamp(
                static_cast<int>(std::floor(result.localX / kLandSquareSize)), 0, 31);
            result.cellSquareY = std::clamp(
                static_cast<int>(std::floor(result.localY / kLandSquareSize)), 0, 31);
            result.quadrantX = result.cellSquareX >= 16 ? 1 : 0;
            result.quadrantY = result.cellSquareY >= 16 ? 1 : 0;
            result.quadrant = result.quadrantY * 2 + result.quadrantX;
            result.quadrantSquareX = result.cellSquareX - result.quadrantX * 16;
            result.quadrantSquareY = result.cellSquareY - result.quadrantY * 16;
            result.denseSampleX = std::clamp(
                static_cast<int>(std::lround(result.localX / kCellSize * 128.0f)), 0, 128);
            result.denseSampleY = std::clamp(
                static_cast<int>(std::lround(result.localY / kCellSize * 128.0f)), 0, 128);
            result.quadrantDenseSampleX = result.denseSampleX - result.quadrantX * 64;
            result.quadrantDenseSampleY = result.denseSampleY - result.quadrantY * 64;

            const auto squareOriginX = static_cast<float>(result.cellSquareX) * kLandSquareSize;
            const auto squareOriginY = static_cast<float>(result.cellSquareY) * kLandSquareSize;
            result.squareFractionX = std::clamp(
                (result.localX - squareOriginX) / kLandSquareSize, 0.0f, 1.0f);
            result.squareFractionY = std::clamp(
                (result.localY - squareOriginY) / kLandSquareSize, 0.0f, 1.0f);

            const auto bottomLeft = result.quadrantSquareY * 17 + result.quadrantSquareX;
            const auto bottomRight = bottomLeft + 1;
            const auto topLeft = (result.quadrantSquareY + 1) * 17 + result.quadrantSquareX;
            const auto topRight = topLeft + 1;
            if (result.squareFractionY > result.squareFractionX) {
                result.triangle = "upper-left";
                result.vertices = { bottomLeft, topRight, topLeft };
                result.barycentric = {
                    1.0f - result.squareFractionY,
                    result.squareFractionX,
                    result.squareFractionY - result.squareFractionX,
                };
            } else {
                result.triangle = "lower-right";
                result.vertices = { bottomLeft, bottomRight, topRight };
                result.barycentric = {
                    1.0f - result.squareFractionX,
                    result.squareFractionX - result.squareFractionY,
                    result.squareFractionY,
                };
            }
            return result;
        }

        float LayerWeightAtPoint(
            const RE::TESObjectLAND::LoadedLandData& a_loadedData,
            const CoordinateProbe& a_probe,
            std::size_t a_slot)
        {
            float result = 0.0f;
            for (std::size_t i = 0; i < a_probe.vertices.size(); ++i) {
                result += a_probe.barycentric[i] *
                    static_cast<float>(a_loadedData.percentArrays[a_probe.quadrant][a_probe.vertices[i]][a_slot]);
            }
            return result / 255.0f;
        }

        void EmitTexture(
            std::string_view a_source,
            const RE::TESLandTexture* a_texture,
            float a_weight,
            bool a_rendered)
        {
            Emit(std::format(
                "{}: LTEX={}  pointWeight={:.1f}%  rendered={}",
                a_source,
                FormLabel(a_texture),
                a_weight * 100.0f,
                a_rendered ? "yes" : "no"));

            if (!a_texture) {
                return;
            }
            const auto* textureSet = a_texture->textureSet;
            const auto materialName = a_texture->materialType ?
                SafeText(a_texture->materialType->materialName.c_str()) : "";
            Emit(std::format(
                "  TXST={}  diffuse='{}'  normal='{}'  material={}{}{}",
                FormLabel(textureSet),
                TexturePath(textureSet, 0),
                TexturePath(textureSet, 1),
                FormLabel(a_texture->materialType),
                materialName.empty() ? "" : " name='",
                materialName.empty() ? "" : std::format("{}'", materialName)));
        }
    }

    void PlayerLandProbe::Print()
    {
        Emit("======== FusionTools Player LAND Probe ========");

        auto* player = RE::PlayerCharacter::GetSingleton();
        if (!player) {
            Emit("Player is unavailable.");
            Emit("====================================================");
            return;
        }

        const auto position = player->GetPosition();
        auto* cell = player->GetParentCell();
        if (!cell) {
            Emit("Player has no parent CELL.");
            Emit("====================================================");
            return;
        }

        Emit(std::format("world=({:.2f}, {:.2f}, {:.2f})", position.x, position.y, position.z));
        Emit(std::format(
            "CELL={}  exterior={}  worldspace={}",
            FormLabel(cell),
            cell->IsExterior() ? "yes" : "no",
            FormLabel(cell->worldSpace)));
        if (!cell->IsExterior()) {
            Emit("Interior CELL: no LAND/BTXT/ATXT data is present.");
            Emit("====================================================");
            return;
        }

        const auto probe = MakeCoordinateProbe(position, cell);
        Emit(std::format(
            "grid=({}, {})  localInCell=({:.2f}, {:.2f})  CK Q{} [{}]",
            probe.cellX,
            probe.cellY,
            probe.localX,
            probe.localY,
            kCkQuadrantNumbers[probe.quadrant],
            kQuadrantNames[probe.quadrant]));
        Emit(std::format(
            "dense sample cell=({}, {})/128  quad=({}, {})/64",
            probe.denseSampleX,
            probe.denseSampleY,
            probe.quadrantDenseSampleX,
            probe.quadrantDenseSampleY));
        Emit(std::format(
            "LAND square cell=({}, {})/32  quad=({}, {})/16  frac=({:.4f}, {:.4f})",
            probe.cellSquareX,
            probe.cellSquareY,
            probe.quadrantSquareX,
            probe.quadrantSquareY,
            probe.squareFractionX,
            probe.squareFractionY));
        Emit(std::format(
            "triangle={} diag=BL->TR  VTXT vertices=[{}, {}, {}]  bary=({:.4f}, {:.4f}, {:.4f})",
            probe.triangle,
            probe.vertices[0],
            probe.vertices[1],
            probe.vertices[2],
            probe.barycentric[0],
            probe.barycentric[1],
            probe.barycentric[2]));

        const auto* land = cell->cellLand;
        if (!land) {
            Emit("CELL has no LAND record.");
            Emit("====================================================");
            return;
        }

        Emit(std::format("LAND={}  flags={}", FormLabel(land), LandFlags(land)));
        const auto* loadedData = land->loadedData;
        if (!loadedData) {
            Emit("LAND exists, but its runtime LoadedLandData is not available.");
            Emit("====================================================");
            return;
        }

        std::array<float, 3> heights{};
        float interpolatedHeight = 0.0f;
        for (std::size_t i = 0; i < probe.vertices.size(); ++i) {
            heights[i] = loadedData->heights[probe.quadrant * 289 + probe.vertices[i]];
            interpolatedHeight += probe.barycentric[i] * heights[i];
        }
        Emit(std::format(
            "loadedData cell=({}, {})  baseHeight={:.3f}  heightExtents=({:.3f}, {:.3f})  quadrant3D={}",
            loadedData->cellX,
            loadedData->cellY,
            loadedData->baseHeight,
            loadedData->heightExtends.x,
            loadedData->heightExtends.y,
            loadedData->geom[probe.quadrant] ? "loaded" : "missing"));
        Emit(std::format(
            "triangle loaded heights=({:.3f}, {:.3f}, {:.3f})  interpolated={:.3f}",
            heights[0],
            heights[1],
            heights[2],
            interpolatedHeight));

        std::array<float, 12> layerWeights{};
        float renderedLayerWeight = 0.0f;
        std::size_t presentLayerCount = 0;
        for (std::size_t slot = 0; slot < layerWeights.size(); ++slot) {
            layerWeights[slot] = LayerWeightAtPoint(*loadedData, probe, slot);
            if (slot < kRenderedOverlayCount) {
                renderedLayerWeight += layerWeights[slot];
            }
            if (loadedData->quadTextureArray[probe.quadrant][slot]) {
                ++presentLayerCount;
            }
        }

        const auto baseWeight = std::clamp(1.0f - renderedLayerWeight, 0.0f, 1.0f);
        EmitTexture(
            "BTXT base",
            loadedData->defQuadTexture[probe.quadrant],
            baseWeight,
            true);
        for (std::size_t slot = 0; slot < layerWeights.size(); ++slot) {
            const auto* texture = loadedData->quadTextureArray[probe.quadrant][slot];
            if (!texture) {
                continue;
            }
            EmitTexture(
                std::format("ATXT runtime slot {}", slot),
                texture,
                layerWeights[slot],
                slot < kRenderedOverlayCount);
        }
        Emit(std::format(
            "quadrant textures: BTXT={}  ATXT={}/12  FO4 rendered overlays=slots 0..4",
            loadedData->defQuadTexture[probe.quadrant] ? "present" : "missing",
            presentLayerCount));
        Emit("====================================================");
    }
}
