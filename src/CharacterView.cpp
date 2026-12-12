#include "pch.h"

#include "CharacterView.h"

#include <algorithm>
#include <cmath>
#include <utility>

namespace fusiontools::CharacterView {
    namespace {
        // Frames of plain third person after leaving first person: the switch dollies the camera out first.
        constexpr int kSettleFrames = 30;
        // Far and high enough to frame a standing character in power armor.
        constexpr float kDistance = 190.0F, kHeight = 72.0F;

        bool g_active{};
        bool g_restoreFirstPerson{};
        int g_settled{};
        RE::NiPointer<RE::NiAVObject> g_bone;

        RE::ThirdPersonState* AnimatedCamera(RE::PlayerCamera& camera) {
            return static_cast<RE::ThirdPersonState*>(camera.cameraStates[RE::CameraStates::kAnimated].get());
        }

        // The turn that puts the player in the middle of the strip, from the live projection (any FOV or aspect).
        float StripYaw() {
            auto* view = RE::Main::WorldRootCamera();
            if (!view) return 0.0F;
            RE::NiPoint3 eye, center, strip;
            view->ViewPointToRay(0.5F, 0.5F, &eye, &center);
            view->ViewPointToRay(1.0F - kStripWidth / 2, 0.5F, &eye, &strip);
            const float lengths = center.Length() * strip.Length();
            return lengths > 0.0F ? std::acos(std::clamp(center.Dot(strip) / lengths, -1.0F, 1.0F)) : 0.0F;
        }

        // The camera stays on the player's front axis, so they are seen face-on, and turns so they stand in the strip.
        void Pose(RE::NiAVObject& bone, float yaw) {
            const float c = std::cos(yaw), s = std::sin(yaw);
            // rows: the camera's axes in the player's space
            bone.local.rotate[0] = {-c, -s, 0.0F, 0.0F};
            bone.local.rotate[1] = {s, -c, 0.0F, 0.0F};
            bone.local.rotate[2] = {0.0F, 0.0F, 1.0F, 0.0F};
            bone.local.translate = {0.0F, kDistance, kHeight};
        }

        bool InState(const RE::PlayerCamera& camera, RE::CameraStates::CameraState state) {
            return camera.currentState && camera.currentState->id == state;
        }

        void Release(RE::PlayerCamera& camera) {
            g_settled = 0;
            if (const auto bone = std::exchange(g_bone, nullptr)) {
                auto* animated = AnimatedCamera(camera);
                if (animated && animated->animatedBone == bone) {
                    if (camera.currentState.get() == animated) camera.SetState(camera.PopState());
                    else animated->animatedBone.reset();
                }
            }
            if (std::exchange(g_restoreFirstPerson, false) && InState(camera, RE::CameraStates::k3rdPerson))
                camera.SetState(camera.cameraStates[RE::CameraStates::kFirstPerson].get());
        }
    }

    void SetActive(bool active) { g_active = active; }

    void Tick(RE::PlayerCamera& camera) {
        if (!g_active) {
            if (g_bone || g_restoreFirstPerson) Release(camera);
            return;
        }
        auto* animated = AnimatedCamera(camera);
        if (!animated || !RE::PlayerCharacter::GetSingleton()) return;
        if (g_bone && animated->animatedBone != g_bone) g_bone.reset();  // a scene or a load took the camera
        if (g_bone) {
            Pose(*g_bone, StripYaw());
            return;
        }
        if (InState(camera, RE::CameraStates::kFirstPerson)) {
            g_restoreFirstPerson = true;
            g_settled = 0;
            camera.SetState(camera.cameraStates[RE::CameraStates::k3rdPerson].get());
            return;
        }
        // Dialogue, VATS, furniture and the like keep their own camera.
        if (!InState(camera, RE::CameraStates::k3rdPerson)) return;
        if (g_restoreFirstPerson && ++g_settled < kSettleFrames) return;
        g_bone.reset(new RE::NiNode(0));
        Pose(*g_bone, StripYaw());
        animated->animatedBone = g_bone;
        animated->animationBlend = animated->animationBlendDirection = 1.0F;
        camera.PushState(RE::CameraStates::kAnimated);
    }
}
