#pragma once

#include <algorithm>
#include <cctype>
#include <cstdint>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <vector>

namespace fusiontools::editorids {
    using Map = std::unordered_map<std::uint32_t, std::string>;
    // Points into the map it was built from; empty until built.
    using Index = std::vector<const Map::value_type*>;

    inline char Fold(char a_char) { return static_cast<char>(std::tolower(static_cast<unsigned char>(a_char))); }

    inline int ComparePrefix(std::string_view a_text, std::string_view a_foldedPrefix)
    {
        const auto length = std::min(a_text.size(), a_foldedPrefix.size());
        for (std::size_t i = 0; i < length; ++i) {
            const auto left = static_cast<unsigned char>(Fold(a_text[i])), right = static_cast<unsigned char>(a_foldedPrefix[i]);
            if (left != right) return left < right ? -1 : 1;
        }
        return a_text.size() < a_foldedPrefix.size() ? -1 : 0;
    }

    inline Index BuildIndex(const Map& a_map)
    {
        Index index;
        index.reserve(a_map.size());
        for (const auto& entry : a_map) index.push_back(&entry);
        std::ranges::sort(index, [](const auto* a, const auto* b) {
            return std::ranges::lexicographical_compare(a->second, b->second, {},
                [](char c) { return static_cast<unsigned char>(Fold(c)); }, [](char c) { return static_cast<unsigned char>(Fold(c)); });
        });
        return index;
    }

    inline std::vector<std::pair<std::string, std::uint32_t>> Search(
        const Map& a_map, const Index& a_index, std::string_view a_prefix, std::size_t a_limit)
    {
        std::string prefix(a_prefix);
        std::ranges::transform(prefix, prefix.begin(), Fold);
        Index found;
        if (a_index.empty()) {
            for (const auto& entry : a_map)
                if (ComparePrefix(entry.second, prefix) == 0) found.push_back(&entry);
        } else {
            const auto first = std::ranges::partition_point(a_index, [&](const auto* e) { return ComparePrefix(e->second, prefix) < 0; });
            const auto last = std::partition_point(first, a_index.end(), [&](const auto* e) { return ComparePrefix(e->second, prefix) == 0; });
            found.assign(first, last);
        }
        const auto count = std::min(a_limit, found.size());
        std::ranges::partial_sort(found, found.begin() + static_cast<std::ptrdiff_t>(count), [](const auto* a, const auto* b) {
            if (a->second.size() != b->second.size()) return a->second.size() < b->second.size();
            return a->second != b->second ? a->second < b->second : a->first < b->first;
        });
        std::vector<std::pair<std::string, std::uint32_t>> result;
        for (std::size_t i = 0; i < count; ++i) result.emplace_back(found[i]->second, found[i]->first);
        return result;
    }
}
