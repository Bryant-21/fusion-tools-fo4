#pragma once

#include <algorithm>
#include <cctype>
#include <cstdint>
#include <format>
#include <optional>
#include <string>
#include <string_view>

namespace fusiontools {
    // Console::ExecuteCommand echoes the command as ConsoleLog's printf format, so a % reads arguments that were never passed.
    inline bool HasFormatCode(std::string_view command) { return command.find('%') != std::string_view::npos; }

    inline std::optional<std::string> TargetedConsoleCommand(std::uint32_t targetID, std::string_view command) {
        const auto begin = command.find_first_not_of(" \t");
        if (begin == std::string_view::npos) return std::nullopt;
        command.remove_prefix(begin);
        if (!targetID || command.size() > 480 || command.find_first_of("\r\n;") != std::string_view::npos ||
            command.find('\0') != std::string_view::npos || HasFormatCode(command)) return std::nullopt;
        const auto verb = command.substr(0, command.find_first_of(" \t"));
        if (!std::isalpha(static_cast<unsigned char>(verb.front())) ||
            !std::ranges::all_of(verb, [](unsigned char c) { return std::isalnum(c) || c == '_'; })) return std::nullopt;
        return std::format("{:08X}.{}", targetID, command);
    }
}
