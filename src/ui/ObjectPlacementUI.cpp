#include "ui/ObjectPlacementUI.h"
#include "Hotkeys.h"

#include "ui/Pages.h"
#include "ui/UiText.h"
#include "fusionui/Common.h"
#include "fusionui/Paths.h"

#include <format>

namespace fusiontools::ui {
    ObjectPlacementUI& ObjectPlacementUI::Get() {
        static ObjectPlacementUI instance;
        return instance;
    }

    void ObjectPlacementUI::Register() { fusionui::Register(*this, {"FusionToolsPlacement", false, false, false}); }
    void ObjectPlacementUI::OnContextCreated(const fusionui::FrameContext&) { theme::LoadFonts(fusionui::AssetDir() / "fonts"); }

    void ObjectPlacementUI::Draw(const fusionui::FrameContext& frame) {
        const auto snapshot = Model::Get().Get(Channel::Placement);
        const auto& report = pages::Or(snapshot);
        if (!w::Bool(report, "active")) return;
        theme::Apply(fusionui::common::UiScale());
        ImGui::PushFont(theme::CurrentFonts().body, theme::Px(theme::BodySize));
        ImGui::SetNextWindowPos({theme::Px(24), frame.height - theme::Px(24)}, ImGuiCond_Always, {0, 1});
        ImGui::SetNextWindowSizeConstraints({theme::Px(540), 0}, {frame.width - theme::Px(48), frame.height - theme::Px(48)});
        ImGui::SetNextWindowBgAlpha(0.9F);
        constexpr auto flags = ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoInputs | ImGuiWindowFlags_AlwaysAutoResize |
                               ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoFocusOnAppearing | ImGuiWindowFlags_NoNav;
        if (ImGui::Begin("##objectPlacement", nullptr, flags)) {
            w::Title(i18n::Format("Place {}", w::Str(report, "name", i18n::Text("object"))));
            w::Wrapped(w::Str(report, "message"), w::Bool(report, "valid") ? theme::Accent : theme::Muted);
            w::Muted(i18n::Format("Distance {:.0f} · Height offset {:.0f} · Rotation {:.0f}°", w::Num(report, "distance"),
                w::Num(report, "height"), w::Num(report, "yawDegrees")));
            w::Muted(w::Bool(report, "snapToGround", true) ? i18n::Text("Ground snapping: ON") : i18n::Text("Ground snapping: OFF · Height relative to player"));
            const auto& bindings = w::Obj(report, "bindings");
            w::Wrapped(w::Str(bindings, "place", "Activate / Accept") + "  " + i18n::Text("Place") + "    ·    " + w::Str(bindings, "cancel", "Cancel") + "  " + i18n::Text("Cancel"));
            w::Wrapped(w::Str(bindings, "rotate", "Aim / Attack") + "  " + i18n::Text("Rotate") + "    ·    " + w::Str(bindings, "distance", "Zoom in / out") + "  " + i18n::Text("Distance"));
            using namespace hotkeys;
            w::Muted(i18n::Format("Move / look to position · {}: raise · {}: lower", Names({kPlaceRaise, kPlaceRaisePad}),
                Names({kPlaceLower, kPlaceLowerPad})));
            w::Muted(i18n::Format("{}: toggle ground snapping · {} + wheel: height", Names({kPlaceSnap, kPlaceSnapPad}),
                Names({kPlaceHeight, kPlaceHeightPad})));
        }
        ImGui::End();
        ImGui::PopFont();
    }
}
