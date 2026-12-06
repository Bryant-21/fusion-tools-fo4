#include "ui/Pages.h"

#include "ui/Post.h"
#include "ui/Requests.h"
#include "ui/ConsoleSelection.h"
#include "ui/UiText.h"

#include <algorithm>
#include <array>
#include <format>

namespace fusiontools::ui::pages {
    namespace {
        using Json = nlohmann::json;

        std::string Name(const Json& form) {
            return w::First({w::Str(form, "displayName"), w::Str(form, "name"), w::Str(form, "editorID")}, i18n::Text("Unnamed").c_str());
        }

        void FormID(const Json& form) {
            const auto id = w::Str(form, "formID");
            if (id.empty()) {
                w::Muted("—");
                return;
            }
            if (w::Button(id.c_str())) CopyFormID(id);
            w::Tooltip(i18n::Text("Copy FormID").c_str());
        }

        std::string Joined(const Json& values) {
            std::string text;
            for (const auto& value : values) {
                if (!text.empty()) text += ", ";
                text += w::Text(value);
            }
            return text;
        }

        bool BeginTable(const char* id, std::span<const w::Column> columns) {
            if (!ImGui::BeginTable(id, static_cast<int>(columns.size()),
                    ImGuiTableFlags_RowBg | ImGuiTableFlags_BordersInnerH | ImGuiTableFlags_Resizable |
                    ImGuiTableFlags_ScrollY | ImGuiTableFlags_SizingStretchProp, {0, 0})) return false;
            for (const auto& column : columns)
                ImGui::TableSetupColumn(i18n::Text(column.label).c_str(), column.width > 0 ? ImGuiTableColumnFlags_WidthFixed : ImGuiTableColumnFlags_WidthStretch,
                    column.width > 0 ? theme::Px(column.width) : 1.0F);
            ImGui::TableSetupScrollFreeze(0, 1);
            ImGui::TableHeadersRow();
            return true;
        }

        void Cell(int column, std::string_view text, bool muted = false) {
            ImGui::TableSetColumnIndex(column);
            w::Wrapped(text, muted ? theme::Muted : theme::Text);
        }

        void FormCells(const Json& form, int idColumn, int pluginColumn) {
            ImGui::TableSetColumnIndex(idColumn);
            FormID(form);
            Cell(pluginColumn, w::Str(form, "plugin", "—"), true);
        }

        void Inventory(UiState& s, const Json& report, std::string_view query, bool equippedOnly, bool canModify) {
            if (!w::Bool(report, "inventoryAvailable")) {
                w::EmptyState(i18n::Text("Reference inventory is not available. Refresh after loading finishes."));
                return;
            }
            const auto& inventory = w::Arr(report, "inventory");
            std::size_t total = 0, matched = 0;
            for (const auto& row : inventory) {
                if (equippedOnly && !w::Bool(row, "equipped")) continue;
                ++total;
                if (w::Matches(row, query)) ++matched;
            }
            w::Muted(i18n::Format("{} / {} stacks · Expand an item for flags and attached OMODs · Click a FormID to copy", matched, total));
            if (!matched) {
                w::EmptyState(query.empty() ? i18n::Text("No items in this view.") : i18n::Text("No items or attached OMODs match the search."));
                return;
            }
            std::vector columns{
                w::Column{"Item / attached OMOD", ""}, w::Column{"Count", "", 55},
                w::Column{"State", "", 90}, w::Column{"FormID", "", 100}, w::Column{"Plugin", "", 190},
            };
            if (canModify) columns.push_back(w::Column{"Actions", "", 150});
            if (!BeginTable("##inventory", columns)) return;
            for (const auto& row : inventory) {
                if ((equippedOnly && !w::Bool(row, "equipped")) || !w::Matches(row, query)) continue;
                ImGui::PushID(w::Str(row, "key").c_str());
                ImGui::TableNextRow();
                ImGui::TableSetColumnIndex(0);
                const auto& mods = w::Arr(row, "attachments");
                const bool hasDetails = !mods.empty() || row.contains("recordFlags") || row.contains("weaponFlags");
                ImGuiTreeNodeFlags flags = ImGuiTreeNodeFlags_SpanAvailWidth;
                if (!hasDetails) flags |= ImGuiTreeNodeFlags_Leaf | ImGuiTreeNodeFlags_NoTreePushOnOpen;
                const bool expanded = ImGui::TreeNodeEx("item", flags, "%s", Name(row).c_str());
                w::Muted(i18n::Format("{} · {} · Stack {} · {} OMODs{}", w::Str(row, "type"), w::Str(row, "editorID"),
                    w::Str(row, "stackIndex"), mods.size(), w::Arr(row, "slots").empty() ? std::string() : i18n::Format(" · Slots {}", Joined(row["slots"]))));
                Cell(1, w::Str(row, "count"));
                Cell(2, w::Bool(row, "equipped") ? i18n::Text("Equipped") : i18n::Text("Carried"));
                FormCells(row, 3, 4);
                if (canModify) {
                    ImGui::TableSetColumnIndex(5);
                    const auto type = w::Str(row, "type");
                    const auto act = [&](const char* operation) {
                        Post("consoleSelectionAction", {{"operation", operation}, {"targetID", w::Str(w::Obj(report, "reference"), "formID")},
                            {"formID", w::Str(row, "formID")}, {"stackIndex", row["stackIndex"]}, {"stackToken", row["stackToken"]},
                            {"count", s.selectedItemCount}});
                    };
                    if (w::Button(i18n::Text("Equip").c_str(), type == "WEAP" || type == "ARMO" || type == "AMMO")) act("equipItem");
                    ImGui::SameLine();
                    if (w::Button(i18n::Text("Remove").c_str())) act("removeItem");
                }
                if (expanded && hasDetails) {
                    ImGui::TableNextRow();
                    ImGui::TableSetColumnIndex(0);
                    ItemFlags(row);
                    int index = 0;
                    for (const auto& mod : mods) {
                        ImGui::PushID(index++);
                        ImGui::TableNextRow();
                        ImGui::TableSetColumnIndex(0);
                        w::Wrapped(Name(mod));
                        w::Muted(i18n::Format("{} · Attach index {} · Rank {}", w::Str(mod, "editorID", i18n::Text("Unresolved attachment").c_str()),
                            w::Str(mod, "attachIndex"), w::Str(mod, "rank")));
                        Cell(1, "—", true);
                        Cell(2, !w::Bool(mod, "resolved") ? i18n::Text("Unresolved") : w::Bool(mod, "disabled") ? i18n::Text("Disabled") : i18n::Text("Enabled"));
                        FormCells(mod, 3, 4);
                        ImGui::PopID();
                    }
                    ImGui::TableSetColumnIndex(0);
                    ImGui::TreePop();
                }
                ImGui::PopID();
            }
            ImGui::EndTable();
        }

        void Spells(const Json& report, std::string_view query) {
            const auto& spells = w::Arr(report, "spells");
            if (std::ranges::none_of(spells, [&](const Json& row) { return w::Matches(row, query); })) {
                w::EmptyState(query.empty() ? i18n::Text("No spells on this actor.") : i18n::Text("No spells or effect definitions match the search."));
                return;
            }
            const std::array columns{
                w::Column{"Spell / magic effect", ""}, w::Column{"Source", "", 160},
                w::Column{"Effects", "", 55}, w::Column{"FormID", "", 100}, w::Column{"Plugin", "", 190},
                w::Column{"Actions", "", 80},
            };
            w::Muted(i18n::Text("Base actor, race and runtime spells · Expand for magic effect definitions · Click a FormID to copy · Add spells from Spawn Catalog > Spells"));
            if (!BeginTable("##spells", columns)) return;
            for (const auto& row : spells) {
                if (!w::Matches(row, query)) continue;
                ImGui::PushID(w::Str(row, "formID").c_str());
                ImGui::TableNextRow();
                ImGui::TableSetColumnIndex(0);
                const auto& effects = w::Arr(row, "effects");
                const bool expanded = ImGui::TreeNodeEx("spell", ImGuiTreeNodeFlags_SpanAvailWidth, "%s", Name(row).c_str());
                w::Muted(w::Str(row, "editorID"));
                Cell(1, Joined(w::Arr(row, "origins")));
                Cell(2, std::to_string(effects.size()));
                FormCells(row, 3, 4);
                if (std::ranges::contains(w::Arr(row, "origins"), Json("Added at runtime"))) {
                    ImGui::TableSetColumnIndex(5);
                    if (w::Button(i18n::Text("Remove").c_str()))
                        Post("removeSpell", {{"targetID", w::Str(w::Obj(report, "reference"), "formID")}, {"formID", w::Str(row, "formID")}});
                }
                if (expanded) {
                    ImGui::TableNextRow();
                    ImGui::TableSetColumnIndex(0);
                    w::Muted(i18n::Format("Spell type {} · Casting type {} · Delivery {}", w::Str(row, "spellType", "—"),
                        w::Str(row, "castingType", "—"), w::Str(row, "delivery", "—")));
                    if (effects.empty()) w::Muted(w::Str(row, "type") == "LVSP" ? i18n::Text("Leveled spell list.") : i18n::Text("No effect definitions."));
                    int index = 0;
                    for (const auto& effect : effects) {
                        ImGui::PushID(index++);
                        ImGui::TableNextRow();
                        ImGui::TableSetColumnIndex(0);
                        w::Wrapped(Name(effect));
                        w::Muted(i18n::Format("{} · Magnitude {} · Duration {} s · Area {}", w::Str(effect, "editorID"),
                            w::Str(effect, "magnitude"), w::Str(effect, "duration"), w::Str(effect, "area")));
                        Cell(1, i18n::Text("Magic effect"), true);
                        FormCells(effect, 3, 4);
                        ImGui::PopID();
                    }
                    ImGui::TableSetColumnIndex(0);
                    ImGui::TreePop();
                }
                ImGui::PopID();
            }
            ImGui::EndTable();
        }

        void Effects(const Json& report, std::string_view query) {
            const auto& effects = w::Arr(report, "activeEffects");
            if (std::ranges::none_of(effects, [&](const Json& row) { return w::Matches(row, query); })) {
                w::EmptyState(query.empty() ? i18n::Text("No active effects on this actor.") : i18n::Text("No effects or sources match the search."));
                return;
            }
            const std::array columns{
                w::Column{"Magic effect / source", ""}, w::Column{"Magnitude", "", 75},
                w::Column{"Duration (s)", "", 90}, w::Column{"Elapsed (s)", "", 90},
                w::Column{"State", "", 80}, w::Column{"FormID", "", 100}, w::Column{"Plugin", "", 150},
            };
            w::Muted(i18n::Text("Every runtime effect, including inactive instances · Expand for spell, source and caster · Times are captured at refresh"));
            if (!BeginTable("##effects", columns)) return;
            for (const auto& row : effects) {
                if (!w::Matches(row, query)) continue;
                ImGui::PushID(w::Str(row, "key").c_str());
                ImGui::TableNextRow();
                ImGui::TableSetColumnIndex(0);
                const bool expanded = ImGui::TreeNodeEx("effect", ImGuiTreeNodeFlags_SpanAvailWidth, "%s", Name(row).c_str());
                w::Muted(i18n::Format("{} · Flags 0x{}", w::Str(row, "editorID"), w::Str(row, "flags")));
                Cell(1, w::Str(row, "magnitude"));
                Cell(2, w::Str(row, "duration"));
                Cell(3, w::Str(row, "elapsed"));
                Cell(4, w::Str(row, "state"));
                FormCells(row, 5, 6);
                if (expanded) {
                    for (const auto* key : {"spell", "source", "caster"}) {
                        const auto& form = w::Obj(row, key);
                        ImGui::PushID(key);
                        ImGui::TableNextRow();
                        Cell(0, std::format("{}: {}", key, form.empty() ? i18n::Text("None") : Name(form)));
                        w::Muted(w::Str(form, "editorID"));
                        FormCells(form, 5, 6);
                        ImGui::PopID();
                    }
                    ImGui::TableSetColumnIndex(0);
                    ImGui::TreePop();
                }
                ImGui::PopID();
            }
            ImGui::EndTable();
        }

        void Values(UiState& s, const Json& report, std::string_view query) {
            auto& table = Table(s, "playerValues");
            Json rows = Json::array();
            for (const auto& row : w::Arr(report, "actorValues"))
                if (w::Matches(row, query)) rows.push_back(row);
            std::stable_sort(rows.begin(), rows.end(), [&](const Json& a, const Json& b) {
                const auto& left = a.contains(table.sortKey) ? a[table.sortKey] : Json();
                const auto& right = b.contains(table.sortKey) ? b[table.sortKey] : Json();
                return table.ascending ? left < right : right < left;
            });
            w::Muted(i18n::Format("{} / {} actor values across all plugins · Base, permanent and current values at capture time",
                rows.size(), w::Arr(report, "actorValues").size()));
            if (rows.empty()) {
                w::EmptyState(i18n::Text("No actor values match the search."));
                return;
            }
            const std::array columns{
                w::Column{"Actor value", "editorID"}, w::Column{"Name", "name"},
                w::Column{"Type", "valueType", 90}, w::Column{"Base", "baseValue", 75, true},
                w::Column{"Permanent", "permanentValue", 85, true}, w::Column{"Current", "currentValue", 75, true},
                w::Column{"FormID", "formID", 90, true}, w::Column{"Plugin", "plugin"},
            };
            w::Table("##playerValues", columns, rows, table, "formID", 36, [](const Json& row, int) {
                if (w::Icon("copy", icon::Copy, i18n::Text("Copy FormID").c_str())) CopyFormID(w::Str(row, "formID"));
            });
        }

        void SelectionControls(UiState& s, const Json& report, bool isNpc) {
            const auto id = w::Str(w::Obj(report, "reference"), "formID");
            const auto captured = id + "|" + w::Str(report, "capturedAt");
            if (s.selectedPositionFor != captured) {
                s.selectedPositionFor = captured;
                const auto& position = w::Arr(report, "position");
                for (std::size_t i = 0; i < s.selectedPosition.size(); ++i)
                    s.selectedPosition[i] = position.size() > i && position[i].is_number() ? position[i].get<float>() : 0;
            }
            const auto act = [&](const char* operation, Json payload) {
                payload["operation"] = operation;
                payload["targetID"] = id;
                Post("consoleSelectionAction", std::move(payload));
            };
            if (!ImGui::CollapsingHeader((i18n::Text("Actions for current console selection") + "###selectionActions").c_str(), ImGuiTreeNodeFlags_DefaultOpen)) return;
            constexpr std::array axes{"X", "Y", "Z"};
            for (std::size_t i = 0; i < axes.size(); ++i) {
                if (i) ImGui::SameLine();
                ImGui::SetNextItemWidth(theme::Px(140));
                ImGui::InputFloat(axes[i], &s.selectedPosition[i], 0, 0, "%.3f");
            }
            ImGui::SameLine();
            if (w::Button(i18n::Text("Move to X/Y/Z").c_str())) act("move", {{"position", s.selectedPosition}});
            ImGui::SameLine();
            w::Muted(i18n::Text("World coordinates"));
            ImGui::SetNextItemWidth(theme::Px(410));
            ImGui::InputTextWithHint("##targetCommand", i18n::Text("Reference command, e.g. getpos x").c_str(), s.selectedCommand, sizeof(s.selectedCommand));
            ImGui::SameLine();
            if (w::Button(i18n::Text("Run on selected").c_str(), s.selectedCommand[0] != '\0')) act("command", {{"command", s.selectedCommand}});
            if (isNpc) {
                ImGui::SetNextItemWidth(theme::Px(190));
                ImGui::InputTextWithHint("##targetItem", i18n::Text("Item FormID (hex)").c_str(), s.selectedItemFormID, sizeof(s.selectedItemFormID));
                ImGui::SameLine();
                ImGui::SetNextItemWidth(theme::Px(105));
                ImGui::InputInt((i18n::Text("Quantity") + "###quantity").c_str(), &s.selectedItemCount);
                s.selectedItemCount = std::clamp(s.selectedItemCount, 1, 10000);
                ImGui::SameLine();
                if (w::Button(i18n::Text("Add item").c_str(), s.selectedItemFormID[0] != '\0'))
                    act("addItem", {{"formID", s.selectedItemFormID}, {"count", s.selectedItemCount}});
                ImGui::SameLine();
                w::Muted(i18n::Text("Equip / remove using the inventory rows below"));
            }
        }
    }

    void Player(UiState& s) {
        Header(i18n::Text("Player / Selection Details"));
        RightTools(230);
        if (w::Button(i18n::Text("Refresh").c_str())) req::Enter(s);
        ImGui::SameLine();
        const auto snapshot = Model::Get().Get(s.inspectConsoleSelection ? Channel::ConsoleDetails : Channel::Player);
        const auto targetSnapshot = Model::Get().Get(Channel::ConsoleTarget);
        const auto& target = Or(targetSnapshot);
        const auto& report = Or(snapshot);
        if (w::Button(i18n::Text("Copy snapshot").c_str(), w::Bool(report, "success") && (!s.inspectConsoleSelection || ConsoleDetailsMatch(target, report))))
            Post("copyText", {{"text", report.dump(2, ' ', false, Json::error_handler_t::replace)}});
        constexpr std::array modes{"Player", "Console selection"};
        if (const int mode = w::Segmented("##detailTarget", modes, s.inspectConsoleSelection ? 1 : 0); mode >= 0) {
            s.inspectConsoleSelection = mode == 1;
            s.selectedPositionFor.clear();
            req::Enter(s);
            return;
        }
        if (s.inspectConsoleSelection && !w::Bool(target, "success")) {
            w::EmptyState(i18n::Text("Nothing is currently selected in the console. Select a reference, then reopen DevTools."));
            return;
        }
        if (!w::Bool(report, "success")) {
            w::EmptyState(w::Str(report, "message", i18n::Text("Waiting for the detail snapshot…").c_str()));
            return;
        }
        if (s.inspectConsoleSelection && !ConsoleDetailsMatch(target, report)) {
            w::EmptyState(i18n::Text("Updating details for the current console selection…"));
            return;
        }
        const auto& reference = w::Obj(report, "reference");
        const bool isActor = w::Bool(report, "isActor");
        w::Wrapped(isActor ? i18n::Format("{} · Level {} · {} · {}", Name(reference), w::Str(report, "level"),
            Name(w::Obj(report, "race")), Name(w::Obj(report, "cell"))) : Name(reference) + " · " + Name(w::Obj(report, "cell")));
        ImGui::SameLine();
        FormID(reference);
        if (s.inspectConsoleSelection) {
            w::Wrapped(i18n::Format("{} · {} · Base: {}", w::Str(reference, "type"), w::Str(reference, "plugin"), Name(w::Obj(report, "base"))), theme::Muted);
            ImGui::SameLine();
            ImGui::PushID("base");
            FormID(w::Obj(report, "base"));
            ImGui::PopID();
            SelectionControls(s, report, !SelectedNpcID(target).empty());
        }
        w::Muted(i18n::Format("Captured {} · Refresh to update", w::Str(report, "capturedAt")));
        const auto query = req::Query(s);
        const auto& inventory = w::Arr(report, "inventory");
        const auto equipped = std::ranges::count_if(inventory, [](const Json& row) { return w::Bool(row, "equipped"); });
        if (isActor && w::Bool(report, "inventoryAvailable")) {
            std::string weapons;
            for (const auto& item : w::Arr(report, "equippedWeapons")) {
                if (!weapons.empty()) weapons += ", ";
                weapons += Name(item);
            }
            w::Wrapped(i18n::Format("Equipped weapon: {}", weapons.empty() ? i18n::Text("None") : weapons));
        }
        if (!ImGui::BeginTabBar("##playerTabs")) return;
        const auto tab = [](const char* label, std::size_t count) {
            return ImGui::BeginTabItem(std::format("{} ({})###{}", i18n::Text(label), count, label).c_str());
        };
        if (tab("Inventory", inventory.size())) {
            Inventory(s, report, query, false, s.inspectConsoleSelection && !SelectedNpcID(target).empty());
            ImGui::EndTabItem();
        }
        if (isActor && tab("Equipment", static_cast<std::size_t>(equipped))) {
            Inventory(s, report, query, true, s.inspectConsoleSelection && !SelectedNpcID(target).empty());
            ImGui::EndTabItem();
        }
        if (isActor && tab("Spells", w::Arr(report, "spells").size())) {
            Spells(report, query);
            ImGui::EndTabItem();
        }
        if (isActor && tab("Active Effects", w::Arr(report, "activeEffects").size())) {
            Effects(report, query);
            ImGui::EndTabItem();
        }
        if (isActor && tab("Actor Values", w::Arr(report, "actorValues").size())) {
            Values(s, report, query);
            ImGui::EndTabItem();
        }
        ImGui::EndTabBar();
    }
}
