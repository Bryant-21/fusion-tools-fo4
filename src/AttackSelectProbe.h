#pragma once

namespace fusiontools {
    class AttackSelectProbe {
    public:
        static void Install();

        // Shared with LocomotionProbe so the two cannot drift onto different creature sets.
        static bool IsWatchedRace(std::uint32_t a_raceFormId);
    };
}
