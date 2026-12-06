#pragma once

namespace fusiontools {
    // Sampled from AnimEventProbe's hook; installs none of its own.
    class LocomotionProbe {
    public:
        // Cheap and race-gated; safe to call for every actor on every animation event.
        static void Sample(RE::TESObjectREFR* a_refr);

        // The AttackSelectProbe watch list plus the vanilla HumanRace control.
        static bool IsSampledRace(std::uint32_t a_raceFormID);
    };
}
