#include "pch.h"

#include "FilmCamera.h"

#include "DevToolsSettings.h"
#include "FilmCameraRules.h"
#include "GameIDs.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <utility>

namespace fusiontools::FilmCamera {
    namespace {
        constexpr float kGroundClearance = 40.0F;
        // The camera follows bumps in the player's height this slowly, and jumps with them past kCut (a door, a teleport).
        constexpr float kHeightSeconds = 0.12F, kCut = 150.0F;

        std::atomic_int g_shot{ kOff };
        std::atomic<float> g_round{}, g_up{}, g_away{};
        std::atomic_bool g_unsaved{};
        // The drawn camera while it is moved, and its own place on its parent.
        RE::NiCamera* g_moved{};
        RE::NiTransform g_rest;
        float g_eyeHeight{};
        std::chrono::steady_clock::time_point g_last;

        bool Films(const RE::TESCameraState& state) {
            return state.id == RE::CameraStates::k3rdPerson || state.id == RE::CameraStates::kMount;
        }

        std::optional<float> LandHeight(const Point& at) {
            static REL::Relocation<bool (*)(RE::TES*, const RE::NiPoint3*, float*)> landHeight{ ids::TES::GetLandHeight };
            auto* tes = RE::TES::GetSingleton();
            const RE::NiPoint3 point{ at.x, at.y, at.z };
            float height{};
            return tes && landHeight(tes, &point, &height) ? std::optional{ height } : std::nullopt;
        }

        // Rows: the image of the camera root's right, forward and up.
        RE::NiMatrix3 Axes(float yaw, float pitch) {
            const float sy = std::sin(yaw), cy = std::cos(yaw), sp = std::sin(pitch), cp = std::cos(pitch);
            return { cy, -sy, 0.0F, 0.0F, sy * cp, cy * cp, -sp, 0.0F, sy * sp, cy * sp, cp, 0.0F };
        }

        void Adjust(std::size_t shot, float seconds) {
            const float round = g_round.exchange(0.0F), up = g_up.exchange(0.0F), away = g_away.exchange(0.0F);
            if (round == 0.0F && up == 0.0F && away == 0.0F) return;
            auto& settings = DevToolsSettings::Get();
            settings.SetFilmShot(shot, Adjusted(settings.FilmShot(shot), round, up, away, seconds));
            g_unsaved = true;
        }

        std::optional<Pose> Place(const RE::NiAVObject& root, const RE::ThirdPersonState& third, std::size_t shot, float seconds) {
            auto* player = RE::PlayerCharacter::GetSingleton();
            const auto* body = player ? player->Get3D(false) : nullptr;
            if (!body || !third.thirdPersonCameraObj) return std::nullopt;
            const auto& feet = body->world.translate;
            Point eye{ feet.x, feet.y, feet.z + third.thirdPersonCameraObj->local.translate.z * body->world.scale };

            // Walls behind the player pull the shown camera in; they are not in the way of another shot.
            const auto& free = third.preCollisionTranslation;
            const auto& from = free == RE::NiPoint3::ZERO ? root.world.translate : free;
            const float reach = std::hypot(from.x - eye.x, from.y - eye.y, from.z - eye.z);
            const auto& forward = root.world.rotate[1];

            const float step = eye.z - g_eyeHeight;
            g_eyeHeight = !g_moved || std::abs(step) > kCut ? eye.z : g_eyeHeight + step * (1.0F - std::exp(-seconds / kHeightSeconds));
            const auto under = LandHeight(eye);
            const bool outside = under && *under <= eye.z;  // under the land (a tunnel) it is a roof, not a floor
            eye.z = g_eyeHeight;

            const auto pose = Stand(DevToolsSettings::Get().FilmShot(shot), eye, std::atan2(forward.x, forward.y), reach);
            const auto land = outside ? LandHeight(pose.at) : std::nullopt;
            return land ? Above(pose, eye, *land + kGroundClearance) : pose;
        }
    }

    int Shot() { return DevToolsSettings::Get().FilmCameraEnabled() ? g_shot.load(std::memory_order_relaxed) : kOff; }

    void SetShot(int shot) {
        g_shot.store(shot >= 0 && shot < static_cast<int>(kShotNames.size()) ? shot : kOff, std::memory_order_relaxed);
        REX::INFO("FusionTools film camera: {}", Shot() == kOff ? "off" : kShotNames[static_cast<std::size_t>(Shot())]);
    }

    void Push(float round, float up, float away) {
        if (round != 0.0F) g_round = round;
        if (up != 0.0F) g_up = up;
        if (away != 0.0F) g_away = away;
    }

    void ResetShot() {
        if (const int shot = Shot(); shot != kOff) {
            DevToolsSettings::Get().SetFilmShot(static_cast<std::size_t>(shot), kDefaults[static_cast<std::size_t>(shot)]);
            g_unsaved = true;
        }
    }

    void Release() {
        // Not while filming: the write could cost a frame.
        if (g_unsaved.exchange(false)) DevToolsSettings::Get().SaveFilmShots();
        auto* view = std::exchange(g_moved, nullptr);
        if (!view || view != RE::Main::WorldRootCamera()) return;
        view->local = g_rest;
        RE::NiUpdateData update;
        view->Update(update);
    }

    void Tick(RE::PlayerCamera& camera) {
        const int shot = Shot();
        const auto* root = camera.cameraRoot.get();
        const auto* state = camera.currentState.get();
        if (shot == kOff || !root || !state || !Films(*state)) return Release();
        auto* view = RE::Main::WorldRootCamera();
        if (!view || view->parent != root) return Release();

        const auto now = std::chrono::steady_clock::now();
        const float seconds = std::min(std::chrono::duration<float>(now - std::exchange(g_last, now)).count(), 0.1F);
        Adjust(static_cast<std::size_t>(shot), seconds);
        const auto pose = Place(*root, static_cast<const RE::ThirdPersonState&>(*state), static_cast<std::size_t>(shot), seconds);
        if (!pose) return Release();
        if (g_moved != view) {
            g_rest = view->local;
            g_moved = view;
        }
        const auto& parent = root->world;
        view->local.rotate = g_rest.rotate * Axes(pose->yaw, pose->pitch) * parent.rotate.Transpose();
        view->local.translate = parent.rotate * (RE::NiPoint3{ pose->at.x, pose->at.y, pose->at.z } - parent.translate);
        RE::NiUpdateData update;
        view->Update(update);
    }
}
