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
        // callee (NG 2214291) that has no OG id, so the two runtimes take different paths.
        inline constexpr REL::ID VisitActiveGraphContourKeyOG{ 1169969 };
    }

    // A module-relative address measured on each supported runtime, for call sites and other
    // addresses that have no Address Library id. Valid only on OG 1.10.163 and AE 1.11.221.
    struct RuntimeRva {
        std::uintptr_t og;
        std::uintptr_t ae;
        operator std::uintptr_t() const { return REX::FModule::IsRuntimeOG() ? og : ae; }
    };

    [[nodiscard]] inline bool IsPathing(RE::Actor* a_actor)
    {
        static REL::Relocation<bool (*)(RE::Actor*)> func{ RE::ID::Actor::IsPathing };
        return func(a_actor);
    }

    inline void EnableGodMode()
    {
        static REL::Relocation<void (*)(bool)> func{ PlayerCharacter::SetGodMode };
        func(true);
    }
}
