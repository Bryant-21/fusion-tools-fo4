#pragma once

#include "fusionui/FusionUI.h"
#include "ui/UiState.h"
#include "ui/ConsoleInput.h"
#include "ui/PluginList.h"

#include <atomic>
#include <chrono>
#include <cstdint>

namespace fusiontools::ui {
    class DevToolsUI final : public fusionui::Client {
    public:
        static DevToolsUI& Get();

        void Register();
        // Callable from any thread (hotkeys). Toggle reopens the last page.
        void Toggle();
        void OpenAt(Page page);
        void Close();
        bool IsOpen() const;
        // Windows virtual-key codes.
        void SetCloseKeys(std::uint32_t workbench, std::uint32_t engineLab);

        void Draw(const fusionui::FrameContext& frame) override;
        void OnContextCreated(const fusionui::FrameContext& frame) override;
        void OnFocusChanged(bool focused) override;

        UiState& State() { return state_; }

    private:
        void OnOpened();
        void PrepareFrame();
        bool DrawWorkbench(const fusionui::FrameContext& frame, bool sharedSettings);
        void Sync();
        void SetPage(Page page);
        void SelectPlugin(std::string plugin, bool remember);
        void HandleKeys(bool sharedSettings);
        void DrawTopBar(const fusionui::FrameContext& frame, bool sharedSettings);
        void DrawSidebar();
        void ToggleSidebar();
        void ToggleRail();
        void DrawRail();
        void DrawPage();
        void DrawStatusBar(const fusionui::FrameContext& frame);
        void DrawModernBody(ImVec2 origin, ImVec2 size, bool sharedSettings);
        // The character view needs the room: both panels narrow while it shows, without changing the saved choice.
        bool SidebarCompact() const { return sidebarCollapsed_ || characterView_; }
        bool RailCompact() const { return railCollapsed_ || characterView_; }

        UiState state_;
        plugins::Rail rail_;
        ConsoleInput nativeInput_;
        std::atomic<int> pendingPage_{-1};
        std::atomic<bool> opened_{false};
        // The first open came from OpenAt (Engine Lab key): the saved last page must not replace it.
        bool openedAtPage_{false};
        bool closeArmed_{false};
        bool sidebarCollapsed_{false};
        bool railCollapsed_{false};
        bool fullscreen_{false};
        bool characterPreview_{false};
        // Last state sent to the game; written from Draw and from OnFocusChanged.
        std::atomic<bool> characterView_{false};
        std::string lastPlugin_{"*"};  // "*" = All plugins
        float railWidth_{0.0F};  // unscaled
        float sidebarWidth_{0.0F};  // unscaled
        bool settingsToggle_{false};
        bool settingsOpenAtClick_{false};
        std::atomic<std::uint32_t> workbenchKey_{0};
        std::atomic<std::uint32_t> engineLabKey_{0};
        nlohmann::json lastTextInputs_;
        std::chrono::steady_clock::time_point textInputsChangedAt_{};
        bool textInputsDirty_ = false;
        JsonPtr settingsSeen_;
        JsonPtr catalogsSeen_;
        JsonPtr consoleTargetSeen_;
    };

}
