#pragma once

#include "ui/UiState.h"

#include <nlohmann/json.hpp>

#include <string>

namespace fusiontools::ui::req {
    // "" when the page shows no catalog.
    std::string CatalogKind(const UiState& s);
    std::string TableName(const UiState& s);
    std::string RequestPlugin(const UiState& s);

    nlohmann::json CatalogRequest(UiState& s, const nlohmann::json& settings, int page);
    nlohmann::json VariablesRequest(UiState& s, int page);

    // page < 0 keeps the table's current page.
    void Catalog(UiState& s, int page = -1);
    void Variables(UiState& s, int page = -1);
    void Enter(UiState& s);
    std::string Query(const UiState& s);
}
