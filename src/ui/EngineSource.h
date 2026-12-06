#pragma once

#include <nlohmann/json.hpp>

namespace fusiontools::ui::engine {
    nlohmann::json CellSnapshot(bool scanReferences);
    nlohmann::json LoadingEvents();
    bool F4FXLoaded();
}
