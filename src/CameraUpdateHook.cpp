#include "pch.h"

#include "CameraUpdateHook.h"

#include "CameraFovController.h"
#include "CharacterView.h"
#include "DialogueCameraTrace.h"
#include "FilmCamera.h"
#include "GameIDs.h"

#include "fusionframework/Hooks.h"

namespace fusiontools::CameraUpdateHook {
    namespace {
        using UpdateCameraFn = void (*)(RE::PlayerCamera*);
        UpdateCameraFn originalUpdateCamera{ nullptr };

        void UpdateCamera(RE::PlayerCamera* a_camera)
        {
            originalUpdateCamera(a_camera);
            try {
                CameraFovController::Get().Tick();
            } catch (...) {
                REX::ERROR("FusionTools camera FOV tick failed");
            }
            if (a_camera) {
                DialogueCameraTrace::Sample(*a_camera);
                CharacterView::Tick(*a_camera);
                FilmCamera::Tick(*a_camera);
            }
        }
    }

    void Install()
    {
        static bool installed = false;
        if (std::exchange(installed, true)) {
            return;
        }
        const fusionframework::hooks::Hook hook{ ids::PlayerCamera::UpdateCamera, reinterpret_cast<void*>(&UpdateCamera),
            reinterpret_cast<void**>(&originalUpdateCamera) };
        if (fusionframework::hooks::Install(hook, "FusionTools camera update")) {
            REX::INFO("FusionTools camera update hook installed");
        }
    }
}
