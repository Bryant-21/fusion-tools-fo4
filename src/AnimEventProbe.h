#pragma once

namespace fusiontools {
    class AnimEventProbe {
    public:
        // placeatme hands back no reference, so the pin is a base form resolved to its newest actor (FormIDs ascend).
        // 0 releases the pin and restores console-pick tracking.
        static void WatchBaseForm(std::uint32_t a_baseFormID);

        static void Install();
        // Main thread: resolves the watched actor for the hooks, which run on animation job threads.
        static void Poll();
        static void SetEnabled(bool a_enabled);
        [[nodiscard]] static bool IsEnabled();

        // Shared with AttackSelectProbe so both ends of the attack chain report on the same actor.
        [[nodiscard]] static std::uint32_t WatchedFormID();

        // Readable before an actor resolves: WatchedFormID stays 0 while LogAnimationEvents is off.
        [[nodiscard]] static std::uint32_t WatchedBaseFormID();
    };
}
