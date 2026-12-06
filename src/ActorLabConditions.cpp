#include "ActorLab.h"
#include "ActorLabModel.h"
#include "ui/UiText.h"
#include <RE/T/TESConditionItem.h>
#include <RE/S/SCRIPT_FUNCTION.h>

namespace fusiontools::actorlab {
    Json Conditions(RE::Actor* subject, const Json& request) {
        const auto id = FormID(request.value("formID", ""));
        auto* form = RE::TESForm::GetFormByID(id);
        Json result{{"success", false}, {"record", Summary(form)}, {"subject", Summary(subject)}, {"groups", Json::array()}};
        if (!form) { result["message"] = i18n::Text("Condition owner FormID was not found"); return result; }
        const auto targetID = FormID(request.value("conditionTargetID", ""));
        auto* targetForm = targetID ? RE::TESForm::GetFormByID(targetID) : nullptr;
        auto* target = targetForm ? targetForm->As<RE::TESObjectREFR>() : nullptr;
        if (targetID && !target) { result["message"] = i18n::Text("Condition target must be a reference"); return result; }
        result["target"] = Summary(target);
        RE::ConditionCheckParams params;
        params.actionRef = subject;
        params.targetRef = target;
        params.scopeActor = subject;
        if (auto* quest = form->As<RE::TESQuest>()) params.scopeQuest = quest;
        if (auto* package = form->As<RE::TESPackage>()) params.scopeQuest = package->ownerQuest;
        const bool evaluate = request.value("evaluate", false);
        const auto append = [&](const char* label, RE::TESCondition& list) {
            Json group{{"name", label}, {"rows", Json::array()}, {"result", nullptr}};
            bool groupPass = true, orPass = false, evaluable = evaluate;
            std::size_t index = 0, orGroup = 0;
            for (auto* entry = list.head; entry && index < 1024; entry = entry->next, ++index) {
                const auto& data = entry->data;
                const auto functionID = data.functionData.function.underlying();
                const RE::SCRIPT_FUNCTION* function = nullptr;
                for (const auto& candidate : RE::SCRIPT_FUNCTION::GetScriptFunctions()) {
                    auto opcode = candidate.output.underlying();
                    if (opcode >= static_cast<int>(RE::SCRIPT_OUTPUT::kScript_OFFSET)) opcode -= static_cast<int>(RE::SCRIPT_OUTPUT::kScript_OFFSET);
                    if (opcode == static_cast<int>(functionID)) { function = &candidate; break; }
                }
                const auto runOn = static_cast<int>(data.object.underlying());
                const bool supported = function && function->conditionFunction && !data.aliasParams && !data.packDataParams &&
                    runOn <= static_cast<int>(RE::CONDITIONITEMOBJECT::kLinkedRef) &&
                    (runOn != static_cast<int>(RE::CONDITIONITEMOBJECT::kTarget) || target) &&
                    (!data.swapsSubjectAndTarget || target) && (!data.valueIsGlobal || data.global);
                Json row{{"index", index}, {"orGroup", orGroup}, {"orNext", data.compareOr != 0},
                    {"functionID", functionID}, {"function", function ? function->functionName : "Unknown function"},
                    {"operator", data.condition}, {"comparison", data.valueIsGlobal && !data.global ? Json() : Json(entry->GetComparisonValue())}, {"runOn", runOn},
                    {"runOnReference", Summary(data.runOnRef.get().get())}, {"swapSubjectTarget", data.swapsSubjectAndTarget != 0},
                    {"parameters", {std::format("0x{:X}", reinterpret_cast<std::uintptr_t>(data.functionData.param[0])),
                                    std::format("0x{:X}", reinterpret_cast<std::uintptr_t>(data.functionData.param[1]))}},
                    {"result", nullptr}, {"status", !evaluate ? i18n::Text("Not evaluated") : supported ? i18n::Text("Evaluated") : i18n::Text("Requires unavailable alias/package/event context or function")}};
                if (evaluate && supported) {
                    auto context = params;
                    const bool pass = entry->IsTrue(context);
                    row["result"] = pass;
                    orPass |= pass;
                } else evaluable = false;
                if (!data.compareOr || !entry->next) { groupPass &= orPass; orPass = false; ++orGroup; }
                group["rows"].push_back(std::move(row));
            }
            if (index == 1024) { evaluable = false; group["truncated"] = true; }
            if (evaluable) group["result"] = groupPass;
            result["groups"].push_back(std::move(group));
        };
        if (auto* package = form->As<RE::TESPackage>()) append("Package", package->packConditions);
        else if (auto* idle = form->As<RE::TESIdleForm>()) append("Idle", idle->conditions);
        else if (auto* perk = form->As<RE::BGSPerk>()) append("Perk eligibility", perk->perkConditions);
        else if (auto* effect = form->As<RE::EffectSetting>()) append("Magic effect", effect->conditions);
        else if (auto* quest = form->As<RE::TESQuest>()) { append("Quest", quest->objConditions); append("Story Manager", quest->storyManagerConditions); }
        else { result["message"] = i18n::Text("Choose a PACK, IDLE, PERK, MGEF or QUST record"); return result; }
        result["success"] = true;
        result["message"] = evaluate ? i18n::Text("Conditions evaluated where the required context is available") : i18n::Text("Condition definitions loaded");
        return result;
    }
}
