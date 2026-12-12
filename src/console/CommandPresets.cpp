#include "console/CommandPresets.h"
#include "GameText.h"
#include "ui/UiText.h"
#include <algorithm>
#include <set>

namespace fusiontools::console {
    namespace {
        using Json = nlohmann::json;
        bool NameValid(const std::string& name) {
            return !name.empty() && name.size() <= 80 && name.find_first_of("\r\n\t") == std::string::npos &&
                name.find('\0') == std::string::npos && name.front() != ' ' && name.back() != ' ';
        }
        std::string Stamp() { return std::to_string(std::chrono::system_clock::now().time_since_epoch().count()); }
        bool AtomicFile(const std::filesystem::path& path, const std::string& bytes) {
            auto temporary = path; temporary += ".tmp." + Stamp();
            const auto file = CreateFileW(temporary.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr);
            if (file == INVALID_HANDLE_VALUE) return false;
            DWORD written{};
            const bool flushed = WriteFile(file, bytes.data(), static_cast<DWORD>(bytes.size()), &written, nullptr) &&
                written == bytes.size() && FlushFileBuffers(file);
            const bool closed = CloseHandle(file) != 0;
            const bool replaced = flushed && closed && MoveFileExW(temporary.c_str(), path.c_str(),
                MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH);
            if (!replaced) DeleteFileW(temporary.c_str());
            return replaced;
        }
    }
    bool CommandPresets::Read(const std::filesystem::path& path, Json& entries, std::string& bytes) const {
        std::error_code error;
        const auto size = std::filesystem::file_size(path, error);
        if (error || size > 16 * 1024 * 1024) return false;
        std::ifstream file(path, std::ios::binary);
        if (!file) return false;
        bytes.assign(std::istreambuf_iterator<char>(file), {});
        if (file.bad()) return false;
        const auto document = Json::parse(bytes, nullptr, false);
        if (!document.is_object() || document.value("version", Json{}) != 1 ||
            !document.contains("presets") || !document["presets"].is_array() || document["presets"].size() > 64) return false;
        std::set<std::string> names, ids;
        for (const auto& entry : document["presets"]) {
            if (!entry.is_object() || !entry.contains("name") || !entry["name"].is_string() ||
                !entry.contains("command") || !entry["command"].is_string() || !entry.contains("id") || !entry["id"].is_string()) return false;
            const auto name = entry["name"].get<std::string>(), id = entry["id"].get<std::string>();
            if (!NameValid(name) || !id.starts_with("user:") || id.size() <= 5 || id.size() > 100 || id.substr(5).find_first_not_of("0123456789") != std::string::npos ||
                !names.insert(Fold(name)).second || !ids.insert(id).second ||
                !ParseBatch(entry["command"].get<std::string>()).error.empty()) return false;
        }
        entries = document["presets"];
        return true;
    }
    void CommandPresets::Load() {
        loaded_ = true; error_.clear(); blocked_ = false; recoveryAllowed_ = false; entries_ = Json::array(); original_.clear();
        std::error_code error;
        existed_ = std::filesystem::exists(path_, error);
        if (error) { blocked_ = true; error_ = i18n::Format("Cannot inspect preset file: {}", error.message()); return; }
        if (existed_ && Read(path_, entries_, original_)) return;
        auto backup = path_; backup += ".bak";
        std::string bytes;
        if (Read(backup, entries_, bytes)) {
            blocked_ = true; recoveryAllowed_ = true;
            error_ = i18n::Text("Preset file is missing or invalid. Last valid backup is available; Recover preserves the original file before restoring it.");
        } else if (existed_ || std::filesystem::exists(backup, error)) {
            blocked_ = true; recoveryAllowed_ = true;
            error_ = i18n::Text("Preset file is invalid. Recover preserves it and starts an empty catalog. Reload after fixing the file to keep its presets.");
        }
    }
    bool CommandPresets::Write(const Json& entries, bool recovery) {
        try {
            std::filesystem::create_directories(path_.parent_path());
            std::error_code error;
            const bool exists = std::filesystem::exists(path_, error);
            if (error) throw std::runtime_error(error.message());
            if (recovery) {
                // The file may have been repaired since the error showed; recovery must not overwrite that with the cached backup.
                std::string current;
                if (exists) {
                    if (std::filesystem::file_size(path_) > 16 * 1024 * 1024) throw std::runtime_error(i18n::Text("Preset file exceeds the read limit; preserve or repair it manually, then Reload"));
                    std::ifstream input(path_, std::ios::binary);
                    if (!input) throw std::runtime_error(i18n::Text("Could not read the original file before recovery"));
                    current.assign(std::istreambuf_iterator<char>(input), {});
                    if (input.bad()) throw std::runtime_error(i18n::Text("Could not read the original file before recovery"));
                }
                if (exists != existed_ || current != original_) throw std::runtime_error(i18n::Text("Preset file changed before recovery. Reload first; newer file retained"));
                if (exists) {
                    auto preserved = path_; preserved += ".corrupt." + Stamp();
                    if (!CopyFileW(path_.c_str(), preserved.c_str(), TRUE)) throw std::runtime_error(i18n::Text("Could not preserve the original preset file"));
                }
                auto backup = path_; backup += ".bak";
                if (std::filesystem::exists(backup)) {
                    auto preserved = backup; preserved += ".recovered." + Stamp();
                    if (!CopyFileW(backup.c_str(), preserved.c_str(), TRUE)) throw std::runtime_error(i18n::Text("Could not preserve the preset backup before recovery"));
                }
            } else {
                Json disk; std::string bytes;
                if (exists != existed_ || (exists && (!Read(path_, disk, bytes) || bytes != original_))) {
                    blocked_ = true;
                    throw std::runtime_error(i18n::Text("Preset file changed outside this session. Reload before saving; your editor text is retained"));
                }
                if (exists) {
                    auto backup = path_; backup += ".bak";
                    if (!AtomicFile(backup, original_)) throw std::runtime_error(i18n::Text("Could not save the previous valid preset backup"));
                }
            }
            const auto bytes = Json{{"version", 1}, {"presets", entries}}.dump(2, ' ', false, Json::error_handler_t::replace);
            if (!AtomicFile(path_, bytes)) throw std::runtime_error(i18n::Text("Could not atomically replace the preset file; previous file retained"));
            entries_ = entries; original_ = bytes; existed_ = true; blocked_ = false; recoveryAllowed_ = false; error_.clear();
            return true;
        } catch (const std::exception& error) { error_ = error.what(); return false; }
    }
    nlohmann::json CommandPresets::Snapshot() {
        std::scoped_lock lock(mutex_);
        if (!loaded_) Load();
        auto entries = entries_;
        std::stable_sort(entries.begin(), entries.end(), [](const Json& a, const Json& b) { return Fold(a["name"].get<std::string>()) < Fold(b["name"].get<std::string>()); });
        for (auto& entry : entries) { entry["custom"] = true; entry["category"] = "Saved"; }
        return {{"presets", entries}, {"presetError", error_}, {"presetsBlocked", blocked_}, {"presetCanRecover", recoveryAllowed_}, {"presetPath", PathText(path_)}};
    }
    nlohmann::json CommandPresets::Handle(const Json& request) {
        std::scoped_lock lock(mutex_);
        if (!loaded_) Load();
        const auto action = request.value("action", "");
        const auto result = [&](bool success, const std::string& message) { return Json{{"action", action}, {"success", success}, {"message", message}}; };
        if (action == "consolePresetReload") { Load(); return result(!blocked_, blocked_ ? error_ : i18n::Text("Preset catalog reloaded; editor text retained")); }
        if (action == "consolePresetRecover") {
            if (!recoveryAllowed_) return result(false, i18n::Text("Reload the preset file before attempting recovery"));
            return Write(entries_, true) ? result(true, i18n::Text("Recovered presets; original file preserved")) : result(false, error_);
        }
        if (blocked_) return result(false, error_);
        auto next = entries_;
        const auto id = request.value("id", "");
        auto found = std::find_if(next.begin(), next.end(), [&](const Json& entry) { return entry["id"] == id; });
        if (!id.empty()) {
            if (found == next.end()) return result(false, i18n::Text("Saved preset no longer exists. Load it again or save a new preset"));
            if (request.value("original", Json{}) != *found) return result(false, i18n::Text("Preset changed since it was loaded. Reload it before replacing or deleting"));
        }
        if (action == "consolePresetDelete") {
            if (id.empty()) return result(false, i18n::Text("Select a saved preset to delete"));
            next.erase(found);
        } else if (action == "consolePresetSave") {
            const auto name = request.value("name", ""), command = request.value("command", "");
            if (!NameValid(name)) return result(false, i18n::Text("Name must be 1-80 bytes, without edge spaces or line breaks"));
            if (const auto parsed = ParseBatch(command); !parsed.error.empty()) return result(false, parsed.error);
            for (const auto& entry : next) if (entry["id"] != id && Fold(entry["name"].get<std::string>()) == Fold(name))
                return result(false, i18n::Text("A saved preset already has that name. Select it to edit, or choose another name"));
            Json entry{{"id", id.empty() ? "user:" + Stamp() : id}, {"name", name}, {"command", command}};
            if (found == next.end()) {
                if (next.size() >= 64) return result(false, i18n::Text("The catalog already contains 64 saved presets"));
                next.push_back(std::move(entry));
            } else *found = std::move(entry);
        } else return result(false, i18n::Text("Unknown preset action"));
        if (!Write(next)) return result(false, error_);
        auto response = result(true, action == "consolePresetDelete" ? i18n::Text("Preset deleted") : i18n::Text("Preset saved"));
        if (action == "consolePresetSave") {
            for (const auto& entry : entries_) if (entry["name"] == request.at("name")) response["preset"] = entry;
        }
        return response;
    }
}
