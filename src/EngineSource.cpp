#include "pch.h"

#include "ui/EngineSource.h"

#include "DevToolsService.h"

#include <Windows.h>

namespace fusiontools::ui::engine {
    nlohmann::json CellSnapshot(bool a_scanReferences)
    {
        return DevToolsService::Get().BuildCellSnapshot(a_scanReferences);
    }

    nlohmann::json LoadingEvents() { return DevToolsService::Get().BuildLoadingEvents(); }

    bool F4FXLoaded() { return GetModuleHandleW(L"F4FS.dll") != nullptr || GetModuleHandleW(L"B21_F4FX.dll") != nullptr; }
}
