#pragma once

namespace fusiontools {
    // FO4 re-reads the RACE Flies flag (RACE_DATA.flags bit 7) live: clearing it turns IsAllowedToFly false within about
    // a second, with no SetRace or 3D reload. Repointing Actor::race is the per-actor form of the same edit.
    class FliesProbe {
    public:
        // F6: flips Flies on ScorchBeastRace itself, for every beast at once.
        static void ToggleRaceFlag();

        // F7: per-beast position delta since the previous report.
        static void Report();

        // F8: repoints the nearest beast's race at the grounded twin by direct pointer write.
        static void ToggleNearestActorRace();
    };
}
