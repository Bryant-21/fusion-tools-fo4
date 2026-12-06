#pragma once

#include <nlohmann/json.hpp>
#include <cstdint>

namespace fusiontools::placement {
    void Install();
    nlohmann::json Begin(std::uint32_t formID);
    void Cancel();
}
