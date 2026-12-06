#include "ui/UiState.h"

#include "ui/Theme.h"

#include <algorithm>
#include <cstring>

namespace fusiontools::ui {
    const std::array<PageInfo, static_cast<std::size_t>(Page::Count)>& Pages() {
        static const std::array<PageInfo, static_cast<std::size_t>(Page::Count)> pages{{
            {Page::Quests, "quests", "Quests", icon::Quest, "WORLD", true},
            {Page::StoryManager, "storyManager", "Story Manager", icon::Sitemap, "WORLD", false},
            {Page::RandomEncounters, "randomEncounters", "Random Encounters", icon::Shuffle, "WORLD", false},
            {Page::Locations, "locations", "Cells / Worlds", icon::Map, "WORLD", true},
            {Page::References, "references", "Placed References", icon::Reference, "WORLD", true},
            {Page::Environment, "environment", "Weather / Time", icon::Weather, "WORLD", true},
            {Page::Loading, "loading", "Cell & Loading", icon::Loading, "WORLD", false},
            {Page::Creatures, "creatures", "NPCs", icon::Person, "CATALOGS", true},
            {Page::Weapons, "weapons", "Weapons", icon::Weapon, "CATALOGS", true},
            {Page::Armor, "armor", "Armor", icon::Armor, "CATALOGS", true},
            {Page::Clothing, "clothing", "Clothing", icon::Clothing, "CATALOGS", true},
            {Page::Ammo, "ammo", "Ammo", icon::Ammo, "CATALOGS", true},
            {Page::Spawn, "spawn", "Spawn Catalog", icon::Spawn, "CATALOGS", true},
            {Page::Placement, "placement", "Object Placement", icon::Spawn, "CATALOGS", true},
            {Page::Notes, "notes", "Notes", icon::Note, "CATALOGS", true},
            {Page::LeveledItems, "leveledItems", "Leveled Items", icon::Dice, "CATALOGS", true},
            {Page::LeveledNpcs, "leveledNpcs", "Leveled NPCs", icon::People, "CATALOGS", true},
            {Page::Player, "player", "Player Details", icon::Person, "PLAYER", false},
            {Page::ActorLab, "actorLab", "Actor Lab", icon::Code, "PLAYER", false},
            {Page::ActorValues, "actorValues", "Player Values", icon::Values, "PLAYER", true},
            {Page::Target, "inspector", "Target / Actor", icon::Target, "PLAYER", false},
            {Page::Selection, "selection", "Console Selection", icon::Pointer, "PLAYER", false},
            {Page::Commands, "commands", "Commands", icon::Terminal, "TOOLS", false},
            {Page::Variables, "variables", "Globals / Settings", icon::Code, "TOOLS", true},
            {Page::Workbench, "workbench", "Bookmarks / History", icon::Bookmark, "TOOLS", false},
            {Page::Streaming, "streaming", "Streaming", icon::Streaming, "ENGINE LAB", false},
            {Page::World, "world", "World", icon::World, "ENGINE LAB", false},
            {Page::Diagnostics, "diagnostics", "Diagnostics", icon::Diagnostics, "ENGINE LAB", false},
            {Page::Support, "support", "Support", icon::Heart, "ABOUT", false},
        }};
        return pages;
    }

    // Pages() is indexed by Page: keep the table and the enum in the same order.
    const PageInfo& Info(Page page) { return Pages()[static_cast<std::size_t>(page)]; }

    Page PageFromId(std::string_view id, Page fallback) {
        for (const auto& info : Pages())
            if (id == info.id) return info.page;
        return fallback;
    }

    TableState& Table(UiState& s, std::string_view name) {
        auto found = s.tables.find(name);
        if (found != s.tables.end()) return found->second;
        TableState table;
        if (name == "actorValues") table.sortKey = "editorID";
        if (name == "selection") {
            table.sortKey = "capturedAt";
            table.ascending = false;
        }
        return s.tables.emplace(std::string(name), std::move(table)).first->second;
    }

    nlohmann::json TextInputs(const UiState& s) {
        return {{"search", s.search}, {"pluginFilter", s.pluginFilter}, {"rawCommand", s.rawCommand},
            {"selectedCommand", s.selectedCommand}, {"selectedItemFormID", s.selectedItemFormID},
            {"gridX", s.gridX}, {"gridY", s.gridY}, {"bookmarkLabel", s.bookmarkLabel},
            {"labActorID", s.labActorID}, {"labVariable", s.labVariable}, {"labEvent", s.labEvent}, {"labCommand", s.labCommand},
            {"labConditionID", s.labConditionID}, {"labConditionTarget", s.labConditionTarget}, {"labModID", s.labModID},
            {"labRecipeName", s.labRecipeName}, {"labRecipeSteps", s.labRecipeSteps}, {"labTab", s.labTab}};
    }

    void RestoreTextInputs(UiState& s, const nlohmann::json& inputs) {
        if (!inputs.is_object()) return;
        const auto restore = [&]<std::size_t N>(const char* key, char (&buffer)[N]) {
            const auto field = inputs.find(key);
            if (field == inputs.end() || !field->is_string()) return;
            const auto& text = field->get_ref<const std::string&>();
            auto size = std::min(text.size(), N - 1);
            while (size < text.size() && size > 0 && (static_cast<unsigned char>(text[size]) & 0xC0) == 0x80) --size;
            std::memcpy(buffer, text.data(), size);
            buffer[size] = '\0';
        };
        restore("search", s.search);
        restore("pluginFilter", s.pluginFilter);
        restore("rawCommand", s.rawCommand);
        restore("selectedCommand", s.selectedCommand);
        restore("selectedItemFormID", s.selectedItemFormID);
        restore("gridX", s.gridX);
        restore("gridY", s.gridY);
        restore("bookmarkLabel", s.bookmarkLabel);
        restore("labActorID", s.labActorID);
        restore("labVariable", s.labVariable);
        restore("labEvent", s.labEvent);
        restore("labCommand", s.labCommand);
        restore("labConditionID", s.labConditionID);
        restore("labConditionTarget", s.labConditionTarget);
        restore("labModID", s.labModID);
        restore("labRecipeName", s.labRecipeName);
        restore("labRecipeSteps", s.labRecipeSteps);
        restore("labTab", s.labTab);
    }
}
