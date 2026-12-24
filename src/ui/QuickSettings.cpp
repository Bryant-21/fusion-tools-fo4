#include "ui/QuickSettings.h"
#ifndef FUSIONTOOLS_PREVIEW
#include "DevToolsService.h"
#endif
#include "Hotkeys.h"
#include "ui/DevToolsUI.h"
#include "ui/ConsoleUI.h"
#include "ui/Model.h"
#include "ui/Post.h"
#include "ui/UiText.h"
#include "ui/Widgets.h"
#include "fusionui/FusionUI.h"
#include "fusionui/Settings.h"
#include <imgui.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <cctype>
#include <format>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace fusiontools::ui {
    namespace {
        std::atomic_bool gameLoaded{};

        bool SettingsReady() {
#ifdef FUSIONTOOLS_PREVIEW
            return Model::Get().Get(Channel::Settings) != nullptr;
#else
            return DevToolsService::Get().Installed();
#endif
        }

        struct Toggle {
            const char* label;
            const char* key;
            const char* action;
            bool fallback = false;
            bool needsSave = false;  // god mode and collision act on the loaded player
            const char* note = nullptr;
        };
        constexpr Toggle kPlayerRows[]{
            {"God mode  (tgm)", "godMode", "setGodMode", false, true},
            {"Auto god mode", "autoGodMode", "setAutoGodMode", false, false, "Enable god mode after loading a save."},
            {"Player collision  (tcl)", "playerCollision", "setPlayerCollision", true, true},
            {"Copy FormID on spawn", "copyFormIDOnSpawn", "setCopyFormIDOnSpawn"},
            {"Character view", "characterPreview", "setCharacterPreview", false, false,
             "Show your character beside the Weapons, Armor and Clothing pages. The game keeps running while it shows."},
            {"Film camera", "filmCamera", "setFilmCameraEnabled", false, false,
             "Films you, your mount or your vehicle in third person. You still move and aim the way you face."},
            {"Log console selections", "dumpConsoleSelectionToLog", "setDumpConsoleSelectionToLog"},
            {"Log catalog requests", "logCatalogRequests", "setLogCatalogRequests"},
        };
        constexpr Toggle kConsoleRows[]{
            {"Enhanced console", "enhancedConsole", "setEnhancedConsole"},
            {"Highlight selection", "consoleSelectionHighlight", "setConsoleSelectionHighlight"},
            {"Highlight only while the console is open", "consoleHighlightOnlyWhileOpen", "setConsoleHighlightOnlyWhileOpen"},
            {"Hide the console while menus are off (tm)", "consoleHideWithMenus", "setConsoleHideWithMenus"},
            {"Show invisible objects", "consoleShowInvisible", "setConsoleShowInvisible"},
            {"Auto PRID on selection", "consoleAutoPRID", "setConsoleAutoPRID"},
            {"Clicks can select the player", "consoleClickPlayer", "setConsoleClickPlayer"},
            {"Clicks can select invisible refs", "consoleClickInvisible", "setConsoleClickInvisible"},
        };
        constexpr Toggle kCopyRows[]{
            {"Full report", "consoleCopyFullReport", "setConsoleCopyFullReport"},
            {"Base ID", "consoleCopyBaseID", "setConsoleCopyBaseID"},
            {"Reference ID", "consoleCopyReferenceID", "setConsoleCopyReferenceID"},
        };

        // The Flies actions are only on the Keybindings page.
        constexpr std::array kPageKeys{hotkeys::kWorkbench, hotkeys::kWorkbenchPad, hotkeys::kEngineLab, hotkeys::kFilmShots[0], hotkeys::kFilmShots[1], hotkeys::kFilmShots[2]};

        void DrawToggle(const Toggle& row, const nlohmann::json& settings) {
            if (row.needsSave && !gameLoaded) return;
            const bool on = w::Bool(settings, row.key, row.fallback);
            if (w::Switch(i18n::Text(row.label).c_str(), on)) Post(row.action, {{"enabled", !on}});
            if (row.note) w::Muted(i18n::Text(row.note));
        }

        bool Matches(const Toggle& row, std::string_view query) {
            std::string text = std::string(row.label) + ' ' + (row.note ? row.note : "");
            std::string words(query);
            for (auto* s : {&text, &words}) std::ranges::transform(*s, s->begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
            for (std::size_t at = 0; at < words.size();) {
                const auto end = std::min(words.find(' ', at), words.size());
                if (end > at && text.find(std::string_view(words).substr(at, end - at)) == std::string::npos) return false;
                at = end + 1;
            }
            return true;
        }

        void DrawMatchingRows(std::string_view query) {
            const auto snapshot = Model::Get().Get(Channel::Settings);
            const auto settings = snapshot ? *snapshot : nlohmann::json::object();
            bool any = false;
            const auto section = [&](const char* heading, const auto& rows) {
                bool shown = false;
                for (const Toggle& row : rows) {
                    if ((row.needsSave && !gameLoaded) || !Matches(row, query)) continue;
                    if (!std::exchange(shown, true)) w::Heading(i18n::Text(heading));
                    DrawToggle(row, settings);
                }
                any |= shown;
            };
            section("Player & tools", kPlayerRows);
            section("Console", kConsoleRows);
            section("Console: click copies", kCopyRows);
            if (!any) w::Muted(i18n::Format("No Tools & Console settings match \"{}\".", query));
        }

        void DrawKeys() {
            const auto [key, modifiers] = hotkeys::Current(hotkeys::kWorkbench);
            w::Muted(key ? i18n::Format("{} opens the Dev Tools window: quests, NPCs, cells, catalogs and the console tools.",
                               fusionui::keys::ChordName({.key = fusionui::keys::FromKeyCode(key), .modifiers = modifiers})) :
                           i18n::Text("No key opens the Dev Tools window. Use \"DEV TOOLS\" in the pause menu or \"Open another Fusion window\" at the top."));
            w::Heading(i18n::Text("Keybindings"));
            for (const auto& hotkey : kPageKeys) {
                w::BeginRow(i18n::Text(hotkey.label));
                fusionui::keys::HotkeyEditor(hotkeys::kProvider, hotkey.id);
                w::EndRow();
            }
        }

        class SettingsPanel final : public fusionui::Client {
            ConsoleInput nativeInput_;

            void OnFocusChanged(bool focused) override {
                if (focused && !gameLoaded && SettingsReady()) Post("requestSettings");
                if (!focused) nativeInput_.Reset();
                DevToolsUI::Get().OnFocusChanged(focused);
            }
            void OnContextCreated(const fusionui::FrameContext&) override {
                ConsoleUI::InstallInput(nativeInput_);
            }
            void Draw(const fusionui::FrameContext&) override {
                fusionui::TakeSettingsJump(*this);  // one page: every row is already on it
                ImGui::SetCursorPos({theme::Px(24), theme::Px(20)});
                ImGui::BeginGroup();
                w::Title(i18n::Text("Tools & Console"));
                if (!SettingsReady()) {
                    // Listed from the first title frames; the saved settings load with the game data shortly after.
                    w::Muted(i18n::Text("Settings load in a moment, once the game data is ready."));
                } else {
                    DrawKeys();
                    ImGui::Dummy({0, theme::Px(8)});
                    if (const auto query = fusionui::SettingsSearch(); !query.empty()) DrawMatchingRows(query);
                    else DrawQuickSettingsRows();
                }
                ImGui::EndGroup();
            }
        };
    }

    fusionui::Client& SharedSettingsClient() {
        static SettingsPanel panel;
        return panel;
    }

    void RegisterSettingsPanel() {
        fusionui::Register(SharedSettingsClient(), {.name = "FusionToolsSettings", .modal = true, .pausesGame = true,
            .settings = true, .settingsLabel = "Tools & Console", .settingsIcon = fusionui::modern::icon::Terminal, .settingsCategory = "Fusion",
            .settingsReset = [] { Post("resetSettings"); }});
        std::vector<fusionui::SettingsEntry> index;
        const auto add = [&](const auto& rows, const char* section) {
            for (const auto& row : rows) index.push_back({row.label, section, row.note ? row.note : "", row.key});
        };
        add(kPlayerRows, "Player & tools");
        add(kConsoleRows, "Console");
        add(kCopyRows, "Console: click copies");
        for (const auto& hotkey : kPageKeys) index.push_back({hotkey.label, "Keybindings", "", hotkey.id});
        fusionui::SetSettingsIndex(SharedSettingsClient(), index);
    }

    void SetGameLoaded(bool loaded) { gameLoaded = loaded; }

    void DrawQuickSettingsRows() {
        const auto snapshot = Model::Get().Get(Channel::Settings);
        const auto settings = snapshot ? *snapshot : nlohmann::json::object();
        const auto toggles = [&](const auto& rows) {
            for (const Toggle& row : rows) DrawToggle(row, settings);
        };
        if (!ImGui::BeginTable("##quickColumns", 2, ImGuiTableFlags_SizingStretchSame | ImGuiTableFlags_PadOuterX)) return;
        ImGui::TableNextColumn();
        w::Heading(i18n::Text("Player & tools"));
        toggles(kPlayerRows);
        if (!gameLoaded) w::Wrapped(i18n::Text("Load a save to use god mode, player collision and the workbench pages."), theme::Muted);
        w::Wrapped(i18n::Text("Plugin, page, filters and text drafts are saved automatically."), theme::Muted);
        ImGui::TableNextColumn();
        w::Heading(i18n::Text("Console"));
        toggles(kConsoleRows);
        w::Muted(i18n::Text("Click copies"));
        toggles(kCopyRows);
        w::Wrapped(i18n::Text("Combine fields, or turn all off to leave the clipboard alone."), theme::Muted);
        ImGui::EndTable();
    }
}
