#include "CameraFovController.h"

#include "DevToolsSettings.h"

#include <cmath>

namespace fusiontools {
    static_assert(CameraFovController::kFieldCount == DevToolsSettings::kCameraFovCount);

    namespace {
        constexpr auto kAimSettingKey = "f3rdPersonAimFOV:Camera";
        constexpr auto kViewmodelSettingKey = "fDefault1stPersonFOV:Display";

        constexpr std::array<std::string_view, CameraFovController::kFieldCount> kKeys{
            "firstPerson",
            "thirdPerson",
            "thirdPersonAim",
            "firstPersonPowerArmor",
            "thirdPersonPowerArmor",
            "viewmodel",
        };

        constexpr std::array<std::string_view, CameraFovController::kFieldCount> kLabels{
            "1st Person FOV",
            "3rd Person FOV",
            "3rd Person Aiming FOV",
            "1st Person Power Armor FOV",
            "3rd Person Power Armor FOV",
            "Viewmodel / Gun FOV",
        };

        // Used only until the first camera update captures the live values.
        constexpr std::array<float, CameraFovController::kFieldCount> kFallbackVanilla{
            70.0f, 70.0f, 70.0f, 70.0f, 70.0f, 80.0f
        };

        bool PlausibleFOV(float a_value)
        {
            return a_value > 1.0f && a_value < 179.0f;
        }

        RE::Setting* FindFloatSetting(std::string_view a_key)
        {
            RE::Setting* setting = nullptr;
            if (auto* collection = RE::INISettingCollection::GetSingleton()) {
                setting = collection->GetSetting(a_key);
            }
            if (!setting) {
                if (auto* collection = RE::INIPrefSettingCollection::GetSingleton()) {
                    setting = collection->GetSetting(a_key);
                }
            }
            return setting && setting->GetType() == RE::Setting::SETTING_TYPE::kFloat ? setting : nullptr;
        }

        nlohmann::json Result(std::string a_action, bool a_success, std::string a_message)
        {
            return {
                { "action", std::move(a_action) },
                { "success", a_success },
                { "message", std::move(a_message) },
            };
        }
    }

    CameraFovController& CameraFovController::Get()
    {
        static CameraFovController instance;
        return instance;
    }

    void CameraFovController::Tick()
    {
        auto* camera = RE::PlayerCamera::GetSingleton();
        if (!camera || !CaptureVanilla(*camera)) {
            return;
        }
        if (!DevToolsSettings::Get().CameraFovOverride()) {
            if (applied_) {
                RestoreVanilla(*camera);
            }
            return;
        }
        ApplyDirectFields(*camera);

        const auto context = ResolveContext(*camera);
        if (context == Context::kUntracked) {
            return;
        }
        const auto target = Effective(ContextField(context));
        if (context != appliedContext_ || target != appliedWorldFOV_) {
            camera->worldFOV = target;
            appliedContext_ = context;
            appliedWorldFOV_ = target;
            applied_ = true;
        }
    }

    bool CameraFovController::CaptureVanilla(RE::PlayerCamera& a_camera)
    {
        if (vanillaCaptured_.load(std::memory_order_acquire)) {
            return true;
        }
        if (!PlausibleFOV(a_camera.worldFOV)) {
            return false;
        }
        aimSetting_ = FindFloatSetting(kAimSettingKey);
        viewmodelSetting_ = FindFloatSetting(kViewmodelSettingKey);

        const auto world = a_camera.worldFOV;
        auto viewmodel = a_camera.firstPersonFOV;
        if (!PlausibleFOV(viewmodel)) {
            viewmodel = viewmodelSetting_ ? viewmodelSetting_->GetFloat() :
                                            kFallbackVanilla[static_cast<std::size_t>(Field::kViewmodel)];
        }
        auto aim = aimSetting_ ? aimSetting_->GetFloat() : world;
        if (!PlausibleFOV(aim)) {
            aim = world;
        }

        const std::array<float, kFieldCount> captured{ world, world, aim, world, world, viewmodel };
        for (std::size_t index = 0; index < kFieldCount; ++index) {
            vanilla_[index].store(captured[index], std::memory_order_relaxed);
        }
        vanillaCaptured_.store(true, std::memory_order_release);
        REX::INFO(
            "FusionTools camera FOV baseline captured: world={} viewmodel={} thirdPersonAim={} ({}, {})",
            world,
            viewmodel,
            aim,
            aimSetting_ ? std::format("{} present", kAimSettingKey) :
                          std::format("{} not found", kAimSettingKey),
            viewmodelSetting_ ? std::format("{} present", kViewmodelSettingKey) :
                                std::format("{} not found", kViewmodelSettingKey));
        return true;
    }

    void CameraFovController::RestoreVanilla(RE::PlayerCamera& a_camera)
    {
        const auto world = Vanilla(Field::kFirstPerson);
        const auto viewmodel = Vanilla(Field::kViewmodel);
        const auto aim = Vanilla(Field::kThirdPersonAim);
        a_camera.worldFOV = world;
        a_camera.firstPersonFOV = viewmodel;
        if (viewmodelSetting_) {
            viewmodelSetting_->SetFloat(viewmodel);
        }
        if (aimSetting_) {
            aimSetting_->SetFloat(aim);
        }
        appliedContext_ = Context::kNone;
        appliedWorldFOV_ = 0.0f;
        appliedAimFOV_ = 0.0f;
        appliedViewmodelFOV_ = 0.0f;
        applied_ = false;
    }

    void CameraFovController::ApplyDirectFields(RE::PlayerCamera& a_camera)
    {
        const auto aim = Effective(Field::kThirdPersonAim);
        if (aimSetting_ && aim != appliedAimFOV_) {
            aimSetting_->SetFloat(aim);
            appliedAimFOV_ = aim;
            applied_ = true;
        }
        const auto viewmodel = Effective(Field::kViewmodel);
        if (viewmodel != appliedViewmodelFOV_) {
            a_camera.firstPersonFOV = viewmodel;
            if (viewmodelSetting_) {
                viewmodelSetting_->SetFloat(viewmodel);
            }
            appliedViewmodelFOV_ = viewmodel;
            applied_ = true;
        }
    }

    CameraFovController::Context CameraFovController::ResolveContext(const RE::PlayerCamera& a_camera)
    {
        const auto* current = a_camera.currentState.get();
        if (!current) {
            return Context::kUntracked;
        }
        const auto firstPerson = current == a_camera.cameraStates[RE::CameraState::kFirstPerson].get();
        if (!firstPerson && current != a_camera.cameraStates[RE::CameraState::k3rdPerson].get()) {
            return Context::kUntracked;
        }
        if (RE::PowerArmor::PlayerInPowerArmor()) {
            return firstPerson ? Context::kFirstPersonPowerArmor : Context::kThirdPersonPowerArmor;
        }
        return firstPerson ? Context::kFirstPerson : Context::kThirdPerson;
    }

    CameraFovController::Field CameraFovController::ContextField(Context a_context)
    {
        switch (a_context) {
            case Context::kFirstPersonPowerArmor:
                return Field::kFirstPersonPowerArmor;
            case Context::kThirdPerson:
                return Field::kThirdPerson;
            case Context::kThirdPersonPowerArmor:
                return Field::kThirdPersonPowerArmor;
            default:
                return Field::kFirstPerson;
        }
    }

    std::optional<CameraFovController::Field> CameraFovController::FieldFromKey(std::string_view a_key)
    {
        for (std::size_t index = 0; index < kFieldCount; ++index) {
            if (kKeys[index] == a_key) {
                return static_cast<Field>(index);
            }
        }
        return std::nullopt;
    }

    float CameraFovController::Vanilla(Field a_field) const
    {
        const auto index = static_cast<std::size_t>(a_field);
        return vanillaCaptured_.load(std::memory_order_acquire) ?
                   vanilla_[index].load(std::memory_order_relaxed) :
                   kFallbackVanilla[index];
    }

    float CameraFovController::Effective(Field a_field) const
    {
        const auto stored = DevToolsSettings::Get().CameraFov(static_cast<std::size_t>(a_field));
        return stored > 0.0f ? stored : Vanilla(a_field);
    }

    nlohmann::json CameraFovController::BuildState() const
    {
        auto fields = nlohmann::json::array();
        for (std::size_t index = 0; index < kFieldCount; ++index) {
            const auto field = static_cast<Field>(index);
            const auto stored = DevToolsSettings::Get().CameraFov(index);
            fields.push_back({
                { "key", kKeys[index] },
                { "label", kLabels[index] },
                { "value", Effective(field) },
                { "vanilla", Vanilla(field) },
                { "custom", stored > 0.0f },
            });
        }
        return {
            { "action", "requestCameraFov" },
            { "success", true },
            { "enabled", DevToolsSettings::Get().CameraFovOverride() },
            { "captured", vanillaCaptured_.load(std::memory_order_acquire) },
            { "minimum", kMinimumFOV },
            { "maximum", kMaximumFOV },
            { "fields", std::move(fields) },
        };
    }

    nlohmann::json CameraFovController::SetEnabled(bool a_enabled)
    {
        DevToolsSettings::Get().SetCameraFovOverride(a_enabled);
        return Result(
            "setCameraFov",
            true,
            a_enabled ? "FOV override enabled" : "FOV override disabled, vanilla values restored");
    }

    nlohmann::json CameraFovController::SetField(std::string_view a_key, float a_value)
    {
        const auto field = FieldFromKey(a_key);
        if (!field) {
            return Result("setCameraFov", false, "Unknown FOV field");
        }
        if (!std::isfinite(a_value)) {
            return Result("setCameraFov", false, "FOV must be a finite number");
        }
        const auto clamped = std::clamp(a_value, kMinimumFOV, kMaximumFOV);
        DevToolsSettings::Get().SetCameraFov(static_cast<std::size_t>(*field), clamped);
        return Result(
            "setCameraFov",
            true,
            std::format("{} set to {:.0f}", kLabels[static_cast<std::size_t>(*field)], clamped));
    }

    nlohmann::json CameraFovController::ResetToVanilla()
    {
        for (std::size_t index = 0; index < kFieldCount; ++index) {
            DevToolsSettings::Get().SetCameraFov(index, 0.0f);
        }
        return Result("setCameraFov", true, "FOV values reset to vanilla");
    }
}
