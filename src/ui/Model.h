#pragma once

#include <nlohmann/json.hpp>

#include <array>
#include <chrono>
#include <cstdint>
#include <deque>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <string_view>
#include <vector>

// Everything the game sends the UI. Written on the main thread by UiBridge, read by the render
// thread: readers take shared_ptrs to immutable JSON and never hold the lock while drawing.
namespace fusiontools::ui {
    using JsonPtr = std::shared_ptr<const nlohmann::json>;

    enum class Channel : std::uint8_t {
        Catalogs,
        Environment,
        Locations,
        Settings,
        Diagnostics,
        Target,
        Player,
        ConsoleTarget,
        ConsoleDetails,
        ActorLab,
        Variables,
        Commands,
        CameraFov,
        Workspace,
        NoteDetails,
        LeveledDetails,
        StoryManager,
        RandomEncounters,
        Placement,
        ConsoleSession,
        ConsoleHighlight,
        ConsoleCommands,
        ConsoleOutput,
        Count
    };

    struct ActionResult {
        JsonPtr json;
        std::uint64_t serial{};
        std::chrono::steady_clock::time_point at{};
    };

    class Model {
    public:
        static Model& Get();

        void Set(Channel channel, nlohmann::json value);
        JsonPtr Get(Channel channel) const;

        void SetCatalogPage(nlohmann::json page);
        JsonPtr CatalogPage(std::string_view kind) const;

        void SetQuestDetails(nlohmann::json details);
        JsonPtr QuestDetails(std::string_view formID) const;

        // Console selections, newest first, deduplicated by capture time + reference, capped at 100.
        void AddSelection(nlohmann::json report);
        std::vector<JsonPtr> Selections() const;

        void AddResult(nlohmann::json result);
        ActionResult LastResult() const;

        std::uint64_t Revision() const;

    private:
        mutable std::mutex mutex_;
        std::array<JsonPtr, static_cast<std::size_t>(Channel::Count)> channels_{};
        std::map<std::string, JsonPtr, std::less<>> catalogPages_;
        std::map<std::string, JsonPtr, std::less<>> questDetails_;
        std::deque<JsonPtr> selections_;
        ActionResult lastResult_;
        std::uint64_t revision_{0};
    };

    std::string SelectionKey(const nlohmann::json& report);
}
