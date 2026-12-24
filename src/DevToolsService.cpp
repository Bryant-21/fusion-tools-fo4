#include "DevToolsService.h"

#include "fusionframework/Paths.h"
#include "AnimEventProbe.h"

#include "DevToolsSettings.h"
#include "GameIDs.h"
#include "GameText.h"
#include "ActorLab.h"
#include "EditorIDIndex.h"
#include "PluginEditorIDReader.h"
#include "RecordPlugins.h"
#include "TargetedConsoleCommand.h"
#include "ItemFlags.h"
#include "SearchQuery.h"
#include "F4FSMaterialInfo.h"
#include "UiBridge.h"
#include "ui/ConsoleSelection.h"
#include "ui/UiText.h"
#include "console/ConsoleBackend.h"
#include "WeaponGraphProbe.h"
#include "fusionframework/ActorValues.h"
#include "fusionui/fo4/MenuRefs.h"

#include <charconv>
#include <numeric>
#include <Windows.h>
#undef ERROR

#include <RE/A/ActiveEffectList.h>
#include <RE/A/ActorEquipManager.h>
#include <RE/B/BSGeometry.h>
#include <RE/B/BSLightingShaderMaterialBase.h>
#include <RE/B/BSResource.h>
#include <RE/B/BSResource_Stream.h>
#include <RE/B/BGSStoryManagerEventNode.h>
#include <RE/B/BGSStoryManagerQuestNode.h>
#include <RE/B/BGSScriptEvent.h>
#include <RE/B/BGSStoryEventManager.h>
#include <RE/B/BSShaderProperty.h>
#include <RE/B/BSScript_IObjectHandlePolicy.h>
#include <RE/B/BSScript_IStackCallbackFunctor.h>
#include <RE/B/BSScript_IVirtualMachine.h>
#include <RE/B/BSScript_Variable.h>
#include <RE/B/BSScriptUtil.h>
#include <RE/B/BSStringT.h>
#include <RE/B/BSTextureSet.h>
#include <RE/B/BSUtilities.h>
#include <RE/B/BSVisit.h>
#include <RE/B/bhkPhysicsSystem.h>
#include <RE/B/bhkPickData.h>
#include <RE/C/Console.h>
#include <RE/C/ConsoleLog.h>
#include <RE/E/EXTERIOR_DATA.h>
#include <RE/E/EXTRA_DATA_TYPE.h>
#include <RE/E/ExtraDataList.h>
#include <RE/H/hknpBody.h>
#include <RE/H/hknpBodyCinfo.h>
#include <RE/H/hknpCapsuleShape.h>
#include <RE/H/hknpMotionCinfo.h>
#include <RE/H/hknpPhysicsSystem.h>
#include <RE/H/hknpPhysicsSystemData.h>
#include <RE/H/hknpShape.h>
#include <RE/G/GameScript.h>
#include <RE/N/NiRTTI.h>
#include <RE/Q/QUEST_STAGE_DATA.h>
#include <RE/T/TES.h>
#include <RE/T/TESModel.h>

#include <array>
#include <bit>
#include <cctype>
#include <cmath>
#include <ctime>

namespace RE::BSScript {
    // CommonLib declares this destructor but does not provide its definition.
    IStackCallbackFunctor::~IStackCallbackFunctor() = default;
}

namespace RE::BSVisit {
    // This CommonLib fork's header declares these two overloads const, while its linked
    // implementation takes NiAVObject*. Declare the implementation signatures locally.
    BSVisitControl TraverseScenegraphGeometries(
        NiAVObject* a_object, std::function<BSVisitControl(BSGeometry*)> a_func);
    BSVisitControl TraverseScenegraphObjects(
        NiAVObject* a_object, std::function<BSVisitControl(NiAVObject*)> a_func);
}

namespace fusiontools {
    namespace {
        constexpr std::size_t kMaxLoadingEvents = 200;
        constexpr std::size_t kMaxCellReferencesToScan = 4096;
        constexpr std::size_t kMaxModelResourcesToCheck = 512;
        constexpr std::size_t kMaxCellCandidates = 250;
        constexpr std::size_t kMaxTextureResourcesToCheck = 128;
        constexpr std::size_t kMaxCollisionObjectsToReport = 64;
        constexpr std::size_t kMaxExteriorGridEntries = 4096 * 4096;
        constexpr double kExteriorCellWorldUnits = 4096.0;

        struct ExteriorCellKey {
            std::uint32_t worldspaceFormID;
            std::int32_t gridX;
            std::int32_t gridY;

            bool operator==(const ExteriorCellKey&) const = default;
        };

        struct ExteriorCellKeyHash {
            std::size_t operator()(const ExteriorCellKey& a_key) const noexcept
            {
                auto seed = std::hash<std::uint32_t>{}(a_key.worldspaceFormID);
                seed ^= std::hash<std::int32_t>{}(a_key.gridX) + 0x9E3779B9 +
                    (seed << 6) + (seed >> 2);
                seed ^= std::hash<std::int32_t>{}(a_key.gridY) + 0x9E3779B9 +
                    (seed << 6) + (seed >> 2);
                return seed;
            }
        };

        using WorldspaceOffsetMap =
            RE::NiTMap<RE::TESFile*, RE::TESWorldSpace::OFFSET_DATA*>;
        using WorldspaceOffsetMapItem = WorldspaceOffsetMap::value_type;

        struct WorldspaceOffsetMapView {
            void* vtable;
            std::uint32_t capacity;
            std::uint32_t pad0C;
            WorldspaceOffsetMapItem** buckets;
            std::uint32_t size;
            std::uint32_t pad1C;
        };
        static_assert(sizeof(WorldspaceOffsetMapView) == 0x20);
        static_assert(sizeof(WorldspaceOffsetMap) == sizeof(WorldspaceOffsetMapView));

        template <class Callback>
        void ForEachWorldspaceOffset(const WorldspaceOffsetMap& a_map, Callback&& a_callback)
        {
            const auto* view = reinterpret_cast<const WorldspaceOffsetMapView*>(
                std::addressof(a_map));
            if (!view->buckets || view->capacity == 0 || view->capacity > 1'000'000) {
                return;
            }
            std::size_t visited = 0;
            for (std::uint32_t bucket = 0; bucket < view->capacity && visited < view->size; ++bucket) {
                for (auto* item = view->buckets[bucket]; item && visited < view->size;
                     item = item->next, ++visited) {
                    a_callback(item->first, item->second);
                }
            }
        }

        std::optional<std::int32_t> ExteriorCellCoordinate(float a_worldCoordinate)
        {
            if (!std::isfinite(a_worldCoordinate)) {
                return std::nullopt;
            }
            const auto coordinate = std::floor(
                static_cast<double>(a_worldCoordinate) / kExteriorCellWorldUnits);
            if (coordinate < std::numeric_limits<std::int32_t>::min() ||
                coordinate > std::numeric_limits<std::int32_t>::max()) {
                return std::nullopt;
            }
            return static_cast<std::int32_t>(coordinate);
        }

        // Bytes that can be read from a_address up to the end of its committed pages; 0 when none can.
        std::size_t ReadableBytes(const void* a_address)
        {
            constexpr DWORD kReadable = PAGE_READONLY | PAGE_READWRITE | PAGE_WRITECOPY | PAGE_EXECUTE_READ |
                PAGE_EXECUTE_READWRITE | PAGE_EXECUTE_WRITECOPY;
            MEMORY_BASIC_INFORMATION region{};
            if (!::VirtualQuery(a_address, &region, sizeof(region)) || region.State != MEM_COMMIT ||
                (region.Protect & kReadable) == 0 || (region.Protect & PAGE_GUARD) != 0) {
                return 0;
            }
            return static_cast<std::size_t>(static_cast<const std::byte*>(region.BaseAddress) + region.RegionSize -
                static_cast<const std::byte*>(a_address));
        }

        std::shared_mutex formEditorIDMutex;
        editorids::Map formEditorIDs;
        editorids::Index formEditorIDIndex;

        struct QuestStageView {
            std::byte stageItems[0x18];
            RE::QUEST_STAGE_DATA data;
            std::uint32_t pad1C;
        };
        static_assert(sizeof(QuestStageView) == 0x20);
        static_assert(offsetof(QuestStageView, data) == 0x18);

        struct StoryEventMemberView {
            std::uint32_t type;
            std::uint32_t uniqueID;
            RE::BSString name;
        };
        static_assert(sizeof(StoryEventMemberView) == 0x18);
        static_assert(offsetof(StoryEventMemberView, name) == 0x8);

        struct RegisteredStoryEventView {
            std::uint32_t uniqueID;
            std::uint32_t pad04;
            RE::BSTArray<StoryEventMemberView>* members;
            RE::BSString name;
            bool immediate;
            std::byte pad21[7];
        };
        static_assert(sizeof(RegisteredStoryEventView) == 0x28);
        static_assert(offsetof(RegisteredStoryEventView, name) == 0x10);
        static_assert(offsetof(RegisteredStoryEventView, immediate) == 0x20);

        struct HknpMaterialView {
            RE::hkStringPtr name;
            std::uint32_t isExclusive;
            std::uint32_t flags;
            std::uint8_t triggerType;
            std::uint8_t triggerManifoldTolerance;
            std::int16_t dynamicFriction;
            std::int16_t staticFriction;
            std::int16_t restitution;
            std::uint8_t frictionCombinePolicy;
            std::uint8_t restitutionCombinePolicy;
            std::int16_t weldingTolerance;
            float maxContactImpulse;
            float fractionOfClippedImpulseToApply;
            std::uint8_t massChangerCategory;
            std::byte pad25;
            std::int16_t massChangerHeavyObjectFactor;
            std::int16_t softContactForceFactor;
            std::int16_t softContactDampFactor;
            std::uint8_t softContactSeparationVelocity;
            std::byte pad2D[3];
            void* surfaceVelocity;
            std::int16_t disablingCollisionsBetweenConvexDynamicObjectsDistance;
            std::byte pad3A[6];
            std::uint64_t userData;
            bool isShared;
            std::byte pad49[7];
        };
        static_assert(sizeof(HknpMaterialView) == 0x50);
        static_assert(offsetof(HknpMaterialView, dynamicFriction) == 0x12);
        static_assert(offsetof(HknpMaterialView, maxContactImpulse) == 0x1C);
        static_assert(offsetof(HknpMaterialView, surfaceVelocity) == 0x30);
        static_assert(offsetof(HknpMaterialView, userData) == 0x40);

        std::string FormIDString(std::uint32_t a_formID)
        {
            return std::format("{:08X}", a_formID);
        }

        std::string EditorID(const RE::TESForm* a_form)
        {
            if (!a_form) {
                return "";
            }
            auto editorID = SafeText(a_form->GetFormEditorID());
            if (!editorID.empty()) {
                return editorID;
            }
            std::shared_lock lock(formEditorIDMutex);
            const auto found = formEditorIDs.find(a_form->GetFormID());
            return found != formEditorIDs.end() ? Utf8(found->second) : "";
        }

        std::size_t RefreshFormEditorIDs()
        {
            editorids::Map refreshed;
            std::size_t weaponCount = 0;
            const auto& [forms, lock] = RE::TESForm::GetAllFormsByEditorID();
            RE::BSAutoReadLock readLock{ lock };
            if (forms) {
                refreshed.reserve(forms->size());
                for (const auto& entry : *forms) {
                    auto* form = entry.second;
                    if (form && !entry.first.empty()) {
                        refreshed.emplace(form->GetFormID(), entry.first.c_str());
                        if (form->Is(RE::ENUM_FORM_ID::kWEAP)) {
                            ++weaponCount;
                        }
                    }
                }
            }
            const auto count = refreshed.size();
            std::unique_lock cacheLock(formEditorIDMutex);
            formEditorIDIndex.clear();
            formEditorIDs = std::move(refreshed);
            REX::INFO("FusionTools EditorID source map: {} records, {} weapons", count, weaponCount);
            return count;
        }

        PluginEditorIDSource CapturePluginEditorIDSource(const RE::TESFile* a_file)
        {
            PluginEditorIDSource source;
            if (!a_file) {
                return source;
            }

            source.filename = a_file->GetFilename();
            const auto root = fusionframework::paths::GameRoot();
            const std::filesystem::path configuredPath{ a_file->path };
            if (!configuredPath.empty()) {
                const auto candidate = configuredPath.is_absolute() ?
                                           configuredPath / source.filename :
                                           root / configuredPath / source.filename;
                std::error_code error;
                if (std::filesystem::exists(candidate, error)) {
                    source.path = candidate;
                }
            }
            if (source.path.empty()) {
                source.path = root / "Data" / source.filename;
            }

            source.owners.reserve(static_cast<std::size_t>(a_file->masterCount) + 1);
            for (std::size_t index = 0; index <= a_file->masterCount; ++index) {
                const RE::TESFile* owner = index < a_file->masterCount ?
                                               (a_file->masterPtrs ? a_file->masterPtrs[index] : nullptr) :
                                               a_file;
                PluginEditorIDOwner capturedOwner;
                if (owner && owner->compileIndex != 0xFF) {
                    if (owner->IsLight()) {
                        capturedOwner.prefix = 0xFE000000 |
                            (static_cast<std::uint32_t>(owner->smallFileCompileIndex) << 12);
                        capturedOwner.objectMask = 0x00000FFF;
                    } else {
                        capturedOwner.prefix =
                            static_cast<std::uint32_t>(owner->compileIndex) << 24;
                        capturedOwner.objectMask = 0x00FFFFFF;
                    }
                }
                source.owners.push_back(capturedOwner);
            }
            return source;
        }

        std::string FormName(const RE::TESForm* a_form)
        {
            if (!a_form) {
                return "";
            }
            const auto name = RE::TESFullName::GetFullName(*a_form);
            if (!name.empty()) {
                return Utf8(name);
            }
            return EditorID(a_form);
        }

        bool QuestIsRunning(const RE::TESQuest* a_quest)
        {
            using func_t = bool(const RE::TESQuest*);
            static REL::Relocation<func_t> func{ REL::ID({ 217396, 2192471 }) };
            return a_quest && func(a_quest);
        }

        bool QuestIsEventScoped(const RE::TESQuest* a_quest)
        {
            return a_quest && a_quest->eventID != 0;
        }

        const char* StoryEventMemberType(std::uint32_t a_type)
        {
            switch (a_type) {
            case 0: return "Reference";
            case 1: return "Form";
            case 2: return "Location";
            case 3: return "Value";
            case 4: return "Keyword";
            default: return "Unknown";
            }
        }

        const char* WeaponCategory(const RE::TESObjectWEAP* a_weapon)
        {
            if (a_weapon->IsGunWeapon()) {
                return "Gun";
            }
            if (a_weapon->IsMeleeWeapon()) {
                return "Melee";
            }
            if (a_weapon->IsThrownWeapon()) {
                return "Thrown";
            }
            return "Other";
        }

        // Actor::Get(Permanent)ActorValue trusts kCache/kCachePermenant and indexes the cache without checking the
        // slot; mods copying a cached vanilla AV (Rads2..6 in TheGlowingNightmare.esp) get the flag but slot -1.
        // Read 0 there, as the engine's own float GetCachedActorValue does.
        float CurrentActorValue(RE::Actor& a_actor, const RE::ActorValueInfo& a_value)
        {
            using Flag = RE::ActorValue::Flags;
            if (fusionframework::actorvalues::Flags(a_value).any(Flag::kCache) &&
                fusionframework::actorvalues::FullCacheIndex(a_value) < 0) {
                return 0.0f;
            }
            return a_actor.GetActorValue(a_value);
        }

        float PermanentActorValue(RE::Actor& a_actor, const RE::ActorValueInfo& a_value)
        {
            using Flag = RE::ActorValue::Flags;
            if (fusionframework::actorvalues::Flags(a_value).any(Flag::kCachePermenant) &&
                fusionframework::actorvalues::PermanentCacheIndex(a_value) < 0) {
                return 0.0f;
            }
            return a_actor.GetPermanentActorValue(a_value);
        }

        const char* ActorValueTypeName(RE::ActorValue::AVType a_type)
        {
            using Type = RE::ActorValue::AVType;
            switch (a_type) {
            case Type::kDerivedAttribute: return "Derived";
            case Type::kAttribute: return "Attribute";
            case Type::kSkill: return "Skill";
            case Type::kAIAttribute: return "AI";
            case Type::kResistance: return "Resistance";
            case Type::kCondition: return "Condition";
            case Type::kCharge: return "Charge";
            case Type::kIntValue: return "Integer";
            case Type::kVariable: return "Variable";
            case Type::kResource: return "Resource";
            default: return "Unknown";
            }
        }

        std::string WeatherCategory(const RE::TESWeather* a_weather)
        {
            if (!a_weather) {
                return "Unknown";
            }
            using Flag = RE::TESWeather::WeatherDataFlags;
            const auto flags = static_cast<std::uint8_t>(
                a_weather->weatherData[static_cast<std::size_t>(RE::TESWeather::WeatherData::kFlags)]);
            const auto has = [flags](Flag a_flag) {
                return (flags & static_cast<std::uint8_t>(a_flag)) != 0;
            };
            if (has(Flag::kSnow)) {
                return "Snow";
            }
            if (has(Flag::kRainy)) {
                return "Rain";
            }
            if (has(Flag::kCloudy)) {
                return "Cloudy";
            }
            if (has(Flag::kPleasant)) {
                return "Pleasant";
            }
            return a_weather->precipitationData ? "Precipitation" : "Other";
        }

        std::string Lowercase(std::string a_text)
        {
            std::ranges::transform(a_text, a_text.begin(), [](unsigned char a_character) {
                return static_cast<char>(std::tolower(a_character));
            });
            return a_text;
        }

        std::string JsonScalarText(const nlohmann::json& a_value)
        {
            if (a_value.is_string()) {
                return a_value.get<std::string>();
            }
            if (a_value.is_number() || a_value.is_boolean()) {
                return a_value.dump();
            }
            return {};
        }

        // Numbers and the FormID stay out: a short query like "50" would otherwise match nearly every row.
        std::string SearchText(const nlohmann::json& a_row)
        {
            std::string text;
            for (const auto& [key, value] : a_row.items()) {
                if (key == "formID" || !value.is_string() || value.get_ref<const std::string&>().empty()) {
                    continue;
                }
                text += Lowercase(value.get<std::string>());
                text += '';
            }
            return text;
        }

        std::string_view FormIDQuery(std::string_view a_query)
        {
            const bool prefixed = a_query.starts_with("0x");
            if (prefixed) {
                a_query.remove_prefix(2);
            }
            const bool hex = !a_query.empty() && a_query.size() <= 8 &&
                             std::ranges::all_of(a_query, [](unsigned char a_character) { return std::isxdigit(a_character) != 0; });
            return hex && (prefixed || a_query.size() >= 4) ? a_query : std::string_view{};
        }

        constexpr std::array<std::string_view, 10> kSpawnKinds{
            "ammo", "aid", "misc", "keys", "books", "containers", "furniture", "activators", "statics", "spells"
        };

        bool IsSpawnKind(std::string_view a_kind)
        {
            return std::ranges::find(kSpawnKinds, a_kind) != kSpawnKinds.end();
        }

        bool IsInventorySpawnKind(std::string_view a_kind)
        {
            return a_kind == "ammo" || a_kind == "aid" || a_kind == "misc" || a_kind == "keys" || a_kind == "books";
        }

        constexpr std::size_t kCatalogCacheRowBudget = 600'000;

        // Fallout4.esm keywords; FO4 ARMO has no armor/clothing type, and base DR alone misfiles suits.
        constexpr RE::TESFormID kApparelTypeClothing = 0x0004A0A8;
        constexpr RE::TESFormID kVendorItemClothing = 0x0008F95B;

        bool IsClothing(const RE::TESObjectARMO* a_armor)
        {
            return a_armor->HasKeywordID(kApparelTypeClothing) || a_armor->HasKeywordID(kVendorItemClothing) ||
                   a_armor->armorData.rating == 0;
        }

        // Slot names come from the armor's own race (HumanRace for player apparel), as the CK shows them.
        nlohmann::json ArmorSlots(const RE::TESObjectARMO* a_armor)
        {
            const auto* player = RE::PlayerCharacter::GetSingleton();
            const auto* race = a_armor->formRace ? a_armor->formRace : player ? player->race : nullptr;
            auto slots = nlohmann::json::array();
            const auto mask = a_armor->bipedModelData.bipedObjectSlots;
            for (unsigned bit = 0; bit < 32; ++bit)
                if (mask & (1u << bit))
                    slots.push_back({{"slot", 30 + bit}, {"name", race ? SafeText(race->bipedObjectNames[bit].c_str()) : std::string{}}});
            return slots;
        }

        const RE::TESLeveledList* LeveledListOf(const RE::TESForm* a_form)
        {
            if (!a_form) {
                return nullptr;
            }
            if (const auto* items = a_form->As<RE::TESLevItem>()) {
                return items;
            }
            if (const auto* npcs = a_form->As<RE::TESLevCharacter>()) {
                return npcs;
            }
            return nullptr;
        }

        template <class Fn>
        void ForEachLeveledEntry(const RE::TESLeveledList& a_list, Fn&& a_fn)
        {
            const auto base = static_cast<std::uint8_t>(a_list.baseListCount);
            for (std::uint8_t index = 0; a_list.leveledLists && index < base; ++index) {
                a_fn(a_list.leveledLists[index]);
            }
            const auto added = static_cast<std::uint8_t>(a_list.scriptListCount);
            for (std::uint8_t index = 0; a_list.scriptAddedLists && index < added; ++index) {
                if (a_list.scriptAddedLists[index]) {
                    a_fn(*a_list.scriptAddedLists[index]);
                }
            }
        }

        std::size_t LeveledEntryCount(const RE::TESLeveledList& a_list)
        {
            std::size_t count = 0;
            ForEachLeveledEntry(a_list, [&](const RE::LEVELED_OBJECT&) { ++count; });
            return count;
        }

        // LVLF bits, as the Creation Kit names them.
        std::string LeveledFlags(std::int8_t a_flags)
        {
            const auto flags = static_cast<std::uint8_t>(a_flags);
            std::string text;
            const auto add = [&](std::uint8_t a_bit, std::string_view a_name) {
                if (flags & a_bit) {
                    text += text.empty() ? "" : ", ";
                    text += a_name;
                }
            };
            add(0x01, "All levels <= PC");
            add(0x02, "Each item in count");
            add(0x04, "Use all");
            add(0x08, "Special loot");
            return text;
        }

        // Placed-reference catalogs share one index; the kind picks the rows shown.
        bool IsReferenceKind(std::string_view a_kind)
        {
            return a_kind == "refs" || a_kind == "refCharacters" || a_kind == "refItems";
        }

        std::string_view ReferenceGroup(const RE::TESForm* a_base)
        {
            switch (a_base->GetFormType()) {
            case RE::ENUM_FORM_ID::kNPC_:
                return "Character";
            case RE::ENUM_FORM_ID::kWEAP:
            case RE::ENUM_FORM_ID::kARMO:
            case RE::ENUM_FORM_ID::kAMMO:
            case RE::ENUM_FORM_ID::kALCH:
            case RE::ENUM_FORM_ID::kMISC:
            case RE::ENUM_FORM_ID::kBOOK:
            case RE::ENUM_FORM_ID::kKEYM:
            case RE::ENUM_FORM_ID::kNOTE:
            case RE::ENUM_FORM_ID::kINGR:
                return "Item";
            default:
                return "Other";
            }
        }

        bool IsPersistentReference(const RE::TESObjectREFR* a_ref)
        {
            return (a_ref->formFlags & (1u << 10)) != 0;
        }

        // Catalogs whose rows show live game state are rebuilt on every request instead of cached.
        bool IsLiveCatalog(std::string_view a_kind)
        {
            return a_kind == "quests" || a_kind == "weathers" || a_kind == "actorValues" || a_kind == "globals";
        }
    }

    struct DevToolsService::PreparedCatalog {
        std::vector<std::vector<std::uint8_t>> rows;  // CBOR
        std::vector<std::string> searchText;
        std::vector<std::string> formIDs;  // lowercase hex
        std::size_t totalForPlugin{0};
        bool sorted{false};
        std::string sortKey;
        bool ascending{true};
        std::vector<std::uint32_t> order;
        std::uint64_t lastUse{0};
    };

    namespace {
        using PreparedCatalog = DevToolsService::PreparedCatalog;

        std::shared_ptr<PreparedCatalog> PrepareCatalog(std::vector<nlohmann::json>&& a_rows, std::size_t a_totalForPlugin)
        {
            auto prepared = std::make_shared<PreparedCatalog>();
            prepared->totalForPlugin = a_totalForPlugin;
            prepared->rows.reserve(a_rows.size());
            prepared->searchText.reserve(a_rows.size());
            prepared->formIDs.reserve(a_rows.size());
            for (auto& row : a_rows) {
                prepared->searchText.push_back(SearchText(row));
                prepared->formIDs.push_back(Lowercase(row.value("formID", "")));
                prepared->rows.push_back(nlohmann::json::to_cbor(row));
                row = nullptr;
            }
            return prepared;
        }

        void SortCatalog(PreparedCatalog& a_catalog, const std::string& a_sortKey, bool a_ascending)
        {
            if (a_catalog.sorted && a_catalog.sortKey == a_sortKey && a_catalog.ascending == a_ascending) {
                return;
            }
            struct Key {
                bool number{false};
                double value{0.0};
                std::string text;
                std::string formID;
            };
            std::vector<Key> keys(a_catalog.rows.size());
            for (std::size_t index = 0; index < keys.size(); ++index) {
                const auto row = nlohmann::json::from_cbor(a_catalog.rows[index]);
                const auto found = row.find(a_sortKey);
                const auto& value = found != row.end() ? *found : nlohmann::json();
                keys[index].number = value.is_number();
                keys[index].value = value.is_number() ? value.get<double>() : 0.0;
                keys[index].text = Lowercase(JsonScalarText(value));
                keys[index].formID = Lowercase(row.value("formID", ""));
            }
            a_catalog.order.resize(keys.size());
            std::iota(a_catalog.order.begin(), a_catalog.order.end(), std::uint32_t{ 0 });
            std::ranges::stable_sort(a_catalog.order, [&](std::uint32_t a_left, std::uint32_t a_right) {
                const auto& left = keys[a_left];
                const auto& right = keys[a_right];
                int comparison = 0;
                if (left.number && right.number) {
                    comparison = left.value < right.value ? -1 : left.value > right.value ? 1 : 0;
                } else {
                    comparison = left.text.compare(right.text);
                }
                if (comparison == 0) {
                    comparison = left.formID.compare(right.formID);
                }
                return a_ascending ? comparison < 0 : comparison > 0;
            });
            a_catalog.sorted = true;
            a_catalog.sortKey = a_sortKey;
            a_catalog.ascending = a_ascending;
        }

        nlohmann::json CatalogPageFrom(
            const PreparedCatalog& a_catalog,
            const nlohmann::json& a_request,
            std::string_view a_kind,
            std::string_view a_query)
        {
            constexpr std::int64_t kDefaultPageSize = 75;
            constexpr std::int64_t kMaximumPageSize = 100;

            std::vector<std::uint32_t> filtered;
            if (!a_query.empty()) {
                const auto formIDQuery = FormIDQuery(a_query);
                for (const auto index : a_catalog.order) {
                    if (MatchesSearchTerms(a_query, [&](std::string_view term) { return a_catalog.searchText[index].contains(term); }) ||
                        (!formIDQuery.empty() && a_catalog.formIDs[index].contains(formIDQuery))) {
                        filtered.push_back(index);
                    }
                }
            }
            const auto& matches = a_query.empty() ? a_catalog.order : filtered;

            const auto pageSize = static_cast<std::size_t>(std::clamp(
                a_request.value("pageSize", kDefaultPageSize),
                std::int64_t{ 25 },
                kMaximumPageSize));
            const auto totalMatches = matches.size();
            const auto pageCount = std::max<std::size_t>(
                1,
                (totalMatches + pageSize - 1) / pageSize);
            const auto requestedPage = std::max<std::int64_t>(
                0,
                a_request.value("page", std::int64_t{ 0 }));
            const auto page = std::min<std::size_t>(
                static_cast<std::size_t>(requestedPage),
                pageCount - 1);
            const auto first = std::min(page * pageSize, totalMatches);
            const auto last = std::min(first + pageSize, totalMatches);

            auto pageRows = nlohmann::json::array();
            for (auto index = first; index < last; ++index) {
                pageRows.push_back(nlohmann::json::from_cbor(a_catalog.rows[matches[index]]));
            }
            return {
                { "action", "requestCatalogPage" },
                { "success", true },
                { "kind", a_kind },
                { "requestID", a_request.value("requestID", std::uint64_t{ 0 }) },
                { "page", page },
                { "pageSize", pageSize },
                { "pageCount", pageCount },
                { "totalMatches", totalMatches },
                { "totalForPlugin", a_catalog.totalForPlugin },
                { "rows", std::move(pageRows) },
            };
        }

        nlohmann::json FormSummary(const RE::TESForm* a_form)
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
            return WithLastOverride(std::move(result), a_form);
        }

        void AddWeaponAmmo(RE::Actor* actor, RE::TESBoundObject* item, std::uint32_t count, nlohmann::json& result)
        {
            auto* weapon = item->As<RE::TESObjectWEAP>();
            auto* ammo = weapon ? weapon->weaponData.ammo : nullptr;
            if (!ammo || count == 0) return;
            count = std::min(count, 10000u);
            actor->AddObjectToContainer(ammo, {}, static_cast<std::int32_t>(count), nullptr, RE::ITEM_REMOVE_REASON::kNone);
            result["ammo"] = FormSummary(ammo);
            result["ammoCount"] = count;
            result["message"] = std::format("{} + {} x {}", result.value("message", ""), count, FormName(ammo));
        }

        nlohmann::json StoryEventJson(const RE::BGSRegisteredStoryEvent* a_event)
        {
            if (!a_event) {
                return nullptr;
            }
            const auto* event = reinterpret_cast<const RegisteredStoryEventView*>(a_event);
            nlohmann::json result{
                { "name", SafeText(event->name.c_str()) },
                { "uniqueID", event->uniqueID },
                { "uniqueIDHex", FormIDString(event->uniqueID) },
                { "immediate", event->immediate },
                { "members", nlohmann::json::array() },
            };
            if (event->members) {
                for (const auto& member : *event->members) {
                    result["members"].push_back({
                        { "name", SafeText(member.name.c_str()) },
                        { "type", StoryEventMemberType(member.type) },
                        { "typeRaw", member.type },
                        { "uniqueID", member.uniqueID },
                        { "uniqueIDHex", FormIDString(member.uniqueID) },
                    });
                }
            }
            result["memberCount"] = result["members"].size();
            return result;
        }

        nlohmann::json StoryNodeJson(const RE::BGSStoryManagerNodeBase* a_node)
        {
            if (!a_node) {
                return nullptr;
            }
            auto result = FormSummary(a_node);
            result["flags"] = std::format("0x{:08X}", a_node->flags);
            result["maxConcurrentQuests"] = a_node->maxQuests;
            result["questsStarted"] = a_node->GetQuestsStarted();
            result["hasConditions"] = static_cast<bool>(a_node->conditions);
            if (a_node->Is(RE::ENUM_FORM_ID::kSMEN)) {
                const auto* eventNode = static_cast<const RE::BGSStoryManagerEventNode*>(a_node);
                result["event"] = StoryEventJson(eventNode->event);
            }
            return result;
        }

        nlohmann::json StoryTreeJson(const RE::BGSStoryManagerNodeBase* a_node, std::size_t a_depth)
        {
            const bool eventNode = a_node->Is(RE::ENUM_FORM_ID::kSMEN);
            const bool questNode = a_node->Is(RE::ENUM_FORM_ID::kSMQN);
            nlohmann::json result{
                { "formID", FormIDString(a_node->GetFormID()) },
                { "editorID", EditorID(a_node) },
                { "plugin", PluginName(a_node) },
                { "type", eventNode ? "Event" : questNode ? "Quest node" : "Branch" },
                { "flags", std::format("0x{:08X}", a_node->flags) },
                { "maxQuests", a_node->maxQuests },
                { "questsStarted", a_node->GetQuestsStarted() },
                { "hasConditions", static_cast<bool>(a_node->conditions) },
                { "children", nlohmann::json::array() },
                { "quests", nlohmann::json::array() },
            };
            if (eventNode) {
                const auto event = StoryEventJson(static_cast<const RE::BGSStoryManagerEventNode*>(a_node)->event);
                const auto name = event.is_object() ? event.value("name", "") : std::string{};
                result["event"] = name;
                result["scriptEvent"] = Lowercase(name).contains("script");
            }
            if (questNode) {
                const auto* node = static_cast<const RE::BGSStoryManagerQuestNode*>(a_node);
                result["questsToStart"] = node->numQuestsToStart;
                for (auto* quest : node->children) {
                    if (!quest) {
                        continue;
                    }
                    result["quests"].push_back(WithLastOverride({
                        { "formID", FormIDString(quest->GetFormID()) },
                        { "editorID", EditorID(quest) },
                        { "name", FormName(quest) },
                        { "plugin", PluginName(quest) },
                        { "running", QuestIsRunning(quest) },
                        { "stage", quest->currentStage },
                        { "eventScoped", QuestIsEventScoped(quest) },
                    }, quest));
                }
            } else if (a_depth < 64) {
                for (auto* child : static_cast<const RE::BGSStoryManagerBranchNode*>(a_node)->children) {
                    if (child) {
                        result["children"].push_back(StoryTreeJson(child, a_depth + 1));
                    }
                }
            }
            return WithLastOverride(std::move(result), a_node);
        }

        // The object's script binding decides what it is, so encounters and triggers from any plugin are found.
        bool HasBoundScript(RE::BSScript::IVirtualMachine& a_vm, const RE::TESForm* a_form, const char* a_script)
        {
            auto& policy = a_vm.GetObjectHandlePolicy();
            const auto handle = policy.GetHandleForObject(static_cast<std::uint32_t>(a_form->GetFormType()), a_form);
            if (handle == policy.EmptyHandle()) {
                return false;
            }
            RE::BSTSmartPointer<RE::BSScript::Object> object;
            return a_vm.FindBoundObject(handle, a_script, false, object, false) && object;
        }

        nlohmann::json BuildStoryManagerDetails(RE::TESQuest* a_quest)
        {
            nlohmann::json result{
                { "eventScoped", QuestIsEventScoped(a_quest) },
                { "eventID", a_quest->eventID },
                { "eventIDHex", FormIDString(a_quest->eventID) },
                { "eventPayloadAttached", a_quest->startEventData != nullptr },
                { "nodes", nlohmann::json::array() },
            };
            auto* data = RE::TESDataHandler::GetSingleton();
            if (!data) {
                result["error"] = i18n::Text("TESDataHandler is not available");
                return result;
            }

            for (auto* node : data->GetFormArray<RE::BGSStoryManagerQuestNode>()) {
                if (!node) {
                    continue;
                }
                const auto child = std::ranges::find(node->children, a_quest);
                if (child == node->children.end()) {
                    continue;
                }

                const auto childIndex = static_cast<std::uint32_t>(
                    std::distance(node->children.begin(), child));
                nlohmann::json nodeResult{
                    { "node", FormSummary(node) },
                    { "flags", std::format("0x{:08X}", node->flags) },
                    { "maxConcurrentQuests", node->maxQuests },
                    { "questsStarted", node->GetQuestsStarted() },
                    { "hasConditions", static_cast<bool>(node->conditions) },
                    { "questIndex", childIndex },
                    { "questCount", node->children.size() },
                    { "questsToStart", node->numQuestsToStart },
                    { "lastRunHours", nullptr },
                    { "perQuestFlags", nullptr },
                    { "resetHours", nullptr },
                    { "chain", nlohmann::json::array() },
                };
                if (childIndex < node->childrenLastRun.size()) {
                    nodeResult["lastRunHours"] = node->childrenLastRun[childIndex];
                }
                if (const auto flags = node->perQuestFlags.find(a_quest);
                    flags != node->perQuestFlags.end()) {
                    nodeResult["perQuestFlags"] = std::format("0x{:08X}", flags->second);
                }
                if (const auto hours = node->perQuestHoursUntilReset.find(a_quest);
                    hours != node->perQuestHoursUntilReset.end()) {
                    nodeResult["resetHours"] = hours->second;
                }

                std::vector<nlohmann::json> chain;
                const RE::BGSStoryManagerNodeBase* current = node;
                for (std::size_t depth = 0; current && depth < 64; ++depth) {
                    auto chainNode = StoryNodeJson(current);
                    if (chainNode.contains("event") && !chainNode["event"].is_null() &&
                        !result.contains("event")) {
                        result["event"] = chainNode["event"];
                    }
                    chain.push_back(std::move(chainNode));
                    current = current->parent;
                }
                std::ranges::reverse(chain);
                nodeResult["chain"] = std::move(chain);
                result["nodes"].push_back(std::move(nodeResult));
            }
            result["nodeCount"] = result["nodes"].size();
            return result;
        }

        const char* CellStateName(RE::TESObjectCELL::CELL_STATE a_state)
        {
            switch (a_state) {
            case RE::TESObjectCELL::CELL_STATE::kNotLoaded: return "Not loaded";
            case RE::TESObjectCELL::CELL_STATE::kUnloading: return "Unloading";
            case RE::TESObjectCELL::CELL_STATE::kLoadingData: return "Loading data";
            case RE::TESObjectCELL::CELL_STATE::kLoading: return "Loading";
            case RE::TESObjectCELL::CELL_STATE::kLoaded: return "Loaded";
            case RE::TESObjectCELL::CELL_STATE::kDetaching: return "Detaching";
            case RE::TESObjectCELL::CELL_STATE::kAttachQueued: return "Attach queued";
            case RE::TESObjectCELL::CELL_STATE::kAttaching: return "Attaching";
            case RE::TESObjectCELL::CELL_STATE::kAttached: return "Attached";
            default: return "Unknown";
            }
        }

        std::string Timestamp()
        {
            const auto now = std::chrono::system_clock::now();
            const auto time = std::chrono::system_clock::to_time_t(now);
            std::tm local{};
            localtime_s(&local, &time);
            const auto milliseconds = std::chrono::duration_cast<std::chrono::milliseconds>(
                now.time_since_epoch()) % 1000;
            return std::format("{:02}:{:02}:{:02}.{:03}",
                local.tm_hour, local.tm_min, local.tm_sec, milliseconds.count());
        }

        std::string PositionEventName(RE::PositionPlayerEvent::EVENT_TYPE a_type)
        {
            switch (a_type) {
            case RE::PositionPlayerEvent::kPrePositionPlayer: return i18n::Text("Player pre-position");
            case RE::PositionPlayerEvent::kPositionPlayerPreUpdatePackages: return i18n::Text("Player pre-packages");
            case RE::PositionPlayerEvent::kPositionPlayerPostUpdatePackages: return i18n::Text("Player post-packages");
            case RE::PositionPlayerEvent::kPostPositionPlayer: return i18n::Text("Player post-position");
            case RE::PositionPlayerEvent::kFinishPositionPlayer: return i18n::Text("Player position finished");
            default: return i18n::Text("Player position");
            }
        }

        bool StartsWithInsensitive(std::string_view a_text, std::string_view a_prefix)
        {
            if (a_text.size() < a_prefix.size()) {
                return false;
            }
            for (std::size_t i = 0; i < a_prefix.size(); ++i) {
                if (std::tolower(static_cast<unsigned char>(a_text[i])) !=
                    std::tolower(static_cast<unsigned char>(a_prefix[i]))) {
                    return false;
                }
            }
            return true;
        }

        std::string ResourcePath(std::string a_path, std::string_view a_root)
        {
            std::ranges::replace(a_path, '/', '\\');
            while (!a_path.empty() && (a_path.front() == '\\' || a_path.front() == '/')) {
                a_path.erase(a_path.begin());
            }
            const auto prefix = std::format("{}\\", a_root);
            if (!StartsWithInsensitive(a_path, prefix)) {
                a_path.insert(0, prefix);
            }
            return a_path;
        }

        bool ResourceExists(const std::string& a_path)
        {
            RE::BSTSmartPointer<RE::BSResource::Stream> stream;
            return RE::BSResource::GetOrCreateStream(a_path.c_str(), stream) ==
                       RE::BSResource::ErrorCode::kNone &&
                   stream.get() != nullptr;
        }

        std::optional<const RE::NiTexture*> RequiredTextureBinding(
            const RE::BSLightingShaderMaterialBase& a_material, std::uint32_t a_slot)
        {
            switch (a_slot) {
            case 0: return a_material.diffuseTexture.get();
            case 1: return a_material.normalTexture.get();
            default: return std::nullopt;
            }
        }

        nlohmann::json VectorJson(const RE::hkVector4f& a_vector)
        {
            return {
                { "x", a_vector.x },
                { "y", a_vector.y },
                { "z", a_vector.z },
                { "w", a_vector.w },
            };
        }

        nlohmann::json TransformJson(const RE::hkTransformf& a_transform)
        {
            return {
                { "translation", VectorJson(a_transform.m_translation) },
                { "rotationColumns", nlohmann::json::array({
                      VectorJson(a_transform.m_rotation.m_col[0]),
                      VectorJson(a_transform.m_rotation.m_col[1]),
                      VectorJson(a_transform.m_rotation.m_col[2]),
                  }) },
            };
        }

        nlohmann::json SetBitNames(
            std::uint32_t a_value,
            std::initializer_list<std::pair<std::uint32_t, std::string_view>> a_bits)
        {
            auto names = nlohmann::json::array();
            for (const auto& [bit, name] : a_bits) {
                if ((a_value & bit) != 0) {
                    names.push_back(name);
                }
            }
            return names;
        }

        nlohmann::json BodyFlagNames(std::uint32_t a_flags)
        {
            using Flag = RE::hknpCollisionFlagsEnum;
            return SetBitNames(a_flags, {
                { static_cast<std::uint32_t>(Flag::kIsStatic), "Static" },
                { static_cast<std::uint32_t>(Flag::kIsDynamic), "Dynamic" },
                { static_cast<std::uint32_t>(Flag::kIsKeyframed), "Keyframed" },
                { static_cast<std::uint32_t>(Flag::kIsActive), "Active" },
                { static_cast<std::uint32_t>(Flag::kRaiseTriggerEvents), "RaiseTriggerEvents" },
                { static_cast<std::uint32_t>(Flag::kRaiseManifoldStatusEvents), "RaiseManifoldStatusEvents" },
                { static_cast<std::uint32_t>(Flag::kRaiseManifoldProcessedEvents), "RaiseManifoldProcessedEvents" },
                { static_cast<std::uint32_t>(Flag::kRaiseContactImpulseEvents), "RaiseContactImpulseEvents" },
                { static_cast<std::uint32_t>(Flag::kDontCollide), "DontCollide" },
                { static_cast<std::uint32_t>(Flag::kDontBuildContactJacobians), "DontBuildContactJacobians" },
                { static_cast<std::uint32_t>(Flag::kTempRebuildCollisionCaches), "TempRebuildCollisionCaches" },
                { static_cast<std::uint32_t>(Flag::kTempDropNewCvxCvxCollisions), "TempDropNewConvexCollisions" },
                { static_cast<std::uint32_t>(Flag::kTempBodyOrAABBIsModified), "TempBodyOrAabbModified" },
                { static_cast<std::uint32_t>(Flag::kTempRebuildContactCaches), "TempRebuildContactCaches" },
                { static_cast<std::uint32_t>(Flag::kIsNonRuntime), "NonRuntime" },
                { static_cast<std::uint32_t>(Flag::kIsBreakable), "Breakable" },
                { static_cast<std::uint32_t>(Flag::kUserFlag0), "User0" },
                { static_cast<std::uint32_t>(Flag::kUserFlag1), "User1" },
                { static_cast<std::uint32_t>(Flag::kUserFlag2), "User2" },
                { static_cast<std::uint32_t>(Flag::kUserFlag3), "User3" },
                { static_cast<std::uint32_t>(Flag::kEnableRestitution), "EnableRestitution" },
                { static_cast<std::uint32_t>(Flag::kEnableTriggerModifier), "EnableTriggerModifier" },
                { static_cast<std::uint32_t>(Flag::kEnableImpulseClipping), "EnableImpulseClipping" },
                { static_cast<std::uint32_t>(Flag::kEnableMassChanger), "EnableMassChanger" },
                { static_cast<std::uint32_t>(Flag::kEnableSoftContacts), "EnableSoftContacts" },
                { static_cast<std::uint32_t>(Flag::kEnableSurfaceVelocity), "EnableSurfaceVelocity" },
                { static_cast<std::uint32_t>(Flag::kUserFlag4), "User4" },
                { static_cast<std::uint32_t>(Flag::kUserFlag5), "User5" },
                { static_cast<std::uint32_t>(Flag::kUserFlag6), "User6" },
            });
        }

        std::string BodyMotionType(std::uint32_t a_flags)
        {
            using Flag = RE::hknpCollisionFlagsEnum;
            if ((a_flags & static_cast<std::uint32_t>(Flag::kIsStatic)) != 0) {
                return "Static";
            }
            if ((a_flags & static_cast<std::uint32_t>(Flag::kIsDynamic)) != 0) {
                return "Dynamic";
            }
            if ((a_flags & static_cast<std::uint32_t>(Flag::kIsKeyframed)) != 0) {
                return "Keyframed";
            }
            return "Unknown";
        }

        std::string CollisionLayerName(std::uint32_t a_layer)
        {
            static constexpr std::array names{
                "Unidentified", "Static", "AnimStatic", "Transparent", "Clutter", "Weapon",
                "Projectile", "Spell", "Biped", "Trees", "Props", "Water", "Trigger", "Terrain",
                "Trap", "NonCollidable", "CloudTrap", "Ground", "Portal", "DebrisSmall", "DebrisLarge",
                "AcousticSpace", "ActorZone", "ProjectileZone", "GasTrap", "ShellCasing",
                "TransparentSmall", "InvisibleWall", "TransparentSmallAnim", "ClutterLarge",
                "CharController", "StairHelper", "DeadBip", "BipedNoCC", "AvoidBox", "CollisionBox",
                "CameraSphere", "DoorDetection", "ConeProjectile", "Camera", "ItemPicker", "LOS",
                "PathingPick", "Unused0", "Unused1", "SpellExplosion", "DroppingPick",
            };
            if (a_layer < names.size()) {
                return names[a_layer];
            }
            if (a_layer == 47) {
                return "DataDefinedBegin";
            }
            if (a_layer >= 48 && a_layer <= 63) {
                return std::format("DataDefined{}", a_layer - 47);
            }
            return "OutOfRange";
        }

        nlohmann::json CollisionFilterJson(std::uint32_t a_filter)
        {
            const auto layer = a_filter & 0x7F;
            return {
                { "raw", std::format("0x{:08X}", a_filter) },
                { "layer", { { "id", layer }, { "name", CollisionLayerName(layer) } } },
                { "bipedPart", (a_filter >> 8) & 0x1F },
                { "noCollision", ((a_filter >> 14) & 1) != 0 },
                { "linkedGroup", ((a_filter >> 15) & 1) != 0 },
                { "systemGroup", a_filter >> 16 },
            };
        }

        std::string_view ShapeTypeName(RE::hknpShapeType::Enum a_type)
        {
            using Type = RE::hknpShapeType::Enum;
            switch (a_type) {
            case Type::kConvex: return "Convex";
            case Type::kConvexPolytope: return "ConvexPolytope";
            case Type::kSphere: return "Sphere";
            case Type::kCapsule: return "Capsule";
            case Type::kTriangle: return "Triangle";
            case Type::kCompressedMesh: return "CompressedMesh";
            case Type::kExternMesh: return "ExternMesh";
            case Type::kStaticCompound: return "StaticCompound";
            case Type::kDynamicCompound: return "DynamicCompound";
            case Type::kHeightField: return "HeightField";
            case Type::kCompressedHeightField: return "CompressedHeightField";
            case Type::kScaledConvex: return "ScaledConvex";
            case Type::kMasked: return "Masked";
            case Type::kMaskedCompound: return "MaskedCompound";
            case Type::kLOD: return "LOD";
            case Type::kDummy: return "Dummy";
            case Type::kUser0: return "User0";
            case Type::kUser1: return "User1";
            case Type::kUser2: return "User2";
            case Type::kUser3: return "User3";
            case Type::kTotal: return "Total";
            default: return "Invalid";
            }
        }

        std::string_view DispatchTypeName(RE::hknpCollisionDispatchType::Enum a_type)
        {
            using Type = RE::hknpCollisionDispatchType::Enum;
            switch (a_type) {
            case Type::kNone: return "None";
            case Type::kConvex: return "Convex";
            case Type::kComposite: return "Composite";
            case Type::kDistanceField: return "DistanceField";
            case Type::kUser: return "User";
            default: return "Unknown";
            }
        }

        nlohmann::json ShapeJson(const RE::hknpShape* a_shape)
        {
            if (!a_shape) {
                return nullptr;
            }
            using Flag = RE::hknpShape::FlagsEnum;
            const auto flags = static_cast<std::uint32_t>(a_shape->m_flags.underlying());
            const auto type = a_shape->GetType();
            const auto dispatch = a_shape->m_dispatchType.get();
            nlohmann::json result{
                { "type", ShapeTypeName(type) },
                { "typeId", static_cast<std::uint32_t>(type) },
                { "dispatchType", DispatchTypeName(dispatch) },
                { "dispatchTypeId", static_cast<std::uint32_t>(dispatch) },
                { "flagsRaw", std::format("0x{:04X}", flags) },
                { "flags", SetBitNames(flags, {
                      { static_cast<std::uint32_t>(Flag::kIsConvexShape), "Convex" },
                      { static_cast<std::uint32_t>(Flag::kIsConvexPolytopeShape), "ConvexPolytope" },
                      { static_cast<std::uint32_t>(Flag::kIsCompositeShape), "Composite" },
                      { static_cast<std::uint32_t>(Flag::kIsHeightFieldShape), "HeightField" },
                      { static_cast<std::uint32_t>(Flag::kUseSinglePointManifold), "SinglePointManifold" },
                      { static_cast<std::uint32_t>(Flag::kIsInteriorTriangle), "InteriorTriangle" },
                      { static_cast<std::uint32_t>(Flag::kSupportsCollisionsWithInteriorTriangles), "SupportsInteriorTriangles" },
                      { static_cast<std::uint32_t>(Flag::kUseNormalToFindSupportPlane), "NormalSupportPlane" },
                      { static_cast<std::uint32_t>(Flag::kUseSmallFaceIndices), "SmallFaceIndices" },
                      { static_cast<std::uint32_t>(Flag::kNoGetShapeKeysOnSPU), "NoShapeKeysOnSPU" },
                      { static_cast<std::uint32_t>(Flag::kShapeNotSupportedOnSPU), "NotSupportedOnSPU" },
                      { static_cast<std::uint32_t>(Flag::kIsTriangleOrQuadShape), "TriangleOrQuad" },
                      { static_cast<std::uint32_t>(Flag::kIsQuadShape), "Quad" },
                  }) },
                { "shapeKeyBits", a_shape->m_numShapeKeyBits },
                { "convexRadius", a_shape->m_convexRadius },
                { "sizeBytes", a_shape->CalcSize() },
                { "userData", std::format("0x{:016X}", a_shape->m_userData) },
                { "hasProperties", a_shape->m_properties != nullptr },
                { "supportVertices", nullptr },
                { "faces", nullptr },
            };
            if ((flags & static_cast<std::uint32_t>(Flag::kIsConvexShape)) != 0) {
                result["supportVertices"] = a_shape->GetNumberOfSupportVertices();
            }
            if ((flags & static_cast<std::uint32_t>(Flag::kIsConvexPolytopeShape)) != 0) {
                result["faces"] = a_shape->GetNumberOfFaces();
            }
            if ((flags & static_cast<std::uint32_t>(Flag::kIsCompositeShape)) != 0) {
                result["childEnumeration"] = "Not exposed by CommonLibF4";
            }
            if (type == RE::hknpShapeType::Enum::kCapsule) {
                const auto* capsule = static_cast<const RE::hknpCapsuleShape*>(a_shape);
                result["capsule"] = {
                    { "vertexA", VectorJson(capsule->m_vertexA) },
                    { "vertexB", VectorJson(capsule->m_vertexB) },
                    { "radius", a_shape->m_convexRadius },
                };
            }
            return result;
        }

        nlohmann::json MotionCinfoJson(const RE::hknpMotionCinfo& a_motion)
        {
            nlohmann::json result{
                { "motionPropertiesId", a_motion.m_motionPropertiesId.m_value },
                { "enableDeactivation", a_motion.m_enableDeactivation.m_bool },
                { "inverseMass", a_motion.m_inverseMass },
                { "mass", nullptr },
                { "massFactor", a_motion.m_massFactor },
                { "maxLinearAccelerationDistancePerStep", a_motion.m_maxLinearAccelerationDistancePerStep },
                { "maxRotationToPreventTunneling", a_motion.m_maxRotationToPreventTunneling },
                { "inverseInertiaLocal", VectorJson(a_motion.m_inverseInertiaLocal) },
                { "centerOfMassWorld", VectorJson(a_motion.m_centerOfMassWorld) },
                { "orientation", VectorJson(a_motion.m_orientation.m_vec) },
                { "linearVelocity", VectorJson(a_motion.m_linearVelocity) },
                { "angularVelocity", VectorJson(a_motion.m_angularVelocity) },
            };
            if (a_motion.m_inverseMass > 0.0F) {
                result["mass"] = 1.0F / a_motion.m_inverseMass;
            }
            return result;
        }

        nlohmann::json HalfJson(std::int16_t a_half)
        {
            const auto raw = static_cast<std::uint16_t>(a_half);
            return {
                { "raw", std::format("0x{:04X}", raw) },
                { "value", RE::BSUtilities::ConvertHalfToFloat(raw) },
            };
        }

        nlohmann::json UFloat8Json(std::uint8_t a_value)
        {
            float decoded = 0.0F;
            if (a_value != 0) {
                const auto bits = (static_cast<std::uint32_t>(a_value) + 0x3B800u) << 12;
                decoded = std::bit_cast<float>(bits);
            }
            return {
                { "raw", a_value },
                { "value", decoded },
            };
        }

        std::string_view TriggerTypeName(std::uint8_t a_type)
        {
            switch (a_type) {
            case 0: return "None";
            case 1: return "BroadPhase";
            case 2: return "NarrowPhase";
            case 3: return "ContactSolver";
            default: return "Unknown";
            }
        }

        std::string_view CombinePolicyName(std::uint8_t a_policy)
        {
            switch (a_policy) {
            case 0: return "Average";
            case 1: return "Minimum";
            case 2: return "Maximum";
            default: return "Unknown";
            }
        }

        std::string_view MassChangerCategoryName(std::uint8_t a_category)
        {
            switch (a_category) {
            case 0: return "Ignore";
            case 1: return "Debris";
            case 2: return "Heavy";
            default: return "Unknown";
            }
        }

        nlohmann::json MaterialJson(const HknpMaterialView& a_material)
        {
            return {
                { "name", SafeText(a_material.name.c_str()) },
                { "exclusive", a_material.isExclusive != 0 },
                { "exclusiveRaw", a_material.isExclusive },
                { "shared", a_material.isShared },
                { "flagsRaw", std::format("0x{:08X}", a_material.flags) },
                { "flags", BodyFlagNames(a_material.flags) },
                { "triggerType", {
                      { "id", a_material.triggerType },
                      { "name", TriggerTypeName(a_material.triggerType) },
                  } },
                { "triggerManifoldTolerance", UFloat8Json(a_material.triggerManifoldTolerance) },
                { "dynamicFriction", HalfJson(a_material.dynamicFriction) },
                { "staticFriction", HalfJson(a_material.staticFriction) },
                { "restitution", HalfJson(a_material.restitution) },
                { "frictionCombinePolicy", {
                      { "id", a_material.frictionCombinePolicy },
                      { "name", CombinePolicyName(a_material.frictionCombinePolicy) },
                  } },
                { "restitutionCombinePolicy", {
                      { "id", a_material.restitutionCombinePolicy },
                      { "name", CombinePolicyName(a_material.restitutionCombinePolicy) },
                  } },
                { "weldingTolerance", HalfJson(a_material.weldingTolerance) },
                { "maxContactImpulse", a_material.maxContactImpulse },
                { "fractionOfClippedImpulseToApply", a_material.fractionOfClippedImpulseToApply },
                { "massChangerCategory", {
                      { "id", a_material.massChangerCategory },
                      { "name", MassChangerCategoryName(a_material.massChangerCategory) },
                  } },
                { "massChangerHeavyObjectFactor", HalfJson(a_material.massChangerHeavyObjectFactor) },
                { "softContactForceFactor", HalfJson(a_material.softContactForceFactor) },
                { "softContactDampFactor", HalfJson(a_material.softContactDampFactor) },
                { "softContactSeparationVelocity", UFloat8Json(a_material.softContactSeparationVelocity) },
                { "surfaceVelocity", {
                      { "present", a_material.surfaceVelocity != nullptr },
                      { "address", std::format("0x{:016X}", reinterpret_cast<std::uintptr_t>(a_material.surfaceVelocity)) },
                  } },
                { "disablingCollisionsBetweenConvexDynamicObjectsDistance",
                    HalfJson(a_material.disablingCollisionsBetweenConvexDynamicObjectsDistance) },
                { "userData", std::format("0x{:016X}", a_material.userData) },
            };
        }

        nlohmann::json CollisionObjectJson(RE::bhkNPCollisionObject* a_collision)
        {
            if (!a_collision) {
                return nullptr;
            }
            using CollisionFlag = RE::bhkNPCollisionObjectBase::Flag;
            auto* sceneObject = a_collision->GetSceneGraphObject();
            auto physicsSystem = a_collision->GetPhysicsSystem();
            auto* system = physicsSystem.get();
            const auto* systemData = system ? system->systemData.get() : nullptr;
            const auto* systemInstance = system ? system->systemInstance.get() : nullptr;
            const auto* body = a_collision->GetBody();
            const auto* shape = body && body->m_shape ? body->m_shape : a_collision->GetShape();
            const auto collisionFlags = static_cast<std::uint32_t>(a_collision->flags.flags);

            nlohmann::json result{
                { "node", sceneObject ? SafeText(sceneObject->name.c_str()) : "" },
                { "systemBodyIndex", a_collision->systemBodyIdx },
                { "collisionObjectFlagsRaw", std::format("0x{:04X}", collisionFlags) },
                { "collisionObjectFlags", SetBitNames(collisionFlags, {
                      { static_cast<std::uint32_t>(CollisionFlag::kNotifyPos), "NotifyPosition" },
                      { static_cast<std::uint32_t>(CollisionFlag::kSetLocalPos), "SetLocalPosition" },
                      { static_cast<std::uint32_t>(CollisionFlag::kUseVelPos), "UseVelocityPosition" },
                      { static_cast<std::uint32_t>(CollisionFlag::kResetPos), "ResetPosition" },
                      { static_cast<std::uint32_t>(CollisionFlag::kSyncOnUpdate), "SyncOnUpdate" },
                      { static_cast<std::uint32_t>(CollisionFlag::kAnimTargeted), "AnimationTargeted" },
                      { static_cast<std::uint32_t>(CollisionFlag::kDismemberedLimb), "DismemberedLimb" },
                  }) },
                { "shape", ShapeJson(shape) },
                { "body", nullptr },
                { "sourceBodyCinfo", nullptr },
                { "motion", nullptr },
                { "material", nullptr },
                { "system", {
                      { "present", system != nullptr },
                      { "name", systemData ? SafeText(systemData->m_name.c_str()) : "" },
                      { "activateOnAdd", system ? system->activateOnAdd : false },
                      { "sourceBodyCount", systemData ? systemData->m_bodyCinfos.size() : 0 },
                      { "sourceMotionCount", systemData ? systemData->m_motionCinfos.size() : 0 },
                      { "sourceMotionPropertiesCount", systemData ? systemData->m_motionProperties.size() : 0 },
                      { "sourceMaterialCount", systemData ? systemData->m_materials.size() : 0 },
                      { "sourceConstraintCount", systemData ? systemData->m_constraintCinfos.size() : 0 },
                      { "runtimeBodyCount", systemInstance ? systemInstance->m_bodyIds.size() : 0 },
                      { "runtimeConstraintCount", systemInstance ? systemInstance->m_constraintIds.size() : 0 },
                      { "worldAttached", systemInstance && static_cast<bool>(systemInstance->m_world) },
                  } },
            };

            RE::hkTransformf collisionTransform{};
            if (a_collision->GetTransform(collisionTransform)) {
                result["transform"] = TransformJson(collisionTransform);
            } else {
                result["transform"] = nullptr;
            }

            std::uint32_t runtimeFlags = 0;
            std::uint32_t runtimeMaterialId = 0xFFFF;
            std::uint32_t runtimeMotionId = 0x7FFFFFFF;
            if (body) {
                runtimeFlags = static_cast<std::uint32_t>(body->m_flags.underlying());
                runtimeMaterialId = body->m_materialId.m_value;
                runtimeMotionId = body->m_motionId.m_value;
                result["body"] = {
                    { "id", body->m_id.m_value },
                    { "nextAttachedBodyId", body->m_nextAttachedBodyId.m_value },
                    { "motionId", runtimeMotionId },
                    { "materialId", runtimeMaterialId },
                    { "qualityId", body->m_qualityId.m_value },
                    { "motionType", BodyMotionType(runtimeFlags) },
                    { "active", (runtimeFlags & static_cast<std::uint32_t>(RE::hknpCollisionFlagsEnum::kIsActive)) != 0 },
                    { "flagsRaw", std::format("0x{:08X}", runtimeFlags) },
                    { "flags", BodyFlagNames(runtimeFlags) },
                    { "collisionFilter", CollisionFilterJson(body->m_collisionFilterInfo) },
                    { "transform", TransformJson(body->m_transform) },
                    { "aabb16", {
                          { "min", nlohmann::json::array({ body->m_aabb.min[0], body->m_aabb.min[1], body->m_aabb.min[2] }) },
                          { "max", nlohmann::json::array({ body->m_aabb.max[0], body->m_aabb.max[1], body->m_aabb.max[2] }) },
                          { "key", body->m_aabb.key },
                          { "key1", body->m_aabb.key1 },
                      } },
                    { "broadPhaseId", body->m_broadPhaseId },
                    { "timeOfImpactAngle", body->m_timAngle },
                    { "maxTimeOfImpactDistance", body->m_maxTimDistance },
                    { "maxContactDistance", body->m_maxContactDistance },
                    { "activeListOrIslandId", body->m_indexIntoActiveListOrDeactivatedIslandId },
                    { "boundingSphereRadiusHalfRaw", body->m_radiusOfComCenteredBoundingSphere.m_value },
                    { "spuFlagsRaw", body->m_spuFlags.underlying() },
                    { "shapeSizeBytes", static_cast<std::uint32_t>(body->m_shapeSizeDiv16) * 16 },
                    { "motionToBodyRotationRaw", nlohmann::json::array({
                          body->m_motionToBodyRotation[0], body->m_motionToBodyRotation[1],
                          body->m_motionToBodyRotation[2], body->m_motionToBodyRotation[3] }) },
                    { "userData", std::format("0x{:016X}", body->m_userData) },
                };
            }

            const RE::hknpBodyCinfo* sourceBody = nullptr;
            if (systemData && a_collision->systemBodyIdx < static_cast<std::uint32_t>(systemData->m_bodyCinfos.size())) {
                sourceBody = std::addressof(systemData->m_bodyCinfos[static_cast<std::int32_t>(a_collision->systemBodyIdx)]);
                const auto sourceFlags = static_cast<std::uint32_t>(sourceBody->m_flags.underlying());
                result["sourceBodyCinfo"] = {
                    { "name", SafeText(sourceBody->m_name.c_str()) },
                    { "reservedBodyId", sourceBody->m_reservedBodyId.m_value },
                    { "motionId", sourceBody->m_motionId.m_value },
                    { "materialId", sourceBody->m_materialId.m_value },
                    { "qualityId", sourceBody->m_qualityId.m_value },
                    { "flagsRaw", std::format("0x{:08X}", sourceFlags) },
                    { "flags", BodyFlagNames(sourceFlags) },
                    { "collisionFilter", CollisionFilterJson(sourceBody->m_collisionFilterInfo) },
                    { "collisionLookAheadDistance", sourceBody->m_collisionLookAheadDistance },
                    { "position", VectorJson(sourceBody->m_position) },
                    { "orientation", VectorJson(sourceBody->m_orientation.m_vec) },
                    { "shapeMatchesRuntime", sourceBody->m_shape == shape },
                    { "localFrame", static_cast<bool>(sourceBody->m_localFrame) },
                    { "spuFlagsRaw", sourceBody->m_spuFlags.underlying() },
                    { "userData", std::format("0x{:016X}", sourceBody->m_userData) },
                };
            }

            const auto sourceMotionId = sourceBody ? sourceBody->m_motionId.m_value : 0x7FFFFFFF;
            result["motion"] = {
                { "runtimeId", runtimeMotionId },
                { "sourceId", sourceMotionId },
                { "runtimeType", BodyMotionType(runtimeFlags) },
                { "sourceCinfo", nullptr },
            };
            if (systemData && sourceMotionId < static_cast<std::uint32_t>(systemData->m_motionCinfos.size())) {
                result["motion"]["sourceCinfo"] = MotionCinfoJson(
                    systemData->m_motionCinfos[static_cast<std::int32_t>(sourceMotionId)]);
            }

            const auto sourceMaterialId = sourceBody ? sourceBody->m_materialId.m_value : 0xFFFF;
            const auto materialIndex = sourceMaterialId != 0xFFFF ? sourceMaterialId : runtimeMaterialId;
            const HknpMaterialView* material = nullptr;
            if (systemData && materialIndex < static_cast<std::uint32_t>(systemData->m_materials.size())) {
                const auto* materials = reinterpret_cast<const HknpMaterialView*>(systemData->m_materials.data());
                material = materials ? std::addressof(materials[materialIndex]) : nullptr;
            }
            result["material"] = {
                { "runtimeId", runtimeMaterialId },
                { "sourceId", sourceMaterialId },
                { "resolvedIndex", material ? nlohmann::json(materialIndex) : nlohmann::json(nullptr) },
                { "systemMaterialCount", systemData ? systemData->m_materials.size() : 0 },
                { "effectiveFeatures", SetBitNames(runtimeFlags, {
                      { static_cast<std::uint32_t>(RE::hknpCollisionFlagsEnum::kEnableRestitution), "Restitution" },
                      { static_cast<std::uint32_t>(RE::hknpCollisionFlagsEnum::kEnableTriggerModifier), "TriggerModifier" },
                      { static_cast<std::uint32_t>(RE::hknpCollisionFlagsEnum::kEnableImpulseClipping), "ImpulseClipping" },
                      { static_cast<std::uint32_t>(RE::hknpCollisionFlagsEnum::kEnableMassChanger), "MassChanger" },
                      { static_cast<std::uint32_t>(RE::hknpCollisionFlagsEnum::kEnableSoftContacts), "SoftContacts" },
                      { static_cast<std::uint32_t>(RE::hknpCollisionFlagsEnum::kEnableSurfaceVelocity), "SurfaceVelocity" },
                  }) },
                { "properties", material ? MaterialJson(*material) : nlohmann::json(nullptr) },
            };
            return result;
        }

        nlohmann::json ActionFailure(std::string a_action, std::string a_message)
        {
            return {
                { "action", std::move(a_action) },
                { "success", false },
                { "message", std::move(a_message) },
            };
        }

        // Equips the first stack, adding one (with its ammunition) only when the actor has none.
        nlohmann::json EquipBaseItem(RE::Actor* a_actor, RE::TESBoundObject* a_item, std::uint32_t a_ammoCount, const char* a_action)
        {
            if (!a_item || !(a_item->As<RE::TESObjectWEAP>() || a_item->As<RE::TESObjectARMO>()))
                return ActionFailure(a_action, i18n::Text("Only weapons, armor and clothing can be equipped here"));
            if (!a_actor->inventoryList) return ActionFailure(a_action, i18n::Text("Detailed inventory actions are unavailable for this actor/runtime"));
            const auto firstStack = [&]() -> std::optional<RE::BSTSmartPointer<RE::TBO_InstanceData>> {
                RE::BSAutoReadLock lock(a_actor->inventoryList->rwLock);
                for (auto& entry : a_actor->inventoryList->data)
                    if (entry.object == a_item && entry.stackData && entry.stackData->GetCount())
                        return RE::BSTSmartPointer<RE::TBO_InstanceData>(entry.GetInstanceData(0));
                return std::nullopt;
            };
            auto instance = firstStack();
            const bool added = !instance;
            // The read lock must be released before adding: inventory mutations take the write lock.
            if (added) {
                a_actor->AddObjectToContainer(a_item, {}, 1, nullptr, RE::ITEM_REMOVE_REASON::kNone);
                instance = firstStack();
                if (!instance) return ActionFailure(a_action, i18n::Text("The item could not be added to the inventory"));
            }
            auto* manager = RE::ActorEquipManager::GetSingleton();
            if (!manager || !manager->EquipObject(a_actor, RE::BGSObjectInstance(a_item, instance->get()), 0, 1, nullptr, false, true, false, true, false))
                return ActionFailure(a_action, i18n::Text("The engine could not equip this item"));
            nlohmann::json result{{"action", a_action}, {"success", true},
                {"message", added ? i18n::Format("Added and equipped {} on {}", FormName(a_item), FormName(a_actor)) :
                                    i18n::Format("Equipped {} on {}", FormName(a_item), FormName(a_actor))}};
            if (added) AddWeaponAmmo(a_actor, a_item, a_ammoCount, result);
            return result;
        }

        nlohmann::json QuestState(RE::TESQuest* a_quest, std::string a_action, bool a_success, std::string a_message)
        {
            return {
                { "action", std::move(a_action) },
                { "success", a_success },
                { "message", std::move(a_message) },
                { "formID", FormIDString(a_quest->GetFormID()) },
                { "currentStage", a_quest->currentStage },
                { "initialized", a_quest->alreadyRun },
                { "running", QuestIsRunning(a_quest) },
                { "starting", static_cast<bool>(a_quest->promoteTask) },
                { "eventScoped", QuestIsEventScoped(a_quest) },
                { "eventID", a_quest->eventID },
                { "eventIDHex", FormIDString(a_quest->eventID) },
            };
        }

        class QuestStartCallback final : public RE::BSScript::IStackCallbackFunctor {
        public:
            explicit QuestStartCallback(std::uint32_t a_formID) :
                formID_(a_formID)
            {}

            void CallQueued() override {}

            void CallCanceled() override
            {
                QueueCompletion(false, true);
            }

            void StartMultiDispatch() override {}
            void EndMultiDispatch() override {}

            void operator()(RE::BSScript::Variable a_result) override
            {
                const auto started = a_result.is<bool>() && RE::BSScript::get<bool>(a_result);
                QueueCompletion(started, false);
            }

        private:
            void QueueCompletion(bool a_started, bool a_canceled) const
            {
                const auto formID = formID_;
                auto* tasks = F4SE::GetTaskInterface();
                if (!tasks) {
                    REX::ERROR(
                        "Quest start completion dropped: no task interface for {}",
                        FormIDString(formID));
                    return;
                }
                tasks->AddTask([formID, a_started, a_canceled]() {
                    auto* quest = RE::TESForm::GetFormByID<RE::TESQuest>(formID);
                    if (!quest) {
                        UiBridge::Get().PushQuestStartCompletion(
                            formID,
                            ActionFailure("forceStartQuest", i18n::Text("Quest disappeared before Start completed")));
                        return;
                    }

                    const auto running = QuestIsRunning(quest);
                    const auto message = a_canceled ?
                        i18n::Text("Quest Start was canceled by the Papyrus VM") :
                        a_started ?
                            (running ? i18n::Text("Quest start confirmed") :
                                       i18n::Text("Quest started successfully but is no longer running")) :
                            i18n::Text("Quest Start returned false");
                    auto result = QuestState(
                        quest,
                        "forceStartQuest",
                        a_started && !a_canceled,
                        message);
                    result["queued"] = false;
                    result["confirmed"] = a_started && !a_canceled;
                    result["papyrusResult"] = a_started;
                    REX::INFO(
                        "Quest Start completion: {} ({}) papyrusResult={} canceled={} running={} initialized={} stage={}",
                        EditorID(quest),
                        FormIDString(formID),
                        a_started,
                        a_canceled,
                        running,
                        quest->alreadyRun,
                        quest->currentStage);
                    UiBridge::Get().PushQuestStartCompletion(formID, result);
                });
            }

            std::uint32_t formID_;
        };
    }

    DevToolsService& DevToolsService::Get()
    {
        static DevToolsService instance;
        return instance;
    }

    // For the probes: the runtime editor-id map skips PACK, which resolves only through this service's plugin scan.
    std::string DevToolsService::LookupEditorID(const RE::TESForm* a_form)
    {
        return EditorID(a_form);
    }

    std::vector<std::pair<std::string, std::uint32_t>> DevToolsService::SearchEditorIDs(std::string_view a_prefix, std::size_t a_limit)
    {
        std::shared_lock cacheLock(formEditorIDMutex);
        return editorids::Search(formEditorIDs, formEditorIDIndex, a_prefix, a_limit);
    }

    void DevToolsService::Install()
    {
        if (installed_.exchange(true)) {
            return;
        }

        LoadUserState();
        DevToolsSettings::Get().Load();
        const auto formEditorIDCount = RefreshFormEditorIDs();
        REX::INFO("FusionTools editor ID cache: {} records", formEditorIDCount);
        StartEditorIDIndexing();

        if (auto* player = RE::PlayerCharacter::GetSingleton()) {
            static_cast<RE::BSTEventSource<RE::PositionPlayerEvent>*>(player)->RegisterSink(this);
        }
        if (auto* source = RE::TESCellAttachDetachEvent::GetEventSource()) {
            source->RegisterSink(this);
        }
        if (auto* source = RE::TESCellFullyLoadedEvent::GetEventSource()) {
            source->RegisterSink(this);
        }

        RecordLoadEvent(i18n::Text("Diagnostics ready"),
            RE::PlayerCharacter::GetSingleton() ? RE::PlayerCharacter::GetSingleton()->GetParentCell() : nullptr);
        StartConsoleMonitor();
        REX::INFO("FusionTools event sinks and console-selection monitor installed");
    }

    void DevToolsService::StartConsoleMonitor()
    {
        if (consoleMonitor_.joinable()) {
            return;
        }
        // One poll in flight: during a long load the task queue does not drain, and the polls would pile up.
        static std::atomic_bool queued{ false };
        consoleMonitor_ = std::jthread([](std::stop_token a_stop) {
            while (!a_stop.stop_requested()) {
                std::this_thread::sleep_for(std::chrono::milliseconds(200));
                if (a_stop.stop_requested()) {
                    break;
                }
                if (auto* tasks = F4SE::GetTaskInterface(); tasks && !queued.exchange(true)) {
                    tasks->AddTask([] {
                        queued.store(false);
                        try {
                            DevToolsService::Get().PollConsoleSelection();
                        } catch (const std::exception& error) {
                            REX::WARN("FusionTools console poll failed: {}", error.what());
                        }
                    });
                }
            }
        });
    }

    void DevToolsService::StartEditorIDIndexing()
    {
        if (editorIDIndexer_.joinable()) {
            return;
        }

        auto* data = RE::TESDataHandler::GetSingleton();
        if (!data) {
            REX::WARN("FusionTools cannot start background EditorID indexing: TESDataHandler unavailable");
            return;
        }

        std::vector<PluginEditorIDSource> sources;
        const auto capture = [&](const auto& a_files) {
            for (auto* file : a_files) {
                if (file) {
                    sources.push_back(CapturePluginEditorIDSource(file));
                }
            }
        };
        capture(data->compiledFileCollection.files);
        capture(data->compiledFileCollection.smallFiles);

        REX::INFO("FusionTools background EditorID indexing started: {} plugins", sources.size());
        editorIDIndexer_ = std::jthread([sources = std::move(sources)](std::stop_token a_stop) {
            std::size_t indexedPlugins = 0;
            std::size_t indexedEditorIDs = 0;
            for (const auto& source : sources) {
                if (a_stop.stop_requested()) {
                    break;
                }

                auto result = ReadPluginEditorIDs(source, a_stop);
                if (a_stop.stop_requested()) {
                    break;
                }
                if (!result.error.empty()) {
                    REX::WARN("Plugin EditorID scan failed for {}: {}", source.filename, result.error);
                    continue;
                }

                const auto count = result.editorIDs.size();
                {
                    std::unique_lock cacheLock(formEditorIDMutex);
                    for (auto& [formID, editorID] : result.editorIDs) {
                        formEditorIDs.insert_or_assign(formID, std::move(editorID));
                    }
                }
                ++indexedPlugins;
                indexedEditorIDs += count;
                REX::INFO(
                    "Plugin EditorID scan plugin={} loaded={} compressed={} skipped={}",
                    source.filename,
                    count,
                    result.compressedRecords,
                    result.skippedRecords);
            }
            if (a_stop.stop_requested()) {
                return;
            }
            // This thread is the map's only writer by now, so the sort can share the lock with readers.
            editorids::Index index;
            {
                std::shared_lock cacheLock(formEditorIDMutex);
                index = editorids::BuildIndex(formEditorIDs);
            }
            {
                std::unique_lock cacheLock(formEditorIDMutex);
                formEditorIDIndex = std::move(index);
            }
            REX::INFO(
                "FusionTools background EditorID indexing finished: {} plugins, {} IDs",
                indexedPlugins,
                indexedEditorIDs);
        });
    }

    void DevToolsService::InvalidateCatalogIndex() const
    {
        std::unique_lock lock(catalogMutex_);
        catalogIndex_.clear();
        exteriorCellIndex_.clear();
        catalogIndexReady_ = false;
        std::scoped_lock cacheLock(catalogCacheMutex_);
        catalogCache_.clear();
    }

    void DevToolsService::EnsureCatalogIndex() const
    {
        {
            std::shared_lock lock(catalogMutex_);
            if (catalogIndexReady_) {
                return;
            }
        }

        std::unique_lock lock(catalogMutex_);
        if (catalogIndexReady_) {
            return;
        }
        auto* data = RE::TESDataHandler::GetSingleton();
        if (!data) {
            return;
        }

        catalogIndex_.clear();
        exteriorCellIndex_.clear();
        const auto index = [this]<class T>(
                               RE::TESDataHandler* a_data,
                               std::string_view a_kind,
                               auto a_accept) {
            auto& byPlugin = catalogIndex_[std::string(a_kind)];
            for (auto* form : a_data->GetFormArray<T>()) {
                if (form && a_accept(form)) {
                    byPlugin[form->GetFile(0)].push_back(form->GetFormID());
                }
            }
        };
        const auto all = [](const auto*) { return true; };
        index.template operator()<RE::TESQuest>(data, "quests", all);
        index.template operator()<RE::TESNPC>(data, "creatures", all);
        index.template operator()<RE::TESObjectWEAP>(data, "weapons", all);
        index.template operator()<RE::TESObjectARMO>(data, "armor", [](const RE::TESObjectARMO* a_armor) { return !IsClothing(a_armor); });
        index.template operator()<RE::TESObjectARMO>(data, "clothing", [](const RE::TESObjectARMO* a_armor) { return IsClothing(a_armor); });
        {
            // Only persistent references stay in memory everywhere; temporary ones exist only in loaded cells.
            auto& byPlugin = catalogIndex_["refs"];
            const auto& [forms, lock] = RE::TESForm::GetAllForms();
            RE::BSAutoReadLock readLock{ lock };
            if (forms) {
                for (const auto& entry : *forms) {
                    auto* ref = entry.second ? entry.second->IsReference() : nullptr;
                    if (ref && IsPersistentReference(ref) && !ref->IsDeleted() && ref->GetObjectReference() &&
                        ref != RE::PlayerCharacter::GetSingleton()) {
                        byPlugin[ref->GetFile(0)].push_back(ref->GetFormID());
                    }
                }
            }
        }
        index.template operator()<RE::TESWeather>(data, "weathers", all);
        index.template operator()<RE::ActorValueInfo>(data, "actorValues", all);
        index.template operator()<RE::TESLevItem>(data, "leveledItems", all);
        index.template operator()<RE::TESLevCharacter>(data, "leveledNpcs", all);
        std::unordered_set<std::uint32_t> indexedInteriorCells;
        std::unordered_map<const RE::TESFile*,
            std::unordered_map<ExteriorCellKey, std::size_t, ExteriorCellKeyHash>> exteriorPositions;
        const auto addExteriorCell = [&](const RE::TESFile* a_file,
                                         RE::TESWorldSpace* a_worldspace,
                                         std::int32_t a_gridX,
                                         std::int32_t a_gridY,
                                         std::uint32_t a_loadedCellFormID = 0) {
            if (!a_file || !a_worldspace) {
                return;
            }
            const ExteriorCellKey key{ a_worldspace->GetFormID(), a_gridX, a_gridY };
            auto& entries = exteriorCellIndex_[a_file];
            auto& positions = exteriorPositions[a_file];
            const auto [position, inserted] = positions.try_emplace(key, entries.size());
            if (inserted) {
                entries.push_back({
                    .worldspaceFormID = a_worldspace->GetFormID(),
                    .loadedCellFormID = a_loadedCellFormID,
                    .gridX = a_gridX,
                    .gridY = a_gridY,
                });
            } else if (a_loadedCellFormID != 0) {
                entries[position->second].loadedCellFormID = a_loadedCellFormID;
            }
        };

        for (auto* worldspace : data->GetFormArray<RE::TESWorldSpace>()) {
            if (!worldspace) {
                continue;
            }
            ForEachWorldspaceOffset(worldspace->offsetDataMap, [&](auto* file, auto* offsets) {
                if (!file || !offsets || !offsets->cellFileOffsets) {
                    return;
                }
                const auto minX = ExteriorCellCoordinate(offsets->offsetMinCoords.x);
                const auto minY = ExteriorCellCoordinate(offsets->offsetMinCoords.y);
                const auto maxX = ExteriorCellCoordinate(offsets->offsetMaxCoords.x);
                const auto maxY = ExteriorCellCoordinate(offsets->offsetMaxCoords.y);
                if (!minX || !minY || !maxX || !maxY || *maxX < *minX || *maxY < *minY) {
                    REX::WARN("Skipping invalid exterior grid bounds: world={} plugin={}",
                        FormIDString(worldspace->GetFormID()), file->GetFilename());
                    return;
                }
                const auto width = static_cast<std::int64_t>(*maxX) - *minX + 1;
                const auto height = static_cast<std::int64_t>(*maxY) - *minY + 1;
                const auto entryCount = width * height;
                if (entryCount <= 0 ||
                    static_cast<std::uint64_t>(entryCount) > kMaxExteriorGridEntries) {
                    REX::WARN("Skipping oversized exterior grid: world={} plugin={} size={}x{}",
                        FormIDString(worldspace->GetFormID()), file->GetFilename(), width, height);
                    return;
                }
                // The engine sizes the table from its OFST subrecord, not these bounds, and keeps no length: a plugin
                // edited without regenerating OFST holds fewer entries than the bounds cover. The allocator can't be
                // asked either: under a replaced memory manager (Buffout 4) MemoryManager::Size hands the block to the
                // CRT's _msize, which kills the game with no crash log. So the read stops at the table's readable pages.
                const auto readableEntries = static_cast<std::int64_t>(
                    ReadableBytes(offsets->cellFileOffsets) / sizeof(std::uint32_t));
                if (readableEntries < entryCount) {
                    REX::WARN("Exterior grid runs past readable memory: world={} plugin={} bounds={} readable={}",
                        FormIDString(worldspace->GetFormID()), file->GetFilename(), entryCount, readableEntries);
                }
                const auto scanned = std::min(entryCount, readableEntries);
                for (std::int64_t gridIndex = 0; gridIndex < scanned; ++gridIndex) {
                    if (offsets->cellFileOffsets[gridIndex] == 0) {
                        continue;
                    }
                    addExteriorCell(
                        file,
                        worldspace,
                        *minX + static_cast<std::int32_t>(gridIndex % width),
                        *minY + static_cast<std::int32_t>(gridIndex / width));
                }
            });
        }

        const auto indexCell = [&](RE::TESObjectCELL* a_cell) {
            if (!a_cell) {
                return;
            }
            auto* file = a_cell->GetFile(0);
            if (!file) {
                return;
            }
            if (a_cell->IsExterior()) {
                const auto* coordinates = a_cell->GetCoordinates();
                if (coordinates && a_cell->worldSpace) {
                    addExteriorCell(file, a_cell->worldSpace, coordinates->cellX,
                        coordinates->cellY, a_cell->GetFormID());
                }
                return;
            }
            if (!indexedInteriorCells.insert(a_cell->GetFormID()).second) {
                return;
            }
            catalogIndex_["interiors"][file].push_back(a_cell->GetFormID());
        };
        for (auto* cell : data->interiorCells) {
            indexCell(cell);
        }
        for (auto* cell : data->GetFormArray<RE::TESObjectCELL>()) {
            indexCell(cell);
        }
        for (auto* worldspace : data->GetFormArray<RE::TESWorldSpace>()) {
            if (!worldspace) {
                continue;
            }
            for (const auto& entry : worldspace->cellMap) {
                indexCell(entry.second);
            }
        }
        index.template operator()<RE::TESWorldSpace>(data, "worldspaces", all);
        index.template operator()<RE::TESAmmo>(data, "ammo", all);
        index.template operator()<RE::AlchemyItem>(data, "aid", all);
        index.template operator()<RE::TESObjectMISC>(data, "misc", all);
        index.template operator()<RE::TESKey>(data, "keys", all);
        index.template operator()<RE::TESObjectBOOK>(data, "books", all);
        index.template operator()<RE::TESObjectBOOK>(data, "notes", all);
        index.template operator()<RE::BGSNote>(data, "notes", all);
        index.template operator()<RE::TESObjectCONT>(data, "containers", all);
        index.template operator()<RE::TESFurniture>(data, "furniture", all);
        index.template operator()<RE::TESObjectACTI>(data, "activators", all);
        index.template operator()<RE::TESObjectSTAT>(data, "statics", all);
        index.template operator()<RE::TESObjectSTAT>(data, "placeables", all);
        index.template operator()<RE::BGSMovableStatic>(data, "placeables", all);
        index.template operator()<RE::TESObjectCONT>(data, "placeables", all);
        index.template operator()<RE::TESObjectACTI>(data, "placeables", all);
        index.template operator()<RE::TESFurniture>(data, "placeables", all);
        index.template operator()<RE::TESObjectDOOR>(data, "placeables", all);
        index.template operator()<RE::BGSTerminal>(data, "placeables", all);
        index.template operator()<RE::BGSTalkingActivator>(data, "placeables", all);
        index.template operator()<RE::TESFlora>(data, "placeables", all);
        index.template operator()<RE::TESObjectTREE>(data, "placeables", all);
        index.template operator()<RE::TESObjectLIGH>(data, "placeables", all);
        index.template operator()<RE::TESGlobal>(data, "globals", all);
        index.template operator()<RE::SpellItem>(data, "spells", all);
        catalogIndexReady_ = true;

        std::size_t indexed = 0;
        for (const auto& [kind, plugins] : catalogIndex_) {
            static_cast<void>(kind);
            for (const auto& [plugin, ids] : plugins) {
                static_cast<void>(plugin);
                indexed += ids.size();
            }
        }
        REX::INFO("FusionTools compact catalog index ready: {} FormIDs across {} catalogs",
            indexed, catalogIndex_.size());
        std::size_t exteriorCellCount = 0;
        for (const auto& [file, entries] : exteriorCellIndex_) {
            static_cast<void>(file);
            exteriorCellCount += entries.size();
        }
        REX::INFO("FusionTools cell catalogs: {} interiors, {} exterior grid cells",
            indexedInteriorCells.size(), exteriorCellCount);
    }

    nlohmann::json DevToolsService::BuildCatalogs() const
    {
        nlohmann::json result{
            { "plugins", nlohmann::json::array() },
        };
        auto* data = RE::TESDataHandler::GetSingleton();
        if (!data) {
            result["error"] = i18n::Text("TESDataHandler is not available");
            return result;
        }

        EnsureCatalogIndex();
        static constexpr std::array<std::string_view, 26> kinds{
            "quests", "creatures", "weapons", "armor", "weathers", "actorValues",
            "interiors", "exteriorCells", "worldspaces", "ammo", "aid", "misc",
            "keys", "books", "containers", "furniture", "activators", "statics", "globals",
            "notes", "clothing", "refs", "leveledItems", "leveledNpcs", "placeables", "spells"
        };
        std::unordered_map<const RE::TESFile*, std::array<std::size_t, kinds.size()>> counts;
        const auto registerFile = [&](const RE::TESFile* a_file) {
            if (a_file) {
                counts.try_emplace(a_file);
            }
        };
        for (auto* file : data->compiledFileCollection.files) {
            registerFile(file);
        }
        for (auto* file : data->compiledFileCollection.smallFiles) {
            registerFile(file);
        }

        {
            std::shared_lock lock(catalogMutex_);
            for (std::size_t kindIndex = 0; kindIndex < kinds.size(); ++kindIndex) {
                const auto foundKind = catalogIndex_.find(std::string(kinds[kindIndex]));
                if (foundKind == catalogIndex_.end()) {
                    continue;
                }
                for (const auto& [file, ids] : foundKind->second) {
                    const auto foundFile = counts.find(file);
                    if (foundFile != counts.end()) {
                        foundFile->second[kindIndex] = ids.size();
                    }
                }
            }
            for (const auto& [file, entries] : exteriorCellIndex_) {
                const auto foundFile = counts.find(file);
                if (foundFile != counts.end()) {
                    foundFile->second[7] = entries.size();
                }
            }
        }

        const auto appendPlugin = [&](const RE::TESFile* a_file, std::string a_index, bool a_light) {
            if (!a_file) {
                return;
            }
            const auto& values = counts[a_file];
            result["plugins"].push_back({
                { "name", std::string(a_file->GetFilename()) },
                { "index", std::move(a_index) },
                { "light", a_light },
                { "counts", {
                      { "quests", values[0] },
                      { "creatures", values[1] },
                      { "weapons", values[2] },
                      { "armor", values[3] },
                      { "weathers", values[4] },
                      { "actorValues", values[5] },
                      { "interiors", values[6] },
                      { "exteriorCells", values[7] },
                      { "worldspaces", values[8] },
                      { "locations", values[6] + values[7] + values[8] },
                      { "ammo", values[9] },
                      { "aid", values[10] },
                      { "misc", values[11] },
                      { "keys", values[12] },
                      { "books", values[13] },
                      { "containers", values[14] },
                      { "furniture", values[15] },
                      { "activators", values[16] },
                      { "statics", values[17] },
                      { "globals", values[18] },
                      { "notes", values[19] },
                      { "clothing", values[20] },
                      { "refs", values[21] },
                      { "leveledItems", values[22] },
                      { "leveledNpcs", values[23] },
                      { "placeables", values[24] },
                      { "spells", values[25] },
                      { "spawnCatalog", values[9] + values[10] + values[11] +
                            values[12] + values[13] + values[14] + values[15] +
                            values[16] + values[17] + values[25] },
                  } },
            });
        };
        for (auto* file : data->compiledFileCollection.files) {
            if (!file) {
                continue;
            }
            appendPlugin(file, std::format("{:02X}", file->GetCompileIndex()), false);
        }
        for (auto* file : data->compiledFileCollection.smallFiles) {
            if (!file) {
                continue;
            }
            appendPlugin(file, std::format("FE:{:03X}", file->GetSmallFileCompileIndex()), true);
        }

        result["pluginCount"] = result["plugins"].size();
        return result;
    }

    nlohmann::json DevToolsService::BuildCatalogPage(const nlohmann::json& a_request) const
    {
        const auto started = std::chrono::steady_clock::now();
        const auto kind = a_request.value("kind", "");
        const auto objectType = a_request.value("objectType", "");
        const auto plugin = a_request.value("plugin", "");
        // "spawnAll" merges every spawnable kind; plugin "*" spans the whole load order, and rows then
        // carry their own plugin (and, for the spawn catalog, their own kind).
        const auto spawnCatalog = kind == "spawnAll" || IsSpawnKind(kind);
        const auto allPlugins = plugin == "*";
        const auto rowPlugin = [&](const RE::TESForm* a_form) { return allPlugins ? PluginName(a_form) : plugin; };
        auto query = Lowercase(a_request.value("query", ""));
        if (query.size() > 160) {
            query.resize(160);
        }
        const auto hideUnnamedCreatures =
            kind == "creatures" && a_request.value("hideUnnamed", false);
        const auto equipmentCatalog = kind == "weapons" || kind == "armor" || kind == "clothing";
        const auto hideTestRecords =
            equipmentCatalog && a_request.value("hideTestRecords", false);
        const auto hideCreatureRecords =
            equipmentCatalog && a_request.value("hideCreatureRecords", false);
        const auto hideUnplayableRecords =
            equipmentCatalog && a_request.value("hideUnplayableRecords", false);
        const auto hideCutRecords =
            equipmentCatalog && a_request.value("hideCutRecords", false);
        // WEAP and ARMO share the record header's Non-Playable bit, which keeps an item out of every inventory.
        constexpr std::uint32_t kNonPlayableFlag = 1u << 2;
        const auto includeEquipmentRecord = [&](const RE::TESForm* a_form, std::string_view a_editorID) {
            const auto editorID = Lowercase(std::string(a_editorID));
            return (!hideTestRecords ||
                       (!editorID.starts_with("zzz") &&!editorID.starts_with("test_") &&
                           !editorID.starts_with("del_"))) &&
                   (!hideCreatureRecords ||
                       (!editorID.starts_with("cr") && !editorID.contains("_cr"))) &&
                   (!hideUnplayableRecords ||
                       (!editorID.contains("unplayable") && !editorID.contains("nonplayable") &&
                        (a_form->formFlags & kNonPlayableFlag) == 0)) &&
                   // Case-sensitive: converted cut content is prefixed CUT_, while "Cutter" or "Executioner" are real items.
                   (!hideCutRecords || !a_editorID.contains("CUT"));
        };
        const auto gridX = a_request.contains("gridX") && a_request["gridX"].is_number_integer() ?
                               std::optional<std::int32_t>(a_request["gridX"].get<std::int32_t>()) :
                               std::nullopt;
        const auto gridY = a_request.contains("gridY") && a_request["gridY"].is_number_integer() ?
                               std::optional<std::int32_t>(a_request["gridY"].get<std::int32_t>()) :
                               std::nullopt;

        auto* data = RE::TESDataHandler::GetSingleton();
        if (!data) {
            auto result = ActionFailure("requestCatalogPage", i18n::Text("TESDataHandler is not available"));
            result["kind"] = kind;
            result["requestID"] = a_request.value("requestID", std::uint64_t{ 0 });
            return result;
        }

        const RE::TESFile* selectedFile = nullptr;
        const auto findFile = [&](const auto& a_files) {
            for (auto* file : a_files) {
                if (file && file->GetFilename() == plugin) {
                    selectedFile = file;
                    return true;
                }
            }
            return false;
        };
        if (!findFile(data->compiledFileCollection.files)) {
            findFile(data->compiledFileCollection.smallFiles);
        }

        // Query, sort and page are applied to the prepared catalog; everything that decides which rows
        // exist is part of the cache key.
        const auto live = IsLiveCatalog(kind);
        const auto cacheKey = std::format("{}|{}|{}{}{}{}{}|{}|{}|{}", kind, plugin, hideUnnamedCreatures, hideTestRecords,
            hideCreatureRecords, hideUnplayableRecords, hideCutRecords, gridX ? std::to_string(*gridX) : "", gridY ? std::to_string(*gridY) : "", objectType);
        const auto finish = [&](PreparedCatalog& a_catalog, bool a_cached) {
            SortCatalog(a_catalog, a_request.value("sortKey", "name"), a_request.value("ascending", true));
            auto result = CatalogPageFrom(a_catalog, a_request, kind, query);
            if (kind == "interiors" || kind == "exteriorCells" || kind == "worldspaces") {
                auto* player = RE::PlayerCharacter::GetSingleton();
                auto* currentCell = player ? player->GetParentCell() : nullptr;
                auto* currentWorldspace = currentCell && currentCell->IsExterior() ?
                                              currentCell->worldSpace :
                                              nullptr;
                result["current"] = {
                    { "cell", FormSummary(currentCell) },
                    { "worldspace", FormSummary(currentWorldspace) },
                };
            }
            const auto elapsed = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - started).count();
            result["elapsedMilliseconds"] = elapsed;
            if (DevToolsSettings::Get().LogCatalogRequests() || elapsed > 250.0) {
                REX::INFO(
                    "Catalog page kind={} plugin={} cached={} queryLength={} matches={} page={}/{} rows={} elapsedMs={:.2f}",
                    kind,
                    plugin,
                    a_cached,
                    query.size(),
                    result["totalMatches"].get<std::size_t>(),
                    result["page"].get<std::size_t>() + 1,
                    result["pageCount"].get<std::size_t>(),
                    result["rows"].size(),
                    elapsed);
            }
            return result;
        };
        if (!live) {
            std::scoped_lock lock(catalogCacheMutex_);
            if (const auto found = catalogCache_.find(cacheKey); found != catalogCache_.end()) {
                found->second->lastUse = ++catalogCacheClock_;
                return finish(*found->second, true);
            }
        }

        EnsureCatalogIndex();
        std::vector<std::uint32_t> indexedIDs;
        std::vector<std::pair<const RE::TESFile*, ExteriorCellCatalogEntry>> indexedExteriorCells;
        std::vector<std::pair<std::uint32_t, std::string_view>> spawnIDs;
        {
            std::shared_lock lock(catalogMutex_);
            const auto foundKind = catalogIndex_.find(IsReferenceKind(kind) ? std::string("refs") : kind);
            if (foundKind != catalogIndex_.end()) {
                if (allPlugins) {
                    for (const auto& [file, ids] : foundKind->second) {
                        static_cast<void>(file);
                        indexedIDs.insert(indexedIDs.end(), ids.begin(), ids.end());
                    }
                } else if (const auto foundPlugin = foundKind->second.find(selectedFile);
                           foundPlugin != foundKind->second.end()) {
                    indexedIDs = foundPlugin->second;
                }
            }
            if (spawnCatalog) {
                for (const auto spawnKind : kSpawnKinds) {
                    if (kind != "spawnAll" && kind != spawnKind) {
                        continue;
                    }
                    const auto found = catalogIndex_.find(std::string(spawnKind));
                    if (found == catalogIndex_.end()) {
                        continue;
                    }
                    for (const auto& [file, ids] : found->second) {
                        if (!allPlugins && file != selectedFile) {
                            continue;
                        }
                        for (const auto id : ids) {
                            spawnIDs.emplace_back(id, spawnKind);
                        }
                    }
                }
            }
            if (kind == "exteriorCells") {
                for (const auto& [file, entries] : exteriorCellIndex_) {
                    if (!allPlugins && file != selectedFile) {
                        continue;
                    }
                    for (const auto& entry : entries) {
                        indexedExteriorCells.emplace_back(file, entry);
                    }
                }
            }
        }

        std::vector<nlohmann::json> rows;
        std::size_t totalForPlugin = 0;
        const auto append = [&](const RE::TESForm* a_form, nlohmann::json a_row, bool a_include = true) {
            if (!a_form || (!allPlugins && a_form->GetFile(0) != selectedFile)) {
                return;
            }
            ++totalForPlugin;
            if (a_include) {
                rows.push_back(WithLastOverride(std::move(a_row), a_form));
            }
        };

        if (kind == "quests") {
            for (const auto formID : indexedIDs) {
                auto* quest = RE::TESForm::GetFormByID<RE::TESQuest>(formID);
                if (!quest) {
                    continue;
                }
                const auto running = QuestIsRunning(quest);
                append(quest, {
                    { "formID", FormIDString(quest->GetFormID()) },
                    { "name", FormName(quest) },
                    { "editorID", EditorID(quest) },
                    { "plugin", rowPlugin(quest) },
                    { "currentStage", quest->currentStage },
                    { "initialized", quest->alreadyRun },
                    { "running", running },
                    { "status", running ? i18n::Text("Running") : i18n::Text("Stopped") },
                    { "priority", quest->data.priority },
                    { "questType", quest->data.questType },
                });
            }
        } else if (kind == "creatures") {
            for (const auto formID : indexedIDs) {
                auto* npc = RE::TESForm::GetFormByID<RE::TESNPC>(formID);
                if (!npc) {
                    continue;
                }
                const auto* race = npc->GetFormRace();
                const auto fullName = RE::TESFullName::GetFullName(*npc);
                const auto name = fullName.empty() ? EditorID(npc) : Utf8(fullName);
                append(npc, {
                    { "formID", FormIDString(npc->GetFormID()) },
                    { "name", name },
                    { "editorID", EditorID(npc) },
                    { "plugin", rowPlugin(npc) },
                    { "race", race ? (FormName(race).empty() ? EditorID(race) : FormName(race)) : "" },
                    { "raceFormID", race ? FormIDString(race->GetFormID()) : "" },
                    { "level", npc->actorData.level },
                    { "unique", npc->IsUnique() },
                    { "essential", npc->IsEssential() },
                }, !hideUnnamedCreatures || !fullName.empty());
            }
        } else if (kind == "weapons") {
            for (const auto formID : indexedIDs) {
                auto* weapon = RE::TESForm::GetFormByID<RE::TESObjectWEAP>(formID);
                if (!weapon) {
                    continue;
                }
                const auto editorID = EditorID(weapon);
                append(weapon, {
                    { "formID", FormIDString(weapon->GetFormID()) },
                    { "name", FormName(weapon) },
                    { "editorID", editorID },
                    { "plugin", rowPlugin(weapon) },
                    { "category", WeaponCategory(weapon) },
                    { "damage", weapon->weaponData.attackDamage },
                    { "weight", weapon->weaponData.weight },
                    { "value", weapon->weaponData.value },
                    { "ammo", FormSummary(weapon->weaponData.ammo) },
                    { "recordFlags", itemflags::Record(weapon->GetFormFlags(), "WEAP") },
                    { "weaponFlags", itemflags::Weapon(weapon->weaponData.flags.underlying()) },
                }, includeEquipmentRecord(weapon, editorID));
            }
        } else if (kind == "armor" || kind == "clothing") {
            for (const auto formID : indexedIDs) {
                auto* armor = RE::TESForm::GetFormByID<RE::TESObjectARMO>(formID);
                if (!armor) {
                    continue;
                }
                const auto editorID = EditorID(armor);
                append(armor, {
                    { "formID", FormIDString(armor->GetFormID()) },
                    { "name", FormName(armor) },
                    { "editorID", editorID },
                    { "plugin", rowPlugin(armor) },
                    { "category", kind == "clothing" ? "Clothing" : "Armor" },
                    { "rating", armor->armorData.rating },
                    { "weight", armor->armorData.weight },
                    { "value", armor->armorData.value },
                    { "slots", ArmorSlots(armor) },
                    { "recordFlags", itemflags::Record(armor->GetFormFlags(), "ARMO") },
                }, includeEquipmentRecord(armor, editorID));
            }
        } else if (IsReferenceKind(kind)) {
            const std::string_view wanted = kind == "refCharacters" ? "Character" : kind == "refItems" ? "Item" : "";
            for (const auto formID : indexedIDs) {
                auto* form = RE::TESForm::GetFormByID(formID);
                auto* ref = form ? form->IsReference() : nullptr;
                auto* base = ref ? ref->GetObjectReference() : nullptr;
                if (!base) {
                    continue;
                }
                const auto group = ReferenceGroup(base);
                auto* cell = ref->GetParentCell();
                auto* worldspace = cell ? cell->worldSpace : nullptr;
                const auto& position = ref->data.location;
                const auto label = [](const RE::TESForm* a_form) {
                    auto name = FormName(a_form);
                    return name.empty() ? EditorID(a_form) : name;
                };
                const auto where = worldspace ? std::format("{} ({:.0f}, {:.0f})", label(worldspace), position.x, position.y) :
                                   cell       ? label(cell) :
                                                std::string("—");
                append(ref, {
                    { "formID", FormIDString(formID) },
                    { "name", FormName(base) },
                    { "editorID", EditorID(base) },
                    { "plugin", rowPlugin(ref) },
                    { "category", group },
                    { "type", std::string(base->GetFormTypeString()) },
                    { "baseFormID", FormIDString(base->GetFormID()) },
                    { "location", where },
                    { "disabled", ref->IsDisabled() },
                }, wanted.empty() || group == wanted);
            }
        } else if (kind == "weathers") {
            auto* sky = RE::Sky::GetSingleton();
            for (const auto formID : indexedIDs) {
                auto* weather = RE::TESForm::GetFormByID<RE::TESWeather>(formID);
                if (!weather) {
                    continue;
                }
                const auto current = sky && sky->currentWeather == weather;
                const auto override = sky && sky->overrideWeather == weather;
                const auto defaultWeather = sky && sky->defaultWeather == weather;
                append(weather, {
                    { "formID", FormIDString(weather->GetFormID()) },
                    { "name", FormName(weather) },
                    { "editorID", EditorID(weather) },
                    { "plugin", rowPlugin(weather) },
                    { "category", WeatherCategory(weather) },
                    { "current", current },
                    { "override", override },
                    { "default", defaultWeather },
                    { "state", override ? "Override" : current ? "Current" : defaultWeather ? "Default" : "" },
                });
            }
        } else if (kind == "actorValues") {
            auto* player = RE::PlayerCharacter::GetSingleton();
            // At the main menu the player exists but its actor values are not set up (null vfunc call).
            if (!player || !player->parentCell) {
                auto result = ActionFailure("requestCatalogPage", i18n::Text("Player is not available"));
                result["kind"] = kind;
                result["requestID"] = a_request.value("requestID", std::uint64_t{ 0 });
                return result;
            }
            using Flag = RE::ActorValue::Flags;
            for (const auto formID : indexedIDs) {
                auto* actorValue = RE::TESForm::GetFormByID<RE::ActorValueInfo>(formID);
                if (!actorValue) {
                    continue;
                }
                const auto flags = fusionframework::actorvalues::Flags(*actorValue);
                append(actorValue, {
                    { "formID", FormIDString(actorValue->GetFormID()) },
                    { "name", FormName(actorValue) },
                    { "editorID", EditorID(actorValue) },
                    { "plugin", rowPlugin(actorValue) },
                    { "type", ActorValueTypeName(fusionframework::actorvalues::Type(*actorValue).get()) },
                    { "baseValue", player->GetBaseActorValue(*actorValue) },
                    { "permanentValue", PermanentActorValue(*player, *actorValue) },
                    { "currentValue", CurrentActorValue(*player, *actorValue) },
                    { "defaultValue", fusionframework::actorvalues::DefaultValue(*actorValue) },
                    { "scriptWritable", flags.none(Flag::kNoScriptModAV) },
                    { "derived", flags.any(Flag::kDerived) },
                    { "enumeration", flags.any(Flag::kEnumeration) },
                    { "flags", flags.underlying() },
                });
            }
        } else if (kind == "interiors") {
            for (const auto formID : indexedIDs) {
                auto* cell = RE::TESForm::GetFormByID<RE::TESObjectCELL>(formID);
                if (!cell || !cell->IsInterior()) {
                    continue;
                }
                const auto editorID = EditorID(cell);
                append(cell, {
                    { "formID", FormIDString(cell->GetFormID()) },
                    { "locationKey", FormIDString(cell->GetFormID()) },
                    { "name", FormName(cell) },
                    { "editorID", editorID },
                    { "plugin", rowPlugin(cell) },
                    { "context", editorID },
                    { "gridX", nullptr },
                    { "gridY", nullptr },
                    { "teleportable", !editorID.empty() },
                });
            }
        } else if (kind == "exteriorCells") {
            for (const auto& [file, entry] : indexedExteriorCells) {
                ++totalForPlugin;
                const auto cellPlugin = file ? std::string(file->GetFilename()) : plugin;
                const auto coordinatesMatch =
                    (!gridX || entry.gridX == *gridX) &&
                    (!gridY || entry.gridY == *gridY);
                if (!coordinatesMatch) {
                    continue;
                }
                auto* worldspace = RE::TESForm::GetFormByID<RE::TESWorldSpace>(
                    entry.worldspaceFormID);
                const auto worldspaceName = worldspace ? FormName(worldspace) : "";
                const auto worldspaceEditorID = worldspace ? EditorID(worldspace) : "";
                const auto worldspaceLabel = !worldspaceName.empty() ?
                    worldspaceName : !worldspaceEditorID.empty() ?
                        worldspaceEditorID : FormIDString(entry.worldspaceFormID);
                nlohmann::json row{
                    { "formID", entry.loadedCellFormID ?
                          FormIDString(entry.loadedCellFormID) : "" },
                    { "locationKey", std::format("{}:{}:{},{}", cellPlugin,
                          FormIDString(entry.worldspaceFormID), entry.gridX, entry.gridY) },
                    { "name", std::format("{} [{}, {}]", worldspaceLabel,
                          entry.gridX, entry.gridY) },
                    { "editorID", "" },
                    { "plugin", cellPlugin },
                    { "worldspaceFormID", FormIDString(entry.worldspaceFormID) },
                    { "worldspaceName", worldspaceName },
                    { "worldspaceEditorID", worldspaceEditorID },
                    { "context", worldspaceLabel },
                    { "gridX", entry.gridX },
                    { "gridY", entry.gridY },
                    { "teleportable", worldspace != nullptr },
                };
                const auto* loadedCell = entry.loadedCellFormID ? RE::TESForm::GetFormByID(entry.loadedCellFormID) : nullptr;
                rows.push_back(WithLastOverride(std::move(row), loadedCell));
            }
        } else if (kind == "worldspaces") {
            std::unordered_map<std::uint32_t, std::unordered_set<std::uint64_t>> worldCellCoordinates;
            {
                std::shared_lock lock(catalogMutex_);
                for (const auto& [file, entries] : exteriorCellIndex_) {
                    static_cast<void>(file);
                    for (const auto& entry : entries) {
                        const auto coordinate =
                            (static_cast<std::uint64_t>(static_cast<std::uint32_t>(entry.gridX)) << 32) |
                            static_cast<std::uint32_t>(entry.gridY);
                        worldCellCoordinates[entry.worldspaceFormID].insert(coordinate);
                    }
                }
            }
            for (const auto formID : indexedIDs) {
                auto* worldspace = RE::TESForm::GetFormByID<RE::TESWorldSpace>(formID);
                if (!worldspace) {
                    continue;
                }
                append(worldspace, {
                    { "formID", FormIDString(worldspace->GetFormID()) },
                    { "name", FormName(worldspace) },
                    { "editorID", EditorID(worldspace) },
                    { "plugin", rowPlugin(worldspace) },
                    { "context", EditorID(worldspace).empty() ?
                          (worldspace->parentWorld ? FormName(worldspace->parentWorld) : "") :
                          EditorID(worldspace) },
                    { "centerX", worldspace->fixedCenter.x },
                    { "centerY", worldspace->fixedCenter.y },
                    { "gridX", worldspace->fixedCenter.x },
                    { "gridY", worldspace->fixedCenter.y },
                    { "cellCount", worldCellCoordinates[worldspace->GetFormID()].size() },
                    { "parentFormID", worldspace->parentWorld ?
                          FormIDString(worldspace->parentWorld->GetFormID()) : "" },
                    { "parentName", worldspace->parentWorld ? FormName(worldspace->parentWorld) : "" },
                    { "teleportable", true },
                });
            }
        } else if (kind == "leveledItems" || kind == "leveledNpcs") {
            for (const auto formID : indexedIDs) {
                auto* form = RE::TESForm::GetFormByID(formID);
                const auto* list = LeveledListOf(form);
                if (!list) {
                    continue;
                }
                append(form, {
                    { "formID", FormIDString(formID) },
                    { "name", EditorID(form) },
                    { "editorID", EditorID(form) },
                    { "plugin", rowPlugin(form) },
                    { "entries", LeveledEntryCount(*list) },
                    { "chanceNone", list->chanceNone },
                    { "flags", LeveledFlags(list->llFlags) },
                });
            }
        } else if (kind == "notes") {
            for (const auto formID : indexedIDs) {
                auto* form = RE::TESForm::GetFormByID(formID);
                if (!form) {
                    continue;
                }
                if (form->As<RE::TESObjectBOOK>()) {
                    append(form, {
                        { "formID", FormIDString(formID) },
                        { "name", FormName(form) },
                        { "editorID", EditorID(form) },
                        { "plugin", rowPlugin(form) },
                        { "kind", "Readable" },
                        { "type", "BOOK" },
                    });
                } else if (auto* note = form->As<RE::BGSNote>()) {
                    const auto type = static_cast<RE::BGSNote::NOTE_TYPE>(note->type);
                    const auto kindName = type == RE::BGSNote::NOTE_TYPE::kVoice ? "Audio" :
                                          type == RE::BGSNote::NOTE_TYPE::kScene ? "Scene" :
                                          type == RE::BGSNote::NOTE_TYPE::kProgram ? "Program" :
                                          type == RE::BGSNote::NOTE_TYPE::kTerminal ? "Terminal" :
                                          "Unknown";
                    append(form, {
                        { "formID", FormIDString(formID) },
                        { "name", FormName(form) },
                        { "editorID", EditorID(form) },
                        { "plugin", rowPlugin(form) },
                        { "kind", kindName },
                        { "type", "NOTE" },
                    });
                }
            }
        } else if (spawnCatalog) {
            for (const auto& [formID, spawnKind] : spawnIDs) {
                auto* form = RE::TESForm::GetFormByID(formID);
                auto* bound = form ? form->As<RE::TESBoundObject>() : nullptr;
                if (!form || !bound) {
                    continue;
                }
                const auto inventoryItem = IsInventorySpawnKind(spawnKind);
                append(form, {
                    { "formID", FormIDString(formID) },
                    { "name", FormName(form) },
                    { "editorID", EditorID(form) },
                    { "plugin", rowPlugin(form) },
                    { "category", spawnKind },
                    { "type", SafeText(form->GetFormTypeString()) },
                    { "inventoryItem", inventoryItem },
                    { "action", spawnKind == "spells" ? "addSpell" : inventoryItem ? "addItem" : "spawnForm" },
                });
            }
        } else if (kind == "placeables") {
            for (const auto formID : indexedIDs) {
                auto* form = RE::TESForm::GetFormByID(formID);
                if (!form || !form->As<RE::TESBoundObject>()) continue;
                const auto type = SafeText(form->GetFormTypeString());
                append(form, {{"formID", FormIDString(formID)}, {"name", FormName(form)},
                    {"editorID", EditorID(form)}, {"plugin", rowPlugin(form)}, {"type", type}},
                    objectType.empty() || type == objectType);
            }
        } else if (kind == "globals") {
            for (const auto formID : indexedIDs) {
                auto* global = RE::TESForm::GetFormByID<RE::TESGlobal>(formID);
                if (!global) {
                    continue;
                }
                append(global, {
                    { "formID", FormIDString(formID) },
                    { "name", FormName(global) },
                    { "editorID", EditorID(global) },
                    { "plugin", rowPlugin(global) },
                    { "type", "Global" },
                    { "value", global->value },
                    { "editable", true },
                });
            }
        } else {
            auto result = ActionFailure("requestCatalogPage", i18n::Text("Unknown catalog kind"));
            result["kind"] = kind;
            result["requestID"] = a_request.value("requestID", std::uint64_t{ 0 });
            return result;
        }

        auto prepared = PrepareCatalog(std::move(rows), totalForPlugin);
        if (!live) {
            std::scoped_lock lock(catalogCacheMutex_);
            prepared->lastUse = ++catalogCacheClock_;
            catalogCache_[cacheKey] = prepared;
            const auto cachedRows = [&] {
                std::size_t total = 0;
                for (const auto& [key, catalog] : catalogCache_) {
                    static_cast<void>(key);
                    total += catalog->rows.size();
                }
                return total;
            };
            while (catalogCache_.size() > 1 && cachedRows() > kCatalogCacheRowBudget) {
                auto oldest = catalogCache_.begin();
                for (auto it = catalogCache_.begin(); it != catalogCache_.end(); ++it) {
                    if (it->second->lastUse < oldest->second->lastUse) {
                        oldest = it;
                    }
                }
                catalogCache_.erase(oldest);
            }
        }
        return finish(*prepared, false);
    }

    nlohmann::json DevToolsService::BuildLeveledDetails(std::uint32_t a_formID) const
    {
        auto* form = RE::TESForm::GetFormByID(a_formID);
        const auto* list = LeveledListOf(form);
        if (!list) {
            return ActionFailure("requestLeveledDetails", i18n::Text("Leveled list was not found"));
        }
        nlohmann::json entries = nlohmann::json::array();
        ForEachLeveledEntry(*list, [&](const RE::LEVELED_OBJECT& a_entry) {
            const auto* entry = a_entry.form;
            entries.push_back(WithLastOverride({
                { "formID", entry ? FormIDString(entry->GetFormID()) : "" },
                { "name", entry ? FormName(entry) : "" },
                { "editorID", entry ? EditorID(entry) : "" },
                { "plugin", entry ? PluginName(entry) : "" },
                { "type", entry ? SafeText(entry->GetFormTypeString()) : "" },
                { "leveled", LeveledListOf(entry) != nullptr },
                { "level", a_entry.level },
                { "count", a_entry.count },
                { "chanceNone", a_entry.chanceNone },
            }, entry));
        });
        return WithLastOverride({
            { "action", "requestLeveledDetails" },
            { "success", true },
            { "formID", FormIDString(a_formID) },
            { "editorID", EditorID(form) },
            { "plugin", PluginName(form) },
            { "kind", form->As<RE::TESLevCharacter>() ? "Leveled NPC" : "Leveled item" },
            { "chanceNone", list->chanceNone },
            { "chanceGlobal", list->chanceGlobal ? EditorID(list->chanceGlobal) : "" },
            { "flags", LeveledFlags(list->llFlags) },
            { "entries", std::move(entries) },
        }, form);
    }

    nlohmann::json DevToolsService::BuildNoteDetails(std::uint32_t a_formID) const
    {
        auto* form = RE::TESForm::GetFormByID(a_formID);
        if (!form) {
            return ActionFailure("requestNoteDetails", i18n::Text("Note form was not found"));
        }

        auto result = WithLastOverride({
            { "action", "requestNoteDetails" },
            { "success", true },
            { "formID", FormIDString(a_formID) },
            { "name", FormName(form) },
            { "editorID", EditorID(form) },
            { "plugin", PluginName(form) },
            { "content", "" },
            { "contentAvailable", false },
            { "linked", nullptr },
        }, form);

        if (auto* book = form->As<RE::TESObjectBOOK>()) {
            RE::BSString text;
            book->GetDescription(text, book);
            const auto content = text.c_str() ? std::string(text.c_str(), text.size()) : std::string{};
            result["kind"] = "Readable";
            result["type"] = "BOOK";
            result["content"] = content;
            result["contentAvailable"] = !content.empty();
            return result;
        }

        auto* note = form->As<RE::BGSNote>();
        if (!note) {
            return ActionFailure("requestNoteDetails", i18n::Text("Form is not a BOOK or NOTE record"));
        }

        result["type"] = "NOTE";
        result["playable"] = note->type == RE::BGSNote::NOTE_TYPE::kVoice || note->type == RE::BGSNote::NOTE_TYPE::kScene;
        switch (static_cast<RE::BGSNote::NOTE_TYPE>(note->type)) {
            case RE::BGSNote::NOTE_TYPE::kVoice:
                result["kind"] = "Audio";
                result["linked"] = FormSummary(note->GetNoteSound());
                result["unavailableReason"] = i18n::Text("Audio holotapes do not expose a text transcript.");
                break;
            case RE::BGSNote::NOTE_TYPE::kScene:
                result["kind"] = "Scene";
                result["linked"] = FormSummary(note->GetNoteScene());
                result["unavailableReason"] = i18n::Text("Scene holotapes do not expose a combined text transcript.");
                break;
            case RE::BGSNote::NOTE_TYPE::kProgram: {
                result["kind"] = "Program";
                const auto program = note->GetNoteProgram();
                result["program"] = SafeText(program.c_str());
                result["unavailableReason"] = i18n::Text("Program holotapes contain an interface file rather than readable text.");
                break;
            }
            case RE::BGSNote::NOTE_TYPE::kTerminal: {
                result["kind"] = "Terminal";
                auto* terminal = note->GetNoteTerminal();
                result["linked"] = FormSummary(terminal);
                if (!terminal) {
                    result["unavailableReason"] = i18n::Text("The linked terminal could not be resolved.");
                    break;
                }
                std::string content;
                const auto appendText = [&](std::string_view a_label, const RE::BGSLocalizedString& a_text) {
                    const auto text = SafeText(a_text.c_str());
                    if (text.empty()) {
                        return;
                    }
                    if (!content.empty()) {
                        content += "\n\n";
                    }
                    content += a_label;
                    content += "\n";
                    content += text;
                };
                appendText(i18n::Text("Welcome"), terminal->welcomeText);
                appendText(i18n::Text("Header"), terminal->headerTextOverride);
                for (std::uint32_t index = 0; index < terminal->bodyTextItems.size(); ++index) {
                    appendText(i18n::Format("Body {}", index + 1), terminal->bodyTextItems[index].itemText);
                }
                for (std::uint32_t index = 0; index < terminal->menuItems.size(); ++index) {
                    const auto& item = terminal->menuItems[index];
                    auto label = SafeText(item.itemText.c_str());
                    if (label.empty()) {
                        label = i18n::Format("Entry {}", index + 1);
                    }
                    appendText(label, item.responseText);
                }
                result["content"] = content;
                result["contentAvailable"] = !content.empty();
                if (content.empty()) {
                    result["unavailableReason"] = i18n::Text("The linked terminal has no directly readable text.");
                }
                break;
            }
            default:
                result["kind"] = "Unknown";
                result["unavailableReason"] = i18n::Text("This holotape type is not recognized.");
                break;
        }
        return result;
    }

    nlohmann::json DevToolsService::BuildQuestDetails(std::uint32_t a_formID) const
    {
        auto* quest = RE::TESForm::GetFormByID<RE::TESQuest>(a_formID);
        if (!quest) {
            return ActionFailure("requestQuestDetails", i18n::Text("Quest form was not found"));
        }

        const auto running = QuestIsRunning(quest);
        const auto starting = static_cast<bool>(quest->promoteTask);
        nlohmann::json result{
            { "action", "requestQuestDetails" },
            { "success", true },
            { "formID", FormIDString(a_formID) },
            { "currentStage", quest->currentStage },
            { "initialized", quest->alreadyRun },
            { "running", running },
            { "starting", starting },
            { "status", running ? i18n::Text("Running") : starting ? i18n::Text("Starting") : i18n::Text("Stopped") },
            { "stages", nlohmann::json::array() },
            { "aliases", nlohmann::json::array() },
            { "objectives", nlohmann::json::array() },
            { "currentInstanceID", quest->currentInstanceID },
            { "startEventData", quest->startEventData != nullptr },
            { "eventScoped", QuestIsEventScoped(quest) },
            { "eventID", quest->eventID },
            { "eventIDHex", FormIDString(quest->eventID) },
        };
        using Flag = RE::QUEST_STAGE_DATA::Flags;
        for (auto* stage : quest->stages) {
            if (!stage) {
                continue;
            }
            const auto* view = reinterpret_cast<const QuestStageView*>(stage);
            result["stages"].push_back({
                { "index", view->data.index },
                { "current", view->data.index == quest->currentStage },
                { "done", view->data.flags.any(Flag::kDone) },
                { "startup", view->data.flags.any(Flag::kStartUp) },
                { "shutdown", view->data.flags.any(Flag::kShutDown) },
                { "keepInstance", view->data.flags.any(Flag::kKeepInstance) },
            });
        }
        std::sort(result["stages"].begin(), result["stages"].end(),
            [](const auto& a_left, const auto& a_right) {
                return a_left.value("index", 0) < a_right.value("index", 0);
        });
        result["stageCount"] = result["stages"].size();

        std::size_t filledReferenceAliases = 0;
        std::size_t filledLocationAliases = 0;
        std::size_t handleTableFallbacks = 0;
        for (std::uint32_t aliasIndex = 0; aliasIndex < quest->aliases.size(); ++aliasIndex) {
            auto* alias = quest->aliases[aliasIndex];
            if (!alias) {
                continue;
            }
            const auto aliasType = SafeText(alias->QType().c_str());
            const auto isLocationAlias = aliasType == "Loc";
            const auto isDataAlias = alias->flags.any(RE::BGSBaseAlias::FLAGS::kDataAlias);
            auto aliasResult = nlohmann::json{
                { "id", alias->aliasID },
                { "name", SafeText(alias->aliasName.c_str()) },
                { "type", aliasType },
                { "fillType", alias->fillType },
                { "flags", alias->flags.underlying() },
                { "optional", alias->flags.any(RE::BGSBaseAlias::FLAGS::kOptional) },
                { "questObject", alias->IsQuestObject() },
                { "dataAlias", isDataAlias },
                { "filled", false },
                { "value", nullptr },
                { "valueKind", isLocationAlias ? "Location" : "Reference" },
                { "resolutionSource", nullptr },
            };

            if (isLocationAlias) {
                RE::BSAutoReadLock lock(quest->aliasAccessLock);
                const auto location = quest->aliasedLocMap.find(alias->aliasID);
                if (location != quest->aliasedLocMap.end() && location->second) {
                    aliasResult["filled"] = true;
                    aliasResult["value"] = FormSummary(location->second);
                    aliasResult["resolutionSource"] = "Location alias map";
                    ++filledLocationAliases;
                }
            } else if (!isDataAlias) {
                RE::ObjectRefHandle handle{};
                handle = quest->GetAliasedRef(alias->aliasID);
                auto reference = handle.get();
                bool usedHandleTableFallback = false;
                if (!reference) {
                    RE::BSAutoReadLock lock(quest->aliasAccessLock);
                    if (aliasIndex < quest->aliasedHandles.size()) {
                        for (const auto& storedHandle : quest->aliasedHandles[aliasIndex]) {
                            reference = storedHandle.get();
                            if (reference) {
                                usedHandleTableFallback = true;
                                ++handleTableFallbacks;
                                break;
                            }
                        }
                    }
                }
                if (reference) {
                    aliasResult["filled"] = true;
                    aliasResult["value"] = FormSummary(reference.get());
                    aliasResult["resolutionSource"] =
                        usedHandleTableFallback ? "Runtime alias handle table" : "Quest alias accessor";
                    ++filledReferenceAliases;
                }
            }
            result["aliases"].push_back(std::move(aliasResult));
        }
        for (auto* objective : quest->objectives) {
            if (!objective) {
                continue;
            }
            result["objectives"].push_back({
                { "index", objective->index },
                { "text", SafeText(objective->displayText.c_str()) },
                { "initialized", objective->initialized },
                { "state", static_cast<std::int32_t>(objective->state) },
                { "flags", objective->flags },
                { "targetCount", objective->numTargets },
            });
        }
        result["aliasCount"] = result["aliases"].size();
        result["filledReferenceAliasCount"] = filledReferenceAliases;
        result["filledLocationAliasCount"] = filledLocationAliases;
        result["handleTableFallbackCount"] = handleTableFallbacks;
        result["objectiveCount"] = result["objectives"].size();
        result["storyManager"] = BuildStoryManagerDetails(quest);
        REX::INFO("Quest state check: {} ({}) running={} starting={} initialized={} eventScoped={} eventID={} storyNodes={} currentStage={} definedStages={} aliases={}/{} refFilled={} locFilled={} handleFallbacks={} handleSlots={} locationSlots={}",
            EditorID(quest), FormIDString(a_formID), running, starting, quest->alreadyRun,
            QuestIsEventScoped(quest), FormIDString(quest->eventID),
            result["storyManager"].value("nodeCount", std::size_t{ 0 }),
            quest->currentStage, result["stages"].size(),
            filledReferenceAliases + filledLocationAliases, result["aliases"].size(),
            filledReferenceAliases, filledLocationAliases, handleTableFallbacks,
            quest->aliasedHandles.size(), quest->aliasedLocMap.size());
        return result;
    }

    nlohmann::json DevToolsService::BuildEnvironment() const
    {
        nlohmann::json result{
            { "action", "requestEnvironment" },
            { "success", true },
        };
        auto* data = RE::TESDataHandler::GetSingleton();
        if (!data) {
            return ActionFailure("requestEnvironment", i18n::Text("TESDataHandler is not available"));
        }

        auto* sky = RE::Sky::GetSingleton();
        result["weather"] = {
            { "current", sky ? FormSummary(sky->currentWeather) : nlohmann::json(nullptr) },
            { "last", sky ? FormSummary(sky->lastWeather) : nlohmann::json(nullptr) },
            { "default", sky ? FormSummary(sky->defaultWeather) : nlohmann::json(nullptr) },
            { "override", sky ? FormSummary(sky->overrideWeather) : nlohmann::json(nullptr) },
            { "transitionPercent", sky ? sky->currentWeatherPct : 0.0F },
            { "interiorMode", sky && sky->mode == RE::Sky::Mode::kInterior },
        };

        auto* calendar = RE::Calendar::GetSingleton();
        result["time"] = {
            { "year", calendar && calendar->gameYear ? calendar->gameYear->value : 0.0F },
            { "month", calendar && calendar->gameMonth ? calendar->gameMonth->value : 0.0F },
            { "day", calendar && calendar->gameDay ? calendar->gameDay->value : 0.0F },
            { "hour", calendar && calendar->gameHour ? calendar->gameHour->value : 0.0F },
            { "daysPassed", calendar && calendar->gameDaysPassed ? calendar->gameDaysPassed->value : 0.0F },
            { "timeScale", calendar && calendar->timeScale ? calendar->timeScale->value : 0.0F },
        };
        return result;
    }

    nlohmann::json DevToolsService::BuildLocationCatalog() const
    {
        nlohmann::json result{
            { "action", "requestLocations" },
            { "success", true },
        };
        auto* data = RE::TESDataHandler::GetSingleton();
        if (!data) {
            return ActionFailure("requestLocations", i18n::Text("TESDataHandler is not available"));
        }

        auto* player = RE::PlayerCharacter::GetSingleton();
        auto* currentCell = player ? player->GetParentCell() : nullptr;
        auto* currentWorldspace = currentCell && currentCell->IsExterior() ?
                                      currentCell->worldSpace :
                                      nullptr;
        result["current"] = {
            { "cell", FormSummary(currentCell) },
            { "worldspace", FormSummary(currentWorldspace) },
        };
        return result;
    }

    nlohmann::json DevToolsService::BuildCellSnapshot(bool a_scanReferences) const
    {
        nlohmann::json result{
            { "capturedAt", Timestamp() },
            { "scanRequested", a_scanReferences },
            { "candidates", nlohmann::json::array() },
        };
        auto* player = RE::PlayerCharacter::GetSingleton();
        if (!player) {
            result["error"] = i18n::Text("Player is not available");
            return result;
        }

        const auto position = player->GetPosition();
        result["player"] = {
            { "formID", FormIDString(player->GetFormID()) },
            { "x", position.x },
            { "y", position.y },
            { "z", position.z },
        };

        auto* cell = player->GetParentCell();
        if (!cell) {
            result["error"] = i18n::Text("Player has no parent cell");
            return result;
        }

        result["cell"] = FormSummary(cell);
        result["cell"]["interior"] = cell->IsInterior();
        result["cell"]["state"] = CellStateName(cell->cellState);
        result["cell"]["attached"] = cell->IsAttached();
        result["cell"]["hasWater"] = cell->HasWater();
        result["cell"]["referenceCount"] = cell->references.size();
        result["cell"]["navmeshData"] = cell->navMeshes != nullptr;
        result["cell"]["landData"] = cell->cellLand != nullptr;
        result["cell"]["havokWorld"] = cell->GetbhkWorld() != nullptr;
        if (const auto* coordinates = cell->GetCoordinates()) {
            result["cell"]["gridX"] = coordinates->cellX;
            result["cell"]["gridY"] = coordinates->cellY;
        }
        if (cell->worldSpace) {
            result["worldspace"] = FormSummary(cell->worldSpace);
        }
        if (auto* location = cell->GetLocation()) {
            result["location"] = FormSummary(location);
        }

        if (auto* tes = RE::TES::GetSingleton()) {
            result["loading"] = {
                { "loaded", tes->loaded },
                { "totalToLoad", tes->totalToLoad },
                { "currentGridX", tes->currentGridX },
                { "currentGridY", tes->currentGridY },
                { "queuedGridX", tes->currentQueuedX },
                { "queuedGridY", tes->currentQueuedY },
                { "fadeWhenLoading", tes->fadeWhenLoading },
                { "positioningPlayer", static_cast<bool>(player->positioning) },
                { "transportingPlayer", static_cast<bool>(player->transporting) },
            };
        }

        if (!a_scanReferences) {
            return result;
        }

        std::size_t scanned = 0;
        std::size_t loaded3D = 0;
        std::size_t disabled = 0;
        std::size_t modelBackedWithout3D = 0;
        std::size_t missingModels = 0;
        std::size_t modelChecks = 0;
        std::unordered_map<std::string, bool> resourceCache;

        for (const auto& refPointer : cell->references) {
            if (scanned >= kMaxCellReferencesToScan) {
                break;
            }
            ++scanned;
            auto* ref = refPointer.get();
            if (!ref) {
                continue;
            }
            if (ref->IsDisabled()) {
                ++disabled;
                continue;
            }
            if (ref->Get3D()) {
                ++loaded3D;
                continue;
            }

            auto* base = ref->GetObjectReference();
            auto* model = base ? base->As<RE::TESModel>() : nullptr;
            // Raw bytes: ResourceExists looks the path up in the engine's own encoding.
            const std::string modelName = model && model->GetModel() ? model->GetModel() : "";
            if (modelName.empty()) {
                continue;
            }

            ++modelBackedWithout3D;
            const auto path = ResourcePath(modelName, "Meshes");
            bool checked = false;
            bool exists = false;
            if (const auto found = resourceCache.find(path); found != resourceCache.end()) {
                checked = true;
                exists = found->second;
            } else if (modelChecks < kMaxModelResourcesToCheck) {
                checked = true;
                exists = ResourceExists(path);
                resourceCache.emplace(path, exists);
                ++modelChecks;
            }
            if (checked && !exists) {
                ++missingModels;
            }

            if (result["candidates"].size() < kMaxCellCandidates) {
                result["candidates"].push_back({
                    { "reference", FormSummary(ref) },
                    { "base", FormSummary(base) },
                    { "model", Utf8(path) },
                    { "resourceChecked", checked },
                    { "modelExists", checked ? nlohmann::json(exists) : nlohmann::json(nullptr) },
                    { "reason", checked && !exists ? i18n::Text("Missing model resource") : i18n::Text("3D not attached") },
                });
            }
        }

        result["referenceScan"] = {
            { "scanned", scanned },
            { "scanCap", kMaxCellReferencesToScan },
            { "scanCapped", scanned < cell->references.size() },
            { "loaded3D", loaded3D },
            { "disabled", disabled },
            { "modelBackedWithout3D", modelBackedWithout3D },
            { "missingModels", missingModels },
            { "uniqueModelResourcesChecked", modelChecks },
            { "modelCheckCap", kMaxModelResourcesToCheck },
            { "candidateRowsCapped", modelBackedWithout3D > result["candidates"].size() },
        };
        return result;
    }

    nlohmann::json DevToolsService::BuildLoadingEvents() const
    {
        std::scoped_lock lock(eventMutex_);
        return {
            { "events", loadingEvents_ },
            { "count", loadingEvents_.size() },
            { "total", loadingEventCount_ },
        };
    }

    nlohmann::json DevToolsService::LatestSelection() const
    {
        std::scoped_lock lock(selectionMutex_);
        return latestSelection_;
    }

    bool DevToolsService::IsGodMode() const
    {
        auto* player = RE::PlayerCharacter::GetSingleton();
        return player && player->IsGodMode();
    }

    bool DevToolsService::IsPlayerCollisionEnabled() const
    {
        return ids::CollisionEnabled();
    }

    nlohmann::json DevToolsService::SetGodMode(bool a_enabled) const
    {
        auto* player = RE::PlayerCharacter::GetSingleton();
        if (!player) {
            return ActionFailure("setGodMode", i18n::Text("Player is not available"));
        }
        const auto before = player->IsGodMode();
        REX::INFO("God mode request: requested={} before={}", a_enabled, before);
        if (before == a_enabled) {
            return {
                { "action", "setGodMode" },
                { "success", true },
                { "message", a_enabled ? i18n::Text("God mode already enabled") : i18n::Text("God mode already disabled") },
                { "enabled", before },
                { "queued", false },
            };
        }

        {
            std::scoped_lock lock(godModeMutex_);
            if (pendingGodModeChange_) {
                return ActionFailure("setGodMode", i18n::Text("Another god mode change is still being verified"));
            }
            pendingGodModeChange_ = PendingGodModeChange{
                .enabled = a_enabled,
                .startedAt = std::chrono::steady_clock::now(),
            };
        }

        RE::Console::ExecuteCommand("tgm");
        return {
            { "action", "setGodMode" },
            { "success", true },
            { "message", a_enabled ? i18n::Text("Enabling god mode") : i18n::Text("Disabling god mode") },
            { "enabled", a_enabled },
            { "queued", true },
        };
    }

    void DevToolsService::BeginSaveLoad()
    {
        std::scoped_lock lock(godModeMutex_);
        autoGodModeLoad_.BeginLoad();
        // A previous save's verification must not block this save's enable request.
        pendingGodModeChange_.reset();
        std::scoped_lock userLock(userStateMutex_);
        pendingBookmarkTeleport_.reset();
    }

    void DevToolsService::FinishSaveLoad(bool a_success)
    {
        std::scoped_lock lock(godModeMutex_);
        autoGodModeLoad_.FinishLoad(a_success, DevToolsSettings::Get().AutoGodMode());
    }

    void DevToolsService::CancelAutoGodMode()
    {
        std::scoped_lock lock(godModeMutex_);
        autoGodModeLoad_.Cancel();
    }

    void DevToolsService::PollAutoGodMode()
    {
        std::optional<nlohmann::json> result;
        {
            std::scoped_lock lock(godModeMutex_);
            if (!autoGodModeLoad_.Pending()) return;
            auto* player = RE::PlayerCharacter::GetSingleton();
            auto* cell = player ? player->GetParentCell() : nullptr;
            auto* ui = RE::UI::GetSingleton();
            const bool ready = player && cell && cell->IsAttached() && player->Get3D() && ui &&
                !fusionui::fo4::menurefs::IsOpen<RE::LoadingMenu>() && !fusionui::fo4::menurefs::IsOpen<RE::MainMenu>();
            if (autoGodModeLoad_.TakeEnableRequest(DevToolsSettings::Get().AutoGodMode(),
                    ready, ready && player->IsGodMode(), pendingGodModeChange_.has_value())) {
                // Console::ExecuteCommand queues commands; a delayed tgm could toggle
                // again in another save. The native setter synchronously writes true.
                ids::EnableGodMode();
                const bool enabled = player->IsGodMode();
                result = nlohmann::json{{"action", "autoGodMode"}, {"success", enabled}, {"enabled", enabled},
                    {"queued", false}, {"message", enabled ? i18n::Text("Auto God Mode enabled") : i18n::Text("Auto God Mode could not enable god mode")}};
            }
        }
        if (result) {
            REX::INFO("FusionTools Auto God Mode: {}", result->dump());
            UiBridge::Get().PushGodModeCompletion(*result);
        }
    }

    std::optional<nlohmann::json> DevToolsService::PollGodModeChange()
    {
        constexpr auto verificationTimeout = std::chrono::seconds(2);
        auto* player = RE::PlayerCharacter::GetSingleton();
        std::optional<PendingGodModeChange> completed;
        bool enabled = false;
        bool timedOut = false;
        {
            std::scoped_lock lock(godModeMutex_);
            if (!pendingGodModeChange_) {
                return std::nullopt;
            }
            if (!player) {
                pendingGodModeChange_.reset();
                return ActionFailure("setGodMode", i18n::Text("Player became unavailable while verifying god mode"));
            }

            enabled = player->IsGodMode();
            timedOut = std::chrono::steady_clock::now() - pendingGodModeChange_->startedAt >=
                       verificationTimeout;
            if (enabled != pendingGodModeChange_->enabled && !timedOut) {
                return std::nullopt;
            }
            completed = pendingGodModeChange_;
            pendingGodModeChange_.reset();
        }

        const auto success = enabled == completed->enabled;
        REX::INFO("God mode verification: requested={} actual={} success={} timedOut={}",
            completed->enabled, enabled, success, timedOut);
        return nlohmann::json{
            { "action", "setGodMode" },
            { "success", success },
            { "message", success ?
                (enabled ? i18n::Text("God mode enabled") : i18n::Text("God mode disabled")) :
                i18n::Text("God mode did not reach the requested state") },
            { "enabled", enabled },
            { "queued", false },
            { "timedOut", timedOut },
        };
    }

    nlohmann::json DevToolsService::ForceWeather(std::uint32_t a_formID) const
    {
        auto* weather = RE::TESForm::GetFormByID<RE::TESWeather>(a_formID);
        auto* sky = RE::Sky::GetSingleton();
        if (!weather || !sky) {
            return ActionFailure(
                "forceWeather",
                !weather ? i18n::Text("Weather form was not found") : i18n::Text("Sky is not available"));
        }

        sky->ForceWeather(weather, true);
        REX::INFO("Weather forced: {} ({}) category={} override={}",
            EditorID(weather), FormIDString(a_formID), WeatherCategory(weather),
            sky->overrideWeather == weather);
        return {
            { "action", "forceWeather" },
            { "success", true },
            { "message", i18n::Format("Forced weather {}", EditorID(weather)) },
            { "formID", FormIDString(a_formID) },
        };
    }

    nlohmann::json DevToolsService::WarpToReference(std::uint32_t a_formID) const
    {
        auto* form = RE::TESForm::GetFormByID(a_formID);
        auto* ref = form ? form->IsReference() : nullptr;
        if (!ref || ref == RE::PlayerCharacter::GetSingleton()) {
            return ActionFailure("warpToReference", i18n::Text("Reference was not found"));
        }
        auto* base = ref->GetObjectReference();
        RE::Console::ExecuteCommand(std::format("player.moveto {:08X}", a_formID).c_str());
        return {
            { "action", "warpToReference" },
            { "success", true },
            { "message", i18n::Format("Warping to {}", base ? FormName(base) : FormIDString(a_formID)) },
            { "formID", FormIDString(a_formID) },
        };
    }

    nlohmann::json DevToolsService::ReleaseWeatherOverride() const
    {
        auto* sky = RE::Sky::GetSingleton();
        if (!sky) {
            return ActionFailure("releaseWeatherOverride", i18n::Text("Sky is not available"));
        }
        const auto previous = FormSummary(sky->overrideWeather);
        sky->ReleaseWeatherOverride();
        REX::INFO("Weather override released");
        return {
            { "action", "releaseWeatherOverride" },
            { "success", true },
            { "message", previous.is_null() ? i18n::Text("No weather override was active") : i18n::Text("Weather override released") },
        };
    }

    nlohmann::json DevToolsService::SetGameHour(float a_hour) const
    {
        if (!std::isfinite(a_hour) || a_hour < 0.0F || a_hour >= 24.0F) {
            return ActionFailure("setGameHour", i18n::Text("Game hour must be between 0 and less than 24"));
        }
        auto* calendar = RE::Calendar::GetSingleton();
        if (!calendar || !calendar->gameHour) {
            return ActionFailure("setGameHour", i18n::Text("GameHour is not available"));
        }

        const auto previous = calendar->gameHour->value;
        calendar->gameHour->value = a_hour;
        REX::INFO("Game hour changed: {:.3f} -> {:.3f}", previous, a_hour);
        return {
            { "action", "setGameHour" },
            { "success", true },
            { "message", i18n::Format("Game hour set to {:.2f}", a_hour) },
            { "hour", a_hour },
        };
    }

    nlohmann::json DevToolsService::SetPlayerCollision(bool a_enabled) const
    {
        if (!RE::PlayerCharacter::GetSingleton()) {
            return ActionFailure("setPlayerCollision", i18n::Text("Player is not available"));
        }
        const auto before = IsPlayerCollisionEnabled();
        if (before == a_enabled) {
            return {
                { "action", "setPlayerCollision" },
                { "success", true },
                { "message", a_enabled ? i18n::Text("Player collision already enabled") : i18n::Text("Player collision already disabled") },
                { "enabled", before },
            };
        }

        // Not `tcl`: the console queues it, and with a reference selected it toggles that reference instead.
        ids::ToggleCollision();
        const auto after = IsPlayerCollisionEnabled();
        REX::INFO("Player collision toggled: requested={} before={} after={}", a_enabled, before, after);
        return {
            { "action", "setPlayerCollision" },
            { "success", after == a_enabled },
            { "message", after ? i18n::Text("Player collision enabled") : i18n::Text("Player collision disabled") },
            { "enabled", after },
        };
    }

    nlohmann::json DevToolsService::SetTimeScale(float a_timeScale) const
    {
        if (!std::isfinite(a_timeScale) || a_timeScale < 0.0F || a_timeScale > 1000.0F) {
            return ActionFailure("setTimeScale", i18n::Text("Time scale must be between 0 and 1000"));
        }
        auto* calendar = RE::Calendar::GetSingleton();
        if (!calendar || !calendar->timeScale) {
            return ActionFailure("setTimeScale", i18n::Text("TimeScale is not available"));
        }

        const auto previous = calendar->timeScale->value;
        calendar->timeScale->value = a_timeScale;
        REX::INFO("Time scale changed: {:.3f} -> {:.3f}", previous, a_timeScale);
        return {
            { "action", "setTimeScale" },
            { "success", true },
            { "message", a_timeScale == 0.0F ? i18n::Text("Time frozen") : i18n::Format("Time scale set to {:.2f}", a_timeScale) },
            { "timeScale", a_timeScale },
        };
    }

    nlohmann::json DevToolsService::SetPlayerActorValue(
        std::uint32_t a_formID,
        float a_value) const
    {
        if (!std::isfinite(a_value)) {
            return ActionFailure("setActorValue", i18n::Text("Actor value must be a finite number"));
        }
        auto* actorValue = RE::TESForm::GetFormByID<RE::ActorValueInfo>(a_formID);
        auto* player = RE::PlayerCharacter::GetSingleton();
        if (!actorValue || !player) {
            return ActionFailure(
                "setActorValue",
                !actorValue ? i18n::Text("Actor value form was not found") : i18n::Text("Player is not available"));
        }

        const auto previous = player->GetBaseActorValue(*actorValue);
        player->SetActorValue(*actorValue, a_value);
        const auto baseValue = player->GetBaseActorValue(*actorValue);
        const auto currentValue = CurrentActorValue(*player, *actorValue);
        REX::INFO("Player actor value set: {} ({}) base {} -> {} current={}",
            EditorID(actorValue), FormIDString(a_formID), previous, baseValue, currentValue);
        return {
            { "action", "setActorValue" },
            { "success", true },
            { "message", i18n::Format("{} base value set to {}", EditorID(actorValue), baseValue) },
            { "formID", FormIDString(a_formID) },
            { "baseValue", baseValue },
            { "permanentValue", PermanentActorValue(*player, *actorValue) },
            { "currentValue", currentValue },
        };
    }

    nlohmann::json DevToolsService::ForceStartQuest(std::uint32_t a_formID) const
    {
        REX::INFO("Quest Force Start request: formID={}", FormIDString(a_formID));
        auto* quest = RE::TESForm::GetFormByID<RE::TESQuest>(a_formID);
        if (!quest) {
            return ActionFailure("forceStartQuest", i18n::Text("Quest form was not found"));
        }
        const auto wasRunning = QuestIsRunning(quest);
        if (wasRunning) {
            REX::INFO("Quest start skipped: {} ({}) is already running at stage {}",
                EditorID(quest), FormIDString(a_formID), quest->currentStage);
            auto result = QuestState(quest, "forceStartQuest", true, i18n::Text("Quest is already running"));
            result["confirmed"] = true;
            return result;
        }

        if (quest->promoteTask) {
            auto result = QuestState(
                quest,
                "forceStartQuest",
                true,
                i18n::Text("Quest startup is already being promoted by the Story Manager"));
            result["queued"] = true;
            result["confirmed"] = false;
            result["method"] = "Existing Story Manager promotion task";
            return result;
        }

        if (QuestIsEventScoped(quest)) {
            auto result = QuestState(
                quest,
                "forceStartQuest",
                false,
                i18n::Text("Event-scoped quests require a real Story Manager event payload and cannot be safely direct-started"));
            result["queued"] = false;
            result["confirmed"] = false;
            result["method"] = "Unsafe direct start rejected";
            result["eventPayloadAttached"] = quest->startEventData != nullptr;
            REX::WARN(
                "Rejected unsafe event-scoped quest start: {} ({}) eventID={} running={} starting={} payloadAttached={}",
                EditorID(quest), FormIDString(a_formID), FormIDString(quest->eventID),
                QuestIsRunning(quest), static_cast<bool>(quest->promoteTask),
                quest->startEventData != nullptr);
            return result;
        }

        // Only Quest.Start: `startquest` is queued by the console, so it never shows as running here and both would start it.
        auto* gameVM = RE::GameVM::GetSingleton();
        auto vm = gameVM ? gameVM->GetVM() : nullptr;
        if (!vm) {
            return ActionFailure("forceStartQuest", i18n::Text("Papyrus VM is not available"));
        }

        const auto handle = vm->GetObjectHandlePolicy().GetHandleForObject(
            static_cast<std::uint32_t>(RE::ENUM_FORM_ID::kQUST),
            static_cast<const void*>(quest));
        if (handle == vm->GetObjectHandlePolicy().EmptyHandle()) {
            return ActionFailure("forceStartQuest", i18n::Text("Could not create a Papyrus handle for the quest"));
        }

        RE::BSTSmartPointer<RE::BSScript::IStackCallbackFunctor> callback{
            new QuestStartCallback(a_formID)
        };
        const auto queued = vm->DispatchMethodCall(handle, "Quest", "Start", callback);
        REX::INFO("Quest Start dispatch: {} ({}) queued={} stageBefore={}",
            EditorID(quest), FormIDString(a_formID), queued, quest->currentStage);
        if (!queued) {
            return ActionFailure("forceStartQuest", i18n::Text("Papyrus rejected the Quest.Start call"));
        }

        auto result = QuestState(quest, "forceStartQuest", true, i18n::Text("Quest.Start queued; waiting for Papyrus"));
        result["queued"] = true;
        result["confirmed"] = false;
        result["method"] = "Papyrus Quest.Start";
        return result;
    }

    nlohmann::json DevToolsService::SetQuestStage(std::uint32_t a_formID, std::uint16_t a_stage) const
    {
        auto* quest = RE::TESForm::GetFormByID<RE::TESQuest>(a_formID);
        if (!quest) {
            return ActionFailure("setQuestStage", i18n::Text("Quest form was not found"));
        }
        const auto stageBefore = quest->currentStage;
        REX::INFO("Quest stage requested: {} ({}) {} -> {} running={}",
            EditorID(quest), FormIDString(a_formID), stageBefore, a_stage, QuestIsRunning(quest));
        const auto success = quest->SetStage(a_stage);
        REX::INFO("Quest stage result: {} ({}) requested={} success={} currentStage={} running={}",
            EditorID(quest), FormIDString(a_formID), a_stage, success,
            quest->currentStage, QuestIsRunning(quest));
        return QuestState(quest, "setQuestStage", success,
            success ? i18n::Format("Stage {} applied", a_stage) : i18n::Format("Stage {} was rejected", a_stage));
    }

    nlohmann::json DevToolsService::StopQuest(std::uint32_t a_formID, bool a_confirmed) const
    {
        auto* quest = RE::TESForm::GetFormByID<RE::TESQuest>(a_formID);
        if (!quest) {
            return ActionFailure("stopQuest", i18n::Text("Quest form was not found"));
        }
        if (!a_confirmed) {
            return ActionFailure("stopQuest", i18n::Text("Stopping a quest requires confirmation"));
        }
        RE::Console::ExecuteCommand(std::format("stopquest {:08X}", a_formID).c_str());
        auto result = QuestState(quest, "stopQuest", true, i18n::Text("StopQuest command executed"));
        result["confirmed"] = true;
        return result;
    }

    nlohmann::json DevToolsService::ResetQuest(std::uint32_t a_formID, bool a_confirmed) const
    {
        auto* quest = RE::TESForm::GetFormByID<RE::TESQuest>(a_formID);
        if (!quest) {
            return ActionFailure("resetQuest", i18n::Text("Quest form was not found"));
        }
        if (!a_confirmed) {
            return ActionFailure("resetQuest", i18n::Text("Resetting a quest requires confirmation"));
        }
        RE::Console::ExecuteCommand(std::format("resetquest {:08X}", a_formID).c_str());
        auto result = QuestState(quest, "resetQuest", true, i18n::Text("ResetQuest command executed"));
        result["confirmed"] = true;
        return result;
    }

    nlohmann::json DevToolsService::SpawnCreature(std::uint32_t a_formID, std::uint32_t a_count) const
    {
        auto* npc = RE::TESForm::GetFormByID<RE::TESNPC>(a_formID);
        if (!npc) {
            return ActionFailure("spawnCreature", i18n::Text("Actor base form was not found"));
        }
        a_count = std::clamp(a_count, 1u, 20u);
        const auto command = std::format("player.placeatme {:08X} {}", a_formID, a_count);
        RE::Console::ExecuteCommand(command.c_str());
        // Pin the animation probe to the spawn so it needs no console prid.
        AnimEventProbe::WatchBaseForm(a_formID);
        return {
            { "action", "spawnCreature" },
            { "success", true },
            { "message", i18n::Format("Spawned {} x {}", a_count, FormName(npc)) },
            { "formID", FormIDString(a_formID) },
        };
    }

    nlohmann::json DevToolsService::SpawnForm(std::uint32_t a_formID, std::uint32_t a_count) const
    {
        auto* form = RE::TESForm::GetFormByID(a_formID);
        auto* bound = form ? form->As<RE::TESBoundObject>() : nullptr;
        if (!bound) {
            return ActionFailure("spawnForm", i18n::Text("Placeable bound form was not found"));
        }
        if (form->As<RE::TESAmmo>() || form->As<RE::AlchemyItem>() ||
            form->As<RE::TESObjectMISC>() || form->As<RE::TESKey>() ||
            form->As<RE::TESObjectBOOK>()) {
            return ActionFailure("spawnForm", i18n::Text("Inventory items must use Add Item"));
        }

        a_count = std::clamp(a_count, 1u, 20u);
        RE::Console::ExecuteCommand(
            std::format("player.placeatme {:08X} {}", a_formID, a_count).c_str());
        AnimEventProbe::WatchBaseForm(a_formID);
        return {
            { "action", "spawnForm" },
            { "success", true },
            { "message", i18n::Format("Placed {} x {}", a_count, FormName(form)) },
            { "formID", FormIDString(a_formID) },
        };
    }

    // Audio and scene holotapes play through the player like the Pip-Boy's own player; program and
    // terminal holotapes need the Pip-Boy or a terminal screen, so those are added to the inventory instead.
    nlohmann::json DevToolsService::PlayHolotape(std::uint32_t a_formID, bool a_stop) const
    {
        const auto action = a_stop ? "stopHolotape" : "playHolotape";
        auto* note = RE::TESForm::GetFormByID<RE::BGSNote>(a_formID);
        if (!note) {
            return ActionFailure(action, i18n::Text("Holotape was not found"));
        }
        if (note->type != RE::BGSNote::NOTE_TYPE::kVoice && note->type != RE::BGSNote::NOTE_TYPE::kScene) {
            return ActionFailure(action, i18n::Text("Program and terminal holotapes play from the Pip-Boy; add it to your inventory"));
        }
        auto* player = RE::PlayerCharacter::GetSingleton();
        if (!player || !player->parentCell) {
            return ActionFailure(action, i18n::Text("Player is not available"));
        }
        const auto name = FormName(note).empty() ? EditorID(note) : FormName(note);
        if (a_stop) {
            if (!player->IsHolotapePlaying(note)) {
                return ActionFailure(action, i18n::Format("{} is not playing", name));
            }
            player->PauseHolotape(note);
            return { { "action", action }, { "success", true }, { "message", i18n::Format("Stopped {}", name) } };
        }
        player->PlayHolotape(note);
        return { { "action", action }, { "success", true }, { "message", i18n::Format("Playing {}", name) } };
    }

    nlohmann::json DevToolsService::BuildStoryManagerTree() const
    {
        auto* data = RE::TESDataHandler::GetSingleton();
        if (!data) {
            return ActionFailure("requestStoryManager", i18n::Text("TESDataHandler is not available"));
        }
        // Event nodes are the roots in the Creation Kit; the runtime may still give them a parent, so none is required.
        nlohmann::json events = nlohmann::json::array();
        for (auto* node : data->GetFormArray<RE::BGSStoryManagerEventNode>()) {
            if (node) {
                events.push_back(StoryTreeJson(node, 0));
            }
        }
        REX::INFO("Story manager tree: {} event nodes", events.size());
        std::sort(events.begin(), events.end(), [](const nlohmann::json& a_left, const nlohmann::json& a_right) {
            return std::tie(a_left["event"].get_ref<const std::string&>(), a_left["editorID"].get_ref<const std::string&>()) <
                   std::tie(a_right["event"].get_ref<const std::string&>(), a_right["editorID"].get_ref<const std::string&>());
        });
        return { { "action", "requestStoryManager" }, { "success", true }, { "events", std::move(events) } };
    }

    nlohmann::json DevToolsService::StartStoryNodeQuests(std::uint32_t a_formID) const
    {
        auto* node = RE::TESForm::GetFormByID<RE::BGSStoryManagerQuestNode>(a_formID);
        if (!node) {
            return ActionFailure("startStoryNodeQuests", i18n::Text("Story manager quest node was not found"));
        }
        std::size_t started = 0;
        std::size_t total = 0;
        for (auto* quest : node->children) {
            if (!quest) {
                continue;
            }
            ++total;
            if (ForceStartQuest(quest->GetFormID()).value("success", false)) {
                ++started;
            }
        }
        return {
            { "action", "startStoryNodeQuests" },
            { "success", started > 0 },
            { "message", i18n::Format("Started {} of {} quests in {}", started, total, EditorID(node)) },
        };
    }

    // The native side of Keyword.SendStoryEvent, sent from the player's location with the player as Ref1.
    nlohmann::json DevToolsService::SendScriptStoryEvent(const std::string& a_keyword) const
    {
        auto* data = RE::TESDataHandler::GetSingleton();
        auto* manager = RE::BGSStoryEventManager::GetSingleton();
        auto* player = RE::PlayerCharacter::GetSingleton();
        if (!data || !manager || !player || !player->parentCell) {
            return ActionFailure("sendScriptStoryEvent", i18n::Text("The game is not ready"));
        }
        RE::BGSKeyword* keyword = nullptr;
        {
            std::string_view hex = a_keyword;
            if (hex.starts_with("0x") || hex.starts_with("0X")) {
                hex.remove_prefix(2);
            }
            std::uint32_t formID = 0;
            const auto [end, error] = std::from_chars(hex.data(), hex.data() + hex.size(), formID, 16);
            if (!hex.empty() && hex.size() <= 8 && error == std::errc{} && end == hex.data() + hex.size()) {
                keyword = RE::TESForm::GetFormByID<RE::BGSKeyword>(formID);
            }
        }
        if (!keyword) {
            const auto wanted = Lowercase(a_keyword);
            for (auto* candidate : data->GetFormArray<RE::BGSKeyword>()) {
                if (candidate && Lowercase(EditorID(candidate)) == wanted) {
                    keyword = candidate;
                    break;
                }
            }
        }
        if (!keyword) {
            return ActionFailure("sendScriptStoryEvent", i18n::Format("Keyword '{}' was not found", a_keyword));
        }
        const RE::BGSScriptEvent event{ keyword, player->GetCurrentLocation(), player->GetHandle(), {}, 0, 0 };
        manager->AddEvent(event);
        return {
            { "action", "sendScriptStoryEvent" },
            { "success", true },
            { "message", i18n::Format("Sent script event {}", EditorID(keyword)) },
        };
    }

    nlohmann::json DevToolsService::BuildRandomEncounters() const
    {
        auto* data = RE::TESDataHandler::GetSingleton();
        auto* gameVM = RE::GameVM::GetSingleton();
        auto vm = gameVM ? gameVM->GetVM() : nullptr;
        auto* player = RE::PlayerCharacter::GetSingleton();
        if (!data || !vm || !player || !player->parentCell) {
            return ActionFailure("requestRandomEncounters", i18n::Text("The game is not ready"));
        }

        std::unordered_map<const RE::TESQuest*, const RE::BGSStoryManagerQuestNode*> nodeOf;
        for (auto* node : data->GetFormArray<RE::BGSStoryManagerQuestNode>()) {
            if (node) {
                for (auto* quest : node->children) {
                    nodeOf.try_emplace(quest, node);
                }
            }
        }
        nlohmann::json quests = nlohmann::json::array();
        for (auto* quest : data->GetFormArray<RE::TESQuest>()) {
            if (!quest || !HasBoundScript(*vm, quest, "REScript")) {
                continue;
            }
            const auto node = nodeOf.find(quest);
            const auto running = QuestIsRunning(quest);
            quests.push_back(WithLastOverride({
                { "formID", FormIDString(quest->GetFormID()) },
                { "editorID", EditorID(quest) },
                { "name", FormName(quest) },
                { "plugin", PluginName(quest) },
                { "node", node != nodeOf.end() ? EditorID(node->second) : "" },
                { "running", running },
                { "status", running ? i18n::Text("Running") : i18n::Text("Stopped") },
                { "stage", quest->currentStage },
                { "eventScoped", QuestIsEventScoped(quest) },
            }, quest));
        }
        REX::INFO("Random encounters: {} quests with REScript", quests.size());

        // Triggers are temporary references, so only those in attached cells exist to be found. Held, so none is freed
        // once the form map's lock is released.
        std::vector<RE::NiPointer<RE::TESObjectREFR>> loaded;
        {
            const auto& [forms, lock] = RE::TESForm::GetAllForms();
            RE::BSAutoReadLock readLock{ lock };
            if (forms) {
                for (const auto& entry : *forms) {
                    auto* ref = entry.second ? entry.second->IsReference() : nullptr;
                    if (ref && ref->parentCell && ref->parentCell->IsAttached() && !ref->IsDeleted() && ref->GetObjectReference()) {
                        loaded.emplace_back(ref);
                    }
                }
            }
        }
        const auto origin = player->data.location;
        nlohmann::json triggers = nlohmann::json::array();
        for (const auto& ref : loaded) {
            if (!HasBoundScript(*vm, ref.get(), "RETriggerScript")) {
                continue;
            }
            const auto* location = ref->GetCurrentLocation();
            triggers.push_back(WithLastOverride({
                { "formID", FormIDString(ref->GetFormID()) },
                { "type", EditorID(ref->GetObjectReference()) },
                { "location", location ? FormName(location) : "" },
                { "plugin", PluginName(ref.get()) },
                { "distance", static_cast<std::int64_t>(ref->data.location.GetDistance(origin)) },
                { "disabled", ref->IsDisabled() },
            }, ref.get()));
        }
        REX::INFO("Random encounters: {} triggers in loaded cells", triggers.size());
        return {
            { "action", "requestRandomEncounters" },
            { "success", true },
            { "quests", std::move(quests) },
            { "triggers", std::move(triggers) },
        };
    }

    // Runs the trigger's own StartEncounter, so its keyword, location and reset rules all apply.
    nlohmann::json DevToolsService::FireEncounterTrigger(std::uint32_t a_formID) const
    {
        auto* ref = RE::TESForm::GetFormByID<RE::TESObjectREFR>(a_formID);
        auto* gameVM = RE::GameVM::GetSingleton();
        auto vm = gameVM ? gameVM->GetVM() : nullptr;
        if (!ref || !vm) {
            return ActionFailure("fireEncounterTrigger", i18n::Text("Trigger was not found"));
        }
        auto& policy = vm->GetObjectHandlePolicy();
        const auto handle = policy.GetHandleForObject(static_cast<std::uint32_t>(ref->GetFormType()), ref);
        RE::BSTSmartPointer<RE::BSScript::IStackCallbackFunctor> callback;
        if (handle == policy.EmptyHandle() || !vm->DispatchMethodCall(handle, "RETriggerScript", "StartEncounter", callback)) {
            return ActionFailure("fireEncounterTrigger", i18n::Text("Papyrus rejected the StartEncounter call"));
        }
        return {
            { "action", "fireEncounterTrigger" },
            { "success", true },
            { "message", i18n::Format("{} asked to start an encounter; the Papyrus log says if none could start",
                  EditorID(ref->GetObjectReference())) },
        };
    }

    // The engine rolls the list at the player's level, as the console does for a leveled base form.
    nlohmann::json DevToolsService::SpawnLeveled(std::uint32_t a_formID, std::uint32_t a_count) const
    {
        auto* form = RE::TESForm::GetFormByID(a_formID);
        const bool npcs = form && form->As<RE::TESLevCharacter>();
        if (!npcs && !(form && form->As<RE::TESLevItem>())) {
            return ActionFailure("spawnLeveled", i18n::Text("Leveled list was not found"));
        }
        a_count = std::clamp(a_count, 1u, npcs ? 20u : 100u);
        RE::Console::ExecuteCommand(
            std::format("player.{} {:08X} {}", npcs ? "placeatme" : "additem", a_formID, a_count).c_str());
        return {
            { "action", "spawnLeveled" },
            { "success", true },
            { "message", npcs ? i18n::Format("Spawned {} x {}", a_count, EditorID(form)) : i18n::Format("Added {} x {}", a_count, EditorID(form)) },
            { "formID", FormIDString(a_formID) },
        };
    }

    nlohmann::json DevToolsService::AddItemToInventory(std::uint32_t a_formID, std::uint32_t a_count, std::uint32_t a_ammoCount) const
    {
        auto* form = RE::TESForm::GetFormByID(a_formID);
        auto* item = form ? form->As<RE::TESBoundObject>() : nullptr;
        const auto supported = form &&
            (form->As<RE::TESObjectWEAP>() || form->As<RE::TESObjectARMO>() ||
             form->As<RE::TESAmmo>() || form->As<RE::AlchemyItem>() ||
             form->As<RE::TESObjectMISC>() || form->As<RE::TESKey>() ||
             form->As<RE::TESObjectBOOK>() || form->As<RE::BGSNote>());
        if (!item || !supported) {
            return ActionFailure("addItem", i18n::Text("Supported inventory item form was not found"));
        }
        auto* player = RE::PlayerCharacter::GetSingleton();
        if (!player) {
            return ActionFailure("addItem", i18n::Text("Player is not available"));
        }

        a_count = std::clamp(a_count, 1u, 10000u);
        player->AddObjectToContainer(item, {}, static_cast<std::int32_t>(a_count), nullptr,
            RE::ITEM_REMOVE_REASON::kNone);
        nlohmann::json result{
            { "action", "addItem" },
            { "success", true },
            { "message", i18n::Format("Added {} x {} to inventory", a_count, FormName(form)) },
            { "formID", FormIDString(a_formID) },
        };
        AddWeaponAmmo(player, item, a_ammoCount, result);
        return result;
    }

    nlohmann::json DevToolsService::EquipOnPlayer(std::uint32_t a_formID, std::uint32_t a_ammoCount) const
    {
        auto* player = RE::PlayerCharacter::GetSingleton();
        if (!player) return ActionFailure("equipItem", i18n::Text("Player is not available"));
        auto* form = RE::TESForm::GetFormByID(a_formID);
        return EquipBaseItem(player, form ? form->As<RE::TESBoundObject>() : nullptr, a_ammoCount, "equipItem");
    }

    // The console route runs the engine's Actor::AddSpell/RemoveSpell (runtime addedSpells, abilities applied),
    // which the Pip-Boy MAGIC tab lists; CommonLibF4 has no Actor wrapper for either.
    nlohmann::json DevToolsService::ChangeSpell(std::uint32_t a_actorID, std::uint32_t a_spellID, bool a_add) const
    {
        const auto action = a_add ? "addSpell" : "removeSpell";
        auto* spell = RE::TESForm::GetFormByID<RE::SpellItem>(a_spellID);
        auto* actor = RE::TESForm::GetFormByID<RE::Actor>(a_actorID);
        if (!spell || !actor) {
            return ActionFailure(action, !spell ? i18n::Text("Spell form was not found") : i18n::Text("Actor reference was not found"));
        }
        RE::Console::ExecuteCommand(
            std::format("{:08X}.{} {:08X}", a_actorID, a_add ? "addspell" : "removespell", a_spellID).c_str());
        return {
            { "action", action },
            { "success", true },
            { "message", a_add ? i18n::Format("Added {} to {}", FormName(spell), FormName(actor)) : i18n::Format("Removed {} from {}", FormName(spell), FormName(actor)) },
            { "formID", FormIDString(a_spellID) },
        };
    }

    nlohmann::json DevToolsService::TeleportToInteriorCell(std::uint32_t a_formID) const
    {
        auto* cell = RE::TESForm::GetFormByID<RE::TESObjectCELL>(a_formID);
        if (!cell || !cell->IsInterior()) {
            return ActionFailure(
                "teleportInteriorCell",
                !cell ? i18n::Text("Cell form was not found") : i18n::Text("Selected cell is not an interior"));
        }
        const auto editorID = EditorID(cell);
        if (editorID.empty()) {
            return ActionFailure("teleportInteriorCell", i18n::Text("Interior cell has no EditorID for COC"));
        }

        const auto command = std::format("coc {}", editorID);
        REX::INFO("Interior teleport requested: {} ({}) command=\"{}\"",
            editorID, FormIDString(a_formID), command);
        RE::Console::ExecuteCommand(command.c_str());
        return {
            { "action", "teleportInteriorCell" },
            { "success", true },
            { "message", i18n::Format("Teleporting to {}", editorID) },
            { "formID", FormIDString(a_formID) },
        };
    }

    nlohmann::json DevToolsService::TeleportToExteriorCell(std::uint32_t a_formID) const
    {
        auto* cell = RE::TESForm::GetFormByID<RE::TESObjectCELL>(a_formID);
        if (!cell || cell->IsInterior()) {
            return ActionFailure(
                "teleportExteriorCell",
                !cell ? i18n::Text("Cell form was not found") : i18n::Text("Selected cell is not an exterior"));
        }
        auto* worldspace = cell->worldSpace;
        auto* coordinates = cell->GetCoordinates();
        if (!worldspace || !coordinates) {
            return ActionFailure("teleportExteriorCell", i18n::Text("Exterior cell has no worldspace coordinates"));
        }

        const auto command = std::format(
            "cow {} {} {}",
            FormIDString(worldspace->GetFormID()),
            coordinates->cellX,
            coordinates->cellY);
        REX::INFO("Exterior teleport requested: cell={} ({}) world={} ({}) grid={},{} command=\"{}\"",
            EditorID(cell), FormIDString(a_formID), EditorID(worldspace),
            FormIDString(worldspace->GetFormID()), coordinates->cellX, coordinates->cellY, command);
        RE::Console::ExecuteCommand(command.c_str());
        return {
            { "action", "teleportExteriorCell" },
            { "success", true },
            { "message", i18n::Format("Teleporting to {}, {}", coordinates->cellX, coordinates->cellY) },
            { "formID", FormIDString(a_formID) },
        };
    }

    nlohmann::json DevToolsService::TeleportToExteriorCoordinates(
        std::uint32_t a_worldspaceFormID,
        std::int32_t a_gridX,
        std::int32_t a_gridY) const
    {
        auto* worldspace = RE::TESForm::GetFormByID<RE::TESWorldSpace>(a_worldspaceFormID);
        if (!worldspace) {
            return ActionFailure("teleportExteriorCell", i18n::Text("Worldspace form was not found"));
        }
        const auto command = std::format(
            "cow {} {} {}",
            FormIDString(a_worldspaceFormID),
            a_gridX,
            a_gridY);
        REX::INFO("Exterior coordinate teleport requested: world={} ({}) grid={},{} command=\"{}\"",
            EditorID(worldspace), FormIDString(a_worldspaceFormID), a_gridX, a_gridY, command);
        RE::Console::ExecuteCommand(command.c_str());
        return {
            { "action", "teleportExteriorCell" },
            { "success", true },
            { "message", i18n::Format("Teleporting to {}, {}", a_gridX, a_gridY) },
            { "worldspaceFormID", FormIDString(a_worldspaceFormID) },
            { "gridX", a_gridX },
            { "gridY", a_gridY },
        };
    }

    nlohmann::json DevToolsService::TeleportToWorldspace(std::uint32_t a_formID) const
    {
        auto* worldspace = RE::TESForm::GetFormByID<RE::TESWorldSpace>(a_formID);
        if (!worldspace) {
            return ActionFailure("teleportWorldspace", i18n::Text("Worldspace form was not found"));
        }

        const auto command = std::format(
            "cow {} {} {}",
            FormIDString(a_formID),
            worldspace->fixedCenter.x,
            worldspace->fixedCenter.y);
        REX::INFO("Worldspace teleport requested: {} ({}) center={},{} command=\"{}\"",
            EditorID(worldspace), FormIDString(a_formID), worldspace->fixedCenter.x,
            worldspace->fixedCenter.y, command);
        RE::Console::ExecuteCommand(command.c_str());
        return {
            { "action", "teleportWorldspace" },
            { "success", true },
            { "message", i18n::Format("Teleporting to {}", EditorID(worldspace)) },
            { "formID", FormIDString(a_formID) },
        };
    }

    void DevToolsService::DumpCurrentCell() const
    {
        const auto snapshot = BuildCellSnapshot(true);
        REX::INFO("FusionTools current cell dump:\n{}", snapshot.dump(2, ' ', false, nlohmann::json::error_handler_t::replace));
    }

    nlohmann::json DevToolsService::BuildPlayerInspector() const
    {
        auto result = BuildReferenceDetails(RE::PlayerCharacter::GetSingleton());
        result["action"] = "requestPlayerInspector";
        return result;
    }

    nlohmann::json DevToolsService::BuildActorInspector(std::uint32_t a_formID) const
    {
        auto* form = RE::TESForm::GetFormByID(a_formID);
        auto* actor = form ? form->As<RE::Actor>() : nullptr;
        return BuildReferenceDetails(actor);
    }

    nlohmann::json DevToolsService::BuildConsoleTarget() const
    {
        const auto target = CurrentConsoleReference();
        return {
            { "success", target != nullptr }, { "reference", FormSummary(target.get()) },
            { "isNpc", target && target.get() != RE::PlayerCharacter::GetSingleton() && target->As<RE::Actor>() != nullptr },
        };
    }

    nlohmann::json DevToolsService::BuildConsoleInspector(std::uint32_t a_formID) const
    {
        const auto target = a_formID ? RE::NiPointer<RE::TESObjectREFR>{RE::TESForm::GetFormByID<RE::TESObjectREFR>(a_formID)} : CurrentConsoleReference();
        auto result = target ? BuildReferenceDetails(target.get()) :
            ActionFailure("requestConsoleInspector", a_formID ? i18n::Text("The selected reference is no longer available") : i18n::Text("Nothing is currently selected in the console"));
        result["action"] = "requestConsoleInspector";
        return result;
    }

    nlohmann::json DevToolsService::ApplyConsoleAction(std::uint32_t a_targetID,
        std::uint32_t a_itemID, const nlohmann::json& a_request) const
    {
        constexpr auto action = "consoleSelectionAction";
        const auto target = CurrentConsoleReference();
        if (!target || target->GetFormID() != a_targetID) {
            return ActionFailure(action, i18n::Text("Console selection changed or was cleared. Refresh before trying again."));
        }
        const auto operation = a_request.value("operation", "");
        if (operation == "command") {
            const auto command = TargetedConsoleCommand(a_targetID, a_request.value("command", ""));
            if (!command) return ActionFailure(action, i18n::Text("Enter one reference command without a target prefix, newlines or semicolons"));
            RE::Console::ExecuteCommand(command->c_str());
            return {{"action", action}, {"success", true}, {"message", i18n::Format("Submitted {}", *command)}};
        }
        if (operation == "move") {
            const auto& position = a_request.value("position", nlohmann::json::array());
            if (!position.is_array() || position.size() != 3 ||
                !std::ranges::all_of(position, [](const auto& value) {
                    return value.is_number() && std::isfinite(value.template get<float>());
                })) return ActionFailure(action, i18n::Text("X, Y and Z must be finite numbers"));
            constexpr std::array axes{"x", "y", "z"};
            for (std::size_t i = 0; i < axes.size(); ++i)
                RE::Console::ExecuteCommand(std::format("{:08X}.setpos {} {:.6f}", a_targetID, axes[i], position[i].get<float>()).c_str());
            return {{"action", action}, {"success", true}, {"message", i18n::Format("Submitted X/Y/Z move for {}", FormIDString(a_targetID))}};
        }

        auto* actor = target->As<RE::Actor>();
        if (!actor || actor == RE::PlayerCharacter::GetSingleton()) {
            return ActionFailure(action, i18n::Text("Select an NPC in the console to modify its inventory"));
        }
        auto* form = RE::TESForm::GetFormByID(a_itemID);
        auto* item = form ? form->As<RE::TESBoundObject>() : nullptr;
        const bool supported = item && (form->As<RE::TESObjectWEAP>() || form->As<RE::TESObjectARMO>() ||
            form->As<RE::TESAmmo>() || form->As<RE::AlchemyItem>() || form->As<RE::TESObjectMISC>() ||
            form->As<RE::TESKey>() || form->As<RE::TESObjectBOOK>() || form->As<RE::BGSNote>());
        if (!supported) return ActionFailure(action, i18n::Text("That FormID is not a supported inventory item"));
        const auto count = a_request.value("count", 1);
        if (count < 1 || count > 10000) return ActionFailure(action, i18n::Text("Quantity must be between 1 and 10000"));
        if (operation == "addItem") {
            actor->AddObjectToContainer(item, {}, count, nullptr, RE::ITEM_REMOVE_REASON::kNone);
            nlohmann::json result{{"action", action}, {"success", true},
                {"message", i18n::Format("Added {} x {} to {} ({})", count, FormName(item), FormName(actor), FormIDString(a_targetID))}};
            AddWeaponAmmo(actor, item, a_request.value("ammoCount", 0u), result);
            return result;
        }
        if (operation == "addAndEquip") return EquipBaseItem(actor, item, a_request.value("ammoCount", 0u), action);
        if (operation != "equipItem" && operation != "removeItem") return ActionFailure(action, i18n::Text("Unknown inventory action"));
        if (!actor->inventoryList) return ActionFailure(action, i18n::Text("Detailed inventory actions are unavailable for this actor/runtime"));

        const auto stackIndex = a_request.value("stackIndex", std::numeric_limits<std::uint32_t>::max());
        RE::BSTSmartPointer<RE::BGSInventoryItem::Stack> selectedStack;
        RE::BSTSmartPointer<RE::TBO_InstanceData> instanceData;
        {
            RE::BSAutoReadLock lock(actor->inventoryList->rwLock);
            for (auto& entry : actor->inventoryList->data) {
                if (entry.object != item) continue;
                std::uint32_t index = 0;
                for (auto* stack = entry.stackData.get(); stack; stack = stack->nextStack.get(), ++index) {
                    if (index != stackIndex) continue;
                    if (std::format("{:X}", reinterpret_cast<std::uintptr_t>(stack)) != a_request.value("stackToken", "")) break;
                    selectedStack.reset(stack);
                    if (operation == "equipItem") instanceData.reset(entry.GetInstanceData(index));
                    break;
                }
                break;
            }
        }
        if (!selectedStack || !selectedStack->GetCount()) return ActionFailure(action, i18n::Text("That inventory stack changed. Refresh and select it again."));
        // Inventory mutations take their own write lock; the read lock above must be released first.
        if (operation == "equipItem") {
            if (!(form->As<RE::TESObjectWEAP>() || form->As<RE::TESObjectARMO>() || form->As<RE::TESAmmo>()))
                return ActionFailure(action, i18n::Text("Only weapons, armor/clothing and ammo can be equipped here"));
            auto* manager = RE::ActorEquipManager::GetSingleton();
            const RE::BGSObjectInstance instance(item, instanceData.get());
            if (!manager || !manager->EquipObject(actor, instance, stackIndex, 1, nullptr, false, true, false, true, false))
                return ActionFailure(action, i18n::Text("The engine could not equip this item on the selected actor"));
            return {{"action", action}, {"success", true}, {"message", i18n::Format("Equipped {} on {}", FormName(item), FormName(actor))}};
        }
        const auto removed = std::min(static_cast<std::uint32_t>(count), selectedStack->GetCount());
        RE::TESObjectREFR::RemoveItemData removal(item, static_cast<std::int32_t>(removed));
        removal.stackData.push_back(stackIndex);
        actor->RemoveItem(removal);
        return {{"action", action}, {"success", true},
            {"message", i18n::Format("Removed {} x {} from {}", removed, FormName(item), FormName(actor))}};
    }

    nlohmann::json DevToolsService::BuildReferenceDetails(RE::TESObjectREFR* a_reference) const
    {
        constexpr auto action = "requestPlayerInspector";
        auto* actor = a_reference ? a_reference->As<RE::Actor>() : nullptr;
        auto* data = RE::TESDataHandler::GetSingleton();
        if (!a_reference || !a_reference->parentCell || !data) {
            return ActionFailure(action, i18n::Text("The reference is not loaded in a cell"));
        }

        nlohmann::json result{
            { "action", action }, { "success", true }, { "capturedAt", Timestamp() },
            { "reference", FormSummary(a_reference) }, { "base", FormSummary(a_reference->GetObjectReference()) },
            { "race", FormSummary(actor ? actor->race : nullptr) }, { "level", actor ? actor->GetLevel() : 0 },
            { "isActor", actor != nullptr }, { "cell", FormSummary(a_reference->GetParentCell()) },
            { "inventory", nlohmann::json::array() }, { "spells", nlohmann::json::array() },
            { "equippedItems", nlohmann::json::array() }, { "equippedWeapons", nlohmann::json::array() },
            { "activeEffects", nlohmann::json::array() }, { "actorValues", nlohmann::json::array() },
            { "inventoryAvailable", a_reference->inventoryList != nullptr },
        };
        const auto position = a_reference->GetPosition();
        result["position"] = {position.x, position.y, position.z};

        if (a_reference->inventoryList) {
            RE::BSAutoReadLock lock(a_reference->inventoryList->rwLock);
            for (auto& item : a_reference->inventoryList->data) {
                if (!item.object) continue;
                std::uint32_t stackIndex = 0;
                for (auto* stack = item.stackData.get(); stack; stack = stack->nextStack.get(), ++stackIndex) {
                    if (stack->GetCount() == 0) continue;
                    auto row = FormSummary(item.object);
                    row["key"] = std::format("{}:{}", FormIDString(item.object->GetFormID()), stackIndex);
                    row["stackIndex"] = stackIndex;
                    row["stackToken"] = std::format("{:X}", reinterpret_cast<std::uintptr_t>(stack));
                    auto displayName = SafeText(item.GetDisplayFullName(stack->extra.get()));
                    // shortcut: converted weapons' instance names can come back as "<missing value>"; show the base name until the source is fixed.
                    if (displayName.empty() || displayName.starts_with('<')) displayName = FormName(item.object);
                    row["displayName"] = std::move(displayName);
                    row["count"] = stack->GetCount();
                    row["equipped"] = stack->IsEquipped();
                    row["slots"] = nlohmann::json::array();
                    if (auto* armor = item.object->As<RE::TESObjectARMO>()) {
                        const auto mask = armor->bipedModelData.bipedObjectSlots;
                        for (unsigned bit = 0; bit < 32; ++bit)
                            if (mask & (1u << bit)) row["slots"].push_back(30 + bit);
                    }
                    row["attachments"] = nlohmann::json::array();
                    auto* instance = stack->extra ? stack->extra->GetByType<RE::BGSObjectInstanceExtra>() : nullptr;
                    if (instance && instance->values) {
                        for (const auto& attachment : instance->GetIndexData()) {
                            auto* form = RE::TESForm::GetFormByID(attachment.objectID);
                            auto mod = form ? FormSummary(form) : nlohmann::json::object();
                            mod["formID"] = FormIDString(attachment.objectID);
                            mod["resolved"] = form != nullptr;
                            mod["attachIndex"] = attachment.index;
                            mod["rank"] = attachment.rank;
                            mod["disabled"] = attachment.disabled != 0;
                            row["attachments"].push_back(std::move(mod));
                        }
                    }
                    if (stack->IsEquipped()) {
                        result["equippedItems"].push_back(row);
                        if (item.object->As<RE::TESObjectWEAP>()) result["equippedWeapons"].push_back(row);
                    }
                    result["inventory"].push_back(std::move(row));
                }
            }
        }

        if (!actor) return result;

        auto* npc = actor->GetNPC();
        auto* package = actor->currentProcess ? actor->currentProcess->currentPackage.package : nullptr;
        nlohmann::json actorInfo{
            { "sex", npc && npc->IsFemale() ? "Female" : "Male" }, { "class", FormSummary(npc ? npc->cl : nullptr) },
            { "essential", npc && npc->IsEssential() }, { "protected", npc && npc->IsProtected() },
            { "dead", actor->IsDead(false) }, { "inCombat", actor->IsInCombat() },
            { "package", FormSummary(package) }, { "factions", nlohmann::json::array() },
        };
        // shortcut: base-record factions only; runtime additions (ExtraFactionChanges) are not read.
        if (npc) {
            for (const auto& entry : npc->factions) {
                if (!entry.faction) continue;
                auto row = FormSummary(entry.faction);
                row["rank"] = entry.rank;
                actorInfo["factions"].push_back(std::move(row));
            }
        }
        result["actor"] = std::move(actorInfo);

        std::unordered_map<std::uint32_t, std::size_t> spellRows;
        const auto addSpell = [&](RE::TESForm* form, const char* origin) {
            if (!form) return;
            const auto [entry, inserted] = spellRows.try_emplace(form->GetFormID(), result["spells"].size());
            if (inserted) {
                auto row = FormSummary(form);
                row["origins"] = nlohmann::json::array();
                row["effects"] = nlohmann::json::array();
                if (auto* spell = form->As<RE::SpellItem>()) {
                    row["spellType"] = spell->data.spellType.underlying();
                    row["castingType"] = spell->data.castingType.underlying();
                    row["delivery"] = spell->data.delivery.underlying();
                    for (const auto* effect : spell->listOfEffects) {
                        if (!effect) continue;
                        auto detail = effect->effectSetting ? FormSummary(effect->effectSetting) : nlohmann::json::object();
                        detail["magnitude"] = effect->data.magnitude;
                        detail["duration"] = effect->data.duration;
                        detail["area"] = effect->data.area;
                        row["effects"].push_back(std::move(detail));
                    }
                }
                result["spells"].push_back(std::move(row));
            }
            auto& origins = result["spells"][entry->second]["origins"];
            if (std::ranges::find(origins, origin) == origins.end()) origins.push_back(origin);
        };
        const auto addSpellList = [&](const RE::TESSpellList::SpellData* list, const char* origin) {
            if (!list) return;
            for (std::uint32_t i = 0; list->spells && i < list->numSpells; ++i) addSpell(list->spells[i], origin);
            for (std::uint32_t i = 0; list->levSpells && i < list->numLevSpells; ++i) addSpell(list->levSpells[i], origin);
        };
        if (auto* base = actor->GetNPC()) addSpellList(base->spellData, "Base actor");
        if (actor->race) addSpellList(actor->race->spellData, "Race");
        for (auto* spell : actor->addedSpells) addSpell(spell, "Added at runtime");

        if (auto* effects = actor->GetActiveEffectList()) {
            for (const auto& pointer : effects->data) {
                const auto* effect = pointer.get();
                if (!effect) continue;
                auto* setting = effect->effect ? effect->effect->effectSetting : nullptr;
                auto row = setting ? FormSummary(setting) : nlohmann::json::object();
                row["key"] = std::format("{}:{}", effect->uniqueID, result["activeEffects"].size());
                row["spell"] = FormSummary(effect->spell);
                row["source"] = FormSummary(effect->source);
                row["caster"] = FormSummary(effect->caster.get().get());
                row["magnitude"] = effect->magnitude;
                row["duration"] = effect->duration;
                row["elapsed"] = effect->elapsedSeconds;
                row["flags"] = FormIDString(effect->flags.underlying());
                using Flag = RE::ActiveEffect::Flags;
                row["state"] = effect->flags.any(Flag::kDispelled) ? "Dispelled" :
                    effect->flags.any(Flag::kWornOff) ? "Worn off" :
                    effect->flags.any(Flag::kInactive) ? "Inactive" : "Active";
                result["activeEffects"].push_back(std::move(row));
            }
        }

        for (auto* value : data->GetFormArray<RE::ActorValueInfo>()) {
            if (!value) continue;
            auto row = FormSummary(value);
            row["valueType"] = ActorValueTypeName(fusionframework::actorvalues::Type(*value).get());
            row["baseValue"] = actor->GetBaseActorValue(*value);
            row["permanentValue"] = PermanentActorValue(*actor, *value);
            row["currentValue"] = CurrentActorValue(*actor, *value);
            result["actorValues"].push_back(std::move(row));
        }
        return result;
    }

    nlohmann::json DevToolsService::DumpEquippedWeapon() const
    {
        constexpr auto action = "dumpEquippedWeapon";
        auto* player = RE::PlayerCharacter::GetSingleton();
        if (!player) {
            return ActionFailure(action, i18n::Text("Player is not available"));
        }
        if (!player->inventoryList) {
            return ActionFailure(action, i18n::Text("Player inventory is not available"));
        }

        nlohmann::json dump{
            { "capturedAt", Timestamp() },
            { "player", FormSummary(player) },
            { "weapon", nullptr },
            { "displayName", "" },
            { "stackCount", 0 },
            { "attachments", nlohmann::json::array() },
        };

        RE::BSAutoReadLock inventoryLock(player->inventoryList->rwLock);
        for (auto& item : player->inventoryList->data) {
            auto* weapon = item.object ? item.object->As<RE::TESObjectWEAP>() : nullptr;
            if (!weapon) {
                continue;
            }

            for (auto* stack = item.stackData.get(); stack; stack = stack->nextStack.get()) {
                if (!stack->IsEquipped()) {
                    continue;
                }

                dump["weapon"] = FormSummary(weapon);
                dump["displayName"] = SafeText(item.GetDisplayFullName(stack->extra.get()));
                dump["stackCount"] = stack->GetCount();

                auto* objectInstance = stack->extra ?
                    stack->extra->GetByType<RE::BGSObjectInstanceExtra>() : nullptr;
                if (objectInstance && objectInstance->values) {
                    for (const auto& attachment : objectInstance->GetIndexData()) {
                        auto* form = RE::TESForm::GetFormByID(attachment.objectID);
                        dump["attachments"].push_back({
                            { "rawObjectID", attachment.objectID },
                            { "formID", FormIDString(attachment.objectID) },
                            { "attachIndex", attachment.index },
                            { "rank", attachment.rank },
                            { "disabled", attachment.disabled != 0 },
                            { "record", FormSummary(form) },
                        });
                    }
                }

                const auto attachmentCount = dump["attachments"].size();
                REX::INFO("FusionTools equipped weapon dump:\n{}", dump.dump(2, ' ', false, nlohmann::json::error_handler_t::replace));
                return {
                    { "action", action },
                    { "success", true },
                    { "message", attachmentCount == 1 ?
                          i18n::Format("Equipped weapon and {} attachment written to FusionTools.log", attachmentCount) :
                          i18n::Format("Equipped weapon and {} attachments written to FusionTools.log", attachmentCount) },
                    { "attachmentCount", attachmentCount },
                };
            }
        }

        return ActionFailure(action, i18n::Text("No equipped weapon was found"));
    }

    nlohmann::json DevToolsService::InspectReference(RE::TESObjectREFR* a_ref, RE::NiAVObject* a_geometry) const
    {
        nlohmann::json result{
            { "capturedAt", Timestamp() },
            { "reference", FormSummary(a_ref) },
            { "base", FormSummary(a_ref ? a_ref->GetObjectReference() : nullptr) },
            { "missingTextures", nlohmann::json::array() },
        };
        if (!a_ref && !a_geometry) {
            result["error"] = i18n::Text("No console reference is selected");
            return result;
        }

        const auto position = a_ref ? a_ref->GetPosition() : a_geometry->world.translate;
        result["position"] = { { "x", position.x }, { "y", position.y }, { "z", position.z } };
        if (a_ref) result["disabled"] = a_ref->IsDisabled();
        result["cell"] = FormSummary(a_ref ? a_ref->GetParentCell() : nullptr);

        auto* root = a_geometry ? a_geometry : a_ref->Get3D();
        if (a_geometry) {
            result["geometry"] = {
                { "name", SafeText(root->name.c_str()) },
                { "type", root->GetRTTI() ? SafeText(root->GetRTTI()->GetName()) : "" },
                { "ancestors", nlohmann::json::array() },
                { "textures", nlohmann::json::array() },
                { "nodes", nlohmann::json::array() },
            };
            auto* player = RE::PlayerCharacter::GetSingleton();
            result["playerCell"] = FormSummary(player ? player->GetParentCell() : nullptr);
            if (!a_ref) result["note"] = i18n::Text("Geometry hit without a resolved reference. Original source FormID is unavailable; playerCell is context only.");
            for (auto* parent = root->parent; parent && result["geometry"]["ancestors"].size() < 16; parent = parent->parent) {
                result["geometry"]["ancestors"].push_back(SafeText(parent->name.c_str()));
            }
        }
        std::size_t objects = 0;
        std::size_t geometries = 0;
        std::size_t collisions = 0;
        auto collisionDetails = nlohmann::json::array();
        std::unordered_set<std::string> checkedTextures;
        const auto f4fsModule = GetModuleHandleW(L"F4FS.dll");
        const auto queryF4FSV2 = f4fsModule ? reinterpret_cast<f4fs::materialinfo::QueryV2Fn>(
            GetProcAddress(f4fsModule, "F4FS_QueryMaterialInfoV2")) : nullptr;
        const auto queryF4FS = f4fsModule && !queryF4FSV2 ? reinterpret_cast<f4fs::materialinfo::QueryFn>(
            GetProcAddress(f4fsModule, "F4FS_QueryMaterialInfoV1")) : nullptr;
        if (f4fsModule) {
            result["f4fs"] = {{"materialInfoAvailable", queryF4FSV2 || queryF4FS},
                {"materialInfoVersion", queryF4FSV2 ? 2 : queryF4FS ? 1 : 0},
                {"materials", nlohmann::json::array()}, {"unmatched", nlohmann::json::array()}};
        }

        if (root) {
            RE::BSVisit::TraverseScenegraphObjects(root, [&](RE::NiAVObject* a_object) {
                ++objects;
                if (a_geometry && result["geometry"]["nodes"].size() < 128) {
                    result["geometry"]["nodes"].push_back({
                        { "name", SafeText(a_object->name.c_str()) },
                        { "type", a_object->GetRTTI() ? SafeText(a_object->GetRTTI()->GetName()) : "" },
                    });
                }
                return RE::BSVisitControl::kContinue;
            });
            RE::BSVisit::TraverseScenegraphCollision(root, [&](RE::bhkNPCollisionObject* a_collision) {
                ++collisions;
                if (collisionDetails.size() < kMaxCollisionObjectsToReport) {
                    collisionDetails.push_back(CollisionObjectJson(a_collision));
                }
                return RE::BSVisitControl::kContinue;
            });
            RE::BSVisit::TraverseScenegraphGeometries(root, [&](RE::BSGeometry* a_part) {
                ++geometries;
                if (!a_part) {
                    return RE::BSVisitControl::kContinue;
                }
                for (const auto& property : a_part->properties) {
                    auto* shader = netimmerse_cast<RE::BSShaderProperty*>(property.get());
                    if (!shader || !shader->material ||
                        shader->material->GetType() != RE::BSShaderMaterial::Type::kLighting) {
                        continue;
                    }
                    auto* lighting = static_cast<RE::BSLightingShaderMaterialBase*>(shader->material);
                    const char* diffuse = lighting->textureSet ?
                        lighting->textureSet->GetTextureFilename(static_cast<RE::BSShaderProperty::TextureTypeEnum>(0)) : nullptr;
                    if (queryF4FSV2 && result["f4fs"]["materials"].size() < kMaxTextureResourcesToCheck) {
                        const f4fs::materialinfo::MaterialQueryV2 request{sizeof(request), lighting->textureSet.get(),
                            lighting, shader->name.c_str(), diffuse, std::bit_cast<std::uint32_t>(lighting->specularColorScale)};
                        auto info = QueryF4FSMaterialInfoV2(queryF4FSV2, request);
                        if (!info.is_null()) {
                            info["geometry"] = SafeText(a_part->name.c_str());
                            result["f4fs"]["materials"].push_back(std::move(info));
                        } else if (result["f4fs"]["unmatched"].size() < kMaxTextureResourcesToCheck) {
                            // A miss is either an ordinary material or a key F4FS failed to resolve; the keys say which.
                            result["f4fs"]["unmatched"].push_back({{"geometry", SafeText(a_part->name.c_str())},
                                {"materialPath", SafeText(shader->name.c_str())}, {"diffuse", SafeText(diffuse)}});
                        }
                    } else if (queryF4FS && lighting->textureSet && result["f4fs"]["materials"].size() < kMaxTextureResourcesToCheck) {
                        auto info = QueryF4FSMaterialInfo(queryF4FS, lighting->textureSet.get(), diffuse);
                        if (!info.is_null()) {
                            info["geometry"] = SafeText(a_part->name.c_str());
                            result["f4fs"]["materials"].push_back(std::move(info));
                        }
                    }
                    if (!lighting->textureSet) {
                        continue;
                    }
                    for (std::uint32_t slot = 0;
                         slot < static_cast<std::uint32_t>(std::to_underlying(RE::BSShaderProperty::TextureTypeEnum::kTotal)) &&
                         checkedTextures.size() < kMaxTextureResourcesToCheck;
                         ++slot) {
                        const auto textureType = static_cast<RE::BSShaderProperty::TextureTypeEnum>(slot);
                        const auto rawPath = SafeText(lighting->textureSet->GetTextureFilename(textureType));
                        if (rawPath.empty()) {
                            continue;
                        }
                        if (a_geometry && result["geometry"]["textures"].size() < kMaxTextureResourcesToCheck) {
                            result["geometry"]["textures"].push_back({
                                { "path", ResourcePath(rawPath, "Textures") },
                                { "slot", slot },
                                { "geometry", SafeText(a_part->name.c_str()) },
                            });
                        }
                        const auto binding = RequiredTextureBinding(*lighting, slot);
                        if (!binding.has_value()) {
                            continue;
                        }
                        const auto path = ResourcePath(rawPath, "Textures");
                        if (!checkedTextures.insert(path).second || *binding != nullptr) {
                            continue;
                        }
                        result["missingTextures"].push_back({
                            { "path", path },
                            { "slot", slot },
                            { "geometry", SafeText(a_part->name.c_str()) },
                        });
                    }
                }
                return RE::BSVisitControl::kContinue;
            });
        }

        const auto* cell = a_ref ? a_ref->GetParentCell() : nullptr;
        result["havok"] = {
            { "schemaVersion", 2 },
            { "has3D", root != nullptr },
            { "rootNode", root ? SafeText(root->name.c_str()) : "" },
            { "sceneObjects", objects },
            { "geometries", geometries },
            { "collisionObjects", collisions },
            { "collisionDetails", std::move(collisionDetails) },
            { "collisionDetailsCapped", collisions > kMaxCollisionObjectsToReport },
            { "materialPropertyMode", "Verified FO4 hknpMaterial 0x50-byte runtime layout" },
            { "cellHavokWorld", cell && cell->GetbhkWorld() != nullptr },
            { "extraHavok", a_ref && a_ref->extraList && a_ref->extraList->HasType(RE::EXTRA_DATA_TYPE::kHavok) },
            { "extraSavedHavok", a_ref && a_ref->extraList && a_ref->extraList->HasType(RE::EXTRA_DATA_TYPE::kSavedHavokData) },
        };
        result["textureResourcesChecked"] = checkedTextures.size();
        result["textureCheckMode"] = "live diffuse/normal material bindings";
        result["textureCheckCapped"] = checkedTextures.size() >= kMaxTextureResourcesToCheck;
        if (a_ref && a_ref->As<RE::Actor>()) {
            result["actor"] = BuildReferenceDetails(a_ref);
        }
        return result;
    }

    RE::NiPointer<RE::TESObjectREFR> DevToolsService::CurrentConsoleReference()
    {
        if (DevToolsSettings::Get().EnhancedConsole()) return RE::Console::GetPickRef().get();
        auto handle = RE::Console::GetCurrentPickREFR();
        if (!handle) handle = RE::Console::GetPickRef();
        return handle.get();
    }

    void DevToolsService::CaptureConsoleClick(RE::NiAVObject* a_geometry, bool a_nativeClick)
    {
        const auto selectionEpoch = DevToolsSettings::Get().ConsoleAutoPRID() ? console::Backend::Get().SelectionEpoch() : 0;
        const auto geometryEpoch = DevToolsSettings::Get().EnhancedConsole() || DevToolsSettings::Get().ConsoleSelectionHighlight() ?
            console::Backend::Get().SelectionEpoch() : 0;
        static std::uint64_t sequence = 0;
        // B21's accepted target can differ from the engine's unfiltered pick array.
        const auto selected = (a_nativeClick ? RE::Console::GetCurrentPickREFR() : RE::Console::GetPickRef()).get();
        const auto consoleTarget = RE::Console::GetPickRef().get();
        lastSelectedFormID_ = selected ? selected->GetFormID() : consoleTarget ? consoleTarget->GetFormID() : 0;
        auto* clickedReference = selected.get();
        if (clickedReference) a_geometry = nullptr;
        nlohmann::json collisionHit = nullptr;
        auto* player = RE::PlayerCharacter::GetSingleton();
        auto* cell = player ? player->GetParentCell() : nullptr;
        auto* camera = RE::Main::WorldRootCamera();
        auto* cursor = RE::MenuCursor::GetSingleton();
        auto* main = RE::Main::GetSingleton();
        RECT client{};
        if (cell && camera && cursor && main &&
            GetClientRect(reinterpret_cast<HWND>(main->hwnd), &client) && client.right > 0 && client.bottom > 0) {
            const float x = static_cast<float>(cursor->cursorPosX) / static_cast<float>(client.right);
            const float y = 1.0F - static_cast<float>(cursor->cursorPosY) / static_cast<float>(client.bottom);
            if (x >= 0.0F && x <= 1.0F && y >= 0.0F && y <= 1.0F) {
                RE::NiPoint3 origin;
                RE::NiPoint3 direction;
                camera->ViewPointToRay(x, y, &origin, &direction);
                if (direction.Unitize() > 0.0F) {
                    constexpr float rayLength = 100000.0F;
                    RE::bhkPickData pick;
                    pick.SetStartEnd(origin, origin + direction * rayLength);
                    // A closest hit on a workshop/quest trigger would hide the solid object behind it.
                    pick.customCollideLayers = 0;
                    for (const auto layer : {
                        RE::COL_LAYER::kStatic, RE::COL_LAYER::kAnimStatic, RE::COL_LAYER::kTransparent,
                        RE::COL_LAYER::kClutter, RE::COL_LAYER::kWeapon, RE::COL_LAYER::kBiped,
                        RE::COL_LAYER::kTrees, RE::COL_LAYER::kProps, RE::COL_LAYER::kTerrain,
                        RE::COL_LAYER::kGround, RE::COL_LAYER::kDebrisSmall, RE::COL_LAYER::kDebrisLarge,
                        RE::COL_LAYER::kTransparentSmall, RE::COL_LAYER::kTransparentSmallAnim,
                        RE::COL_LAYER::kClutterLarge, RE::COL_LAYER::kDeadBip, RE::COL_LAYER::kBipedNoCC }) {
                        pick.customCollideLayers |= std::uint64_t{1} << std::to_underlying(layer);
                    }
                    auto* hit = cell->Pick(pick);
                    if (pick.HasHit()) {
                        auto* collisionGeometry = hit ? hit : pick.GetNiAVObject();
                        auto* collisionReference = collisionGeometry ? RE::TESObjectREFR::FindReferenceFor3D(collisionGeometry) : nullptr;
                        // Precombined references can lack individual 3D; keep the console's reference even when the ray hits elsewhere.
                        if (!selected && a_nativeClick) {
                            a_geometry = collisionGeometry;
                            clickedReference = collisionReference;
                        }
                        const auto fraction = std::clamp(pick.GetHitFraction(), 0.0F, 1.0F);
                        const auto position = origin + direction * (rayLength * fraction);
                        collisionHit = {
                            { "position", {{"x", position.x}, {"y", position.y}, {"z", position.z}} },
                            { "distance", rayLength * fraction },
                            { "reference", FormSummary(collisionReference) },
                            { "geometry", collisionGeometry ? SafeText(collisionGeometry->name.c_str()) : "" },
                            { "bodyID", pick.result.hitBodyInfo.bodyId.m_value },
                            { "shapeKey", pick.result.hitBodyInfo.shapeKey.val() },
                            { "shapeUserData", pick.result.hitBodyInfo.shapeUserData.val() },
                            { "collisionFilter", pick.result.hitBodyInfo.shapeCollisionFilterInfo.val().filter },
                            { "layer", std::to_underlying(pick.result.hitBodyInfo.shapeCollisionFilterInfo.val().GetCollisionLayer()) },
                            { "solidLayersOnly", true },
                            { "cursor", {{"x", cursor->cursorPosX}, {"y", cursor->cursorPosY}} },
                        };
                    }
                }
            }
        }
        if (selectionEpoch) console::Backend::Get().IntentionalSelection(selectionEpoch,
            clickedReference ? clickedReference->GetHandle() : RE::ObjectRefHandle{});
        if (geometryEpoch) console::Backend::Get().ObserveGeometry(geometryEpoch, clickedReference ? nullptr : a_geometry,
            cell ? cell->GetFormID() : 0, collisionHit, a_nativeClick);
        auto report = InspectReference(clickedReference, a_geometry);
        report["pickMethod"] = selected ? "consoleReference" : collisionHit.is_null() ? "consoleMesh" : "collisionRay";
        report["collisionHit"] = std::move(collisionHit);
        report["consoleReference"] = FormSummary(selected.get());
        report["captureID"] = ++sequence;
        report["captureSource"] = "consoleClick";
        report["hitKind"] = clickedReference ? "reference" : a_geometry ? "geometry" :
            report["collisionHit"].is_null() ? "miss" : "collision";
        if (!a_geometry && !clickedReference) report["error"] = report["collisionHit"].is_null() ?
            i18n::Text("This click did not resolve a reference or geometry") : i18n::Text("Collision hit has no linked scene object");
        const auto fields = DevToolsSettings::Get().ConsoleCopyFields();
        report["clipboardFormat"] = ui::ConsoleCopyFormat(fields);
        const auto payload = ui::ConsoleClickClipboard(report, fields);
        const auto copyAvailable = !payload.text.empty();
        const auto copied = copyAvailable && UiBridge::CopyTextToClipboard(payload.text);
        report["clipboardCopied"] = copied;
        {
            std::scoped_lock lock(selectionMutex_);
            latestSelection_ = report;
        }
        REX::INFO("FusionTools console click:\n{}", report.dump(2, ' ', false, nlohmann::json::error_handler_t::replace));
        if (auto* console = a_nativeClick ? RE::ConsoleLog::GetSingleton() : nullptr) {
            console->Log("[FusionTools] click={} {} base={} ref={} geometry={} {}",
                sequence, report["hitKind"].get<std::string>(),
                ui::CapturedFormID(report).empty() ? "unresolved" : ui::CapturedFormID(report),
                clickedReference ? FormIDString(clickedReference->GetFormID()) : "unresolved",
                a_geometry ? SafeText(a_geometry->name.c_str()) : "",
                fields == 0 ? "clipboard copying disabled" : !copyAvailable ? "no resolved selected FormID; clipboard unchanged" :
                    copied ? "copied selected fields" :
                             "clipboard copy failed; JSON saved in log");
        }
        UiBridge::Get().PushSelection(report);
    }

    void DevToolsService::PollConsoleSelection()
    {
        console::Backend::Get().Poll();
        AnimEventProbe::Poll();
        ActorLab::Poll();
        WeaponGraphProbe::ApplyPumpShotgunRangeProbe();
        if (auto result = PollGodModeChange()) {
            UiBridge::Get().PushGodModeCompletion(*result);
        }
        // tgm / tcl typed in a console change these without a UI action; keep every quick menu current.
        static std::pair<bool, bool> shownToggles{};
        if (const std::pair live{ IsGodMode(), IsPlayerCollisionEnabled() }; live != shownToggles) {
            shownToggles = live;
            UiBridge::Get().PushSettings();
        }
        PollAutoGodMode();
        if (auto result = PollQuestVariableDump()) {
            UiBridge::Get().PushQuestVariableDumpCompletion(*result);
        }

        if (!fusionui::fo4::menurefs::IsOpen<RE::Console>()) {
            UiBridge::Get().PushConsoleTarget();
            return;
        }

        UiBridge::Get().PushConsoleTarget();

        const auto selected = CurrentConsoleReference();
        if (!selected || selected->GetFormID() == lastSelectedFormID_) {
            return;
        }

        lastSelectedFormID_ = selected->GetFormID();
        auto report = InspectReference(selected.get());
        {
            std::scoped_lock lock(selectionMutex_);
            latestSelection_ = report;
        }

        const auto missing = report["missingTextures"].size();
        if (DevToolsSettings::Get().DumpConsoleSelectionToLog()) {
            REX::INFO("FusionTools console selection dump:\n{}", report.dump(2, ' ', false, nlohmann::json::error_handler_t::replace));
            if (missing > 0) {
                REX::WARN("Console selection {:08X} has {} missing live texture bindings",
                    selected->GetFormID(), missing);
            }
            if (auto* console = RE::ConsoleLog::GetSingleton()) {
                const auto& havok = report["havok"];
                console->Log("[FusionTools] ref={} base={} 3D={} collisions={} missingTextures={}",
                    FormIDString(selected->GetFormID()),
                    report["base"].is_object() ? report["base"].value("formID", "") : "",
                    havok.value("has3D", false),
                    havok.value("collisionObjects", 0),
                    missing);
            }
        }
        UiBridge::Get().PushSelection(report);
    }

    void DevToolsService::RecordLoadEvent(std::string a_event, RE::TESObjectCELL* a_cell, std::string a_detail)
    {
        nlohmann::json entry{
            { "time", Timestamp() },
            { "event", std::move(a_event) },
            { "detail", std::move(a_detail) },
            { "cell", FormSummary(a_cell) },
            { "state", a_cell ? CellStateName(a_cell->cellState) : "" },
            { "worldspace", a_cell ? FormSummary(a_cell->worldSpace) : nlohmann::json(nullptr) },
        };
        std::scoped_lock lock(eventMutex_);
        ++loadingEventCount_;
        loadingEvents_.push_front(std::move(entry));
        while (loadingEvents_.size() > kMaxLoadingEvents) {
            loadingEvents_.pop_back();
        }
    }

    RE::BSEventNotifyControl DevToolsService::ProcessEvent(
        const RE::PositionPlayerEvent& a_event,
        RE::BSTEventSource<RE::PositionPlayerEvent>*)
    {
        auto* player = RE::PlayerCharacter::GetSingleton();
        RecordLoadEvent(PositionEventName(a_event.type), player ? player->GetParentCell() : nullptr,
            a_event.NoLoadScreen ? i18n::Text("No load screen") : i18n::Text("Load screen allowed"));
        if (a_event.type == RE::PositionPlayerEvent::kFinishPositionPlayer) {
            ApplyPendingBookmarkTeleport();
        }
        return RE::BSEventNotifyControl::kContinue;
    }

    RE::BSEventNotifyControl DevToolsService::ProcessEvent(
        const RE::TESCellAttachDetachEvent& a_event,
        RE::BSTEventSource<RE::TESCellAttachDetachEvent>*)
    {
        const auto ref = a_event.refr;
        auto* player = RE::PlayerCharacter::GetSingleton();
        if (ref && ref.get() == player) {
            RecordLoadEvent(a_event.isAttaching ? i18n::Text("Player cell attaching") : i18n::Text("Player cell detaching"),
                player->GetParentCell());
        }
        return RE::BSEventNotifyControl::kContinue;
    }

    RE::BSEventNotifyControl DevToolsService::ProcessEvent(
        const RE::TESCellFullyLoadedEvent& a_event,
        RE::BSTEventSource<RE::TESCellFullyLoadedEvent>*)
    {
        RecordLoadEvent(i18n::Text("Cell fully loaded"), a_event.cell);
        return RE::BSEventNotifyControl::kContinue;
    }
}
