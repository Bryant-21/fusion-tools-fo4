#pragma once

namespace fusiontools {
    struct PluginEditorIDOwner {
        std::uint32_t prefix{0};
        std::uint32_t objectMask{0};
    };

    struct PluginEditorIDSource {
        std::string filename;
        std::filesystem::path path;
        std::vector<PluginEditorIDOwner> owners;
    };

    struct PluginEditorIDReadResult {
        std::unordered_map<std::uint32_t, std::string> editorIDs;
        std::size_t compressedRecords{0};
        std::size_t skippedRecords{0};
        std::string error;
    };

    [[nodiscard]] PluginEditorIDReadResult ReadPluginEditorIDs(
        const PluginEditorIDSource& a_source,
        std::stop_token a_stop = {});
}
