#include "GameText.h"

#include <Windows.h>

namespace fusiontools {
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
        const auto utf8Size = WideCharToMultiByte(CP_UTF8, 0, wide.data(), wideSize, nullptr, 0, nullptr, nullptr);
        std::string utf8(static_cast<std::size_t>(utf8Size), '\0');
        WideCharToMultiByte(CP_UTF8, 0, wide.data(), wideSize, utf8.data(), utf8Size, nullptr, nullptr);
        return utf8;
    }
}
