#pragma once

#include "ui/Model.h"
#include "ui/UiState.h"

#include <nlohmann/json.hpp>

#include <string>
#include <string_view>
#include <vector>

// Reads the `plugins` array BuildCatalogs sends: {name, index, light, counts: {quests, creatures, ..., spawnCatalog}}.
namespace fusiontools::ui::plugins {
    // "" when the page does not depend on a plugin.
    std::string CountKey(const UiState& s);

    int Count(const nlohmann::json& plugin, std::string_view key);
    int Total(const nlohmann::json& plugins, std::string_view key);

    struct Entry {
        std::string name;
        std::string index;
        int count = 0;
    };
    // Case-insensitive, in load order; the selected plugin stays even with hideEmpty.
    std::vector<Entry> Filter(const nlohmann::json& plugins, std::string_view filter, std::string_view key, bool hideEmpty,
                              std::string_view keep = {});

    class Rail {
    public:
        bool Update(const JsonPtr& catalogs, std::string_view filter, std::string_view key, bool hideEmpty, std::string_view keep);
        [[nodiscard]] const std::vector<Entry>& Entries() const { return entries_; }
        [[nodiscard]] int TotalCount() const { return total_; }

    private:
        JsonPtr catalogs_;
        std::string filter_, key_, keep_;
        bool hideEmpty_ = false;
        std::vector<Entry> entries_;
        int total_ = 0;
    };

    std::vector<std::string> PushRecent(std::vector<std::string> recent, const std::string& name, std::size_t cap = 5);

    // Wraps; returns `current` when no plugin has records for `key`.
    std::string Step(const nlohmann::json& plugins, std::string_view current, std::string_view key, int direction);

    bool Contains(const nlohmann::json& plugins, std::string_view name);
}
