#pragma once

namespace RE { class PlayerCamera; }

namespace fusiontools::CharacterView {
    // Share of the screen's width, on the right, that the workbench leaves clear for the character.
    inline constexpr float kStripWidth = 0.30F;

    // Main thread.
    void SetActive(bool active);
    // Main thread, after PlayerCamera::UpdateCamera.
    void Tick(RE::PlayerCamera& camera);
}
