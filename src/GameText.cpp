#include "GameText.h"

#include <Windows.h>

namespace fusiontools {
    namespace {
        // Without WC_ERR_INVALID_CHARS a lone surrogate becomes U+FFFD instead of failing.
        std::string Narrow(UINT a_codePage, std::wstring_view a_wide)
        {
            const auto size = static_cast<int>(a_wide.size());
            const auto narrowSize = size == 0 ? 0 : WideCharToMultiByte(a_codePage, 0, a_wide.data(), size, nullptr, 0, nullptr, nullptr);
            std::string narrow(static_cast<std::size_t>(narrowSize > 0 ? narrowSize : 0), '\0');
            if (narrowSize > 0) WideCharToMultiByte(a_codePage, 0, a_wide.data(), size, narrow.data(), narrowSize, nullptr, nullptr);
            return narrow;
        }
    }

    std::string Utf8(std::string_view a_text)
    {
        const auto size = static_cast<int>(a_text.size());
        if (size == 0 || MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, a_text.data(), size, nullptr, 0) > 0) {
            return std::string(a_text);
        }
        UINT codePage = CP_ACP;
        auto wideSize = MultiByteToWideChar(codePage, MB_ERR_INVALID_CHARS, a_text.data(), size, nullptr, 0);
        if (wideSize <= 0) {
            codePage = 1252;
            wideSize = MultiByteToWideChar(codePage, 0, a_text.data(), size, nullptr, 0);
        }
        std::wstring wide(static_cast<std::size_t>(wideSize), L'\0');
        MultiByteToWideChar(codePage, 0, a_text.data(), size, wide.data(), wideSize);
        return Narrow(CP_UTF8, wide);
    }

    std::string PathText(const std::filesystem::path& a_path)
    {
        return Narrow(CP_UTF8, a_path.native());
    }

    std::string AnsiText(std::string_view a_utf8)
    {
        const auto size = static_cast<int>(a_utf8.size());
        const auto wideSize = size == 0 ? 0 : MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, a_utf8.data(), size, nullptr, 0);
        if (wideSize <= 0) {
            return std::string(a_utf8);
        }
        std::wstring wide(static_cast<std::size_t>(wideSize), L'\0');
        MultiByteToWideChar(CP_UTF8, 0, a_utf8.data(), size, wide.data(), wideSize);
        return Narrow(CP_ACP, wide);
    }
}
