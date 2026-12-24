#include "ui/Pages.h"

#include "ui/Post.h"
#include "ui/Requests.h"
#include "ui/UiText.h"
#include "ObjectPlacementRules.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <format>

namespace fusiontools::ui::pages {
    namespace {
        constexpr float kDetail = 400.0F;

        struct CatalogView {
            nlohmann::json page;  // copy of the latest response (small: at most 100 rows)
            PageMeta meta;
        };

        CatalogView View(UiState& s) {
            const auto kind = req::CatalogKind(s);
            const auto page = Model::Get().CatalogPage(kind);
            CatalogView view{Or(page), {}};
            view.meta = Meta(view.page, Table(s, req::TableName(s)));
            return view;
        }

        void Paging(UiState& s, const CatalogView& view, std::string_view noun) {
            if (const int delta = CountAndPager(view.meta, noun); delta != 0) req::Catalog(s, view.meta.page + delta);
        }

        const nlohmann::json* Selected(const nlohmann::json& rows, const std::string& formID, const char* key = "formID") {
            for (const auto& row : rows)
                if (w::Str(row, key) == formID && !formID.empty()) return &row;
            return nullptr;
        }

        void FavoriteButton(std::string_view formID, std::string_view kind, ImVec2 size = {}) {
            const bool on = IsFavorite(formID, kind);
            if (w::Button((on ? i18n::Text("\xE2\x98\x85 Favorited") : i18n::Text("\xE2\x98\x86 Favorite")).c_str(), true, size)) Post("toggleFavorite", {{"formID", formID}, {"kind", kind}});
        }

        void DetailTitle(std::string_view title, std::string_view subtitle) {
            w::Title(title);
            w::Muted(subtitle);
            ImGui::Dummy({0, theme::Px(2)});
        }

        void CountInput(const char* id, int& value, int maximum) {
            ImGui::SetNextItemWidth(theme::Px(96));
            ImGui::InputInt(id, &value, 1, 5);
            value = std::clamp(value, 1, maximum);
        }

        void RowCopyButton(const nlohmann::json& row) {
            const auto formID = w::Str(row, "formID");
            if (formID.empty()) return;
            if (w::Icon("copy", icon::Copy, i18n::Text("Copy FormID").c_str())) CopyFormID(formID);
        }

    }

    void Quests(UiState& s) {
        const auto view = View(s);
        auto& table = Table(s, "quests");
        Header(i18n::Text("Quests"));
        Paging(s, view, i18n::Text("quests"));
        const auto& rows = w::Arr(view.page, "rows");

        if (BeginList(kDetail)) {
            const std::array columns{
                w::Column{"Name", "name"},
                w::Column{"EditorID", "editorID", 0, true},
                w::Column{"FormID", "formID", 92, true},
                w::Column{"Stage", "currentStage", 64, true},
                w::Column{"State", "status", 80, false, true,
                          [](const nlohmann::json& row) { return w::Bool(row, "running") ? i18n::Text("Running") : i18n::Text("Stopped"); }},
            };
            ImGui::PushID(s.allPlugins ? "all" : "one");
            const auto events = w::Table("##quests", WithPluginColumn(s, columns), rows, table, "formID", 36,
                                         [](const nlohmann::json& row, int) { RowCopyButton(row); });
            ImGui::PopID();
            if (events.sortChanged) req::Catalog(s, 0);
            if (events.clicked >= 0) Post("requestQuestDetails", {{"formID", table.selected}});
            if (rows.empty()) w::EmptyState(view.meta.loading ? i18n::Text("Loading quests…") : i18n::Text("No matching quests."));
        }
        EndList();

        if (BeginDetail(kDetail)) {
            const auto* quest = Selected(rows, table.selected);
            if (!quest) {
                w::EmptyState(i18n::Text("Select a quest to inspect and control it."));
            } else {
                const auto formID = w::Str(*quest, "formID");
                const auto detailsPtr = Model::Get().QuestDetails(formID);
                const auto& details = Or(detailsPtr);
                const bool haveDetails = detailsPtr != nullptr;
                const bool running = haveDetails ? w::Bool(details, "running") : w::Bool(*quest, "running");
                const bool starting = w::Bool(details, "starting");
                const bool eventScoped = w::Bool(details, "eventScoped");
                const auto stage = haveDetails ? w::Str(details, "currentStage", "0") : w::Str(*quest, "currentStage", "0");
                if (s.questStageFor != formID) {
                    s.questStageFor = formID;
                    s.questStage = static_cast<int>(haveDetails ? w::Num(details, "currentStage") : w::Num(*quest, "currentStage"));
                }
                DetailTitle(w::First({w::Str(*quest, "name"), w::Str(*quest, "editorID")}, i18n::Text("Unnamed quest")),
                            std::format("{} · {}", w::Str(*quest, "editorID", i18n::Text("No EditorID")), PluginLabel(*quest)));
                w::Badge(i18n::Format("Stage {}", stage), w::Tone::Accent);
                ImGui::SameLine();
                w::Badge(running ? i18n::Text("Running") : starting ? i18n::Text("Starting") : i18n::Text("Stopped"), running ? w::Tone::Ok : w::Tone::Warn);
                ImGui::SameLine();
                const bool initialized = haveDetails ? w::Bool(details, "initialized") : w::Bool(*quest, "initialized");
                w::Badge(initialized ? i18n::Text("Initialized") : i18n::Text("Not initialized"), initialized ? w::Tone::Neutral : w::Tone::Warn);
                if (eventScoped) {
                    ImGui::SameLine();
                    w::Badge(i18n::Text("Event-scoped"), w::Tone::Warn);
                }
                ImGui::BeginChild("##questScroll", {0, 0});
                if (w::BeginProperties("##questProps")) {
                    w::Property("FormID", w::Hex(formID), true);
                    w::Property(i18n::Text("Mod"), w::Str(*quest, "plugin"));
                    OverrideProperty(*quest);
                    w::Property(i18n::Text("Priority"), w::Str(*quest, "priority"));
                    w::Property(i18n::Text("Quest type"), w::Str(*quest, "questType"));
                    w::Property(i18n::Text("Story event"), eventScoped ? w::Hex(w::Str(details, "eventIDHex")) : i18n::Text("None"));
                    w::EndProperties();
                }
                w::Callout(eventScoped ? i18n::Text("This quest must be started by Story Manager with a real event payload. Direct force-start is disabled because bypassing that payload can crash or leave aliases invalid.")
                                       : i18n::Text("Force-starting or setting a stage runs the quest's fragments and can permanently change the save."),
                           eventScoped ? w::Tone::Error : w::Tone::Warn);
                if (w::Button(i18n::Text("Copy FormID").c_str())) CopyFormID(formID);
                ImGui::SameLine();
                if (w::Button(i18n::Text("Check state").c_str())) Post("requestQuestDetails", {{"formID", formID}});
                ImGui::SameLine();
                if (w::Button("Dump SQV")) Post("dumpQuestVariables", {{"formID", formID}});
                if (w::Primary((eventScoped ? i18n::Text("Requires story event") : i18n::Text("Force start quest")).c_str(), !eventScoped))
                    Post("forceStartQuest", {{"formID", formID}});

                w::Heading(i18n::Text("Progress stage"));
                ImGui::SetNextItemWidth(theme::Px(120));
                ImGui::InputInt("##stage", &s.questStage, 10, 100);
                s.questStage = std::clamp(s.questStage, 0, 65535);
                ImGui::SameLine();
                if (w::Primary(i18n::Text("Set stage").c_str())) Post("setQuestStage", {{"formID", formID}, {"stage", s.questStage}});

                const auto& stages = w::Arr(details, "stages");
                w::Heading(i18n::Text("Defined stages"), haveDetails ? static_cast<int>(stages.size()) : -1);
                if (!haveDetails) w::Muted(i18n::Text("Loading defined stages…"));
                else if (stages.empty()) w::Muted(i18n::Text("No defined stages found."));
                int column = 0;
                const float chip = theme::Px(62);
                const int perRow = std::max(1, static_cast<int>(ImGui::GetContentRegionAvail().x / (chip + theme::Px(6))));
                for (const auto& entry : stages) {
                    if (column++ % perRow != 0) ImGui::SameLine(0, theme::Px(6));
                    const auto index = w::Str(entry, "index");
                    ImGui::PushID(index.c_str());
                    const bool current = w::Bool(entry, "current");
                    const bool done = w::Bool(entry, "done");
                    std::string flags;
                    for (const auto& [key, label] : {std::pair{"done", "Done"}, {"startup", "Startup"}, {"shutdown", "Shutdown"}, {"keepInstance", "Keep"}})
                        if (w::Bool(entry, key)) flags += (flags.empty() ? "" : " · ") + i18n::Text(label);
                    if (current ? w::Primary(index.c_str(), true, {chip, 0}) : w::Button(index.c_str(), true, {chip, 0}))
                        s.questStage = static_cast<int>(w::Num(entry, "index"));
                    w::Tooltip(flags.empty() ? i18n::Text("Defined").c_str() : flags.c_str());
                    if (done && !current) {
                        const auto max = ImGui::GetItemRectMax();
                        ImGui::GetWindowDrawList()->AddCircleFilled({max.x - theme::Px(6), ImGui::GetItemRectMin().y + theme::Px(6)}, theme::Px(3),
                                                                    theme::Ok);
                    }
                    ImGui::PopID();
                }

                const auto& storyManager = w::Obj(details, "storyManager");
                const auto& nodes = w::Arr(storyManager, "nodes");
                w::Heading(i18n::Text("Story Manager nodes"), haveDetails ? static_cast<int>(nodes.size()) : -1);
                if (haveDetails) {
                    const auto& event = w::Obj(storyManager, "event");
                    if (w::BeginProperties("##sm")) {
                        w::Property(i18n::Text("Quest scope"), eventScoped ? i18n::Text("Event-scoped") : i18n::Text("Direct-start"));
                        w::Property(i18n::Text("Event"), event.empty() ? i18n::Text("None found") : w::Str(event, "name", i18n::Text("Unnamed event")));
                        w::Property(i18n::Text("Payload"), w::Bool(storyManager, "eventPayloadAttached") ? i18n::Text("Attached") : i18n::Text("Not attached"));
                        w::EndProperties();
                    }
                    if (!event.empty()) {
                        w::Muted(i18n::Format("{} · {} · {} payload fields{}", w::Str(event, "name", i18n::Text("Unnamed event")), w::Hex(w::Str(event, "uniqueIDHex")),
                                             w::Str(event, "memberCount", "0"), w::Bool(event, "immediate") ? " · " + i18n::Text("Immediate") : std::string()));
                        for (const auto& member : w::Arr(event, "members"))
                            ImGui::BulletText("%s  (%s · %s)", w::Str(member, "name", i18n::Text("Unnamed field")).c_str(), w::Str(member, "type").c_str(),
                                              w::Hex(w::Str(member, "uniqueIDHex")).c_str());
                    }
                    if (nodes.empty()) w::Muted(i18n::Text("No loaded SMQN contains this quest."));
                    for (const auto& entry : nodes) {
                        const auto& node = w::Obj(entry, "node");
                        ImGui::TextUnformatted(w::First({w::Str(node, "editorID"), w::Str(node, "name"), w::Str(node, "type")}, i18n::Text("Quest node")).c_str());
                        std::string chain;
                        for (const auto& item : w::Arr(entry, "chain"))
                            chain += (chain.empty() ? "" : "  \xE2\x80\xBA  ") + w::First({w::Str(item, "editorID"), w::Str(item, "name"), w::Str(item, "type")}, i18n::Text("Node"));
                        w::Muted(i18n::Format("Quest {} of {} · starts {} · running {}{}", static_cast<int>(w::Num(entry, "questIndex")) + 1,
                                             w::Str(entry, "questCount"), w::Str(entry, "questsToStart"), w::Str(entry, "questsStarted"),
                                             w::Bool(entry, "hasConditions") ? " · " + i18n::Text("Conditions") : std::string()));
                        if (!chain.empty()) w::Mono(chain, theme::Muted);
                    }
                }

                const auto& aliases = w::Arr(details, "aliases");
                w::Heading(i18n::Text("Aliases"), haveDetails ? static_cast<int>(aliases.size()) : -1);
                if (haveDetails && aliases.empty()) w::Muted(i18n::Text("No aliases reported."));
                for (const auto& alias : aliases) {
                    const auto& value = alias.contains("value") ? w::Obj(alias, "value") : w::Obj(alias, "reference");
                    const auto empty = w::Bool(alias, "dataAlias") ? i18n::Text("Data alias (no form binding)")
                                       : running ? i18n::Format("Unfilled {}", w::Str(alias, "valueKind", i18n::Text("alias")))
                                       : starting ? i18n::Text("Waiting for quest promotion")
                                                  : i18n::Text("Inactive while quest is stopped");
                    ImGui::TextUnformatted(std::format("{} · {}", w::Str(alias, "id"), w::First({w::Str(alias, "name"), w::Str(alias, "type")}, i18n::Text("Alias"))).c_str());
                    const auto bound = w::First({w::Str(value, "editorID"), w::Str(value, "name")});
                    w::Muted(std::format("{}{}{}{}", bound.empty() ? empty : bound, value.contains("formID") ? " · " + w::Hex(w::Str(value, "formID")) : "",
                                         alias.contains("valueKind") ? " · " + w::Str(alias, "valueKind") : "", w::Bool(alias, "optional") ? " · " + i18n::Text("Optional") : std::string()));
                }

                const auto& objectives = w::Arr(details, "objectives");
                w::Heading(i18n::Text("Objectives"), haveDetails ? static_cast<int>(objectives.size()) : -1);
                if (haveDetails && objectives.empty()) w::Muted(i18n::Text("No objectives reported."));
                for (const auto& objective : objectives) {
                    ImGui::TextUnformatted(std::format("{} · {}", w::Str(objective, "index"), w::Str(objective, "text", i18n::Text("Objective"))).c_str());
                    w::Muted(i18n::Format("State {} · {} targets{}", w::Str(objective, "state"), w::Str(objective, "targetCount", "0"),
                                         w::Bool(objective, "initialized") ? " · " + i18n::Text("Initialized") : std::string()));
                }

                ImGui::Dummy({0, theme::Px(8)});
                if (w::Danger(i18n::Text("Stop quest").c_str())) Post("stopQuest", {{"formID", formID}, {"confirmed", true}});
                ImGui::SameLine();
                if (w::Danger(i18n::Text("Reset quest").c_str())) Post("resetQuest", {{"formID", formID}, {"confirmed", true}});
                ImGui::EndChild();
            }
        }
        EndDetail();
    }

    void Creatures(UiState& s) {
        const auto view = View(s);
        auto& table = Table(s, "creatures");
        Header(i18n::Text("NPCs"));
        Paging(s, view, i18n::Text("actor bases"));
        if (w::Switch(i18n::Text("Hide unnamed").c_str(), s.hideUnnamedCreatures)) {
            s.hideUnnamedCreatures = !s.hideUnnamedCreatures;
            req::Catalog(s, 0);
        }
        const auto& rows = w::Arr(view.page, "rows");
        if (BeginList(kDetail)) {
            const std::array columns{
                w::Column{"Name", "name"},
                w::Column{"EditorID", "editorID", 0, true},
                w::Column{"Race", "race"},
                w::Column{"FormID", "formID", 92, true},
                w::Column{"Level", "level", 56, true},
            };
            ImGui::PushID(s.allPlugins ? "all" : "one");
            const auto events = w::Table("##creatures", WithPluginColumn(s, columns), rows, table, "formID", 36,
                                         [](const nlohmann::json& row, int) { RowCopyButton(row); });
            ImGui::PopID();
            if (events.sortChanged) req::Catalog(s, 0);
            if (events.activated >= 0) Post("spawnCreature", {{"formID", table.selected}, {"count", 1}});
            if (rows.empty()) w::EmptyState(view.meta.loading ? i18n::Text("Loading actor bases…") : i18n::Text("No matching actor bases."));
        }
        EndList();
        if (BeginDetail(kDetail)) {
            const auto* creature = Selected(rows, table.selected);
            if (!creature) {
                w::EmptyState(i18n::Text("Select an actor base. Double-click a row to spawn one."));
            } else {
                const auto formID = w::Str(*creature, "formID");
                DetailTitle(w::First({w::Str(*creature, "name"), w::Str(*creature, "editorID")}, i18n::Text("Unnamed actor")),
                            std::format("{} · {}", w::Str(*creature, "editorID", i18n::Text("No EditorID")), PluginLabel(*creature)));
                w::Badge(w::Str(*creature, "race", i18n::Text("Unknown race")), w::Tone::Accent);
                if (w::Bool(*creature, "unique")) {
                    ImGui::SameLine();
                    w::Badge(i18n::Text("Unique"), w::Tone::Warn);
                }
                if (w::Bool(*creature, "essential")) {
                    ImGui::SameLine();
                    w::Badge(i18n::Text("Essential"), w::Tone::Warn);
                }
                if (w::BeginProperties("##creatureProps")) {
                    w::Property("FormID", w::Hex(formID), true);
                    w::Property(i18n::Text("Mod"), w::Str(*creature, "plugin"));
                    OverrideProperty(*creature);
                    w::Property(i18n::Text("Race"), w::Str(*creature, "race"));
                    w::Property(i18n::Text("Race FormID"), w::Hex(w::Str(*creature, "raceFormID")), true);
                    w::Property(i18n::Text("Base level"), w::Str(*creature, "level"));
                    w::EndProperties();
                }
                w::Callout(i18n::Text("The table holds every placeable NPC_ actor base, including human NPCs. Spawning unique or quest actors can affect the save."));
                if (w::Button(i18n::Text("Copy FormID").c_str())) CopyFormID(formID);
                ImGui::SameLine();
                FavoriteButton(formID, "creatures");
                CountInput("##spawnCount", s.creatureCount, 20);
                ImGui::SameLine();
                if (w::Primary(i18n::Text("Spawn at player").c_str())) Post("spawnCreature", {{"formID", formID}, {"count", s.creatureCount}});
                w::Muted(i18n::Text("Tip: double-click a row to spawn one immediately."));
            }
        }
        EndDetail();
    }

    namespace {
        void EquipmentFilters(UiState& s) {
            const auto settingsSnapshot = Model::Get().Get(Channel::Settings);
            const auto& settings = Or(settingsSnapshot);
            for (const auto& [label, key, filter] : std::initializer_list<std::tuple<const char*, const char*, const char*>>{
                     {"Hide test / deleted", "hideTestEquipmentRecords", "test-records"},
                     {"Hide creature gear", "hideCreatureEquipmentRecords", "creature-records"},
                     {"Hide unplayable", "hideUnplayableEquipmentRecords", "unplayable-records"},
                     {"Hide CUT", "hideCutEquipmentRecords", "cut-records"}}) {
                const bool on = w::Bool(settings, key);
                if (w::Switch(i18n::Text(label).c_str(), on)) {
                    Post("setEquipmentFilter", {{"filter", filter}, {"enabled", !on}});
                    // The catalog request below reads the filters from the model; update it now rather than wait for the echo.
                    auto next = settings;
                    next[key] = !on;
                    Model::Get().Set(Channel::Settings, std::move(next));
                    req::Catalog(s, 0);
                }
                ImGui::SameLine(0, theme::Px(22));
            }
            ImGui::NewLine();
        }

        void Equipment(UiState& s, const char* title, const char* table, const char* noun, const char* statLabel, const char* statKey) {
            const auto view = View(s);
            auto& state = Table(s, table);
            Header(title);
            Paging(s, view, noun);
            EquipmentFilters(s);
            const auto& rows = w::Arr(view.page, "rows");
            if (BeginList(kDetail)) {
                const std::array columns{
                    w::Column{"Name", "name"},
                    w::Column{"EditorID", "editorID", 0, true},
                    w::Column{"Type", "category", 110},
                    w::Column{"FormID", "formID", 92, true},
                    w::Column{statLabel, statKey, 70, true},
                    w::Column{"Value", "value", 64, true},
                };
                ImGui::PushID(s.allPlugins ? "all" : "one");
                const auto events = w::Table(std::format("##{}", table).c_str(), WithPluginColumn(s, columns), rows, state, "formID", 36,
                                             [](const nlohmann::json& row, int) { RowCopyButton(row); });
                ImGui::PopID();
                if (events.sortChanged) req::Catalog(s, 0);
                if (events.activated >= 0) {
                    const auto* item = Selected(rows, state.selected);
                    const int ammoCount = s.page == Page::Weapons && s.includeWeaponAmmo && item && !w::Obj(*item, "ammo").empty() ? s.weaponAmmoCount : 0;
                    Post("addItem", {{"formID", state.selected}, {"count", 1}, {"ammoCount", ammoCount}});
                }
                if (rows.empty()) w::EmptyState(view.meta.loading ? i18n::Text("Loading…") : i18n::Format("No matching {}.", noun));
            }
            EndList();
            if (BeginDetail(kDetail)) {
                const auto* item = Selected(rows, state.selected);
                if (!item) {
                    w::EmptyState(i18n::Text("Select a row. Double-click a row to add one to the player inventory."));
                } else {
                    const auto formID = w::Str(*item, "formID");
                    {
                        w::FontScope bold(theme::CurrentFonts().bold, theme::TitleSize);
                        w::Wrapped(w::First({w::Str(*item, "name"), w::Str(*item, "editorID")}, i18n::Text("Unnamed")));
                    }
                    w::Wrapped(w::Str(*item, "editorID", i18n::Text("No EditorID")), theme::Muted);
                    w::Badge(w::Str(*item, "category"), w::Tone::Accent);
                    if (w::BeginProperties("##itemProps")) {
                        w::Property("FormID", w::Hex(formID), true);
                        w::Property(i18n::Text("Mod"), w::Str(*item, "plugin"));
                        OverrideProperty(*item);
                        w::Property(statLabel, w::Str(*item, statKey));
                        w::Property(i18n::Text("Weight"), w::Str(*item, "weight"));
                        w::Property(i18n::Text("Value"), w::Str(*item, "value"));
                        w::EndProperties();
                    }
                    ImGui::Dummy({0, theme::Px(4)});
                    const ImVec2 fullWidth{ImGui::GetContentRegionAvail().x, theme::Px(32)};
                    const ImVec2 halfWidth{(fullWidth.x - ImGui::GetStyle().ItemSpacing.x) / 2, fullWidth.y};
                    if (w::Button(i18n::Text("Copy FormID").c_str(), true, halfWidth)) CopyFormID(formID);
                    ImGui::SameLine();
                    FavoriteButton(formID, table, halfWidth);
                    ImGui::Dummy({0, theme::Px(6)});
                    ImGui::AlignTextToFramePadding();
                    ImGui::TextUnformatted(i18n::Text("Quantity").c_str());
                    ImGui::SameLine();
                    ImGui::SetCursorPosX(ImGui::GetWindowContentRegionMax().x - theme::Px(96));
                    CountInput("##itemCount", s.itemCount, 20);
                    const auto& ammo = w::Obj(*item, "ammo");
                    const bool hasAmmo = s.page == Page::Weapons && !ammo.empty();
                    if (s.page == Page::Weapons) {
                        ImGui::BeginDisabled(!hasAmmo);
                        if (ImGui::Checkbox(i18n::Text("Include ammunition").c_str(),&s.includeWeaponAmmo)) Post("setIncludeWeaponAmmo", {{"enabled", s.includeWeaponAmmo}});
                        ImGui::EndDisabled();
                        if (!hasAmmo) w::Muted(i18n::Text("This weapon has no ammunition."));
                        else {
                            w::Wrapped(w::First({w::Str(ammo, "name"), w::Str(ammo, "editorID"), w::Str(ammo, "formID")}));
                            if (s.includeWeaponAmmo) {
                                CountInput("##weaponAmmoCount", s.weaponAmmoCount, 10000);
                                for (const auto count : {50, 3}) {
                                    ImGui::SameLine();
                                    if (w::Button(std::to_string(count).c_str())) s.weaponAmmoCount = count;
                                }
                                w::Muted(i18n::Text("Total ammunition per add"));
                            }
                        }
                    }
                    const int ammoCount = hasAmmo && s.includeWeaponAmmo ? s.weaponAmmoCount : 0;
                    w::Heading(i18n::Text("Player"));
                    if (w::Primary(i18n::Text("Add to player inventory").c_str(), true, fullWidth)) Post("addItem", {{"formID", formID}, {"count", s.itemCount}, {"ammoCount", ammoCount}});
                    if (w::Button(i18n::Text("Equip on player").c_str(), true, fullWidth)) Post("equipItem", {{"formID", formID}, {"ammoCount", ammoCount}});
                    if (w::Button(i18n::Text("Spawn at player").c_str(), true, fullWidth)) Post("spawnForm", {{"formID", formID}, {"count", s.itemCount}});
                    w::Heading(i18n::Text("Console selection"));
                    AddToSelectedActor(formID, s.itemCount, true, fullWidth, ammoCount, false, true);
                    if (const auto& slots = w::Arr(*item, "slots"); !slots.empty()) {
                        w::Heading(i18n::Text("Biped slots"));
                        if (w::BeginProperties("##slots")) {
                            for (const auto& slot : slots) w::Property(w::Str(slot, "slot"), w::Str(slot, "name"));
                            w::EndProperties();
                        }
                    }
                    ItemFlags(*item);
                }
            }
            EndDetail();
        }
    }

    void Weapons(UiState& s) { Equipment(s, i18n::Text("Weapons").c_str(), "weapons", i18n::Text("weapons").c_str(), i18n::Text("Damage").c_str(), "damage"); }
    void Armor(UiState& s) { Equipment(s, i18n::Text("Armor").c_str(), "armor", i18n::Text("armor").c_str(), i18n::Text("Armor").c_str(), "rating"); }
    void Clothing(UiState& s) { Equipment(s, i18n::Text("Clothing").c_str(), "clothing", i18n::Text("clothing").c_str(), i18n::Text("Armor").c_str(), "rating"); }

    void References(UiState& s) {
        const auto view = View(s);
        auto& table = Table(s, "references");
        Header(i18n::Text("Placed References"));
        Paging(s, view, i18n::Text("references"));
        const std::array<const char*, 3> kinds{"refs", "refCharacters", "refItems"};
        const std::array<std::string, 3> labelText{i18n::Text("All"), i18n::Text("Characters"), i18n::Text("Items")};
        const std::array<const char*, 3> labels{labelText[0].c_str(), labelText[1].c_str(), labelText[2].c_str()};
        const int current = static_cast<int>(std::ranges::find(kinds, s.referenceKind) - kinds.begin()) % 3;
        if (const int clicked = w::Segmented("##referenceKind", labels, current); clicked >= 0 && clicked != current) {
            s.referenceKind = kinds[static_cast<std::size_t>(clicked)];
            table.selected.clear();
            req::Catalog(s, 0);
        }
        const auto warp = [&](const std::string& formID) {
            Post("warpToReference", {{"formID", formID}});
            s.closeRequested = true;
        };
        const auto& rows = w::Arr(view.page, "rows");
        if (BeginList(kDetail)) {
            const std::array columns{
                w::Column{"Name", "name", 0, false, true,
                          [](const nlohmann::json& row) { return w::First({w::Str(row, "name"), w::Str(row, "editorID")}, i18n::Text("(unnamed)")); }},
                w::Column{"Base EditorID", "editorID", 0, true},
                w::Column{"Kind", "category", 84},
                w::Column{"Location", "location", 0},
                w::Column{"Ref FormID", "formID", 92, true},
            };
            ImGui::PushID(s.allPlugins ? "all" : "one");
            const auto events = w::Table("##references", WithPluginColumn(s, columns), rows, table, "formID", 36,
                                         [](const nlohmann::json& row, int) { RowCopyButton(row); });
            ImGui::PopID();
            if (events.sortChanged) req::Catalog(s, 0);
            if (events.activated >= 0) warp(table.selected);
            if (rows.empty()) w::EmptyState(view.meta.loading ? i18n::Text("Loading…") : i18n::Text("No matching persistent references."));
        }
        EndList();
        if (BeginDetail(kDetail)) {
            const auto* ref = Selected(rows, table.selected);
            if (!ref) {
                w::EmptyState(i18n::Text("Persistent references: named characters, quest items, doors and markers anywhere in the world. Double-click a row (or press A) to warp to it."));
            } else {
                const auto formID = w::Str(*ref, "formID");
                DetailTitle(w::First({w::Str(*ref, "name"), w::Str(*ref, "editorID")}, i18n::Text("Unnamed")),
                            std::format("{} · {}", w::Str(*ref, "editorID", i18n::Text("No EditorID")), PluginLabel(*ref)));
                w::Badge(w::Str(*ref, "category"), w::Tone::Accent);
                if (w::Bool(*ref, "disabled")) {
                    ImGui::SameLine();
                    w::Badge(i18n::Text("Disabled"), w::Tone::Warn);
                }
                if (w::BeginProperties("##refProps")) {
                    w::Property(i18n::Text("Ref FormID"), w::Hex(formID), true);
                    w::Property(i18n::Text("Base FormID"), w::Hex(w::Str(*ref, "baseFormID")), true);
                    w::Property(i18n::Text("Base type"), w::Str(*ref, "type"));
                    w::Property(i18n::Text("Location"), w::Str(*ref, "location"));
                    w::Property(i18n::Text("Mod"), w::Str(*ref, "plugin"));
                    OverrideProperty(*ref);
                    w::EndProperties();
                }
                ImGui::Dummy({0, theme::Px(4)});
                if (w::Primary(i18n::Text("Warp to reference").c_str())) warp(formID);
                ImGui::SameLine();
                if (w::Button(i18n::Text("Copy FormID").c_str())) CopyFormID(formID);
            }
        }
        EndDetail();
    }

    void LeveledLists(UiState& s) {
        const auto view = View(s);
        auto& table = Table(s, req::TableName(s));
        const bool npcs = s.page == Page::LeveledNpcs;
        Header(npcs ? i18n::Text("Leveled NPCs") : i18n::Text("Leveled Items"));
        Paging(s, view, i18n::Text("leveled lists"));
        const auto select = [&](const std::string& formID) {
            table.selected = formID;
            Post("requestLeveledDetails", {{"formID", formID}});
        };
        const auto spawn = [&](const std::string& formID, int count) { Post("spawnLeveled", {{"formID", formID}, {"count", count}}); };
        const auto& rows = w::Arr(view.page, "rows");
        if (BeginList(kDetail)) {
            const std::array columns{
                w::Column{"EditorID", "editorID", 0, true},
                w::Column{"Entries", "entries", 64, true},
                w::Column{"None %", "chanceNone", 64, true},
                w::Column{"FormID", "formID", 92, true},
            };
            ImGui::PushID(s.allPlugins ? "all" : "one");
            const auto events = w::Table("##leveled", WithPluginColumn(s, columns), rows, table, "formID", 36,
                                         [](const nlohmann::json& row, int) { RowCopyButton(row); });
            ImGui::PopID();
            if (events.sortChanged) req::Catalog(s, 0);
            if (events.clicked >= 0) select(table.selected);
            if (events.activated >= 0) spawn(table.selected, 1);
            if (rows.empty()) w::EmptyState(view.meta.loading ? i18n::Text("Loading leveled lists…") : i18n::Text("No matching leveled lists."));
        }
        EndList();
        if (BeginDetail(kDetail)) {
            const auto detailsSnapshot = Model::Get().Get(Channel::LeveledDetails);
            const auto& details = Or(detailsSnapshot);
            if (table.selected.empty()) {
                w::EmptyState(npcs ? "Select a leveled NPC list to see its entries. Double-click a row to spawn one at your level."
                                   : "Select a leveled item list to see its entries. Double-click a row to add one roll to your inventory.");
            } else if (w::Str(details, "formID") != table.selected) {
                w::EmptyState(i18n::Text("Loading entries…"));
            } else {
                const auto formID = w::Str(details, "formID");
                const bool detailNpcs = w::Str(details, "kind") == "Leveled NPC";
                DetailTitle(w::Str(details, "editorID", i18n::Text("No EditorID")), std::format("{} · {}", w::Str(details, "kind"), PluginLabel(details)));
                if (w::BeginProperties("##leveledProps")) {
                    w::Property("FormID", w::Hex(formID), true);
                    OverrideProperty(details);
                    w::Property(i18n::Text("Chance none"), std::format("{}%", w::Str(details, "chanceNone", "0")));
                    if (const auto global = w::Str(details, "chanceGlobal"); !global.empty()) w::Property(i18n::Text("Chance global"), global);
                    w::Property(i18n::Text("Flags"), w::Str(details, "flags", i18n::Text("None")));
                    w::EndProperties();
                }
                if (w::Button(i18n::Text("Copy FormID").c_str())) CopyFormID(formID);
                auto& count = detailNpcs ? s.creatureCount : s.itemCount;
                CountInput("##leveledCount", count, detailNpcs ? 20 : 100);
                ImGui::SameLine();
                if (w::Primary((detailNpcs ? i18n::Text("Spawn at player") : i18n::Text("Add to inventory")).c_str())) spawn(formID, count);
                w::Muted(i18n::Text("The game rolls the list at your current level, as the console does."));

                const auto& entries = w::Arr(details, "entries");
                w::Heading(i18n::Text("Entries"), static_cast<int>(entries.size()));
                if (entries.empty()) w::Muted(i18n::Text("This list has no entries."));
                else if (ImGui::BeginTable("##leveledEntries", 4, ImGuiTableFlags_RowBg | ImGuiTableFlags_SizingStretchProp)) {
                    ImGui::TableSetupColumn(i18n::Text("Level").c_str(), ImGuiTableColumnFlags_WidthFixed, theme::Px(44));
                    ImGui::TableSetupColumn(i18n::Text("Count").c_str(), ImGuiTableColumnFlags_WidthFixed, theme::Px(44));
                    ImGui::TableSetupColumn(i18n::Text("Entry").c_str());
                    ImGui::TableSetupColumn(i18n::Text("Type").c_str(), ImGuiTableColumnFlags_WidthFixed, theme::Px(48));
                    ImGui::TableHeadersRow();
                    int index = 0;
                    for (const auto& entry : entries) {
                        ImGui::PushID(index++);
                        ImGui::TableNextRow();
                        ImGui::TableNextColumn();
                        ImGui::TextUnformatted(w::Str(entry, "level").c_str());
                        ImGui::TableNextColumn();
                        ImGui::TextUnformatted(w::Str(entry, "count").c_str());
                        ImGui::TableNextColumn();
                        const auto label = w::First({w::Str(entry, "name"), w::Str(entry, "editorID"), w::Hex(w::Str(entry, "formID"))}, i18n::Text("(none)"));
                        if (w::Bool(entry, "leveled")) {
                            ImGui::PushStyleColor(ImGuiCol_Text, theme::Accent);
                            if (ImGui::Selectable(label.c_str())) select(w::Str(entry, "formID"));
                            ImGui::PopStyleColor();
                        } else {
                            ImGui::TextUnformatted(label.c_str());
                        }
                        if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal))
                            w::Tooltip(std::format("{} · {} · {}{}", w::Str(entry, "editorID", i18n::Text("No EditorID")), w::Hex(w::Str(entry, "formID")),
                                                   PluginLabel(entry),
                                                   w::Str(entry, "chanceNone", "0") == "0" ? "" : i18n::Format(" · {}% none", w::Str(entry, "chanceNone")))
                                           .c_str());
                        ImGui::TableNextColumn();
                        ImGui::TextUnformatted(w::Str(entry, "type").c_str());
                        ImGui::PopID();
                    }
                    ImGui::EndTable();
                }
            }
        }
        EndDetail();
    }

    void Notes(UiState& s) {
        const auto view = View(s);
        auto& table = Table(s, "notes");
        Header(i18n::Text("Notes"));
        Paging(s, view, i18n::Text("notes"));
        const auto& rows = w::Arr(view.page, "rows");
        if (BeginList(460)) {
            const std::array columns{
                w::Column{"Name", "name"},
                w::Column{"EditorID", "editorID", 0, true},
                w::Column{"Content", "kind", 90},
                w::Column{"FormID", "formID", 92, true},
            };
            ImGui::PushID(s.allPlugins ? "all" : "one");
            const auto events = w::Table("##notes", WithPluginColumn(s, columns), rows, table, "formID", 36, [](const nlohmann::json& row, int) { RowCopyButton(row); });
            ImGui::PopID();
            if (events.sortChanged) req::Catalog(s, 0);
            if (events.clicked >= 0) Post("requestNoteDetails", {{"formID", table.selected}});
            if (rows.empty()) w::EmptyState(view.meta.loading ? i18n::Text("Loading notes…") : i18n::Text("No matching notes, books, or holotapes in this plugin."));
        }
        EndList();
        if (BeginDetail(460)) {
            const auto noteSnapshot = Model::Get().Get(Channel::NoteDetails);
            const auto& note = Or(noteSnapshot);
            if (table.selected.empty()) {
                w::EmptyState(i18n::Text("Select a readable note, book, or holotape to read its content."));
            } else if (w::Str(note, "formID") != table.selected) {
                w::EmptyState(i18n::Text("Loading note content…"));
            } else {
                DetailTitle(w::First({w::Str(note, "name"), w::Str(note, "editorID")}, i18n::Text("Unnamed note")),
                            std::format("{} · {}", w::Str(note, "editorID", i18n::Text("No EditorID")), PluginLabel(note, i18n::Text("Unknown plugin"))));
                const auto& linked = w::Obj(note, "linked");
                if (w::BeginProperties("##noteProps")) {
                    w::Property("FormID", w::Hex(w::Str(note, "formID")), true);
                    OverrideProperty(note);
                    w::Property(i18n::Text("Record"), w::Str(note, "type"));
                    w::Property(i18n::Text("Content type"), w::Str(note, "kind", i18n::Text("Unknown")));
                    if (note.contains("program")) w::Property(i18n::Text("Program"), w::Str(note, "program"));
                    if (!linked.empty()) {
                        w::Property(i18n::Text("Linked form"), w::First({w::Str(linked, "name"), w::Str(linked, "editorID"), w::Str(linked, "formID")}, i18n::Text("Unnamed")));
                        w::Property(i18n::Text("Linked FormID"), w::Hex(w::Str(linked, "formID")), true);
                    }
                    w::EndProperties();
                }
                const auto noteFormID = w::Str(note, "formID");
                if (w::Bool(note, "playable")) {
                    if (w::Primary(i18n::Text("Play").c_str())) Post("playHolotape", {{"formID", noteFormID}});
                    ImGui::SameLine();
                    if (w::Button(i18n::Text("Stop").c_str())) Post("stopHolotape", {{"formID", noteFormID}});
                    ImGui::SameLine();
                }
                if (w::Button(i18n::Text("Add to inventory").c_str())) Post("addItem", {{"formID", noteFormID}, {"count", 1}});
                ImGui::SameLine();
                if (w::Button(i18n::Text("Copy FormID").c_str())) CopyFormID(noteFormID);
                if (const auto kind = w::Str(note, "kind"); kind == "Program" || kind == "Terminal")
                    w::Muted(i18n::Text("Program and terminal holotapes run from the Pip-Boy: add it to your inventory, then play it there."));
                else if (kind == "Scene")
                    w::Muted(i18n::Text("Scene holotapes advance while the game runs: close DevTools to hear the rest."));
                ImGui::Dummy({0, theme::Px(4)});
                auto content = w::Str(note, "content");
                std::string plain;
                for (std::size_t i = 0; i < content.size(); ++i) {
                    if (content[i] == '<') {
                        const auto end = content.find('>', i);
                        if (end == std::string::npos) break;
                        auto tag = content.substr(i + 1, end - i - 1);
                        std::ranges::transform(tag, tag.begin(), [](char c) { return static_cast<char>(std::tolower(static_cast<unsigned char>(c))); });
                        if (tag.starts_with("br") || tag == "p" || tag == "/p") plain += '\n';
                        i = end;
                    } else if (content[i] != '\r') {
                        plain += content[i];
                    }
                }
                if (w::Bool(note, "contentAvailable") && !plain.empty()) {
                    ImGui::PushStyleColor(ImGuiCol_ChildBg, theme::Background);
                    ImGui::BeginChild("##noteText", {0, 0}, ImGuiChildFlags_Borders | ImGuiChildFlags_AlwaysUseWindowPadding);
                    w::Wrapped(plain);
                    ImGui::EndChild();
                    ImGui::PopStyleColor();
                } else {
                    w::Callout(w::Str(note, "unavailableReason", i18n::Text("No readable text is available for this record.")));
                }
            }
        }
        EndDetail();
    }

    void Placement(UiState& s) {
        const auto view = View(s);
        auto& table = Table(s, "placeables");
        Header(i18n::Text("Object Placement"));
        Paging(s, view, i18n::Text("objects"));
        std::string category = i18n::Text("All world objects");
        for (const auto& entry : placement::objectTypes)
            if (s.placementType == entry.type) category = i18n::Text(entry.label);
        ImGui::SetNextItemWidth(theme::Px(220));
        if (ImGui::BeginCombo("##placementType", category.c_str(), ImGuiComboFlags_HeightLarge)) {
            const auto choose = [&](const std::string& label, std::string_view type) {
                if (ImGui::Selectable(label.c_str(), s.placementType == type)) {
                    s.placementType = type;
                    table.selected.clear();
                    req::Catalog(s, 0);
                }
            };
            choose(i18n::Text("All world objects"), "");
            for (const auto& entry : placement::objectTypes) choose(i18n::Text(entry.label), entry.type);
            ImGui::EndCombo();
        }
        w::Muted(i18n::Text("Choose one object to position in the world. Double-click or press Place to start."));
        w::Muted(i18n::Text("Move / look: position · Aim / attack: rotate · Wheel: distance · Alt / Ctrl or D-pad up / down: height"));
        w::Muted(i18n::Text("G / D-pad left: toggle ground snapping · Shift + wheel: height · Activate: place · Cancel: discard"));
        const auto snapshot = Model::Get().Get(Channel::Placement);
        const auto& last = Or(snapshot);
        if (!w::Str(last, "message").empty() && !w::Bool(last, "active")) {
            w::Wrapped(w::Str(last, "message"));
            const auto refID = w::Str(last, "referenceID");
            if (!refID.empty() && w::Button(i18n::Format("Copy placed reference {}", refID).c_str())) CopyFormID(refID);
        }
        const auto& rows = w::Arr(view.page, "rows");
        std::vector<w::Column> columns{
            w::Column{"Name", "name"}, w::Column{"EditorID", "editorID", 0, true}, w::Column{"Type", "type", 70, true},
        };
        if (s.allPlugins) columns.push_back(PluginColumn());
        columns.push_back(w::Column{"FormID", "formID", 92, true});
        const auto place = [](const nlohmann::json& row) { Post("beginObjectPlacement", {{"formID", w::Str(row, "formID")}}); };
        ImGui::PushID(static_cast<int>(columns.size()));
        const auto events = w::Table("##placeables", columns, rows, table, "formID", 108, [&](const nlohmann::json& row, int) {
            RowCopyButton(row);
            ImGui::SameLine();
            if (w::Button(i18n::Text("Place").c_str(), true, {theme::Px(65), 0})) place(row);
        });
        ImGui::PopID();
        if (events.sortChanged) req::Catalog(s, 0);
        if (events.activated >= 0) place(rows[static_cast<std::size_t>(events.activated)]);
        if (rows.empty()) w::EmptyState(view.meta.loading ? i18n::Text("Loading world objects…") : i18n::Text("No matching world objects."));
    }

    void Spawn(UiState& s) {
        // Ammo has its own catalog page; "All" still includes it.
        static constexpr std::array kinds{"spawnAll", "aid", "misc", "keys", "books", "containers", "furniture", "activators", "statics", "spells", "ammo"};
        static constexpr std::array labels{"All", "Aid / Consumables", "Misc Items", "Keys", "Books / Notes",
                                           "Containers", "Furniture", "Activators", "Statics", "Spells", "Ammo"};
        constexpr std::size_t kPickable = kinds.size() - 1;
        const bool ammoPage = s.page == Page::Ammo;
        const std::string_view kind = ammoPage ? "ammo" : std::string_view(s.spawnKind);
        const auto view = View(s);
        auto& table = Table(s, req::TableName(s));
        Header(ammoPage ? i18n::Text("Ammo") : i18n::Text("Spawn Catalog"));
        Paging(s, view, ammoPage ? i18n::Text("ammo") : i18n::Text("forms"));

        if (!ammoPage) {
            int current = 0;
            for (std::size_t i = 0; i < kPickable; ++i)
                if (s.spawnKind == kinds[i]) current = static_cast<int>(i);
            ImGui::AlignTextToFramePadding();
            ImGui::TextUnformatted(i18n::Text("Category").c_str());
            ImGui::SameLine();
            ImGui::SetNextItemWidth(theme::Px(200));
            if (ImGui::BeginCombo("##spawnKind", i18n::Text(labels[static_cast<std::size_t>(current)]).c_str())) {
                for (std::size_t i = 0; i < kPickable; ++i) {
                    if (ImGui::Selectable(i18n::Text(labels[i]).c_str(), static_cast<int>(i) == current) && s.spawnKind != kinds[i]) {
                        s.spawnKind = kinds[i];
                        table.selected.clear();
                        req::Catalog(s, 0);
                    }
                    if (i == 0) ImGui::Separator();
                }
                ImGui::EndCombo();
            }
            ImGui::SameLine(0, theme::Px(24));
        } else {
            ImGui::AlignTextToFramePadding();
        }
        ImGui::TextUnformatted(i18n::Text("Quantity").c_str());
        ImGui::SameLine();
        ImGui::SetNextItemWidth(theme::Px(110));
        if (ImGui::InputInt("##quantity", &s.spawnCount, 1, 10, ImGuiInputTextFlags_EnterReturnsTrue) || ImGui::IsItemDeactivatedAfterEdit()) {
            s.spawnCount = std::clamp(s.spawnCount, 1, 10000);
            Post("setSpawnQuantity", {{"quantity", s.spawnCount}});
        }
        for (const int preset : {1, 10, 100}) {
            ImGui::SameLine(0, theme::Px(4));
            ImGui::PushID(preset);
            if (w::Button(std::to_string(preset).c_str())) {
                s.spawnCount = preset;
                Post("setSpawnQuantity", {{"quantity", preset}});
            }
            ImGui::PopID();
        }
        if (s.allPlugins) {
            ImGui::SameLine(0, theme::Px(24));
            w::Badge(i18n::Text("All plugins"), w::Tone::Accent);
        }

        const auto& rows = w::Arr(view.page, "rows");
        const bool showPlugin = s.allPlugins;
        const auto* selected = Selected(rows, table.selected);
        const bool spell = selected && w::Str(*selected, "action") == "addSpell";
        AddToSelectedActor(table.selected, s.spawnCount, spell || (selected && w::Bool(*selected, "inventoryItem")), {}, 0, spell);
        const auto action = [&](const nlohmann::json& row) {
            Post(w::Str(row, "action", w::Bool(row, "inventoryItem") ? "addItem" : "spawnForm"),
                 {{"formID", w::Str(row, "formID")}, {"count", s.spawnCount}});
        };
        std::vector<w::Column> columns{
            w::Column{"Name", "name"},
            w::Column{"EditorID", "editorID", 0, true},
            w::Column{"Type", "type", 70, true},
        };
        if (kind == "spawnAll")
            columns.insert(columns.begin() + 2, w::Column{"Category", "category", 120, false, true, [](const nlohmann::json& row) {
                               const auto category = w::Str(row, "category");
                               for (std::size_t i = 1; i < kinds.size(); ++i)
                                   if (category == kinds[i]) return i18n::Text(labels[i]);
                               return category;
                           }});
        if (showPlugin) columns.push_back(PluginColumn());
        columns.push_back(w::Column{"FormID", "formID", 92, true});
        // Each column set gets its own table id; ImGui keeps stale widths when the count changes under one id.
        ImGui::PushID(static_cast<int>(columns.size()));
        const auto events = w::Table("##spawn", columns, rows, table, "formID", 128, [&](const nlohmann::json& row, int) {
            const auto formID = w::Str(row, "formID");
            const auto rowKind = w::Str(row, "category", std::string(kind));
            const bool favorite = IsFavorite(formID, rowKind);
            if (w::Icon("fav", icon::Star, (favorite ? i18n::Text("Remove favorite") : i18n::Text("Favorite")).c_str(), favorite))
                Post("toggleFavorite", {{"formID", formID}, {"kind", rowKind}});
            ImGui::SameLine(0, theme::Px(2));
            if (w::Icon("copy", icon::Copy, i18n::Text("Copy FormID").c_str())) CopyFormID(formID);
            ImGui::SameLine(0, theme::Px(4));
            if (w::Button((w::Str(row, "action") == "spawnForm" ? i18n::Text("Place") : i18n::Text("Add")).c_str(), true, {theme::Px(56), 0})) action(row);
        });
        ImGui::PopID();
        if (events.sortChanged) req::Catalog(s, 0);
        if (events.activated >= 0) action(rows[static_cast<std::size_t>(events.activated)]);
        if (rows.empty()) w::EmptyState(view.meta.loading ? i18n::Text("Loading forms…") : i18n::Text("No matching forms."));
    }

    void Environment(UiState& s) {
        const auto view = View(s);
        auto& table = Table(s, "weathers");
        Header(i18n::Text("Weather / Time"));
        Paging(s, view, i18n::Text("weathers"));
        const auto& rows = w::Arr(view.page, "rows");
        if (BeginList(kDetail)) {
            const std::array columns{
                w::Column{"Name", "name", 0, false, true,
                          [](const nlohmann::json& row) { return w::First({w::Str(row, "name"), w::Str(row, "editorID")}, i18n::Text("(unnamed)")); }},
                w::Column{"EditorID", "editorID", 0, true},
                w::Column{"Type", "category", 90},
                w::Column{"FormID", "formID", 92, true},
                w::Column{"State", "state", 76},
            };
            ImGui::PushID(s.allPlugins ? "all" : "one");
            const auto events = w::Table("##weathers", WithPluginColumn(s, columns), rows, table, "formID", 36, [](const nlohmann::json& row, int) { RowCopyButton(row); });
            ImGui::PopID();
            if (events.sortChanged) req::Catalog(s, 0);
            if (events.activated >= 0) Post("forceWeather", {{"formID", table.selected}});
            if (rows.empty()) w::EmptyState(view.meta.loading ? i18n::Text("Loading weathers…") : i18n::Text("No matching weathers."));
        }
        EndList();
        if (BeginDetail(kDetail)) {
            const auto environmentSnapshot = Model::Get().Get(Channel::Environment);
            const auto& environment = Or(environmentSnapshot);
            const auto& weather = w::Obj(environment, "weather");
            const auto& time = w::Obj(environment, "time");
            const auto& current = w::Obj(weather, "current");
            const auto& override = w::Obj(weather, "override");
            const double timeScale = w::Num(time, "timeScale", NAN);
            const bool frozen = std::isfinite(timeScale) && timeScale == 0.0;
            if (!s.timeInputsSeeded && environment.contains("time")) {
                s.gameHour = static_cast<float>(w::Num(time, "hour", 12));
                if (timeScale > 0) s.timeScale = static_cast<float>(timeScale);
                s.timeInputsSeeded = true;
            }
            ImGui::BeginChild("##envScroll", {0, 0});
            DetailTitle(i18n::Text("Weather & Time"), i18n::Text("Changes affect the current game session and save state."));
            w::Badge(w::Bool(weather, "interiorMode") ? i18n::Text("Interior sky") : i18n::Text("Exterior sky"));
            ImGui::SameLine();
            w::Badge(override.contains("formID") ? i18n::Text("Override active") : i18n::Text("Natural weather"), override.contains("formID") ? w::Tone::Warn : w::Tone::Ok);
            if (w::BeginProperties("##envProps")) {
                w::Property(i18n::Text("Current weather"), w::First({w::Str(current, "editorID"), w::Str(current, "name")}, "—"));
                w::Property(i18n::Text("Override"), w::First({w::Str(override, "editorID"), w::Str(override, "name")}, "—"));
                w::Property(i18n::Text("Transition"), w::Number(w::Num(weather, "transitionPercent") * 100, 1) + "%");
                w::Property(i18n::Text("Date"), i18n::Format("Y{} · M{} · D{}", w::Str(time, "year", "—"), w::Str(time, "month", "—"), w::Str(time, "day", "—")));
                w::Property(i18n::Text("Game hour"), w::Number(w::Num(time, "hour", NAN), 2));
                w::Property(i18n::Text("Time scale"), w::Number(timeScale, 2));
                w::EndProperties();
            }
            w::Heading(i18n::Text("Time of day"));
            ImGui::SetNextItemWidth(theme::Px(140));
            ImGui::InputFloat("##hour", &s.gameHour, 0.25F, 1.0F, "%.2f");
            s.gameHour = std::clamp(s.gameHour, 0.0F, 23.99F);
            ImGui::SameLine();
            if (w::Primary(i18n::Text("Set hour").c_str())) Post("setGameHour", {{"hour", s.gameHour}});
            for (const auto& [label, hour] : {std::pair{"Dawn", 6}, {"Noon", 12}, {"Evening", 18}, {"Midnight", 0}}) {
                if (hour != 6) ImGui::SameLine(0, theme::Px(4));
                if (w::Button(i18n::Text(label).c_str())) Post("setGameHour", {{"hour", hour}});
            }
            w::Heading(i18n::Text("Time progression"));
            w::Muted(i18n::Text("20 is the default speed. Use 1 for real-time progression."));
            ImGui::SetNextItemWidth(theme::Px(140));
            ImGui::InputFloat("##timescale", &s.timeScale, 1.0F, 10.0F, "%.2f");
            ImGui::SameLine();
            const bool validScale = s.timeScale > 0.0F && s.timeScale <= 1000.0F;
            if (w::Button(i18n::Text("Apply").c_str(), validScale)) Post("setTimeScale", {{"timeScale", s.timeScale}});
            if (frozen ? w::Primary(i18n::Text("Resume time").c_str()) : w::Danger(i18n::Text("Freeze time").c_str()))
                Post("setTimeScale", {{"timeScale", frozen ? (validScale ? s.timeScale : 20.0F) : 0.0F}});

            w::Heading(i18n::Text("Selected weather"));
            if (const auto* selected = Selected(rows, table.selected)) {
                const auto formID = w::Str(*selected, "formID");
                w::Muted(std::format("{} · {}", w::First({w::Str(*selected, "editorID"), w::Str(*selected, "name")}, i18n::Text("Unnamed weather")),
                                     PluginLabel(*selected)));
                w::Badge(w::Str(*selected, "category"), w::Tone::Accent);
                if (w::Bool(*selected, "current")) {
                    ImGui::SameLine();
                    w::Badge(i18n::Text("Current"), w::Tone::Ok);
                }
                if (w::Bool(*selected, "override")) {
                    ImGui::SameLine();
                    w::Badge(i18n::Text("Override"), w::Tone::Warn);
                }
                if (w::Primary(i18n::Text("Force weather").c_str())) Post("forceWeather", {{"formID", formID}});
                ImGui::SameLine();
                if (w::Button(i18n::Text("Copy FormID").c_str())) CopyFormID(formID);
                ImGui::SameLine();
                FavoriteButton(formID, "weathers");
            } else {
                w::Muted(i18n::Text("Select a weather in the list to force it. Double-click forces it immediately."));
            }
            ImGui::Dummy({0, theme::Px(4)});
            if (w::Button(i18n::Text("Release weather override").c_str(), override.contains("formID"))) Post("releaseWeatherOverride");
            ImGui::EndChild();
        }
        EndDetail();
    }

    void ActorValues(UiState& s) {
        const auto view = View(s);
        auto& table = Table(s, "actorValues");
        Header(i18n::Text("Player Values"));
        Paging(s, view, i18n::Text("values"));
        const auto& rows = w::Arr(view.page, "rows");
        if (BeginList(kDetail)) {
            const std::array columns{
                w::Column{"EditorID", "editorID", 0, true, true,
                          [](const nlohmann::json& row) { return w::First({w::Str(row, "editorID"), w::Str(row, "name")}, i18n::Text("(unnamed)")); }},
                w::Column{"Type", "type", 110},
                w::Column{"Base", "baseValue", 90, true, true, [](const nlohmann::json& row) { return w::Number(w::Num(row, "baseValue", NAN)); }},
                w::Column{"Current", "currentValue", 90, true, true,
                          [](const nlohmann::json& row) { return w::Number(w::Num(row, "currentValue", NAN)); }},
                w::Column{"FormID", "formID", 92, true},
            };
            ImGui::PushID(s.allPlugins ? "all" : "one");
            const auto events = w::Table("##actorValues", WithPluginColumn(s, columns), rows, table, "formID", 36, [](const nlohmann::json& row, int) { RowCopyButton(row); });
            ImGui::PopID();
            if (events.sortChanged) req::Catalog(s, 0);
            if (rows.empty()) w::EmptyState(view.meta.loading ? i18n::Text("Reading the player's actor values…") : i18n::Text("No matching actor values."));
        }
        EndList();
        if (BeginDetail(kDetail)) {
            const auto* value = Selected(rows, table.selected);
            if (!value) {
                w::EmptyState(i18n::Text("Select an actor value to inspect or set it on the player."));
            } else {
                const auto formID = w::Str(*value, "formID");
                if (s.actorValueFor != formID) {
                    s.actorValueFor = formID;
                    s.actorValueInput = w::Num(*value, "baseValue");
                }
                DetailTitle(w::First({w::Str(*value, "editorID"), w::Str(*value, "name")}, i18n::Text("Unnamed actor value")),
                            std::format("{} · {}", w::Str(*value, "name", i18n::Text("No display name")), PluginLabel(*value)));
                w::Badge(w::Str(*value, "type"), w::Tone::Accent);
                if (w::Bool(*value, "derived")) {
                    ImGui::SameLine();
                    w::Badge(i18n::Text("Derived"), w::Tone::Warn);
                }
                if (w::Bool(*value, "enumeration")) {
                    ImGui::SameLine();
                    w::Badge(i18n::Text("Enumeration"));
                }
                if (!w::Bool(*value, "scriptWritable", true)) {
                    ImGui::SameLine();
                    w::Badge(i18n::Text("No Script ModAV"), w::Tone::Warn);
                }
                if (w::BeginProperties("##avProps")) {
                    w::Property("FormID", w::Hex(formID), true);
                    OverrideProperty(*value);
                    w::Property(i18n::Text("Base value"), w::Number(w::Num(*value, "baseValue", NAN)), true);
                    w::Property(i18n::Text("Permanent value"), w::Number(w::Num(*value, "permanentValue", NAN)), true);
                    w::Property(i18n::Text("Current value"), w::Number(w::Num(*value, "currentValue", NAN)), true);
                    w::Property(i18n::Text("Default value"), w::Number(w::Num(*value, "defaultValue", NAN)), true);
                    w::Property(i18n::Text("Flags"), std::format("0x{:X}", static_cast<std::uint32_t>(w::Num(*value, "flags"))), true);
                    w::EndProperties();
                }
                w::Callout(i18n::Text("Set Value changes the player's base value, like player.setav. Modifiers remain; derived values may be recalculated by the game."));
                ImGui::SetNextItemWidth(theme::Px(140));
                ImGui::InputDouble("##avValue", &s.actorValueInput, 1.0, 10.0, "%.3f");
                ImGui::SameLine();
                if (w::Primary(i18n::Text("Set player value").c_str())) Post("setActorValue", {{"formID", formID}, {"value", s.actorValueInput}});
                ImGui::SameLine();
                if (w::Button(i18n::Text("Copy FormID").c_str())) CopyFormID(formID);
            }
        }
        EndDetail();
    }

    void Locations(UiState& s) {
        const auto view = View(s);
        auto& table = Table(s, "locations");
        Header(i18n::Text("Cells / Worlds"));
        Paging(s, view, i18n::Text("locations"));

        const auto catalogsSnapshot = Model::Get().Get(Channel::Catalogs);
        const auto& catalogs = Or(catalogsSnapshot);
        nlohmann::json counts = nlohmann::json::object();
        for (const auto& plugin : w::Arr(catalogs, "plugins"))
            if (w::Str(plugin, "name") == s.plugin) counts = w::Obj(plugin, "counts");
        const std::array<std::string, 3> kinds{"worldspaces", "interiors", "exteriorCells"};
        const std::array<std::string, 3> labels{i18n::Format("Worldspaces  {}", Thousands(w::Num(counts, "worldspaces"))),
                                                i18n::Format("Interiors  {}", Thousands(w::Num(counts, "interiors"))),
                                                i18n::Format("Exterior cells  {}", Thousands(w::Num(counts, "exteriorCells")))};
        const std::array<const char*, 3> labelPointers{labels[0].c_str(), labels[1].c_str(), labels[2].c_str()};
        int current = 0;
        for (int i = 0; i < 3; ++i)
            if (s.locationKind == kinds[static_cast<std::size_t>(i)]) current = i;
        if (const int clicked = w::Segmented("##locationKind", labelPointers, current); clicked >= 0 && clicked != current) {
            s.locationKind = kinds[static_cast<std::size_t>(clicked)];
            req::Catalog(s, 0);
        }
        if (s.locationKind == "exteriorCells") {
            ImGui::SameLine(0, theme::Px(24));
            ImGui::AlignTextToFramePadding();
            ImGui::TextUnformatted(i18n::Text("Grid").c_str());
            bool changed = false;
            for (auto* buffer : {s.gridX, s.gridY}) {
                ImGui::SameLine();
                ImGui::SetNextItemWidth(theme::Px(64));
                ImGui::PushID(buffer);
                changed |= ImGui::InputTextWithHint("##grid", buffer == s.gridX ? "X" : "Y", buffer, sizeof(s.gridX),
                                                    ImGuiInputTextFlags_CharsDecimal);
                ImGui::PopID();
            }
            ImGui::SameLine();
            if (w::Button(i18n::Text("Clear").c_str())) {
                s.gridX[0] = s.gridY[0] = '\0';
                changed = true;
            }
            if (changed) req::Catalog(s, 0);
        }

        const auto& currentLocation = w::Obj(view.page, "current");
        const auto& cell = w::Obj(currentLocation, "cell");
        const auto& world = w::Obj(currentLocation, "worldspace");
        w::Muted(i18n::Format("You are in {} ({})  ·  {} ({})", w::First({w::Str(cell, "name"), w::Str(cell, "editorID")}, "—"),
                             w::Hex(w::Str(cell, "formID")), w::First({w::Str(world, "name"), w::Str(world, "editorID")}, i18n::Text("Interior")),
                             w::Hex(w::Str(world, "formID"))));

        const auto& rows = w::Arr(view.page, "rows");
        const auto travel = [&](const nlohmann::json& row) {
            if (!w::Bool(row, "teleportable")) return;
            if (s.locationKind == "exteriorCells") {
                Post("teleportExteriorCell", {{"formID", w::Str(row, "formID")},
                                              {"worldspaceFormID", w::Str(row, "worldspaceFormID")},
                                              {"gridX", static_cast<int>(w::Num(row, "gridX"))},
                                              {"gridY", static_cast<int>(w::Num(row, "gridY"))}});
            } else {
                Post(s.locationKind == "interiors" ? "teleportInteriorCell" : "teleportWorldspace", {{"formID", w::Str(row, "formID")}});
            }
        };
        const std::array columns{
            w::Column{"Name", "name", 0, false, true,
                      [](const nlohmann::json& row) { return w::First({w::Str(row, "name"), w::Str(row, "editorID")}, i18n::Text("(unnamed)")); }},
            w::Column{"Context", "context", 0, true},
            w::Column{"X", "gridX", 60, true},
            w::Column{"Y", "gridY", 60, true},
            w::Column{"FormID", "formID", 92, true},
        };
        const auto kind = s.locationKind;
        ImGui::PushID(s.allPlugins ? "all" : "one");
        const auto events = w::Table("##locations", WithPluginColumn(s, columns), rows, table, "locationKey", 132, [&](const nlohmann::json& row, int) {
            const auto formID = w::Str(row, "formID");
            const bool favorite = !formID.empty() && IsFavorite(formID, kind);
            if (w::Icon("fav", icon::Star, i18n::Text("Favorite").c_str(), favorite, !formID.empty())) Post("toggleFavorite", {{"formID", formID}, {"kind", kind}});
            ImGui::SameLine(0, theme::Px(2));
            if (w::Icon("copy", icon::Copy, i18n::Text("Copy FormID").c_str(), false, !formID.empty())) CopyFormID(formID);
            ImGui::SameLine(0, theme::Px(4));
            if (w::Button(i18n::Text("Travel").c_str(), w::Bool(row, "teleportable"), {theme::Px(60), 0})) travel(row);
        });
        ImGui::PopID();
        if (events.sortChanged) req::Catalog(s, 0);
        if (events.activated >= 0) travel(rows[static_cast<std::size_t>(events.activated)]);
        if (rows.empty()) w::EmptyState(view.meta.loading ? i18n::Text("Building the location catalog…") : i18n::Text("No matching locations."));
    }
}
