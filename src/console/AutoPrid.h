#pragma once
#include <cstdint>
namespace fusiontools::console {
    struct AutoPrid {
        std::uint32_t lastSelection{};
        void Reset() { lastSelection = 0; }
        bool NeedsTarget(bool enabled, std::uint64_t epoch, std::uint64_t eventEpoch,
            bool consoleOpen, bool ready, bool batchRunning, bool valid, std::uint32_t reference, std::uint32_t currentTarget) {
            if (!enabled) { Reset(); return false; }
            if (epoch != eventEpoch || !consoleOpen || !ready || batchRunning) return false;
            if (!valid || !reference) { Reset(); return false; }
            if (lastSelection == reference) return false;
            lastSelection = reference;
            return reference != currentTarget;
        }
    };
}
