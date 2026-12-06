#include "PluginEditorIDReader.h"

#include <zlib.h>

#include <array>
#include <cstring>
#include <span>

namespace fusiontools {
    namespace {
        constexpr std::uint32_t kCompressedRecordFlag = 0x00040000;
        constexpr std::size_t kMaxRecordBytes = 64 * 1024 * 1024;

#pragma pack(push, 1)
        struct RecordHeader {
            std::array<char, 4> signature;
            std::uint32_t dataSize;
            std::uint32_t flags;
            std::uint32_t formID;
            std::uint32_t versionControl;
            std::uint16_t formVersion;
            std::uint16_t version2;
        };

        struct SubrecordHeader {
            std::array<char, 4> signature;
            std::uint16_t dataSize;
        };
#pragma pack(pop)

        static_assert(sizeof(RecordHeader) == 24);
        static_assert(sizeof(SubrecordHeader) == 6);

        bool IsSignature(const std::array<char, 4>& a_signature, const char* a_expected)
        {
            return std::memcmp(a_signature.data(), a_expected, a_signature.size()) == 0;
        }

        std::optional<std::uint32_t> RuntimeFormID(
            const PluginEditorIDSource& a_source,
            std::uint32_t a_rawFormID)
        {
            const auto sourceIndex = a_rawFormID >> 24;
            if (sourceIndex >= a_source.owners.size()) {
                return std::nullopt;
            }

            const auto& owner = a_source.owners[sourceIndex];
            if (owner.objectMask == 0) {
                return std::nullopt;
            }
            return owner.prefix | (a_rawFormID & owner.objectMask);
        }

        std::optional<std::vector<std::byte>> ExpandRecord(std::span<const std::byte> a_payload)
        {
            if (a_payload.size() < sizeof(std::uint32_t)) {
                return std::nullopt;
            }

            std::uint32_t expandedSize = 0;
            std::memcpy(&expandedSize, a_payload.data(), sizeof(expandedSize));
            if (expandedSize == 0 || expandedSize > kMaxRecordBytes) {
                return std::nullopt;
            }

            std::vector<std::byte> expanded(expandedSize);
            auto actualSize = static_cast<uLongf>(expanded.size());
            const auto compressed = a_payload.subspan(sizeof(expandedSize));
            const auto result = uncompress(
                reinterpret_cast<Bytef*>(expanded.data()),
                &actualSize,
                reinterpret_cast<const Bytef*>(compressed.data()),
                static_cast<uLong>(compressed.size()));
            if (result != Z_OK || actualSize != expandedSize) {
                return std::nullopt;
            }
            return expanded;
        }

        std::string ReadEditorID(std::span<const std::byte> a_payload)
        {
            std::size_t offset = 0;
            std::optional<std::uint32_t> extendedSize;
            while (offset + sizeof(SubrecordHeader) <= a_payload.size()) {
                SubrecordHeader header{};
                std::memcpy(&header, a_payload.data() + offset, sizeof(header));
                offset += sizeof(header);

                if (IsSignature(header.signature, "XXXX")) {
                    if (header.dataSize != sizeof(std::uint32_t) ||
                        offset + header.dataSize > a_payload.size()) {
                        return {};
                    }
                    std::uint32_t size = 0;
                    std::memcpy(&size, a_payload.data() + offset, sizeof(size));
                    extendedSize = size;
                    offset += header.dataSize;
                    continue;
                }

                const auto dataSize = extendedSize.value_or(header.dataSize);
                extendedSize.reset();
                if (offset + dataSize > a_payload.size()) {
                    return {};
                }
                if (IsSignature(header.signature, "EDID")) {
                    const auto* text = reinterpret_cast<const char*>(a_payload.data() + offset);
                    const auto* terminator = static_cast<const char*>(
                        std::memchr(text, '\0', dataSize));
                    const auto length = terminator ?
                        static_cast<std::size_t>(terminator - text) : dataSize;
                    return std::string(text, length);
                }
                offset += dataSize;
            }
            return {};
        }
    }

    PluginEditorIDReadResult ReadPluginEditorIDs(
        const PluginEditorIDSource& a_source,
        std::stop_token a_stop)
    {
        PluginEditorIDReadResult result;
        if (a_source.path.empty()) {
            result.error = "plugin path is empty";
            return result;
        }

        std::error_code fileError;
        const auto fileSize = std::filesystem::file_size(a_source.path, fileError);
        if (fileError) {
            result.error = std::format(
                "cannot stat {}: {}", a_source.path.string(), fileError.message());
            return result;
        }

        std::ifstream stream(a_source.path, std::ios::binary);
        if (!stream) {
            result.error = std::format("cannot open {}", a_source.path.string());
            return result;
        }

        while (stream && !a_stop.stop_requested()) {
            const auto headerOffset = stream.tellg();
            if (headerOffset < 0 ||
                static_cast<std::uint64_t>(headerOffset) + sizeof(RecordHeader) > fileSize) {
                break;
            }

            RecordHeader header{};
            stream.read(reinterpret_cast<char*>(&header), sizeof(header));
            if (!stream) {
                break;
            }
            if (IsSignature(header.signature, "GRUP")) {
                continue;
            }

            const auto payloadOffset = static_cast<std::uint64_t>(headerOffset) + sizeof(header);
            if (payloadOffset + header.dataSize > fileSize) {
                result.error = std::format(
                    "record at 0x{:X} exceeds {}", payloadOffset, a_source.path.string());
                return result;
            }
            if (header.dataSize == 0 || header.dataSize > kMaxRecordBytes) {
                ++result.skippedRecords;
                stream.seekg(header.dataSize, std::ios::cur);
                continue;
            }

            std::vector<std::byte> stored(header.dataSize);
            stream.read(reinterpret_cast<char*>(stored.data()), stored.size());
            if (!stream) {
                result.error = std::format("cannot read record at 0x{:X}", payloadOffset);
                return result;
            }

            std::span<const std::byte> payload{ stored };
            std::optional<std::vector<std::byte>> expanded;
            if ((header.flags & kCompressedRecordFlag) != 0) {
                expanded = ExpandRecord(payload);
                if (!expanded) {
                    ++result.skippedRecords;
                    continue;
                }
                payload = std::span<const std::byte>{ *expanded };
                ++result.compressedRecords;
            }

            auto editorID = ReadEditorID(payload);
            const auto runtimeFormID = RuntimeFormID(a_source, header.formID);
            if (!editorID.empty() && runtimeFormID) {
                result.editorIDs.insert_or_assign(*runtimeFormID, std::move(editorID));
            }
        }
        return result;
    }
}
