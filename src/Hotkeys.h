#pragma once

#include "fusionui/Keybindings.h"
#include "ui/UiText.h"

#include <array>
#include <initializer_list>
#include <string>
#include <utility>

namespace fusiontools::hotkeys {
    inline constexpr auto kProvider = "FusionTools";

    // `key` is the default, in fusionui::keys::Hotkey codes. Ids are saved in players' FusionUI.toml.
    struct Hotkey {
        const char* id;
        const char* label;
        int key;
        int modifiers = 0;
    };
    inline constexpr Hotkey kWorkbench{"Workbench", "Open Dev Tools", 0x79};
    inline constexpr Hotkey kEngineLab{"EngineLab", "Open Engine Lab", 0x24};
    // The Flies actions change Scorchbeast race data, so they ship unbound.
    inline constexpr Hotkey kFliesToggle{"FliesToggle", "Toggle flies race flag", 0};
    inline constexpr Hotkey kFliesReport{"FliesReport", "Report flies", 0};
    inline constexpr Hotkey kFliesActorSwap{"FliesActorSwap", "Toggle nearest actor race", 0};
    // Where two share a key, the first wins.
    inline constexpr std::array kAll{kWorkbench, kEngineLab, kFliesToggle, kFliesReport, kFliesActorSwap};

    // Three taps of it open Dev Tools; in Dev Tools one tap closes it.
    inline constexpr Hotkey kWorkbenchPad{"WorkbenchPad", "Open Dev Tools (controller, tap 3 times)", 271};  // View

    // Inside the Dev Tools window.
    inline constexpr Hotkey kFocusSearch{"FocusSearch", "Dev Tools: search", 'F', 2};  // Ctrl+F
    inline constexpr Hotkey kFocusPlugins{"FocusPlugins", "Dev Tools: plugin filter", 'P', 2};  // Ctrl+P
    inline constexpr Hotkey kFocusPad{"FocusPad", "Dev Tools: search or plugin filter (controller)", 279};  // Y
    inline constexpr Hotkey kSidebar{"Sidebar", "Dev Tools: show or hide the sidebar", 'B', 2};  // Ctrl+B
    inline constexpr Hotkey kSidebarPad{"SidebarPad", "Dev Tools: show or hide the sidebar (controller)", 272};  // L3
    inline constexpr Hotkey kPluginRail{"PluginRail", "Dev Tools: show or hide the plugin list", 0};
    inline constexpr Hotkey kPluginRailPad{"PluginRailPad", "Dev Tools: show or hide the plugin list (controller)", 273};  // R3
    inline constexpr Hotkey kQuickSettings{"QuickSettings", "Dev Tools: quick settings", 0};
    inline constexpr Hotkey kQuickSettingsPad{"QuickSettingsPad", "Dev Tools: quick settings (controller)", 278};  // X
    inline constexpr Hotkey kConsoleFilter{"ConsoleFilter", "Console: filter output", 'F', 2};  // Ctrl+F
    inline constexpr std::array kWindow{kFocusSearch, kFocusPlugins, kFocusPad, kSidebar, kSidebarPad, kPluginRail, kPluginRailPad,
                                        kQuickSettings, kQuickSettingsPad, kConsoleFilter};

    // Film camera shots, in FilmCamera::kShotNames order; the current shot's own key ends it.
    inline constexpr std::array kFilmShots{Hotkey{"FilmFront", "Film camera: from the front", 0x75},  // F6
                                           Hotkey{"FilmBehind", "Film camera: from behind", 0x76},   // F7
                                           Hotkey{"FilmSide", "Film camera: from the side", 0x77}};  // F8
    // Held during a shot to frame it. Numpad 4 6 8 2 + - and 5.
    inline constexpr Hotkey kFilmLeft{"FilmLeft", "Film camera: move left around you", 0x64};
    inline constexpr Hotkey kFilmRight{"FilmRight", "Film camera: move right around you", 0x66};
    inline constexpr Hotkey kFilmUp{"FilmUp", "Film camera: higher", 0x68};
    inline constexpr Hotkey kFilmDown{"FilmDown", "Film camera: lower", 0x62};
    inline constexpr Hotkey kFilmCloser{"FilmCloser", "Film camera: closer", 0x6B};
    inline constexpr Hotkey kFilmFarther{"FilmFarther", "Film camera: farther away", 0x6D};
    inline constexpr Hotkey kFilmReset{"FilmReset", "Film camera: reset this shot", 0x65};
    inline constexpr std::array kFilmFraming{kFilmLeft, kFilmRight, kFilmUp, kFilmDown, kFilmCloser, kFilmFarther, kFilmReset};

    // Held while placing an object (Spawn > Place).
    inline constexpr Hotkey kPlaceLower{"PlaceLower", "Place object: lower", 0x11};  // Ctrl
    inline constexpr Hotkey kPlaceLowerPad{"PlaceLowerPad", "Place object: lower (controller)", 267};  // D-pad down
    inline constexpr Hotkey kPlaceRaise{"PlaceRaise", "Place object: raise", 0x12};  // Alt
    inline constexpr Hotkey kPlaceRaisePad{"PlaceRaisePad", "Place object: raise (controller)", 266};  // D-pad up
    inline constexpr Hotkey kPlaceSnap{"PlaceSnap", "Place object: snap to ground on or off", 'G'};
    inline constexpr Hotkey kPlaceSnapPad{"PlaceSnapPad", "Place object: snap to ground on or off (controller)", 268};  // D-pad left
    inline constexpr Hotkey kPlaceHeight{"PlaceHeight", "Place object: hold for the wheel to change height", 0x10};  // Shift
    inline constexpr Hotkey kPlaceHeightPad{"PlaceHeightPad", "Place object: hold for the wheel to change height (controller)", 0};
    inline constexpr std::array kPlacement{kPlaceLower, kPlaceLowerPad, kPlaceRaise, kPlaceRaisePad, kPlaceSnap, kPlaceSnapPad,
                                           kPlaceHeight, kPlaceHeightPad};

    // Every hotkey outside kAll: the HotkeyHandler, the Dev Tools window and object placement read these themselves.
    inline void RegisterHandled()
    {
        const auto add = [](const auto& a_hotkeys, const char* a_context, std::string a_conditions) {
            for (const auto& hotkey : a_hotkeys)
                fusionui::keys::RegisterHandledHotkey(kProvider, "Fusion Tools", {hotkey.id, hotkey.label, hotkey.key, hotkey.modifiers},
                    [a_context, a_conditions](fusionui::keys::Binding& binding) {
                        binding.contexts = {a_context};
                        binding.conditions = a_conditions;
                    });
        };
        add(std::array{kWorkbenchPad}, "Gameplay", i18n::Text("Tap 3 times to open Dev Tools; one tap closes it."));
        add(kFilmShots, "Gameplay", i18n::Text("Cuts to this third-person shot; the same key again ends it."));
        add(kFilmFraming, "Gameplay", i18n::Text("Works while a film camera shot is on."));
        add(kWindow, "Dev Tools", i18n::Text("Works while the Dev Tools window or its console is open."));
        add(kPlacement, "Dev Tools", i18n::Text("Works while you place an object from Spawn."));
    }

    // The player's key and modifiers; {0, 0} is unbound.
    inline std::pair<int, int> Current(const Hotkey& a_hotkey)
    {
        return fusionui::keys::CurrentHotkey(kProvider, a_hotkey.id);
    }

    // The hotkeys' current keys as their buttons show them, joined by " / "; empty when none is bound.
    inline std::string Names(std::initializer_list<Hotkey> a_hotkeys)
    {
        std::string names;
        for (const auto& hotkey : a_hotkeys) {
            const auto [key, modifiers] = Current(hotkey);
            if (!key) continue;
            if (!names.empty()) names += " / ";
            names += fusionui::keys::ChordName({.key = fusionui::keys::FromKeyCode(key), .modifiers = modifiers});
        }
        return names;
    }

    // `text` with the hotkey's current key, as a tooltip or hint shows it.
    inline std::string WithKey(std::string a_text, const Hotkey& a_hotkey)
    {
        const auto name = Names({a_hotkey});
        return name.empty() ? a_text : a_text + "  (" + name + ")";
    }

    // F1 to F24. Any other key belongs to the text field that has focus.
    constexpr bool WorksWhileTyping(int a_key) { return a_key >= 0x70 && a_key <= 0x87; }
}
