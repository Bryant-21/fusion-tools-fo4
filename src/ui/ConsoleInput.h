#pragma once
#include <imgui.h>
#include <string>
#include <atomic>

namespace fusiontools::ui {
    inline void FocusConsoleInput(bool& requested) {
        if (!requested) return;
        if (ImGui::IsItemActive()) { requested = false; return; }
        ImGui::SetWindowFocus();
        ImGui::SetKeyboardFocusHere(-1);
    }

    struct ConsoleInput {
        void Install(bool nativeClipboard = true, bool modifierFix = true);
        void Reset() { resetRequested.store(true); }
        std::atomic_bool resetRequested{false};
        ImGuiContext* installedContext{};
        ImGuiID hookID{};
        bool leftCtrl{}, rightCtrl{}, leftShift{}, rightShift{}, leftAlt{}, rightAlt{}, leftSuper{}, rightSuper{};
        std::string clipboard;
    };
}
