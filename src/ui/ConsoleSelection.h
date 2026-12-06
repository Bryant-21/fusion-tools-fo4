#pragma once

#include <nlohmann/json.hpp>
#include <cstdint>
#include <string>
#include <string_view>
#include <utility>

namespace fusiontools::ui {
    inline std::string CapturedFormID(const nlohmann::json& report, bool referenceID = false) {
        const auto form = report.find(referenceID ? "reference" : "base");
        return form != report.end() && form->is_object() ? form->value("formID", "") : "";
    }

    enum ConsoleCopyField : std::uint32_t { FullReport = 1, BaseID = 2, ReferenceID = 4 };
    inline constexpr std::uint32_t kAllConsoleCopyFields = FullReport | BaseID | ReferenceID;

    struct ConsoleClipboardPayload {
        std::string format;
        std::string text;
    };

    constexpr std::string_view ConsoleCopyFormat(std::uint32_t fields) {
        switch (fields & kAllConsoleCopyFields) {
        case 0: return "disabled";
        case FullReport: return "fullReport";
        case BaseID: return "baseFormID";
        case ReferenceID: return "referenceFormID";
        default: return "selectionFields";
        }
    }

    inline ConsoleClipboardPayload ConsoleClickClipboard(const nlohmann::json& report, std::uint32_t fields) {
        fields &= kAllConsoleCopyFields;
        if (fields == 0) return {"disabled", {}};
        if (fields == FullReport) return {"fullReport", report.dump(2, ' ', false, nlohmann::json::error_handler_t::replace)};
        if (fields == BaseID) return {"baseFormID", CapturedFormID(report)};
        if (fields == ReferenceID) return {"referenceFormID", CapturedFormID(report, true)};

        const auto base = CapturedFormID(report), reference = CapturedFormID(report, true);
        // Do not replace the clipboard with just "unresolved" on a geometry-only click.
        if (!(fields & FullReport) && (!(fields & BaseID) || base.empty()) &&
            (!(fields & ReferenceID) || reference.empty())) return {"selectionFields", {}};
        std::string text;
        if (fields & BaseID) text = "Base ID: " + (base.empty() ? "unresolved" : base);
        if (fields & ReferenceID) {
            if (!text.empty()) text += '\n';
            text += "Reference ID: " + (reference.empty() ? "unresolved" : reference);
        }
        if (fields & FullReport) text += "\n\nFull report:\n" + report.dump(2, ' ', false, nlohmann::json::error_handler_t::replace);
        return {"selectionFields", std::move(text)};
    }

    inline std::string SelectedNpcID(const nlohmann::json& target) {
        if (!target.is_object() || !target.value("success", false) || !target.value("isNpc", false)) return {};
        const auto reference = target.find("reference");
        return reference != target.end() && reference->is_object() ? reference->value("formID", "") : "";
    }

    inline bool ConsoleDetailsMatch(const nlohmann::json& target, const nlohmann::json& details) {
        if (!target.is_object() || !details.is_object() || !target.value("success", false) || !details.value("success", false)) return false;
        const auto reference = target.find("reference"), captured = details.find("reference");
        if (reference == target.end() || captured == details.end() || !reference->is_object() || !captured->is_object()) return false;
        const auto id = reference->value("formID", "");
        return !id.empty() && id == captured->value("formID", "");
    }
}
