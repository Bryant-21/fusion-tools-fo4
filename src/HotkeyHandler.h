#pragma once

#include "pch.h"

namespace fusiontools {
    class HotkeyHandler : public RE::BSInputEventUser {
    public:
        static HotkeyHandler* GetSingleton();
        static void Register();

        bool ShouldHandleEvent(const RE::InputEvent* a_event) override;
        void OnButtonEvent(const RE::ButtonEvent* a_event) override;
    };
}
