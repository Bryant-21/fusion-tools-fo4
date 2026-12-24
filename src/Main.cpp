#include "pch.h"

#include "AnimEventProbe.h"
#include "ActorLab.h"
#include "ConsoleSelectionHook.h"
#include "console/ConsoleBackend.h"
#include "AttackSelectProbe.h"
#include "CameraUpdateHook.h"
#include "DevToolsService.h"
#include "DevToolsSettings.h"
#include "DialogueCameraTrace.h"
#include "FilmCamera.h"
#include "HotkeyHandler.h"
#include "Hotkeys.h"
#include "ObjectPlacement.h"
#include "ui/DevToolsUI.h"
#include "ui/ConsoleUI.h"
#include "ui/QuickSettings.h"

#include "fusionframework/Log.h"
#include "fusionui/FusionUI.h"
#include "fusionframework/Require.h"
#include "fusionframework/Translations.h"
#include "ui/UiText.h"
#include "fusionui/PauseMenu.h"
#include "fusionui/fo4/MenuRefs.h"
#include "WeaponGraphProbe.h"

// <Windows.h> (via console/CommandPresets.h) defines ERROR, which breaks REX::ERROR.
#undef ERROR

namespace {
    // Quitting to the title menu sends no F4SE message.
    class TitleWatch final : public RE::BSTEventSink<RE::MenuOpenCloseEvent> {
    public:
        RE::BSEventNotifyControl ProcessEvent(const RE::MenuOpenCloseEvent& a_event, RE::BSTEventSource<RE::MenuOpenCloseEvent>*) override
        {
            if (a_event.opening && a_event.menuName == RE::MainMenu::MENU_NAME) fusiontools::ui::SetGameLoaded(false);
            // The camera does not update while the game is paused, and Fusion Map's live map draws with it then.
            if (const auto* ui = RE::UI::GetSingleton(); a_event.opening && a_event.menuName != RE::Console::MENU_NAME && ui && ui->GameIsPaused())
                fusiontools::FilmCamera::Release();
            return RE::BSEventNotifyControl::kContinue;
        }
    } titleWatch;

    // Set when FusionFramework.dll is missing or too old: nothing else is registered.
    std::string missingDlls;

    void MessageHandler(F4SE::MessagingInterface::Message* a_message)
    {
        if (!a_message) return;
        // MOD SETTINGS opens from the title menu, which runs ~20 s before kGameDataReady.
        if (a_message->type == F4SE::MessagingInterface::kPostLoad) fusiontools::ui::RegisterSettingsPanel();
        if (a_message->type == F4SE::MessagingInterface::kGameDataReady) {
            fusionframework::translations::Load("FusionTools");
            fusiontools::DevToolsService::Get().Install();
            fusiontools::ConsoleSelectionHook::Install();
            const auto& settings = fusiontools::DevToolsSettings::Get();
            if (settings.PumpShotgunRangeProbe()) {
                REX::INFO("PumpRangeProbe armed: normalize equipped Mole Miner pump instances after attachments; base weapon unchanged");
            }
            if (settings.LogAnimationEvents() || settings.LogAttackData() ||
                settings.LogLocomotion()) {
                fusiontools::AnimEventProbe::Install();
            }
            if (settings.LogAttackData()) {
                fusiontools::AttackSelectProbe::Install();
            }
            // After AttackSelectProbe: it creates the shared trampoline unconditionally, and a second create frees the block its
            // hooks jump through.
            if (settings.LogWeaponGraphs()) {
                fusiontools::WeaponGraphProbe::Install();
            }
            if (settings.LogDialogueCamera()) {
                fusiontools::DialogueCameraTrace::Install();
            }
            fusiontools::CameraUpdateHook::Install();
            fusiontools::ui::DevToolsUI::Get().Register();
            fusionui::pause::AddEntry({.id = "fusiontools.devtools", .label = fusiontools::i18n::Text("DEV TOOLS"), .activate = [] {
                auto& workbench = fusiontools::ui::DevToolsUI::Get();
                // Open is deferred off the main thread, so IsOpen stays false until it lands; its result says it was accepted.
                const bool opening = workbench.IsOpen() || fusionui::Open(workbench);
                // Hide a pause menu left underneath, as MOD SETTINGS does: the window brings its own cursor and pause.
                if (opening && fusionui::fo4::menurefs::IsOpen<RE::PauseMenu>())
                    if (auto* queue = RE::UIMessageQueue::GetSingleton())
                        queue->AddMessage(RE::PauseMenu::MENU_NAME, RE::UI_MESSAGE_TYPE::kHide);
            }});
            fusiontools::ui::ConsoleUI::Get().Register();
            fusiontools::ui::ConsoleHighlightUI::Get().Register();
            fusiontools::HotkeyHandler::Register();
            fusiontools::placement::Install();
            if (auto* ui = RE::UI::GetSingleton()) ui->GetEventSource<RE::MenuOpenCloseEvent>()->RegisterSink(&titleWatch);
        }
        if (a_message->type == F4SE::MessagingInterface::kPreLoadGame) {
            fusiontools::ui::SetGameLoaded(false);
            fusiontools::ActorLab::Reset();
            fusiontools::DevToolsService::Get().BeginSaveLoad();
            fusiontools::console::Backend::Get().BeginLoad();
        }
        if (a_message->type == F4SE::MessagingInterface::kPostLoadGame) {
            // F4SE passes the success bool in data itself, not a pointer to a bool.
            fusiontools::DevToolsService::Get().FinishSaveLoad(a_message->data != nullptr);
            fusiontools::ui::SetGameLoaded(a_message->data != nullptr);
            fusiontools::console::Backend::Get().FinishLoad();
        }
        if (a_message->type == F4SE::MessagingInterface::kNewGame) {
            auto& service = fusiontools::DevToolsService::Get();
            service.BeginSaveLoad();
            service.FinishSaveLoad(false);
            fusiontools::ui::SetGameLoaded(true);
            fusiontools::console::Backend::Get().BeginLoad();
            fusiontools::console::Backend::Get().FinishLoad();
        }
        if (a_message->type == F4SE::MessagingInterface::kPreLoadGame ||
            a_message->type == F4SE::MessagingInterface::kPreSaveGame) fusiontools::placement::Cancel();
        if (a_message->type == F4SE::MessagingInterface::kPostLoadGame ||
            a_message->type == F4SE::MessagingInterface::kNewGame) {
            fusiontools::placement::Cancel();
            fusiontools::ActorLab::Reset();
            // Persistent references differ per save; the catalog index is rebuilt on next use.
            fusiontools::DevToolsService::Get().InvalidateCatalogIndex();
        }
    }

    // F4SE keeps one all-senders listener per plugin; other Fusion windows' launchers open Dev Tools through it.
    void PluginMessageHandler(F4SE::MessagingInterface::Message* a_message)
    {
        if (!a_message || a_message->type != fusionui::kOpenWindowMessage) return;
        auto& ui = fusiontools::ui::DevToolsUI::Get();
        if (!ui.IsOpen()) fusionui::Open(ui);
    }
}

extern "C" __declspec(dllexport) bool F4SEAPI F4SEPlugin_Query(
    const F4SE::QueryInterface* a_f4se,
    F4SE::PluginInfo* a_info)
{
    if (!a_f4se || !a_info || a_f4se->RuntimeVersion() != F4SE::RUNTIME_1_10_163) {
        return false;
    }
    a_info->infoVersion = F4SE::PluginInfo::kVersion;
    a_info->name = "FusionTools";
    a_info->version = 2;
    return true;
}

extern "C" __declspec(dllexport) bool F4SEAPI F4SEPlugin_Load(const F4SE::LoadInterface* a_f4se)
{
    F4SE::Init(a_f4se, {.log = false});
    fusionframework::log::Init("FusionTools", spdlog::level::debug);

    auto* messaging = F4SE::GetMessagingInterface();
    missingDlls = fusionframework::require::Check("Fusion Tools", {fusionframework::require::kFramework});
    if (!missingDlls.empty()) {
        return true;
    }
    fusiontools::DevToolsSettings::MoveHotkeys();
    fusiontools::i18n::textSource = [](std::string_view english) { return fusionframework::translations::Text(english); };
    if (!messaging || !messaging->RegisterListener(MessageHandler)) {
        REX::ERROR("FusionTools failed to register the F4SE message listener");
        return false;
    }
    if (!messaging->RegisterListener(PluginMessageHandler, std::string_view{})) {
        REX::WARN("FusionTools: plugin message listener failed; other Fusion windows cannot open Dev Tools");
    }

    REX::INFO("FusionTools loaded for runtime {}", a_f4se->RuntimeVersion());
    return true;
}

// B21_F4FX calls this when its End key belongs to DevTools' Engine Lab.
extern "C" __declspec(dllexport) void FusionTools_ToggleEngineLab()
{
    if (!missingDlls.empty() || fusiontools::hotkeys::Current(fusiontools::hotkeys::kEngineLab).first != VK_END) return;
    auto& workbench = fusiontools::ui::DevToolsUI::Get();
    if (workbench.IsOpen()) workbench.Close();
    else workbench.OpenAt(fusiontools::ui::Page::Streaming);
}
