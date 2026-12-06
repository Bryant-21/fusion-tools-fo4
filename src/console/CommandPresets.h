#pragma once

#include "console/ConsoleBatch.h"
#include <nlohmann/json.hpp>
#include <Windows.h>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <mutex>

namespace fusiontools::console {
    // Independent of game state: stores exact editor text, never executes it.
    class CommandPresets {
    public:
        explicit CommandPresets(std::filesystem::path path) : path_(std::move(path)) {}
        nlohmann::json Snapshot();
        nlohmann::json Handle(const nlohmann::json& request);
    private:
        using Json = nlohmann::json;
        void Load();
        bool Read(const std::filesystem::path& path, Json& entries, std::string& bytes) const;
        bool Write(const Json& entries, bool recovery = false);
        std::filesystem::path path_;
        std::mutex mutex_;
        Json entries_ = Json::array();
        std::string original_, error_;
        bool loaded_{false}, blocked_{false}, existed_{false};
        bool recoveryAllowed_{false};
    };
}
