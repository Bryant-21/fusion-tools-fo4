#include "ui/ConsoleInput.h"
#include <imgui_internal.h>
#include <Windows.h>
#include <algorithm>
#include <cstring>

namespace fusiontools::ui {
    namespace {
        const char* ReadClipboard(ImGuiContext*) {
            auto& input = *static_cast<ConsoleInput*>(ImGui::GetPlatformIO().Platform_ClipboardUserData);
            input.clipboard.clear();
            if (!OpenClipboard(GetForegroundWindow())) return input.clipboard.c_str();
            const auto memory = GetClipboardData(CF_UNICODETEXT);
            const auto* wide = memory ? static_cast<const wchar_t*>(GlobalLock(memory)) : nullptr;
            if (wide) {
                const auto capacity = GlobalSize(memory) / sizeof(wchar_t);
                const auto length = wcsnlen_s(wide, std::min<std::size_t>(capacity, 131073));
                if (length < capacity && length <= 131072) {
                    const auto count = WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, wide, static_cast<int>(length), nullptr, 0, nullptr, nullptr);
                    if (count > 0) {
                        input.clipboard.resize(static_cast<std::size_t>(count));
                        WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, wide, static_cast<int>(length), input.clipboard.data(), count, nullptr, nullptr);
                    }
                }
                GlobalUnlock(memory);
            }
            CloseClipboard();
            return input.clipboard.c_str();
        }
        void WriteClipboard(ImGuiContext*, const char* text) {
            if (!text) return;
            const auto owner = GetForegroundWindow();
            if (!owner) return; // EmptyClipboard with a null owner would discard data before Set fails.
            const auto count = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, text, -1, nullptr, 0);
            if (count <= 0) return;
            const auto memory = GlobalAlloc(GMEM_MOVEABLE, static_cast<SIZE_T>(count) * sizeof(wchar_t));
            if (!memory) return;
            auto* wide = static_cast<wchar_t*>(GlobalLock(memory));
            if (!wide) { GlobalFree(memory); return; }
            MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, text, -1, wide, count);
            GlobalUnlock(memory);
            if (!OpenClipboard(owner)) { GlobalFree(memory); return; }
            if (!EmptyClipboard() || !SetClipboardData(CF_UNICODETEXT, memory)) GlobalFree(memory);
            CloseClipboard();
        }
        void Modifiers(ImGuiContext* context, ImGuiContextHook* hook) {
            auto& input = *static_cast<ConsoleInput*>(hook->UserData);
            if (input.resetRequested.exchange(false)) {
                input.leftCtrl = input.rightCtrl = input.leftShift = input.rightShift = false;
                input.leftAlt = input.rightAlt = input.leftSuper = input.rightSuper = false;
            }
#ifndef FUSIONTOOLS_PREVIEW
            // Alt+Tab releases Alt in another window, so its key-up never arrives; a modifier
            // left stuck turns Enter into Alt+Enter and Ctrl+V into Ctrl+Alt+V.
            const std::pair<bool*, int> physical[]{{&input.leftCtrl, VK_LCONTROL}, {&input.rightCtrl, VK_RCONTROL},
                {&input.leftShift, VK_LSHIFT}, {&input.rightShift, VK_RSHIFT}, {&input.leftAlt, VK_LMENU},
                {&input.rightAlt, VK_RMENU}, {&input.leftSuper, VK_LWIN}, {&input.rightSuper, VK_RWIN}};
            bool released = false;
            for (const auto& [held, vk] : physical) {
                if (*held && !(GetAsyncKeyState(vk) & 0x8000)) { *held = false; released = true; }
            }
            if (released) {
                auto& io = ImGui::GetIO();
                io.AddKeyEvent(ImGuiMod_Ctrl, input.leftCtrl || input.rightCtrl);
                io.AddKeyEvent(ImGuiMod_Shift, input.leftShift || input.rightShift);
                io.AddKeyEvent(ImGuiMod_Alt, input.leftAlt || input.rightAlt);
                io.AddKeyEvent(ImGuiMod_Super, input.leftSuper || input.rightSuper);
            }
#endif
            // NewFramePre runs after FusionUI queues key events and before ImGui reads them. Each aggregate
            // modifier goes right after its left/right key, so Ctrl and V in one batch still read as Ctrl+V.
            ImVector<ImGuiInputEvent> events;
            events.swap(context->InputEventsQueue);
            auto& io = ImGui::GetIO();
            for (const auto& event : events) {
                context->InputEventsQueue.push_back(event);
                if (event.Type == ImGuiInputEventType_Focus && !event.AppFocused.Focused) {
                    input.leftCtrl = input.rightCtrl = input.leftShift = input.rightShift = false;
                    input.leftAlt = input.rightAlt = input.leftSuper = input.rightSuper = false;
                }
                if (event.Type != ImGuiInputEventType_Key) continue;
                const auto key = event.Key.Key;
                const bool down = event.Key.Down;
                switch (key) {
                case ImGuiKey_LeftCtrl: input.leftCtrl = down; break;
                case ImGuiKey_RightCtrl: input.rightCtrl = down; break;
                case ImGuiKey_LeftShift: input.leftShift = down; break;
                case ImGuiKey_RightShift: input.rightShift = down; break;
                case ImGuiKey_LeftAlt: input.leftAlt = down; break;
                case ImGuiKey_RightAlt: input.rightAlt = down; break;
                case ImGuiKey_LeftSuper: input.leftSuper = down; break;
                case ImGuiKey_RightSuper: input.rightSuper = down; break;
                default: continue;
                }
                io.AddKeyEvent(ImGuiMod_Ctrl, input.leftCtrl || input.rightCtrl);
                io.AddKeyEvent(ImGuiMod_Shift, input.leftShift || input.rightShift);
                io.AddKeyEvent(ImGuiMod_Alt, input.leftAlt || input.rightAlt);
                io.AddKeyEvent(ImGuiMod_Super, input.leftSuper || input.rightSuper);
            }
        }
    }
    void ConsoleInput::Install(bool nativeClipboard, bool modifierFix) {
        const auto* context = ImGui::GetCurrentContext();
        if (installedContext == context && hookID) ImGui::RemoveContextHook(installedContext, hookID);
        hookID = 0; installedContext = ImGui::GetCurrentContext();
        leftCtrl = rightCtrl = leftShift = rightShift = leftAlt = rightAlt = leftSuper = rightSuper = false;
        if (modifierFix) {
            ImGuiContextHook hook;
            hook.Type = ImGuiContextHookType_NewFramePre;
            hook.Callback = Modifiers;
            hook.UserData = this;
            hookID = ImGui::AddContextHook(ImGui::GetCurrentContext(), &hook);
        }
        if (nativeClipboard) {
            auto& platform = ImGui::GetPlatformIO();
            platform.Platform_ClipboardUserData = this;
            platform.Platform_GetClipboardTextFn = ReadClipboard;
            platform.Platform_SetClipboardTextFn = WriteClipboard;
        }
    }
}
