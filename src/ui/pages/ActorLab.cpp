#include "ui/Pages.h"
#include "ui/Post.h"
#include "ui/Requests.h"
#include "ui/UiText.h"
#include "ActorLabModel.h"

#include <algorithm>
#include <array>
#include <cstdio>
#include <format>

namespace fusiontools::ui::pages {
    namespace {
        using Json = nlohmann::json;

        void CopyData(const char* label, const Json& value) {
            if (w::Button(label, !value.is_null())) Post("copyText", {{"text", value.is_string() ? value.get<std::string>() : value.dump(2, ' ', false, Json::error_handler_t::replace)}});
        }

        void DataTree(const char* label, const Json& data) {
            ImGui::PushID(label);
            if (data.is_object() || data.is_array()) {
                const bool open = ImGui::TreeNode("data", "%s (%zu)", label, data.size());
                ImGui::SameLine();
                CopyData(i18n::Text("Copy").c_str(), data);
                if (open) {
                    for (const auto& [key, value] : data.items()) DataTree(key.c_str(), value);
                    ImGui::TreePop();
                }
            } else {
                CopyData(i18n::Text("Copy").c_str(), data);
                ImGui::SameLine();
                w::Wrapped(std::string(label) + ": " + (data.is_string() ? data.get<std::string>() : data.dump(-1, ' ', false, Json::error_handler_t::replace)));
            }
            ImGui::PopID();
        }

        void Act(const Json& report, const char* operation, Json fields = Json::object()) {
            fields["targetID"] = w::Str(report, "targetID");
            fields["operation"] = operation;
            Post("actorLabAction", std::move(fields));
        }

        template<std::size_t N> void Input(const char* id, const char* hint, char (&buffer)[N], float width = 220) {
            ImGui::SetNextItemWidth(theme::Px(width));
            ImGui::InputTextWithHint(id, hint, buffer, N);
        }

        template<std::size_t N> void SetText(char (&buffer)[N], std::string_view text) {
            const auto size = std::min(text.size(), N - 1);
            std::copy_n(text.data(), size, buffer);
            buffer[size] = '\0';
        }

        std::string Name(const Json& data) { return w::First({w::Str(data, "name"), w::Str(data, "editorID"), w::Str(data, "formID")}, "None"); }

        void Trace(UiState& s, const Json& report, std::string_view kind, const char* tableID) {
            auto rows = Json::array();
            for (const auto& event : w::Arr(report, "events")) {
                if (!kind.empty() && w::Str(event, "kind") != kind) continue;
                if (w::Matches(event, req::Query(s))) rows.push_back(event);
            }
            CopyData(i18n::Text("Copy displayed events").c_str(), rows);
            ImGui::SameLine();
            w::Muted(i18n::Format("{} events · {} older events dropped", rows.size(), w::Str(report, "droppedEvents", "0")));
            const std::array columns{
                w::Column{"#", "sequence", 60}, w::Column{"Time (ms)", "timeMs", 100}, w::Column{"Kind", "kind", 155},
                w::Column{"Details", "data", 0, false, true, [](const Json& row) { return w::Obj(row, "data").dump(-1, ' ', false, Json::error_handler_t::replace); }},
            };
            auto& table = Table(s, tableID);
            ImGui::BeginChild("##events", {0, ImGui::GetContentRegionAvail().y * 0.58F});
            w::Table(tableID, columns, rows, table, "sequence", 64, [](const Json& row, int) { CopyData(i18n::Text("Copy").c_str(), row); });
            ImGui::EndChild();
            for (const auto& row : rows) if (w::Str(row, "sequence") == table.selected) {
                CopyData(i18n::Text("Copy selected event").c_str(), row);
                DataTree(i18n::Text("Event").c_str(), row);
                break;
            }
        }

        void Variables(UiState& s, const Json& report) {
            Input("##variableName", i18n::Text("Animation variable name").c_str(), s.labVariable);
            ImGui::SameLine();
            constexpr std::array types{"bool", "int", "float"};
            ImGui::SetNextItemWidth(theme::Px(90));
            ImGui::Combo("##variableType", &s.labVariableType, types.data(), static_cast<int>(types.size()));
            ImGui::SameLine();
            if (w::Button(i18n::Text("Watch").c_str(), s.labVariable[0] != '\0')) Act(report, "watchVariable", {{"name", s.labVariable}, {"type", types[s.labVariableType]}});
            ImGui::SameLine();
            CopyData(i18n::Text("Copy variables").c_str(), w::Arr(report, "variables"));
            w::Wrapped(i18n::Text("Watch up to 32 typed variables. Graphs retain 120 samples; Restore uses the value before your first edit."), theme::Muted);
            for (const auto& variable : w::Arr(report, "variables")) {
                const auto name = w::Str(variable, "name");
                if (!w::Matches(variable, req::Query(s))) continue;
                ImGui::PushID(name.c_str());
                const auto value = variable.value("value", Json());
                const auto text = std::format("{} ({}) = {}", name, w::Str(variable, "type"), value.dump(-1, ' ', false, Json::error_handler_t::replace));
                const bool changed = w::Bool(variable, "changed");
                if (changed) ImGui::PushStyleColor(ImGuiCol_Text, theme::Warn);
                const bool open = ImGui::CollapsingHeader((text + "###variable").c_str(), ImGuiTreeNodeFlags_DefaultOpen);
                if (changed) ImGui::PopStyleColor();
                if (open) {
                    const auto editKey = w::Str(report, "targetID") + "|" + name;
                    auto [found, inserted] = s.labVariableEdits.try_emplace(editKey, value.dump(-1, ' ', false, Json::error_handler_t::replace));
                    char input[64]{};
                    SetText(input, found->second);
                    Input("##value", i18n::Text("New value").c_str(), input, 150);
                    found->second = input;
                    const auto parsed = Json::parse(input, nullptr, false);
                    ImGui::SameLine();
                    if (w::Button(i18n::Text("Set").c_str(), !parsed.is_discarded() && !value.is_null() && actorlab::GraphValueValid(w::Str(variable, "type"), parsed))) Act(report, "setVariable", {{"name", name}, {"value", parsed}});
                    ImGui::SameLine();
                    if (w::Button(i18n::Text("Restore").c_str(), variable.contains("original") && !variable["original"].is_null())) Act(report, "restoreVariable", {{"name", name}});
                    ImGui::SameLine();
                    if (w::Button(i18n::Text("Remove watch").c_str())) Act(report, "unwatchVariable", {{"name", name}});
                    ImGui::SameLine(); CopyData(i18n::Text("Copy value").c_str(), value);
                    ImGui::SameLine(); CopyData(i18n::Text("Copy watch").c_str(), variable);
                    std::vector<float> history;
                    for (const auto& sample : w::Arr(variable, "history")) if (sample.is_number()) history.push_back(sample.get<float>());
                    if (!history.empty()) ImGui::PlotLines("##history", history.data(), static_cast<int>(history.size()), 0, nullptr, FLT_MAX, FLT_MAX, {0, theme::Px(50)});
                }
                ImGui::PopID();
            }
        }

        void Mods(UiState& s, const Json& report) {
            if (w::Button(i18n::Text("Refresh inventory").c_str())) Act(report, "inventory");
            ImGui::SameLine(); CopyData(i18n::Text("Copy inventory").c_str(), w::Obj(report, "inventory"));
            const auto& rows = w::Arr(w::Obj(report, "inventory"), "inventory");
            auto& selection = Table(s, "labInventory").selected;
            const Json* selected = nullptr;
            for (const auto& row : rows) if (w::Str(row, "key") == selection) selected = &row;
            ImGui::SetNextItemWidth(theme::Px(430));
            const auto preview = selected ? Name(*selected) : i18n::Text("Select weapon or armor");
            if (ImGui::BeginCombo((i18n::Text("Inventory stack") + "###inventoryStack").c_str(), preview.c_str())) {
                for (const auto& row : rows) {
                    const auto type = w::Str(row, "type");
                    if (type != "WEAP" && type != "ARMO") continue;
                    const auto key = w::Str(row, "key");
                    const auto label = i18n::Format("{} · {} · stack {}", Name(row), w::Str(row, "formID"), w::Str(row, "stackIndex")) + "###" + key;
                    if (ImGui::Selectable(label.c_str(), selection == key)) {
                        selection = key;
                        Act(report, "inspectStack", {{"formID", w::Str(row, "formID")}, {"stackIndex", row["stackIndex"]}, {"stackToken", row["stackToken"]}});
                    }
                }
                ImGui::EndCombo();
            }
            const auto& mods = w::Obj(report, "omods");
            Input("##modID", i18n::Text("OMOD FormID").c_str(), s.labModID, 180);
            ImGui::SameLine();
            ImGui::SetNextItemWidth(theme::Px(100));
            ImGui::InputInt((i18n::Text("Attach index") + "###attachIndex").c_str(), &s.labAttachIndex);
            s.labAttachIndex = std::clamp(s.labAttachIndex, 0, 127);
            const auto modify = [&](bool attach) {
                Act(report, "modifyMod", {{"formID", w::Str(*selected, "formID")}, {"stackIndex", (*selected)["stackIndex"]},
                    {"stackToken", (*selected)["stackToken"]}, {"modID", s.labModID}, {"attachIndex", s.labAttachIndex}, {"attach", attach}});
            };
            ImGui::SameLine(); if (w::Button(i18n::Text("Attach").c_str(), selected && s.labModID[0])) modify(true);
            ImGui::SameLine(); if (w::Button(i18n::Text("Remove OMOD").c_str(), selected && s.labModID[0])) modify(false);
            CopyData(i18n::Text("Copy OMOD report").c_str(), mods);
            w::Wrapped(w::Str(mods, "message"), theme::Muted);
            DataTree(i18n::Text("Base properties").c_str(), w::Obj(mods, "base"));
            DataTree(i18n::Text("Instance before").c_str(), w::Obj(mods, "before"));
            DataTree(i18n::Text("Instance after").c_str(), w::Obj(mods, "after"));
            DataTree(i18n::Text("Property differences").c_str(), w::Arr(mods, "differences"));
            for (const auto* group : {"attached", "candidates"}) {
                if (!ImGui::CollapsingHeader(group)) continue;
                for (const auto& row : w::Arr(mods, group)) {
                    if (!w::Matches(row, req::Query(s))) continue;
                    ImGui::PushID((std::string(group) + w::Str(row, "formID")).c_str());
                    if (w::Button(w::Str(row, "formID").c_str())) CopyFormID(w::Str(row, "formID"));
                    ImGui::SameLine();
                    if (w::Button(i18n::Text("Use").c_str())) { SetText(s.labModID, w::Str(row, "formID")); s.labAttachIndex = static_cast<int>(w::Num(row, "attachIndex")); }
                    ImGui::SameLine(); w::Wrapped(Name(row));
                    DataTree(i18n::Text("Details / attachment conflicts").c_str(), row);
                    ImGui::PopID();
                }
            }
        }

        void Conditions(UiState& s, const Json& report) {
            Input("##conditionID", "PACK / IDLE / PERK / MGEF / QUST FormID", s.labConditionID, 330);
            ImGui::SameLine(); Input("##conditionTarget", i18n::Text("Target reference (optional)").c_str(), s.labConditionTarget, 230);
            const auto inspect = [&](bool evaluate) { Act(report, "conditions", {{"formID", s.labConditionID}, {"conditionTargetID", s.labConditionTarget}, {"evaluate", evaluate}}); };
            if (w::Button(i18n::Text("Inspect definitions").c_str(), s.labConditionID[0])) inspect(false);
            ImGui::SameLine(); if (w::Button(i18n::Text("Evaluate conditions").c_str(), s.labConditionID[0])) inspect(true);
            ImGui::SameLine(); CopyData(i18n::Text("Copy conditions").c_str(), w::Obj(report, "conditions"));
            w::Wrapped(i18n::Text("Subject is the pinned actor. Results apply to this explicit context; unavailable alias, package and event context is reported separately."), theme::Muted);
            DataTree(i18n::Text("Condition report").c_str(), w::Obj(report, "conditions"));
        }

        void Snapshots(const Json& report) {
            if (w::Button(i18n::Text("Capture A").c_str())) Act(report, "snapshotA");
            ImGui::SameLine(); if (w::Button(i18n::Text("Capture B").c_str())) Act(report, "snapshotB");
            ImGui::SameLine(); CopyData(i18n::Text("Copy A").c_str(), report.value("snapshotA", Json()));
            ImGui::SameLine(); CopyData(i18n::Text("Copy B").c_str(), report.value("snapshotB", Json()));
            ImGui::SameLine(); CopyData(i18n::Text("Copy differences").c_str(), w::Arr(report, "differences"));
            w::Wrapped(i18n::Text("Capture before/after, or pin a second actor between A and B. Each snapshot records its actor. Differences omit timestamps and transient stack tokens."), theme::Muted);
            DataTree(i18n::Text("Differences").c_str(), w::Arr(report, "differences"));
            DataTree(i18n::Text("Snapshot A").c_str(), report.value("snapshotA", Json()));
            DataTree(i18n::Text("Snapshot B").c_str(), report.value("snapshotB", Json()));
        }

        void Recipes(UiState& s, const Json& report) {
            Input("##recipeName", i18n::Text("Recipe name").c_str(), s.labRecipeName, 260);
            ImGui::SameLine();
            if (ImGui::BeginCombo("##savedRecipes", i18n::Text("Load a saved recipe").c_str())) {
                for (const auto& [name, steps] : w::Obj(report, "recipes").items()) if (ImGui::Selectable(name.c_str())) {
                    SetText(s.labRecipeName, name);
                    SetText(s.labRecipeSteps, steps.dump(2, ' ', false, Json::error_handler_t::replace));
                }
                ImGui::EndCombo();
            }
            const auto steps = Json::parse(s.labRecipeSteps, nullptr, false);
            const auto error = steps.is_discarded() ? i18n::Text("Invalid JSON") : actorlab::ValidateRecipe(steps);
            if (w::Button(i18n::Text("Save recipe").c_str(), s.labRecipeName[0] && error.empty())) Act(report, "saveRecipe", {{"name", s.labRecipeName}, {"steps", steps}});
            ImGui::SameLine();
            if (w::Button(i18n::Text("Run saved recipe").c_str(), w::Obj(report, "recipes").contains(s.labRecipeName) && !w::Bool(w::Obj(report, "recipeRun"), "running"))) Act(report, "runRecipe", {{"name", s.labRecipeName}});
            ImGui::SameLine(); if (w::Button(i18n::Text("Stop recipe").c_str(), w::Bool(w::Obj(report, "recipeRun"), "running"))) Act(report, "stopRecipe");
            ImGui::SameLine(); if (w::Button(i18n::Text("Delete saved recipe").c_str(), w::Obj(report, "recipes").contains(s.labRecipeName))) Act(report, "deleteRecipe", {{"name", s.labRecipeName}});
            ImGui::SameLine(); CopyData(i18n::Text("Copy recipe text").c_str(), std::string(s.labRecipeSteps));
            ImGui::InputTextMultiline("##recipeSteps", s.labRecipeSteps, sizeof(s.labRecipeSteps), {-1, theme::Px(190)});
            if (!error.empty()) w::Wrapped(error, theme::Warn);
            w::Wrapped(i18n::Text("Steps: command, event, snapshotA/B, traceOn/Off, restoreTransform, export. Optional delayMs waits before a step. A run stays on the pinned actor and stops on failure or unload."), theme::Muted);
            CopyData(i18n::Text("Copy run results").c_str(), w::Obj(report, "recipeRun"));
            ImGui::SameLine(); CopyData(i18n::Text("Copy all recipes").c_str(), w::Obj(report, "recipes"));
            DataTree(i18n::Text("Run results").c_str(), w::Obj(report, "recipeRun"));
            w::Heading(i18n::Text("Commands available in the DevTools command box"));
            w::Wrapped("b21 watchactor <FormID> · b21 dumpgraphs · b21 traceanim on/off · b21 snapshot a/b · b21 diffactor · b21 restoretransform · b21 runrecipe <name>");
        }
    }

    void ActorLab(UiState& s) {
        Header(i18n::Text("Actor Lab"));
        const auto now = std::chrono::steady_clock::now();
        if (now >= s.labNextPoll) { Post("requestActorLab"); s.labNextPoll = now + std::chrono::milliseconds(500); }
        const auto snapshot = Model::Get().Get(Channel::ActorLab);
        const auto& report = Or(snapshot);
        const auto targetSnapshot = Model::Get().Get(Channel::ConsoleTarget);
        const auto& target = Or(targetSnapshot);
        Input("##pinID", i18n::Text("Actor reference FormID").c_str(), s.labActorID, 190);
        ImGui::SameLine(); if (w::Button(i18n::Text("Pin actor").c_str(), s.labActorID[0])) Act(report, "pin", {{"formID", s.labActorID}});
        ImGui::SameLine(); if (w::Button(i18n::Text("Pin console actor").c_str(), w::Bool(target, "isNpc"))) Act(report, "pin", {{"formID", w::Str(w::Obj(target, "reference"), "formID")}});
        ImGui::SameLine(); if (w::Button(i18n::Text("Pin player").c_str())) Act(report, "pin", {{"formID", "00000014"}});
        ImGui::SameLine(); CopyData(i18n::Text("Copy full report").c_str(), report);
        ImGui::SameLine(); if (w::Button(i18n::Text("Export JSON").c_str())) Act(report, "export");
        if (!w::Bool(report, "success")) { w::EmptyState(w::Str(report, "message", i18n::Text("Pin a loaded actor to begin. The pin stays fixed when the console selection changes.").c_str())); return; }
        const auto& actor = w::Obj(report, "actor");
        if (w::Button(w::Str(actor, "formID", i18n::Text("Unknown").c_str()).c_str())) CopyFormID(w::Str(actor, "formID"));
        ImGui::SameLine(); w::Muted(Name(actor) + " · " + Name(w::Obj(report, "race")));
        ImGui::SameLine();
        if (w::Button((w::Bool(report, "recording") ? i18n::Text("Pause recording") : i18n::Text("Start recording")).c_str())) Act(report, "record", {{"enabled", !w::Bool(report, "recording")}});
        ImGui::SameLine(); if (w::Button(i18n::Text("Clear trace").c_str())) Act(report, "clearEvents");
        if (!ImGui::BeginTabBar("##actorLabTabs", ImGuiTabBarFlags_FittingPolicyScroll)) return;
        const std::string savedTab = s.labTab;
        const auto tab = [&](const char* label) {
            const bool active = ImGui::BeginTabItem((i18n::Text(label) + "###" + label).c_str(), nullptr, !s.labTabRestored && savedTab == label ? ImGuiTabItemFlags_SetSelected : 0);
            if (active) SetText(s.labTab, label);
            return active;
        };
        const auto begin = [] { ImGui::BeginChild("##tabBody", {0, 0}); };
        const auto end = [] { ImGui::EndChild(); ImGui::EndTabItem(); };
        if (tab("Graphs")) { begin();
            CopyData(i18n::Text("Copy graphs").c_str(), w::Obj(report, "animation"));
            ImGui::SameLine(); Input("##animEvent", i18n::Text("Animation event name").c_str(), s.labEvent);
            ImGui::SameLine(); if (w::Button(i18n::Text("Send event").c_str(), s.labEvent[0])) Act(report, "event", {{"event", s.labEvent}});
            w::Wrapped(i18n::Text("Current and requested subgraphs belong to the pinned actor. Unresolved IDs need matching FusionTools_SubgraphIDs.tsv metadata."), theme::Muted);
            for (const auto& graph : w::Arr(w::Obj(report, "animation"), "graphs")) {
                ImGui::PushID((w::Str(graph, "role") + w::Str(graph, "id")).c_str());
                w::Heading(w::Str(graph, "role"));
                CopyData(w::Str(graph, "id").c_str(), w::Str(graph, "id"));
                ImGui::SameLine(); CopyData(i18n::Text("Copy graph").c_str(), graph);
                w::Wrapped(w::Str(graph, "description"));
                ImGui::PopID();
            }
            DataTree(i18n::Text("Animation metadata").c_str(), w::Obj(report, "animation")); end(); }
        if (tab("Variables")) { begin(); Variables(s, report); end(); }
        if (tab("Timeline")) { begin(); Trace(s, report, "", "labTimeline"); end(); }
        if (tab("Selection reasons")) { begin();
            if (w::Button(i18n::Text("Compare candidate requirements").c_str())) Act(report, "subgraphs");
            ImGui::SameLine(); CopyData(i18n::Text("Copy candidate comparison").c_str(), w::Obj(report, "subgraphs"));
            w::Wrapped(w::Str(w::Obj(report, "subgraphs"), "message"), theme::Muted);
            DataTree(i18n::Text("Candidate requirements / matching evidence").c_str(), w::Obj(report, "subgraphs"));
            w::Wrapped(w::Bool(w::Obj(report, "animation"), "selectionCaptureSupported") ?
                i18n::Text("Record, then change equipment or trigger a graph switch. Entries below capture keywords supplied to the engine and its selected IDs.") :
                i18n::Text("Start recording to install the selection-decision hooks (Fallout 4 1.10.163 or 1.11.221). Current graphs remain available."), theme::Muted);
            Trace(s, report, "Subgraph selection", "labSubgraphs"); end(); }
        if (tab("AI")) { begin();
            if (w::Button(i18n::Text("Reevaluate package").c_str())) Act(report, "reevaluate");
            ImGui::SameLine(); if (w::Button(i18n::Text("Stop combat").c_str())) Act(report, "stopCombat");
            ImGui::SameLine(); if (w::Button(i18n::Text("Restore pinned transform").c_str())) Act(report, "restoreTransform");
            ImGui::SameLine(); CopyData(i18n::Text("Copy AI state").c_str(), w::Obj(report, "ai"));
            Input("##actorCommand", i18n::Text("Reference command, e.g. getpos x").c_str(), s.labCommand, 430);
            ImGui::SameLine(); if (w::Button(i18n::Text("Run on pinned actor").c_str(), s.labCommand[0])) Act(report, "command", {{"command", s.labCommand}});
            DataTree(i18n::Text("Last action / console output").c_str(), w::Obj(report, "lastAction"));
            DataTree(i18n::Text("AI state").c_str(), w::Obj(report, "ai")); end(); }
        if (tab("OMODs")) { begin(); Mods(s, report); end(); }
        if (tab("Combat")) { begin();
            w::Wrapped(i18n::Text("Recorded hits involving the pinned actor. Damage fields come from engine HitData; health/state samples appear in Timeline. This is not a reconstructed damage formula."), theme::Muted);
            Trace(s, report, "Hit", "labCombat"); end(); }
        if (tab("Conditions")) { begin(); Conditions(s, report); end(); }
        if (tab("Snapshots")) { begin(); Snapshots(report); end(); }
        if (tab("Recipes")) { begin(); Recipes(s, report); end(); }
        ImGui::EndTabBar();
        s.labTabRestored = true;
    }
}
