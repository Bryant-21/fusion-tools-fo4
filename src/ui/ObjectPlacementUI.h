#pragma once

#include "fusionui/FusionUI.h"

namespace fusiontools::ui {
    class ObjectPlacementUI final : public fusionui::Client {
    public:
        static ObjectPlacementUI& Get();
        void Register();
        void OnContextCreated(const fusionui::FrameContext&) override;
        void Draw(const fusionui::FrameContext& frame) override;
    };
}
