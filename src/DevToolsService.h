#pragma once

#include "pch.h"
#include "AutoGodMode.h"

#include <RE/P/PositionPlayerEvent.h>
#include <RE/T/TESCellAttachDetachEvent.h>
#include <RE/T/TESCellFullyLoadedEvent.h>

namespace fusiontools {
    namespace console { class CommandHistory; }
    class DevToolsService :
        public RE::BSTEventSink<RE::PositionPlayerEvent>,
        public RE::BSTEventSink<RE::TESCellAttachDetachEvent>,
        public RE::BSTEventSink<RE::TESCellFullyLoadedEvent> {
    public:
        static DevToolsService& Get();

        void Install();
        bool Installed() const { return installed_; }
        void StartConsoleMonitor();

        [[nodiscard]] static std::string LookupEditorID(const RE::TESForm* a_form);
        // Case-insensitive; shortest first.
        [[nodiscard]] static std::vector<std::pair<std::string, std::uint32_t>> SearchEditorIDs(std::string_view a_prefix, std::size_t a_limit);

        [[nodiscard]] nlohmann::json BuildCatalogs() const;
        [[nodiscard]] nlohmann::json BuildCatalogPage(const nlohmann::json& a_request) const;
        [[nodiscard]] nlohmann::json BuildQuestDetails(std::uint32_t a_formID) const;
        [[nodiscard]] nlohmann::json BuildNoteDetails(std::uint32_t a_formID) const;
        [[nodiscard]] nlohmann::json BuildLeveledDetails(std::uint32_t a_formID) const;
        [[nodiscard]] nlohmann::json BuildEnvironment() const;
        [[nodiscard]] nlohmann::json BuildLocationCatalog() const;
        [[nodiscard]] nlohmann::json BuildCellSnapshot(bool a_scanReferences) const;
        [[nodiscard]] nlohmann::json BuildLoadingEvents() const;
        [[nodiscard]] nlohmann::json LatestSelection() const;
        [[nodiscard]] nlohmann::json BuildTargetInspector(std::string_view a_mode) const;
        [[nodiscard]] nlohmann::json BuildPlayerInspector() const;
        [[nodiscard]] nlohmann::json BuildActorInspector(std::uint32_t a_formID) const;
        [[nodiscard]] nlohmann::json BuildConsoleTarget() const;
        [[nodiscard]] nlohmann::json BuildConsoleInspector(std::uint32_t a_formID = 0) const;
        [[nodiscard]] nlohmann::json ApplyConsoleAction(std::uint32_t a_targetID,
            std::uint32_t a_itemID, const nlohmann::json& a_request) const;
        [[nodiscard]] nlohmann::json BuildVariablesPage(const nlohmann::json& a_request) const;
        [[nodiscard]] nlohmann::json BuildCommandCatalog() const;
        [[nodiscard]] nlohmann::json BuildWorkspaceState() const;
        [[nodiscard]] bool IsGodMode() const;
        [[nodiscard]] bool IsPlayerCollisionEnabled() const;

        void InvalidateCatalogIndex() const;
        struct PreparedCatalog;
        void RecordAction(const nlohmann::json& a_result) const;
        void BeginSaveLoad();
        void FinishSaveLoad(bool a_success);
        void CancelAutoGodMode();

        [[nodiscard]] nlohmann::json SetGodMode(bool a_enabled) const;
        [[nodiscard]] nlohmann::json SetPlayerCollision(bool a_enabled) const;
        [[nodiscard]] nlohmann::json ForceWeather(std::uint32_t a_formID) const;
        [[nodiscard]] nlohmann::json WarpToReference(std::uint32_t a_formID) const;
        [[nodiscard]] nlohmann::json ReleaseWeatherOverride() const;
        [[nodiscard]] nlohmann::json SetGameHour(float a_hour) const;
        [[nodiscard]] nlohmann::json SetTimeScale(float a_timeScale) const;
        [[nodiscard]] nlohmann::json SetPlayerActorValue(std::uint32_t a_formID, float a_value) const;
        [[nodiscard]] nlohmann::json ForceStartQuest(std::uint32_t a_formID) const;
        [[nodiscard]] nlohmann::json DumpQuestVariables(std::uint32_t a_formID) const;
        [[nodiscard]] nlohmann::json SetQuestStage(std::uint32_t a_formID, std::uint16_t a_stage) const;
        [[nodiscard]] nlohmann::json StopQuest(std::uint32_t a_formID, bool a_confirmed) const;
        [[nodiscard]] nlohmann::json ResetQuest(std::uint32_t a_formID, bool a_confirmed) const;
        [[nodiscard]] nlohmann::json SpawnCreature(std::uint32_t a_formID, std::uint32_t a_count) const;
        [[nodiscard]] nlohmann::json SpawnForm(std::uint32_t a_formID, std::uint32_t a_count) const;
        [[nodiscard]] nlohmann::json SpawnLeveled(std::uint32_t a_formID, std::uint32_t a_count) const;
        [[nodiscard]] nlohmann::json PlayHolotape(std::uint32_t a_formID, bool a_stop) const;
        [[nodiscard]] nlohmann::json BuildStoryManagerTree() const;
        [[nodiscard]] nlohmann::json StartStoryNodeQuests(std::uint32_t a_formID) const;
        [[nodiscard]] nlohmann::json SendScriptStoryEvent(const std::string& a_keyword) const;
        [[nodiscard]] nlohmann::json BuildRandomEncounters() const;
        [[nodiscard]] nlohmann::json FireEncounterTrigger(std::uint32_t a_formID) const;
        [[nodiscard]] nlohmann::json AddItemToInventory(std::uint32_t a_formID, std::uint32_t a_count, std::uint32_t a_ammoCount = 0) const;
        [[nodiscard]] nlohmann::json EquipOnPlayer(std::uint32_t a_formID, std::uint32_t a_ammoCount) const;
        [[nodiscard]] nlohmann::json ChangeSpell(std::uint32_t a_actorID, std::uint32_t a_spellID, bool a_add) const;
        [[nodiscard]] nlohmann::json TeleportToInteriorCell(std::uint32_t a_formID) const;
        [[nodiscard]] nlohmann::json TeleportToExteriorCell(std::uint32_t a_formID) const;
        [[nodiscard]] nlohmann::json TeleportToExteriorCoordinates(
            std::uint32_t a_worldspaceFormID,
            std::int32_t a_gridX,
            std::int32_t a_gridY) const;
        [[nodiscard]] nlohmann::json TeleportToWorldspace(std::uint32_t a_formID) const;
        [[nodiscard]] nlohmann::json SetVariable(
            std::string_view a_kind,
            std::string_view a_key,
            std::optional<std::uint32_t> a_formID,
            const nlohmann::json& a_value,
            bool a_restore) const;
        [[nodiscard]] nlohmann::json ExecuteConsoleCommand(std::string a_command) const;
        [[nodiscard]] nlohmann::json RunCommandPreset(std::string_view a_preset) const;
        [[nodiscard]] nlohmann::json ManageCommandPresets(const nlohmann::json& request) const;
        static console::CommandHistory& UserConsoleHistory();
        [[nodiscard]] nlohmann::json ApplyTargetAction(
            std::string_view a_mode,
            std::string_view a_action) const;
        [[nodiscard]] nlohmann::json AddBookmark(
            std::string a_kind,
            std::string a_label,
            std::optional<std::uint32_t> a_formID) const;
        [[nodiscard]] nlohmann::json RemoveBookmark(std::string_view a_id) const;
        [[nodiscard]] nlohmann::json TeleportBookmark(std::string_view a_id) const;
        [[nodiscard]] nlohmann::json ToggleFavorite(
            std::uint32_t a_formID,
            std::string a_kind) const;
        [[nodiscard]] nlohmann::json ToggleCommandFavorite(std::string a_preset) const;
        [[nodiscard]] nlohmann::json ClearActionHistory() const;
        [[nodiscard]] nlohmann::json ExportDiagnostics(const nlohmann::json& a_payload) const;
        [[nodiscard]] nlohmann::json DumpEquippedWeapon() const;

        void DumpCurrentCell() const;
        void PollConsoleSelection();
        void CaptureConsoleClick(RE::NiAVObject* a_geometry, bool a_nativeClick = true);

        RE::BSEventNotifyControl ProcessEvent(
            const RE::PositionPlayerEvent& a_event,
            RE::BSTEventSource<RE::PositionPlayerEvent>*) override;
        RE::BSEventNotifyControl ProcessEvent(
            const RE::TESCellAttachDetachEvent& a_event,
            RE::BSTEventSource<RE::TESCellAttachDetachEvent>*) override;
        RE::BSEventNotifyControl ProcessEvent(
            const RE::TESCellFullyLoadedEvent& a_event,
            RE::BSTEventSource<RE::TESCellFullyLoadedEvent>*) override;

    private:
        static RE::NiPointer<RE::TESObjectREFR> CurrentConsoleReference();
        [[nodiscard]] nlohmann::json BuildReferenceDetails(RE::TESObjectREFR* a_reference) const;
        DevToolsService() = default;

        void RecordLoadEvent(std::string a_event, RE::TESObjectCELL* a_cell, std::string a_detail = {});
        void EnsureCatalogIndex() const;
        void StartEditorIDIndexing();
        void LoadUserState();
        bool SaveUserState() const;
        nlohmann::json Saved(std::string a_action, std::string a_message) const;
        void ApplyPendingBookmarkTeleport() const;
        [[nodiscard]] std::optional<nlohmann::json> PollGodModeChange();
        void PollAutoGodMode();
        [[nodiscard]] std::optional<nlohmann::json> PollQuestVariableDump();
        [[nodiscard]] RE::TESObjectREFR* ResolveTarget(std::string_view a_mode) const;
        [[nodiscard]] nlohmann::json InspectReference(RE::TESObjectREFR* a_ref, RE::NiAVObject* a_geometry = nullptr) const;

        using CatalogPluginIndex =
            std::unordered_map<const RE::TESFile*, std::vector<std::uint32_t>>;
        struct ExteriorCellCatalogEntry {
            std::uint32_t worldspaceFormID{0};
            std::uint32_t loadedCellFormID{0};
            std::int32_t gridX{0};
            std::int32_t gridY{0};
        };
        using ExteriorCellPluginIndex =
            std::unordered_map<const RE::TESFile*, std::vector<ExteriorCellCatalogEntry>>;
        mutable std::shared_mutex catalogMutex_;
        mutable std::unordered_map<std::string, CatalogPluginIndex> catalogIndex_;
        mutable ExteriorCellPluginIndex exteriorCellIndex_;
        mutable bool catalogIndexReady_{false};

        // Built catalog pages keyed by kind/plugin/inclusion filters, so searching, sorting and paging
        // do not rebuild tens of thousands of rows on the main thread. Rows are stored as CBOR.
        mutable std::mutex catalogCacheMutex_;
        mutable std::unordered_map<std::string, std::shared_ptr<PreparedCatalog>> catalogCache_;
        mutable std::uint64_t catalogCacheClock_{0};

        mutable std::mutex userStateMutex_;
        mutable nlohmann::json userState_;
        mutable std::deque<nlohmann::json> actionHistory_;
        mutable std::unordered_map<std::string, nlohmann::json> originalVariableValues_;
        mutable std::optional<nlohmann::json> pendingBookmarkTeleport_;

        mutable std::mutex eventMutex_;
        std::deque<nlohmann::json> loadingEvents_;
        std::uint64_t loadingEventCount_{ 0 };

        mutable std::mutex selectionMutex_;
        nlohmann::json latestSelection_;
        std::uint32_t lastSelectedFormID_{0};

        struct PendingQuestVariableDump {
            std::uint32_t formID{0};
            std::string questArgument;
            std::string command;
            std::string bufferBeforeCommand;
            std::string latestBuffer;
            std::chrono::steady_clock::time_point startedAt;
            std::chrono::steady_clock::time_point lastChangedAt;
            bool deferredOutputObserved{false};
        };
        mutable std::mutex questVariableDumpMutex_;
        mutable std::optional<PendingQuestVariableDump> pendingQuestVariableDump_;

        struct PendingGodModeChange {
            bool enabled{false};
            std::chrono::steady_clock::time_point startedAt;
        };
        mutable std::mutex godModeMutex_;
        mutable std::optional<PendingGodModeChange> pendingGodModeChange_;
        AutoGodModeLoadState autoGodModeLoad_;

        std::jthread consoleMonitor_;
        std::jthread editorIDIndexer_;
        std::atomic_bool installed_{false};
    };
}
