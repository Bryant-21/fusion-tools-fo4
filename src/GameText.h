#pragma once

#include <filesystem>
#include <string>
#include <string_view>

namespace fusiontools {
    // Plugin strings (FULL names, EditorIDs, notes) are in their author's code page, not UTF-8, and a strict
    // nlohmann dump() throws on them. Valid UTF-8 passes through; anything else is decoded as the active code
    // page, then cp1252. Keep raw text for anything handed back to the engine (resource paths, plugin names).
    std::string Utf8(std::string_view a_text);

    inline std::string SafeText(const char* a_text) { return a_text ? Utf8(a_text) : std::string{}; }

    // path::string() throws on a character outside the ANSI code page (a Cyrillic or CJK Documents folder).
    std::string PathText(const std::filesystem::path& a_path);

    // Utf8() reversed, for text stored as UTF-8 that the engine must match byte for byte (plugin names).
    std::string AnsiText(std::string_view a_utf8);
}
