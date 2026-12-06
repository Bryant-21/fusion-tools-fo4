#pragma once

#include <filesystem>
#include <string>
#include <utility>
#include <vector>

namespace fusiontools::console {
    class CommandHistory {
    public:
        explicit CommandHistory(std::filesystem::path path) : path_(std::move(path)) {}
        std::vector<std::string> Load();
        bool Save(const std::vector<std::string>& commands);
        [[nodiscard]] const std::string& Error() const { return error_; }
    private:
        std::filesystem::path path_;
        std::string error_;
        bool writable_{true};
    };
}
