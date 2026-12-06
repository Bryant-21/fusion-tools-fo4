#include "ui/ConsoleUI.h"
#include "ui/Theme.h"
#include "ui/UiText.h"
#include <cstdio>
#include <algorithm>

namespace fusiontools::ui {
    void ConsoleUI::DrawPresets(const fusionui::FrameContext& frame, nlohmann::json* controls) {
        const auto width = std::min(frame.width - theme::Px(24), theme::Px(880));
        const auto height = std::min(frame.height * 0.78F, theme::Px(640));
        ImGui::SetNextWindowPos({(frame.width - width) / 2, (frame.height - height) / 2}, ImGuiCond_Appearing);
        ImGui::SetNextWindowSize({width, height}, ImGuiCond_Always);
        if (!ImGui::BeginPopup("##consolePresets", ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoResize)) return;
        const auto record = [&](const char* name) {
            if (controls) { const auto a = ImGui::GetItemRectMin(), b = ImGui::GetItemRectMax(); (*controls)[name] = {a.x, a.y, b.x-a.x, b.y-a.y}; }
        };
        const auto nextButton = [&](const char* label) {
            const auto required = ImGui::CalcTextSize(label).x + ImGui::GetStyle().FramePadding.x * 2 + ImGui::GetStyle().ItemSpacing.x;
            if (ImGui::GetItemRectMax().x + required <= ImGui::GetWindowPos().x + ImGui::GetWindowContentRegionMax().x) ImGui::SameLine();
        };
        const auto result = Model::Get().LastResult();
        if (result.json && result.serial != presetResultSerial_ && result.json->value("action", "").starts_with("consolePreset")) {
            presetResultSerial_ = result.serial;
            if (result.json->value("success", false) && result.json->contains("preset")) { presetOriginal_ = result.json->at("preset"); presetBaseline_ = presetOriginal_; }
            if (result.json->value("success", false) && result.json->value("action", "") == "consolePresetDelete") {
                presetOriginal_ = nullptr; presetDelete_ = false;
            }
        }
        const auto catalog = Model::Get().Get(Channel::Commands);
        const auto data = catalog ? *catalog : nlohmann::json::object();
        const auto dirty = presetBaseline_.is_object() && (presetBaseline_.value("name", "") != presetName_.data() || presetBaseline_.value("command", "") != presetText_.data());
        const auto load = [&](const nlohmann::json& entry) {
            std::snprintf(presetName_.data(), presetName_.size(), "%s", entry.value("name", "").c_str());
            std::snprintf(presetText_.data(), presetText_.size(), "%s", entry.value("command", "").c_str());
            presetOriginal_ = entry.value("custom", false) ? nlohmann::json{{"id", entry.at("id")}, {"name", entry.at("name")}, {"command", entry.at("command")}} : nlohmann::json{};
            presetBaseline_ = {{"name", presetName_.data()}, {"command", presetText_.data()}};
            presetDelete_ = false; presetPendingLoad_ = nullptr;
        };
        ImGui::TextColored(theme::Vec(theme::Accent), "%s", i18n::Text("COMMAND PRESETS").c_str());
        ImGui::TextWrapped("%s", i18n::Text("Save one command or a sequence. Load in batch to review; Run batch submits commands in order.").c_str());
        ImGui::SetNextItemWidth(-1);
        const auto comboPreview = presetOriginal_.is_object() ? presetOriginal_.value("name", "") : i18n::Text("Choose a saved or built-in preset...");
        const bool combo = ImGui::BeginCombo("##savedPresets", comboPreview.c_str());
        record("presetList");
        if (combo) {
            auto choices = data.value("commands", nlohmann::json::array());
            std::stable_sort(choices.begin(), choices.end(), [](const auto& a, const auto& b) { return a.value("custom", false) && !b.value("custom", false); });
            for (const auto& entry : choices) {
                ImGui::PushID(entry.value("id", "").c_str());
                const auto label = entry.value("name", "") + " " + (entry.value("custom", false) ? i18n::Text("(saved)") : i18n::Text("(built-in)"));
                if (ImGui::Selectable(label.c_str())) { if (dirty) presetPendingLoad_ = entry; else load(entry); }
                record(("presetChoice:" + entry.value("name", "")).c_str());
                ImGui::PopID();
            }
            ImGui::EndCombo();
        }
        if (presetPendingLoad_.is_object()) {
            ImGui::TextWrapped("%s", i18n::Text("There are unsaved edits. Discard them to load the selected preset?").c_str());
            if (ImGui::Button(i18n::Text("DISCARD EDITS AND LOAD").c_str())) load(presetPendingLoad_);
            record("presetDiscard");
            nextButton(i18n::Text("KEEP EDITING").c_str()); if (ImGui::Button(i18n::Text("KEEP EDITING").c_str())) presetPendingLoad_ = nullptr; record("presetKeep");
        }
        if (ImGui::Button(i18n::Text("NEW FROM EDITOR").c_str())) {
            presetOriginal_ = nullptr; presetName_[0] = '\0'; presetDelete_ = false;
            std::snprintf(presetText_.data(), presetText_.size(), "%s", batchMode_ ? batchInput_.data() : input_.data());
            presetBaseline_ = {{"name", presetName_.data()}, {"command", presetText_.data()}};
        }
        record("presetNew");
        nextButton(i18n::Text("RELOAD FILE").c_str()); if (ImGui::Button(i18n::Text("RELOAD FILE").c_str())) Send("consolePresetReload"); record("presetReload");
        if (data.value("presetCanRecover", false)) { nextButton(i18n::Text("RECOVER FILE").c_str()); if (ImGui::Button(i18n::Text("RECOVER FILE").c_str())) Send("consolePresetRecover"); record("presetRecover"); }
        if (!data.value("presetError", "").empty()) ImGui::TextWrapped("%s", data.value("presetError", "").c_str());
        ImGui::SetNextItemWidth(-1);
        ImGui::InputTextWithHint("##presetName", i18n::Text("Preset name (rename here)").c_str(), presetName_.data(), presetName_.size()); record("presetName");
        const float footer = theme::Px(110);
        ImGui::InputTextMultiline("##presetText", presetText_.data(), presetText_.size(),
            {ImGui::GetContentRegionAvail().x, std::max(theme::Px(70), ImGui::GetContentRegionAvail().y - footer)}); record("presetText");
        if (result.json && result.json->value("action", "").starts_with("consolePreset"))
            ImGui::TextWrapped("%s", result.json->value("message", "").c_str());
        ImGui::BeginDisabled(data.value("presetsBlocked", false));
        if (ImGui::Button((presetOriginal_.is_object() ? i18n::Text("SAVE CHANGES") : i18n::Text("SAVE NEW")).c_str())) Send("consolePresetSave",
            {{"id", presetOriginal_.is_object() ? presetOriginal_.value("id", "") : ""}, {"original", presetOriginal_}, {"name", presetName_.data()}, {"command", presetText_.data()}});
        record("presetSave");
        if (presetOriginal_.is_object()) {
            nextButton((presetDelete_ ? i18n::Text("CONFIRM DELETE") : i18n::Text("DELETE PRESET")).c_str());
            if (ImGui::Button((presetDelete_ ? i18n::Text("CONFIRM DELETE") : i18n::Text("DELETE PRESET")).c_str())) {
                if (presetDelete_) Send("consolePresetDelete", {{"id", presetOriginal_.at("id")}, {"original", presetOriginal_}});
                else presetDelete_ = true;
            }
            record("presetDelete");
        }
        ImGui::EndDisabled();
        nextButton(i18n::Text("LOAD IN BATCH").c_str());
        if (ImGui::Button(i18n::Text("LOAD IN BATCH").c_str())) {
            std::snprintf(batchInput_.data(), batchInput_.size(), "%s", presetText_.data());
            batchMode_ = true; focusInput_ = true;
            Send("consoleBatchDraft", {{"text", batchInput_.data()}});
            ImGui::CloseCurrentPopup();
        }
        record("presetLoad");
        nextButton(i18n::Text("CLOSE").c_str()); if (ImGui::Button(i18n::Text("CLOSE").c_str())) ImGui::CloseCurrentPopup(); record("presetClose");
        ImGui::EndPopup();
    }
}
