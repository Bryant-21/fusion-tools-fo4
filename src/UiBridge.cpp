#include "UiBridge.h"
#include "GameIDs.h"

#include "CameraFovController.h"
#include "FilmCamera.h"
#include "CharacterView.h"
#include "DevToolsService.h"
#include "DevToolsSettings.h"
#include "console/ConsoleBackend.h"
#include "ActorLab.h"
#include "PlayerLandProbe.h"
#include "ObjectPlacement.h"
#include "ui/DevToolsUI.h"
#include "ui/Model.h"
#include "ui/Post.h"
#include "ui/ConsoleInput.h"
#include "ui/ConsoleSelection.h"
#include "ui/UiText.h"
#include "fusionui/Tasks.h"
#include "fusionui/fo4/MenuRefs.h"

#include <Windows.h>

#include <charconv>

namespace fusiontools {
    namespace {
        std::optional<std::uint32_t> ParseFormID(const nlohmann::json& a_value)
        {
            if (a_value.is_number_unsigned()) {
                const auto value = a_value.get<std::uint64_t>();
                if (value <= std::numeric_limits<std::uint32_t>::max()) {
                    return static_cast<std::uint32_t>(value);
                }
                return std::nullopt;
            }
            if (!a_value.is_string()) {
                return std::nullopt;
            }
            auto text = a_value.get<std::string>();
            if (text.starts_with("0x") || text.starts_with("0X")) {
                text.erase(0, 2);
            }
            std::uint32_t value = 0;
            const auto parsed = std::from_chars(text.data(), text.data() + text.size(), value, 16);
            return !text.empty() && text.size() <= 8 && parsed.ec == std::errc{} &&
                           parsed.ptr == text.data() + text.size() ?
                       std::optional(value) : std::nullopt;
        }

    }

    bool UiBridge::CopyTextToClipboard(std::string_view a_text)
    {
        return ui::WriteClipboardText(a_text);
    }

    namespace {
        nlohmann::json Result(std::string a_action, bool a_success, std::string a_message)
        {
            return {
                { "action", std::move(a_action) },
                { "success", a_success },
                { "message", std::move(a_message) },
            };
        }

        // At the title screen the player exists without a cell or set-up actor values, and a console command first
        // runs the engine's pre-load reset there (`cow` hangs the game).
        bool ChangesGame(std::string_view a_action)
        {
            static constexpr std::string_view kActions[] = {
                "setGodMode", "setPlayerCollision", "consoleSelectionAction", "addSpell", "removeSpell", "targetAction",
                "runCommandPreset", "executeCommand", "teleportBookmark", "sendScriptStoryEvent", "startStoryNodeQuests",
                "fireEncounterTrigger", "playHolotape", "stopHolotape", "forceWeather", "warpToReference",
                "releaseWeatherOverride", "setGameHour", "setTimeScale", "setActorValue", "teleportInteriorCell",
                "teleportExteriorCell", "teleportWorldspace", "beginObjectPlacement", "forceStartQuest",
                "dumpQuestVariables", "setQuestStage", "stopQuest", "resetQuest", "spawnCreature", "spawnForm", "addItem",
                "equipItem", "spawnLeveled",
            };
            return std::ranges::find(kActions, a_action) != std::end(kActions);
        }

        void CloseConsoleIfOpen()
        {
            auto* messages = RE::UIMessageQueue::GetSingleton();
            if (!messages || !fusionui::fo4::menurefs::IsOpen<RE::Console>()) {
                return;
            }
            messages->AddMessage(RE::Console::MENU_NAME, RE::UI_MESSAGE_TYPE::kHide);
            REX::INFO("FusionTools closed the console before taking UI focus");
        }
    }

    UiBridge& UiBridge::Get()
    {
        static UiBridge instance;
        return instance;
    }

    void UiBridge::HandleAction(const nlohmann::json& a_request)
    {
        try {
            const auto& request = a_request;
            const auto action = request.value("action", "");
            auto& service = DevToolsService::Get();

            if (action == "consoleOpen" || action == "consoleClose" || action == "consoleSetInput" ||
                action == "consoleHistory" || action == "consoleComplete" || action == "consoleSubmit" ||
                action == "consoleRelease" || action == "consoleClear" || action == "consolePick" ||
                action == "consoleBatch" || action == "consoleCancelBatch" || action == "consoleBatchDraft" || action.starts_with("consolePreset")) {
                auto result = console::Backend::Get().HandleAction(request);
                const bool picked = action == "consolePick" && result.value("success", false);
                ui::Model::Get().AddResult(std::move(result));
                // The B21 console picks without the vanilla mouse-down that normally drives click capture
                // (copy, log, selection page); run it after the backend lock is released.
                static REL::Relocation<RE::NiPointer<RE::NiAVObject>*> geometry{ ids::Console::NonRefPick3D };
                if (picked && (RE::Console::GetCurrentPickREFR() || geometry->get())) service.CaptureConsoleClick(geometry->get(), false);
                return;
            }

            if (ChangesGame(action)) {
                const auto* player = RE::PlayerCharacter::GetSingleton();
                if (!player || !player->parentCell) {
                    PushActionResult(Result(action, false, i18n::Text("Player is not available")));
                    return;
                }
            }

            if (action == "uiOpened") {
                service.PollConsoleSelection();
                PushConsoleTarget();
                CloseConsoleIfOpen();
                PushSettings();
                PushCatalogs();
                PushDiagnostics(false);
                PushCommands();
                PushCameraFov();
                PushWorkspaceState();
                return;
            }
            if (action == "setRecentPlugins") {
                std::vector<std::string> plugins;
                for (const auto& plugin : request.value("plugins", nlohmann::json::array())) {
                    if (plugin.is_string()) plugins.push_back(plugin.get<std::string>());
                }
                DevToolsSettings::Get().SetRecentPlugins(plugins);
                return;
            }
            if (action == "setRailCollapsed") {
                DevToolsSettings::Get().SetRailCollapsed(request.value("enabled", false));
                return;
            }
            if (action == "setFullscreen") {
                DevToolsSettings::Get().SetFullscreen(request.value("enabled", false));
                return;
            }
            if (action == "setSidebarCollapsed") {
                DevToolsSettings::Get().SetSidebarCollapsed(request.value("enabled", false));
                return;
            }
            if (action == "setLastPage") {
                DevToolsSettings::Get().SetLastPage(request.value("page", ""));
                return;
            }
            if (action == "setLastPlugin") {
                DevToolsSettings::Get().SetLastPlugin(request.value("plugin", "*"));
                return;
            }
            if (action == "runLandProbe") {
                PlayerLandProbe::Print();
                PushActionResult(Result(action, true, i18n::Text("LAND / material probe written to the F4SE log")));
                return;
            }
            if (action == "setEnhancedConsole" || action == "setConsoleSelectionHighlight") {
                const auto enabled = request.value("enabled", false);
                if (action == "setEnhancedConsole") DevToolsSettings::Get().SetEnhancedConsole(enabled);
                else DevToolsSettings::Get().SetConsoleSelectionHighlight(enabled);
                console::Backend::Get().Poll();
                PushActionResult(Result(action, true, enabled ? i18n::Text("Console feature enabled") : i18n::Text("Console feature disabled")));
                PushSettings();
                return;
            }
            if (action == "setConsoleHeightRatio") {
                DevToolsSettings::Get().SetConsoleHeightRatio(request.value("ratio", 0.45F));
                console::Backend::Get().Poll(); PushSettings(); return;
            }
            if (action == "setConsoleClickPlayer" || action == "setConsoleClickInvisible") {
                const auto enabled = request.value("enabled", false);
                if (action == "setConsoleClickPlayer") DevToolsSettings::Get().SetConsoleClickPlayer(enabled);
                else DevToolsSettings::Get().SetConsoleClickInvisible(enabled);
                PushSettings(); return;
            }
            if (action == "setConsoleHighlightOnlyWhileOpen") {
                DevToolsSettings::Get().SetConsoleHighlightOnlyWhileOpen(request.value("enabled", false));
                console::Backend::Get().Poll(); PushSettings(); return;
            }
            if (action == "setConsoleHideWithMenus") {
                DevToolsSettings::Get().SetConsoleHideWithMenus(request.value("enabled", false));
                console::Backend::Get().Poll(); PushSettings(); return;
            }
            if (action == "setConsoleShowInvisible") {
                DevToolsSettings::Get().SetConsoleShowInvisible(request.value("enabled", false));
                console::Backend::Get().Poll(); PushSettings(); return;
            }
            if (action == "setConsoleAutoPRID") {
                DevToolsSettings::Get().SetConsoleAutoPRID(request.value("enabled", false));
                console::Backend::Get().Poll(); PushSettings(); return;
            }
            if (action == "setCharacterPreview") {
                DevToolsSettings::Get().SetCharacterPreview(request.value("enabled", false));
                PushSettings();
                return;
            }
            if (action == "setCharacterView") {
                const auto active = request.value("active", false);
                CharacterView::SetActive(active);
                // A paused game never redraws the character after an equip.
                fusionui::SetPausesGame(ui::DevToolsUI::Get(), !active);
                return;
            }
            if (action == "setAutoGodMode") {
                const auto enabled = request.value("enabled", false);
                DevToolsSettings::Get().SetAutoGodMode(enabled);
                if (!enabled) service.CancelAutoGodMode();
                PushActionResult(Result(action, true, enabled ?
                    i18n::Text("God mode will be enabled after loading a save") : i18n::Text("Auto God Mode disabled")));
                PushSettings();
                return;
            }
            if (action == "setGodMode") {
                const auto result = service.SetGodMode(request.value("enabled", false));
                PushActionResult(result);
                if (!result.value("queued", false)) {
                    PushSettings();
                }
                return;
            }
            if (action == "setPlayerCollision") {
                PushActionResult(service.SetPlayerCollision(request.value("enabled", true)));
                PushSettings();
                return;
            }
            if (action == "setCopyFormIDOnSpawn") {
                const auto enabled = request.value("enabled", false);
                DevToolsSettings::Get().SetCopyFormIDOnSpawn(enabled);
                PushActionResult(Result(action, true,
                    enabled ? i18n::Text("Spawn FormIDs will be copied") : i18n::Text("Spawn FormID copying disabled")));
                PushSettings();
                return;
            }
            if (action == "setConsoleCopyFullReport" || action == "setConsoleCopyBaseID" || action == "setConsoleCopyReferenceID") {
                const auto enabled = request.value("enabled", false);
                const auto field = action == "setConsoleCopyFullReport" ? ui::FullReport :
                    action == "setConsoleCopyBaseID" ? ui::BaseID : ui::ReferenceID;
                DevToolsSettings::Get().SetConsoleCopyField(field, enabled);
                PushActionResult(Result(action, true,
                    enabled ? i18n::Text("Console copy field enabled") : i18n::Text("Console copy field disabled")));
                PushSettings();
                return;
            }
            if (action == "setDumpConsoleSelectionToLog") {
                const auto enabled = request.value("enabled", false);
                DevToolsSettings::Get().SetDumpConsoleSelectionToLog(enabled);
                PushActionResult(Result(
                    action,
                    true,
                    enabled ? i18n::Text("Console selections will be written to the log") :
                              i18n::Text("Console selection logging disabled")));
                PushSettings();
                return;
            }
            if (action == "setLogCatalogRequests") {
                const auto enabled = request.value("enabled", false);
                DevToolsSettings::Get().SetLogCatalogRequests(enabled);
                PushActionResult(Result(action, true,
                    enabled ? i18n::Text("Catalog request logging enabled") : i18n::Text("Catalog request logging disabled")));
                PushSettings();
                return;
            }
            if (action == "setKeepSearchText") {
                const auto enabled = request.value("enabled", false);
                DevToolsSettings::Get().SetKeepSearchText(enabled);
                PushActionResult(Result(action, true,
                    enabled ? i18n::Text("Search text will be kept when reopening") :
                              i18n::Text("Search text will be cleared when reopening")));
                PushSettings();
                return;
            }
            if (action == "setEquipmentFilter") {
                const auto filter = request.value("filter", "");
                const auto enabled = request.value("enabled", false);
                auto& settings = DevToolsSettings::Get();
                if (filter == "test-records") {
                    settings.SetHideTestEquipmentRecords(enabled);
                } else if (filter == "creature-records") {
                    settings.SetHideCreatureEquipmentRecords(enabled);
                } else if (filter == "unplayable-records") {
                    settings.SetHideUnplayableEquipmentRecords(enabled);
                } else if (filter == "cut-records") {
                    settings.SetHideCutEquipmentRecords(enabled);
                }
                PushSettings();
                return;
            }
            if (action == "setIncludeWeaponAmmo") {
                DevToolsSettings::Get().SetIncludeWeaponAmmo(request.value("enabled", true));
                return;
            }
            if (action == "setSpawnQuantity") {
                DevToolsSettings::Get().SetSpawnQuantity(request.value("quantity", 1u));
                return;
            }
            if (action == "refreshCatalogs") {
                service.InvalidateCatalogIndex();
                PushCatalogs(true);
                PushActionResult(Result(action, true, i18n::Text("Catalogs refreshed")));
                return;
            }
            if (action == "requestCatalogPage") {
                PushCatalogPage(request);
                return;
            }
            if (action == "selectPlugin") {
                selectedPlugin_ = request.value("plugin", "");
                return;
            }
            if (action == "requestDiagnostics") {
                PushDiagnostics(request.value("scanReferences", false));
                return;
            }
            if (action == "dumpCell") {
                service.DumpCurrentCell();
                PushDiagnostics(true);
                PushActionResult(Result(action, true, i18n::Text("Current cell written to the F4SE log")));
                return;
            }
            if (action == "dumpEquippedWeapon") {
                PushActionResult(service.DumpEquippedWeapon());
                return;
            }
            if (action == "requestSelection") {
                PushSelection(service.LatestSelection());
                return;
            }
            if (action == "requestConsoleTarget") {
                PushConsoleTarget();
                return;
            }
            if (action == "requestActorLab") {
                ActorLab::Handle({{"operation", "refresh"}});
                return;
            }
            if (action == "actorLabAction") {
                PushActionResult(ActorLab::Handle(request));
                return;
            }
            if (action == "setTextInputs") {
                DevToolsSettings::Get().SetTextInputs(request.value("inputs", nlohmann::json::object()));
                return;
            }
            if (action == "requestConsoleInspector") {
                PushConsoleTarget();
                const auto formID = request.contains("formID") ? ParseFormID(request["formID"]) : std::optional<std::uint32_t>(0);
                ui::Model::Get().Set(ui::Channel::ConsoleDetails, formID && (!request.contains("formID") || *formID != 0) ?
                    service.BuildConsoleInspector(*formID) : Result(action, false, i18n::Text("Invalid reference FormID")));
                return;
            }
            if (action == "consoleSelectionAction") {
                const auto targetID = request.contains("targetID") ? ParseFormID(request["targetID"]) : std::nullopt;
                const auto itemID = request.contains("formID") ? ParseFormID(request["formID"]) : std::optional<std::uint32_t>(0);
                if (!targetID || !itemID) {
                    PushActionResult(Result(action, false, i18n::Text("Invalid target or item FormID")));
                    return;
                }
                PushActionResult(service.ApplyConsoleAction(*targetID, *itemID, request));
                PushConsoleTarget();
                ui::Model::Get().Set(ui::Channel::ConsoleDetails, service.BuildConsoleInspector());
                return;
            }
            if (action == "addSpell" || action == "removeSpell") {
                const auto spellID = request.contains("formID") ? ParseFormID(request["formID"]) : std::nullopt;
                const auto actorID = request.contains("targetID") ? ParseFormID(request["targetID"]) : std::optional<std::uint32_t>(0x14);
                if (!spellID || !actorID) {
                    PushActionResult(Result(action, false, i18n::Text("Invalid spell or actor FormID")));
                    return;
                }
                PushActionResult(service.ChangeSpell(*actorID, *spellID, action == "addSpell"));
                ui::Model::Get().Set(ui::Channel::Player, service.BuildPlayerInspector());
                ui::Model::Get().Set(ui::Channel::ConsoleDetails, service.BuildConsoleInspector());
                return;
            }
            if (action == "requestPlayerInspector") {
                ui::Model::Get().Set(ui::Channel::Player, service.BuildPlayerInspector());
                return;
            }
            if (action == "requestTargetInspector") {
                PushTargetInspector(request.value("mode", "console"));
                return;
            }
            if (action == "targetAction") {
                const auto mode = request.value("mode", "console");
                PushActionResult(service.ApplyTargetAction(
                    mode,
                    request.value("targetAction", "")));
                PushTargetInspector(mode);
                return;
            }
            if (action == "requestVariablesPage") {
                PushVariablesPage(request);
                return;
            }
            if (action == "setVariable") {
                std::optional<std::uint32_t> formID;
                if (request.contains("formID")) {
                    formID = ParseFormID(request["formID"]);
                    if (!formID) {
                        PushActionResult(Result(action, false, i18n::Text("Invalid FormID")));
                        return;
                    }
                }
                PushActionResult(service.SetVariable(
                    request.value("kind", ""),
                    request.value("key", ""),
                    formID,
                    request.value("value", nlohmann::json(nullptr)),
                    request.value("restore", false)));
                PushVariablesPage(request);
                return;
            }
            if (action == "resetSettings") {
                DevToolsSettings::Get().ResetSettingsPage();
                console::Backend::Get().Poll();
                PushSettings();
                return;
            }
            if (action == "requestSettings") {
                PushSettings();
                return;
            }
            if (action == "requestCommands") {
                PushCommands();
                PushCameraFov();
                return;
            }
            if (action == "requestCameraFov") {
                PushCameraFov();
                return;
            }
            if (action == "setCameraFov") {
                auto& controller = CameraFovController::Get();
                if (request.value("reset", false)) {
                    PushActionResult(controller.ResetToVanilla());
                } else if (request.contains("enabled")) {
                    PushActionResult(controller.SetEnabled(request.value("enabled", false)));
                } else {
                    PushActionResult(controller.SetField(
                        request.value("field", ""),
                        request.value("value", 0.0f)));
                }
                PushCameraFov();
                return;
            }
            if (action == "setFilmCameraEnabled") {
                const auto enabled = request.value("enabled", false);
                DevToolsSettings::Get().SetFilmCameraEnabled(enabled);
                if (!enabled) FilmCamera::SetShot(FilmCamera::kOff);
                PushSettings();
                PushCameraFov();
                return;
            }
            if (action == "setFilmCamera") {
                if (request.contains("shot")) {
                    FilmCamera::SetShot(request.value("shot", FilmCamera::kOff));
                } else if (request.value("reset", false)) {
                    FilmCamera::ResetShot();
                    DevToolsSettings::Get().SaveFilmShots();
                } else if (const int shot = FilmCamera::Shot(); shot != FilmCamera::kOff) {
                    const auto index = static_cast<std::size_t>(shot);
                    auto& settings = DevToolsSettings::Get();
                    const auto now = settings.FilmShot(index);
                    settings.SetFilmShot(index, { request.value("angle", now.angle), request.value("height", now.height), request.value("distance", now.distance) });
                    settings.SaveFilmShots();
                }
                PushCameraFov();
                return;
            }
            if (action == "runCommandPreset") {
                PushActionResult(service.RunCommandPreset(request.value("preset", "")));
                return;
            }
            if (action == "executeCommand") {
                PushActionResult(service.ExecuteConsoleCommand(request.value("command", "")));
                return;
            }
            if (action == "requestWorkspaceState") {
                PushWorkspaceState();
                return;
            }
            if (action == "addBookmark") {
                std::optional<std::uint32_t> formID;
                if (request.contains("formID")) {
                    formID = ParseFormID(request["formID"]);
                }
                PushActionResult(service.AddBookmark(
                    request.value("kind", "location"),
                    request.value("label", ""),
                    formID));
                PushWorkspaceState();
                return;
            }
            if (action == "removeBookmark") {
                PushActionResult(service.RemoveBookmark(request.value("id", "")));
                PushWorkspaceState();
                return;
            }
            if (action == "teleportBookmark") {
                const auto result = service.TeleportBookmark(request.value("id", ""));
                PushActionResult(result);
                if (result.value("success", false)) {
                    ui::DevToolsUI::Get().Close();
                }
                return;
            }
            if (action == "toggleFavorite") {
                const auto formID = request.contains("formID") ? ParseFormID(request["formID"]) : std::nullopt;
                if (!formID) {
                    PushActionResult(Result(action, false, i18n::Text("Invalid FormID")));
                    return;
                }
                PushActionResult(service.ToggleFavorite(*formID, request.value("kind", "")));
                PushWorkspaceState();
                return;
            }
            if (action == "toggleCommandFavorite") {
                PushActionResult(service.ToggleCommandFavorite(request.value("preset", "")));
                PushWorkspaceState();
                return;
            }
            if (action == "clearHistory") {
                PushActionResult(service.ClearActionHistory());
                PushWorkspaceState();
                return;
            }
            if (action == "exportDiagnostics") {
                PushActionResult(service.ExportDiagnostics(request.value(
                    "context", nlohmann::json::object())));
                return;
            }
            if (action == "requestQuestDetails") {
                const auto formID = request.contains("formID") ? ParseFormID(request["formID"]) : std::nullopt;
                if (!formID) {
                    PushActionResult(Result(action, false, i18n::Text("Invalid FormID")));
                    return;
                }
                PushQuestDetails(*formID);
                return;
            }
            if (action == "requestStoryManager") {
                ui::Model::Get().Set(ui::Channel::StoryManager, DevToolsService::Get().BuildStoryManagerTree());
                return;
            }
            if (action == "requestRandomEncounters") {
                ui::Model::Get().Set(ui::Channel::RandomEncounters, DevToolsService::Get().BuildRandomEncounters());
                return;
            }
            if (action == "sendScriptStoryEvent") {
                PushActionResult(DevToolsService::Get().SendScriptStoryEvent(request.value("keyword", "")));
                return;
            }
            if (action == "startStoryNodeQuests" || action == "fireEncounterTrigger") {
                const auto formID = request.contains("formID") ? ParseFormID(request["formID"]) : std::nullopt;
                if (!formID) {
                    PushActionResult(Result(action, false, i18n::Text("Invalid FormID")));
                    return;
                }
                if (action == "startStoryNodeQuests") {
                    PushActionResult(DevToolsService::Get().StartStoryNodeQuests(*formID));
                    ui::Model::Get().Set(ui::Channel::StoryManager, DevToolsService::Get().BuildStoryManagerTree());
                } else {
                    PushActionResult(DevToolsService::Get().FireEncounterTrigger(*formID));
                }
                return;
            }
            if (action == "playHolotape" || action == "stopHolotape") {
                const auto formID = request.contains("formID") ? ParseFormID(request["formID"]) : std::nullopt;
                if (!formID) {
                    PushActionResult(Result(action, false, i18n::Text("Invalid FormID")));
                    return;
                }
                PushActionResult(DevToolsService::Get().PlayHolotape(*formID, action == "stopHolotape"));
                return;
            }
            if (action == "requestLeveledDetails") {
                const auto formID = request.contains("formID") ? ParseFormID(request["formID"]) : std::nullopt;
                if (!formID) {
                    PushActionResult(Result(action, false, i18n::Text("Invalid FormID")));
                    return;
                }
                PushLeveledDetails(*formID);
                return;
            }
            if (action == "requestNoteDetails") {
                const auto formID = request.contains("formID") ? ParseFormID(request["formID"]) : std::nullopt;
                if (!formID) {
                    PushActionResult(Result(action, false, i18n::Text("Invalid FormID")));
                    return;
                }
                PushNoteDetails(*formID);
                return;
            }
            if (action == "requestEnvironment") {
                PushEnvironment();
                return;
            }
            if (action == "forceWeather") {
                const auto formID = request.contains("formID") ? ParseFormID(request["formID"]) : std::nullopt;
                if (!formID) {
                    PushActionResult(Result(action, false, i18n::Text("Invalid FormID")));
                    return;
                }
                PushActionResult(service.ForceWeather(*formID));
                PushEnvironment();
                return;
            }
            if (action == "warpToReference") {
                const auto formID = request.contains("formID") ? ParseFormID(request["formID"]) : std::nullopt;
                if (!formID) {
                    PushActionResult(Result(action, false, i18n::Text("Invalid FormID")));
                    return;
                }
                PushActionResult(service.WarpToReference(*formID));
                return;
            }
            if (action == "releaseWeatherOverride") {
                PushActionResult(service.ReleaseWeatherOverride());
                PushEnvironment();
                return;
            }
            if (action == "setGameHour") {
                PushActionResult(service.SetGameHour(request.value("hour", -1.0F)));
                PushEnvironment();
                return;
            }
            if (action == "setTimeScale") {
                PushActionResult(service.SetTimeScale(request.value(
                    "timeScale", std::numeric_limits<float>::quiet_NaN())));
                PushEnvironment();
                return;
            }
            if (action == "setActorValue") {
                const auto formID = request.contains("formID") ? ParseFormID(request["formID"]) : std::nullopt;
                if (!formID) {
                    PushActionResult(Result(action, false, i18n::Text("Invalid FormID")));
                    return;
                }
                PushActionResult(service.SetPlayerActorValue(
                    *formID,
                    request.value("value", std::numeric_limits<float>::quiet_NaN())));
                return;
            }
            if (action == "requestLocations") {
                PushLocations();
                return;
            }
            if (action == "teleportInteriorCell" || action == "teleportExteriorCell" ||
                action == "teleportWorldspace") {
                if (action == "teleportExteriorCell" && request.contains("worldspaceFormID") &&
                    request.contains("gridX") && request["gridX"].is_number_integer() &&
                    request.contains("gridY") && request["gridY"].is_number_integer()) {
                    const auto worldspaceFormID = ParseFormID(request["worldspaceFormID"]);
                    if (!worldspaceFormID) {
                        PushActionResult(Result(action, false, i18n::Text("Invalid worldspace FormID")));
                        return;
                    }
                    auto result = service.TeleportToExteriorCoordinates(
                        *worldspaceFormID,
                        request["gridX"].get<std::int32_t>(),
                        request["gridY"].get<std::int32_t>());
                    PushActionResult(result);
                    if (result.value("success", false)) {
                        ui::DevToolsUI::Get().Close();
                    }
                    return;
                }
                const auto formID = request.contains("formID") ? ParseFormID(request["formID"]) : std::nullopt;
                if (!formID) {
                    PushActionResult(Result(action, false, i18n::Text("Invalid FormID")));
                    return;
                }
                auto result = action == "teleportInteriorCell" ?
                                  service.TeleportToInteriorCell(*formID) :
                              action == "teleportExteriorCell" ?
                                  service.TeleportToExteriorCell(*formID) :
                                  service.TeleportToWorldspace(*formID);
                PushActionResult(result);
                if (result.value("success", false)) {
                    ui::DevToolsUI::Get().Close();
                }
                return;
            }
            if (action == "beginObjectPlacement") {
                const auto formID = request.contains("formID") ? ParseFormID(request["formID"]) : std::nullopt;
                auto result = formID ? placement::Begin(*formID) : Result(action, false, i18n::Text("Invalid FormID"));
                PushActionResult(result);
                if (result.value("success", false)) ui::DevToolsUI::Get().Close();
                return;
            }
            if (action == "forceStartQuest" || action == "dumpQuestVariables" ||
                action == "setQuestStage" ||
                action == "stopQuest" || action == "resetQuest" ||
                action == "spawnCreature" || action == "spawnForm" ||
                action == "addItem" || action == "equipItem" || action == "spawnLeveled") {
                const auto formID = request.contains("formID") ? ParseFormID(request["formID"]) : std::nullopt;
                if (!formID) {
                    PushActionResult(Result(action, false, i18n::Text("Invalid FormID")));
                    return;
                }
                if (action == "forceStartQuest") {
                    PushActionResult(service.ForceStartQuest(*formID));
                    PushQuestDetails(*formID);
                    return;
                }
                if (action == "dumpQuestVariables") {
                    PushActionResult(service.DumpQuestVariables(*formID));
                    return;
                }
                if (action == "setQuestStage") {
                    const auto stage = request.value("stage", -1);
                    if (stage < 0 || stage > std::numeric_limits<std::uint16_t>::max()) {
                        PushActionResult(Result(action, false, i18n::Text("Stage must be between 0 and 65535")));
                        return;
                    }
                    PushActionResult(service.SetQuestStage(*formID, static_cast<std::uint16_t>(stage)));
                    PushQuestDetails(*formID);
                    return;
                }
                if (action == "stopQuest" || action == "resetQuest") {
                    PushActionResult(action == "stopQuest" ?
                        service.StopQuest(*formID, request.value("confirmed", false)) :
                        service.ResetQuest(*formID, request.value("confirmed", false)));
                    PushQuestDetails(*formID);
                    return;
                }
                if (action == "equipItem") {
                    PushActionResult(service.EquipOnPlayer(*formID, request.value("ammoCount", 0u)));
                    return;
                }
                const auto count = request.value("count", 1u);
                auto result = action == "spawnCreature" ?
                                  service.SpawnCreature(*formID, count) :
                              action == "spawnLeveled" ?
                                  service.SpawnLeveled(*formID, count) :
                              action == "spawnForm" ?
                                  service.SpawnForm(*formID, count) :
                                  service.AddItemToInventory(*formID, count, request.value("ammoCount", 0u));
                if (DevToolsSettings::Get().CopyFormIDOnSpawn() && result.value("success", false)) {
                    const auto text = std::format("0x{:08X}", *formID);
                    const auto copied = CopyTextToClipboard(text);
                    result["formIDCopied"] = copied;
                    result["message"] = std::format("{} · {}",
                        result.value("message", i18n::Text("Spawn complete")),
                        copied ? i18n::Text("FormID copied") : i18n::Text("clipboard copy failed"));
                }
                PushActionResult(result);
                return;
            }
            if (action == "copyFormID") {
                const auto formID = request.contains("formID") ? ParseFormID(request["formID"]) : std::nullopt;
                if (!formID) {
                    PushActionResult(Result(action, false, i18n::Text("Invalid FormID")));
                    return;
                }
                const auto text = std::format("0x{:08X}", *formID);
                const auto copied = CopyTextToClipboard(text);
                PushActionResult(Result(action, copied,
                    copied ? i18n::Format("Copied {}", text) : i18n::Text("Clipboard copy failed")));
                return;
            }
            if (action == "copyText") {
                const auto text = request.value("text", "");
                const auto copied = CopyTextToClipboard(text);
                PushActionResult(Result(action, copied, copied ? i18n::Text("Copied to clipboard") : i18n::Text("Clipboard copy failed")));
                return;
            }

            PushActionResult(Result(action, false, i18n::Text("Unknown action")));
        } catch (const std::exception& error) {
            REX::WARN("UI action {} failed: {}", a_request.value("action", ""), error.what());
            PushActionResult(Result("invalidRequest", false, error.what()));
        }
    }

    void UiBridge::PushConsoleTarget()
    {
        auto target = DevToolsService::Get().BuildConsoleTarget();
        if (target != consoleTargetCache_) {
            consoleTargetCache_ = target;
            ui::Model::Get().Set(ui::Channel::ConsoleTarget, std::move(target));
        }
    }

    void UiBridge::PushSelection(const nlohmann::json& a_selection)
    {
        if (a_selection.is_object()) {
            ui::Model::Get().AddSelection(a_selection);
        }
    }

    void UiBridge::PushQuestStartCompletion(std::uint32_t a_formID, const nlohmann::json& a_result)
    {
        PushActionResult(a_result);
        PushQuestDetails(a_formID);
    }

    void UiBridge::PushGodModeCompletion(const nlohmann::json& a_result)
    {
        PushActionResult(a_result);
        PushSettings();
    }

    void UiBridge::PushQuestVariableDumpCompletion(const nlohmann::json& a_result)
    {
        PushActionResult(a_result);
    }

    void UiBridge::PushCatalogs(bool a_refresh)
    {
        if (a_refresh || catalogCache_.is_null()) {
            catalogCache_ = DevToolsService::Get().BuildCatalogs();
        }
        catalogCache_["selectedPlugin"] = selectedPlugin_;
        ui::Model::Get().Set(ui::Channel::Catalogs, catalogCache_);
    }

    void UiBridge::PushCatalogPage(const nlohmann::json& a_request)
    {
        ui::Model::Get().SetCatalogPage(DevToolsService::Get().BuildCatalogPage(a_request));
    }

    void UiBridge::PushQuestDetails(std::uint32_t a_formID)
    {
        auto details = DevToolsService::Get().BuildQuestDetails(a_formID);
        if (!details.value("success", false)) {
            PushActionResult(details);
            return;
        }
        ui::Model::Get().SetQuestDetails(std::move(details));
    }

    void UiBridge::PushLeveledDetails(std::uint32_t a_formID)
    {
        auto details = DevToolsService::Get().BuildLeveledDetails(a_formID);
        if (!details.value("success", false)) {
            PushActionResult(details);
        }
        ui::Model::Get().Set(ui::Channel::LeveledDetails, std::move(details));
    }

    void UiBridge::PushNoteDetails(std::uint32_t a_formID)
    {
        auto details = DevToolsService::Get().BuildNoteDetails(a_formID);
        if (!details.value("success", false)) {
            PushActionResult(details);
        }
        ui::Model::Get().Set(ui::Channel::NoteDetails, std::move(details));
    }

    void UiBridge::PushEnvironment()
    {
        ui::Model::Get().Set(ui::Channel::Environment, DevToolsService::Get().BuildEnvironment());
    }

    void UiBridge::PushLocations()
    {
        ui::Model::Get().Set(ui::Channel::Locations, DevToolsService::Get().BuildLocationCatalog());
    }

    void UiBridge::PushSettings()
    {
        auto& settings = DevToolsSettings::Get();
        ui::Model::Get().Set(ui::Channel::Settings, nlohmann::json{
            { "godMode", DevToolsService::Get().IsGodMode() },
            { "autoGodMode", settings.AutoGodMode() },
            { "characterPreview", settings.CharacterPreview() },
            { "filmCamera", settings.FilmCameraEnabled() },
            { "enhancedConsole", settings.EnhancedConsole() },
            { "consoleSelectionHighlight", settings.ConsoleSelectionHighlight() },
            { "consoleHighlightOnlyWhileOpen", settings.ConsoleHighlightOnlyWhileOpen() },
            { "consoleHideWithMenus", settings.ConsoleHideWithMenus() },
            { "consoleShowInvisible", settings.ConsoleShowInvisible() },
            { "consoleClickPlayer", settings.ConsoleClickPlayer() },
            { "consoleClickInvisible", settings.ConsoleClickInvisible() },
            { "consoleHeightRatio", settings.ConsoleHeightRatio() },
            { "consoleAutoPRID", settings.ConsoleAutoPRID() },
            { "playerCollision", DevToolsService::Get().IsPlayerCollisionEnabled() },
            { "copyFormIDOnSpawn", settings.CopyFormIDOnSpawn() },
            { "consoleCopyFullReport", (settings.ConsoleCopyFields() & ui::FullReport) != 0 },
            { "consoleCopyBaseID", (settings.ConsoleCopyFields() & ui::BaseID) != 0 },
            { "consoleCopyReferenceID", (settings.ConsoleCopyFields() & ui::ReferenceID) != 0 },
            { "dumpConsoleSelectionToLog", settings.DumpConsoleSelectionToLog() },
            { "logCatalogRequests", settings.LogCatalogRequests() },
            { "keepSearchText", settings.KeepSearchText() },
            { "hideTestEquipmentRecords", settings.HideTestEquipmentRecords() },
            { "hideCreatureEquipmentRecords", settings.HideCreatureEquipmentRecords() },
            { "hideUnplayableEquipmentRecords", settings.HideUnplayableEquipmentRecords() },
            { "hideCutEquipmentRecords", settings.HideCutEquipmentRecords() },
            { "spawnQuantity", settings.SpawnQuantity() },
            { "includeWeaponAmmo", settings.IncludeWeaponAmmo() },
            { "recentPlugins", settings.RecentPlugins() },
            { "lastPage", settings.LastPage() },
            { "lastPlugin", settings.LastPlugin() },
            { "textInputs", settings.TextInputs() },
            { "sidebarCollapsed", settings.SidebarCollapsed() },
            { "railCollapsed", settings.RailCollapsed() },
            { "fullscreen", settings.Fullscreen() },
        });
    }

    void UiBridge::PushDiagnostics(bool a_scanReferences)
    {
        ui::Model::Get().Set(ui::Channel::Diagnostics, nlohmann::json{
            { "cell", DevToolsService::Get().BuildCellSnapshot(a_scanReferences) },
            { "loading", DevToolsService::Get().BuildLoadingEvents() },
        });
    }

    void UiBridge::PushTargetInspector(std::string_view a_mode)
    {
        auto report = DevToolsService::Get().BuildTargetInspector(a_mode);
        report["mode"] = a_mode;
        ui::Model::Get().Set(ui::Channel::Target, std::move(report));
    }

    void UiBridge::PushVariablesPage(const nlohmann::json& a_request)
    {
        ui::Model::Get().Set(ui::Channel::Variables, DevToolsService::Get().BuildVariablesPage(a_request));
    }

    void UiBridge::PushCommands()
    {
        ui::Model::Get().Set(ui::Channel::Commands, DevToolsService::Get().BuildCommandCatalog());
    }

    void UiBridge::PushCameraFov()
    {
        auto state = CameraFovController::Get().BuildState();
        const int shot = FilmCamera::Shot();
        state["film"] = { { "enabled", DevToolsSettings::Get().FilmCameraEnabled() }, { "shot", shot } };
        if (shot != FilmCamera::kOff) {
            const auto framing = DevToolsSettings::Get().FilmShot(static_cast<std::size_t>(shot));
            state["film"].update({ { "angle", framing.angle }, { "height", framing.height }, { "distance", framing.distance } });
        }
        ui::Model::Get().Set(ui::Channel::CameraFov, std::move(state));
    }

    void UiBridge::PushWorkspaceState()
    {
        ui::Model::Get().Set(ui::Channel::Workspace, DevToolsService::Get().BuildWorkspaceState());
    }

    void UiBridge::PushActionResult(const nlohmann::json& a_result)
    {
        if (a_result.value("action", "") != "clearHistory") {
            DevToolsService::Get().RecordAction(a_result);
        }
        ui::Model::Get().AddResult(a_result);
        PushWorkspaceState();
    }
}

namespace fusiontools::ui {
    void Post(nlohmann::json a_request)
    {
        auto* tasks = F4SE::GetTaskInterface();
        if (!tasks) {
            REX::WARN("FusionTools dropped UI action {}: no F4SE task interface", a_request.value("action", ""));
            return;
        }
        fusionui::QueueGameTask([request = std::move(a_request)] {
            // HandleAction's own catch reports through PushActionResult, which can throw too; the task thunk has no catch.
            try {
                UiBridge::Get().HandleAction(request);
            } catch (const std::exception& error) {
                REX::WARN("FusionTools UI action failed: {}", error.what());
            }
        });
    }
}
