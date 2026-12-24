#include "ui/Pages.h"

#include "ui/Post.h"
#include "ui/Requests.h"
#include "ui/UiText.h"

#include <algorithm>
#include <array>
#include <cctype>
#include <format>
#include <functional>
#include <unordered_map>
#include <unordered_set>

namespace fusiontools::ui::pages {
    namespace {
        constexpr float kDetail = 420.0F;

        std::string Lower(std::string text) {
            std::ranges::transform(text, text.begin(), [](char c) { return static_cast<char>(std::tolower(static_cast<unsigned char>(c))); });
            return text;
        }

        bool Matches(const nlohmann::json& row, const std::string& query, std::initializer_list<const char*> keys) {
            return MatchesSearchTerms(query, [&](std::string_view term) {
                return std::ranges::any_of(keys, [&](const char* key) { return Lower(w::Str(row, key)).contains(term); });
            });
        }

        void Subtitle(const std::string& title, const std::string& subtitle) {
            w::Title(title);
            w::Muted(subtitle);
            ImGui::Dummy({0, 4});
        }

        // Rebuilt only when the snapshot or the search changes: the tree can hold thousands of nodes.
        struct StoryIndex {
            JsonPtr snapshot;
            std::string query;
            std::unordered_map<std::string, const nlohmann::json*> byID;
            std::unordered_map<const nlohmann::json*, const nlohmann::json*> questNode;
            std::unordered_set<const nlohmann::json*> visible;
        };

        bool IndexNode(StoryIndex& index, const nlohmann::json& node) {
            index.byID.try_emplace(w::Str(node, "formID"), &node);
            bool any = Matches(node, index.query, {"editorID", "event"});
            for (const auto& quest : w::Arr(node, "quests")) {
                index.byID.try_emplace(w::Str(quest, "formID"), &quest);
                index.questNode.try_emplace(&quest, &node);
                if (Matches(quest, index.query, {"editorID", "name"})) {
                    index.visible.insert(&quest);
                    any = true;
                }
            }
            for (const auto& child : w::Arr(node, "children")) any = IndexNode(index, child) || any;
            if (any) index.visible.insert(&node);
            return any;
        }

        void QuestButtons(const std::string& formID, bool running, bool eventScoped) {
            if (w::Primary((running ? i18n::Text("Running") : i18n::Text("Start quest")).c_str(), !running && !eventScoped)) Post("forceStartQuest", {{"formID", formID}});
            ImGui::SameLine();
            if (w::Button(i18n::Text("Stop").c_str(), running)) Post("stopQuest", {{"formID", formID}, {"confirmed", true}});
            ImGui::SameLine();
            if (w::Button(i18n::Text("Copy FormID").c_str())) CopyFormID(formID);
            if (eventScoped && !running)
                w::Callout(i18n::Text("Event-scoped: it fills its aliases from the story event that starts it, so it cannot be started directly. Fire a nearby encounter trigger of its type, or send its event.").c_str());
        }
    }

    void StoryManager(UiState& s) {
        const auto snapshot = Model::Get().Get(Channel::StoryManager);
        const auto& tree = Or(snapshot);
        auto& table = Table(s, "storyManager");
        const auto& events = w::Arr(tree, "events");
        Header(i18n::Text("Story Manager"), i18n::Format("{} events", events.size()));
        if (w::Button(i18n::Text("Refresh").c_str())) Post("requestStoryManager");
        ImGui::SameLine();
        w::Muted(i18n::Text("Search matches node and quest EditorIDs and quest names."));

        static StoryIndex index;
        const auto query = Lower(req::Query(s));
        const bool rebuilt = index.snapshot != snapshot || index.query != query;
        if (rebuilt) {
            index = {snapshot, query, {}, {}, {}};
            for (const auto& event : events) IndexNode(index, event);
        }

        if (BeginList(kDetail)) {
            if (events.empty()) w::EmptyState(snapshot ? i18n::Text("No story manager events are loaded.") : i18n::Text("Loading the story manager…"));
            std::function<void(const nlohmann::json&)> draw = [&](const nlohmann::json& node) {
                if (!query.empty() && !index.visible.contains(&node)) return;
                const auto formID = w::Str(node, "formID");
                const auto& quests = w::Arr(node, "quests");
                const auto& children = w::Arr(node, "children");
                const bool isEvent = w::Str(node, "type") == "Event";
                const auto label = isEvent ? std::format("{}  ·  {}", w::Str(node, "event", i18n::Text("Event").c_str()), w::Str(node, "editorID"))
                                           : std::format("{}  ({})", w::First({w::Str(node, "editorID")}, w::Hex(formID)), w::Str(node, "type"));
                ImGuiTreeNodeFlags flags = ImGuiTreeNodeFlags_OpenOnArrow | ImGuiTreeNodeFlags_OpenOnDoubleClick | ImGuiTreeNodeFlags_SpanAvailWidth;
                if (children.empty() && quests.empty()) flags |= ImGuiTreeNodeFlags_Leaf;
                if (table.selected == formID) flags |= ImGuiTreeNodeFlags_Selected;
                if (rebuilt && !query.empty()) ImGui::SetNextItemOpen(true);
                const bool open = ImGui::TreeNodeEx(formID.c_str(), flags, "%s", label.c_str());
                if ((ImGui::IsItemClicked() && !ImGui::IsItemToggledOpen()) || (ImGui::IsItemFocused() && ImGui::GetIO().NavVisible))
                    table.selected = formID;
                if (!open) return;
                for (const auto& child : children) draw(child);
                for (const auto& quest : quests) {
                    if (!query.empty() && !index.visible.contains(&quest)) continue;
                    const auto questID = w::Str(quest, "formID");
                    ImGuiTreeNodeFlags questFlags = ImGuiTreeNodeFlags_Leaf | ImGuiTreeNodeFlags_NoTreePushOnOpen | ImGuiTreeNodeFlags_SpanAvailWidth;
                    if (table.selected == questID) questFlags |= ImGuiTreeNodeFlags_Selected;
                    const bool running = w::Bool(quest, "running");
                    if (running) ImGui::PushStyleColor(ImGuiCol_Text, theme::Ok);
                    ImGui::TreeNodeEx((formID + questID).c_str(), questFlags, "%s  %s", running ? "\xE2\x97\x8F" : "\xE2\x97\x8B",
                                      w::First({w::Str(quest, "name"), w::Str(quest, "editorID")}, w::Hex(questID)).c_str());
                    if (running) ImGui::PopStyleColor();
                    if (ImGui::IsItemClicked() || (ImGui::IsItemFocused() && ImGui::GetIO().NavVisible)) table.selected = questID;
                }
                ImGui::TreePop();
            };
            for (const auto& event : events) draw(event);
        }
        EndList();

        if (BeginDetail(kDetail)) {
            const auto found = index.byID.find(table.selected);
            if (found == index.byID.end()) {
                w::EmptyState(i18n::Text("Select an event, branch, quest node or quest. Events branch into quest nodes, and quest nodes start their quests when their conditions pass."));
            } else if (const auto& item = *found->second; item.contains("type")) {
                const auto formID = w::Str(item, "formID");
                const auto type = w::Str(item, "type");
                Subtitle(w::First({w::Str(item, "editorID")}, w::Hex(formID)), std::format("{} · {}", type, PluginLabel(item)));
                if (w::BeginProperties("##storyNode")) {
                    w::Property("FormID", w::Hex(formID), true);
                    OverrideProperty(item);
                    if (type == "Event") w::Property(i18n::Text("Event").c_str(), w::Str(item, "event"));
                    w::Property(i18n::Text("Flags").c_str(), w::Str(item, "flags"), true);
                    w::Property(i18n::Text("Conditions").c_str(), w::Bool(item, "hasConditions") ? i18n::Text("Yes") : i18n::Text("None"));
                    w::Property(i18n::Text("Quests started").c_str(), w::Str(item, "questsStarted"));
                    w::Property(i18n::Text("Max concurrent").c_str(), w::Str(item, "maxQuests"));
                    if (type == "Quest node") w::Property(i18n::Text("Quests to start").c_str(), w::Str(item, "questsToStart"));
                    w::EndProperties();
                }
                if (w::Button(i18n::Text("Copy FormID").c_str())) CopyFormID(formID);
                if (type == "Quest node") {
                    ImGui::SameLine();
                    if (w::Primary(i18n::Text("Start all quests").c_str())) Post("startStoryNodeQuests", {{"formID", formID}});
                    w::Muted(i18n::Text("Starts each quest directly, skipping the node's conditions and the event that normally fills its aliases."));
                    w::Heading(i18n::Text("Quests"), static_cast<int>(w::Arr(item, "quests").size()));
                    for (const auto& quest : w::Arr(item, "quests")) {
                        ImGui::PushID(w::Str(quest, "formID").c_str());
                        if (ImGui::Selectable(std::format("{} {}", w::Bool(quest, "running") ? "\xE2\x97\x8F" : "\xE2\x97\x8B",
                                                          w::First({w::Str(quest, "name"), w::Str(quest, "editorID")}, i18n::Text("Quest").c_str())).c_str()))
                            table.selected = w::Str(quest, "formID");
                        ImGui::PopID();
                    }
                } else if (w::Bool(item, "scriptEvent")) {
                    static char keyword[128]{};
                    w::Heading(i18n::Text("Send script event"));
                    ImGui::SetNextItemWidth(-1);
                    ImGui::InputTextWithHint("##storyKeyword", i18n::Text("Keyword EditorID or FormID").c_str(), keyword, sizeof(keyword));
                    if (w::Primary(i18n::Text("Send event").c_str(), keyword[0] != '\0')) Post("sendScriptStoryEvent", {{"keyword", keyword}});
                    w::Muted(i18n::Text("Sent like Keyword.SendStoryEvent from your location, with you as Ref1. Branches that test other event data will not pass."));
                }
            } else {
                const auto formID = w::Str(item, "formID");
                const auto node = index.questNode.find(&item);
                Subtitle(w::First({w::Str(item, "name"), w::Str(item, "editorID")}, i18n::Text("Quest").c_str()),
                         std::format("{} · {}", w::Str(item, "editorID"), PluginLabel(item)));
                if (w::BeginProperties("##storyQuest")) {
                    w::Property("FormID", w::Hex(formID), true);
                    OverrideProperty(item);
                    w::Property(i18n::Text("Status").c_str(), w::Bool(item, "running") ? i18n::Text("Running") : i18n::Text("Stopped"));
                    w::Property(i18n::Text("Stage").c_str(), w::Str(item, "stage"));
                    if (node != index.questNode.end()) w::Property(i18n::Text("Quest node").c_str(), w::Str(*node->second, "editorID"));
                    w::EndProperties();
                }
                QuestButtons(formID, w::Bool(item, "running"), w::Bool(item, "eventScoped"));
            }
        }
        EndDetail();
    }

    void RandomEncounters(UiState& s) {
        const auto snapshot = Model::Get().Get(Channel::RandomEncounters);
        const auto& data = Or(snapshot);
        static int view = 0;
        auto& table = Table(s, view == 0 ? "encounterQuests" : "encounterTriggers");
        Header(i18n::Text("Random Encounters"));
        if (w::Button(i18n::Text("Refresh").c_str())) Post("requestRandomEncounters");
        ImGui::SameLine();
        const std::array<const char*, 2> labels{"Encounter quests", "Nearby triggers"};
        if (const int clicked = w::Segmented("##encounterView", labels, view); clicked >= 0) view = clicked;

        const auto query = Lower(req::Query(s));
        const auto& source = w::Arr(data, view == 0 ? "quests" : "triggers");
        nlohmann::json rows = nlohmann::json::array();
        for (const auto& row : source)
            if (view == 0 ? Matches(row, query, {"name", "editorID", "node", "plugin", "lastOverride"}) : Matches(row, query, {"type", "location", "plugin", "lastOverride"}))
                rows.push_back(row);
        const auto key = table.sortKey;
        std::stable_sort(rows.begin(), rows.end(), [&](const nlohmann::json& a, const nlohmann::json& b) {
            const auto& left = a.contains(key) ? a[key] : nlohmann::json{};
            const auto& right = b.contains(key) ? b[key] : nlohmann::json{};
            return table.ascending ? left < right : right < left;
        });
        const auto warp = [&](const std::string& formID) {
            Post("warpToReference", {{"formID", formID}});
            s.closeRequested = true;
        };

        if (BeginList(kDetail)) {
            if (view == 0) {
                const std::array columns{
                    w::Column{"Name", "name", 0, false, true,
                              [](const nlohmann::json& row) { return w::First({w::Str(row, "name"), w::Str(row, "editorID")}, i18n::Text("(unnamed)").c_str()); }},
                    w::Column{"EditorID", "editorID", 0, true},
                    w::Column{"Quest node", "node", 0},
                    w::Column{"Status", "status", 72},
                    PluginColumn(),
                };
                const auto events = w::Table("##encounterQuests", columns, rows, table);
                if (events.activated >= 0) Post("forceStartQuest", {{"formID", table.selected}});
                if (rows.empty())
                    w::EmptyState(!snapshot ? i18n::Text("Loading…") : w::Str(data, "error").empty() ? i18n::Text("No quests with REScript match.") : w::Str(data, "error"));
            } else {
                const std::array columns{
                    w::Column{"Encounter type", "type", 0, true},
                    w::Column{"Location", "location", 0},
                    w::Column{"Distance", "distance", 80, true},
                    w::Column{"Ref FormID", "formID", 92, true},
                };
                const auto events = w::Table("##encounterTriggers", columns, rows, table);
                if (events.activated >= 0) Post("fireEncounterTrigger", {{"formID", table.selected}});
                if (rows.empty())
                    w::EmptyState(!snapshot ? i18n::Text("Loading…")
                                            : i18n::Text("No encounter triggers in the loaded cells. Triggers exist only near you: travel, then Refresh."));
            }
        }
        EndList();

        if (BeginDetail(kDetail)) {
            const auto selected = std::ranges::find_if(source, [&](const nlohmann::json& row) { return w::Str(row, "formID") == table.selected; });
            if (selected == source.end()) {
                w::EmptyState(view == 0 ? i18n::Text("Random encounters are quests with REScript, from any plugin. Placed encounter triggers start them through the story manager.")
                                        : i18n::Text("Encounter triggers in the loaded cells. Firing one runs its own StartEncounter, the way walking into it does."));
            } else if (view == 0) {
                const auto& quest = *selected;
                const auto formID = w::Str(quest, "formID");
                Subtitle(w::First({w::Str(quest, "name"), w::Str(quest, "editorID")}, i18n::Text("Encounter").c_str()),
                         std::format("{} · {}", w::Str(quest, "editorID"), PluginLabel(quest)));
                if (w::BeginProperties("##encounterQuest")) {
                    w::Property("FormID", w::Hex(formID), true);
                    OverrideProperty(quest);
                    w::Property(i18n::Text("Quest node").c_str(), w::Str(quest, "node", i18n::Text("None").c_str()));
                    w::Property(i18n::Text("Status").c_str(), w::Str(quest, "status"));
                    w::Property(i18n::Text("Stage").c_str(), w::Str(quest, "stage"));
                    w::EndProperties();
                }
                QuestButtons(formID, w::Bool(quest, "running"), w::Bool(quest, "eventScoped"));
            } else {
                const auto& trigger = *selected;
                const auto formID = w::Str(trigger, "formID");
                Subtitle(w::Str(trigger, "type"), i18n::Format("{} · {} units away", w::Str(trigger, "location", i18n::Text("Unknown location").c_str()),
                                                             w::Str(trigger, "distance")));
                if (w::BeginProperties("##encounterTrigger")) {
                    w::Property("Ref FormID", w::Hex(formID), true);
                    w::Property(i18n::Text("Plugin").c_str(), w::Str(trigger, "plugin"));
                    OverrideProperty(trigger);
                    if (w::Bool(trigger, "disabled")) w::Property(i18n::Text("State").c_str(), i18n::Text("Disabled").c_str());
                    w::EndProperties();
                }
                if (w::Primary(i18n::Text("Fire encounter").c_str())) Post("fireEncounterTrigger", {{"formID", formID}});
                ImGui::SameLine();
                if (w::Button(i18n::Text("Warp to trigger").c_str())) warp(formID);
                ImGui::SameLine();
                if (w::Button(i18n::Text("Copy FormID").c_str())) CopyFormID(formID);
                w::Muted(i18n::Text("A trigger only starts an encounter when the story manager finds one that fits; the Papyrus log says why not."));
            }
        }
        EndDetail();
    }
}
