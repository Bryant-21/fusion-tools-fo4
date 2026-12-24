#pragma once

#include <nlohmann/json.hpp>

#include <string>
#include <utility>

namespace fusiontools {
    // The file a record comes from. Filters and saved entries use it as a key, so it never names an override.
    inline std::string PluginName(const RE::TESForm* a_form, const char* a_noFile = "<dynamic>")
    {
        if (!a_form) {
            return "";
        }
        const auto* file = a_form->GetFile(0);
        return file ? std::string(file->GetFilename()) : a_noFile;
    }

    // Adds "lastOverride", the file whose version of the record the game loaded, when that is not a_row's "plugin".
    inline nlohmann::json WithLastOverride(nlohmann::json a_row, const RE::TESForm* a_form)
    {
        const auto* file = a_form ? a_form->GetFile(-1) : nullptr;
        if (file && file->GetFilename() != a_row.at("plugin").get_ref<const std::string&>()) {
            a_row["lastOverride"] = std::string(file->GetFilename());
        }
        return a_row;
    }
}
