#pragma once

// Address Library IDs missing or wrong in upstream commonlibf4. Kept here so the submodule stays on
// an upstream commit that fresh clones can fetch.
namespace fusiontools::ids {
    namespace Console {
        // Console::spNonRefPick3D; see re/console_geometry_pick.md.
        inline constexpr REL::VariantID NonRefPick3D{ 1533513, 2701394 };
        // Static; the vanilla click pick (NiPick at the menu cursor). 1.10.163 / 1.11.221 address library.
        inline constexpr REL::VariantID CalculateConsolePickRefs{ 46678, 2248549 };
        // The iConsoleSelectedRefColor:Menu Setting that SetCurrentPickREFR tints with.
        inline constexpr REL::VariantID SelectedRefColor{ 1494480, 2664725 };
    }

    namespace PlayerCharacter {
        // Static SetGodMode(bool), not a toggle; see re/auto_god_mode.md.
        inline constexpr REL::VariantID SetGodMode{ 593915, 2232985 };
    }

    namespace TES {
        // ToggleCollision flips CollisionDisabled (1 = off) and the world's own flag; `tcl` with no reference calls it.
        inline constexpr REL::VariantID ToggleCollision{ 551325, 2192101 };
        inline constexpr REL::VariantID CollisionDisabled{ 1206662, 4796317 };
    }

    // CameraUpdateHook (camera FOV, dialogue camera trace); see re/dialogue_camera.md.
    namespace PlayerCamera {
        inline constexpr REL::VariantID UpdateCamera{ 779851, 2248327 };
    }
    namespace BGSCameraShot {
        // BGSCameraShot::rContext, a pointer to the one BGSCameraShotContext every camera shot runs in.
        inline constexpr REL::VariantID Context{ 1982, 2661785 };
    }
    namespace DialogueCameraState {
        // File statics of DialogueCameraState.cpp.
        inline constexpr REL::VariantID PlayerForceResponseDelayTimer{ 546747, 2663480 };
        inline constexpr REL::VariantID SkipShortLineCameraTime{ 430957, 4800990 };
        inline constexpr REL::VariantID CurrentResponse{ 268134, 4801007 };
    }
    namespace AIProcess {
        inline constexpr REL::VariantID GetFaceAnimationData{ 557396, 2232299 };
        // Returns the handle through a hidden result pointer.
        inline constexpr REL::VariantID GetCurrentHeadTrackTarget{ 940055, 2231966 };
    }

    namespace BSAnimationGraphManager {
        // OG only: VisitActiveGraph<GetActiveContourFromHolder lambda>. AE merged that lambda into one
        // callee that has no OG id, so the two runtimes take different paths.
        inline constexpr REL::ID VisitActiveGraphContourKeyOG{ 1169969 };
        inline constexpr REL::ID ContourKeyAE{ 2214291 };
    }

    namespace MemoryManager {
        // Size(const void*): the usable size of an engine heap block. AE inlines it into Reallocate; this AE id
        // is the copy bhkThreadMemorySource::getAllocatedSize tail-calls.
        inline constexpr REL::VariantID Size{ 1453698, 2267858 };
    }

    // A call site or other address with no Address Library id of its own: the enclosing function's
    // { OG, AE } ids plus the offset into it on each runtime. An id of 0 means the runtime has no such site.
    struct RuntimeRva {
        REL::ID function;
        std::uintptr_t ogOffset{ 0 };
        std::uintptr_t aeOffset{ 0 };
        operator std::uintptr_t() const
        {
            return function.id() == 0 ? 0 : function.offset() + (REX::FModule::IsRuntimeOG() ? ogOffset : aeOffset);
        }
    };

    // A probe id missing from the runtime's Address Library is fatal, so the probes skip NG and AE before 1.11.221;
    // each hook site's byte gate still refuses a function whose layout moved.
    [[nodiscard]] inline bool CallSitesMeasured()
    {
        const auto runtime = REX::FModule::GetExecutingModule().GetFileVersion();
        return runtime == F4SE::RUNTIME_1_10_163 || runtime >= F4SE::RUNTIME_1_11_221;
    }

    [[nodiscard]] inline std::size_t AllocatedSize(const void* a_block)
    {
        static REL::Relocation<std::size_t (*)(RE::MemoryManager*, const void*)> func{ MemoryManager::Size };
        return func(&RE::MemoryManager::GetSingleton(), a_block);
    }

    [[nodiscard]] inline bool IsPathing(RE::Actor* a_actor)
    {
        static REL::Relocation<bool (*)(RE::Actor*)> func{ RE::ID::Actor::IsPathing };
        return func(a_actor);
    }

    [[nodiscard]] inline bool CollisionEnabled()
    {
        static REL::Relocation<bool*> disabled{ TES::CollisionDisabled };
        return !*disabled;
    }

    inline void ToggleCollision()
    {
        static REL::Relocation<void (*)(RE::TES*)> func{ TES::ToggleCollision };
        func(RE::TES::GetSingleton());
    }

    inline void EnableGodMode()
    {
        static REL::Relocation<void (*)(bool)> func{ PlayerCharacter::SetGodMode };
        func(true);
    }
}
