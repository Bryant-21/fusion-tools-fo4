#include "ActorLab.h"
#include "ActorLabModel.h"
#include "ui/UiText.h"
#include "WeaponGraphProbe.h"

namespace fusiontools::actorlab {
    Json Subgraphs(RE::Actor* actor) {
        const auto path = std::filesystem::path(REX::FModule::GetExecutingModule().GetFileName()).parent_path() /
            "Data" / "F4SE" / "Plugins" / "FusionTools_ActorLabSubgraphs.json";
        std::ifstream file(path);
        const auto metadata = file ? Json::parse(file, nullptr, false) : Json();
        Json report{{"success", false}, {"actor", Summary(actor)}, {"candidates", Json::array()},
            {"observed", WeaponGraphProbe::Snapshot(actor)}};
        if (!metadata.is_object() || !metadata.contains("races") || !metadata["races"].is_object()) {
            report["message"] = i18n::Text("No candidate metadata. Generate FusionTools_ActorLabSubgraphs.json with tools/build_actor_lab_metadata.py and deploy it.");
            return report;
        }
        auto* handler = RE::TESDataHandler::GetSingleton();
        const auto resolve = [&](const std::string& key) -> RE::TESForm* {
            const auto separator = key.find(':');
            if (!handler || separator == std::string::npos) return nullptr;
            return handler->LookupForm(FormID(key.substr(0, separator)), key.substr(separator + 1));
        };
        RE::BSScrapArray<const RE::BGSKeyword*> targetKeywords;
        if (actor->currentProcess && actor->currentProcess->middleHigh)
            for (const auto& equipped : actor->currentProcess->middleHigh->equippedItems) {
                auto* weapon = equipped.item.object ? equipped.item.object->As<RE::TESObjectWEAP>() : nullptr;
                if (!weapon) continue;
                weapon->CollectAllKeywords(targetKeywords, equipped.item.instanceData.get());
                report["weapon"] = Summary(weapon);
                break;
            }
        for (const auto& [raceKey, race] : metadata["races"].items()) {
            if (resolve(raceKey) != actor->race || !race.is_object() || !race.contains("candidates") || !race["candidates"].is_array()) continue;
            report["raceKey"] = raceKey;
            report["source"] = race.value("source", "");
            for (const auto& definition : race["candidates"]) {
                if (!definition.is_object()) continue;
                auto candidate = definition;
                candidate["actorRequirements"] = Json::array();
                candidate["targetRequirements"] = Json::array();
                candidate["missingActor"] = Json::array();
                candidate["missingTarget"] = Json::array();
                bool known = true;
                for (const bool actorSide : {true, false}) {
                    const auto requirements = definition.value(actorSide ? "actor_keywords" : "target_keywords", Json::array());
                    if (!requirements.is_array()) { known = false; continue; }
                    for (const auto& key : requirements) {
                        if (!key.is_string()) { known = false; continue; }
                        auto* form = resolve(key.get<std::string>());
                        auto* keyword = form ? form->As<RE::BGSKeyword>() : nullptr;
                        const bool present = keyword && (actorSide ? actor->HasKeywordHelper(keyword, nullptr) :
                            std::find(targetKeywords.begin(), targetKeywords.end(), keyword) != targetKeywords.end());
                        known &= keyword != nullptr;
                        Json row{{"formKey", key}, {"keyword", Summary(keyword)}, {"present", keyword ? Json(present) : Json()}};
                        candidate[actorSide ? "actorRequirements" : "targetRequirements"].push_back(row);
                        if (!present) candidate[actorSide ? "missingActor" : "missingTarget"].push_back(std::move(row));
                    }
                }
                const auto role = definition.value("role", "");
                const bool supportedRole = role == "MT" || role == "Weapon" || role == "WEAPON";
                candidate["keywordMatch"] = known && supportedRole && candidate["missingActor"].empty() && candidate["missingTarget"].empty();
                candidate["actorKeywordCount"] = candidate["actorRequirements"].size();
                candidate["targetKeywordCount"] = candidate["targetRequirements"].size();
                candidate["observedSelected"] = false;
                for (const auto& graph : report["observed"]["graphs"])
                    if (graph.value("id", "") == definition.value("id", "") && graph.value("role", "").starts_with("Current")) candidate["observedSelected"] = true;
                candidate["reason"] = !known ? i18n::Text("Required keyword is not loaded") : !supportedRole ? i18n::Text("This role needs its own target context") :
                    !candidate["missingActor"].empty() ? i18n::Text("Required actor keywords are absent from the exposed actor keyword set") :
                    !candidate["missingTarget"].empty() ? i18n::Text("Required target keywords are absent from the equipped weapon") :
                    i18n::Text("Requirements match: compare actor keyword count first, then target keyword count, within the same role and perspective");
                report["candidates"].push_back(std::move(candidate));
            }
        }
        report["success"] = !report["candidates"].empty();
        report["message"] = report["success"].get<bool>() ?
            i18n::Text("Comparison uses exported definitions and current exposed keywords. Animation-only keywords, additive/template races, perspective and load-order overrides can change the engine result. observedSelected is the engine's actual current graph ID; keywordMatch is an inspection result.") :
            i18n::Text("No definitions match the pinned actor's race; export that race's current winning record first.");
        return report;
    }
}
