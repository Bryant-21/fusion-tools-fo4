#include "ActorLab.h"
#include "ActorLabModel.h"
#include "ui/UiText.h"
#include <RE/B/BGSInventoryList.h>

namespace fusiontools::actorlab {
    namespace {
        Json Properties(RE::TESBoundObject* object, RE::TBO_InstanceData* instance) {
            if (const auto* weapon = object->As<RE::TESObjectWEAP>()) {
                const auto* data = instance ? static_cast<RE::TESObjectWEAP::InstanceData*>(instance) : &weapon->weaponData;
                return {{"damage", data->attackDamage}, {"weight", data->weight}, {"value", data->value},
                    {"minRange", data->minRange}, {"maxRange", data->maxRange}, {"ammoCapacity", data->ammoCapacity},
                    {"attackSeconds", data->attackSeconds}, {"attackDelay", data->attackDelaySec}};
            }
            if (const auto* armor = object->As<RE::TESObjectARMO>()) {
                const auto* data = instance ? static_cast<RE::TESObjectARMO::InstanceData*>(instance) : &armor->armorData;
                return {{"rating", data->rating}, {"weight", data->weight}, {"value", data->value}, {"health", data->health}};
            }
            return Json::object();
        }

        class MatchStack final : public RE::BGSInventoryItem::StackDataCompareFunctor {
        public:
            explicit MatchStack(const RE::BGSInventoryItem::Stack* stack) : stack_(stack) {}
            bool CompareData(const RE::BGSInventoryItem::Stack& stack) override {
                const bool same = &stack == stack_;
                matched |= same;
                return same;
            }
            bool matched = false;
        private:
            const RE::BGSInventoryItem::Stack* stack_;
        };
    }

    Json Inventory(RE::Actor* actor, const Json& request, bool modify) {
        Json result{{"success", false}};
        const auto fail = [&](std::string message) { result["message"] = std::move(message); return result; };
        auto* form = RE::TESForm::GetFormByID(FormID(request.value("formID", "")));
        auto* object = form ? form->As<RE::TESBoundObject>() : nullptr;
        auto* weapon = form ? form->As<RE::TESObjectWEAP>() : nullptr;
        auto* armor = form ? form->As<RE::TESObjectARMO>() : nullptr;
        if ((!weapon && !armor) || !actor->inventoryList) return fail(i18n::Text("Select a weapon or armor inventory stack"));
        const auto index = request.value("stackIndex", UINT32_MAX);
        RE::BSTSmartPointer<RE::BGSInventoryItem::Stack> stack;
        RE::BSTSmartPointer<RE::TBO_InstanceData> instance;
        {
            RE::BSAutoReadLock lock(actor->inventoryList->rwLock);
            for (auto& item : actor->inventoryList->data) {
                if (item.object != object) continue;
                std::uint32_t current = 0;
                for (auto* entry = item.stackData.get(); entry; entry = entry->nextStack.get(), ++current)
                    if (current == index && std::format("{:X}", reinterpret_cast<std::uintptr_t>(entry)) == request.value("stackToken", "")) {
                        stack.reset(entry); instance.reset(item.GetInstanceData(index)); break;
                    }
                break;
            }
        }
        if (!stack) return fail(i18n::Text("Stack changed; refresh the inventory and select it again"));
        result["item"] = Summary(object);
        result["stackIndex"] = index;
        result["stackToken"] = request.value("stackToken", "");
        result["base"] = Properties(object, nullptr);
        result["before"] = Properties(object, instance.get());
        result["attached"] = Json::array();
        auto* extra = stack->extra ? stack->extra->GetByType<RE::BGSObjectInstanceExtra>() : nullptr;
        const auto readAttached = [&] {
            result["attached"] = Json::array();
            std::vector<RE::BGSMod::Attachment::Mod*> mods;
            if (extra && extra->values) for (const auto& entry : extra->GetIndexData()) {
                auto* modForm = RE::TESForm::GetFormByID(entry.objectID);
                auto* mod = modForm ? modForm->As<RE::BGSMod::Attachment::Mod>() : nullptr;
                if (!mod) continue;
                mods.push_back(mod);
                auto row = Summary(mod);
                row["attachIndex"] = entry.index;
                row["attachPoint"] = mod->attachPoint.keywordIndex;
                row["disabled"] = entry.disabled != 0;
                result["attached"].push_back(std::move(row));
            }
            return mods;
        };
        const auto attached = readAttached();
        const auto supportsPoint = [&](std::uint16_t point) {
            const auto contains = [&](const RE::BGSAttachParentArray& parents) {
                for (std::uint32_t i = 0; i < parents.size; ++i) if (parents.array[i].keywordIndex == point) return true;
                return false;
            };
            if (contains(weapon ? weapon->attachParents : armor->attachParents)) return true;
            for (const auto* mod : attached) if (contains(mod->attachParents)) return true;
            return false;
        };
        if (auto* data = RE::TESDataHandler::GetSingleton()) {
            result["candidates"] = Json::array();
            for (auto* mod : data->GetFormArray<RE::BGSMod::Attachment::Mod>()) {
                if (!mod || mod->targetFormType.get() != object->GetFormType() || !supportsPoint(mod->attachPoint.keywordIndex)) continue;
                auto row = Summary(mod);
                row["attachPoint"] = mod->attachPoint.keywordIndex;
                row["conflicts"] = Json::array();
                for (const auto* current : attached)
                    if (current != mod && current->attachPoint.keywordIndex == mod->attachPoint.keywordIndex) row["conflicts"].push_back(Summary(current));
                result["candidates"].push_back(std::move(row));
            }
        }
        if (modify) {
            if (stack->GetCount() != 1) return fail(i18n::Text("Modify a stack containing exactly one item to avoid changing multiple copies"));
            auto* modForm = RE::TESForm::GetFormByID(FormID(request.value("modID", "")));
            auto* mod = modForm ? modForm->As<RE::BGSMod::Attachment::Mod>() : nullptr;
            const int attachIndex = request.value("attachIndex", 0);
            const bool attach = request.value("attach", true);
            if (!mod || attachIndex < 0 || attachIndex > 127 || mod->targetFormType.get() != object->GetFormType()) return fail(i18n::Text("Invalid OMOD, target type or attachment index"));
            if (attach && !supportsPoint(mod->attachPoint.keywordIndex)) return fail(i18n::Text("The item has no matching attachment point"));
            if (!attach && (!extra || !extra->HasMod(*mod))) return fail(i18n::Text("This OMOD is not attached to the selected stack"));
            bool success = false;
            MatchStack compare(stack.get());
            RE::BGSInventoryItem::ModifyModDataFunctor write(mod, static_cast<std::int8_t>(attachIndex), attach, &success);
            write.shouldSplitStacks = false;
            actor->inventoryList->FindAndWriteStackDataForItem(object, compare, write);
            extra = stack->extra ? stack->extra->GetByType<RE::BGSObjectInstanceExtra>() : nullptr;
            success = success && compare.matched && (extra && extra->HasMod(*mod)) == attach;
            result["attachedBefore"] = result["attached"];
            readAttached();
            result["success"] = success;
            result["message"] = success ? i18n::Text("OMOD change applied; inspect the refreshed stack for resulting attachments") : i18n::Text("Engine rejected the OMOD change");
            {
                RE::BSAutoReadLock lock(actor->inventoryList->rwLock);
                for (auto& item : actor->inventoryList->data) if (item.object == object) {
                    std::uint32_t current = 0;
                    for (auto* entry = item.stackData.get(); entry; entry = entry->nextStack.get(), ++current)
                        if (entry == stack.get()) { result["after"] = Properties(object, item.GetInstanceData(current)); break; }
                }
            }
            if (result.contains("after")) result["differences"] = Differences(result["before"], result["after"]);
        } else { result["success"] = true; result["message"] = i18n::Text("Candidates match target type and attachment point; the engine checks remaining compatibility"); }
        return result;
    }
}
