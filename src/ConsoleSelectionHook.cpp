#include "pch.h"
#include "ConsoleSelectionHook.h"
#include "DevToolsService.h"
#include "GameIDs.h"
#include "DevToolsSettings.h"
#include "console/ConsoleBackend.h"

#include <RE/B/BSUIScaleformData.h>
#include <cstring>

namespace fusiontools::ConsoleSelectionHook {
    namespace {
        REL::Relocation<RE::UI_MESSAGE_RESULTS (*)(RE::Console*, RE::UIMessage&)> original;

        RE::UI_MESSAGE_RESULTS ProcessMessage(RE::Console* a_console, RE::UIMessage& a_message)
        {
            bool click = false;
            if (a_message.type == RE::UI_MESSAGE_TYPE::kScaleformEvent && !a_console->minimized) {
                const auto* data = static_cast<const RE::BSUIScaleformData*>(a_message.QData());
                if (data && data->scaleformEvent) {
                    // GFx::Event::MouseDown is 2, the branch that calls CalculateConsolePickRefs.
                    std::uint32_t eventType = 0;
                    std::memcpy(&eventType, data->scaleformEvent, sizeof(eventType));
                    click = eventType == 2;
                }
            }
            // ProcessConsoleLog drains the buffer even while its Scaleform movie is hidden.
            const bool consumesOutput = a_message.type == RE::UI_MESSAGE_TYPE::kUpdate ||
                a_message.type == RE::UI_MESSAGE_TYPE::kShow;
            // An exception must not unwind through the engine's vfunc caller.
            const auto guarded = [](auto&& a_work) {
                try {
                    a_work();
                } catch (const std::exception& error) {
                    REX::WARN("FusionTools console hook: {}", error.what());
                }
            };
            if (consumesOutput) guarded([] { console::Backend::Get().CaptureNativeOutput(); });
            const auto result = original(a_console, a_message);
            guarded([&] {
                if (consumesOutput) console::Backend::Get().CaptureNativeOutput();
                const auto& settings = DevToolsSettings::Get();
                if ((settings.EnhancedConsole() || settings.ConsoleSelectionHighlight() || settings.ConsoleAutoPRID() ||
                        settings.ConsoleShowInvisible()) &&
                    (a_message.type == RE::UI_MESSAGE_TYPE::kHide || a_message.type == RE::UI_MESSAGE_TYPE::kForceHide)) {
                    console::Backend::Get().NativeMenuClosed();
                }
                if ((settings.EnhancedConsole() || settings.ConsoleHighlightOnlyWhileOpen()) && a_message.type == RE::UI_MESSAGE_TYPE::kShow) {
                    console::Backend::Get().NativeMenuShown();
                }
                if (click) {
                    static REL::Relocation<RE::NiPointer<RE::NiAVObject>*> geometry{ ids::Console::NonRefPick3D };
                    DevToolsService::Get().CaptureConsoleClick(geometry->get());
                }
            });
            return result;
        }
    }

    void Install()
    {
        static bool installed = false;
        if (installed) return;
        REL::Relocation<std::uintptr_t> vtable{ RE::VTABLE::Console[0] };
        original = vtable.write_vfunc(3, &ProcessMessage);
        installed = true;
        REX::INFO("FusionTools console click capture installed");
    }
}
