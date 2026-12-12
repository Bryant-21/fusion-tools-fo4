#include "pch.h"
#include "console/ConsoleBackend.h"

#include "DevToolsSettings.h"
#include "DevToolsService.h"
#include "GameText.h"
#include "console/SelectionOutline.h"
#include "console/CommandHistory.h"
#include "console/NativePick.h"
#include "ui/Model.h"
#include "ui/ConsoleUI.h"
#include "ui/UiText.h"

#include <RE/C/ConsoleLog.h>
#include <RE/N/NiCamera.h>
#include <RE/S/SCRIPT_FUNCTION.h>
#include <RE/S/SCRIPT_PARAMETER.h>

#include <limits>
#include <numbers>

namespace fusiontools::console {
    namespace {
        const char* NotReadyReason() {
            const auto* menus = RE::UI::GetSingleton();
            if (!menus) return "no UI";
            if (menus->GetMenuOpen<RE::LoadingMenu>()) return "loading menu open";
            if (menus->GetMenuOpen<RE::MainMenu>()) return "main menu open";
            auto* player = RE::PlayerCharacter::GetSingleton();
            if (!player) return "no player";
            auto* cell = player->GetParentCell();
            if (!cell) return "player has no cell";
            if (!cell->IsAttached()) return "player cell detached";
            if (!player->Get3D()) return "player has no 3D";
            return nullptr;
        }

        bool PlayerReady() { return !NotReadyReason(); }

        bool Chatty(std::string_view action) {
            return action == "consoleSetInput" || action == "consoleComplete" || action == "consoleBatchDraft" ||
                action == "consoleHistory";
        }

        std::string Snippet(std::string_view text) {
            constexpr std::size_t limit = 240;
            std::string result(text.substr(0, limit));
            for (auto& ch : result) if (ch == '\r' || ch == '\n') ch = '|';
            if (text.size() > limit) result += "...";
            return result;
        }

        bool VanillaConsoleOpen() {
            const auto* menus = RE::UI::GetSingleton();
            return menus && menus->GetMenuOpen<RE::Console>();
        }

        bool HiddenWithMenus() {
            if (!DevToolsSettings::Get().ConsoleHideWithMenus()) return false;
            const auto* menus = RE::UI::GetSingleton();
            return menus && !menus->GetRuntimeData().menuSystemVisible;
        }

        std::string NativeBuffer() {
            const auto* log = RE::ConsoleLog::GetSingleton();
            if (!log || log->buffer.empty()) return {};
            const auto size = std::min<std::size_t>(log->buffer.size(), 65536);
            return std::string(log->buffer.data() + log->buffer.size() - size, size);
        }

        std::string ID(const RE::TESForm* form) {
            return form ? std::format("{:08X}", form->GetFormID()) : std::string{};
        }

        std::string LocationForm(const RE::TESForm* form) {
            if (!form) return "none";
            const auto editorID = DevToolsService::LookupEditorID(form);
            return editorID.empty() ? ID(form) : std::format("{} ({})", editorID, ID(form));
        }

        std::string PlayerLocationText() {
            auto* player = RE::PlayerCharacter::GetSingleton();
            auto* cell = player ? player->GetParentCell() : nullptr;
            if (!cell) return {};
            const auto position = player->GetPosition();
            const auto& angle = player->data.angle;
            constexpr float kDegrees = 180.0F / std::numbers::pi_v<float>;
            return std::format("Position: {:.2f}, {:.2f}, {:.2f}\nRotation: {:.2f}, {:.2f}, {:.2f}\nCell: {}\nWorldspace: {}",
                position.x, position.y, position.z, angle.x * kDegrees, angle.y * kDegrees, angle.z * kDegrees,
                LocationForm(cell), LocationForm(cell->worldSpace));
        }

        constexpr std::uint32_t kMarkerBox = 0xFFFFFF00, kVolumeBox = 0xFF00FFFF;
        constexpr float kInvisibleRadius = 4096.0F, kLabelRadius = 1536.0F;
        constexpr std::size_t kInvisibleLimit = 512;

        nlohmann::json BoxCorners(const WorldBox& box) {
            auto corners = nlohmann::json::array();
            for (const auto& p : Corners(box)) { corners.push_back(p.x); corners.push_back(p.y); corners.push_back(p.z); }
            return corners;
        }

        // A lower bound on the distance to the visible surface.
        float SphereEntry(const Ray& ray, const RE::NiBound& bound) {
            const Point3 offset{bound.center.x - ray.origin.x, bound.center.y - ray.origin.y, bound.center.z - ray.origin.z};
            const float along = Dot(offset, ray.direction);
            const float miss = Dot(offset, offset) - along * along;
            const float inside = bound.fRadius * bound.fRadius - miss;
            return inside < 0 ? along : std::max(0.0F, along - std::sqrt(inside));
        }

        std::optional<Point2> ProjectToScreen(Point3 point) {
            auto* camera = RE::Main::WorldRootCamera();
            if (!camera) return std::nullopt;
            // The engine divides by |w|, so a point behind the camera comes back mirrored into view
            // and still reports success. The centre view ray gives "in front" without assuming a sign convention.
            RE::NiPoint3 eye, forward;
            camera->ViewPointToRay(0.5F, 0.5F, &eye, &forward);
            if ((point.x - eye.x) * forward.x + (point.y - eye.y) * forward.y + (point.z - eye.z) * forward.z <= 1.0F) return std::nullopt;
            float x{}, y{}, z{};
            if (!camera->WorldPtToScreenPt3({point.x, point.y, point.z}, x, y, z, 0.00001F)) return std::nullopt;
            return Point2{x, 1 - y};
        }

        nlohmann::json Metadata(const RE::TESForm* form) {
            if (!form) return nlohmann::json::object();
            const auto* origin = form->GetFile(0);
            const auto* overrideFile = form->GetFile(-1);
            return {{"formID", ID(form)}, {"editorID", DevToolsService::LookupEditorID(form)},
                {"type", form->GetFormTypeString() ? form->GetFormTypeString() : ""},
                {"plugin", origin ? std::string(origin->GetFilename()) : ""},
                {"lastOverride", overrideFile ? std::string(overrideFile->GetFilename()) : ""},
                {"dynamic", (form->GetFormID() >> 24) == 0xFF}};
        }
    }

    Backend& Backend::Get() { static Backend instance; return instance; }

    void Backend::Configure(bool nativeShowing) {
        const auto& settings = DevToolsSettings::Get();
        session_.Configure(settings.EnhancedConsole());
        highlightEnabled_ = settings.ConsoleSelectionHighlight();
        ui::ConsoleHighlightUI::Get().SetProjector(&ProjectToScreen);
        showInvisible_ = settings.ConsoleShowInvisible();
        ApplySelectionTint(!HiddenWithMenus() &&
            (!settings.ConsoleHighlightOnlyWhileOpen() || nativeShowing || (VanillaConsoleOpen() && !nativeClosing_)));
        if (autoPridEnabled_ != settings.ConsoleAutoPRID()) {
            autoPridEnabled_ = settings.ConsoleAutoPRID(); ++selectionEpoch_; autoPrid_.Reset();
        }
        if (!session_.Enabled()) { CancelBatch("enhanced console disabled"); commands_.clear(); commandsLoaded_ = false; }
        if (!session_.Enabled() && !highlightEnabled_ && !showInvisible_) { pickedGeometry_.reset(); geometryCollision_ = nullptr; customPick_ = false; customReference_ = {}; }
    }

    void Backend::LoadCommands() {
        if (!historyLoaded_) {
            auto& history = DevToolsService::UserConsoleHistory();
            session_.RestoreHistory(history.Load());
            historyError_ = history.Error();
            historyLoaded_ = true;
        }
        if (commandsLoaded_) return;
        const auto append = [this](auto functions) {
            for (const auto& function : functions) {
                if (!function.functionName || !*function.functionName) continue;
                Command command{function.functionName, function.shortName ? function.shortName : "",
                    function.helpString ? function.helpString : "", function.functionName, function.referenceFunction};
                if (function.parameters) {
                    for (std::uint16_t i = 0; i < function.paramCount; ++i) {
                        const auto& parameter = function.parameters[i];
                        command.usage += parameter.optional ? " [" : " <";
                        command.usage += parameter.paramName && *parameter.paramName ? parameter.paramName : "argument";
                        const auto type = parameter.paramType.get();
                        if (type == RE::SCRIPT_PARAM_TYPE::kInt || type == RE::SCRIPT_PARAM_TYPE::kFloat) command.usage += ": number";
                        command.usage += parameter.optional ? "]" : ">";
                    }
                }
                commands_.push_back(std::move(command));
            }
        };
        append(RE::SCRIPT_FUNCTION::GetConsoleFunctions());
        append(RE::SCRIPT_FUNCTION::GetScriptFunctions());
        std::stable_sort(commands_.begin(), commands_.end(), [](const auto& a, const auto& b) {
            return Fold(a.name) < Fold(b.name);
        });
        commands_.erase(std::unique(commands_.begin(), commands_.end(), [](const auto& a, const auto& b) {
            return Fold(a.name) == Fold(b.name);
        }), commands_.end());
        commandsLoaded_ = true;
        auto commands = nlohmann::json::array();
        for (const auto& command : commands_) commands.push_back({{"name", command.name}, {"alias", command.alias},
            {"help", command.help}, {"usage", command.usage}, {"referenceRequired", command.referenceRequired}});
        ui::Model::Get().Set(ui::Channel::ConsoleCommands, std::move(commands));
        ui::Model::Get().Set(ui::Channel::Commands, DevToolsService::Get().BuildCommandCatalog());
    }

    nlohmann::json Backend::Selection(bool visible) const {
        auto result = nlohmann::json{{"valid", false}, {"outline", nlohmann::json::array()}};
        if (!visible || session_.Loading() || !PlayerReady()) return result;
        auto handle = customPick_ ? customReference_ : RE::Console::GetCurrentPickREFR();
        if (pickedGeometry_ && !handle) {
            const auto* playerCell = RE::PlayerCharacter::GetSingleton()->GetParentCell();
            if (!playerCell || playerCell->GetFormID() != geometryCell_) return result;
            result["geometryHit"] = true;
            result["name"] = pickedGeometry_->name.c_str() ? pickedGeometry_->name.c_str() : "";
            result["geometry"] = result["name"];
            const auto* rtti = pickedGeometry_->GetRTTI();
            result["geometryType"] = rtti && rtti->GetName() ? std::string(rtti->GetName()) : i18n::Text("unavailable");
            result["mapping"] = i18n::Text("unresolved (no linked source reference)");
            result["collision"] = geometryCollision_;
            if (highlightEnabled_ && !pickedGeometry_->GetAppCulled()) {
                const auto& bound = pickedGeometry_->worldBound;
                const auto lines = SelectionOutline({bound.center.x, bound.center.y, bound.center.z}, bound.fRadius, ProjectToScreen);
                for (const auto& line : lines) result["outline"].push_back({line.from.x,line.from.y,line.to.x,line.to.y});
                result["outlineKind"] = i18n::Text("geometry bounds (may encompass combined objects)");
            }
            return result;
        }
        if (!handle && !customPick_) handle = RE::Console::GetPickRef();
        const auto reference = handle.get();
        if (!reference || reference->IsDeleted() || reference->IsDisabled()) return result;
        auto* cell = reference->GetParentCell();
        if (!cell || !cell->IsAttached()) return result;
        auto* base = reference->GetObjectReference();
        result["valid"] = true;
        result["referenceID"] = ID(reference.get());
        result["baseID"] = ID(base);
        result["reference"] = Metadata(reference.get());
        result["base"] = Metadata(base);
        result["name"] = SafeText(reference->GetDisplayFullName());
        result["has3D"] = reference->Get3D() != nullptr;
        // References are highlighted by the engine's own selected-ref tint (ApplySelectionTint);
        // the ones with nothing to tint get a box.
        std::optional<WorldBox> box;
        if (auto hidden = ClassifyHidden(*reference)) {
            result["hiddenKind"] = i18n::Text(HiddenKindName(hidden->kind));
            box = hidden->box;
        } else if (!pickNote_.empty() && pickNoteRef_ == reference->GetFormID()) {
            result["hiddenKind"] = i18n::Text(pickNote_);
            box = ReferenceBox(*reference);
        }
        if (box && highlightEnabled_) result["box"] = BoxCorners(*box);
        return result;
    }

    void Backend::ApplySelectionTint(bool lit) {
        if (!tintSetting_) {
            tintSetting_ = SelectedRefColorSetting();
            if (!tintSetting_) {
                if (highlightEnabled_ && !tintMissingLogged_) REX::WARN("FusionTools console: iConsoleSelectedRefColor:Menu setting not found; selection tint unavailable");
                tintMissingLogged_ = true;
                return;
            }
        }
        if (highlightEnabled_) {
            // The engine skips the tint for 0; the original color could still light the object.
            const auto color = lit ? static_cast<std::int32_t>(DevToolsSettings::Get().ConsoleSelectionHighlightColor()) : 0;
            if (!originalTint_) originalTint_ = tintSetting_->GetInt();
            if (tintSetting_->GetInt() == color) return;
            tintSetting_->SetInt(color);
        } else {
            if (!originalTint_) return;
            tintSetting_->SetInt(*originalTint_);
            originalTint_.reset();
        }
        REX::INFO("FusionTools console selection tint set to 0x{:08X}", static_cast<std::uint32_t>(tintSetting_->GetInt()));
        // The engine tints only when the pick changes, so re-pick the current target to apply the new color.
        auto* menus = RE::UI::GetSingleton();
        const auto menu = menus ? menus->GetMenu<RE::Console>() : nullptr;
        auto handle = RE::Console::GetPickRef();
        if (!menu || !handle) return;
        RE::ObjectRefHandle none{};
        menu->SetCurrentPickREFR(&none);
        menu->SetCurrentPickREFR(&handle);
    }

    void Backend::ScanInvisible() {
        invisibleBoxes_ = nlohmann::json::array();
        auto* player = RE::PlayerCharacter::GetSingleton();
        if (!showInvisible_ || !session_.Ready() || !player) return;
        const auto position = player->GetPosition();
        for (const auto& hidden : ScanHiddenRefs({position.x, position.y, position.z}, kInvisibleRadius, 0, kInvisibleLimit)) {
            if (hidden.kind == HiddenKind::Precombined) continue;  // Their meshes are on screen already.
            nlohmann::json box{{"corners", BoxCorners(hidden.box)}, {"color", hidden.kind == HiddenKind::Marker ? kMarkerBox : kVolumeBox}};
            const Point3 offset{hidden.box.center.x - position.x, hidden.box.center.y - position.y, hidden.box.center.z - position.z};
            box["near"] = Dot(offset, offset) < kLabelRadius * kLabelRadius;
            if (const auto reference = hidden.handle.get()) {
                if (boxLabels_.size() > 4096) boxLabels_.clear();
                auto [label, added] = boxLabels_.try_emplace(reference->GetFormID());
                if (added) {
                    const auto* base = reference->GetObjectReference();
                    auto name = base ? DevToolsService::LookupEditorID(base) : std::string{};
                    if (name.empty()) name = ID(base ? static_cast<const RE::TESForm*>(base) : reference.get());
                    label->second = std::format("{} ({})", name, i18n::Text(HiddenKindName(hidden.kind)));
                }
                box["label"] = label->second;
            }
            invisibleBoxes_.push_back(std::move(box));
        }
    }

    void Backend::Publish() {
        nlohmann::json snapshot{{"enabled", session_.Enabled()}, {"open", session_.IsOpen()},
            {"ready", session_.Ready()}, {"loading", session_.Loading()}, {"generation", session_.Generation()},
            {"input", session_.Input()}, {"history", session_.History()}, {"historyError", historyError_}, {"pendingOutput", Utf8(session_.PendingOutput())},
            {"selection", selection_}};
        snapshot["heightRatio"] = DevToolsSettings::Get().ConsoleHeightRatio();
        snapshot["hidden"] = HiddenWithMenus();
        snapshot["batchDraft"] = batchDraft_;
        snapshot["autoPRID"] = DevToolsSettings::Get().ConsoleAutoPRID();
        snapshot["commandTarget"] = nlohmann::json::object();
        if (session_.IsOpen() && session_.Ready()) {
            snapshot["playerLocation"] = PlayerLocationText();
            const auto target = RE::Console::GetPickRef().get();
            auto* cell = target ? target->GetParentCell() : nullptr;
            if (target && !target->IsDeleted() && !target->IsDisabled() && cell && cell->IsAttached()) {
                snapshot["commandTarget"] = {{"referenceID", ID(target.get())},
                    {"name", SafeText(target->GetDisplayFullName())}};
            }
        }
        snapshot["batch"] = {{"running", batch_.Running()}, {"cancelled", batch_.Cancelled()},
            {"submitted", batch_.Submitted()}, {"entries", nlohmann::json::array()}};
        for (const auto& entry : batch_.Entries()) snapshot["batch"]["entries"].push_back({{"command", entry.command},
            {"status", entry.status}, {"output", Utf8(entry.output)}});
        if (session_.IsOpen()) {
            // A full log is too big to rebuild per keystroke or poll.
            if (publishedOutput_ != session_.OutputRevision()) {
                publishedOutput_ = session_.OutputRevision();
                auto output = nlohmann::json::array();
                for (const auto& line : session_.Lines()) output.push_back({{"serial", line.serial}, {"kind", line.kind}, {"text", line.text},
                    {"result", line.result}, {"error", line.error}});
                ui::Model::Get().Set(ui::Channel::ConsoleOutput, std::move(output));
            }
            if (session_.Input() != argumentInput_) { argumentInput_ = session_.Input(); argumentCompletions_ = ArgumentCompletions(argumentInput_); }
            snapshot["argumentCompletions"] = {{"input", argumentInput_}, {"items", argumentCompletions_}};
        }
        if (snapshot != publishedSession_) {
            publishedSession_ = snapshot;
            ui::Model::Get().Set(ui::Channel::ConsoleSession, std::move(snapshot));
        }
        auto highlight = nlohmann::json{{"enabled", highlightEnabled_}, {"generation", session_.Generation()}, {"selection", selection_},
            {"boxes", invisibleBoxes_}, {"consoleOpen", session_.IsOpen()}};
        if (highlight != publishedHighlight_) {
            publishedHighlight_ = highlight;
            ui::Model::Get().Set(ui::Channel::ConsoleHighlight, std::move(highlight));
        }
    }

    // shortcut: completes the last word only (caret assumed at the end); fine for typing, not for mid-line edits.
    nlohmann::json Backend::ArgumentCompletions(const std::string& input) const {
        auto items = nlohmann::json::array();
        const auto first = input.find_first_not_of(" \t");
        const auto token = input.find_last_of(" \t") + 1;
        if (first == std::string::npos || token <= first || input.size() - token < 3) return items;
        const bool byEditorID = TakesEditorIDArgument(input);
        for (const auto& [editorID, formID] : DevToolsService::SearchEditorIDs(std::string_view(input).substr(token), 12)) {
            const auto id = std::format("{:08X}", formID);
            const auto* form = RE::TESForm::GetFormByID(formID);
            items.push_back({{"text", input.substr(0, token) + (byEditorID ? editorID : id) + " "}, {"name", editorID}, {"usage", ""},
                {"help", std::format("{}  {}", id, form && form->GetFormTypeString() ? form->GetFormTypeString() : "")}, {"referenceRequired", false},
                {"argument", true}});
        }
        return items;
    }

    std::string Backend::SessionState() const {
        return std::format("enabled={} open={} ready={} loading={} generation={} suppressed={} batch={}/{}{}",
            session_.Enabled(), session_.IsOpen(), session_.Ready(), session_.Loading(), session_.Generation(),
            suppressUntilNativeCloses_, batch_.Submitted(), batch_.Entries().size(),
            batch_.Running() ? " running" : batch_.Cancelled() ? " cancelled" : "");
    }

    void Backend::LogSessionChange(const char* where) {
        auto state = SessionState();
        if (state == loggedSession_) return;
        REX::INFO("FusionTools console [{}]: {}", where, state);
        loggedSession_ = std::move(state);
    }

    void Backend::CancelBatch(const char* reason) {
        if (batch_.Running()) {
            REX::WARN("FusionTools console batch cancelled ({}) after {}/{} submitted", reason, batch_.Submitted(),
                batch_.Entries().size());
        }
        batch_.Cancel();
    }

    void Backend::PollBatch(const std::string& buffer) {
        const bool wasRunning = batch_.Running(), wasCancelled = batch_.Cancelled();
        const auto now = static_cast<std::uint64_t>(std::chrono::duration_cast<std::chrono::milliseconds>(
            std::chrono::steady_clock::now().time_since_epoch()).count());
        batch_.Poll(now, session_.Generation(), session_.Ready(), buffer, [this](const std::string& command) {
            REX::INFO("FusionTools console batch {}/{}: {}", batch_.Submitted(), batch_.Entries().size(), command);
            session_.RecordSubmitted(session_.Generation(), command);
            RE::Console::ExecuteCommand(command.c_str());
        });
        if (!wasCancelled && batch_.Cancelled()) {
            REX::WARN("FusionTools console batch cancelled after {}/{} submitted: session generation or readiness changed ({})",
                batch_.Submitted(), batch_.Entries().size(), SessionState());
        }
        if (wasRunning && !batch_.Running()) {
            const auto& entries = batch_.Entries();
            for (std::size_t i = 0; i < entries.size(); ++i) {
                REX::INFO("FusionTools console batch result {}/{} [{}] {} -> {}", i + 1, entries.size(), entries[i].status,
                    entries[i].command, entries[i].output.empty() ? "(no output)" : Snippet(entries[i].output));
            }
        }
    }

    void Backend::Poll() {
        std::scoped_lock lock(mutex_);
        Configure();
        // With everything disabled, no native command, log, camera or pick reads happen at all.
        if (!session_.Enabled() && !highlightEnabled_ && !showInvisible_) {
            nativeClosing_ = false; suppressUntilNativeCloses_ = false; closingPolls_ = 0;
            invisibleBoxes_ = nlohmann::json::array();
            ReleaseClient(false);
            if (fusionui::IsOpen(ui::ConsoleHighlightUI::Get())) fusionui::Close(ui::ConsoleHighlightUI::Get());
            session_.SetReady(false);
            selection_ = {{"valid", false}, {"outline", nlohmann::json::array()}};
            Publish();
            LogSessionChange("poll");
            return;
        }
        const auto* notReady = NotReadyReason();
        if (const std::string reason = notReady ? notReady : ""; reason != loggedNotReady_) {
            if (!reason.empty()) REX::INFO("FusionTools console: player not ready ({})", reason);
            loggedNotReady_ = reason;
        }
        session_.SetReady(!notReady);
        const auto* geometryCell = pickedGeometry_ ? RE::PlayerCharacter::GetSingleton()->GetParentCell() : nullptr;
        if (pickedGeometry_ && (!session_.Ready() || !geometryCell || geometryCell->GetFormID() != geometryCell_)) {
            pickedGeometry_.reset(); geometryCollision_ = nullptr;
        }
        if (customPick_ && session_.Ready()) {
            const auto target = RE::Console::GetPickRef().get();
            if ((target ? target->GetFormID() : 0) != customTarget_) {
                customPick_ = false; customReference_ = {}; pickedGeometry_.reset(); geometryCollision_ = nullptr;
            }
        }
        UpdateClient();
        if (session_.IsOpen()) {
            LoadCommands();
            const auto buffer = NativeBuffer(); session_.ObserveBuffer(buffer);
            PollBatch(buffer);
        } else CancelBatch("console session closed");
        const bool consoleVisible = session_.IsOpen() ||
            (VanillaConsoleOpen() && !(nativeClosing_ && DevToolsSettings::Get().ConsoleHighlightOnlyWhileOpen()));
        ScanInvisible();  // Shown during play too, not only with the console open.
        selection_ = Selection(consoleVisible);
        Publish();
        LogSessionChange("poll");
        auto& overlay = ui::ConsoleHighlightUI::Get();
        const bool outlined = highlightEnabled_ &&
            (!selection_.value("outline", nlohmann::json::array()).empty() || selection_.contains("box"));
        if (!HiddenWithMenus() && (outlined || !invisibleBoxes_.empty())) fusionui::Open(overlay);
        else if (fusionui::IsOpen(overlay)) fusionui::Close(overlay);
    }

    void Backend::CaptureNativeOutput() {
        std::scoped_lock lock(mutex_);
        if (!session_.IsOpen()) return;
        const auto buffer = NativeBuffer();
        const bool changed = session_.ObserveBuffer(buffer);
        const auto now = static_cast<std::uint64_t>(std::chrono::duration_cast<std::chrono::milliseconds>(
            std::chrono::steady_clock::now().time_since_epoch()).count());
        batch_.ObserveBuffer(now, buffer);
        // The console hook calls this twice a frame; Poll publishes the rest.
        if (changed) Publish();
    }

    void Backend::BeginLoad() {
        std::scoped_lock lock(mutex_);
        session_.BeginLoad();
        ++selectionEpoch_;
        autoPrid_.Reset();
        pickedGeometry_.reset(); geometryCollision_ = nullptr; customPick_ = false; customReference_ = {};
        invisibleBoxes_ = nlohmann::json::array();
        batchDraft_.clear();
        CancelBatch("game load started");
        selection_ = {{"valid", false}, {"outline", nlohmann::json::array()}};
        Publish();
        LogSessionChange("load begin");
    }

    void Backend::FinishLoad() {
        std::scoped_lock lock(mutex_);
        session_.FinishLoad();
        Publish(); // Poll checks the real player/cell readiness; this never opens or submits.
        LogSessionChange("load finish");
    }

    void Backend::ReleaseClient(bool closeNative) {
        // While the native menu plays its close, keep the vanilla movie hidden; showing it again
        // here flashes the vanilla console and hands it keyboard input for a few frames.
        if (hiddenMovie_ && !closeNative && !nativeClosing_) {
            // Restore only the visibility we suppressed. If another owner has shown it, leave it alone.
            if (!hiddenMovie_->GetVisible()) hiddenMovie_->SetVisible(originalMovieVisible_);
            hiddenMovie_.reset();
        }
        auto& client = ui::ConsoleUI::Get();
        if (fusionui::IsOpen(client)) fusionui::Close(client);
        if (closeNative && VanillaConsoleOpen()) {
            if (auto* queue = RE::UIMessageQueue::GetSingleton()) queue->AddMessage(RE::Console::MENU_NAME, RE::UI_MESSAGE_TYPE::kHide);
        }
    }

    void Backend::UpdateClient(bool nativeShowing) {
        const bool nativeOpen = nativeShowing || VanillaConsoleOpen();
        if (!nativeOpen) { suppressUntilNativeCloses_ = false; nativeClosing_ = false; closingPolls_ = 0; }
        else if (nativeClosing_ && ++closingPolls_ > 10) {
            // A hide that never completes must not leave the console hidden with no client.
            REX::WARN("FusionTools console: native console still open 2s after hide; taking it over again");
            nativeClosing_ = false; suppressUntilNativeCloses_ = false; closingPolls_ = 0;
        }
        if (!session_.Enabled() || !session_.Ready() || !nativeOpen || suppressUntilNativeCloses_) {
            session_.Close();
            ReleaseClient(false);
            return;
        }
        auto* menus = RE::UI::GetSingleton();
        const auto menu = menus ? menus->GetMenu<RE::Console>() : nullptr;
        if (!menu || menu->minimized || !menu->uiMovie) { session_.Close(); ReleaseClient(false); return; }
        if (!session_.IsOpen()) {
            if (!session_.Open()) return;
            LoadCommands(); session_.ObserveBuffer(NativeBuffer());
            Publish(); // The render client must see its generation before receiving focus.
        }
        auto& client = ui::ConsoleUI::Get();
        if (!fusionui::IsOpen(client) && !fusionui::Open(client)) {
            if (!clientOpenFailed_) REX::WARN("FusionTools console: FusionUI refused to open the console client (another modal has focus?); using the vanilla console");
            clientOpenFailed_ = true;
            session_.Close();
            ReleaseClient(false);
            return;
        }
        if (clientOpenFailed_) REX::INFO("FusionTools console: FusionUI console client opened");
        clientOpenFailed_ = false;
        if (hiddenMovie_ && hiddenMovie_.get() != menu->uiMovie.get()) ReleaseClient(false);
        if (!hiddenMovie_) {
            hiddenMovie_ = menu->uiMovie;
            originalMovieVisible_ = hiddenMovie_->GetVisible();
            hiddenMovie_->SetVisible(false);
        }
    }

    void Backend::NativeMenuClosed() {
        std::scoped_lock lock(mutex_);
        session_.Close();
        ++selectionEpoch_;
        autoPrid_.Reset();
        pickedGeometry_.reset(); geometryCollision_ = nullptr; customPick_ = false; customReference_ = {};
        CancelBatch("native console closed");
        // The menu stays in the open stack until its close finishes; never re-adopt it meanwhile.
        suppressUntilNativeCloses_ = true;
        nativeClosing_ = true;
        Configure();
        selection_ = {{"valid", false}, {"outline", nlohmann::json::array()}};
        ReleaseClient(false);
        if (invisibleBoxes_.empty() && fusionui::IsOpen(ui::ConsoleHighlightUI::Get())) fusionui::Close(ui::ConsoleHighlightUI::Get());
        Publish();
        LogSessionChange("native close");
    }

    void Backend::NativeMenuShown() {
        std::scoped_lock lock(mutex_);
        Configure(true);
        nativeClosing_ = false;
        suppressUntilNativeCloses_ = false;
        if (!session_.Enabled()) return;
        // Take over before the first rendered frame; waiting for Poll lets the first keystrokes
        // reach the vanilla console.
        session_.SetReady(PlayerReady());
        UpdateClient(true);
        Publish();
        LogSessionChange("native show");
    }

    bool Backend::Pick(float x, float y, bool cycle, bool keep) {
        if (batch_.Running()) return false;
        if (!std::isfinite(x) || !std::isfinite(y) || x < 0 || x > 1 || y < 0 || y > 1) return false;
        auto* player = RE::PlayerCharacter::GetSingleton();
        auto* cell = player ? player->GetParentCell() : nullptr;
        auto* menus = RE::UI::GetSingleton();
        const auto menu = menus ? menus->GetMenu<RE::Console>() : nullptr;
        if (!cell || !menu) return false;
        const auto native = NativeConsolePick(x, y);
        const auto& settings = DevToolsSettings::Get();
        RE::ObjectRefHandle handle;
        auto reference = handle.get();
        const auto selectable = [](const auto& hit) {
            return hit && !hit->IsDeleted() && !hit->IsDisabled() && hit->GetParentCell() && hit->GetParentCell()->IsAttached();
        };
        // The vanilla pick lists every ref under the cursor, nearest first; take the first one the user could mean.
        for (const auto& candidate : cycle ? std::vector<RE::ObjectRefHandle>{} : NativePickRefs()) {
            const auto hit = candidate.get();
            if (!selectable(hit)) continue;
            if (!settings.ConsoleClickPlayer() && hit.get() == player) continue;
            if (!settings.ConsoleClickInvisible() && IsInvisible(*hit)) continue;
            handle = candidate; reference = hit; break;
        }
        pickNote_.clear(); pickNoteRef_ = 0;
        const auto ray = ClickRay(x, y);
        if (cycle) {
            std::vector<RE::ObjectRefHandle> stack;
            for (const auto& candidate : NativePickRefs()) if (selectable(candidate.get())) stack.push_back(candidate);
            const auto current = RE::Console::GetPickRef().get();
            const auto at = std::ranges::find_if(stack, [&](const RE::ObjectRefHandle& s) { return s.get() == current; });
            if (!stack.empty()) {
                handle = at == stack.end() ? stack.front() : stack[(at - stack.begin() + 1) % stack.size()];
                reference = handle.get();
            }
        } else if (ray) {
            float visible = std::numeric_limits<float>::max();
            const auto collision = CollisionRayPick(*ray);
            // A bare geometry hit is often a terrain chunk whose bounds hold the camera, so measure it by collision.
            if (const auto* shown = reference ? reference->Get3D() : nullptr) visible = SphereEntry(*ray, shown->worldBound);
            else if (collision) visible = collision->distance + 16.0F;
            const auto nearest = [&](const std::vector<HiddenRef>& candidates, auto accept) {
                const HiddenRef* best = nullptr;
                float bestDistance = visible;
                for (const auto& candidate : candidates) {
                    const auto distance = accept(candidate) ? RayHit(candidate.box, ray->origin, ray->direction) : std::nullopt;
                    // A box the camera is inside (a trigger around the player) would win every click.
                    if (distance && *distance > 0 && *distance < bestDistance) { best = &candidate; bestDistance = *distance; }
                }
                return std::pair{best, bestDistance};
            };
            if (showInvisible_) {
                const auto candidates = ScanHiddenRefs(ray->origin, kInvisibleRadius, 0, kInvisibleLimit);
                if (const auto [best, distance] = nearest(candidates, [](const HiddenRef& h) { return h.kind != HiddenKind::Precombined; }); best) {
                    handle = best->handle; reference = handle.get(); visible = distance;
                }
                if (const auto& hit = collision; hit && hit->reference && hit->distance < visible && hit->reference.get() != reference &&
                        (settings.ConsoleClickPlayer() || hit->reference.get().get() != player)) {
                    handle = hit->reference; reference = handle.get();
                    pickNote_ = "collision"; pickNoteRef_ = reference ? reference->GetFormID() : 0;
                }
            }
        }
        const bool resolved = static_cast<bool>(reference);
        // Clicking the current selection again clears it, as in the vanilla console.
        if (!cycle && !keep && reference && reference == RE::Console::GetPickRef().get()) { handle = {}; reference = handle.get(); }
        pickedGeometry_.reset(); geometryCollision_ = nullptr;
        if (!resolved && native.geometry) { pickedGeometry_ = native.geometry; geometryCell_ = cell->GetFormID(); }
        menu->SetCurrentPickREFR(&handle);
        customPick_ = true; customReference_ = handle;
        // The native setter already targets this reference: record the selection for Auto PRID deduplication without a redundant command.
        const auto current = RE::Console::GetPickRef().get();
        customTarget_ = current ? current->GetFormID() : 0;
        autoPrid_.NeedsTarget(DevToolsSettings::Get().ConsoleAutoPRID(), selectionEpoch_, selectionEpoch_,
            true, true, false, static_cast<bool>(reference), reference ? reference->GetFormID() : 0, current ? current->GetFormID() : 0);
        selection_ = Selection(true);
        return true;
    }

    void Backend::ObserveGeometry(std::uint64_t epoch, RE::NiAVObject* geometry, std::uint32_t queryCell,
            const nlohmann::json& collision, bool nativeClick) {
        std::scoped_lock lock(mutex_);
        Configure();
        if (epoch != selectionEpoch_ || session_.Loading() || !PlayerReady() || !VanillaConsoleOpen() ||
                batch_.Running() || (!session_.Enabled() && !highlightEnabled_ && !showInvisible_)) return;
        pickedGeometry_ = geometry; geometryCell_ = queryCell; geometryCollision_ = collision;
        // Our Pick wins: the engine's current pick is just the unfiltered nearest hit.
        if (nativeClick) { customPick_ = false; customReference_ = {}; }
        if (geometry) autoPrid_.Reset(); // Geometry is never a synthetic command target.
    }

    std::uint64_t Backend::SelectionEpoch() { std::scoped_lock lock(mutex_); Configure(); return selectionEpoch_; }
    void Backend::IntentionalSelection(std::uint64_t epoch, RE::ObjectRefHandle handle) {
        std::scoped_lock lock(mutex_);
        Configure();
        if (!autoPridEnabled_) { autoPrid_.Reset(); return; }
        const auto reference = handle.get();
        auto* cell = reference ? reference->GetParentCell() : nullptr;
        const bool valid = reference && !reference->IsDeleted() && !reference->IsDisabled() && cell && cell->IsAttached();
        const auto target = RE::Console::GetPickRef().get();
        if (autoPrid_.NeedsTarget(true, selectionEpoch_, epoch, VanillaConsoleOpen() && !suppressUntilNativeCloses_, !session_.Loading() && PlayerReady(),
                batch_.Running(), valid, valid ? reference->GetFormID() : 0, target ? target->GetFormID() : 0)) {
            const auto menu = RE::UI::GetSingleton()->GetMenu<RE::Console>();
            if (menu) menu->SetCurrentPickREFR(&handle);
        }
    }

    nlohmann::json Backend::HandleAction(const nlohmann::json& request, bool userEntered) {
        std::scoped_lock lock(mutex_);
        Configure();
        session_.SetReady(session_.Enabled() && PlayerReady());
        const auto action = request.value("action", "");
        const auto generation = request.value("generation", std::uint64_t{0});
        bool success = false;
        const auto rejectedMessage = i18n::Text("Console action rejected: disabled, unavailable or stale session");
        std::string message = rejectedMessage;
        nlohmann::json result{{"action", action}, {"queued", false}};
        if (action == "consoleRelease" && generation != session_.Generation()) {
            success = true;
            message = i18n::Text("Console session already released");
        } else if (session_.Enabled() && generation == session_.Generation()) {
            if (action == "consoleOpen") {
                success = session_.Open();
                if (success) { LoadCommands(); session_.ObserveBuffer(NativeBuffer()); }
            } else if (action == "consoleClose") {
                session_.Close();
                ++selectionEpoch_;
                autoPrid_.Reset();
                pickedGeometry_.reset(); geometryCollision_ = nullptr; customPick_ = false; customReference_ = {};
                CancelBatch("console closed");
                suppressUntilNativeCloses_ = true;
                nativeClosing_ = true;
                ReleaseClient(true);
                success = true;
            } else if (action == "consoleRelease") {
                session_.Close(); ++selectionEpoch_; autoPrid_.Reset(); pickedGeometry_.reset(); geometryCollision_ = nullptr; customPick_ = false; customReference_ = {}; CancelBatch("console lost focus"); suppressUntilNativeCloses_ = true; ReleaseClient(false); success = true;
            } else if (action == "consoleClear" && session_.IsOpen()) {
                session_.ClearOutput(); success = true;
            } else if (action == "consolePick" && session_.IsOpen() && session_.Ready()) {
                success = Pick(request.value("x", -1.0F), request.value("y", -1.0F), request.value("cycle", false), request.value("keep", false));
            } else if (action.starts_with("consolePreset") && session_.IsOpen()) {
                result = DevToolsService::Get().ManageCommandPresets(request);
                result["generation"] = session_.Generation();
                ui::Model::Get().Set(ui::Channel::Commands, DevToolsService::Get().BuildCommandCatalog());
                Publish();
                return result;
            } else if (action == "consoleSetInput") {
                success = session_.SetInput(generation, request.value("text", ""));
            } else if (action == "consoleHistory") {
                success = session_.Navigate(generation, request.value("direction", 0));
            } else if (action == "consoleComplete" && session_.IsOpen() && session_.Ready()) {
                LoadCommands();
                const auto input = request.value("text", session_.Input());
                const auto caret = request.value("caret", input.size());
                result["completions"] = nlohmann::json::array();
                for (const auto& completion : Complete(commands_, input, caret)) {
                    result["completions"].push_back({{"text", completion.text}, {"name", completion.name},
                        {"help", completion.help}, {"usage", completion.usage}, {"referenceRequired", completion.referenceRequired}});
                }
                success = true;
            } else if (action == "consoleSubmit") {
                if (batch_.Running()) {
                    result["success"] = false; result["message"] = i18n::Text("Cancel or finish the current batch before submitting another command");
                    REX::WARN("FusionTools console submit rejected while a batch runs: {} ({})",
                        request.value("command", session_.Input()), SessionState());
                    return result;
                }
                const auto previousHistory = session_.History();
                const auto submitted = request.value("command", session_.Input());
                if (HasFormatCode(submitted)) {
                    message = i18n::Text("Commands cannot contain %, which the game console reads as a format code");
                } else if (auto command = session_.Submit(generation, request.value("requestID", std::uint64_t{0}), submitted, userEntered)) {
                    if (session_.History() != previousHistory) {
                        auto& history = DevToolsService::UserConsoleHistory();
                        history.Save(session_.History());
                        historyError_ = history.Error();
                    }
                    REX::INFO("FusionTools console submit: {}", *command);
                    RE::Console::ExecuteCommand(command->c_str());
                    success = true;
                    result["queued"] = true;
                    message = i18n::Text("Submitted to the game console; native output will show the result");
                }
            } else if (action == "consoleBatch" && session_.IsOpen() && session_.Ready()) {
                auto parsed = ParseBatch(request.value("text", ""));
                if (!parsed.error.empty()) message = parsed.error;
                else if (batch_.Running()) message = i18n::Text("A batch is already running");
                else if (session_.ReserveRequest(generation, request.value("requestID", std::uint64_t{0}))) {
                    success = batch_.Start(generation, std::move(parsed.commands));
                    message = i18n::Text("Batch queued; commands run in order. Native output does not guarantee success.");
                    result["queued"] = success;
                }
            } else if (action == "consoleBatchDraft" && session_.IsOpen()) {
                const auto text = request.value("text", "");
                if (text.size() <= 131072 && text.find('\0') == std::string::npos) { batchDraft_ = text; success = true; }
            } else if (action == "consoleCancelBatch" && session_.IsOpen()) {
                CancelBatch("user cancelled"); success = true; message = i18n::Text("Unstarted commands cancelled; submitted commands may have game effects");
            }
        }
        if (success && message == rejectedMessage) message = i18n::Text("Console session updated");
        if (!success) {
            REX::WARN("FusionTools console {} rejected: {} (request generation {}, {})", action, message, generation, SessionState());
            if (action == "consoleSubmit") REX::WARN("FusionTools console rejected command: {}", request.value("command", ""));
        } else if (!Chatty(action)) {
            REX::INFO("FusionTools console {}: {}", action, message);
        }
        result["success"] = success;
        result["message"] = message;
        result["generation"] = session_.Generation();
        Publish();
        LogSessionChange(action.c_str());
        return result;
    }
}
