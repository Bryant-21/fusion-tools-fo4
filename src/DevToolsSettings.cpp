#include "fusionframework/Config.h"
#include "fusionframework/Paths.h"
#include "DevToolsSettings.h"
#include "GameText.h"
#include "Hotkeys.h"
#include "ui/ConsoleSelection.h"
#include "console/ConsoleLayout.h"

#include <cmath>
#include <cstdlib>

namespace fusiontools {
    namespace {
        constexpr auto kSettingsSection = "Settings";
        constexpr auto kHotkeysSection = "Hotkeys";
        constexpr auto kCameraSection = "Camera";
        constexpr auto kCameraFovOverride = "FovOverride";
        constexpr std::array<const char*, DevToolsSettings::kCameraFovCount> kCameraFovKeys{
            "FirstPersonFOV",
            "ThirdPersonFOV",
            "ThirdPersonAimFOV",
            "FirstPersonPowerArmorFOV",
            "ThirdPersonPowerArmorFOV",
            "ViewmodelFOV",
        };
        constexpr auto kFilmSection = "FilmCamera";
        constexpr auto kCopyFormIDOnSpawn = "CopyFormIDOnSpawn";
        constexpr auto kConsoleCopyFields = "ConsoleCopyFields";
        constexpr auto kAutoGodMode = "AutoGodMode";
        constexpr auto kCharacterPreview = "CharacterPreview";
        constexpr auto kFilmCamera = "FilmCamera";
        constexpr auto kEnhancedConsole = "EnhancedConsole";
        constexpr auto kConsoleSelectionHighlight = "ConsoleSelectionHighlight";
        constexpr auto kConsoleHighlightOnlyWhileOpen = "ConsoleHighlightOnlyWhileOpen";
        constexpr auto kConsoleHideWithMenus = "ConsoleHideWithMenus";
        constexpr auto kConsoleShowInvisible = "ConsoleShowInvisible";
        constexpr auto kConsoleClickPlayer = "ConsoleClickPlayer";
        constexpr auto kConsoleClickInvisible = "ConsoleClickInvisible";
        constexpr auto kConsoleHeightRatio = "ConsoleHeightRatio";
        constexpr auto kConsoleAutoPRID = "ConsoleAutoPRID";
        constexpr auto kDumpConsoleSelectionToLog = "DumpConsoleSelectionToLog";
        constexpr auto kLogAnimationEvents = "LogAnimationEvents";
        constexpr auto kLogAttackData = "LogAttackData";
        constexpr auto kLogWeaponGraphs = "LogWeaponGraphs";
        constexpr auto kLogLocomotion = "LogLocomotion";
        constexpr auto kLogDialogueCamera = "LogDialogueCamera";
        constexpr auto kPumpShotgunRangeProbe = "PumpShotgunRangeProbe";
        constexpr auto kLogCatalogRequests = "LogCatalogRequests";
        constexpr auto kKeepSearchText = "KeepSearchText";
        constexpr auto kSidebarCollapsed = "SidebarCollapsed";
        constexpr auto kRailCollapsed = "PluginRailCollapsed";
        constexpr auto kFullscreen = "Fullscreen";
        constexpr auto kHideTestEquipmentRecords = "HideTestEquipmentRecords";
        constexpr auto kHideCreatureEquipmentRecords = "HideCreatureEquipmentRecords";
        constexpr auto kHideUnplayableEquipmentRecords = "HideUnplayableEquipmentRecords";
        constexpr auto kHideCutEquipmentRecords = "HideCutEquipmentRecords";
        constexpr auto kSpawnQuantity = "SpawnQuantity";
        constexpr auto kIncludeWeaponAmmo = "IncludeWeaponAmmo";
        constexpr auto kUiSection = "UI";
        constexpr auto kRecentPlugins = "RecentPlugins";
        constexpr auto kLastPage = "LastPage";
        constexpr auto kLastPlugin = "LastPlugin";
        constexpr auto kTextInputs = "TextInputs";
        constexpr std::size_t kMaxRecentPlugins = 5;

        const std::filesystem::path& SettingsPath()
        {
            static const auto path = fusionframework::paths::GameRoot() / "Data" / "F4SE" / "Plugins" / "FusionTools.toml";
            return path;
        }

        // Missing keys read as defaults, so nothing is written until a setting is saved.
        fusionframework::config::Store& SettingsStore()
        {
            static fusionframework::config::Store store(SettingsPath(), "");
            return store;
        }

        bool Put(const char* a_section, std::string_view a_key, const auto& a_value)
        {
            const bool saved = SettingsStore().Update([&](fusionframework::config::Document& document) {
                document.Set(a_section, a_key, a_value);
            });
            if (!saved) REX::WARN("FusionTools could not save setting {}", PathText(SettingsPath()));
            return saved;
        }

        bool ReadBool(const fusionframework::config::Document& a_document, const char* a_key, const char* a_section = kSettingsSection)
        {
            return a_document.GetBool(a_section, a_key, false);
        }

        // 0 = not overridden: the camera controller uses its captured vanilla value.
        float ReadCameraFov(const fusionframework::config::Document& a_document, const char* a_key)
        {
            const auto value = static_cast<float>(a_document.GetFloat(kCameraSection, a_key, 0.0));
            if (!std::isfinite(value) || value <= 0.0f) {
                return 0.0f;
            }
            return std::clamp(value, 1.0f, 179.0f);
        }

        std::uint32_t ReadSpawnQuantity(const fusionframework::config::Document& a_document)
        {
            return static_cast<std::uint32_t>(std::clamp<std::int64_t>(a_document.GetInt(kSettingsSection, kSpawnQuantity, 1), 1, 10000));
        }

    }

    DevToolsSettings& DevToolsSettings::Get()
    {
        static DevToolsSettings instance;
        return instance;
    }

    void DevToolsSettings::Load()
    {
        const auto document = SettingsStore().Load();
        copyFormIDOnSpawn_.store(ReadBool(document, kCopyFormIDOnSpawn), std::memory_order_relaxed);
        const auto fields = static_cast<std::uint32_t>(document.GetInt(kSettingsSection, kConsoleCopyFields, 0)) & ui::kAllConsoleCopyFields;
        consoleCopyFields_.store(fields, std::memory_order_relaxed);
        autoGodMode_.store(ReadBool(document, kAutoGodMode), std::memory_order_relaxed);
        characterPreview_.store(ReadBool(document, kCharacterPreview), std::memory_order_relaxed);
        filmCameraEnabled_.store(ReadBool(document, kFilmCamera), std::memory_order_relaxed);
        enhancedConsole_.store(document.GetBool(kSettingsSection, kEnhancedConsole, true), std::memory_order_relaxed);
        consoleSelectionHighlight_.store(document.GetBool(kSettingsSection, kConsoleSelectionHighlight, true), std::memory_order_relaxed);
        consoleHighlightOnlyWhileOpen_.store(ReadBool(document, kConsoleHighlightOnlyWhileOpen), std::memory_order_relaxed);
        consoleHideWithMenus_.store(ReadBool(document, kConsoleHideWithMenus), std::memory_order_relaxed);
        consoleShowInvisible_.store(ReadBool(document, kConsoleShowInvisible), std::memory_order_relaxed);
        consoleClickPlayer_.store(ReadBool(document, kConsoleClickPlayer), std::memory_order_relaxed);
        consoleClickInvisible_.store(ReadBool(document, kConsoleClickInvisible), std::memory_order_relaxed);
        consoleAutoPRID_.store(ReadBool(document, kConsoleAutoPRID), std::memory_order_relaxed);
        consoleHeightRatio_.store(console::HeightRatio(static_cast<float>(document.GetFloat(kSettingsSection, kConsoleHeightRatio, 0.30))), std::memory_order_relaxed);
        dumpConsoleSelectionToLog_.store(
            ReadBool(document, kDumpConsoleSelectionToLog), std::memory_order_relaxed);
        logAnimationEvents_.store(ReadBool(document, kLogAnimationEvents), std::memory_order_relaxed);
        logAttackData_.store(ReadBool(document, kLogAttackData), std::memory_order_relaxed);
        logWeaponGraphs_.store(ReadBool(document, kLogWeaponGraphs), std::memory_order_relaxed);
        logLocomotion_.store(ReadBool(document, kLogLocomotion), std::memory_order_relaxed);
        logDialogueCamera_.store(ReadBool(document, kLogDialogueCamera), std::memory_order_relaxed);
        pumpShotgunRangeProbe_.store(ReadBool(document, kPumpShotgunRangeProbe), std::memory_order_relaxed);
        logCatalogRequests_.store(ReadBool(document, kLogCatalogRequests), std::memory_order_relaxed);
        keepSearchText_.store(ReadBool(document, kKeepSearchText), std::memory_order_relaxed);
        sidebarCollapsed_.store(ReadBool(document, kSidebarCollapsed), std::memory_order_relaxed);
        railCollapsed_.store(ReadBool(document, kRailCollapsed), std::memory_order_relaxed);
        fullscreen_.store(ReadBool(document, kFullscreen), std::memory_order_relaxed);
        hideTestEquipmentRecords_.store(
            ReadBool(document, kHideTestEquipmentRecords), std::memory_order_relaxed);
        hideCreatureEquipmentRecords_.store(
            ReadBool(document, kHideCreatureEquipmentRecords), std::memory_order_relaxed);
        hideUnplayableEquipmentRecords_.store(
            ReadBool(document, kHideUnplayableEquipmentRecords), std::memory_order_relaxed);
        hideCutEquipmentRecords_.store(ReadBool(document, kHideCutEquipmentRecords), std::memory_order_relaxed);
        spawnQuantity_.store(ReadSpawnQuantity(document), std::memory_order_relaxed);
        includeWeaponAmmo_.store(document.GetBool(kSettingsSection, kIncludeWeaponAmmo, true), std::memory_order_relaxed);
        cameraFovOverride_.store(
            ReadBool(document, kCameraFovOverride, kCameraSection), std::memory_order_relaxed);
        for (std::size_t index = 0; index < kCameraFovCount; ++index) {
            cameraFov_[index].store(ReadCameraFov(document, kCameraFovKeys[index]), std::memory_order_relaxed);
        }
        for (std::size_t shot = 0; shot < filmShots_.size(); ++shot) {
            const std::string name = FilmCamera::kShotNames[shot];
            const auto& fallback = FilmCamera::kDefaults[shot];
            const auto read = [&](const char* a_part, float a_default) {
                return static_cast<float>(document.GetFloat(kFilmSection, name + a_part, a_default));
            };
            filmShots_[shot].store(FilmCamera::Valid({ read("Angle", fallback.angle), read("Height", fallback.height),
                read("Distance", fallback.distance) }, fallback));
        }
        {
            std::scoped_lock lock(textMutex_);
            recentPlugins_.clear();
            const auto recent = document.GetString(kUiSection, kRecentPlugins, "");
            for (std::size_t start = 0; start < recent.size() && recentPlugins_.size() < kMaxRecentPlugins;) {
                const auto end = std::min(recent.find('|', start), recent.size());
                if (end > start) recentPlugins_.push_back(AnsiText(recent.substr(start, end - start)));
                start = end + 1;
            }
            lastPage_ = document.GetString(kUiSection, kLastPage, "");
            lastPlugin_ = AnsiText(document.GetString(kUiSection, kLastPlugin, ""));
            if (lastPlugin_.empty()) lastPlugin_ = "*";
            textInputs_ = nlohmann::json::parse(document.GetString(kUiSection, kTextInputs, ""), nullptr, false);
            if (!textInputs_.is_object()) textInputs_ = nlohmann::json::object();
        }
        REX::INFO(
            "FusionTools settings loaded: copyFormID={} consoleDump={} animLog={} attackLog={} locomotionLog={} catalogLog={} keepSearch={} equipmentFilters=[{},{},{}] spawnQuantity={} path={}",
            CopyFormIDOnSpawn(),
            DumpConsoleSelectionToLog(),
            LogAnimationEvents(),
            LogAttackData(),
            LogLocomotion(),
            LogCatalogRequests(),
            KeepSearchText(),
            HideTestEquipmentRecords(),
            HideCreatureEquipmentRecords(),
            HideUnplayableEquipmentRecords(),
            SpawnQuantity(),
            PathText(SettingsPath()));
    }

    void DevToolsSettings::MoveHotkeys()
    {
        const auto old = SettingsStore().Load();
        if (!old.Table(kHotkeysSection)) return;
        const auto changed = [&](const hotkeys::Hotkey& a_hotkey) {
            const auto key = old.TryGetInt(kHotkeysSection, a_hotkey.id);
            return key && *key >= 0 && *key <= 0xFF && *key != a_hotkey.key;
        };
        if (std::ranges::any_of(hotkeys::kAll, changed)) {
            fusionframework::config::Store shared(SettingsPath().parent_path() / "FusionUI.toml", "");
            const bool moved = shared.Update([&](fusionframework::config::Document& document) {
                for (const auto& hotkey : hotkeys::kAll) {
                    const auto saved = std::format("{}.{}", hotkeys::kProvider, hotkey.id);
                    if (changed(hotkey) && !document.Has(kHotkeysSection, saved))
                        document.Set(kHotkeysSection, saved, std::format("{},0", old.GetInt(kHotkeysSection, hotkey.id, 0)));
                }
            });
            if (!moved) {
                REX::WARN("FusionTools could not move its keys to FusionUI.toml; trying again next start");
                return;
            }
            REX::INFO("FusionTools moved its keys from FusionTools.toml to FusionUI.toml");
        }
        SettingsStore().Update([](fusionframework::config::Document& document) { document.Root().as_table().erase(kHotkeysSection); });
    }

    bool DevToolsSettings::CopyFormIDOnSpawn() const
    {
        return copyFormIDOnSpawn_.load(std::memory_order_relaxed);
    }

    std::uint32_t DevToolsSettings::ConsoleCopyFields() const
    {
        return consoleCopyFields_.load(std::memory_order_relaxed);
    }

    bool DevToolsSettings::AutoGodMode() const
    {
        return autoGodMode_.load(std::memory_order_relaxed);
    }

    bool DevToolsSettings::EnhancedConsole() const
    {
        return enhancedConsole_.load(std::memory_order_relaxed);
    }

    bool DevToolsSettings::ConsoleSelectionHighlight() const
    {
        return consoleSelectionHighlight_.load(std::memory_order_relaxed);
    }

    bool DevToolsSettings::ConsoleHighlightOnlyWhileOpen() const { return consoleHighlightOnlyWhileOpen_.load(std::memory_order_relaxed); }
    bool DevToolsSettings::ConsoleHideWithMenus() const { return consoleHideWithMenus_.load(std::memory_order_relaxed); }
    bool DevToolsSettings::ConsoleShowInvisible() const { return consoleShowInvisible_.load(std::memory_order_relaxed); }
    bool DevToolsSettings::ConsoleClickPlayer() const { return consoleClickPlayer_.load(std::memory_order_relaxed); }
    bool DevToolsSettings::ConsoleClickInvisible() const { return consoleClickInvisible_.load(std::memory_order_relaxed); }
    void DevToolsSettings::SetConsoleClickPlayer(bool a_enabled) {
        consoleClickPlayer_.store(a_enabled, std::memory_order_relaxed); Save(kConsoleClickPlayer, a_enabled);
    }
    void DevToolsSettings::SetConsoleClickInvisible(bool a_enabled) {
        consoleClickInvisible_.store(a_enabled, std::memory_order_relaxed); Save(kConsoleClickInvisible, a_enabled);
    }
    void DevToolsSettings::SetConsoleHighlightOnlyWhileOpen(bool a_enabled) {
        consoleHighlightOnlyWhileOpen_.store(a_enabled, std::memory_order_relaxed); Save(kConsoleHighlightOnlyWhileOpen, a_enabled);
    }
    void DevToolsSettings::SetConsoleHideWithMenus(bool a_enabled) {
        consoleHideWithMenus_.store(a_enabled, std::memory_order_relaxed); Save(kConsoleHideWithMenus, a_enabled);
    }
    void DevToolsSettings::SetConsoleShowInvisible(bool a_enabled) {
        consoleShowInvisible_.store(a_enabled, std::memory_order_relaxed); Save(kConsoleShowInvisible, a_enabled);
    }
    std::uint32_t DevToolsSettings::ConsoleSelectionHighlightColor() const {
        const auto hud = RE::HUDMenuUtils::GetGameplayHUDColor();
        const auto channel = [](float value) { return static_cast<std::uint32_t>(std::clamp(value, 0.0F, 1.0F) * 255.0F + 0.5F); };
        return 0x1F000000u | channel(hud.r) | channel(hud.g) << 8 | channel(hud.b) << 16;
    }
    float DevToolsSettings::ConsoleHeightRatio() const { return consoleHeightRatio_.load(std::memory_order_relaxed); }
    bool DevToolsSettings::ConsoleAutoPRID() const { return consoleAutoPRID_.load(std::memory_order_relaxed); }
    void DevToolsSettings::SetConsoleAutoPRID(bool a_enabled) {
        consoleAutoPRID_.store(a_enabled, std::memory_order_relaxed); Save(kConsoleAutoPRID, a_enabled);
    }
    void DevToolsSettings::SetConsoleHeightRatio(float a_ratio) {
        const auto ratio = console::HeightRatio(a_ratio);
        consoleHeightRatio_.store(ratio, std::memory_order_relaxed);
        Put(kSettingsSection, kConsoleHeightRatio, ratio);
    }

    bool DevToolsSettings::DumpConsoleSelectionToLog() const
    {
        return dumpConsoleSelectionToLog_.load(std::memory_order_relaxed);
    }

    bool DevToolsSettings::LogAnimationEvents() const
    {
        return logAnimationEvents_.load(std::memory_order_relaxed);
    }

    bool DevToolsSettings::LogAttackData() const
    {
        return logAttackData_.load(std::memory_order_relaxed);
    }

    bool DevToolsSettings::LogWeaponGraphs() const
    {
        return logWeaponGraphs_.load(std::memory_order_relaxed);
    }

    bool DevToolsSettings::LogLocomotion() const
    {
        return logLocomotion_.load(std::memory_order_relaxed);
    }

    bool DevToolsSettings::LogDialogueCamera() const
    {
        return logDialogueCamera_.load(std::memory_order_relaxed);
    }

    bool DevToolsSettings::LogCatalogRequests() const
    {
        return logCatalogRequests_.load(std::memory_order_relaxed);
    }

    bool DevToolsSettings::PumpShotgunRangeProbe() const
    {
        return pumpShotgunRangeProbe_.load(std::memory_order_relaxed);
    }

    bool DevToolsSettings::KeepSearchText() const
    {
        return keepSearchText_.load(std::memory_order_relaxed);
    }

    bool DevToolsSettings::HideTestEquipmentRecords() const
    {
        return hideTestEquipmentRecords_.load(std::memory_order_relaxed);
    }

    bool DevToolsSettings::HideCreatureEquipmentRecords() const
    {
        return hideCreatureEquipmentRecords_.load(std::memory_order_relaxed);
    }

    bool DevToolsSettings::HideUnplayableEquipmentRecords() const
    {
        return hideUnplayableEquipmentRecords_.load(std::memory_order_relaxed);
    }

    bool DevToolsSettings::IncludeWeaponAmmo() const
    {
        return includeWeaponAmmo_.load(std::memory_order_relaxed);
    }

    std::uint32_t DevToolsSettings::SpawnQuantity() const
    {
        return spawnQuantity_.load(std::memory_order_relaxed);
    }

    bool DevToolsSettings::CameraFovOverride() const
    {
        return cameraFovOverride_.load(std::memory_order_relaxed);
    }

    float DevToolsSettings::CameraFov(std::size_t a_index) const
    {
        return a_index < kCameraFovCount ? cameraFov_[a_index].load(std::memory_order_relaxed) : 0.0f;
    }

    FilmCamera::Framing DevToolsSettings::FilmShot(std::size_t a_shot) const
    {
        return filmShots_[a_shot].load();
    }

    void DevToolsSettings::SetCopyFormIDOnSpawn(bool a_enabled)
    {
        copyFormIDOnSpawn_.store(a_enabled, std::memory_order_relaxed);
        Save(kCopyFormIDOnSpawn, a_enabled);
    }

    void DevToolsSettings::SetConsoleCopyField(std::uint32_t a_field, bool a_enabled)
    {
        if (a_field != ui::FullReport && a_field != ui::BaseID && a_field != ui::ReferenceID) return;
        const auto previous = a_enabled ? consoleCopyFields_.fetch_or(a_field, std::memory_order_relaxed) :
                                          consoleCopyFields_.fetch_and(~a_field, std::memory_order_relaxed);
        Save(kConsoleCopyFields, a_enabled ? previous | a_field : previous & ~a_field);
    }

    void DevToolsSettings::SetAutoGodMode(bool a_enabled)
    {
        autoGodMode_.store(a_enabled, std::memory_order_relaxed);
        Save(kAutoGodMode, a_enabled);
    }

    bool DevToolsSettings::CharacterPreview() const
    {
        return characterPreview_.load(std::memory_order_relaxed);
    }

    void DevToolsSettings::SetCharacterPreview(bool a_enabled)
    {
        characterPreview_.store(a_enabled, std::memory_order_relaxed);
        Save(kCharacterPreview, a_enabled);
    }

    bool DevToolsSettings::FilmCameraEnabled() const
    {
        return filmCameraEnabled_.load(std::memory_order_relaxed);
    }

    void DevToolsSettings::SetFilmCameraEnabled(bool a_enabled)
    {
        filmCameraEnabled_.store(a_enabled, std::memory_order_relaxed);
        Save(kFilmCamera, a_enabled);
    }

    void DevToolsSettings::ResetSettingsPage()
    {
        const bool saved = SettingsStore().Update([](fusionframework::config::Document& document) {
            for (const auto* key : { kCopyFormIDOnSpawn, kConsoleCopyFields, kAutoGodMode, kCharacterPreview, kFilmCamera, kEnhancedConsole, kConsoleSelectionHighlight,
                     kConsoleHighlightOnlyWhileOpen, kConsoleHideWithMenus, kConsoleShowInvisible, kConsoleAutoPRID, kConsoleClickPlayer, kConsoleClickInvisible, kDumpConsoleSelectionToLog,
                     kLogCatalogRequests })
                document.Remove(kSettingsSection, key);
        });
        if (!saved) REX::WARN("FusionTools could not reset settings in {}", PathText(SettingsPath()));
        Load();
    }

    void DevToolsSettings::SetEnhancedConsole(bool a_enabled)
    {
        enhancedConsole_.store(a_enabled, std::memory_order_relaxed);
        Save(kEnhancedConsole, a_enabled);
    }

    void DevToolsSettings::SetConsoleSelectionHighlight(bool a_enabled)
    {
        consoleSelectionHighlight_.store(a_enabled, std::memory_order_relaxed);
        Save(kConsoleSelectionHighlight, a_enabled);
    }

    void DevToolsSettings::SetDumpConsoleSelectionToLog(bool a_enabled)
    {
        dumpConsoleSelectionToLog_.store(a_enabled, std::memory_order_relaxed);
        Save(kDumpConsoleSelectionToLog, a_enabled);
    }

    void DevToolsSettings::SetLogAnimationEvents(bool a_enabled)
    {
        logAnimationEvents_.store(a_enabled, std::memory_order_relaxed);
        Save(kLogAnimationEvents, a_enabled);
    }

    void DevToolsSettings::SetLogWeaponGraphs(bool a_enabled)
    {
        logWeaponGraphs_.store(a_enabled, std::memory_order_relaxed);
        Save(kLogWeaponGraphs, a_enabled);
    }

    void DevToolsSettings::SetLogAttackData(bool a_enabled)
    {
        logAttackData_.store(a_enabled, std::memory_order_relaxed);
        Save(kLogAttackData, a_enabled);
    }

    void DevToolsSettings::SetLogLocomotion(bool a_enabled)
    {
        logLocomotion_.store(a_enabled, std::memory_order_relaxed);
        Save(kLogLocomotion, a_enabled);
    }

    void DevToolsSettings::SetLogCatalogRequests(bool a_enabled)
    {
        logCatalogRequests_.store(a_enabled, std::memory_order_relaxed);
        Save(kLogCatalogRequests, a_enabled);
    }

    bool DevToolsSettings::SidebarCollapsed() const
    {
        return sidebarCollapsed_.load(std::memory_order_relaxed);
    }

    bool DevToolsSettings::RailCollapsed() const
    {
        return railCollapsed_.load(std::memory_order_relaxed);
    }

    void DevToolsSettings::SetRailCollapsed(bool a_collapsed)
    {
        railCollapsed_.store(a_collapsed, std::memory_order_relaxed);
        Save(kRailCollapsed, a_collapsed);
    }

    bool DevToolsSettings::Fullscreen() const
    {
        return fullscreen_.load(std::memory_order_relaxed);
    }

    void DevToolsSettings::SetFullscreen(bool a_fullscreen)
    {
        fullscreen_.store(a_fullscreen, std::memory_order_relaxed);
        Save(kFullscreen, a_fullscreen);
    }

    void DevToolsSettings::SetSidebarCollapsed(bool a_collapsed)
    {
        sidebarCollapsed_.store(a_collapsed, std::memory_order_relaxed);
        Save(kSidebarCollapsed, a_collapsed);
    }

    void DevToolsSettings::SetKeepSearchText(bool a_enabled)
    {
        keepSearchText_.store(a_enabled, std::memory_order_relaxed);
        Save(kKeepSearchText, a_enabled);
    }

    void DevToolsSettings::SetHideTestEquipmentRecords(bool a_enabled)
    {
        hideTestEquipmentRecords_.store(a_enabled, std::memory_order_relaxed);
        Save(kHideTestEquipmentRecords, a_enabled);
    }

    void DevToolsSettings::SetHideCreatureEquipmentRecords(bool a_enabled)
    {
        hideCreatureEquipmentRecords_.store(a_enabled, std::memory_order_relaxed);
        Save(kHideCreatureEquipmentRecords, a_enabled);
    }

    void DevToolsSettings::SetHideUnplayableEquipmentRecords(bool a_enabled)
    {
        hideUnplayableEquipmentRecords_.store(a_enabled, std::memory_order_relaxed);
        Save(kHideUnplayableEquipmentRecords, a_enabled);
    }

    bool DevToolsSettings::HideCutEquipmentRecords() const
    {
        return hideCutEquipmentRecords_.load(std::memory_order_relaxed);
    }

    void DevToolsSettings::SetHideCutEquipmentRecords(bool a_enabled)
    {
        hideCutEquipmentRecords_.store(a_enabled, std::memory_order_relaxed);
        Save(kHideCutEquipmentRecords, a_enabled);
    }

    void DevToolsSettings::SetSpawnQuantity(std::uint32_t a_quantity)
    {
        const auto quantity = std::clamp(a_quantity, 1u, 10000u);
        spawnQuantity_.store(quantity, std::memory_order_relaxed);
        Save(kSpawnQuantity, quantity);
    }

    void DevToolsSettings::SetIncludeWeaponAmmo(bool a_enabled)
    {
        includeWeaponAmmo_.store(a_enabled, std::memory_order_relaxed);
        Save(kIncludeWeaponAmmo, a_enabled);
    }

    void DevToolsSettings::SetCameraFovOverride(bool a_enabled)
    {
        cameraFovOverride_.store(a_enabled, std::memory_order_relaxed);
        Put(kCameraSection, kCameraFovOverride, a_enabled);
    }

    void DevToolsSettings::SetCameraFov(std::size_t a_index, float a_value)
    {
        if (a_index >= kCameraFovCount) {
            return;
        }
        const auto value = std::isfinite(a_value) && a_value > 0.0f ?
                               std::clamp(a_value, 1.0f, 179.0f) :
                               0.0f;
        cameraFov_[a_index].store(value, std::memory_order_relaxed);
        Put(kCameraSection, kCameraFovKeys[a_index], value);
    }

    void DevToolsSettings::SetFilmShot(std::size_t a_shot, const FilmCamera::Framing& a_framing)
    {
        filmShots_[a_shot].store(FilmCamera::Valid(a_framing, FilmCamera::kDefaults[a_shot]));
    }

    void DevToolsSettings::SaveFilmShots()
    {
        const bool saved = SettingsStore().Update([this](fusionframework::config::Document& document) {
            for (std::size_t shot = 0; shot < filmShots_.size(); ++shot) {
                const std::string name = FilmCamera::kShotNames[shot];
                const auto framing = FilmShot(shot);
                document.Set(kFilmSection, name + "Angle", framing.angle);
                document.Set(kFilmSection, name + "Height", framing.height);
                document.Set(kFilmSection, name + "Distance", framing.distance);
            }
        });
        if (!saved) REX::WARN("FusionTools could not save the film shots in {}", PathText(SettingsPath()));
    }

    std::vector<std::string> DevToolsSettings::RecentPlugins() const
    {
        std::scoped_lock lock(textMutex_);
        return recentPlugins_;
    }

    std::string DevToolsSettings::LastPage() const
    {
        std::scoped_lock lock(textMutex_);
        return lastPage_;
    }

    std::string DevToolsSettings::LastPlugin() const
    {
        std::scoped_lock lock(textMutex_);
        return lastPlugin_;
    }

    void DevToolsSettings::SetLastPlugin(std::string a_plugin)
    {
        {
            std::scoped_lock lock(textMutex_);
            if (lastPlugin_ == a_plugin) return;
            lastPlugin_ = a_plugin;
        }
        Put(kUiSection, kLastPlugin, Utf8(a_plugin));
    }

    nlohmann::json DevToolsSettings::TextInputs() const
    {
        std::scoped_lock lock(textMutex_);
        return textInputs_;
    }

    void DevToolsSettings::SetTextInputs(nlohmann::json a_inputs)
    {
        if (!a_inputs.is_object()) return;
        {
            std::scoped_lock lock(textMutex_);
            if (textInputs_ == a_inputs) return;
            textInputs_ = a_inputs;
        }
        Put(kUiSection, kTextInputs, a_inputs.dump(-1, ' ', true, nlohmann::json::error_handler_t::replace));
    }

    void DevToolsSettings::SetRecentPlugins(const std::vector<std::string>& a_plugins)
    {
        std::string joined;
        {
            std::scoped_lock lock(textMutex_);
            recentPlugins_.clear();
            for (const auto& plugin : a_plugins) {
                if (plugin.empty() || plugin.contains('|') || recentPlugins_.size() >= kMaxRecentPlugins) continue;
                recentPlugins_.push_back(plugin);
                joined += (joined.empty() ? "" : "|") + plugin;
            }
        }
        Put(kUiSection, kRecentPlugins, Utf8(joined));
    }

    void DevToolsSettings::SetLastPage(std::string a_page)
    {
        {
            std::scoped_lock lock(textMutex_);
            if (lastPage_ == a_page) return;
            lastPage_ = a_page;
        }
        Put(kUiSection, kLastPage, a_page);
    }

    void DevToolsSettings::Save(std::string_view a_key, bool a_enabled)
    {
        Put(kSettingsSection, a_key, a_enabled);
    }

    void DevToolsSettings::Save(std::string_view a_key, std::uint32_t a_value)
    {
        Put(kSettingsSection, a_key, static_cast<std::int64_t>(a_value));
    }
}
