#include "pch.h"

#include "ObjectPlacement.h"
#include "ObjectPlacementRules.h"
#include "DevToolsService.h"
#include "GameText.h"
#include "Hotkeys.h"
#include "ui/Model.h"
#include "ui/ObjectPlacementUI.h"
#include "ui/UiText.h"
#include "fusionui/Tasks.h"
#include "fusionframework/InputHandlers.h"

#include <Windows.h>
#include <cmath>
#include <numbers>

namespace fusiontools::placement {
    namespace {
        std::atomic<bool> active{false}, tickQueued{false};
        std::atomic<bool> opened{false};
        bool installed = false, valid = false;
        std::uint32_t pendingFormID = 0;
        RE::TESObjectCELL* cellAtOpen = nullptr;
        RE::ObjectRefHandle preview;
        RE::NiAVObject* detachedRoot = nullptr;
        RE::BSTSmartPointer<RE::BSInputEnableLayer> wheelLock;
        PlacementControls controls;
        float rotateLeft = 0, rotateRight = 0;
        float lower = 0, raise = 0, heightMode = 0;
        RE::NiPoint3 position{}, angles{};
        nlohmann::json report;
        auto lastTick = std::chrono::steady_clock::now(), requestedAt = lastTick;

        // A keyboard key's hold, read directly: the engine's button code for Ctrl and Alt does not match kLControl/kLAlt
        // on every runtime.
        float KeyHeld(const hotkeys::Hotkey& hotkey) {
            const int key = hotkeys::Current(hotkey).first;
            return key > 0 && key < 256 && (GetAsyncKeyState(key) & 0x8000) ? 1.0F : 0.0F;
        }

        void Publish() {
            report["active"] = active.load();
            report["valid"] = valid;
            report["distance"] = controls.distance;
            report["height"] = controls.height;
            report["snapToGround"] = controls.snapToGround;
            report["yawDegrees"] = controls.yawDegrees;
            report["position"] = {position.x, position.y, position.z};
            ui::Model::Get().Set(ui::Channel::Placement, report);
            auto& hud = ui::ObjectPlacementUI::Get();
            if (active.load() && !fusionui::IsOpen(hud)) fusionui::Open(hud);
            if (!active.load() && fusionui::IsOpen(hud)) fusionui::Close(hud);
        }

        void Finish(std::string message, bool success) {
            active.store(false);
            pendingFormID = 0;
            if (const auto ref = preview.get(); ref) {
                ref->Disable();
                ref->MarkAsDeleted();
            }
            preview.reset();
            detachedRoot = nullptr;
            wheelLock.reset();
            if (opened) {
                if (auto* map = RE::ControlMap::GetSingleton()) map->PopInputContext(RE::UserEvents::INPUT_CONTEXT_ID::kWorkshop);
            }
            opened = false;
            valid = false;
            report["message"] = std::move(message);
            report["success"] = success;
            Publish();
            ui::Model::Get().AddResult(report);
            DevToolsService::Get().RecordAction(report);
        }

        bool Blocked() {
            auto* menus = RE::UI::GetSingleton();
            auto* main = RE::Main::GetSingleton();
            return (menus && (menus->menuMode > 0 || menus->itemMenuMode.load_unchecked() > 0)) || (main && main->freezeTime);
        }

        std::string Binding(std::initializer_list<std::string_view> events, std::string_view fallback) {
            auto* map = RE::ControlMap::GetSingleton();
            auto* devices = RE::BSInputDeviceManager::GetSingleton();
            if (!map || !devices) return std::string(fallback);
            for (const auto event : events) {
                for (const auto deviceID : {RE::INPUT_DEVICE::kKeyboard, RE::INPUT_DEVICE::kMouse, RE::INPUT_DEVICE::kGamepad}) {
                    if (map->ignoreKeyboardMouse != (deviceID == RE::INPUT_DEVICE::kGamepad)) continue;
                    const auto key = map->GetMappedKey(event, deviceID, RE::UserEvents::INPUT_CONTEXT_ID::kWorkshop);
                    auto* device = devices->devices[std::to_underlying(deviceID)];
                    if (!device || key == RE::ControlMap::kInvalid || key == UINT32_MAX) continue;
                    const auto button = device->deviceButtons.find(key);
                    if (button != device->deviceButtons.end() && button->second && !button->second->name.empty())
                        return std::string(button->second->name.c_str());
                }
            }
            return std::string(fallback);
        }

        RE::ObjectRefHandle Create(bool isPreview) {
            auto* base = RE::TESForm::GetFormByID<RE::TESBoundObject>(pendingFormID);
            auto* player = RE::PlayerCharacter::GetSingleton();
            auto* data = RE::TESDataHandler::GetSingleton();
            if (!base || !player || !player->parentCell || !data) return {};
            RE::NEW_REFR_DATA location;
            location.object = base;
            location.location = position;
            location.direction = angles;
            location.initializeScripts = !isPreview;
            location.forcePersist = !isPreview;
            if (player->parentCell->IsInterior()) location.interior = player->parentCell;
            else location.world = player->parentCell->worldSpace;
            return data->CreateReferenceAtLocation(location);
        }

        void Tick();

        std::optional<float> PickHeight(RE::TESObjectCELL* cell, const RE::NiPoint3& start, const RE::NiPoint3& end) {
            RE::bhkPickData pick;
            pick.SetStartEnd(start, end);
            pick.allowFailedPicks = false;
            pick.customCollideLayers = (1ULL << std::to_underlying(RE::COL_LAYER::kStatic)) |
                (1ULL << std::to_underlying(RE::COL_LAYER::kAnimStatic)) |
                (1ULL << std::to_underlying(RE::COL_LAYER::kTerrain)) |
                (1ULL << std::to_underlying(RE::COL_LAYER::kGround));
            (void)cell->Pick(pick);
            const auto fraction = HitFraction(pick.result.fraction.val(), pick.castQuery.m_ray.m_direction.w);
            if (pick.pickFailed || !pick.result.hitResult.val() || !fraction) return std::nullopt;
            return start.z + (end.z - start.z) * *fraction;
        }

        void Confirm() {
            Tick();
            if (!active.load() || !opened || !valid) return;
            const auto placed = Create(false).get();
            if (!placed) {
                report["message"] = i18n::Text("Could not create the placed reference. Choose another position or cancel.");
                Publish();
                return;
            }
            report["referenceID"] = std::format("{:08X}", placed->GetFormID());
            const auto name = report.value("name", "object");
            Finish(i18n::Format("Placed {} · {}", name, report["referenceID"].get<std::string>()), true);
        }

        void Tick() {
            if (!active.load()) return;
            if (Blocked()) {
                if (opened || std::chrono::steady_clock::now() - requestedAt > std::chrono::seconds(5))
                    Finish(i18n::Text("Object placement cancelled because a menu is open"), false);
                return;
            }
            auto* player = RE::PlayerCharacter::GetSingleton();
            auto* base = RE::TESForm::GetFormByID<RE::TESBoundObject>(pendingFormID);
            if (!player || !base || !player->parentCell || player->parentCell != cellAtOpen) {
                Finish(i18n::Text("Object placement cancelled because the loaded cell changed"), false);
                return;
            }
            if (!opened) {
                auto* map = RE::ControlMap::GetSingleton();
                auto* manager = RE::BSInputEnableManager::GetSingleton();
                if (!map || !manager) { Finish(i18n::Text("Placement controls are unavailable"), false); return; }
                manager->AllocateNewLayer(wheelLock, "FusionToolsPlacement");
                if (!wheelLock) { Finish(i18n::Text("Could not acquire placement controls"), false); return; }
                map->PushInputContext(RE::UserEvents::INPUT_CONTEXT_ID::kWorkshop);
                manager->EnableUserEvent(wheelLock->layerID, RE::UserEvents::USER_EVENT_FLAG::kWheelZoom, false, RE::UserEvents::SENDER_ID::kMenu);
                // Ctrl lowers the object; without this PlayerControls also reads it as Sneak.
                manager->EnableUserEvent(wheelLock->layerID, RE::UserEvents::USER_EVENT_FLAG::kSneaking, false, RE::UserEvents::SENDER_ID::kMenu);
                report["bindings"] = {{"place", Binding({"Accept", "Activate"}, "Activate / Accept")},
                    {"cancel", Binding({"Cancel", "UIMenuCancel", "CloseMenu"}, "Cancel")},
                    {"rotate", Binding({"LTrigger"}, "Aim") + " / " + Binding({"RTrigger"}, "Attack")},
                    {"distance", Binding({"ZoomIn"}, "Zoom in") + " / " + Binding({"ZoomOut"}, "Zoom out")}};
                opened = true;
            }
            const auto now = std::chrono::steady_clock::now();
            const auto elapsed = std::chrono::duration<float>(now - lastTick).count();
            controls.Rotate(rotateLeft, rotateRight, elapsed);
            controls.Elevate(std::max(lower, KeyHeld(hotkeys::kPlaceLower)), std::max(raise, KeyHeld(hotkeys::kPlaceRaise)), elapsed);
            lastTick = now;
            const auto origin = player->GetPosition();
            const float facing = player->data.angle.z;
            position = {origin.x + std::sin(facing) * controls.distance, origin.y + std::cos(facing) * controls.distance, origin.z};
            angles = {0, 0, facing + controls.yawDegrees * std::numbers::pi_v<float> / 180};
            if (!preview) {
                preview = Create(true);
                if (!preview) { Finish(i18n::Text("Could not create the object preview"), false); return; }
            }
            const auto ref = preview.get();
            if (!ref || ref->IsDeleted()) { Finish(i18n::Text("The object preview was lost"), false); return; }
            auto* root = ref->Get3D();
            if (root && root != detachedRoot) {
                // Remove preview physics before picking so the object cannot become its own ground.
                ref->DetachHavok(root);
                detachedRoot = root;
            }
            valid = false;
            auto* cell = player->parentCell;
            if (cell->IsAttached() && cell->GetbhkWorld()) {
                if (!controls.snapToGround) {
                    position.z = origin.z - base->boundData.boundMin.z + controls.height;
                    valid = true;
                } else {
                    // Start below the player's ceiling so indoor picks cannot land on the roof above.
                    const auto ceiling = PickHeight(cell, {origin.x, origin.y, origin.z + 64},
                        {origin.x, origin.y, origin.z + 256});
                    const float top = GroundCastTop(origin.z, ceiling);
                    const auto ground = PickHeight(cell, {position.x, position.y, top},
                        {position.x, position.y, origin.z - 2048});
                    if (ground) {
                        position.z = *ground - base->boundData.boundMin.z + controls.height;
                        valid = true;
                    }
                }
            }
            ref->SetLocationOnReference(position);
            ref->SetAngleOnReference(angles);
            if (root) {
                // Reference setters update saved transforms; the loaded preview needs its own update.
                root->local.translate = position;
                root->local.rotate.FromEulerAnglesXYZ(angles);
                RE::NiUpdateData update;
                update.time = std::chrono::duration<float>(now - requestedAt).count();
                root->Update(update);
            }
            report["message"] = valid ? i18n::Text("Ready to place") : i18n::Text("No loaded ground here · Move or change distance");
            Publish();
        }

        void StartTicker() {
            static std::jthread ticker{[](std::stop_token stop) {
                while (!stop.stop_requested()) {
                    std::this_thread::sleep_for(std::chrono::milliseconds(16));
                    if (active.load()) {
                        if (auto* tasks = F4SE::GetTaskInterface(); tasks && !tickQueued.exchange(true)) {
                            tasks->AddTask([] { tickQueued.store(false); Tick(); });
                        }
                    }
                }
            }};
        }

        class PlacementInput final : public RE::BSInputEventUser {
        public:
            bool ShouldHandleEvent(const RE::InputEvent* event) override {
                return active.load() && opened && event && event->eventType == RE::INPUT_EVENT_TYPE::kButton;
            }
            void OnButtonEvent(const RE::ButtonEvent* button) override {
                if (!button || !active.load() || !opened) return;
                const auto id = static_cast<int>(button->idCode);
                const int code = button->device == RE::INPUT_DEVICE::kGamepad ? fusionui::keys::FromGamepadMask(static_cast<unsigned int>(id)) :
                    button->device == RE::INPUT_DEVICE::kKeyboard ? id : button->device == RE::INPUT_DEVICE::kMouse ? 256 + id : 0;
                // A controller chord's first button must be held for the press; a release always matches, so a hold ends.
                const int held = button->QPressed() ? fusionui::keys::HeldPadButton(fusionui::keys::HeldModifiers()) : -1;
                const auto is = [code, held](const hotkeys::Hotkey& hotkey) {
                    const auto [key, modifiers] = hotkeys::Current(hotkey);
                    const int first = fusionui::keys::HeldPadButton(modifiers);
                    return code && key == code && (!first || held < 0 || held == first);
                };
                const bool lowering = is(hotkeys::kPlaceLower) || is(hotkeys::kPlaceLowerPad);
                const bool raising = is(hotkeys::kPlaceRaise) || is(hotkeys::kPlaceRaisePad);
                const bool toggleSnap = is(hotkeys::kPlaceSnap) || is(hotkeys::kPlaceSnapPad);
                const bool heightHeld = is(hotkeys::kPlaceHeight) || is(hotkeys::kPlaceHeightPad);
                if (lowering || raising || toggleSnap || heightHeld) {
                    const auto value = button->QAnalogValue();
                    const auto justPressed = button->QJustPressed();
                    // The height key only modifies the wheel; the game keeps it.
                    if (lowering || raising || toggleSnap) const_cast<RE::ButtonEvent*>(button)->disabled = true;
                    fusionui::QueueGameTask([lowering, raising, toggleSnap, heightHeld, value, justPressed] {
                        if (!active.load() || !opened.load()) return;
                        if (lowering) lower = value;
                        if (raising) raise = value;
                        if (heightHeld) heightMode = value;
                        if (toggleSnap && justPressed) controls.snapToGround = !controls.snapToGround;
                    });
                    if (lowering || raising || toggleSnap) return;
                }
                const auto event = button->QRawUserEvent();
                if (event != "LTrigger" && event != "RTrigger" && event != "Accept" && event != "Activate" &&
                    event != "Cancel" && event != "UIMenuCancel" && event != "CloseMenu" && event != "ZoomIn" && event != "ZoomOut") return;
                const auto value = button->QAnalogValue();
                const auto justPressed = button->QJustPressed(), pressed = button->QPressed();
                const_cast<RE::ButtonEvent*>(button)->disabled = true;
                fusionui::QueueGameTask([event, value, justPressed, pressed] {
                    if (!active.load() || !opened.load()) return;
                    if (event == "LTrigger" || event == "RTrigger")
                        (event == "LTrigger" ? rotateLeft : rotateRight) = value;
                    else if (event == "Accept" || event == "Activate") { if (justPressed) Confirm(); }
                    else if (event == "Cancel" || event == "UIMenuCancel" || event == "CloseMenu") { if (justPressed) Cancel(); }
                    else if (pressed) controls.Wheel(event == "ZoomIn", heightMode > 0 || KeyHeld(hotkeys::kPlaceHeight));
                });
            }
        };
    }

    void Install() {
        if (installed) return;
        auto* menus = RE::MenuControls::GetSingleton();
        if (!menus) return;
        static PlacementInput input;
        fusionframework::input::Register(&input);
        installed = true;
        ui::ObjectPlacementUI::Get().Register();
    }

    nlohmann::json Begin(std::uint32_t formID) {
        auto* form = RE::TESForm::GetFormByID(formID);
        auto* base = form ? form->As<RE::TESBoundObject>() : nullptr;
        auto* player = RE::PlayerCharacter::GetSingleton();
        if (!installed || !player || !player->parentCell || !base || !IsObjectType(form->GetFormTypeString()))
            return {{"action", "beginObjectPlacement"}, {"success", false}, {"message", i18n::Text("A loaded player and a placeable world object are required")}};
        Cancel();
        pendingFormID = formID;
        cellAtOpen = player->parentCell;
        controls = {};
        rotateLeft = rotateRight = 0;
        lower = raise = heightMode = 0;
        valid = opened = false;
        position = player->GetPosition();
        angles = {};
        requestedAt = lastTick = std::chrono::steady_clock::now();
        auto name = Utf8(RE::TESFullName::GetFullName(*form));
        if (name.empty()) name = DevToolsService::LookupEditorID(form);
        if (name.empty()) name = std::format("{:08X}", formID);
        report = {{"action", "beginObjectPlacement"}, {"success", true}, {"formID", std::format("{:08X}", formID)},
            {"name", name}, {"type", form->GetFormTypeString()}, {"message", i18n::Text("Starting object placement…")}};
        active.store(true);
        Publish();
        StartTicker();
        return report;
    }

    void Cancel() {
        if (active.load()) Finish(i18n::Text("Object placement cancelled"), false);
    }
}
