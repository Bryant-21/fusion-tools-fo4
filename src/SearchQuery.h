#pragma once

#include <string_view>

namespace fusiontools {
    template <class Contains>
    bool MatchesSearchTerms(std::string_view query, Contains contains) {
        while (true) {
            const auto start = query.find_first_not_of(" \t\r\n");
            if (start == std::string_view::npos) return true;
            query.remove_prefix(start);
            const auto end = query.find_first_of(" \t\r\n");
            if (!contains(query.substr(0, end))) return false;
            if (end == std::string_view::npos) return true;
            query.remove_prefix(end);
        }
    }
}
