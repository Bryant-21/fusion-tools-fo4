#pragma once

#include <F4FS/MaterialInfoAPI.h>
#include <nlohmann/json.hpp>

namespace fusiontools {
    inline nlohmann::json F4FSMaterialInfoJson(const f4fs::materialinfo::MaterialInfoV1& info) {
        using namespace f4fs::materialinfo;
        auto textures = nlohmann::json::object();
        for (const auto& [name, path] : {
            std::pair{"reflectance", info.reflectance}, {"lightingMap", info.lightingMap},
            {"smoothSpec", info.smoothSpec}, {"flow", info.flow},
            {"distanceFieldAlpha", info.distanceFieldAlpha},
            {"glassRoughnessScratch", info.glassRoughnessScratch}, {"glassDirtOverlay", info.glassDirtOverlay}}) {
            if (path && *path) textures[name] = path;
        }
        return {{"schemaVersion", 1}, {"source", "F4FS BGSM/BGEM registry"},
            {"shaderFamily", info.shaderFamily ? info.shaderFamily : ""},
            {"authoredPBR", (info.flags & kPBR) != 0}, {"emitEnabled", (info.flags & kEmitEnabled) != 0},
            {"terrain", (info.flags & kTerrain) != 0}, {"textures", std::move(textures)}};
    }

    inline nlohmann::json QueryF4FSMaterialInfo(f4fs::materialinfo::QueryFn query,
        const void* textureSet, const char* diffuse) {
        nlohmann::json result;
        if (!query) return result;
        const auto writer = [](const f4fs::materialinfo::MaterialInfoV1* info, void* context) noexcept {
            if (!info || info->size != sizeof(*info)) return false;
            try {
                *static_cast<nlohmann::json*>(context) = F4FSMaterialInfoJson(*info);
                return true;
            } catch (...) { return false; }
        };
        if (!query(textureSet, diffuse, writer, &result)) return nullptr;
        return result;
    }

    inline const char* F4FSMatchName(f4fs::materialinfo::MatchV2 match) {
        using f4fs::materialinfo::MatchV2;
        switch (match) {
        case MatchV2::kTextureSet: return "textureSet";
        case MatchV2::kLiveBinding: return "liveBinding";
        case MatchV2::kPath: return "path";
        }
        return "unknown";
    }

    inline nlohmann::json QueryF4FSMaterialInfoV2(f4fs::materialinfo::QueryV2Fn query,
        const f4fs::materialinfo::MaterialQueryV2& request) {
        nlohmann::json result;
        if (!query) return result;
        const auto writer = [](const f4fs::materialinfo::MaterialInfoV2* info, void* context) noexcept {
            if (!info || info->size != sizeof(*info) || info->info.size != sizeof(info->info)) return false;
            try {
                using namespace f4fs::materialinfo;
                auto json = F4FSMaterialInfoJson(info->info);
                json["schemaVersion"] = 2;
                json["match"] = F4FSMatchName(info->match);
                if (info->matchedPath && *info->matchedPath) json["matchedPath"] = info->matchedPath;
                json["drawBinding"] = {{"present", (info->binding & kBindingPresent) != 0},
                    {"seatHolds", (info->binding & kBindingSeatHolds) != 0}};
                if (info->bindingPath && *info->bindingPath) json["drawBinding"]["path"] = info->bindingPath;
                if (info->bindingShader && *info->bindingShader) json["drawBinding"]["shader"] = info->bindingShader;
                *static_cast<nlohmann::json*>(context) = std::move(json);
                return true;
            } catch (...) { return false; }
        };
        if (!query(&request, writer, &result)) return nullptr;
        return result;
    }
}
