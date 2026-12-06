#pragma once

// Vendored F4FS public ABI: include/f4fs/MaterialInfoAPI.h.

#include <cstdint>

namespace f4fs::materialinfo {
    inline constexpr std::uint32_t kPBR = 1, kEmitEnabled = 2, kTerrain = 4;

    struct MaterialInfoV1 {
        std::uint32_t size;
        std::uint32_t flags;
        const char* shaderFamily;
        const char* reflectance;
        const char* lightingMap;
        const char* smoothSpec;
        const char* flow;
        const char* distanceFieldAlpha;
        const char* glassRoughnessScratch;
        const char* glassDirtOverlay;
    };

    // Strings are borrowed only for the synchronous callback. No engine objects are dereferenced.
    using WriteFn = bool (*)(const MaterialInfoV1*, void*) noexcept;
    // Resolve F4FS_QueryMaterialInfoV1 from an already-loaded F4FS.dll.
    using QueryFn = bool (*)(const void* textureSet, const char* liveDiffuse, WriteFn, void*) noexcept;

    // How a V2 answer was found. The engine draws copies of a material whose texture set the
    // registry never saw, so the texture set alone misses materials F4FS still shades.
    enum class MatchV2 : std::uint32_t {
        kTextureSet = 1,
        // The material file the live draw binding was made from.
        kLiveBinding = 2,
        // The caller's material path (a lighting property's name is its BGSM).
        kPath = 3,
    };

    // Set in MaterialInfoV2::binding.
    inline constexpr std::uint32_t kBindingPresent = 1, kBindingSeatHolds = 2;

    struct MaterialQueryV2 {
        std::uint32_t size;
        const void* textureSet;
        // BSLightingShaderMaterialBase*, the key of F4FS's draw binding. Never dereferenced.
        const void* material;
        const char* materialPath;
        const char* liveDiffuse;
        // Bit pattern of the live material's specularColorScale: a draw binding routes a draw only
        // while the material still wears its sentinel there.
        std::uint32_t liveSpecularBits;
    };

    struct MaterialInfoV2 {
        std::uint32_t size;
        MaterialInfoV1 info;
        MatchV2 match;
        std::uint32_t binding;
        // The registry key that answered: a material path, or empty for a texture-set match.
        const char* matchedPath;
        // The source of the live draw binding, when there is one.
        const char* bindingPath;
        const char* bindingShader;
    };

    using WriteV2Fn = bool (*)(const MaterialInfoV2*, void*) noexcept;
    // Resolve F4FS_QueryMaterialInfoV2. Returns false when no key resolves a material.
    using QueryV2Fn = bool (*)(const MaterialQueryV2*, WriteV2Fn, void*) noexcept;
}
