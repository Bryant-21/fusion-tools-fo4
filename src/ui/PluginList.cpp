#include "ui/PluginList.h"

#include <algorithm>
#include <cctype>

namespace fusiontools::ui::plugins {
    namespace {
        bool ContainsText(std::string_view text, std::string_view needle) {
            if (needle.empty()) return true;
            const auto lower = [](char c) { return static_cast<char>(std::tolower(static_cast<unsigned char>(c))); };
            return std::search(text.begin(), text.end(), needle.begin(), needle.end(),
                               [&](char a, char b) { return lower(a) == lower(b); }) != text.end();
        }

        std::string Name(const nlohmann::json& plugin) {
            return plugin.is_object() ? plugin.value("name", "") : "";
        }
    }

    std::string CountKey(const UiState& s) {
        switch (s.page) {
        case Page::Quests: return "quests";
        case Page::Creatures: return "creatures";
        case Page::Weapons: return "weapons";
        case Page::Armor: return "armor";
        case Page::Clothing: return "clothing";
        case Page::References: return "refs";
        case Page::LeveledItems: return "leveledItems";
        case Page::LeveledNpcs: return "leveledNpcs";
        case Page::Environment: return "weathers";
        case Page::ActorValues: return "actorValues";
        case Page::Notes: return "notes";
        case Page::Locations: return s.locationKind;
        case Page::Ammo: return "ammo";
        case Page::Spawn: return s.spawnKind == "spawnAll" ? "spawnCatalog" : s.spawnKind;
        case Page::Placement: return "placeables";
        case Page::Variables: return "globals";
        default: return "";
        }
    }

    int Count(const nlohmann::json& plugin, std::string_view key) {
        if (!plugin.is_object() || key.empty()) return 0;
        const auto counts = plugin.find("counts");
        if (counts == plugin.end() || !counts->is_object()) return 0;
        const auto value = counts->find(key);
        return value != counts->end() && value->is_number() ? value->get<int>() : 0;
    }

    int Total(const nlohmann::json& plugins, std::string_view key) {
        int total = 0;
        if (plugins.is_array())
            for (const auto& plugin : plugins) total += Count(plugin, key);
        return total;
    }

    std::vector<Entry> Filter(const nlohmann::json& plugins, std::string_view filter, std::string_view key, bool hideEmpty,
                              std::string_view keep) {
        std::vector<Entry> result;
        if (!plugins.is_array()) return result;
        for (const auto& plugin : plugins) {
            auto name = Name(plugin);
            if (name.empty() || !ContainsText(name, filter)) continue;
            const auto count = Count(plugin, key);
            if (hideEmpty && !key.empty() && count == 0 && name != keep) continue;
            result.push_back({std::move(name), plugin.value("index", ""), count});
        }
        return result;
    }

    bool Rail::Update(const JsonPtr& catalogs, std::string_view filter, std::string_view key, bool hideEmpty, std::string_view keep) {
        if (catalogs == catalogs_ && filter == filter_ && key == key_ && hideEmpty == hideEmpty_ && keep == keep_) return false;
        catalogs_ = catalogs; filter_ = filter; key_ = key; hideEmpty_ = hideEmpty; keep_ = keep;
        const auto list = catalogs ? catalogs->find("plugins") : nlohmann::json::const_iterator{};
        const bool found = catalogs && list != catalogs->end();
        entries_ = found ? Filter(*list, filter, key, hideEmpty, keep) : std::vector<Entry>{};
        total_ = found ? Total(*list, key) : 0;
        return true;
    }

    std::vector<std::string> PushRecent(std::vector<std::string> recent, const std::string& name, std::size_t cap) {
        if (name.empty()) return recent;
        std::erase(recent, name);
        recent.insert(recent.begin(), name);
        if (recent.size() > cap) recent.resize(cap);
        return recent;
    }

    std::string Step(const nlohmann::json& plugins, std::string_view current, std::string_view key, int direction) {
        if (!plugins.is_array() || plugins.empty()) return std::string(current);
        const auto size = static_cast<std::ptrdiff_t>(plugins.size());
        std::ptrdiff_t start = -1;
        for (std::ptrdiff_t i = 0; i < size; ++i)
            if (Name(plugins[static_cast<std::size_t>(i)]) == current) start = i;
        if (start < 0) start = direction > 0 ? -1 : size;
        for (std::ptrdiff_t step = 1; step <= size; ++step) {
            const auto index = ((start + step * (direction > 0 ? 1 : -1)) % size + size) % size;
            const auto& plugin = plugins[static_cast<std::size_t>(index)];
            if (Name(plugin) != current && (key.empty() || Count(plugin, key) > 0)) return Name(plugin);
        }
        return std::string(current);
    }

    bool Contains(const nlohmann::json& plugins, std::string_view name) {
        if (!plugins.is_array()) return false;
        return std::ranges::any_of(plugins, [&](const nlohmann::json& plugin) { return Name(plugin) == name; });
    }
}
