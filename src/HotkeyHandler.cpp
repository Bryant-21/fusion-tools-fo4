#include "HotkeyHandler.h"

#include "DevToolsSettings.h"
#include "FliesProbe.h"
#include "ui/DevToolsUI.h"
#include "ui/EngineSource.h"
#include "ui/UiText.h"
#include "fusionui/Keybindings.h"
#include "fusionframework/InputHandlers.h"

#include <Windows.h>

#include <chrono>

namespace fusiontools {
    namespace {
        constexpr std::uint32_t kPadBack = 0x0020;  // XInput Back: View on Xbox, Share/Create on PlayStation
        constexpr auto kTapGap = std::chrono::milliseconds(450);

        // Controller open gesture: three Back taps, each within kTapGap of the one before.
        bool TripleTapBack()
        {
            static int taps = 0;
            static std::chrono::steady_clock::time_point last;
            const auto now = std::chrono::steady_clock::now();
            taps = now - last <= kTapGap ? taps + 1 : 1;
            last = now;
            if (taps < 3) return false;
            taps = 0;
            return true;
        }

        bool Matches(std::uint32_t a_pressed, std::uint32_t a_configured)
        {
            return a_configured != 0 && a_pressed == a_configured;
        }

        // The shader plugin owns End and forwards it to DevTools when configured.
        bool F4FXOwnsEngineLabKey(std::uint32_t a_key)
        {
            return a_key == VK_END && ui::engine::F4FXLoaded();
        }
    }

    HotkeyHandler* HotkeyHandler::GetSingleton()
    {
        static HotkeyHandler instance;
        return &instance;
    }

    void HotkeyHandler::Register()
    {
        auto* controls = RE::MenuControls::GetSingleton();
        if (!controls) {
            REX::WARN("FusionTools could not register keyboard hotkeys: MenuControls unavailable");
            return;
        }
        fusionframework::input::Register(GetSingleton());
        const auto& settings = DevToolsSettings::Get();
        ui::DevToolsUI::Get().SetCloseKeys(settings.WorkbenchHotkey(), settings.EngineLabHotkey());
        fusionui::keys::Register("FusionTools", "Fusion Tools", [] {
            std::vector<fusionui::keys::Binding> bindings;
            const auto& current = DevToolsSettings::Get();
            const auto add = [&](const char* id, const char* label, std::uint32_t key, int modifiers = 0) {
                if (!key) return;
                bindings.push_back({id, label, "", fusionui::keys::FromVirtualKey(key), modifiers, false, {"*"}, "press",
                    i18n::Text("Registered MenuControls shortcut; another focused UI can consume input first.")});
            };
            add("workbench", "Open workbench", current.WorkbenchHotkey());
            if (!F4FXOwnsEngineLabKey(current.EngineLabHotkey())) add("engineLab", "Open Engine Lab", current.EngineLabHotkey());
            add("fliesToggle", "Toggle flies race flag", current.FliesToggleHotkey());
            add("fliesReport", "Report flies", current.FliesReportHotkey());
            add("fliesActorSwap", "Toggle nearest actor race", current.FliesActorSwapHotkey());
            return bindings;
        });
        REX::INFO(
            "FusionTools keyboard hotkeys registered: workbench={} engineLab={} Flies toggle={} report={} actor swap={}",
            settings.WorkbenchHotkey(),
            settings.EngineLabHotkey(),
            settings.FliesToggleHotkey(),
            settings.FliesReportHotkey(),
            settings.FliesActorSwapHotkey());
    }

    bool HotkeyHandler::ShouldHandleEvent(const RE::InputEvent* a_event)
    {
        if (!a_event || a_event->eventType != RE::INPUT_EVENT_TYPE::kButton) {
            return false;
        }
        const auto* button = a_event->As<RE::ButtonEvent>();
        if (!button) {
            return false;
        }
        if (a_event->device == RE::INPUT_DEVICE::kGamepad) {
            return static_cast<std::uint32_t>(button->GetBSButtonCode()) == kPadBack;
        }
        if (a_event->device != RE::INPUT_DEVICE::kKeyboard) {
            return false;
        }
        const auto pressedVirtualKey = static_cast<std::uint32_t>(button->GetBSButtonCode());
        const auto& settings = DevToolsSettings::Get();
        return Matches(pressedVirtualKey, settings.WorkbenchHotkey()) ||
               Matches(pressedVirtualKey, settings.EngineLabHotkey()) ||
               Matches(pressedVirtualKey, settings.FliesToggleHotkey()) ||
               Matches(pressedVirtualKey, settings.FliesReportHotkey()) ||
               Matches(pressedVirtualKey, settings.FliesActorSwapHotkey());
    }

    void HotkeyHandler::OnButtonEvent(const RE::ButtonEvent* a_event)
    {
        if (!a_event || !a_event->QJustPressed()) {
            return;
        }
        const auto pressedVirtualKey = static_cast<std::uint32_t>(a_event->GetBSButtonCode());
        auto& settings = DevToolsSettings::Get();
        auto& workbench = ui::DevToolsUI::Get();
        if (a_event->device == RE::INPUT_DEVICE::kGamepad) {
            if (pressedVirtualKey == kPadBack && TripleTapBack() && !workbench.IsOpen()) workbench.Toggle();
            return;
        }
        // While the workbench is open it closes itself on these keys (FusionUI owns the input then).
        if (Matches(pressedVirtualKey, settings.WorkbenchHotkey())) {
            if (!workbench.IsOpen()) workbench.Toggle();
        } else if (Matches(pressedVirtualKey, settings.EngineLabHotkey())) {
            // Home is also a caret key: leave it to a vanilla text field that has focus.
            const auto* controls = RE::ControlMap::GetSingleton();
            const bool typing = controls && controls->byTextEntryCount > 0;
            if (!workbench.IsOpen() && !typing && !F4FXOwnsEngineLabKey(pressedVirtualKey)) workbench.OpenAt(ui::Page::Streaming);
        } else if (Matches(pressedVirtualKey, settings.FliesToggleHotkey())) {
            FliesProbe::ToggleRaceFlag();
        } else if (Matches(pressedVirtualKey, settings.FliesReportHotkey())) {
            FliesProbe::Report();
        } else if (Matches(pressedVirtualKey, settings.FliesActorSwapHotkey())) {
            FliesProbe::ToggleNearestActorRace();
        }
    }
}
