#include "fusionframework/FormLookup.h"
#include "fusionframework/Paths.h"
#include "DevToolsService.h"
#include "DevToolsSettings.h"
#include "ActorLab.h"
#include "GameIDs.h"
#include "GameText.h"
#include "ItemFlags.h"
#include "RecordPlugins.h"
#include "SearchQuery.h"
#include "TargetedConsoleCommand.h"
#include "ui/UiText.h"
#include "console/CommandPresets.h"
#include "console/CommandHistory.h"

#include <RE/A/ActiveEffectList.h>
#include <RE/B/BGSBaseAlias.h>
#include <RE/B/BGSInventoryList.h>
#include <RE/B/bhkPickData.h>
#include <RE/C/Console.h>
#include <RE/C/ConsoleLog.h>
#include <RE/M/Main.h>
#include <RE/N/NiCamera.h>
#include <RE/P/PlayerCamera.h>
#include <RE/S/Setting.h>

#include <Windows.h>
#include <KnownFolders.h>
#include <ShlObj.h>

#undef min
#undef max

#include <array>
#include <charconv>
#include <cmath>

#pragma comment(lib, "Shell32.lib")

namespace fusiontools {
    namespace {
        constexpr std::size_t kMaxActionHistory = 250;
        constexpr std::size_t kMaxInspectorListRows = 100;
        constexpr float kAimRayLength = 32768.0F;

        struct SeventySixCurrency {
            const char* id;
            const char* name;
            std::uint32_t localFormID;
        };

        // Converted currencies are MISC items that keep their local FormIDs in SeventySix.esm.
        constexpr std::array kSeventySixCurrencies{
            SeventySixCurrency{ "gold-bullion", "Gold Bullion", 0x55C1C8 },
            SeventySixCurrency{ "legendary-scrip", "Legendary Scrip", 0x3F7410 },
            SeventySixCurrency{ "treasury-notes", "Treasury Notes", 0x5A5443 },
            SeventySixCurrency{ "stamps", "Stamps", 0x645E16 },
            SeventySixCurrency{ "possum-badges", "Possum Badges", 0x421760 },
            SeventySixCurrency{ "tadpole-badges", "Tadpole Badges", 0x42175F },
            SeventySixCurrency{ "perk-coins", "Perk Coins", 0x5AD146 },
            SeventySixCurrency{ "supplies", "Supplies", 0x77E725 },
            SeventySixCurrency{ "ultracell-charges", "Ultracell Charges", 0x6371AC },
        };

        std::string FormIDString(std::uint32_t a_formID)
        {
            return std::format("{:08X}", a_formID);
        }

        std::string EditorID(const RE::TESForm* a_form)
        {
            return a_form ? SafeText(a_form->GetFormEditorID()) : "";
        }

        std::string FormName(const RE::TESForm* a_form)
        {
            if (!a_form) {
                return "";
            }
            const auto name = RE::TESFullName::GetFullName(*a_form);
            return name.empty() ? EditorID(a_form) : Utf8(name);
        }

        // For bookmarks and favorites: a saved override name would go stale when the load order changes.
        nlohmann::json SavedSummary(const RE::TESForm* a_form)
        {
            if (!a_form) {
                return nullptr;
            }
            nlohmann::json result{
                { "formID", FormIDString(a_form->GetFormID()) },
                { "editorID", EditorID(a_form) },
                { "name", FormName(a_form) },
                { "plugin", PluginName(a_form) },
                { "type", SafeText(a_form->GetFormTypeString()) },
                { "recordFlags", itemflags::Record(a_form->GetFormFlags(), a_form->GetFormTypeString()) },
            };
            if (auto* weapon = a_form->As<RE::TESObjectWEAP>())
                result["weaponFlags"] = itemflags::Weapon(weapon->weaponData.flags.underlying());
            return result;
        }

        nlohmann::json FormSummary(const RE::TESForm* a_form)
        {
            return a_form ? WithLastOverride(SavedSummary(a_form), a_form) : nlohmann::json(nullptr);
        }

        // Saved ids carry the load order they were made in; the plugin named beside them finds the form after a change.
        void Relocate(nlohmann::json& a_entry, const char* a_key, const nlohmann::json& a_summary)
        {
            if (!a_entry.is_object() || !a_summary.is_object() || !a_entry.contains(a_key) || !a_entry[a_key].is_string()) {
                return;
            }
            const auto plugin = a_summary.value("plugin", "");
            const auto text = a_entry[a_key].get<std::string>();
            std::uint32_t saved = 0;
            if (plugin.empty() || plugin == "<dynamic>" ||
                std::from_chars(text.data(), text.data() + text.size(), saved, 16).ec != std::errc{}) {
                return;
            }
            if (const auto formID = fusionframework::forms::LookupFormID(saved, plugin)) {
                a_entry[a_key] = FormIDString(formID);
            }
        }

        void Relocate(nlohmann::json& a_entry, const char* a_key, const char* a_summaryKey)
        {
            if (!a_entry.is_object() || !a_entry.contains(a_summaryKey)) {
                return;
            }
            auto& summary = a_entry[a_summaryKey];
            Relocate(summary, "formID", summary);
            Relocate(a_entry, a_key, summary);
        }

        nlohmann::json Failure(std::string a_action, std::string a_message)
        {
            return {
                { "action", std::move(a_action) },
                { "success", false },
                { "message", std::move(a_message) },
            };
        }

        nlohmann::json Success(std::string a_action, std::string a_message)
        {
            return {
                { "action", std::move(a_action) },
                { "success", true },
                { "message", std::move(a_message) },
            };
        }

        std::string Timestamp()
        {
            const auto now = std::chrono::system_clock::now();
            const auto time = std::chrono::system_clock::to_time_t(now);
            std::tm local{};
            localtime_s(&local, &time);
            const auto milliseconds = std::chrono::duration_cast<std::chrono::milliseconds>(
                now.time_since_epoch()) % 1000;
            return std::format(
                "{:04}-{:02}-{:02} {:02}:{:02}:{:02}.{:03}",
                local.tm_year + 1900,
                local.tm_mon + 1,
                local.tm_mday,
                local.tm_hour,
                local.tm_min,
                local.tm_sec,
                milliseconds.count());
        }

        std::string FileTimestamp()
        {
            auto result = Timestamp();
            std::ranges::replace(result, ':', '-');
            std::ranges::replace(result, ' ', '_');
            return result;
        }

        std::string FileNamePart(std::string a_value)
        {
            for (auto& character : a_value) {
                const auto byte = static_cast<unsigned char>(character);
                if (!std::isalnum(byte) && character != '_' && character != '-') {
                    character = '_';
                }
            }
            return a_value.empty() ? "Quest" : a_value;
        }

        std::string ConsoleBufferText(const RE::ConsoleLog& a_log)
        {
            return a_log.buffer.empty() ?
                       std::string{} :
                       std::string(a_log.buffer.data(), a_log.buffer.size());
        }

        std::string AppendedConsoleText(
            const std::string& a_before,
            const std::string& a_after)
        {
            return a_after.starts_with(a_before) ?
                       a_after.substr(a_before.size()) :
                       a_after;
        }

        std::filesystem::path StateDirectory()
        {
            return fusionframework::paths::DataDir("");
        }

        std::filesystem::path StatePath()
        {
            return StateDirectory() / "FusionTools.user.json";
        }

        console::CommandPresets& SavedCommandPresets() {
            static console::CommandPresets store(StateDirectory() / "FusionTools.commands.json");
            return store;
        }

        std::string Lowercase(std::string a_text)
        {
            std::ranges::transform(a_text, a_text.begin(), [](unsigned char a_character) {
                return static_cast<char>(std::tolower(a_character));
            });
            return a_text;
        }

        nlohmann::json SettingValue(const RE::Setting& a_setting)
        {
            using Type = RE::Setting::SETTING_TYPE;
            switch (a_setting.GetType()) {
            case Type::kBinary: return a_setting.GetBinary();
            case Type::kChar: return static_cast<std::int32_t>(a_setting.GetChar());
            case Type::kUChar: return a_setting.GetUChar();
            case Type::kInt: return a_setting.GetInt();
            case Type::kUInt: return a_setting.GetUInt();
            case Type::kFloat: return a_setting.GetFloat();
            case Type::kString: return std::string(a_setting.GetString());
            case Type::kRGB: {
                const auto value = a_setting.GetRGB();
                return nlohmann::json::array({ value[0], value[1], value[2] });
            }
            case Type::kRGBA: {
                const auto value = a_setting.GetRGBA();
                return nlohmann::json::array({ value[0], value[1], value[2], value[3] });
            }
            default: return nullptr;
            }
        }

        std::string SettingTypeName(RE::Setting::SETTING_TYPE a_type)
        {
            using Type = RE::Setting::SETTING_TYPE;
            switch (a_type) {
            case Type::kBinary: return "Boolean";
            case Type::kChar: return "Char";
            case Type::kUChar: return "Unsigned char";
            case Type::kInt: return "Integer";
            case Type::kUInt: return "Unsigned integer";
            case Type::kFloat: return "Float";
            case Type::kString: return "String";
            case Type::kRGB: return "RGB";
            case Type::kRGBA: return "RGBA";
            default: return "Unknown";
            }
        }

        // The UI sends every number as a double; casting one outside T's range is undefined.
        template <class T>
        std::optional<T> InRange(const nlohmann::json& a_value)
        {
            const auto value = a_value.get<double>();
            if (!std::isfinite(value) || value < static_cast<double>(std::numeric_limits<T>::min()) ||
                value > static_cast<double>(std::numeric_limits<T>::max())) {
                return std::nullopt;
            }
            return static_cast<T>(value);
        }

        bool SetSettingValue(RE::Setting& a_setting, const nlohmann::json& a_value)
        {
            using Type = RE::Setting::SETTING_TYPE;
            try {
                switch (a_setting.GetType()) {
                case Type::kBinary:
                    if (a_value.is_boolean()) {
                        a_setting.SetBinary(a_value.get<bool>());
                    } else {
                        a_setting.SetBinary(a_value.get<double>() != 0.0);
                    }
                    return true;
                case Type::kChar:
                    if (const auto value = InRange<std::int8_t>(a_value)) {
                        a_setting.SetChar(static_cast<char>(*value));
                        return true;
                    }
                    return false;
                case Type::kUChar:
                    if (const auto value = InRange<std::uint8_t>(a_value)) {
                        a_setting.SetUChar(*value);
                        return true;
                    }
                    return false;
                case Type::kInt:
                    if (const auto value = InRange<std::int32_t>(a_value)) {
                        a_setting.SetInt(*value);
                        return true;
                    }
                    return false;
                case Type::kUInt:
                    if (const auto value = InRange<std::uint32_t>(a_value)) {
                        a_setting.SetUInt(*value);
                        return true;
                    }
                    return false;
                case Type::kFloat: {
                    const auto value = a_value.get<float>();
                    if (!std::isfinite(value)) {
                        return false;
                    }
                    a_setting.SetFloat(value);
                    return true;
                }
                default:
                    return false;
                }
            } catch (...) {
                return false;
            }
        }

        bool ContainsQuery(const nlohmann::json& a_row, std::string_view a_query)
        {
            return MatchesSearchTerms(a_query, [&](std::string_view term) {
                for (const auto& [key, value] : a_row.items()) {
                    static_cast<void>(key);
                    const auto text = value.is_string() ? value.get<std::string>() :
                        value.is_number() || value.is_boolean() ? value.dump() : std::string{};
                    if (Lowercase(text).contains(term)) return true;
                }
                return false;
            });
        }

        nlohmann::json PageRows(
            std::vector<nlohmann::json> a_rows,
            const nlohmann::json& a_request,
            std::string_view a_kind)
        {
            const auto key = a_request.value("sortKey", "key");
            const auto ascending = a_request.value("ascending", true);
            std::ranges::sort(a_rows, [&](const auto& a_left, const auto& a_right) {
                const auto left = a_left.contains(key) ? a_left[key].dump(-1, ' ', false, nlohmann::json::error_handler_t::replace) : std::string{};
                const auto right = a_right.contains(key) ? a_right[key].dump(-1, ' ', false, nlohmann::json::error_handler_t::replace) : std::string{};
                return ascending ? left < right : left > right;
            });
            const auto pageSize = static_cast<std::size_t>(std::clamp(
                a_request.value("pageSize", 75), 25, 200));
            const auto total = a_rows.size();
            const auto pageCount = std::max<std::size_t>(1, (total + pageSize - 1) / pageSize);
            const auto page = std::min<std::size_t>(
                static_cast<std::size_t>(std::max(0, a_request.value("page", 0))),
                pageCount - 1);
            const auto first = std::min(page * pageSize, total);
            const auto last = std::min(first + pageSize, total);
            auto rows = nlohmann::json::array();
            for (auto index = first; index < last; ++index) {
                rows.push_back(std::move(a_rows[index]));
            }
            return {
                { "action", "requestVariablesPage" },
                { "success", true },
                { "kind", a_kind },
                { "requestID", a_request.value("requestID", std::uint64_t{ 0 }) },
                { "page", page },
                { "pageSize", pageSize },
                { "pageCount", pageCount },
                { "totalMatches", total },
                { "totalForPlugin", total },
                { "rows", std::move(rows) },
            };
        }
    }

    void DevToolsService::LoadUserState()
    {
        nlohmann::json loaded{
            { "version", 1 },
            { "bookmarks", nlohmann::json::array() },
            { "favorites", nlohmann::json::array() },
            { "favoriteCommands", nlohmann::json::array() },
        };
        const auto path = StatePath();
        bool unreadable = false;
        try {
            std::ifstream input(path);
            if (input) {
                auto parsed = nlohmann::json::parse(input);
                unreadable = !parsed.is_object();
                if (!unreadable) loaded = std::move(parsed);
            }
        } catch (const std::exception& error) {
            unreadable = true;
            REX::WARN("FusionTools could not load user state: {}", error.what());
        }
        if (unreadable) {
            // The next save replaces the file, so keep the unreadable one for repair.
            auto kept = path;
            kept += L".bad";
            std::error_code error;
            std::filesystem::copy_file(path, kept, std::filesystem::copy_options::overwrite_existing, error);
            REX::WARN("FusionTools user state is unreadable or not a JSON object; starting empty, the file is kept as {}", PathText(kept));
        }
        if (!loaded.contains("bookmarks") || !loaded["bookmarks"].is_array()) {
            loaded["bookmarks"] = nlohmann::json::array();
        }
        if (!loaded.contains("favorites") || !loaded["favorites"].is_array()) {
            loaded["favorites"] = nlohmann::json::array();
        }
        if (!loaded.contains("favoriteCommands") || !loaded["favoriteCommands"].is_array()) {
            loaded["favoriteCommands"] = nlohmann::json::array();
        }
        for (auto& bookmark : loaded["bookmarks"]) {
            Relocate(bookmark, "formID", "target");
            Relocate(bookmark, "cellFormID", "cell");
            Relocate(bookmark, "worldspaceFormID", "worldspace");
        }
        for (auto& favorite : loaded["favorites"]) {
            Relocate(favorite, "formID", favorite);
        }
        std::scoped_lock lock(userStateMutex_);
        userState_ = std::move(loaded);
    }

    bool DevToolsService::SaveUserState() const
    {
        nlohmann::json snapshot;
        {
            std::scoped_lock lock(userStateMutex_);
            snapshot = userState_;
        }
        try {
            const auto path = StatePath();
            std::filesystem::create_directories(path.parent_path());
            auto temporary = path;
            temporary += L".tmp";
            std::ofstream output(temporary, std::ios::trunc);
            output << snapshot.dump(2, ' ', false, nlohmann::json::error_handler_t::replace);
            output.close();
            if (!output || !MoveFileExW(temporary.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
                DeleteFileW(temporary.c_str());
                REX::WARN("FusionTools could not save user state; previous file retained");
                return false;
            }
            return true;
        } catch (const std::exception& error) {
            REX::WARN("FusionTools could not save user state: {}", error.what());
            return false;
        }
    }

    nlohmann::json DevToolsService::Saved(std::string a_action, std::string a_message) const
    {
        if (SaveUserState()) {
            return Success(std::move(a_action), std::move(a_message));
        }
        return Failure(std::move(a_action), i18n::Text("Changed for this session only: FusionTools.user.json could not be written"));
    }

    void DevToolsService::RecordAction(const nlohmann::json& a_result) const
    {
        auto entry = a_result;
        entry["time"] = Timestamp();
        std::scoped_lock lock(userStateMutex_);
        actionHistory_.push_front(std::move(entry));
        while (actionHistory_.size() > kMaxActionHistory) {
            actionHistory_.pop_back();
        }
    }

    nlohmann::json DevToolsService::BuildWorkspaceState() const
    {
        std::scoped_lock lock(userStateMutex_);
        return {
            { "action", "requestWorkspaceState" },
            { "success", true },
            { "bookmarks", userState_.value("bookmarks", nlohmann::json::array()) },
            { "favorites", userState_.value("favorites", nlohmann::json::array()) },
            { "favoriteCommands", userState_.value("favoriteCommands", nlohmann::json::array()) },
            { "history", actionHistory_ },
            { "statePath", PathText(StatePath()) },
        };
    }

    RE::TESObjectREFR* DevToolsService::ResolveTarget(std::string_view a_mode) const
    {
        if (a_mode == "player") {
            return RE::PlayerCharacter::GetSingleton();
        }
        if (a_mode == "console") {
            const auto selected = CurrentConsoleReference();
            if (selected || DevToolsSettings::Get().EnhancedConsole()) {
                return selected.get();
            }
            std::scoped_lock lock(selectionMutex_);
            return lastSelectedFormID_ ?
                RE::TESForm::GetFormByID<RE::TESObjectREFR>(lastSelectedFormID_) :
                nullptr;
        }
        if (a_mode != "aim") {
            return nullptr;
        }

        auto* player = RE::PlayerCharacter::GetSingleton();
        auto* cell = player ? player->GetParentCell() : nullptr;
        auto* camera = RE::Main::WorldRootCamera();
        if (!cell || !camera) {
            return nullptr;
        }
        RE::NiPoint3 origin;
        RE::NiPoint3 direction;
        camera->ViewPointToRay(0.5F, 0.5F, std::addressof(origin), std::addressof(direction));
        if (direction.Unitize() <= 0.0F) {
            return nullptr;
        }
        RE::bhkPickData pick;
        pick.SetStartEnd(origin, origin + direction * kAimRayLength);
        auto* hit = cell->Pick(pick);
        return pick.HasHit() && hit ? RE::TESObjectREFR::FindReferenceFor3D(hit) : nullptr;
    }

    nlohmann::json DevToolsService::BuildTargetInspector(std::string_view a_mode) const
    {
        auto* target = ResolveTarget(a_mode);
        if (!target) {
            return Failure("requestTargetInspector",
                a_mode == "aim" ? i18n::Text("No reference was found under the crosshair") :
                i18n::Text("No target reference is available"));
        }

        auto result = InspectReference(target);
        result["action"] = "requestTargetInspector";
        result["success"] = true;
        result["mode"] = a_mode;
        result["angle"] = {
            { "x", target->data.angle.x },
            { "y", target->data.angle.y },
            { "z", target->data.angle.z },
        };
        result["inventoryRows"] = target->inventoryList ? target->inventoryList->data.size() : 0;
        const auto details = target->As<RE::Actor>() ? result["actor"] : BuildReferenceDetails(target);
        result["inventory"] = nlohmann::json::array();
        result["inventoryAvailable"] = target->inventoryList != nullptr;
        if (details.value("success", false)) {
            for (const auto* key : {"inventory", "inventoryAvailable", "equippedItems", "equippedWeapons"})
                result[key] = details[key];
        } else if (target->inventoryList) {
            RE::BSAutoReadLock lock(target->inventoryList->rwLock);
            for (auto& item : target->inventoryList->data) {
                if (!item.object || result["inventory"].size() >= kMaxInspectorListRows) {
                    continue;
                }
                result["inventory"].push_back({
                    { "item", FormSummary(item.object) },
                    { "count", item.GetCount() },
                    { "weight", item.GetTotalWeight() },
                });
            }
        }
        result["linkedReference"] = FormSummary(target->GetLinkedRef(nullptr));
        result["owner"] = FormSummary(target->GetOwner());
        result["keywords"] = nlohmann::json::array();
        auto* targetBase = target->GetObjectReference();
        if (auto* keywordForm = targetBase ? targetBase->As<RE::BGSKeywordForm>() : nullptr) {
            keywordForm->ForEachKeyword([&](RE::BGSKeyword* a_keyword) {
                if (result["keywords"].size() >= kMaxInspectorListRows) {
                    return RE::BSContainer::ForEachResult::kStop;
                }
                result["keywords"].push_back(FormSummary(a_keyword));
                return RE::BSContainer::ForEachResult::kContinue;
            });
        }

        auto* actor = target->As<RE::Actor>();
        result["actor"] = nullptr;
        if (actor) {
            auto* base = actor->GetNPC();
            nlohmann::json actorData{
                { "level", actor->GetLevel() },
                { "race", FormSummary(actor->race) },
                { "sneaking", actor->IsSneaking() },
                { "pathing", ids::IsPathing(actor) },
                { "dead", actor->IsDead(false) },
                { "essential", base && base->IsEssential() },
                { "protected", base && base->IsProtected() },
                { "unique", base && base->IsUnique() },
                { "factions", nlohmann::json::array() },
                { "perks", nlohmann::json::array() },
                { "activeEffectCount", 0 },
                { "activeEffects", nlohmann::json::array() },
                { "currentPackage", nullptr },
                { "packageProcedure", nullptr },
                { "combatTarget", nullptr },
            };
            if (details.value("success", false)) {
                for (const auto* key : {"inventory", "inventoryAvailable", "equippedItems", "equippedWeapons", "spells", "actorValues"})
                    actorData[key] = details[key];
            }
            if (base) {
                for (const auto& faction : base->factions) {
                    if (faction.faction && actorData["factions"].size() < kMaxInspectorListRows) {
                        auto summary = FormSummary(faction.faction);
                        summary["rank"] = faction.rank;
                        actorData["factions"].push_back(std::move(summary));
                    }
                }
                for (std::uint32_t index = 0;
                     base->perks && index < base->perkCount &&
                     actorData["perks"].size() < kMaxInspectorListRows;
                     ++index) {
                    auto summary = FormSummary(base->perks[index].perk);
                    summary["rank"] = base->perks[index].currentRank;
                    actorData["perks"].push_back(std::move(summary));
                }
            }
            if (auto* effects = actor->GetActiveEffectList()) {
                actorData["activeEffectCount"] = effects->data.size();
                for (const auto& effectPointer : effects->data) {
                    auto* effect = effectPointer.get();
                    if (!effect || actorData["activeEffects"].size() >= kMaxInspectorListRows) {
                        continue;
                    }
                    actorData["activeEffects"].push_back({
                        { "spell", FormSummary(effect->spell) },
                        { "source", FormSummary(effect->source) },
                        { "magnitude", effect->magnitude },
                        { "duration", effect->duration },
                        { "elapsed", effect->elapsedSeconds },
                        { "flags", effect->flags.underlying() },
                    });
                }
            }
            if (actor->currentProcess) {
                actorData["currentPackage"] =
                    FormSummary(actor->currentProcess->currentPackage.package);
                actorData["packageProcedure"] =
                    actor->currentProcess->currentPackage.currentProcedureIndex;
                actorData["combatTarget"] =
                    FormSummary(actor->currentProcess->target.get().get());
            }
            result["actor"] = std::move(actorData);
        }
        return result;
    }

    nlohmann::json DevToolsService::ApplyTargetAction(
        std::string_view a_mode,
        std::string_view a_action) const
    {
        auto* target = ResolveTarget(a_mode);
        if (!target) {
            return Failure("targetAction", i18n::Text("Target reference is not available"));
        }
        auto* player = RE::PlayerCharacter::GetSingleton();
        if (target == player && (a_action == "disable" || a_action == "moveToPlayer")) {
            return Failure("targetAction", i18n::Text("That action is not allowed on the player"));
        }
        const auto formID = target->GetFormID();
        std::string command;
        if (a_action == "moveToPlayer") {
            command = std::format("{:08X}.moveto player", formID);
        } else if (a_action == "movePlayerToTarget") {
            command = std::format("player.moveto {:08X}", formID);
        } else if (a_action == "enable") {
            command = std::format("{:08X}.enable", formID);
        } else if (a_action == "disable") {
            command = std::format("{:08X}.disable", formID);
        } else {
            return Failure("targetAction", i18n::Text("Unknown target action"));
        }
        RE::Console::ExecuteCommand(command.c_str());
        auto result = Success("targetAction", i18n::Format("Executed {}", command));
        result["formID"] = FormIDString(formID);
        result["targetAction"] = a_action;
        return result;
    }

    nlohmann::json DevToolsService::BuildVariablesPage(const nlohmann::json& a_request) const
    {
        const auto kind = a_request.value("kind", "globals");
        if (kind == "globals") {
            auto request = a_request;
            request["kind"] = "globals";
            auto result = BuildCatalogPage(request);
            result["action"] = "requestVariablesPage";
            return result;
        }
        if (kind != "gameSettings") {
            return Failure("requestVariablesPage", i18n::Text("Unknown variable kind"));
        }
        auto* collection = RE::GameSettingCollection::GetSingleton();
        if (!collection) {
            return Failure("requestVariablesPage", i18n::Text("Game settings are not available"));
        }
        auto query = Lowercase(a_request.value("query", ""));
        if (query.size() > 160) {
            query.resize(160);
        }
        std::vector<nlohmann::json> rows;
        for (const auto& entry : collection->settings) {
            auto* setting = entry.second;
            if (!setting) {
                continue;
            }
            const auto type = setting->GetType();
            nlohmann::json row{
                { "key", std::string(setting->GetKey()) },
                { "name", std::string(setting->GetKey()) },
                { "type", SettingTypeName(type) },
                { "value", SettingValue(*setting) },
                { "editable", type == RE::Setting::SETTING_TYPE::kBinary ||
                      type == RE::Setting::SETTING_TYPE::kChar ||
                      type == RE::Setting::SETTING_TYPE::kUChar ||
                      type == RE::Setting::SETTING_TYPE::kInt ||
                      type == RE::Setting::SETTING_TYPE::kUInt ||
                      type == RE::Setting::SETTING_TYPE::kFloat },
            };
            if (ContainsQuery(row, query)) {
                rows.push_back(std::move(row));
            }
        }
        return PageRows(std::move(rows), a_request, kind);
    }

    nlohmann::json DevToolsService::SetVariable(
        std::string_view a_kind,
        std::string_view a_key,
        std::optional<std::uint32_t> a_formID,
        const nlohmann::json& a_value,
        bool a_restore) const
    {
        if (a_kind == "globals") {
            auto* global = a_formID ? RE::TESForm::GetFormByID<RE::TESGlobal>(*a_formID) : nullptr;
            if (!global) {
                return Failure("setVariable", i18n::Text("Global form was not found"));
            }
            const auto stateKey = std::format("global:{:08X}", *a_formID);
            if (!originalVariableValues_.contains(stateKey)) {
                originalVariableValues_[stateKey] = global->value;
            }
            float value = 0.0F;
            try {
                value = a_restore ? originalVariableValues_.at(stateKey).get<float>() :
                    a_value.get<float>();
            } catch (...) {
                return Failure("setVariable", i18n::Text("Global value must be numeric"));
            }
            if (!std::isfinite(value)) {
                return Failure("setVariable", i18n::Text("Global value must be finite"));
            }
            global->value = value;
            auto result = Success("setVariable",
                i18n::Format("{} set to {}", EditorID(global), value));
            result["value"] = value;
            result["formID"] = FormIDString(*a_formID);
            result["restored"] = a_restore;
            return result;
        }
        if (a_kind != "gameSettings") {
            return Failure("setVariable", i18n::Text("Unknown variable kind"));
        }
        auto* collection = RE::GameSettingCollection::GetSingleton();
        auto* setting = collection ? collection->GetSetting(a_key) : nullptr;
        if (!setting) {
            return Failure("setVariable", i18n::Text("Game setting was not found"));
        }
        const auto stateKey = std::format("setting:{}", a_key);
        if (!originalVariableValues_.contains(stateKey)) {
            originalVariableValues_[stateKey] = SettingValue(*setting);
        }
        const auto value = a_restore ? originalVariableValues_.at(stateKey) : a_value;
        if (!SetSettingValue(*setting, value)) {
            return Failure("setVariable", i18n::Text("This setting type is read-only or the value is invalid"));
        }
        auto result = Success("setVariable",
            i18n::Format("{} set to {}", a_key, SettingValue(*setting).dump(-1, ' ', false, nlohmann::json::error_handler_t::replace)));
        result["value"] = SettingValue(*setting);
        result["key"] = a_key;
        result["restored"] = a_restore;
        return result;
    }

    nlohmann::json DevToolsService::BuildCommandCatalog() const
    {
        auto commands = nlohmann::json::array({
            { { "id", "god" }, { "name", i18n::Text("Toggle God Mode") }, { "command", "tgm" }, { "category", "Player" } },
            { { "id", "collision" }, { "name", i18n::Text("Toggle Collision") }, { "command", "tcl" }, { "category", "World" } },
            { { "id", "reset-health" }, { "name", i18n::Text("Reset Health") }, { "command", "player.resethealth" }, { "category", "Player" } },
            { { "id", "reward-xp-5000" }, { "name", i18n::Text("Reward 5,000 XP") }, { "command", "CGF \"Game.RewardPlayerXP\" 5000" }, { "category", "Player" } },
            { { "id", "ai" }, { "name", i18n::Text("Toggle AI") }, { "command", "tai" }, { "category", "AI" } },
            { { "id", "combat-ai" }, { "name", i18n::Text("Toggle Combat AI") }, { "command", "tcai" }, { "category", "AI" } },
            { { "id", "free-camera" }, { "name", i18n::Text("Toggle Free Camera") }, { "command", "tfc" }, { "category", "Camera" } },
            { { "id", "freeze-camera" }, { "name", i18n::Text("Free Camera (Freeze Time)") }, { "command", "tfc 1" }, { "category", "Camera" } },
            { { "id", "menus" }, { "name", i18n::Text("Toggle Menus") }, { "command", "tm" }, { "category", "UI" } },
            { { "id", "speed-100" }, { "name", i18n::Text("Speed 100") }, { "command", "player.setav speedmult 100" }, { "category", "Player" } },
            { { "id", "speed-200" }, { "name", i18n::Text("Speed 200") }, { "command", "player.setav speedmult 200" }, { "category", "Player" } },
            { { "id", "speed-500" }, { "name", i18n::Text("Speed 500") }, { "command", "player.setav speedmult 500" }, { "category", "Player" } },
            { { "id", "speed-2000" }, { "name", i18n::Text("Speed 2000") }, { "command", "player.setav speedmult 2000" }, { "category", "Player" } },
            { { "id", "timescale-1" }, { "name", i18n::Text("Timescale 1") }, { "command", "set timescale to 1" }, { "category", "Time" } },
            { { "id", "timescale-20" }, { "name", i18n::Text("Timescale 20") }, { "command", "set timescale to 20" }, { "category", "Time" } },
        });
        if (auto* data = RE::TESDataHandler::GetSingleton()) {
            for (const auto& currency : kSeventySixCurrencies) {
                const auto* item = data->LookupForm<RE::TESObjectMISC>(
                    currency.localFormID, "SeventySix.esm");
                if (!item) {
                    continue;
                }
                commands.push_back({
                    { "id", std::format("seventysix-{}-1000", currency.id) },
                    { "name", i18n::Format("Add 1,000 {}", currency.name) },
                    { "command", std::format("player.additem {:08X} 1000", item->GetFormID()) },
                    { "category", "SeventySix Currency" },
                });
            }
        }
        auto result = SavedCommandPresets().Snapshot();
        for (const auto& preset : result["presets"]) commands.push_back(preset);
        result["action"] = "requestCommands";
        result["success"] = true;
        result["commands"] = std::move(commands);
        return result;
    }

    console::CommandHistory& DevToolsService::UserConsoleHistory() {
        static console::CommandHistory store(StateDirectory() / "FusionTools.console-history.json");
        return store;
    }

    nlohmann::json DevToolsService::ManageCommandPresets(const nlohmann::json& request) const {
        return SavedCommandPresets().Handle(request);
    }

    nlohmann::json DevToolsService::ExecuteConsoleCommand(std::string a_command) const
    {
        if (auto result = ActorLab::Command(a_command)) return *result;
        if (a_command.empty() || a_command.size() > 512 ||
            a_command.find_first_of("\r\n;") != std::string::npos) {
            return Failure("executeCommand", i18n::Text("Command must be 1-512 characters on one line"));
        }
        if (HasFormatCode(a_command)) {
            return Failure("executeCommand", i18n::Text("Commands cannot contain %, which the game console reads as a format code"));
        }
        RE::Console::ExecuteCommand(a_command.c_str());
        return Success("executeCommand", i18n::Format("Executed {}", a_command));
    }

    nlohmann::json DevToolsService::RunCommandPreset(std::string_view a_preset) const
    {
        const auto catalog = BuildCommandCatalog();
        for (const auto& command : catalog["commands"]) {
            if (command.value("id", "") == a_preset) {
                if (command.value("custom", false)) return Failure("runCommandPreset", i18n::Text("Load saved presets in the enhanced console, review the commands, then Run batch"));
                auto result = ExecuteConsoleCommand(command.value("command", ""));
                result["action"] = "runCommandPreset";
                result["preset"] = a_preset;
                return result;
            }
        }
        return Failure("runCommandPreset", i18n::Text("Unknown command preset"));
    }

    nlohmann::json DevToolsService::AddBookmark(
        std::string a_kind,
        std::string a_label,
        std::optional<std::uint32_t> a_formID) const
    {
        if (a_label.empty()) {
            a_label = a_kind == "target" ? "Target" : "Location";
        }
        if (a_label.size() > 80) {
            a_label.resize(80);
        }
        nlohmann::json bookmark{
            { "id", std::to_string(std::chrono::system_clock::now().time_since_epoch().count()) },
            { "kind", a_kind },
            { "label", std::move(a_label) },
            { "createdAt", Timestamp() },
        };
        if (a_kind == "location") {
            auto* player = RE::PlayerCharacter::GetSingleton();
            auto* cell = player ? player->GetParentCell() : nullptr;
            if (!player || !cell) {
                return Failure("addBookmark", i18n::Text("Player location is not available"));
            }
            const auto position = player->GetPosition();
            bookmark["cell"] = SavedSummary(cell);
            bookmark["cellFormID"] = FormIDString(cell->GetFormID());
            bookmark["interior"] = cell->IsInterior();
            bookmark["position"] = {
                { "x", position.x }, { "y", position.y }, { "z", position.z }
            };
            bookmark["angle"] = {
                { "x", player->data.angle.x },
                { "y", player->data.angle.y },
                { "z", player->data.angle.z },
            };
            if (cell->IsInterior()) {
                bookmark["editorID"] = EditorID(cell);
            } else if (cell->worldSpace && cell->GetCoordinates()) {
                bookmark["worldspace"] = SavedSummary(cell->worldSpace);
                bookmark["worldspaceFormID"] = FormIDString(cell->worldSpace->GetFormID());
                bookmark["gridX"] = cell->GetCoordinates()->cellX;
                bookmark["gridY"] = cell->GetCoordinates()->cellY;
            }
        } else if (a_kind == "target") {
            auto* target = a_formID ?
                RE::TESForm::GetFormByID<RE::TESObjectREFR>(*a_formID) :
                ResolveTarget("console");
            if (!target) {
                return Failure("addBookmark", i18n::Text("Target reference is not available"));
            }
            bookmark["formID"] = FormIDString(target->GetFormID());
            bookmark["target"] = SavedSummary(target);
            bookmark["base"] = SavedSummary(target->GetObjectReference());
        } else {
            return Failure("addBookmark", i18n::Text("Unknown bookmark kind"));
        }
        {
            std::scoped_lock lock(userStateMutex_);
            userState_["bookmarks"].push_back(bookmark);
        }
        auto result = Saved("addBookmark", i18n::Text("Bookmark saved"));
        result["bookmark"] = std::move(bookmark);
        return result;
    }

    nlohmann::json DevToolsService::RemoveBookmark(std::string_view a_id) const
    {
        bool removed = false;
        {
            std::scoped_lock lock(userStateMutex_);
            auto& bookmarks = userState_["bookmarks"];
            for (auto it = bookmarks.begin(); it != bookmarks.end(); ++it) {
                if (it->value("id", "") == a_id) {
                    bookmarks.erase(it);
                    removed = true;
                    break;
                }
            }
        }
        if (!removed) {
            return Failure("removeBookmark", i18n::Text("Bookmark was not found"));
        }
        return Saved("removeBookmark", i18n::Text("Bookmark removed"));
    }

    nlohmann::json DevToolsService::TeleportBookmark(std::string_view a_id) const
    {
        nlohmann::json bookmark;
        {
            std::scoped_lock lock(userStateMutex_);
            for (const auto& candidate : userState_["bookmarks"]) {
                if (candidate.value("id", "") == a_id) {
                    bookmark = candidate;
                    break;
                }
            }
        }
        if (bookmark.is_null()) {
            return Failure("teleportBookmark", i18n::Text("Bookmark was not found"));
        }
        if (bookmark.value("kind", "") == "target") {
            const auto formID = bookmark.value("formID", "");
            if (formID.empty()) {
                return Failure("teleportBookmark", i18n::Text("Target bookmark has no FormID"));
            }
            RE::Console::ExecuteCommand(std::format("player.moveto {}", formID).c_str());
            return Success("teleportBookmark", i18n::Text("Teleporting to bookmarked target"));
        }

        auto* player = RE::PlayerCharacter::GetSingleton();
        auto* currentCell = player ? player->GetParentCell() : nullptr;
        const auto cellFormID = bookmark.value("cellFormID", "");
        if (currentCell && FormIDString(currentCell->GetFormID()) == cellFormID) {
            {
                std::scoped_lock lock(userStateMutex_);
                pendingBookmarkTeleport_ = bookmark;
            }
            ApplyPendingBookmarkTeleport();
            return Success("teleportBookmark", i18n::Text("Moved to bookmarked position"));
        }

        std::string command;
        if (bookmark.value("interior", false)) {
            const auto editorID = bookmark.value("editorID", "");
            if (editorID.empty()) {
                return Failure("teleportBookmark", i18n::Text("Interior bookmark has no EditorID"));
            }
            command = std::format("coc {}", editorID);
        } else {
            const auto worldspace = bookmark.value("worldspaceFormID", "");
            if (worldspace.empty()) {
                return Failure("teleportBookmark", i18n::Text("Exterior bookmark has no worldspace"));
            }
            command = std::format(
                "cow {} {} {}",
                worldspace,
                bookmark.value("gridX", 0),
                bookmark.value("gridY", 0));
        }
        {
            std::scoped_lock lock(userStateMutex_);
            pendingBookmarkTeleport_ = bookmark;
        }
        RE::Console::ExecuteCommand(command.c_str());
        return Success("teleportBookmark", i18n::Text("Teleporting to bookmarked location"));
    }

    void DevToolsService::ApplyPendingBookmarkTeleport() const
    {
        std::optional<nlohmann::json> pending;
        {
            std::scoped_lock lock(userStateMutex_);
            pending = pendingBookmarkTeleport_;
        }
        if (!pending) {
            return;
        }
        auto* player = RE::PlayerCharacter::GetSingleton();
        auto* cell = player ? player->GetParentCell() : nullptr;
        if (!player || !cell) {
            return;
        }
        if (FormIDString(cell->GetFormID()) != pending->value("cellFormID", "")) {
            // The travel landed elsewhere: left armed, it would fire on a later visit to that cell.
            std::scoped_lock lock(userStateMutex_);
            pendingBookmarkTeleport_.reset();
            return;
        }
        // Runs in the PositionPlayerEvent sink; a hand-edited bookmark must not throw there on every load.
        try {
            const auto& position = pending->at("position");
            const RE::NiPoint3 point{
                position.value("x", 0.0F),
                position.value("y", 0.0F),
                position.value("z", 0.0F),
            };
            player->SetPosition(point, true);
            if (pending->contains("angle")) {
                const auto& angle = pending->at("angle");
                player->SetAngleOnReference({
                    angle.value("x", 0.0F),
                    angle.value("y", 0.0F),
                    angle.value("z", 0.0F),
                });
            }
        } catch (const std::exception& error) {
            REX::WARN("FusionTools skipped a malformed bookmark: {}", error.what());
        }
        std::scoped_lock lock(userStateMutex_);
        pendingBookmarkTeleport_.reset();
    }

    nlohmann::json DevToolsService::ToggleFavorite(
        std::uint32_t a_formID,
        std::string a_kind) const
    {
        auto* form = RE::TESForm::GetFormByID(a_formID);
        if (!form) {
            return Failure("toggleFavorite", i18n::Text("Form was not found"));
        }
        bool favorite = true;
        {
            std::scoped_lock lock(userStateMutex_);
            auto& favorites = userState_["favorites"];
            for (auto it = favorites.begin(); it != favorites.end(); ++it) {
                if (it->value("formID", "") == FormIDString(a_formID) &&
                    it->value("kind", "") == a_kind) {
                    favorites.erase(it);
                    favorite = false;
                    break;
                }
            }
            if (favorite) {
                auto entry = SavedSummary(form);
                entry["kind"] = std::move(a_kind);
                favorites.push_back(std::move(entry));
            }
        }
        auto result = Saved("toggleFavorite", favorite ? i18n::Text("Favorite saved") : i18n::Text("Favorite removed"));
        result["favorite"] = favorite;
        result["formID"] = FormIDString(a_formID);
        return result;
    }

    nlohmann::json DevToolsService::ToggleCommandFavorite(std::string a_preset) const
    {
        bool favorite = true;
        {
            std::scoped_lock lock(userStateMutex_);
            auto& favorites = userState_["favoriteCommands"];
            for (auto it = favorites.begin(); it != favorites.end(); ++it) {
                if (it->get<std::string>() == a_preset) {
                    favorites.erase(it);
                    favorite = false;
                    break;
                }
            }
            if (favorite) {
                favorites.push_back(a_preset);
            }
        }
        auto result = Saved(
            "toggleCommandFavorite",
            favorite ? i18n::Text("Command favorite saved") : i18n::Text("Command favorite removed"));
        result["favorite"] = favorite;
        result["preset"] = std::move(a_preset);
        return result;
    }

    nlohmann::json DevToolsService::ClearActionHistory() const
    {
        std::scoped_lock lock(userStateMutex_);
        actionHistory_.clear();
        return Success("clearHistory", i18n::Text("Action history cleared"));
    }

    nlohmann::json DevToolsService::ExportDiagnostics(const nlohmann::json& a_payload) const
    {
        nlohmann::json report{
            { "exportedAt", Timestamp() },
            { "cell", BuildCellSnapshot(true) },
            { "loading", BuildLoadingEvents() },
            { "consoleTarget", BuildTargetInspector("console") },
            { "workspace", BuildWorkspaceState() },
            { "uiContext", a_payload },
        };
        try {
            const auto directory = StateDirectory() / "FusionTools_Exports";
            std::filesystem::create_directories(directory);
            const auto path = directory / std::format(
                "FusionTools_Diagnostics_{}.json", FileTimestamp());
            std::ofstream output(path, std::ios::trunc);
            output << report.dump(2, ' ', false, nlohmann::json::error_handler_t::replace);
            auto result = Success("exportDiagnostics", i18n::Text("Diagnostics exported"));
            result["path"] = PathText(path);
            return result;
        } catch (const std::exception& error) {
            return Failure("exportDiagnostics", error.what());
        }
    }

    nlohmann::json DevToolsService::DumpQuestVariables(std::uint32_t a_formID) const
    {
        auto* quest = RE::TESForm::GetFormByID<RE::TESQuest>(a_formID);
        if (!quest) {
            return Failure("dumpQuestVariables", i18n::Text("Quest form was not found"));
        }
        auto* consoleLog = RE::ConsoleLog::GetSingleton();
        if (!consoleLog) {
            return Failure("dumpQuestVariables", i18n::Text("Console log is not available"));
        }

        const auto editorID = EditorID(quest);
        const auto questArgument = editorID.empty() ? FormIDString(a_formID) : editorID;
        const auto command = std::format("sqv {}", questArgument);
        const auto beforeCommand = ConsoleBufferText(*consoleLog);
        const auto now = std::chrono::steady_clock::now();
        {
            std::scoped_lock lock(questVariableDumpMutex_);
            if (pendingQuestVariableDump_) {
                return Failure("dumpQuestVariables", i18n::Text("Another SQV capture is still running"));
            }
            pendingQuestVariableDump_ = PendingQuestVariableDump{
                .formID = a_formID,
                .questArgument = questArgument,
                .command = command,
                .bufferBeforeCommand = beforeCommand,
                .latestBuffer = beforeCommand,
                .startedAt = now,
                .lastChangedAt = now,
            };
        }

        RE::Console::ExecuteCommand(command.c_str());
        {
            std::scoped_lock lock(questVariableDumpMutex_);
            if (pendingQuestVariableDump_) {
                pendingQuestVariableDump_->latestBuffer = ConsoleBufferText(*consoleLog);
                pendingQuestVariableDump_->lastChangedAt = std::chrono::steady_clock::now();
            }
        }

        REX::INFO("Quest SQV capture started: {} ({})", questArgument, FormIDString(a_formID));
        auto result = Success(
            "dumpQuestVariables",
            i18n::Format("Capturing SQV output for {}", questArgument));
        result["formID"] = FormIDString(a_formID);
        result["command"] = command;
        result["queued"] = true;
        return result;
    }

    std::optional<nlohmann::json> DevToolsService::PollQuestVariableDump()
    {
        constexpr auto settleDelay = std::chrono::milliseconds(600);
        constexpr auto captureTimeout = std::chrono::seconds(5);
        auto* consoleLog = RE::ConsoleLog::GetSingleton();
        if (!consoleLog) {
            std::scoped_lock lock(questVariableDumpMutex_);
            if (!pendingQuestVariableDump_) {
                return std::nullopt;
            }
            pendingQuestVariableDump_.reset();
            return Failure("dumpQuestVariables", i18n::Text("Console log became unavailable during SQV capture"));
        }

        std::optional<PendingQuestVariableDump> completed;
        bool timedOut = false;
        {
            std::scoped_lock lock(questVariableDumpMutex_);
            if (!pendingQuestVariableDump_) {
                return std::nullopt;
            }

            const auto now = std::chrono::steady_clock::now();
            const auto currentBuffer = ConsoleBufferText(*consoleLog);
            if (currentBuffer != pendingQuestVariableDump_->latestBuffer) {
                pendingQuestVariableDump_->latestBuffer = currentBuffer;
                pendingQuestVariableDump_->lastChangedAt = now;
                pendingQuestVariableDump_->deferredOutputObserved = true;
            }

            timedOut = now - pendingQuestVariableDump_->startedAt >= captureTimeout;
            const auto settled = pendingQuestVariableDump_->deferredOutputObserved &&
                                 now - pendingQuestVariableDump_->lastChangedAt >= settleDelay;
            if (!settled && !timedOut) {
                return std::nullopt;
            }
            completed = std::move(pendingQuestVariableDump_);
            pendingQuestVariableDump_.reset();
        }

        const auto consoleOutput = AppendedConsoleText(
            completed->bufferBeforeCommand,
            completed->latestBuffer);

        try {
            const auto directory = StateDirectory() / "FusionTools_Exports" / "QuestVariables";
            std::filesystem::create_directories(directory);
            const auto path = directory / std::format(
                "SQV_{}_{}_{}.txt",
                FileNamePart(completed->questArgument),
                FormIDString(completed->formID),
                FileTimestamp());
            std::ofstream output(path, std::ios::binary | std::ios::trunc);
            output << "FusionTools SQV capture\n"
                   << "Captured: " << Timestamp() << '\n'
                   << "Command: " << completed->command << '\n'
                   << "Quest: " << completed->questArgument << '\n'
                   << "FormID: 0x" << FormIDString(completed->formID) << "\n\n"
                   << consoleOutput;
            output.flush();
            if (!output) {
                return Failure("dumpQuestVariables", i18n::Text("Could not write the SQV dump"));
            }

            REX::INFO("Quest SQV capture completed: {} ({}) bytes={} deferredOutput={} timedOut={} path={}",
                completed->questArgument, FormIDString(completed->formID), consoleOutput.size(),
                completed->deferredOutputObserved, timedOut, PathText(path));
            auto result = timedOut && !completed->deferredOutputObserved ?
                              Failure("dumpQuestVariables", i18n::Format("SQV output timed out; partial capture saved to {}", PathText(path))) :
                              Success("dumpQuestVariables", i18n::Format("SQV dumped to {}", PathText(path)));
            result["formID"] = FormIDString(completed->formID);
            result["command"] = completed->command;
            result["path"] = PathText(path);
            result["outputBytes"] = consoleOutput.size();
            result["timedOut"] = timedOut;
            return result;
        } catch (const std::exception& error) {
            return Failure("dumpQuestVariables", error.what());
        }
    }
}
