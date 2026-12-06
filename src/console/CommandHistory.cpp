#include "console/CommandHistory.h"
#include "console/ConsoleSession.h"
#include <nlohmann/json.hpp>
#include <Windows.h>
#include <fstream>
#include <stdexcept>

namespace fusiontools::console {
    std::vector<std::string> CommandHistory::Load() {
        error_.clear(); writable_ = true;
        try {
            if (!std::filesystem::exists(path_)) return {};
            if (std::filesystem::file_size(path_) > 1024 * 1024) throw std::runtime_error("History file is too large");
            std::ifstream file(path_, std::ios::binary);
            if (!file) throw std::runtime_error("Cannot read history file");
            const auto document = nlohmann::json::parse(file, nullptr, false);
            if (file.bad() || !document.is_object() || document.value("version", nlohmann::json{}) != 1 ||
                !document.contains("commands") || !document["commands"].is_array() || document["commands"].size() > Session::kMaxHistory)
                throw std::runtime_error("Invalid history file");
            std::vector<std::string> commands;
            for (const auto& entry : document["commands"]) {
                if (!entry.is_string()) throw std::runtime_error("Invalid history command");
                auto command = entry.get<std::string>();
                if (command.size() > Session::kMaxCommand || command.find_first_not_of(" \t") == std::string::npos ||
                    command.find_first_of("\r\n") != std::string::npos || command.find('\0') != std::string::npos)
                    throw std::runtime_error("Invalid history command");
                commands.push_back(std::move(command));
            }
            return commands;
        } catch (const std::exception& error) {
            writable_ = false;
            error_ = std::string(error.what()) + "; history file retained. Repair or remove it, then restart.";
            return {};
        }
    }

    bool CommandHistory::Save(const std::vector<std::string>& commands) {
        if (!writable_) return false;
        auto temporary = path_; temporary += ".tmp";
        try {
            std::filesystem::create_directories(path_.parent_path());
            std::ofstream file(temporary, std::ios::binary | std::ios::trunc);
            file << nlohmann::json{{"version", 1}, {"commands", commands}}.dump(2, ' ', false, nlohmann::json::error_handler_t::replace) << '\n';
            file.close();
            if (!file || !MoveFileExW(temporary.c_str(), path_.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH))
                throw std::runtime_error("Cannot save console history; previous file retained");
            error_.clear();
            return true;
        } catch (const std::exception& error) {
            DeleteFileW(temporary.c_str());
            error_ = error.what();
            return false;
        }
    }
}
