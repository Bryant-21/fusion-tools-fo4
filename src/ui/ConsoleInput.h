#pragma once
#include <imgui.h>
#include <string>
#include <string_view>
#include <atomic>

namespace fusiontools::ui {
    inline void FocusConsoleInput(std::atomic_bool& requested) {
        if (!requested) return;
        if (ImGui::IsItemActive()) { requested = false; return; }
        ImGui::SetWindowFocus();
        ImGui::SetKeyboardFocusHere(-1);
    }

    // UTF-8 text to the Windows clipboard; false leaves the clipboard as it was.
    bool WriteClipboardText(std::string_view text);

    struct ConsoleInput {
        void Install(bool nativeClipboard = true, bool modifierFix = true);
        void Reset() { resetRequested.store(true); }
        std::atomic_bool resetRequested{false};
        ImGuiContext* installedContext{};
        ImGuiID hookID{};
        bool leftCtrl{}, rightCtrl{}, leftShift{}, rightShift{}, leftAlt{}, rightAlt{}, leftSuper{}, rightSuper{};
        std::string clipboard;
        bool clipboardTooLong{};
    };
}
