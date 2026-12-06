#pragma once

#include "fusionui/modern/Widgets.h"
#include "ui/Theme.h"
#include "ui/UiState.h"
#include "SearchQuery.h"

#include <algorithm>
#include <cctype>

namespace fusiontools::ui {
    namespace w {
        using namespace ::fusionui::modern::w;

        inline bool Matches(const nlohmann::json& value, std::string_view query) {
            if (query.find_first_not_of(" \t\r\n") == std::string_view::npos) return true;
            const auto text = value.dump(-1, ' ', false, nlohmann::json::error_handler_t::replace);
            const auto lower = [](char c) { return static_cast<char>(std::tolower(static_cast<unsigned char>(c))); };
            return MatchesSearchTerms(query, [&](std::string_view term) {
                return std::search(text.begin(), text.end(), term.begin(), term.end(),
                    [&](char a, char b) { return lower(a) == lower(b); }) != text.end();
            });
        }
    }
}
