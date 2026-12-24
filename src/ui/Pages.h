#pragma once

#include "ui/Model.h"
#include "ui/SelectionDetails.h"
#include "ui/UiState.h"
#include "ui/Widgets.h"

#include <string>
#include <span>
#include <string_view>
#include <vector>

namespace fusiontools::ui::pages {
    void Quests(UiState& s);
    void Creatures(UiState& s);
    void Weapons(UiState& s);
    void Armor(UiState& s);
    void Clothing(UiState& s);
    void References(UiState& s);
    void Notes(UiState& s);
    void LeveledLists(UiState& s);
    void StoryManager(UiState& s);
    void RandomEncounters(UiState& s);
    void Spawn(UiState& s);
    void Placement(UiState& s);
    void Environment(UiState& s);
    void Player(UiState& s);
    void ActorLab(UiState& s);
    void ActorValues(UiState& s);
    void Locations(UiState& s);
    void Target(UiState& s);
    void Selection(UiState& s);
    void Loading(UiState& s);
    void Commands(UiState& s);
    void Variables(UiState& s);
    void Workbench(UiState& s);

    // Hold the result in a local for the frame: a temporary frees the JSON once the game replaces that channel.
    const nlohmann::json& Or(const JsonPtr& value);
    const nlohmann::json& Or(JsonPtr&& value) = delete;
    std::string Thousands(double value);
    bool IsFavorite(std::string_view formID, std::string_view kind);
    void CopyFormID(std::string_view formID);
    void AddToSelectedActor(std::string_view formID, int count, bool inventoryItem = true, ImVec2 size = {}, int ammoCount = 0, bool spell = false,
                            bool equippable = false);
    void ItemFlags(const nlohmann::json& item);
    void OverrideProperty(const nlohmann::json& form);  // between BeginProperties and EndProperties; no row without an override
    w::Column PluginColumn();
    std::vector<w::Column> WithPluginColumn(const UiState& s, std::span<const w::Column> columns);

    // Call RightTools(width) before right-aligned controls.
    void Header(std::string_view title, std::string_view count = {});
    void RightTools(float width);

    // detailWidth is in css px; 0 = no detail pane.
    bool BeginList(float detailWidth);
    void EndList();
    bool BeginDetail(float detailWidth);
    void EndDetail();

    struct PageMeta {
        int page = 0;
        int pageCount = 1;
        double totalMatches = 0;
        double totalForPlugin = 0;
        bool loading = false;
    };
    PageMeta Meta(const nlohmann::json& page, const TableState& table);
    // Returns the page delta: -1, 0 or +1.
    int CountAndPager(const PageMeta& meta, std::string_view noun);
}
