#pragma once

#include "pch.h"

#include <array>

namespace fusiontools {
    class DevToolsSettings {
    public:
        static constexpr std::size_t kCameraFovCount = 6;

        static DevToolsSettings& Get();

        void Load();
        // Leaves the Dev Tools window's own state alone.
        void ResetSettingsPage();

        [[nodiscard]] bool CopyFormIDOnSpawn() const;
        [[nodiscard]] std::uint32_t ConsoleCopyFields() const;
        [[nodiscard]] bool AutoGodMode() const;
        [[nodiscard]] bool CharacterPreview() const;
        [[nodiscard]] bool EnhancedConsole() const;
        [[nodiscard]] bool ConsoleSelectionHighlight() const;
        [[nodiscard]] bool ConsoleHighlightOnlyWhileOpen() const;
        [[nodiscard]] bool ConsoleHideWithMenus() const;
        [[nodiscard]] bool ConsoleShowInvisible() const;
        [[nodiscard]] bool ConsoleClickPlayer() const;
        [[nodiscard]] bool ConsoleClickInvisible() const;
        // Live HUD RGB with 12% opacity, packed for iConsoleSelectedRefColor:Menu (0xAABBGGRR).
        [[nodiscard]] std::uint32_t ConsoleSelectionHighlightColor() const;
        [[nodiscard]] float ConsoleHeightRatio() const;
        [[nodiscard]] bool ConsoleAutoPRID() const;
        [[nodiscard]] bool DumpConsoleSelectionToLog() const;
        [[nodiscard]] bool LogAnimationEvents() const;
        [[nodiscard]] bool LogAttackData() const;
        [[nodiscard]] bool LogWeaponGraphs() const;
        [[nodiscard]] bool LogLocomotion() const;
        [[nodiscard]] bool LogDialogueCamera() const;
        [[nodiscard]] bool PumpShotgunRangeProbe() const;
        [[nodiscard]] bool LogCatalogRequests() const;
        [[nodiscard]] bool KeepSearchText() const;
        [[nodiscard]] bool SidebarCollapsed() const;
        [[nodiscard]] bool RailCollapsed() const;
        [[nodiscard]] bool Fullscreen() const;
        [[nodiscard]] bool HideTestEquipmentRecords() const;
        [[nodiscard]] bool HideCreatureEquipmentRecords() const;
        [[nodiscard]] bool HideUnplayableEquipmentRecords() const;
        [[nodiscard]] bool HideCutEquipmentRecords() const;
        [[nodiscard]] bool IncludeWeaponAmmo() const;
        [[nodiscard]] std::uint32_t SpawnQuantity() const;
        [[nodiscard]] std::uint32_t EngineLabHotkey() const;
        [[nodiscard]] std::uint32_t WorkbenchHotkey() const;
        [[nodiscard]] std::uint32_t FliesToggleHotkey() const;
        [[nodiscard]] std::uint32_t FliesReportHotkey() const;
        [[nodiscard]] std::uint32_t FliesActorSwapHotkey() const;
        [[nodiscard]] bool CameraFovOverride() const;
        [[nodiscard]] float CameraFov(std::size_t a_index) const;
        [[nodiscard]] std::vector<std::string> RecentPlugins() const;
        [[nodiscard]] std::string LastPage() const;
        // "*" (the default) = All plugins.
        [[nodiscard]] std::string LastPlugin() const;
        [[nodiscard]] nlohmann::json TextInputs() const;

        void SetCopyFormIDOnSpawn(bool a_enabled);
        void SetConsoleCopyField(std::uint32_t a_field, bool a_enabled);
        void SetAutoGodMode(bool a_enabled);
        void SetCharacterPreview(bool a_enabled);
        void SetEnhancedConsole(bool a_enabled);
        void SetConsoleSelectionHighlight(bool a_enabled);
        void SetConsoleHighlightOnlyWhileOpen(bool a_enabled);
        void SetConsoleHideWithMenus(bool a_enabled);
        void SetConsoleShowInvisible(bool a_enabled);
        void SetConsoleClickPlayer(bool a_enabled);
        void SetConsoleClickInvisible(bool a_enabled);
        void SetConsoleHeightRatio(float a_ratio);
        void SetConsoleAutoPRID(bool a_enabled);
        void SetDumpConsoleSelectionToLog(bool a_enabled);
        void SetLogAnimationEvents(bool a_enabled);
        void SetLogAttackData(bool a_enabled);
        void SetLogWeaponGraphs(bool a_enabled);
        void SetLogLocomotion(bool a_enabled);
        void SetLogCatalogRequests(bool a_enabled);
        void SetKeepSearchText(bool a_enabled);
        void SetSidebarCollapsed(bool a_collapsed);
        void SetRailCollapsed(bool a_collapsed);
        void SetFullscreen(bool a_fullscreen);
        void SetHideTestEquipmentRecords(bool a_enabled);
        void SetHideCreatureEquipmentRecords(bool a_enabled);
        void SetHideUnplayableEquipmentRecords(bool a_enabled);
        void SetHideCutEquipmentRecords(bool a_enabled);
        void SetSpawnQuantity(std::uint32_t a_quantity);
        void SetIncludeWeaponAmmo(bool a_enabled);
        void SetCameraFovOverride(bool a_enabled);
        void SetCameraFov(std::size_t a_index, float a_value);
        void SetRecentPlugins(const std::vector<std::string>& a_plugins);
        void SetLastPage(std::string a_page);
        void SetLastPlugin(std::string a_plugin);
        void SetTextInputs(nlohmann::json a_inputs);

    private:
        DevToolsSettings() = default;

        void Save(std::string_view a_key, bool a_enabled);
        void Save(std::string_view a_key, std::uint32_t a_value);

        std::atomic_bool copyFormIDOnSpawn_{false};
        std::atomic_uint32_t consoleCopyFields_{0};
        std::atomic_bool autoGodMode_{false};
        std::atomic_bool characterPreview_{false};
        std::atomic_bool enhancedConsole_{true};
        std::atomic_bool consoleSelectionHighlight_{true};
        std::atomic_bool consoleHighlightOnlyWhileOpen_{false};
        std::atomic_bool consoleHideWithMenus_{false};
        std::atomic_bool consoleShowInvisible_{false};
        std::atomic_bool consoleClickPlayer_{false};
        std::atomic_bool consoleClickInvisible_{false};
        std::atomic<float> consoleHeightRatio_{0.30F};
        std::atomic_bool consoleAutoPRID_{false};
        std::atomic_bool dumpConsoleSelectionToLog_{false};
        std::atomic_bool logAnimationEvents_{false};
        std::atomic_bool logAttackData_{false};
        std::atomic_bool logWeaponGraphs_{false};
        std::atomic_bool logLocomotion_{false};
        std::atomic_bool logDialogueCamera_{false};
        std::atomic_bool pumpShotgunRangeProbe_{false};
        std::atomic_bool logCatalogRequests_{false};
        std::atomic_bool keepSearchText_{false};
        std::atomic_bool sidebarCollapsed_{false};
        std::atomic_bool railCollapsed_{false};
        std::atomic_bool fullscreen_{false};
        std::atomic_bool hideTestEquipmentRecords_{false};
        std::atomic_bool hideCreatureEquipmentRecords_{false};
        std::atomic_bool hideUnplayableEquipmentRecords_{false};
        std::atomic_bool hideCutEquipmentRecords_{false};
        std::atomic_uint32_t spawnQuantity_{1};
        std::atomic_bool includeWeaponAmmo_{true};
        std::atomic_uint32_t engineLabHotkey_{0x24};
        std::atomic_uint32_t workbenchHotkey_{0x79};
        std::atomic_uint32_t fliesToggleHotkey_{0};
        std::atomic_uint32_t fliesReportHotkey_{0};
        std::atomic_uint32_t fliesActorSwapHotkey_{0};
        std::atomic_bool cameraFovOverride_{false};
        std::array<std::atomic<float>, kCameraFovCount> cameraFov_{};
        mutable std::mutex textMutex_;
        std::vector<std::string> recentPlugins_;
        std::string lastPage_;
        std::string lastPlugin_;
        nlohmann::json textInputs_ = nlohmann::json::object();
    };
}
