#pragma once

#include "pch.h"

#include <array>

namespace fusiontools {
    class CameraFovController {
    public:
        enum class Field : std::size_t {
            kFirstPerson = 0,
            kThirdPerson,
            kThirdPersonAim,
            kFirstPersonPowerArmor,
            kThirdPersonPowerArmor,
            kViewmodel,
            kTotal
        };

        static constexpr std::size_t kFieldCount = static_cast<std::size_t>(Field::kTotal);
        static constexpr float kMinimumFOV = 50.0f;
        static constexpr float kMaximumFOV = 130.0f;

        static CameraFovController& Get();

        void Tick();

        [[nodiscard]] nlohmann::json BuildState() const;
        [[nodiscard]] nlohmann::json SetEnabled(bool a_enabled);
        [[nodiscard]] nlohmann::json SetField(std::string_view a_key, float a_value);
        [[nodiscard]] nlohmann::json ResetToVanilla();

    private:
        enum class Context {
            kNone,
            kUntracked,
            kFirstPerson,
            kFirstPersonPowerArmor,
            kThirdPerson,
            kThirdPersonPowerArmor,
        };

        CameraFovController() = default;

        bool CaptureVanilla(RE::PlayerCamera& a_camera);
        void RestoreVanilla(RE::PlayerCamera& a_camera);
        void ApplyDirectFields(RE::PlayerCamera& a_camera);

        [[nodiscard]] float Effective(Field a_field) const;
        [[nodiscard]] float Vanilla(Field a_field) const;

        [[nodiscard]] static Context ResolveContext(const RE::PlayerCamera& a_camera);
        [[nodiscard]] static Field ContextField(Context a_context);
        [[nodiscard]] static std::optional<Field> FieldFromKey(std::string_view a_key);

        std::array<std::atomic<float>, kFieldCount> vanilla_{};
        std::atomic_bool vanillaCaptured_{ false };

        // Render thread only.
        RE::Setting* aimSetting_{ nullptr };
        RE::Setting* viewmodelSetting_{ nullptr };
        Context appliedContext_{ Context::kNone };
        bool applied_{ false };
        float appliedWorldFOV_{ 0.0f };
        float appliedAimFOV_{ 0.0f };
        float appliedViewmodelFOV_{ 0.0f };
    };
}
