#pragma once

namespace fusiontools::CameraUpdateHook {
    // One PlayerCamera::UpdateCamera detour (main thread, once per frame) serves the FOV controller, the dialogue camera
    // trace, the character view and the film camera: the plugin's MinHook refuses a second hook on one target. Not a Present hook: Present belongs to
    // FusionFramework's UI host.
    void Install();
}
