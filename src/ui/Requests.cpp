#include "ui/Requests.h"

#include "ui/Model.h"
#include "ui/Post.h"

#include <algorithm>
#include <cstdlib>
#include <optional>

namespace fusiontools::ui::req {
    std::string Query(const UiState& s) {
        std::string_view text(s.search);
        while (!text.empty() && text.front() == ' ') text.remove_prefix(1);
        while (!text.empty() && text.back() == ' ') text.remove_suffix(1);
        return std::string(text);
    }

    std::string CatalogKind(const UiState& s) {
        switch (s.page) {
        case Page::Quests: return "quests";
        case Page::Creatures: return "creatures";
        case Page::Weapons: return "weapons";
        case Page::Armor: return "armor";
        case Page::Clothing: return "clothing";
        case Page::References: return s.referenceKind;
        case Page::LeveledItems: return "leveledItems";
        case Page::LeveledNpcs: return "leveledNpcs";
        case Page::Notes: return "notes";
        case Page::Environment: return "weathers";
        case Page::ActorValues: return "actorValues";
        case Page::Locations: return s.locationKind;
        case Page::Ammo: return "ammo";
        case Page::Spawn: return s.spawnKind;
        case Page::Placement: return "placeables";
        default: return "";
        }
    }

    std::string TableName(const UiState& s) {
        switch (s.page) {
        case Page::Locations: return "locations";
        case Page::Spawn: return "spawn";
        case Page::References: return "references";
        case Page::Variables: return "variables";
        case Page::Selection: return "selection";
        default: return CatalogKind(s);
        }
    }

    std::string RequestPlugin(const UiState& s) {
        return Info(s.page).pluginScoped && s.allPlugins ? kAllPlugins : s.plugin;
    }

    nlohmann::json CatalogRequest(UiState& s, const nlohmann::json& settings, int page) {
        const auto kind = CatalogKind(s);
        auto& table = Table(s, TableName(s));
        if (page >= 0) table.page = page;
        table.pendingRequest = ++s.requestSerial;
        nlohmann::json request{
            {"action", "requestCatalogPage"},
            {"kind", kind},
            {"plugin", RequestPlugin(s)},
            {"query", Query(s)},
            {"sortKey", table.sortKey},
            {"ascending", table.ascending},
            {"page", std::max(0, table.page)},
            {"pageSize", kPageSize},
            {"requestID", table.pendingRequest},
        };
        if (kind == "exteriorCells") {
            const auto integer = [](const char* text) -> std::optional<int> {
                if (!text[0]) return std::nullopt;
                char* end = nullptr;
                const long value = std::strtol(text, &end, 10);
                return end && *end == '\0' ? std::optional<int>(static_cast<int>(value)) : std::nullopt;
            };
            if (const auto x = integer(s.gridX)) request["gridX"] = *x;
            if (const auto y = integer(s.gridY)) request["gridY"] = *y;
        }
        if (kind == "creatures") request["hideUnnamed"] = s.hideUnnamedCreatures;
        if (kind == "placeables") request["objectType"] = s.placementType;
        if (kind == "weapons" || kind == "armor" || kind == "clothing") {
            const auto flag = [&](const char* key) { return settings.is_object() && settings.value(key, false); };
            request["hideTestRecords"] = flag("hideTestEquipmentRecords");
            request["hideCreatureRecords"] = flag("hideCreatureEquipmentRecords");
            request["hideUnplayableRecords"] = flag("hideUnplayableEquipmentRecords");
            request["hideCutRecords"] = flag("hideCutEquipmentRecords");
        }
        return request;
    }

    nlohmann::json VariablesRequest(UiState& s, int page) {
        auto& table = Table(s, "variables");
        if (page >= 0) table.page = page;
        table.pendingRequest = ++s.requestSerial;
        return {
            {"action", "requestVariablesPage"},
            {"kind", s.variableKind},
            {"plugin", RequestPlugin(s)},
            {"query", Query(s)},
            {"sortKey", table.sortKey},
            {"ascending", table.ascending},
            {"page", std::max(0, table.page)},
            {"pageSize", kPageSize},
            {"requestID", table.pendingRequest},
        };
    }

    void Catalog(UiState& s, int page) {
        if (CatalogKind(s).empty() || (RequestPlugin(s).empty())) return;
        const auto settings = Model::Get().Get(Channel::Settings);
        Post(CatalogRequest(s, settings ? *settings : nlohmann::json::object(), page));
    }

    void Variables(UiState& s, int page) {
        if (RequestPlugin(s).empty() && s.variableKind == "globals") return;
        Post(VariablesRequest(s, page));
    }

    void Enter(UiState& s) {
        Post("requestConsoleTarget");
        switch (s.page) {
        case Page::Loading: Post("requestDiagnostics", {{"scanReferences", false}}); break;
        case Page::Selection: Post("requestSelection"); break;
        case Page::Environment: Post("requestEnvironment"); break;
        case Page::Locations: Post("requestLocations"); break;
        case Page::Target: Post("requestTargetInspector", {{"mode", s.inspectorMode}}); break;
        case Page::Player: Post(s.inspectConsoleSelection ? "requestConsoleInspector" : "requestPlayerInspector"); break;
        case Page::ActorLab: Post("requestActorLab"); break;
        case Page::Variables: Variables(s, 0); break;
        case Page::Commands: Post("requestCommands"); break;
        case Page::Workbench: Post("requestWorkspaceState"); break;
        case Page::StoryManager: Post("requestStoryManager"); break;
        case Page::RandomEncounters: Post("requestRandomEncounters"); break;
        default: break;
        }
        Catalog(s, 0);
    }
}
