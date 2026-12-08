#pragma once

#include "console/ConsoleSession.h"
#include "console/ConsoleBatch.h"
#include "console/AutoPrid.h"
#include "console/NativePick.h"
#include <nlohmann/json.hpp>
#include <limits>
#include <mutex>
#include <Scaleform/G/GFx_Movie.h>

namespace fusiontools::console {
    class Backend {
    public:
        static Backend& Get();
        // Poll/HandleAction run through the existing game-thread task path. Load callbacks
        // only invalidate local state; they never access a scene object or submit a command.
        void Poll();
        void BeginLoad();
        void FinishLoad();
        void NativeMenuClosed();
        void NativeMenuShown();
        void CaptureNativeOutput();
        [[nodiscard]] std::uint64_t SelectionEpoch();
        void IntentionalSelection(std::uint64_t epoch, RE::ObjectRefHandle handle);
        void ObserveGeometry(std::uint64_t epoch, RE::NiAVObject* geometry, std::uint32_t queryCell,
            const nlohmann::json& collision, bool nativeClick);
        [[nodiscard]] nlohmann::json HandleAction(const nlohmann::json& request, bool userEntered = false);

    private:
        void Configure(bool nativeShowing = false);
        void LoadCommands();
        void Publish();
        void UpdateClient(bool nativeShowing = false);
        void ReleaseClient(bool closeNative);
        // cycle: step to the next ref stacked under the cursor. keep: never clear a re-clicked selection.
        bool Pick(float x, float y, bool cycle, bool keep);
        [[nodiscard]] nlohmann::json ArgumentCompletions(const std::string& input) const;
        void ApplySelectionTint(bool lit);
        void ScanInvisible();
        void CancelBatch(const char* reason);
        void PollBatch(const std::string& buffer);
        void LogSessionChange(const char* where);
        [[nodiscard]] std::string SessionState() const;
        [[nodiscard]] nlohmann::json Selection(bool visible) const;
        std::mutex mutex_;
        Session session_;
        Batch batch_;
        AutoPrid autoPrid_;
        std::uint64_t selectionEpoch_{1};
        bool autoPridEnabled_{false};
        RE::NiPointer<RE::NiAVObject> pickedGeometry_;
        std::uint32_t geometryCell_{};
        nlohmann::json geometryCollision_;
        RE::ObjectRefHandle customReference_;
        bool customPick_{false};
        std::uint32_t customTarget_{};
        std::string batchDraft_;
        std::vector<Command> commands_;
        bool historyLoaded_{false};
        std::string historyError_;
        bool commandsLoaded_{false}, highlightEnabled_{false};
        bool showInvisible_{false};
        // How the current pick was found when the reference alone can't tell (collision-only hits).
        std::string pickNote_;
        std::uint32_t pickNoteRef_{};
        nlohmann::json invisibleBoxes_ = nlohmann::json::array();
        std::unordered_map<std::uint32_t, std::string> boxLabels_;
        std::string argumentInput_;
        nlohmann::json argumentCompletions_ = nlohmann::json::array();
        bool suppressUntilNativeCloses_{false};
        bool clientOpenFailed_{false}, nativeClosing_{false};
        int closingPolls_{0};
        bool tintMissingLogged_{false};
        RE::Setting* tintSetting_{nullptr};
        std::optional<std::int32_t> originalTint_;
        std::string loggedSession_, loggedNotReady_;
        Scaleform::Ptr<Scaleform::GFx::Movie> hiddenMovie_;
        bool originalMovieVisible_{true};
        nlohmann::json selection_ = nlohmann::json::object();
        std::uint64_t publishedOutput_{std::numeric_limits<std::uint64_t>::max()};
        nlohmann::json publishedSession_, publishedHighlight_;
    };
}
