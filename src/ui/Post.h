#pragma once

#include <nlohmann/json.hpp>

#include <string>

namespace fusiontools::ui {
    // Queued for the main thread as {"action": name, ...fields}.
    void Post(nlohmann::json request);

    // A const char* / std::string pair of overloads: a single string_view overload made Post("x") ambiguous with Post(json).
    inline void Post(const char* action, nlohmann::json fields = nlohmann::json::object()) {
        fields["action"] = action;
        Post(std::move(fields));
    }

    inline void Post(const std::string& action, nlohmann::json fields = nlohmann::json::object()) {
        Post(action.c_str(), std::move(fields));
    }
}
