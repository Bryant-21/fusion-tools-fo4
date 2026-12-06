#pragma once

#include "pch.h"

namespace fusiontools {
    // Runs the UI's actions on the main thread and publishes their results into ui::Model.
    class UiBridge {
    public:
        static UiBridge& Get();
        static bool CopyTextToClipboard(std::string_view a_text);

        void HandleAction(const nlohmann::json& a_request);

        void PushSelection(const nlohmann::json& a_selection);
        void PushConsoleTarget();
        void PushGodModeCompletion(const nlohmann::json& a_result);
        void PushSettings();
        void PushQuestStartCompletion(std::uint32_t a_formID, const nlohmann::json& a_result);
        void PushQuestVariableDumpCompletion(const nlohmann::json& a_result);

    private:
        void PushCatalogs(bool a_refresh = false);
        void PushCatalogPage(const nlohmann::json& a_request);
        void PushQuestDetails(std::uint32_t a_formID);
        void PushNoteDetails(std::uint32_t a_formID);
        void PushLeveledDetails(std::uint32_t a_formID);
        void PushEnvironment();
        void PushLocations();
        void PushDiagnostics(bool a_scanReferences);
        void PushTargetInspector(std::string_view a_mode);
        void PushVariablesPage(const nlohmann::json& a_request);
        void PushCommands();
        void PushCameraFov();
        void PushWorkspaceState();
        void PushActionResult(const nlohmann::json& a_result);

        nlohmann::json catalogCache_;
        nlohmann::json consoleTargetCache_;
        std::string selectedPlugin_;
    };
}
