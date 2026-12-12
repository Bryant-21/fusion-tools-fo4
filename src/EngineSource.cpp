#include "pch.h"

#include "ui/EngineSource.h"

#include <Windows.h>

namespace fusiontools::ui::engine {
    bool F4FXLoaded() { return GetModuleHandleW(L"F4FS.dll") != nullptr || GetModuleHandleW(L"B21_F4FX.dll") != nullptr; }
}
