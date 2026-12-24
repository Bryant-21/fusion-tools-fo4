#include "HotkeyHandler.h"

#include "DevToolsSettings.h"
#include "FilmCamera.h"
#include "FliesProbe.h"
#include "Hotkeys.h"
#include "ui/DevToolsUI.h"
#include "ui/EngineSource.h"
#include "ui/UiText.h"
#include "fusionui/fo4/MenuRefs.h"
#include "fusionframework/InputHandlers.h"

#include <Windows.h>

#include <algorithm>
#include <chrono>
#include <string_view>

namespace fusiontools {
    namespace {
        constexpr auto kTapGap = std::chrono::milliseconds(450);

        // Controller open gesture: three taps, each within kTapGap of the one before.
        bool TripleTap()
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

        // In fusionui::keys::Hotkey codes.
        int KeyOf(const RE::ButtonEvent& a_event)
        {
            switch (a_event.device.get()) {
            case RE::INPUT_DEVICE::kGamepad: return fusionui::keys::FromGamepadMask(static_cast<unsigned int>(a_event.idCode));
            case RE::INPUT_DEVICE::kMouse: return 256 + static_cast<int>(a_event.idCode);
            case RE::INPUT_DEVICE::kKeyboard: return static_cast<int>(a_event.idCode);
            default: return 0;
            }
        }

        int HeldModifiers()
        {
            const auto held = [](int a_key) { return (::GetAsyncKeyState(a_key) & 0x8000) != 0; };
            return (held(VK_SHIFT) ? 1 : 0) | (held(VK_CONTROL) ? 2 : 0) | (held(VK_MENU) ? 4 : 0);
        }

        bool Typing()
        {
            const auto* controls = RE::ControlMap::GetSingleton();
            return (controls && controls->byTextEntryCount > 0) || fusionui::fo4::menurefs::IsOpen(RE::Console::MENU_NAME);
        }

        // The id of the hotkey this press belongs to, or empty.
        std::string_view Pressed(const RE::ButtonEvent& a_event)
        {
            const int key = KeyOf(a_event);
            if (!key) return {};
            const std::pair chord{key, HeldModifiers()};
            const auto found = std::ranges::find(hotkeys::kAll, chord, hotkeys::Current);
            return found == hotkeys::kAll.end() || (!hotkeys::WorksWhileTyping(key) && Typing()) ? std::string_view{} : found->id;
        }

        // Extra modifiers are allowed: Shift is held to sprint and Ctrl to sneak while filming.
        int FilmKey(const RE::ButtonEvent& a_event, const auto& a_hotkeys)
        {
            const int key = KeyOf(a_event);
            if (!key) return -1;
            const auto found = std::ranges::find_if(a_hotkeys, [key](const hotkeys::Hotkey& hotkey) {
                const auto [wanted, modifiers] = hotkeys::Current(hotkey);
                return wanted == key && (HeldModifiers() & modifiers) == modifiers;
            });
            if (found == a_hotkeys.end() || (!hotkeys::WorksWhileTyping(key) && Typing())) return -1;
            return static_cast<int>(found - a_hotkeys.begin());
        }

        bool Film(const RE::ButtonEvent& a_event, bool a_act)
        {
            if (!a_event.QPressed() || !DevToolsSettings::Get().FilmCameraEnabled()) return false;
            if (const int shot = a_event.QJustPressed() ? FilmKey(a_event, hotkeys::kFilmShots) : -1; shot >= 0) {
                if (a_act) FilmCamera::SetShot(shot == FilmCamera::Shot() ? FilmCamera::kOff : shot);
                return true;
            }
            if (FilmCamera::Shot() == FilmCamera::kOff) return false;
            const int framing = FilmKey(a_event, hotkeys::kFilmFraming);
            if (framing < 0) return false;
            if (!a_act) return true;
            const std::string_view id = hotkeys::kFilmFraming[static_cast<std::size_t>(framing)].id;
            const auto axis = [id](const hotkeys::Hotkey& less, const hotkeys::Hotkey& more) { return id == more.id ? 1.0F : id == less.id ? -1.0F : 0.0F; };
            if (id == hotkeys::kFilmReset.id) FilmCamera::ResetShot();
            else FilmCamera::Push(axis(hotkeys::kFilmLeft, hotkeys::kFilmRight), axis(hotkeys::kFilmDown, hotkeys::kFilmUp),
                axis(hotkeys::kFilmCloser, hotkeys::kFilmFarther));
            return true;
        }

        bool IsPadOpen(int a_key)
        {
            return a_key && a_key == hotkeys::Current(hotkeys::kWorkbenchPad).first;
        }

        // The shader plugin owns End and forwards it to DevTools when configured.
        bool F4FXOwnsEngineLabKey(int a_key)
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
        if (!RE::MenuControls::GetSingleton()) {
            REX::WARN("FusionTools could not register hotkeys: MenuControls unavailable");
            return;
        }
        for (const auto& hotkey : hotkeys::kAll) {
            fusionui::keys::RegisterHandledHotkey(hotkeys::kProvider, "Fusion Tools", {hotkey.id, hotkey.label, hotkey.key},
                [](fusionui::keys::Binding& binding) {
                    binding.contexts = {"*"};
                    binding.conditions = i18n::Text("Registered MenuControls shortcut; another focused UI can consume input first.");
                });
            const auto [key, modifiers] = hotkeys::Current(hotkey);
            REX::INFO("FusionTools hotkey {}: key {} modifiers {}", hotkey.id, key, modifiers);
        }
        hotkeys::RegisterHandled();
        fusionframework::input::Register(GetSingleton());
    }

    bool HotkeyHandler::ShouldHandleEvent(const RE::InputEvent* a_event)
    {
        if (!a_event || a_event->eventType != RE::INPUT_EVENT_TYPE::kButton) {
            return false;
        }
        const auto* button = a_event->As<RE::ButtonEvent>();
        return button && (Film(*button, false) || (button->QJustPressed() && (IsPadOpen(KeyOf(*button)) || !Pressed(*button).empty())));
    }

    void HotkeyHandler::OnButtonEvent(const RE::ButtonEvent* a_event)
    {
        if (!a_event || Film(*a_event, true) || !a_event->QJustPressed()) {
            return;
        }
        auto& workbench = ui::DevToolsUI::Get();
        const auto pressed = Pressed(*a_event);
        // While the workbench is open it closes itself on these keys (FusionUI owns the input then).
        if (pressed == hotkeys::kWorkbench.id) {
            if (!workbench.IsOpen()) workbench.Toggle();
        } else if (pressed == hotkeys::kEngineLab.id) {
            if (!workbench.IsOpen() && !F4FXOwnsEngineLabKey(KeyOf(*a_event))) workbench.OpenAt(ui::Page::Streaming);
        } else if (pressed == hotkeys::kFliesToggle.id) {
            FliesProbe::ToggleRaceFlag();
        } else if (pressed == hotkeys::kFliesReport.id) {
            FliesProbe::Report();
        } else if (pressed == hotkeys::kFliesActorSwap.id) {
            FliesProbe::ToggleNearestActorRace();
        } else if (IsPadOpen(KeyOf(*a_event)) && TripleTap() && !workbench.IsOpen()) {
            workbench.Toggle();
        }
    }
}
