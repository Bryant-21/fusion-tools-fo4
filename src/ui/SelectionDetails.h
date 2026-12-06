#pragma once
#include <nlohmann/json.hpp>
#include "ui/UiText.h"
#include <format>
#include <string>
#include <utility>
#include <vector>

namespace fusiontools::ui {
    inline std::string FormName(const nlohmann::json& form) {
        if (!form.is_object()) return "-";
        for (const char* key : {"name", "editorID", "formID"}) if (const auto text = form.value(key, ""); !text.empty()) return text;
        return "-";
    }
    inline std::vector<std::pair<const char*, std::string>> InspectorHeaderRows(const nlohmann::json& report) {
        const auto formLine = [](const nlohmann::json& form) {
            if (!form.is_object()) return std::string{"-"};
            const auto editorID = form.value("editorID", "");
            return std::format("{}  {}{}{}", FormName(form), form.value("formID", ""), editorID.empty() || editorID == FormName(form) ? "" : "  ",
                editorID == FormName(form) ? "" : editorID);
        };
        const auto reference = report.value("reference", nlohmann::json::object());
        const auto base = report.value("base", nlohmann::json::object());
        std::vector<std::pair<const char*, std::string>> rows{
            {"Reference", formLine(reference) + "  " + reference.value("plugin", "")},
            {"Base", formLine(base) + "  " + base.value("type", "")},
            {"Cell", formLine(report.value("cell", nlohmann::json::object()))}};
        if (const auto position = report.value("position", std::vector<float>{}); position.size() == 3)
            rows.emplace_back("Position", std::format("{:.1f}  {:.1f}  {:.1f}", position[0], position[1], position[2]));
        if (report.value("isActor", false)) {
            const auto actor = report.value("actor", nlohmann::json::object());
            rows.emplace_back("Race", formLine(report.value("race", nlohmann::json::object())));
            rows.emplace_back("Level", std::format("{}  {}", report.value("level", 0), actor.value("sex", "")));
            rows.emplace_back("Class", formLine(actor.value("class", nlohmann::json::object())));
            std::string flags;
            for (const auto& [key, label] : {std::pair{"essential", "Essential"}, {"protected", "Protected"}, {"dead", "Dead"}, {"inCombat", "In combat"}})
                if (actor.value(key, false)) flags += std::string(flags.empty() ? "" : ", ") + i18n::Text(label);
            rows.emplace_back("State", flags.empty() ? "-" : flags);
            rows.emplace_back("AI package", formLine(actor.value("package", nlohmann::json::object())));
        }
        return rows;
    }
    inline std::string SelectionField(const nlohmann::json& form, const char* key) {
        if (!form.is_object()) return "unavailable";
        const auto value = form.value(key, "");
        if (!value.empty()) return value;
        return std::string(key) == "plugin" && form.value("dynamic", false) ? "dynamic (no plugin)" : "unavailable";
    }
    inline std::string SelectionMetadataRow(const nlohmann::json& selection, const char* key) {
        const auto form = selection.value(key, nlohmann::json::object());
        const auto label = std::string(key) == "reference" ? "Reference" : "Base";
        auto text = std::string(label) + " FormID: " + SelectionField(form, "formID") +
            " | EID: " + SelectionField(form, "editorID") + " | Type: " + SelectionField(form, "type") +
            " | Plugin: " + SelectionField(form, "plugin");
        if (form.is_object()) {
            const auto last = form.value("lastOverride", "");
            if (!last.empty() && last != form.value("plugin", "")) text += " | Last override: " + last;
        }
        return text;
    }
    inline std::string SelectionHeaderText(const nlohmann::json& selection) {
        if (selection.value("geometryHit", false))
            return selection.value("geometryType", "unavailable") + "  |  " + selection.value("mapping", "unresolved");
        const auto reference = selection.value("reference", nlohmann::json::object());
        const auto base = selection.value("base", nlohmann::json::object());
        return selection.value("name", "") + "  REF " + SelectionField(reference, "formID") + "  BASE " + SelectionField(base, "formID") +
            "  " + SelectionField(base, "editorID") + "  " + SelectionField(base, "plugin");
    }
    inline std::string SelectionDetailsText(const nlohmann::json& selection) {
        if (selection.contains("geometry")) return "Geometry: " + selection.value("geometry", "") +
            "\nGeometry type: " + selection.value("geometryType", "unavailable") +
            "\nSource reference: " + selection.value("mapping", "unavailable") +
            "\nHighlight: " + selection.value("outlineKind", "unavailable") +
            "\nReference FormID: unavailable | Base FormID: unavailable";
        std::string text;
        for (const auto* key : {"reference", "base"}) {
            auto form = selection.value(key, nlohmann::json::object());
            if (!form.is_object()) form = nlohmann::json::object();
            const auto label = std::string(key) == "reference" ? "Reference" : "Base";
            if (!text.empty()) text += '\n';
            text += std::string(label) + " FormID: " + SelectionField(form, "formID") +
                " | Type: " + SelectionField(form, "type") + "\n" + label + " EID: " + SelectionField(form, "editorID") +
                " | Plugin: " + SelectionField(form, "plugin");
            const auto last = form.value("lastOverride", "");
            if (!last.empty() && last != form.value("plugin", "")) text += " | Last override: " + last;
        }
        return text;
    }
}
