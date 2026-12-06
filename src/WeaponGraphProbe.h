#pragma once

namespace fusiontools {
    // Logs the animation subgraphs the engine resolves for an actor, by role; shares AttackSelectProbe's race list.
    class WeaponGraphProbe {
    public:
        static void Install();
        static void ApplyPumpShotgunRangeProbe();
        static nlohmann::json Snapshot(const RE::Actor* actor);
    };
}
