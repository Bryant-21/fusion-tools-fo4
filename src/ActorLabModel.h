#pragma once

#include "TargetedConsoleCommand.h"
#include <nlohmann/json.hpp>
#include <charconv>
#include <cmath>

namespace fusiontools::actorlab {
    using Json = nlohmann::json;

    inline std::uint32_t FormID(std::string_view text) {
        if (text.starts_with("0x") || text.starts_with("0X")) text.remove_prefix(2);
        if (text.empty()) return 0;
        std::uint32_t value{};
        const auto [end, error] = std::from_chars(text.data(), text.data() + text.size(), value, 16);
        return error == std::errc{} && end == text.data() + text.size() ? value : 0;
    }

    inline Json Comparable(Json value) {
        if (value.is_object()) {
            for (const auto* key : {"capturedAt", "stackToken", "action", "sampleMs", "history", "changed"}) value.erase(key);
            for (auto& child : value) child = Comparable(std::move(child));
        } else if (value.is_array()) {
            for (auto& child : value) child = Comparable(std::move(child));
        }
        return value;
    }

    inline Json Differences(const Json& a, const Json& b) {
        const auto before = Comparable(a), after = Comparable(b);
        auto changes = Json::diff(before, after);
        auto current = before;
        for (auto& change : changes) {
            const Json::json_pointer path(change.at("path").get<std::string>());
            const auto old = change["op"] == "add" ? Json() : current.at(path);
            current = current.patch(Json::array({change}));
            change["before"] = old;
            change["after"] = change.value("value", Json());
        }
        return changes;
    }

    inline bool GraphValueValid(std::string_view type, const Json& value) {
        if (type == "bool") return value.is_boolean();
        if (type == "float") return value.is_number() && std::isfinite(value.get<float>());
        if (type != "int" || !value.is_number_integer()) return false;
        if (value.is_number_unsigned()) return value.get<std::uint64_t>() <= INT32_MAX;
        const auto integer = value.get<std::int64_t>();
        return integer >= INT32_MIN && integer <= INT32_MAX;
    }

    inline std::string ValidateRecipe(const Json& steps) {
        if (!steps.is_array() || steps.empty() || steps.size() > 64) return "A recipe needs 1–64 steps";
        std::int64_t total = 0;
        for (const auto& step : steps) {
            if (!step.is_object() || !step.contains("action") || !step["action"].is_string()) return "Every step needs an action";
            if (step.contains("delayMs") && !step["delayMs"].is_number_integer()) return "delayMs must be an integer";
            const auto delay = step.value("delayMs", std::int64_t(0));
            if (delay < 0 || delay > 60000 || (total += delay) > 600000) return "Delays must be 0–60000 ms, at most 10 minutes total";
            const auto action = step["action"].get<std::string>();
            if (action == "command") {
                if (!step.contains("command") || !step["command"].is_string() ||
                    !TargetedConsoleCommand(1, step["command"].get<std::string>())) return "A command step needs one unprefixed reference command";
            } else if (action == "event") {
                if (!step.contains("event") || !step["event"].is_string() || step["event"].get<std::string>().empty() ||
                    step["event"].get<std::string>().size() > 128) return "An event step needs an animation event name";
            } else if (action == "snapshotA" || action == "snapshotB" || action == "traceOn" || action == "traceOff" ||
                       action == "export" || action == "restoreTransform") {
            } else return "Unknown recipe action: " + action;
        }
        return {};
    }
}
