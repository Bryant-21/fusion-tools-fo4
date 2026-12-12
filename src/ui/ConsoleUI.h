#pragma once

#include "fusionui/FusionUI.h"
#include "console/InputEditor.h"
#include "console/SelectionOutline.h"
#include "ui/ConsoleInput.h"
#include "ui/Model.h"
#include "fusionui/modern/Widgets.h"
#include <array>
#include <atomic>
#include <optional>
#include <imgui.h>

namespace fusiontools::ui {
    class ConsoleUI final : public fusionui::Client {
    public:
        static ConsoleUI& Get();
        static void InstallInput(ConsoleInput& input);
        void Register();
        void OnContextCreated(const fusionui::FrameContext&) override;
        void OnFocusChanged(bool focused) override;
        void Draw(const fusionui::FrameContext&) override;
#ifdef FUSIONTOOLS_PREVIEW
        static void SetPreviewClipboard(std::string text);
        static const std::string& PreviewClipboard();
        static void SetPreviewControl(bool held);
        static void SetPreviewNativeClipboard(bool enabled);
        static void SetPreviewModifierFix(bool enabled);
        static void SetPreviewTextScale(float scale);
#endif
    private:
        static int InputCallback(ImGuiInputTextCallbackData* data);
        void Send(const char* action, nlohmann::json fields = nlohmann::json::object());
        void Submit();
        void Run(std::string command);
        void DrawSelectionMenu(const nlohmann::json& selection);
        void DrawInspector(const fusionui::FrameContext& frame, const nlohmann::json& selection, ImVec2 consoleSize);
        void DrawPresets(const fusionui::FrameContext& frame, nlohmann::json* controls = nullptr);
        std::array<char, 81> presetName_{};
        std::array<char, 128 * 1024 + 1> presetText_{};
        nlohmann::json presetOriginal_, presetPendingLoad_, presetBaseline_;
        std::uint64_t presetResultSerial_{0};
        bool presetDelete_{false};
        console::InputEditor editor_;
        int completionSelection_{-1};
        std::string completionText_;
        std::vector<console::Completion> argumentMatches_;
        std::string argumentInput_;
        std::array<char, 128> filter_{};
        bool filterOpen_{false}, focusFilter_{false}, filterActive_{false}, selectionMenuPending_{false};
        bool inspectOpen_{false};
        std::string inspectedRef_;
        std::array<char, 64> inspectFilter_{};
        std::uint64_t copiedLine_{0};
        ConsoleInput nativeInput_;
        float heightRatio_{0.45F};
        bool heightDragging_{false};
        bool popupWasOpen_{false};
        bool wasHidden_{false};
        std::array<char, console::Session::kMaxCommand + 1> input_{};
        std::array<char, 128 * 1024 + 1> batchInput_{};
        bool batchMode_{false}, batchWasRunning_{false};
        fusionui::modern::w::QuickSettingsState quickSettings_;
        std::atomic_uint64_t generation_{0};
        std::uint64_t requestID_{0}, outputSerial_{0};
        // OnFocusChanged writes these from the thread that opens or closes the client, not Draw's render thread.
        std::atomic_bool closeArmed_{false}, focusInput_{true}, closeRequested_{false};
        bool restoreCaret_{false};
        JsonPtr seen_, commandsSeen_;
    };

    class ConsoleHighlightUI final : public fusionui::Client {
    public:
        // Returns a normalized screen point; called every frame so boxes follow the camera.
        using Projector = std::optional<console::Point2> (*)(console::Point3);
        static ConsoleHighlightUI& Get();
        void Register();
        void SetProjector(Projector projector) { projector_.store(projector); }
        void Draw(const fusionui::FrameContext&) override;
    private:
        std::atomic<Projector> projector_{nullptr};
    };
}
