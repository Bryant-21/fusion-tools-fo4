#pragma once

#include "ui/Model.h"

#include "fusionui/modern/Widgets.h"

#include <array>
#include <chrono>
#include <cstdint>
#include <map>
#include <string>
#include <vector>

namespace fusiontools::ui {
    enum class Page : std::uint8_t {
        Quests, StoryManager, RandomEncounters, Locations, References, Environment, Loading,
        Creatures, Weapons, Armor, Clothing, Ammo, Spawn, Placement, Notes, LeveledItems, LeveledNpcs,
        Player, ActorLab, ActorValues, Target, Selection,
        Commands, Variables, Workbench,
        Streaming, World, Diagnostics,
        Support,
        Count
    };

    struct PageInfo {
        Page page;
        const char* id;      // persisted as LastPage
        const char* label;
        const char* icon;
        const char* group;   // a new group starts a sidebar heading
        bool pluginScoped;
    };

    const std::array<PageInfo, static_cast<std::size_t>(Page::Count)>& Pages();
    const PageInfo& Info(Page page);
    Page PageFromId(std::string_view id, Page fallback);

    using TableState = ::fusionui::modern::TableState;

    inline constexpr const char* kAllPlugins = "*";
    inline constexpr int kPageSize = 100;

    struct UiState {
        Page page = Page::Quests;
        bool open = false;

        std::string plugin;                     // "" until catalogs arrive
        std::vector<std::string> recentPlugins;  // newest first, at most 5
        bool allPlugins = false;                 // plugin-scoped pages request "*" instead of `plugin`
        char pluginFilter[128]{};
        bool hideEmptyPlugins = true;
        bool focusPluginFilter = false;

        char search[256]{};
        std::string lastSearch;
        std::chrono::steady_clock::time_point searchChangedAt{};
        bool searchDirty = false;
        bool focusSearch = false;

        std::map<std::string, TableState, std::less<>> tables;
        std::uint64_t requestSerial = 0;

        std::string spawnKind = "spawnAll";
        std::string placementType;
        std::string referenceKind = "refs";      // refs | refCharacters | refItems
        std::string locationKind = "worldspaces";
        std::string variableKind = "globals";
        std::string inspectorMode = "console";
        bool inspectConsoleSelection = false;
        char selectedItemFormID[16]{};
        char selectedCommand[512]{};
        int selectedItemCount = 1;
        std::array<float, 3> selectedPosition{};
        std::string selectedPositionFor;
        char labActorID[16]{}, labVariable[129]{}, labEvent[129]{}, labCommand[481]{};
        int labVariableType = 2;
        char labTab[32]{"Graphs"};
        bool labTabRestored = false;
        std::map<std::string, std::string> labVariableEdits;
        char labConditionID[16]{}, labConditionTarget[16]{}, labModID[16]{};
        int labAttachIndex = 0;
        char labRecipeName[81]{}, labRecipeSteps[8192]{"[\n  {\"action\":\"snapshotA\"},\n  {\"action\":\"traceOn\"},\n  {\"action\":\"command\",\"command\":\"getpos x\",\"delayMs\":1000},\n  {\"action\":\"snapshotB\"},\n  {\"action\":\"traceOff\"}\n]"};
        std::chrono::steady_clock::time_point labNextPoll{};
        bool hideUnnamedCreatures = false;
        int spawnCount = 1;
        int creatureCount = 1;
        int itemCount = 1;
        bool includeWeaponAmmo = true;
        int weaponAmmoCount = 50;
        int questStage = 0;
        std::string questStageFor;
        double actorValueInput = 0;
        std::string actorValueFor;
        float gameHour = 12.0F;
        float timeScale = 20.0F;
        bool timeInputsSeeded = false;
        char gridX[8]{};
        char gridY[8]{};
        char rawCommand[512]{};
        char bookmarkLabel[128]{};

        std::map<std::string, std::string, std::less<>> variableInputs;  // key|formID → edit text
        std::string selectedSelection;
        bool selectionHistoryOpen = false;
        std::uint64_t lastResultSerial = 0;
        std::uint64_t catalogsRevisionSeen = 0;
        const void* catalogsSeen = nullptr;
        bool settingsSeeded = false;
        std::string questDetailsRequested;
        std::string noteDetailsRequested;
        bool settingsOpen = false;
        bool closeRequested = false;
    };

    TableState& Table(UiState& s, std::string_view name);
    nlohmann::json TextInputs(const UiState& s);
    void RestoreTextInputs(UiState& s, const nlohmann::json& inputs);
}
