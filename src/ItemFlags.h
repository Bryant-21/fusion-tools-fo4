#pragma once

#include <nlohmann/json.hpp>

#include <array>
#include <cstdint>
#include <format>
#include <span>
#include <string_view>

#include "ui/UiText.h"

namespace fusiontools::itemflags {
    struct Flag {
        std::uint32_t mask;
        std::string_view name;
    };

    inline nlohmann::json Describe(std::uint32_t mask, std::span<const Flag> flags) {
        auto names = nlohmann::json::array();
        for (const auto& flag : flags) {
            if ((mask & flag.mask) == 0) continue;
            names.push_back(flag.name);
            mask &= ~flag.mask;
        }
        for (unsigned bit = 0; bit < 32; ++bit)
            if (mask & (1u << bit)) names.push_back(i18n::Format("Unknown bit {} (0x{:08X})", bit, 1u << bit));
        return names;
    }

    inline nlohmann::json Record(std::uint32_t mask, std::string_view type) {
        // Header bits have different meanings by record type; leave unverified bits unnamed.
        const std::array flags{
            Flag{type == "WEAP" || type == "ARMO" ? 0x4u : 0u, "Non-Playable"},
            Flag{0x8u, "Initialized"}, Flag{0x20u, "Deleted"},
        };
        return {{"raw", std::format("0x{:08X}", mask)}, {"set", Describe(mask, flags)}};
    }

    inline nlohmann::json Weapon(std::uint32_t mask) {
        // RE::WEAPON_FLAGS from this mod's CommonLibF4 defines the gameplay bits.
        constexpr std::array flags{
            Flag{0x00000001, "Player Only"}, Flag{0x00000002, "NPCs Use Ammo"},
            Flag{0x00000004, "No Jam After Reload"}, Flag{0x00000008, "Charging Reload"},
            Flag{0x00000010, "Minor Crime"}, Flag{0x00000020, "Fixed Range"},
            Flag{0x00000040, "Not Used in Normal Combat"}, Flag{0x00000100, "Critical Effect on Death"},
            Flag{0x00000200, "Charging Attack"}, Flag{0x00000800, "Hold Input to Power"},
            Flag{0x00001000, "Non-Hostile"}, Flag{0x00002000, "Bound Weapon"},
            Flag{0x00004000, "Ignores Normal Weapon Resistance"}, Flag{0x00008000, "Automatic"},
            Flag{0x00010000, "Repeatable Single Fire"}, Flag{0x00020000, "Can't Drop"},
            Flag{0x00040000, "Hide Backpack"}, Flag{0x00080000, "Embedded Weapon"},
            Flag{0x00100000, "Not Playable"}, Flag{0x00200000, "Has Scope"},
            Flag{0x00400000, "Bolt Action"}, Flag{0x00800000, "Secondary Weapon"},
            Flag{0x01000000, "Disable Shells"},
        };
        return {{"raw", std::format("0x{:08X}", mask)}, {"set", Describe(mask, flags)}};
    }
}
