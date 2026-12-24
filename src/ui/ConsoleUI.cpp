#include "ui/ConsoleUI.h"
#include "Hotkeys.h"
#include "ui/Post.h"
#include "ui/UiText.h"
#include "ui/Theme.h"
#include "ui/Widgets.h"
#include "ui/QuickSettings.h"
#include "ui/SelectionDetails.h"
#include "console/ConsoleLayout.h"
#include "fusionui/Paths.h"
#include "fusionui/Common.h"

#include <imgui.h>
#include <imgui_internal.h>
#include <cstring>
#include <cstdio>
#include <format>
#ifdef FUSIONTOOLS_PREVIEW
#include "../../preview/ConsolePreview.h"
#else
#include "console/ConsoleBackend.h"
#include "fusionui/Tasks.h"
#endif

namespace fusiontools::ui {
#ifdef FUSIONTOOLS_PREVIEW
    namespace { std::string previewClipboard; bool previewControl = false, previewNativeClipboard = false, previewModifierFix = true; float previewTextScale = 0; }
    void ConsoleUI::SetPreviewClipboard(std::string text) { previewClipboard = std::move(text); }
    const std::string& ConsoleUI::PreviewClipboard() { return previewClipboard; }
    void ConsoleUI::SetPreviewControl(bool held) { previewControl = held; }
    void ConsoleUI::SetPreviewNativeClipboard(bool enabled) { previewNativeClipboard = enabled; }
    void ConsoleUI::SetPreviewModifierFix(bool enabled) { previewModifierFix = enabled; }
    void ConsoleUI::SetPreviewTextScale(float scale) { previewTextScale = scale; }
#endif
    ConsoleUI& ConsoleUI::Get() { static ConsoleUI instance; return instance; }
    void ConsoleUI::Register() {
        fusionui::ClientOptions options{"FusionToolsConsole", true, false, true};
        options.capturesCharacters = true; // The vanilla console stays open, hidden, underneath.
        options.showsOverPauseMenu = true; // as the vanilla console does (kConsole depth)
        fusionui::Register(*this, options);
    }
    void ConsoleUI::OnContextCreated(const fusionui::FrameContext&) {
        theme::LoadFonts(fusionui::AssetDir() / "fonts");
#ifdef FUSIONTOOLS_PREVIEW
        if (previewTextScale > 0) { auto appearance = theme::CurrentAppearance(); appearance.textScale = previewTextScale; theme::SetAppearance(appearance, false); }
#endif
        InstallInput(nativeInput_);
    }
    void ConsoleUI::InstallInput(ConsoleInput& input) {
#ifdef FUSIONTOOLS_PREVIEW
        input.Install(previewNativeClipboard, previewModifierFix);
        if (!previewNativeClipboard) {
            ImGui::GetPlatformIO().Platform_GetClipboardTextFn = [](ImGuiContext*) { return previewClipboard.c_str(); };
            ImGui::GetPlatformIO().Platform_SetClipboardTextFn = [](ImGuiContext*, const char* text) { previewClipboard = text; };
        }
        if (previewControl) ImGui::GetIO().AddKeyEvent(ImGuiKey_LeftCtrl, true);
#else
        input.Install();
#endif
    }
    void ConsoleUI::OnFocusChanged(bool focused) {
        if (focused) { closeArmed_ = false; closeRequested_ = false; focusInput_ = true; }
        else if (generation_.load()) { nativeInput_.Reset(); if (!closeRequested_) Send("consoleRelease"); }
    }
    void ConsoleUI::Send(const char* action, nlohmann::json fields) {
        fields["action"] = action;
        fields["generation"] = generation_.load();
        Post(std::move(fields));
    }
    void ConsoleUI::Submit() {
        if (!input_[0]) return;
        Run(input_.data());
        input_[0] = '\0';
        editor_.Edited("", 0);
        focusInput_ = true;
    }
    void ConsoleUI::Run(std::string command) {
        nlohmann::json request{{"action", "consoleSubmit"}, {"generation", generation_.load()},
            {"command", std::move(command)}, {"requestID", ++requestID_}};
#ifdef FUSIONTOOLS_PREVIEW
        Post(std::move(request));
#else
        // Provenance stays outside JSON so automated actions cannot opt into user history.
        fusionui::QueueGameTask([request = std::move(request)] {
            try {
                Model::Get().AddResult(console::Backend::Get().HandleAction(request, true));
            } catch (const std::exception& error) {
                REX::WARN("FusionTools console submit failed: {}", error.what());
            }
        });
#endif
    }
    void ConsoleUI::DrawSelectionMenu(const nlohmann::json& selection) {
        if (!ImGui::BeginPopup("##selectionMenu")) return;
        const auto id = selection.value("referenceID", "");
        if (id.empty() || !selection.value("valid", false)) {
            ImGui::TextDisabled("%s", i18n::Text("Nothing selected").c_str());
        } else {
            ImGui::TextDisabled("%s  %s", id.c_str(), selection.value("name", "").c_str());
            ImGui::Separator();
            if (ImGui::MenuItem(i18n::Text("Disable").c_str())) Run(id + ".disable");
            if (ImGui::MenuItem(i18n::Text("Enable").c_str())) Run(id + ".enable");
            if (ImGui::MenuItem(i18n::Text("Move to player").c_str())) Run(id + ".moveto player");
            if (ImGui::MenuItem(i18n::Text("Move player here").c_str())) Run("player.moveto " + id);
            ImGui::Separator();
            if (ImGui::MenuItem(i18n::Text("Copy reference ID").c_str())) ImGui::SetClipboardText(id.c_str());
            const auto base = SelectionField(selection.value("base", nlohmann::json::object()), "formID");
            if (ImGui::MenuItem(i18n::Text("Copy base ID").c_str())) ImGui::SetClipboardText(base.c_str());
            if (ImGui::MenuItem(i18n::Text("Copy details").c_str())) ImGui::SetClipboardText(SelectionDetailsText(selection).c_str());
        }
        ImGui::EndPopup();
    }
    int ConsoleUI::InputCallback(ImGuiInputTextCallbackData* data) {
        auto& view = *static_cast<ConsoleUI*>(data->UserData);
        auto& editor = view.editor_;
        // Keyboard focus selects the whole field, so a row click re-places the caret once the input is active.
        if (view.restoreCaret_ && data->EventFlag == ImGuiInputTextFlags_CallbackAlways) {
            view.restoreCaret_ = false;
            data->CursorPos = data->SelectionStart = data->SelectionEnd = static_cast<int>(editor.caret);
        }
        editor.Edited(std::string(data->Buf, static_cast<std::size_t>(data->BufTextLen)), static_cast<std::size_t>(data->CursorPos));
        bool replace = false;
        if (data->EventFlag == ImGuiInputTextFlags_CallbackCompletion) replace = editor.CompleteSelected();
        else if (data->EventFlag == ImGuiInputTextFlags_CallbackHistory) {
            const auto matches = editor.Matches();
            const bool useHistory = !ImGui::GetIO().KeyCtrl || matches.empty();
            const int direction = data->EventKey == ImGuiKey_UpArrow ? -1 : 1;
            if (useHistory) replace = editor.History(direction);
            else editor.selected = (editor.selected + direction + static_cast<int>(matches.size())) % static_cast<int>(matches.size());
        }
        if (replace && editor.text.size() < view.input_.size()) {
            data->DeleteChars(0, data->BufTextLen);
            data->InsertChars(0, editor.text.c_str());
            data->CursorPos = data->SelectionStart = data->SelectionEnd = static_cast<int>(editor.caret);
        }
        return 0;
    }

    void ConsoleUI::Draw(const fusionui::FrameContext& frame) {
#ifdef FUSIONTOOLS_PREVIEW
        consolepreview::Tick(frame.deltaSeconds);
#endif
        const auto snapshot = Model::Get().Get(Channel::ConsoleSession);
        if (!snapshot || !snapshot->value("enabled", false) || !snapshot->value("open", false)) {
            fusionui::Close(*this);
            return;
        }
        const auto& state = *snapshot;
        const auto generation = state.value("generation", std::uint64_t{0});
        if (generation != generation_.load()) {
#ifdef FUSIONTOOLS_PREVIEW
            if (generation_.load()) { ImGui::GetIO().ClearInputKeys(); nativeInput_.Reset(); }
#endif
            generation_.store(generation);
            inspectedRef_.clear();
            completionSelection_ = -1; completionText_.clear();
            requestID_ = 0; closeRequested_ = false; closeArmed_ = false; focusInput_ = true;
            batchMode_ = false; batchInput_[0] = '\0';
            presetOriginal_ = nullptr; presetPendingLoad_ = nullptr; presetBaseline_ = nullptr; presetName_[0] = presetText_[0] = '\0'; presetDelete_ = false;
            presetResultSerial_ = Model::Get().LastResult().serial;
            heightRatio_ = console::HeightRatio(state.value("heightRatio", 0.45F));
            editor_.Edited(state.value("input", ""), state.value("input", "").size());
            editor_.historyIndex = editor_.history.size(); editor_.draft.clear();
            std::snprintf(input_.data(), input_.size(), "%s", editor_.text.c_str());
        }
        if (seen_ != snapshot) {
            seen_ = snapshot;
            const auto history = state.value("history", std::vector<std::string>{});
            if (history != editor_.history) { editor_.history = history; editor_.historyIndex = history.size(); editor_.draft.clear(); }
            const auto arguments = state.value("argumentCompletions", nlohmann::json::object());
            argumentInput_ = arguments.value("input", "");
            argumentMatches_.clear();
            for (const auto& entry : arguments.value("items", nlohmann::json::array())) {
                argumentMatches_.push_back({entry.value("text", ""), entry.value("name", ""), entry.value("help", ""),
                    entry.value("usage", ""), false, true});
            }
        }
        if (const auto commands = Model::Get().Get(Channel::ConsoleCommands); commands && commands != commandsSeen_) {
            commandsSeen_ = commands;
            editor_.commands.clear();
            for (const auto& entry : *commands) {
                editor_.commands.push_back({entry.value("name", ""), entry.value("alias", ""), entry.value("help", ""),
                    entry.value("usage", ""), entry.value("referenceRequired", false)});
            }
        }
        const auto outputSnapshot = Model::Get().Get(Channel::ConsoleOutput);
        static const auto noOutput = nlohmann::json::array();
        const auto& output = outputSnapshot ? *outputSnapshot : noOutput;
        // Matches computed for an older line would complete the wrong word.
        editor_.arguments = argumentInput_ == editor_.text ? argumentMatches_ : std::vector<console::Completion>{};
        theme::Apply(fusionui::common::UiScale());
        const bool hidden = state.value("hidden", false);
        if (hidden && !wasHidden_) {
            // An unseen popup or filter box would swallow the typed tm that brings the console back.
            ImGui::ClosePopupsOverWindow(nullptr, false);
            focusInput_ = true; selectionMenuPending_ = false;
        }
        wasHidden_ = hidden;
        const bool popupOpen = ImGui::IsPopupOpen("", ImGuiPopupFlags_AnyPopupId | ImGuiPopupFlags_AnyPopupLevel);
        const bool escapeAllowed = !popupOpen && !popupWasOpen_;
        popupWasOpen_ = popupOpen;
        if (filterActive_ && ImGui::IsKeyPressed(ImGuiKey_Escape, false)) { filter_[0] = '\0'; filterOpen_ = false; focusInput_ = true; closeArmed_ = false; }
        if (fusionui::keys::HotkeyPressed(hotkeys::kProvider, hotkeys::kConsoleFilter.id)) { filterOpen_ = true; focusFilter_ = true; }
        if (!ImGui::IsKeyDown(ImGuiKey_GraveAccent) && !ImGui::IsKeyDown(ImGuiKey_Escape)) closeArmed_ = true;
        if (!closeRequested_ && closeArmed_ && (ImGui::IsKeyPressed(ImGuiKey_GraveAccent, false) ||
                (escapeAllowed && ImGui::IsKeyPressed(ImGuiKey_Escape, false)) || ImGui::IsKeyPressed(ImGuiKey_GamepadFaceRight, false))) {
            closeRequested_ = true; Send("consoleClose"); fusionui::Close(*this); return;
        }
        ImGui::PushFont(theme::CurrentFonts().mono, theme::Px(theme::MonoSize));
        const auto layout = console::BottomLayout(frame.height, theme::Scale(), heightRatio_, batchMode_);
        ImGui::SetNextWindowPos({0, layout.top}, ImGuiCond_Always);
        ImGui::SetNextWindowSize({std::max(std::min(frame.width, theme::Px(640)), frame.width / 2), layout.height}, ImGuiCond_Always);
        ImGui::SetNextWindowBgAlpha(std::min(0.90F, theme::CurrentAppearance().backgroundOpacity));
        ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, 0);
        // Focus is moved to the input from code and arrows walk history, so ImGui's keyboard-nav frame would sit on it permanently.
        ImGui::PushStyleColor(ImGuiCol_NavCursor, IM_COL32(0, 0, 0, 0));
        ImVec2 consolePosition{}, consoleSize{}, outputMin{}, outputMax{};
#ifdef FUSIONTOOLS_PREVIEW
        nlohmann::json controls = nlohmann::json::object();
        const auto recordControl = [&](const char* id) { const auto a = ImGui::GetItemRectMin(), b = ImGui::GetItemRectMax();
            controls[id] = {a.x, a.y, b.x - a.x, b.y - a.y}; };
#endif
        bool hovered = false;
        if (ImGui::Begin("Fusion Console", nullptr, ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoSavedSettings |
                ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse)) {
            consolePosition = ImGui::GetWindowPos(); consoleSize = ImGui::GetWindowSize();
            hovered = ImGui::IsWindowHovered(ImGuiHoveredFlags_RootAndChildWindows | ImGuiHoveredFlags_AllowWhenBlockedByActiveItem);
            ImGui::InvisibleButton("##consoleHeight", {ImGui::GetContentRegionAvail().x, theme::Px(4)});
            if (ImGui::IsItemHovered() || ImGui::IsItemActive()) ImGui::SetMouseCursor(ImGuiMouseCursor_ResizeNS);
            if (ImGui::IsItemActive() && ImGui::IsMouseDragging(ImGuiMouseButton_Left, 0)) {
                heightDragging_ = true;
                heightRatio_ = console::HeightRatio((frame.height - ImGui::GetMousePos().y) / frame.height);
            }
            if (heightDragging_ && !ImGui::IsMouseDown(ImGuiMouseButton_Left)) {
                heightDragging_ = false;
                Post("setConsoleHeightRatio", {{"ratio", heightRatio_}});
            }
            const auto& target = w::Obj(state, "commandTarget");
            const auto& batch = w::Obj(state, "batch");
            const bool batchRunning = batch.value("running", false);
            // A cancelled batch stays open for editing.
            if (batchWasRunning_ && !batchRunning && !batch.value("cancelled", false)) { batchMode_ = false; focusInput_ = true; }
            batchWasRunning_ = batchRunning;
            ImGui::PushFont(theme::CurrentFonts().body, theme::Px(theme::SmallSize));
            const float rail = ImGui::GetFrameHeight() + ImGui::GetStyle().ItemSpacing.x * 2;
            ImGui::PopFont();
            ImGui::BeginChild("##consoleMain", {-rail, 0}, ImGuiChildFlags_None, ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);
            ImGui::PushFont(theme::CurrentFonts().body, theme::Px(theme::SmallSize));
            const auto& selection = w::Obj(state, "selection");
            if (selection.value("valid", false) || selection.value("geometryHit", false)) {
                if (w::Icon("copyObject", icon::Copy, i18n::Text("Copy these fields").c_str())) ImGui::SetClipboardText(SelectionHeaderText(selection).c_str());
#ifdef FUSIONTOOLS_PREVIEW
                recordControl("copyObject");
#endif
                ImGui::SameLine(0, theme::Px(2));
                if (w::Icon("copyReport", icon::Note, i18n::Text("Copy the full report (JSON)").c_str()))
                    ImGui::SetClipboardText(selection.dump(2, ' ', false, nlohmann::json::error_handler_t::replace).c_str());
                ImGui::SameLine();
                const auto kind = selection.value("hiddenKind", "");
                ImGui::TextColored(theme::Vec(theme::Text), "%s%s%s%s", selection.value("name", "").c_str(),
                    kind.empty() ? "" : "  (", kind.c_str(), kind.empty() ? "" : ")");
                if (ImGui::IsItemClicked(ImGuiMouseButton_Right)) ImGui::OpenPopup("##selectionMenu");
                if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s", i18n::Text("Right-click for actions").c_str());
                ImGui::SameLine(0, theme::Px(12));
                if (selection.value("geometryHit", false)) {
                    ImGui::TextDisabled("%s  |  %s", selection.value("geometryType", "unavailable").c_str(), selection.value("mapping", "unresolved").c_str());
                } else {
                    const auto reference = selection.value("reference", nlohmann::json::object());
                    const auto base = selection.value("base", nlohmann::json::object());
                    const auto copyLink = [](const char* label, const std::string& id) {
                        ImGui::TextDisabled("%s", label); ImGui::SameLine(0, theme::Px(4));
                        ImGui::PushID(label);
                        if (ImGui::TextLink(id.c_str())) ImGui::SetClipboardText(id.c_str());
                        ImGui::PopID();
                        if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s", i18n::Format("Copy {}", id).c_str());
                        ImGui::SameLine(0, theme::Px(8));
                    };
                    copyLink("REF", SelectionField(reference, "formID"));
                    copyLink("BASE", SelectionField(base, "formID"));
                    ImGui::TextDisabled("%s  %s", SelectionField(base, "editorID").c_str(), PluginLabel(base, SelectionField(base, "plugin")).c_str());
                    if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s\n%s", SelectionMetadataRow(selection, "reference").c_str(),
                        SelectionMetadataRow(selection, "base").c_str());
                }
                ImGui::SameLine(0, theme::Px(16));
            } else {
                ImGui::AlignTextToFramePadding();
                ImGui::TextDisabled("%s", i18n::Text("Click to select  |  Alt+click: next stacked object  |  Right-click: actions").c_str());
                ImGui::SameLine(0, theme::Px(16));
            }
            const auto targetID = target.value("referenceID", "");
            if (!targetID.empty() && targetID != selection.value("referenceID", "")) {
                ImGui::TextDisabled("%s %s %s", icon::Target, targetID.c_str(), target.value("name", "").c_str());
                ImGui::SameLine(0, theme::Px(16));
            }
            if (state.value("autoPRID", false)) { ImGui::TextColored(theme::Vec(theme::Muted), "%s", i18n::Text("Auto PRID").c_str()); ImGui::SameLine(0, theme::Px(16)); }
            if (filterOpen_ || filter_[0]) {
                ImGui::SetNextItemWidth(theme::Px(180));
                if (focusFilter_) { ImGui::SetKeyboardFocusHere(); focusFilter_ = false; }
                ImGui::InputTextWithHint("##consoleFilter", i18n::Text("Filter output (Esc clears)").c_str(), filter_.data(), filter_.size());
                filterActive_ = ImGui::IsItemActive();
                ImGui::SameLine(0, theme::Px(16));
            } else filterActive_ = false;
            if (selectionMenuPending_) { selectionMenuPending_ = false; ImGui::OpenPopup("##selectionMenu"); }
            DrawSelectionMenu(selection);
            if (batchRunning) {
                ImGui::TextColored(theme::Vec(theme::Accent), "%s", i18n::Format("Batch {}/{}", batch.value("submitted", std::size_t{0}),
                    w::Arr(batch, "entries").size()).c_str());
                ImGui::SameLine();
            }
            ImGui::NewLine();
            const auto last = Model::Get().LastResult().json;
            if (!state.value("historyError", "").empty()) ImGui::TextColored(theme::Vec(theme::Error), "%s", i18n::Format("History: {}", state["historyError"].get_ref<const std::string&>()).c_str());
            if (last && last->value("action", "").starts_with("console") && !last->value("success", true)) {
                ImGui::TextColored(theme::Vec(theme::Error), "%s", last->value("message", i18n::Text("Console action rejected")).c_str());
            }
            ImGui::PopFont();
            ImGui::Separator();
            if (ImGui::BeginChild("##consoleOutput", {0, -layout.footer}, ImGuiChildFlags_None, ImGuiWindowFlags_HorizontalScrollbar)) {
                const bool atBottom = ImGui::GetScrollY() >= ImGui::GetScrollMaxY() - theme::Px(6);
                std::uint64_t serial = 0;
                const auto needle = console::Fold(filter_.data());
                for (const auto& line : output) {
                    const auto kind = line.value("kind", "output");
                    const auto& result = w::Arr(line, "result");
                    // Publish writes every result as a string.
                    const auto text = [](const nlohmann::json& r) -> const std::string& { return r.get_ref<const std::string&>(); };
                    if (!needle.empty() && !console::Fold(line.value("text", "")).contains(needle) &&
                        std::ranges::none_of(result, [&](const nlohmann::json& r) { return console::Fold(text(r)).contains(needle); })) continue;
                    const auto resultColor = theme::Vec(line.value("error", false) ? theme::Error : theme::Text);
                    const auto lineSerial = line.value("serial", std::uint64_t{0});
                    ImGui::BeginGroup();
                    ImGui::PushStyleColor(ImGuiCol_Text, theme::Vec(kind == "error" ? theme::Error : kind == "command" ? theme::Accent : theme::Text));
                    ImGui::TextUnformatted(line.value("text", "").c_str());
                    ImGui::PopStyleColor();
                    for (std::size_t i = 0; i < result.size(); ++i) {
                        if (i == 0) { ImGui::SameLine(0, 0); ImGui::TextDisabled(" -> "); ImGui::SameLine(0, 0); }
                        else ImGui::Indent(theme::Px(24));
                        ImGui::PushStyleColor(ImGuiCol_Text, resultColor);
                        ImGui::TextUnformatted(text(result[i]).c_str());
                        ImGui::PopStyleColor();
                        if (i != 0) ImGui::Unindent(theme::Px(24));
                    }
                    ImGui::EndGroup();
                    if (ImGui::IsItemHovered()) {
                        ImGui::GetWindowDrawList()->AddRectFilled(ImGui::GetItemRectMin(), {ImGui::GetWindowPos().x + ImGui::GetWindowWidth(),
                            ImGui::GetItemRectMax().y}, (theme::Accent & 0x00FFFFFF) | 0x1E000000);
                        if (ImGui::IsMouseClicked(ImGuiMouseButton_Left)) {
                            std::string copy = line.value("text", "");
                            for (std::size_t i = 0; i < result.size(); ++i) copy += (i == 0 ? " -> " : "\n    ") + text(result[i]);
                            ImGui::SetClipboardText(copy.c_str());
                            copiedLine_ = lineSerial; focusInput_ = true;
                        }
                        ImGui::SetTooltip("%s", (copiedLine_ == lineSerial ? i18n::Text("Copied") : i18n::Text("Click to copy this line")).c_str());
                    } else if (copiedLine_ == lineSerial) copiedLine_ = 0;
                    // Results attach to an existing line, so the scroll key must change when they grow.
                    serial = line.value("serial", std::uint64_t{0}) * 4096 + result.size();
                }
                const auto pending = state.value("pendingOutput", "");
                if (!pending.empty() && needle.empty()) ImGui::TextUnformatted(pending.c_str());
                if (serial != outputSerial_ && atBottom) ImGui::SetScrollHereY(1);
                outputSerial_ = serial;
            }
            ImGui::EndChild();
            outputMin = ImGui::GetItemRectMin(); outputMax = ImGui::GetItemRectMax();
            const auto matches = editor_.Matches();
            const auto* active = console::ActiveCommand(editor_.commands, editor_.text, editor_.caret);
            const float rowHeight = ImGui::GetTextLineHeightWithSpacing();
            const float completionHeight = std::min(rowHeight * static_cast<float>(std::min<std::size_t>(matches.size(), 8) + (active ? 2 : 1)) + theme::Px(12),
                outputMax.y - outputMin.y);
            if (!batchMode_ && (!matches.empty() || active) && !closeRequested_ && completionHeight >= rowHeight * 2 &&
                    !ImGui::IsPopupOpen("", ImGuiPopupFlags_AnyPopupId | ImGuiPopupFlags_AnyPopupLevel)) {
                const auto resume = ImGui::GetCursorScreenPos();
                ImGui::SetCursorScreenPos({outputMin.x, outputMax.y - completionHeight});
                auto background = ImGui::GetStyleColorVec4(ImGuiCol_WindowBg);
                background.w = 0.97F;
                ImGui::PushStyleColor(ImGuiCol_ChildBg, background);
                ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, {theme::Px(6), theme::Px(6)});
                if (ImGui::BeginChild("##consoleCompletions", {outputMax.x - outputMin.x, completionHeight}, ImGuiChildFlags_AlwaysUseWindowPadding, ImGuiWindowFlags_NoScrollbar)) {
                    const bool followSelection = completionSelection_ != editor_.selected || completionText_ != editor_.text;
                    completionSelection_ = editor_.selected; completionText_ = editor_.text;
                    if (active) ImGui::TextColored(theme::Vec(theme::Accent), "%s", active->usage.c_str());
                    ImGui::BeginChild("##completionRows", {0, matches.empty() ? 1.0F : -rowHeight});
                    for (std::size_t i = 0; i < matches.size(); ++i) {
                        const auto& match = matches[i];
                        ImGui::PushID(static_cast<int>(i));
                        ImGui::PushStyleColor(ImGuiCol_Text, theme::Vec(theme::Accent));
                        const bool picked = ImGui::Selectable(match.name.c_str(), static_cast<int>(i) == editor_.selected, ImGuiSelectableFlags_AllowOverlap);
                        ImGui::PopStyleColor();
                        if (picked) {
                            editor_.selected = static_cast<int>(i); editor_.CompleteSelected(); restoreCaret_ = true;
                            std::snprintf(input_.data(), input_.size(), "%s", editor_.text.c_str()); focusInput_ = true;
                            Send("consoleSetInput", {{"text", input_.data()}});
                        }
                        const auto usage = match.usage.size() > match.name.size() ? match.usage.substr(match.name.size()) : std::string{};
                        ImGui::SameLine(0, 0); ImGui::TextUnformatted(usage.c_str());
                        if (!match.help.empty()) { ImGui::SameLine(0, theme::Px(16)); ImGui::TextDisabled("%s", match.help.c_str()); }
                        if (followSelection && static_cast<int>(i) == editor_.selected) ImGui::SetScrollHereY(0.5F);
                        ImGui::PopID();
                    }
                    ImGui::EndChild();
                    ImGui::TextDisabled("%s", (matches.empty() ? active->help : i18n::Text("Tab complete  |  Ctrl+Up/Down pick  |  Up/Down history  |  Enter run")).c_str());
                }
                ImGui::EndChild();
                ImGui::PopStyleVar();
                ImGui::PopStyleColor();
                ImGui::SetCursorScreenPos(resume);
            }
            if (batchMode_) {
                if (ImGui::InputTextMultiline("##consoleBatch", batchInput_.data(), batchInput_.size(), {-1, layout.editor}))
                    Send("consoleBatchDraft", {{"text", batchInput_.data()}});
                FocusConsoleInput(focusInput_);
#ifdef FUSIONTOOLS_PREVIEW
                recordControl("input");
#endif
                ImGui::PushFont(theme::CurrentFonts().body, theme::Px(theme::SmallSize));
                if (w::Icon("run", icon::Play, i18n::Text("Run batch").c_str())) Send("consoleBatch", {{"text", batchInput_.data()}, {"requestID", ++requestID_}});
#ifdef FUSIONTOOLS_PREVIEW
                recordControl("run");
#endif
                ImGui::SameLine();
                if (w::Icon("cancelBatch", icon::Close, i18n::Text("Cancel unstarted commands").c_str(), false, batchRunning)) Send("consoleCancelBatch");
#ifdef FUSIONTOOLS_PREVIEW
                recordControl("cancel");
#endif
                ImGui::SameLine();
                if (w::Icon("paste", icon::Note, i18n::Text("Paste from clipboard (does not run)").c_str())) {
                    const auto* text = ImGui::GetClipboardText();
                    if (text && std::strlen(text) < batchInput_.size()) {
                        std::snprintf(batchInput_.data(), batchInput_.size(), "%s", text);
                        Send("consoleBatchDraft", {{"text", batchInput_.data()}});
                    }
                    else Model::Get().AddResult({{"action", "consoleBatch"}, {"success", false}, {"message", text || nativeInput_.clipboardTooLong ?
                        i18n::Text("Paste exceeds the 128 KiB batch limit") : i18n::Text("The clipboard holds no text that can be pasted")}});
                }
#ifdef FUSIONTOOLS_PREVIEW
                recordControl("paste");
#endif
                ImGui::SameLine();
                ImGui::AlignTextToFramePadding();
                ImGui::TextDisabled("%s", i18n::Text("One command per line. Max 256 commands, 512 bytes each.").c_str());
                ImGui::PopFont();
            } else {
                ImGui::AlignTextToFramePadding();
                ImGui::TextColored(theme::Vec(theme::Accent), ">");
                ImGui::SameLine();
                ImGui::SetNextItemWidth(std::max(100.0F, ImGui::GetContentRegionAvail().x - ImGui::GetFrameHeight() - ImGui::GetStyle().ItemSpacing.x));
                const bool entered = ImGui::InputTextWithHint("##consoleCommand", i18n::Text("Enter a console command...").c_str(), input_.data(), input_.size(),
                    ImGuiInputTextFlags_EnterReturnsTrue | ImGuiInputTextFlags_CallbackCompletion |
                    ImGuiInputTextFlags_CallbackHistory | ImGuiInputTextFlags_CallbackAlways, InputCallback, this);
                FocusConsoleInput(focusInput_);
#ifdef FUSIONTOOLS_PREVIEW
                recordControl("input");
#endif
                const bool pastePressed = ImGui::IsItemActive() && ImGui::GetIO().KeyCtrl && ImGui::IsKeyPressed(ImGuiKey_V, false);
                const auto* clipboard = pastePressed ? ImGui::GetClipboardText() : nullptr;
                const bool multilinePaste = clipboard && std::strpbrk(clipboard, "\r\n");
                if (multilinePaste && std::strlen(clipboard) < batchInput_.size()) {
                    std::snprintf(batchInput_.data(), batchInput_.size(), "%s", clipboard);
                    batchMode_ = true; focusInput_ = true; input_[0] = '\0'; editor_.Edited("", 0);
                    Send("consoleSetInput", {{"text", ""}});
                    Send("consoleBatchDraft", {{"text", batchInput_.data()}});
                } else if (multilinePaste) {
                    input_[0] = '\0'; editor_.Edited("", 0);
                    Model::Get().AddResult({{"action", "consoleBatch"}, {"success", false}, {"message", i18n::Text("Paste exceeds the 128 KiB batch limit")}});
                } else if (ImGui::IsItemEdited()) Send("consoleSetInput", {{"text", input_.data()}});
                ImGui::SameLine();
                ImGui::PushFont(theme::CurrentFonts().body, theme::Px(theme::SmallSize));
                const bool run = w::Icon("run", icon::Play, i18n::Text("Run (Enter)").c_str());
                ImGui::PopFont();
                if ((run || entered) && !multilinePaste) Submit();
#ifdef FUSIONTOOLS_PREVIEW
                recordControl("run");
#endif
            }
            ImGui::EndChild();
            ImGui::SameLine();
            ImGui::PushFont(theme::CurrentFonts().body, theme::Px(theme::SmallSize));
            ImGui::BeginGroup();
            ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, {ImGui::GetStyle().ItemSpacing.x, theme::Px(2)});
            if (w::Icon("batch", icon::Code, i18n::Text("Batch: many commands, one per line").c_str(), batchMode_)) { batchMode_ = !batchMode_; focusInput_ = true; }
#ifdef FUSIONTOOLS_PREVIEW
            recordControl("batch");
#endif
            if (w::Icon("presets", icon::Bookmark, i18n::Text("Command presets").c_str())) {
                if (!presetText_[0]) std::snprintf(presetText_.data(), presetText_.size(), "%s", batchMode_ ? batchInput_.data() : input_.data());
                if (presetBaseline_.is_null()) presetBaseline_ = {{"name", presetName_.data()}, {"command", presetText_.data()}};
                ImGui::OpenPopup("##consolePresets");
            }
#ifdef FUSIONTOOLS_PREVIEW
            recordControl("presets");
#endif
            if (w::Icon("copyOutput", icon::Copy, i18n::Text("Copy output").c_str())) {
                std::string text;
                for (const auto& line : output) {
                    text += line.value("text", "");
                    const auto result = line.value("result", std::vector<std::string>{});
                    for (std::size_t i = 0; i < result.size(); ++i) text += (i == 0 ? " -> " : "\n    ") + result[i];
                    text += "\n";
                }
                text += state.value("pendingOutput", "");
                ImGui::SetClipboardText(text.c_str());
            }
            const auto playerLocation = state.value("playerLocation", std::string{});
            if (w::Icon("copyLocation", icon::Person, i18n::Text("Copy player location").c_str(), false, !playerLocation.empty())) ImGui::SetClipboardText(playerLocation.c_str());
#ifdef FUSIONTOOLS_PREVIEW
            recordControl("copyLocation");
#endif
            if (w::Icon("filter", icon::Search, hotkeys::WithKey(i18n::Text("Filter output"), hotkeys::kConsoleFilter).c_str(), filterOpen_ || filter_[0])) {
                filterOpen_ = !(filterOpen_ || filter_[0]); filter_[0] = '\0'; focusFilter_ = filterOpen_; focusInput_ = !filterOpen_;
            }
            if (w::Icon("clear", icon::Trash, i18n::Text("Clear output").c_str())) Send("consoleClear");
            if (w::Icon("inspect", icon::Info, i18n::Text("Inspect the selection").c_str(), inspectOpen_)) { inspectOpen_ = !inspectOpen_; inspectedRef_.clear(); }
#ifdef FUSIONTOOLS_PREVIEW
            recordControl("inspect");
#endif
            w::QuickSettings("settings", quickSettings_, DrawQuickSettingsRows, i18n::Text("Quick settings").c_str(), 620);
#ifdef FUSIONTOOLS_PREVIEW
            recordControl("settings");
#endif
            if (w::Icon("close", icon::Close, i18n::Text("Close (~ or Esc)").c_str())) { closeRequested_ = true; Send("consoleClose"); fusionui::Close(*this); }
#ifdef FUSIONTOOLS_PREVIEW
            recordControl("close");
#endif
            ImGui::PopStyleVar();
            ImGui::EndGroup();
            ImGui::PopFont();
#ifdef FUSIONTOOLS_PREVIEW
            DrawPresets(frame, &controls);
#else
            DrawPresets(frame);
#endif
        }
        ImGui::End();
        if (inspectOpen_ && !closeRequested_) {
            const auto selection = state.value("selection", nlohmann::json::object());
            DrawInspector(frame, selection, consoleSize);
            hovered = hovered || ImGui::IsWindowHovered(ImGuiHoveredFlags_AnyWindow | ImGuiHoveredFlags_AllowWhenBlockedByActiveItem);
        }
        if (!hovered && !closeRequested_ && !ImGui::IsPopupOpen("", ImGuiPopupFlags_AnyPopupId | ImGuiPopupFlags_AnyPopupLevel) &&
                (ImGui::IsMouseClicked(ImGuiMouseButton_Left) || ImGui::IsMouseClicked(ImGuiMouseButton_Right))) {
            const auto mouse = ImGui::GetMousePos();
            const bool menu = !hidden && ImGui::IsMouseClicked(ImGuiMouseButton_Right);
            Send("consolePick", {{"x", mouse.x / frame.width}, {"y", mouse.y / frame.height},
                {"cycle", !menu && ImGui::GetIO().KeyAlt}, {"keep", menu}});
            selectionMenuPending_ = menu;
            focusInput_ = !menu;
        }
        ImGui::PopStyleColor(); ImGui::PopStyleVar(); ImGui::PopFont();
        if (hidden) {
            // The input keeps focus, so typed commands still run.
            for (auto* window : ImGui::GetCurrentContext()->Windows) window->Hidden = true;
            ImGui::GetIO().MouseDrawCursor = false;
        }
#ifdef FUSIONTOOLS_PREVIEW
        nlohmann::json windows = nlohmann::json::array();
        for (const auto* window : ImGui::GetCurrentContext()->Windows) if (window->Active && !window->Hidden) {
            windows.push_back({{"name", window->Name}, {"rect", {window->Pos.x, window->Pos.y, window->Size.x, window->Size.y}},
                {"scroll", window->Scroll.y}, {"scrollMax", window->ScrollMax.y}});
        }
        consolepreview::RecordLayout({{"viewport", {frame.width, frame.height}}, {"windows", windows},
            {"heightRatio", heightRatio_}, {"controls", controls},
            {"presetEditor", {{"name", presetName_.data()}, {"text", presetText_.data()}, {"original", presetOriginal_}}}});
#endif
    }

    void ConsoleUI::DrawInspector(const fusionui::FrameContext& frame, const nlohmann::json& selection, ImVec2 consoleSize) {
        const auto referenceID = selection.value("valid", false) ? selection.value("referenceID", "") : std::string{};
        if (referenceID != inspectedRef_) { inspectedRef_ = referenceID; if (!referenceID.empty()) Post("requestConsoleInspector", {{"formID", referenceID}}); }
        const bool beside = frame.width - consoleSize.x >= theme::Px(360);
        const float width = beside ? std::min(theme::Px(620), frame.width - consoleSize.x) : consoleSize.x;
        const float height = beside ? std::max(consoleSize.y, frame.height * 0.6F) : std::max(theme::Px(200), frame.height * 0.85F - consoleSize.y);
        ImGui::SetNextWindowPos(beside ? ImVec2{consoleSize.x, frame.height - height} : ImVec2{0, frame.height - consoleSize.y - height}, ImGuiCond_Always);
        ImGui::SetNextWindowSize({width, height}, ImGuiCond_Always);
        ImGui::SetNextWindowBgAlpha(std::min(0.90F, theme::CurrentAppearance().backgroundOpacity));
        if (!ImGui::Begin("Fusion Inspect", nullptr, ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoSavedSettings |
                ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoResize)) { ImGui::End(); return; }
        ImGui::PushFont(theme::CurrentFonts().body, theme::Px(theme::SmallSize));
        const auto snapshot = Model::Get().Get(Channel::ConsoleDetails);
        const auto& report = snapshot ? *snapshot : nlohmann::json::object();
        const auto reference = report.value("reference", nlohmann::json::object());
        const bool reportReady = !referenceID.empty() && report.value("success", false) && reference.value("formID", "") == referenceID;
        if (w::Icon("inspectRefresh", icon::Refresh, i18n::Text("Refresh").c_str(), false, !referenceID.empty())) Post("requestConsoleInspector", {{"formID", referenceID}});
        ImGui::SameLine();
        if (w::Icon("inspectCopy", icon::Copy, i18n::Text("Copy header fields").c_str(), false, reportReady)) {
            std::string text;
            for (const auto& [label, value] : InspectorHeaderRows(report)) text += std::format("{}: {}\n", label, value);
            ImGui::SetClipboardText(text.c_str());
        }
        ImGui::SameLine(0, theme::Px(2));
        if (w::Icon("inspectCopyReport", icon::Note, i18n::Text("Copy the full report (JSON)").c_str(), false, reportReady))
            ImGui::SetClipboardText(report.dump(2, ' ', false, nlohmann::json::error_handler_t::replace).c_str());
        ImGui::SameLine();
        if (w::Icon("inspectClose", icon::Close, i18n::Text("Close").c_str())) inspectOpen_ = false;
        ImGui::SameLine();
        ImGui::AlignTextToFramePadding();
        if (referenceID.empty()) {
            ImGui::TextDisabled("%s", i18n::Text("Select a reference to inspect it").c_str());
        } else if (!report.value("success", false)) {
            ImGui::TextDisabled("%s", report.value("message", i18n::Text("Loading...")).c_str());
        } else if (reference.value("formID", "") != referenceID) {
            ImGui::TextDisabled("%s", i18n::Text("Updating...").c_str());
        } else {
            ImGui::TextColored(theme::Vec(theme::Accent), "%s", FormName(reference).c_str());
            const auto actor = report.value("actor", nlohmann::json::object());
            if (ImGui::BeginTable("##inspectSummary", 2, ImGuiTableFlags_SizingFixedFit)) {
                for (const auto& [label, value] : InspectorHeaderRows(report)) {
                    ImGui::TableNextRow(); ImGui::TableNextColumn(); ImGui::TextDisabled("%s", i18n::Text(label).c_str());
                    ImGui::TableNextColumn(); ImGui::TextUnformatted(value.c_str());
                }
                ImGui::EndTable();
            }
            ImGui::SetNextItemWidth(-1);
            ImGui::InputTextWithHint("##inspectFilter", i18n::Text("Filter rows").c_str(), inspectFilter_.data(), inspectFilter_.size());
            const auto needle = console::Fold(inspectFilter_.data());
            const auto keep = [&](const nlohmann::json& form) {
                return needle.empty() || console::Fold(FormName(form)).contains(needle) || console::Fold(form.value("editorID", "")).contains(needle) ||
                    console::Fold(form.value("formID", "")).contains(needle);
            };
            const auto table = [&](const char* id, std::initializer_list<const char*> columns, const nlohmann::json& rows, auto cells) {
                if (!ImGui::BeginTable(id, static_cast<int>(columns.size()), ImGuiTableFlags_RowBg | ImGuiTableFlags_ScrollY |
                        ImGuiTableFlags_SizingStretchProp)) return;
                ImGui::TableSetupScrollFreeze(0, 1);
                for (const auto* column : columns) ImGui::TableSetupColumn(i18n::Text(column).c_str());
                ImGui::TableHeadersRow();
                for (const auto& form : rows) if (keep(form)) { ImGui::TableNextRow(); cells(form); }
                ImGui::EndTable();
            };
            const auto text = [](const std::string& value) { ImGui::TableNextColumn(); ImGui::TextUnformatted(value.c_str()); };
            const auto tab = [](const char* label, std::size_t count) {
                return ImGui::BeginTabItem(std::format("{} ({})###{}", i18n::Text(label), count, label).c_str());
            };
            if (ImGui::BeginTabBar("##inspectTabs", ImGuiTabBarFlags_FittingPolicyScroll)) {
                const auto inventory = report.value("inventory", nlohmann::json::array());
                if (report.value("isActor", false)) {
                    auto values = nlohmann::json::array();
                    for (const auto& value : report.value("actorValues", nlohmann::json::array()))
                        if (!needle.empty() || value.value("currentValue", 0.0) != 0 || value.value("baseValue", 0.0) != 0) values.push_back(value);
                    if (tab("Values", values.size())) {
                        table("##values", {"Actor value", "Current", "Base", "FormID"}, values, [&](const nlohmann::json& v) {
                            text(FormName(v)); text(std::format("{:.2f}", v.value("currentValue", 0.0)));
                            text(std::format("{:.2f}", v.value("baseValue", 0.0))); text(v.value("formID", ""));
                        });
                        ImGui::EndTabItem();
                    }
                    const auto factions = actor.value("factions", nlohmann::json::array());
                    if (tab("Factions", factions.size())) {
                        table("##factions", {"Faction", "Rank", "FormID"}, factions, [&](const nlohmann::json& f) {
                            text(FormName(f)); text(std::to_string(f.value("rank", 0))); text(f.value("formID", ""));
                        });
                        ImGui::EndTabItem();
                    }
                    auto equipped = nlohmann::json::array();
                    for (const auto& item : inventory) if (item.value("equipped", false)) equipped.push_back(item);
                    if (tab("Equipped", equipped.size())) {
                        table("##equipped", {"Item", "Type", "FormID"}, equipped, [&](const nlohmann::json& i) {
                            text(i.value("displayName", FormName(i))); text(i.value("type", "")); text(i.value("formID", ""));
                        });
                        ImGui::EndTabItem();
                    }
                }
                if (tab("Inventory", inventory.size())) {
                    table("##inventory", {"Item", "Count", "Type", "FormID"}, inventory, [&](const nlohmann::json& i) {
                        text(std::string(i.value("equipped", false) ? "* " : "") + i.value("displayName", FormName(i)));
                        text(std::to_string(i.value("count", 0))); text(i.value("type", "")); text(i.value("formID", ""));
                    });
                    ImGui::EndTabItem();
                }
                if (report.value("isActor", false)) {
                    const auto spells = report.value("spells", nlohmann::json::array());
                    if (tab("Spells", spells.size())) {
                        table("##spells", {"Spell", "Type", "FormID"}, spells, [&](const nlohmann::json& s) {
                            text(FormName(s)); text(s.value("type", "")); text(s.value("formID", ""));
                        });
                        ImGui::EndTabItem();
                    }
                    const auto effects = report.value("activeEffects", nlohmann::json::array());
                    if (tab("Effects", effects.size())) {
                        table("##effects", {"Effect", "Magnitude", "Source", "State"}, effects, [&](const nlohmann::json& e) {
                            text(FormName(e)); text(std::format("{:.2f}", e.value("magnitude", 0.0)));
                            text(FormName(e.value("spell", nlohmann::json::object()))); text(e.value("state", ""));
                        });
                        ImGui::EndTabItem();
                    }
                }
                ImGui::EndTabBar();
            }
        }
        ImGui::PopFont();
        ImGui::End();
    }

    ConsoleHighlightUI& ConsoleHighlightUI::Get() { static ConsoleHighlightUI instance; return instance; }
    void ConsoleHighlightUI::Register() { fusionui::Register(*this, {"FusionToolsConsoleHighlight", false, false, false}); }
    void ConsoleHighlightUI::Draw(const fusionui::FrameContext& frame) {
        const auto snapshot = Model::Get().Get(Channel::ConsoleHighlight);
        if (!snapshot) return;
        auto* draw = ImGui::GetBackgroundDrawList();
        const auto project = projector_.load();
        const auto drawBox = [&](const nlohmann::json& corners, ImU32 color, float thickness) -> std::optional<ImRect> {
            if (!project || !corners.is_array() || corners.size() != 24) return std::nullopt;
            std::array<std::optional<console::Point2>, 8> screen;
            std::optional<ImRect> rect;
            for (unsigned i = 0; i < screen.size(); ++i) {
                screen[i] = project({corners[i * 3].get<float>(), corners[i * 3 + 1].get<float>(), corners[i * 3 + 2].get<float>()});
                if (!screen[i]) continue;
                const ImVec2 point{screen[i]->x * frame.width, screen[i]->y * frame.height};
                if (rect) rect->Add(point); else rect = ImRect(point, point);
            }
            for (const auto& edge : console::kBoundsEdges) {
                const auto& a = screen[edge[0]]; const auto& b = screen[edge[1]];
                if (a && b) draw->AddLine({a->x * frame.width, a->y * frame.height}, {b->x * frame.width, b->y * frame.height}, color, thickness);
            }
            return rect;
        };
        const auto& boxes = w::Arr(*snapshot, "boxes");
        const bool consoleOpen = snapshot->value("consoleOpen", false);
        std::vector<std::optional<ImRect>> rects;
        std::size_t hovered = boxes.size();
        for (const auto& box : boxes) {
            rects.push_back(drawBox(w::Arr(box, "corners"), box.value("color", 0xFFFFFFFFu), 1.0F));
            const auto& rect = rects.back();
            if (consoleOpen && rect && rect->Contains(ImGui::GetMousePos()) &&
                    (hovered == boxes.size() || rect->GetArea() < rects[hovered]->GetArea())) hovered = rects.size() - 1;
        }
        for (std::size_t index = 0; index < boxes.size(); ++index) {
            const auto& box = boxes[index];
            const auto& corners = w::Arr(box, "corners");
            const ImU32 color = box.value("color", 0xFFFFFFFFu);
            const auto label = box.value("label", "");
            if (label.empty() || !project || corners.size() != 24 || (consoleOpen ? index != hovered : !box.value("near", false))) continue;
            console::Point3 center;
            for (unsigned i = 0; i < 8; ++i) {
                center.x += corners[i * 3].get<float>() / 8; center.y += corners[i * 3 + 1].get<float>() / 8; center.z += corners[i * 3 + 2].get<float>() / 8;
            }
            if (const auto at = project(center)) {
                const auto size = ImGui::CalcTextSize(label.c_str());
                const ImVec2 position{at->x * frame.width - size.x / 2, at->y * frame.height - size.y / 2};
                draw->AddText({position.x + 1, position.y + 1}, IM_COL32(0, 0, 0, 200), label.c_str());
                draw->AddText(position, color, label.c_str());
            }
        }
        if (!snapshot->value("enabled", false)) return;
        const auto& selection = w::Obj(*snapshot, "selection");
        if (!selection.value("valid", false) && !selection.value("geometryHit", false)) return;
        if (selection.contains("box")) drawBox(selection["box"], fusionui::common::HudColor(), 2.0F);
    }
}
