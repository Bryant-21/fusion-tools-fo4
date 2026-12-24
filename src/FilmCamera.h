#pragma once

namespace RE { class PlayerCamera; }

// Films the third-person player, mount or vehicle from a shot of the player's choice. Only the camera the world is drawn
// with moves: its parent, which movement, aiming and vehicle guns read, stays behind the player.
namespace fusiontools::FilmCamera {
    inline constexpr int kOff = -1;

    // An index into kShotNames, or kOff; always kOff while the film camera is disabled.
    [[nodiscard]] int Shot();
    void SetShot(int shot);
    // Adjusts the current shot over the next frame; see Adjusted for the directions.
    void Push(float round, float up, float away);
    void ResetShot();
    // After PlayerCamera::UpdateCamera.
    void Tick(RE::PlayerCamera& camera);
    // Puts the drawn camera back on its parent until the next Tick.
    void Release();
}
