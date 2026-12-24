#include "ui/Pages.h"

#include "ui/Post.h"
#include "ui/Requests.h"
#include "ui/ConsoleSelection.h"
#include "ui/UiText.h"
#include "Hotkeys.h"

#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <format>
#include <map>
#include <vector>

namespace fusiontools::ui::pages {
    namespace {
        std::string Pretty(const nlohmann::json& value) { return value.dump(2, ' ', false, nlohmann::json::error_handler_t::replace); }

        void JsonCard(const char* title, const nlohmann::json& value, std::string_view query, float width) {
            const auto text = Pretty(value);
            if (!w::Matches(value, query) && !w::Matches(nlohmann::json(title), query)) return;
            ImGui::PushStyleColor(ImGuiCol_ChildBg, theme::Surface);
            ImGui::BeginChild(title, {width, theme::Px(230)}, ImGuiChildFlags_Borders | ImGuiChildFlags_AlwaysUseWindowPadding);
            {
                w::FontScope bold(theme::CurrentFonts().bold, theme::BodySize);
                ImGui::TextUnformatted(title);
            }
            ImGui::Separator();
            w::Mono(text, theme::Muted);
            ImGui::EndChild();
            ImGui::PopStyleColor();
        }

        void InventoryCard(const char* title, const nlohmann::json& rows, float width, bool available) {
            ImGui::PushStyleColor(ImGuiCol_ChildBg, theme::Surface);
            ImGui::BeginChild(title, {width, theme::Px(230)}, ImGuiChildFlags_Borders | ImGuiChildFlags_AlwaysUseWindowPadding);
            {
                w::FontScope bold(theme::CurrentFonts().bold, theme::BodySize);
                ImGui::TextUnformatted(title);
            }
            ImGui::Separator();
            if (!available) w::Muted(i18n::Text("Inventory is not available. Refresh after loading finishes."));
            else if (rows.empty()) w::Muted(i18n::Text("No items in this view."));
            int index = 0;
            for (const auto& row : rows) {
                ImGui::PushID(index++);
                const auto& form = row.contains("item") ? w::Obj(row, "item") : row;
                const auto name = w::First({w::Str(row, "displayName"), w::Str(form, "name"), w::Str(form, "editorID")}, i18n::Text("Unnamed item"));
                const auto& mods = w::Arr(row, "attachments");
                const bool hasDetails = !mods.empty() || form.contains("recordFlags") || form.contains("weaponFlags");
                ImGuiTreeNodeFlags flags = ImGuiTreeNodeFlags_SpanAvailWidth;
                if (!hasDetails) flags |= ImGuiTreeNodeFlags_Leaf | ImGuiTreeNodeFlags_NoTreePushOnOpen;
                const bool expanded = ImGui::TreeNodeEx("item", flags, "%s × %s", w::Str(row, "count").c_str(), name.c_str());
                w::Muted(std::format("{} · {}", w::Str(form, "type"), row.contains("equipped") ?
                    (w::Bool(row, "equipped") ? i18n::Text("Equipped") : i18n::Text("Carried")) : i18n::Text("Equipment state unavailable")));
                const auto id = w::Str(form, "formID");
                if (!id.empty() && w::Button(id.c_str())) CopyFormID(id);
                if (!id.empty()) ImGui::SameLine();
                w::Muted(PluginLabel(form));
                if (expanded && hasDetails) {
                    ItemFlags(form);
                    for (const auto& mod : mods)
                        w::Wrapped(w::First({w::Str(mod, "name"), w::Str(mod, "editorID"), w::Str(mod, "formID")}, i18n::Text("Unresolved attachment")));
                    ImGui::TreePop();
                }
                ImGui::Separator();
                ImGui::PopID();
            }
            ImGui::EndChild();
            ImGui::PopStyleColor();
        }

        void Cards(std::initializer_list<std::pair<const char*, std::string>> cards) {
            const float gap = theme::Px(10);
            const float count = static_cast<float>(cards.size());
            const float width = (ImGui::GetContentRegionAvail().x - gap * (count - 1)) / count;
            auto* list = ImGui::GetWindowDrawList();
            const auto& fonts = theme::CurrentFonts();
            int i = 0;
            for (const auto& [label, value] : cards) {
                if (i++ > 0) ImGui::SameLine(0, gap);
                const auto pos = ImGui::GetCursorScreenPos();
                const float height = theme::Px(56);
                list->AddRectFilled(pos, {pos.x + width, pos.y + height}, theme::Surface, theme::Px(6));
                list->AddRect(pos, {pos.x + width, pos.y + height}, theme::Border, theme::Px(6));
                list->AddText(fonts.body, theme::Px(theme::SmallSize), {pos.x + theme::Px(12), pos.y + theme::Px(8)}, theme::Muted, i18n::Text(label).c_str());
                list->PushClipRect(pos, {pos.x + width - theme::Px(8), pos.y + height}, true);
                list->AddText(fonts.bold, theme::Px(17), {pos.x + theme::Px(12), pos.y + theme::Px(28)}, theme::Text, value.c_str());
                list->PopClipRect();
                ImGui::Dummy({width, height});
            }
        }
    }

    void Target(UiState& s) {
        const auto reportSnapshot = Model::Get().Get(Channel::Target);
        const auto& report = Or(reportSnapshot);
        Header(i18n::Text("Target / Actor"));
        RightTools(330);
        constexpr std::array modes{"player", "console", "aim"};
        constexpr std::array labels{"Player", "Console target", "Crosshair"};
        int current = 1;
        for (int i = 0; i < 3; ++i)
            if (s.inspectorMode == modes[static_cast<std::size_t>(i)]) current = i;
        if (const int clicked = w::Segmented("##mode", labels, current); clicked >= 0) {
            s.inspectorMode = modes[static_cast<std::size_t>(clicked)];
            Post("requestTargetInspector", {{"mode", s.inspectorMode}});
        }
        ImGui::SameLine();
        if (w::Icon("refresh", icon::Refresh, i18n::Text("Refresh").c_str())) Post("requestTargetInspector", {{"mode", s.inspectorMode}});
        ImGui::SameLine(0, 0);
        if (w::Icon("copyJson", icon::Copy, i18n::Text("Copy JSON").c_str())) Post("copyText", {{"text", Pretty(report)}});

        if (!w::Bool(report, "success")) {
            w::EmptyState(w::Str(report, "message", i18n::Text("Refresh to inspect the selected target.")));
            return;
        }
        const auto& reference = w::Obj(report, "reference");
        const auto& base = w::Obj(report, "base");
        w::Muted(std::format("{} — {} · {}", w::First({w::Str(reference, "name"), w::Str(reference, "editorID")}, i18n::Text("Unnamed reference")),
                             w::Str(reference, "type", i18n::Text("Reference")), PluginLabel(reference, i18n::Text("Dynamic"))));
        for (const auto& [label, action] : {std::pair{"Move target to player", "moveToPlayer"},
                                           {"Move player to target", "movePlayerToTarget"},
                                           {"Enable", "enable"}}) {
            if (w::Button(i18n::Text(label).c_str())) Post("targetAction", {{"mode", s.inspectorMode}, {"targetAction", action}});
            ImGui::SameLine();
        }
        if (w::Danger(i18n::Text("Disable").c_str())) Post("targetAction", {{"mode", s.inspectorMode}, {"targetAction", "disable"}});
        ImGui::SameLine();
        if (w::Button(i18n::Text("Bookmark target").c_str()))
            Post("addBookmark", {{"kind", "target"},
                                 {"label", w::First({w::Str(reference, "name"), w::Str(reference, "editorID")}, "Target")},
                                 {"formID", w::Str(reference, "formID")}});

        const auto query = req::Query(s);
        const auto& actor = w::Obj(report, "actor");
        const bool isActor = report.contains("actor") && report["actor"].is_object();
        ImGui::BeginChild("##cards", {0, 0});
        const float gap = theme::Px(10);
        const float width = (ImGui::GetContentRegionAvail().x - gap * 2) / 3;
        std::vector<std::pair<const char*, nlohmann::json>> cards{
            {"Reference", {{"formID", reference.value("formID", "")}, {"editorID", reference.value("editorID", "")}, {"base", base},
                           {"disabled", report.value("disabled", nlohmann::json())}, {"owner", report.value("owner", nlohmann::json())},
                           {"linkedReference", report.value("linkedReference", nlohmann::json())}}},
            {"Transform / Cell", {{"position", report.value("position", nlohmann::json())}, {"angle", report.value("angle", nlohmann::json())},
                                  {"cell", report.value("cell", nlohmann::json())}}},
            {"Live state", {{"inventoryRows", report.value("inventoryRows", nlohmann::json())}, {"keywords", report.value("keywords", nlohmann::json())},
                            {"missingTextures", w::Arr(report, "missingTextures").size()}, {"havok", report.value("havok", nlohmann::json())}}},
            {"Inventory", w::Arr(report, "inventory")},
        };
        if (isActor) {
            cards.emplace_back("Equipment", w::Arr(report, "equippedItems"));
            cards.emplace_back("Actor", nlohmann::json{{"level", actor.value("level", nlohmann::json())}, {"race", actor.value("race", nlohmann::json())},
                                                       {"dead", actor.value("dead", nlohmann::json())}, {"essential", actor.value("essential", nlohmann::json())},
                                                       {"protected", actor.value("protected", nlohmann::json())}, {"unique", actor.value("unique", nlohmann::json())},
                                                       {"sneaking", actor.value("sneaking", nlohmann::json())}, {"pathing", actor.value("pathing", nlohmann::json())},
                                                       {"activeEffectCount", actor.value("activeEffectCount", nlohmann::json())}});
            cards.emplace_back("AI / Combat", nlohmann::json{{"currentPackage", actor.value("currentPackage", nlohmann::json())},
                                                             {"packageProcedure", actor.value("packageProcedure", nlohmann::json())},
                                                             {"combatTarget", actor.value("combatTarget", nlohmann::json())}});
            cards.emplace_back("Factions", w::Arr(actor, "factions"));
            cards.emplace_back("Perks", w::Arr(actor, "perks"));
            cards.emplace_back("Active effects", w::Arr(actor, "activeEffects"));
        }
        int shown = 0;
        for (const auto& [title, value] : cards) {
            const auto label = value.is_array() ? std::format("{} ({})", i18n::Text(title), value.size()) : i18n::Text(title);
            if (!w::Matches(value, query) && !w::Matches(nlohmann::json(label), query)) continue;
            if (shown++ % 3 != 0) ImGui::SameLine(0, gap);
            if (std::string_view(title) == "Inventory" || std::string_view(title) == "Equipment")
                InventoryCard(label.c_str(), value, width, w::Bool(report, "inventoryAvailable"));
            else JsonCard(label.c_str(), value, {}, width);
        }
        if (shown == 0) w::EmptyState(i18n::Text("No inspector cards match the search."));
        ImGui::EndChild();
    }

    void Selection(UiState& s) {
        const auto query = req::Query(s);
        auto& table = Table(s, "selection");
        const auto selections = Model::Get().Selections();
        nlohmann::json rows = nlohmann::json::array();
        for (const auto& report : selections) {
            if (!w::Matches(*report, query)) continue;
            const auto& reference = w::Obj(*report, "reference");
            const auto& base = w::Obj(*report, "base");
            const auto& record = w::Str(base, "plugin").empty() ? reference : base;
            rows.push_back({{"key", SelectionKey(*report)}, {"capturedAt", w::Str(*report, "capturedAt")},
                            {"name", w::First({w::Str(reference, "name"), w::Str(reference, "editorID"), w::Str(w::Obj(*report, "geometry"), "name")}, w::Str(*report, "hitKind", i18n::Text("Unnamed reference")))},
                            {"plugin", w::Str(record, "plugin")}, {"lastOverride", WinningOverride(record)}, {"formID", CapturedFormID(*report)}});
        }
        std::stable_sort(rows.begin(), rows.end(), [&](const nlohmann::json& a, const nlohmann::json& b) {
            const auto left = w::Str(a, table.sortKey), right = w::Str(b, table.sortKey);
            return table.ascending ? left < right : left > right;
        });
        Header(i18n::Text("Console Selection"), i18n::Format("{} / {} selections", rows.size(), selections.size()));
        ImGui::SameLine();
        if (w::Button((s.selectionHistoryOpen ? i18n::Text("Hide history") : i18n::Text("Show history")).c_str())) s.selectionHistoryOpen = !s.selectionHistoryOpen;
        RightTools(245);
        if (w::Button(i18n::Text("Inspect current selection").c_str())) {
            s.inspectConsoleSelection = true;
            s.page = Page::Player;
            Post("setLastPage", {{"page", "player"}});
            req::Enter(s);
        }
        ImGui::SameLine();
        if (w::Icon("refresh", icon::Refresh, i18n::Text("Refresh").c_str())) Post("requestSelection");

        if (s.selectionHistoryOpen) {
            if (BeginList(480)) {
                const std::array columns{
                    w::Column{"Captured", "capturedAt", 90, true},
                    w::Column{"Name", "name"},
                    PluginColumn(),
                    w::Column{"Base FormID", "formID", 100, true},
                };
                w::Table("##selection", columns, rows, table, "key", 36, [](const nlohmann::json& row, int) {
                    const auto id = w::Str(row, "formID");
                    if (w::Icon("copy", icon::Copy, i18n::Text("Copy base FormID").c_str(), false, !id.empty())) CopyFormID(id);
                });
                if (rows.empty()) w::EmptyState(i18n::Text("Click an object while the console is open. Its FormIDs, live 3D, Havok and texture bindings appear here."));
            }
            EndList();
        }
        const bool detailOpen = s.selectionHistoryOpen ? BeginDetail(480) :
            ImGui::BeginChild("##detail", {0, 0}, ImGuiChildFlags_Borders | ImGuiChildFlags_AlwaysUseWindowPadding);
        if (detailOpen) {
            JsonPtr found = selections.empty() ? nullptr : selections.front();
            if (s.selectionHistoryOpen && !table.selected.empty()) {
                found.reset();
                for (const auto& report : selections)
                    if (SelectionKey(*report) == table.selected) found = report;
            }
            if (!found) {
                w::EmptyState(i18n::Text("Select a captured reference."));
            } else {
                const auto& report = *found;
                const auto& reference = w::Obj(report, "reference");
                const auto& base = w::Obj(report, "base");
                const auto& havok = w::Obj(report, "havok");
                const auto& missing = w::Arr(report, "missingTextures");
                w::Title(w::First({w::Str(reference, "name"), w::Str(reference, "editorID"), w::Str(w::Obj(report, "geometry"), "name")}, i18n::Text("Console click")));
                if (report.contains("note")) w::Wrapped(w::Str(report, "note"));
                if (report.contains("error")) w::Wrapped(w::Str(report, "error"));
                w::Muted(i18n::Format("Captured {} · {}", w::Str(report, "capturedAt"), PluginLabel(reference)));
                const bool has3D = w::Bool(havok, "has3D");
                w::Badge(has3D ? i18n::Text("3D loaded") : i18n::Text("No live 3D"), has3D ? w::Tone::Ok : w::Tone::Warn);
                ImGui::SameLine();
                const auto collision = w::Num(havok, "collisionObjects");
                w::Badge(i18n::Format("{:.0f} collision objects", collision), collision > 0 ? w::Tone::Neutral : w::Tone::Warn);
                ImGui::SameLine();
                w::Badge(i18n::Format("{} missing textures", missing.size()), missing.empty() ? w::Tone::Neutral : w::Tone::Error);
                ImGui::BeginChild("##selScroll", {0, 0});
                if (w::BeginProperties("##selProps")) {
                    w::Property(i18n::Text("Reference FormID"), w::Hex(w::Str(reference, "formID")), true);
                    w::Property(i18n::Text("Reference EditorID"), w::Str(reference, "editorID"), true);
                    OverrideProperty(reference);
                    w::Property(i18n::Text("Base FormID"), w::Hex(w::Str(base, "formID")), true);
                    w::Property(i18n::Text("Base EditorID"), w::Str(base, "editorID"), true);
                    OverrideProperty(base);
                    w::Property(i18n::Text("Root node"), w::Str(havok, "rootNode"), true);
                    w::Property(i18n::Text("Scene objects"), w::Str(havok, "sceneObjects", "0"));
                    w::Property(i18n::Text("Geometries"), w::Str(havok, "geometries", "0"));
                    w::Property(i18n::Text("Cell Havok world"), w::Bool(havok, "cellHavokWorld") ? i18n::Text("Yes") : i18n::Text("No"));
                    w::Property(i18n::Text("Extra Havok"), w::Bool(havok, "extraHavok") ? i18n::Text("Yes") : i18n::Text("No"));
                    w::Property(i18n::Text("Saved Havok data"), w::Bool(havok, "extraSavedHavok") ? i18n::Text("Yes") : i18n::Text("No"));
                    w::EndProperties();
                }
                if (w::Button(i18n::Text("Copy base FormID").c_str(), !w::Str(base, "formID").empty())) CopyFormID(w::Str(base, "formID"));
                ImGui::SameLine();
                if (w::Button(i18n::Text("Copy reference FormID").c_str(), !w::Str(reference, "formID").empty())) CopyFormID(w::Str(reference, "formID"));
                ImGui::SameLine();
                if (w::Button(i18n::Text("Copy JSON").c_str())) Post("copyText", {{"text", Pretty(report)}});
                if (report.contains("pickMethod")) w::Muted(i18n::Format("Pick method: {}", w::Str(report, "pickMethod")));
                if (report.contains("collisionHit") && !report["collisionHit"].is_null()) JsonCard(i18n::Text("Collision ray hit").c_str(), report["collisionHit"], query, ImGui::GetContentRegionAvail().x);
                if (report.contains("geometry")) JsonCard(i18n::Text("Clicked geometry").c_str(), report["geometry"], query, ImGui::GetContentRegionAvail().x);
                if (report.contains("f4fs")) JsonCard(i18n::Text("F4FS materials").c_str(), report["f4fs"], query, ImGui::GetContentRegionAvail().x);
                if (report.contains("playerCell")) JsonCard(i18n::Text("Player cell context").c_str(), report["playerCell"], query, ImGui::GetContentRegionAvail().x);
                w::Heading(i18n::Text("Missing live texture bindings"), static_cast<int>(missing.size()));
                int matched = 0;
                for (const auto& texture : missing) {
                    if (!w::Matches(texture, query)) continue;
                    ++matched;
                    w::Mono(w::Str(texture, "path"), theme::Error);
                    w::Muted(i18n::Format("Geometry {} · slot {}", w::Str(texture, "geometry", "—"), w::Str(texture, "slot")));
                }
                if (matched == 0)
                    w::Muted(!missing.empty() && !query.empty() ? i18n::Text("No texture warnings match the search.")
                                                               : i18n::Text("No missing diffuse or normal bindings were found on the live geometry."));
                ImGui::EndChild();
            }
        }
        EndDetail();
    }

    void Loading(UiState& s) {
        const auto diagnosticsSnapshot = Model::Get().Get(Channel::Diagnostics);
        const auto& diagnostics = Or(diagnosticsSnapshot);
        const auto& snapshot = w::Obj(diagnostics, "cell");
        const auto& cell = w::Obj(snapshot, "cell");
        const auto& loading = w::Obj(snapshot, "loading");
        const auto& scan = w::Obj(snapshot, "referenceScan");
        const auto query = req::Query(s);
        Header(i18n::Text("Cell & Loading"));
        RightTools(470);
        if (w::Button(i18n::Text("Refresh").c_str())) Post("requestDiagnostics", {{"scanReferences", false}});
        ImGui::SameLine();
        if (w::Primary(i18n::Text("Scan references").c_str())) Post("requestDiagnostics", {{"scanReferences", true}});
        ImGui::SameLine();
        if (w::Button(i18n::Text("Dump cell to log").c_str())) Post("dumpCell");
        ImGui::SameLine();
        if (w::Button(i18n::Text("Copy JSON").c_str())) Post("copyText", {{"text", Pretty(snapshot)}});

        if (snapshot.contains("error")) {
            w::Callout(w::Str(snapshot, "error"), w::Tone::Error);
        } else {
            const auto grid = cell.contains("gridX") ? std::format("{}, {}", w::Str(cell, "gridX"), w::Str(cell, "gridY"))
                                                     : w::Bool(cell, "interior") ? i18n::Text("Interior") : std::string("—");
            const auto scanned = [&](const char* key) { return scan.contains(key) ? w::Str(scan, key, "0") : i18n::Text("Scan needed"); };
            Cards({{"Cell", w::First({w::Str(cell, "name"), w::Str(cell, "editorID"), w::Str(cell, "formID")}, "—")},
                   {"FormID", w::Hex(w::Str(cell, "formID"))},
                   {"State", w::Str(cell, "state", "—")},
                   {"Grid / type", grid},
                   {"References", w::Str(cell, "referenceCount", "—")},
                   {"TES loading", loading.contains("loaded") ? std::format("{} / {}", w::Str(loading, "loaded"), w::Str(loading, "totalToLoad")) : "—"}});
            ImGui::Dummy({0, theme::Px(2)});
            Cards({{"3D loaded", scanned("loaded3D")},
                   {"Model-backed, no 3D", scanned("modelBackedWithout3D")},
                   {"Missing models", scanned("missingModels")},
                   {"Current grid", loading.contains("currentGridX") ? std::format("{}, {}", w::Str(loading, "currentGridX"), w::Str(loading, "currentGridY")) : "—"},
                   {"Queued grid", loading.contains("queuedGridX") ? std::format("{}, {}", w::Str(loading, "queuedGridX"), w::Str(loading, "queuedGridY")) : "—"},
                   {"Havok world", w::Bool(cell, "havokWorld") ? i18n::Text("Present") : i18n::Text("Missing")}});
        }

        const float half = (ImGui::GetContentRegionAvail().y - theme::Px(10)) / 2;
        nlohmann::json candidates = nlohmann::json::array();
        for (const auto& candidate : w::Arr(snapshot, "candidates")) {
            if (!w::Matches(candidate, query)) continue;
            const auto& reference = w::Obj(candidate, "reference");
            const auto& base = w::Obj(candidate, "base");
            const auto& record = w::Str(base, "plugin").empty() ? reference : base;
            candidates.push_back({{"reason", w::Str(candidate, "reason")},
                                  {"name", w::First({w::Str(reference, "name"), w::Str(reference, "editorID"), w::Str(base, "name"), w::Str(base, "editorID")},
                                                    i18n::Text("Unnamed reference"))},
                                  {"plugin", w::Str(record, "plugin")},
                                  {"lastOverride", WinningOverride(record)},
                                  {"model", w::Str(candidate, "model")},
                                  {"formID", w::Str(reference, "formID")}});
        }
        w::Heading(i18n::Text("Unattached 3D candidates"), static_cast<int>(candidates.size()));
        const std::array candidateColumns{
            w::Column{"Reason", "reason", 200}, w::Column{"Name", "name"}, PluginColumn(), w::Column{"Model", "model", 0, true},
        };
        w::Table("##candidates", candidateColumns, candidates, Table(s, "candidates"), "formID", 36,
                 [](const nlohmann::json& row, int) {
                     if (w::Icon("copy", icon::Copy, i18n::Text("Copy FormID").c_str())) CopyFormID(w::Str(row, "formID"));
                 },
                 half - theme::Px(30));
        if (candidates.empty()) w::Muted(i18n::Text("Run \xE2\x80\x9CScan references\xE2\x80\x9D to find model-backed references whose 3D is not attached."));

        nlohmann::json events = nlohmann::json::array();
        for (const auto& event : w::Arr(w::Obj(diagnostics, "loading"), "events")) {
            if (!w::Matches(event, query)) continue;
            const auto& eventCell = w::Obj(event, "cell");
            events.push_back({{"time", w::Str(event, "time")}, {"event", w::Str(event, "event")},
                              {"cell", w::First({w::Str(eventCell, "name"), w::Str(eventCell, "editorID"), w::Str(eventCell, "formID")}, "—")},
                              {"state", w::Str(event, "state")}, {"formID", w::Str(eventCell, "formID")}});
        }
        w::Heading(i18n::Text("Cell loading events"), static_cast<int>(events.size()));
        auto& eventTable = Table(s, "events");
        const std::array eventColumns{
            w::Column{"Time", "time", 90, true}, w::Column{"Event", "event", 180}, w::Column{"Cell", "cell"}, w::Column{"State", "state", 120},
        };
        w::Table("##events", eventColumns, events, eventTable, "time", 36, [](const nlohmann::json& row, int) {
            if (!w::Str(row, "formID").empty() && w::Icon("copy", icon::Copy, i18n::Text("Copy FormID").c_str())) CopyFormID(w::Str(row, "formID"));
        });
    }

    void Commands(UiState& s) {
        Header(i18n::Text("Commands"));
        const auto query = req::Query(s);
        const float left = ImGui::GetContentRegionAvail().x * 0.55F;
        ImGui::BeginChild("##commandsLeft", {left, 0});
        w::Heading(i18n::Text("Console command"));
        ImGui::SetNextItemWidth(ImGui::GetContentRegionAvail().x - theme::Px(80));
        bool run = false;
        {
            w::FontScope mono(theme::CurrentFonts().mono, theme::MonoSize + 1);
            run = ImGui::InputTextWithHint("##raw", "player.additem f 100", s.rawCommand, sizeof(s.rawCommand), ImGuiInputTextFlags_EnterReturnsTrue);
        }
        ImGui::SameLine();
        if (w::Primary(i18n::Text("Run").c_str(), s.rawCommand[0] != '\0', {theme::Px(70), 0}) || (run && s.rawCommand[0])) {
            Post("executeCommand", {{"command", std::string(s.rawCommand)}});
            ImGui::SetKeyboardFocusHere(-1);
        }
        if (w::Button(i18n::Text("Dump equipped weapon to log").c_str())) Post("dumpEquippedWeapon");

        const auto commandsSnapshot = Model::Get().Get(Channel::Commands);
        const auto& commands = w::Arr(Or(commandsSnapshot), "commands");
        const auto favoritesSnapshot = Model::Get().Get(Channel::Workspace);
        const auto& favorites = w::Arr(Or(favoritesSnapshot), "favoriteCommands");
        const auto isFavorite = [&](const std::string& id) {
            return std::ranges::any_of(favorites, [&](const nlohmann::json& entry) { return entry.is_string() && entry.get<std::string>() == id; });
        };
        std::vector<const nlohmann::json*> matches;
        for (const auto& command : commands)
            if (w::Matches(command, query)) matches.push_back(&command);
        w::Heading(i18n::Text("Presets"), static_cast<int>(matches.size()));
        w::Muted(i18n::Text("Saved presets: open the enhanced console > Presets to edit or load a batch."));
        if (ImGui::BeginTable("##presets", 3, ImGuiTableFlags_RowBg | ImGuiTableFlags_ScrollY | ImGuiTableFlags_BordersInnerH | ImGuiTableFlags_PadOuterX)) {
            ImGui::TableSetupColumn(i18n::Text("Preset").c_str(), ImGuiTableColumnFlags_WidthStretch);
            ImGui::TableSetupColumn(i18n::Text("Category").c_str(), ImGuiTableColumnFlags_WidthFixed, theme::Px(110));
            ImGui::TableSetupColumn("##run", ImGuiTableColumnFlags_WidthFixed, theme::Px(96));
            ImGuiListClipper clipper;
            clipper.Begin(static_cast<int>(matches.size()));
            while (clipper.Step()) for (int index = clipper.DisplayStart; index < clipper.DisplayEnd; ++index) {
                const auto& command = *matches[index];
                ImGui::TableNextRow(ImGuiTableRowFlags_None, theme::Px(44));
                ImGui::PushID(index);
                const auto id = w::Str(command, "id");
                ImGui::TableSetColumnIndex(0);
                ImGui::TextUnformatted(w::Str(command, "name").c_str());
                w::Mono(w::Str(command, "command"), theme::Faint);
                ImGui::TableSetColumnIndex(1);
                ImGui::AlignTextToFramePadding();
                w::Muted(w::Str(command, "category"));
                ImGui::TableSetColumnIndex(2);
                const bool favorite = isFavorite(id);
                if (w::Icon("fav", icon::Star, i18n::Text("Favorite").c_str(), favorite)) Post("toggleCommandFavorite", {{"preset", id}});
                ImGui::SameLine(0, theme::Px(4));
                if (w::Button((command.value("custom", false) ? i18n::Text("Saved") : i18n::Text("Run")).c_str(), !command.value("custom", false), {theme::Px(52), 0})) Post("runCommandPreset", {{"preset", id}});
                ImGui::PopID();
            }
            ImGui::EndTable();
        }
        ImGui::EndChild();

        ImGui::SameLine(0, theme::Px(14));
        ImGui::PushStyleColor(ImGuiCol_ChildBg, theme::Surface);
        ImGui::BeginChild("##fov", {0, 0}, ImGuiChildFlags_Borders | ImGuiChildFlags_AlwaysUseWindowPadding);
        const auto fovSnapshot = Model::Get().Get(Channel::CameraFov);
        const auto& fov = Or(fovSnapshot);
        const bool enabled = w::Bool(fov, "enabled");
        w::Title(i18n::Text("Camera FOV"));
        w::Muted(i18n::Text("Overrides the engine field-of-view settings live and saves them to the config."));
        if (w::Switch(i18n::Text("Override enabled").c_str(), enabled)) Post("setCameraFov", {{"enabled", !enabled}});
        ImGui::Dummy({0, theme::Px(4)});
        const float minimum = static_cast<float>(w::Num(fov, "minimum", 50)), maximum = static_cast<float>(w::Num(fov, "maximum", 130));
        static std::map<std::string, float, std::less<>> dragging;
        for (const auto& field : w::Arr(fov, "fields")) {
            const auto key = w::Str(field, "key");
            ImGui::PushID(key.c_str());
            ImGui::TextUnformatted(i18n::Text(w::Str(field, "label")).c_str());
            ImGui::SameLine();
            w::Muted(i18n::Format("vanilla {:.0f}", w::Num(field, "vanilla")));
            auto found = dragging.find(key);
            float value = found != dragging.end() ? found->second : static_cast<float>(w::Num(field, "value"));
            ImGui::BeginDisabled(!enabled);
            ImGui::SetNextItemWidth(-1);
            if (ImGui::SliderFloat("##fov", &value, minimum, maximum, "%.0f")) dragging[key] = value;
            if (ImGui::IsItemDeactivatedAfterEdit()) {
                Post("setCameraFov", {{"field", key}, {"value", std::round(value)}});
                dragging.erase(key);
            }
            ImGui::EndDisabled();
            ImGui::PopID();
        }
        ImGui::Dummy({0, theme::Px(4)});
        if (w::Button(i18n::Text("Reset to vanilla").c_str())) Post("setCameraFov", {{"reset", true}});
        ImGui::Dummy({0, theme::Px(10)});
        w::Title(i18n::Text("Film camera"));
        w::Muted(i18n::Text("Films you, your mount or your vehicle in third person. You still move and aim the way you face."));
        static const nlohmann::json none = nlohmann::json::object();
        const auto film = fov.is_object() && fov.contains("film") ? fov["film"] : none;
        const bool filming = w::Bool(film, "enabled");
        if (w::Switch(i18n::Text("Enabled").c_str(), filming)) Post("setFilmCameraEnabled", {{"enabled", !filming}});
        const int shot = static_cast<int>(w::Num(film, "shot", -1));
        if (filming) {
            w::Muted(i18n::Format("Cut between the shots with {}. Frame the current one with {}.",
                hotkeys::Names({hotkeys::kFilmShots[0], hotkeys::kFilmShots[1], hotkeys::kFilmShots[2]}),
                hotkeys::Names({hotkeys::kFilmLeft, hotkeys::kFilmRight, hotkeys::kFilmUp, hotkeys::kFilmDown, hotkeys::kFilmCloser, hotkeys::kFilmFarther})));
            constexpr std::array shots{"Off", "Front", "Behind", "Side"};
            if (const int clicked = w::Segmented("##filmShot", shots, shot + 1); clicked >= 0 && clicked != shot + 1) Post("setFilmCamera", {{"shot", clicked - 1}});
        }
        if (shot >= 0) {
            const auto slider = [&](const char* label, const char* key, float low, float high, const char* format) {
                ImGui::TextUnformatted(i18n::Text(label).c_str());
                const auto found = dragging.find(key);
                float value = found != dragging.end() ? found->second : static_cast<float>(w::Num(film, key));
                ImGui::PushID(key);
                ImGui::SetNextItemWidth(-1);
                if (ImGui::SliderFloat("##film", &value, low, high, format)) dragging[key] = value;
                if (ImGui::IsItemDeactivatedAfterEdit()) {
                    Post("setFilmCamera", {{key, value}});
                    dragging.erase(key);
                }
                ImGui::PopID();
            };
            slider("Around you (0 behind, 90 right, 180 front)", "angle", -180.0F, 180.0F, "%.0f");
            slider("Height", "height", -60.0F, 85.0F, "%.0f");
            slider("Distance", "distance", 0.25F, 8.0F, "%.2f");
            if (w::Button(i18n::Text("Reset this shot").c_str())) Post("setFilmCamera", {{"reset", true}});
        }
        ImGui::EndChild();
        ImGui::PopStyleColor();
    }

    void Variables(UiState& s) {
        const auto pageSnapshot = Model::Get().Get(Channel::Variables);
        const auto& page = Or(pageSnapshot);
        auto& table = Table(s, "variables");
        const auto meta = Meta(page, table);
        Header(i18n::Text("Globals / Settings"));
        if (const int delta = CountAndPager(meta, i18n::Text("variables")); delta != 0) req::Variables(s, meta.page + delta);
        constexpr std::array kinds{"globals", "gameSettings"};
        constexpr std::array labels{"Plugin globals", "Engine game settings"};
        const int current = s.variableKind == "gameSettings" ? 1 : 0;
        if (const int clicked = w::Segmented("##kind", labels, current); clicked >= 0 && clicked != current) {
            s.variableKind = kinds[static_cast<std::size_t>(clicked)];
            s.variableInputs.clear();
            req::Variables(s, 0);
        }
        if (s.variableKind == "gameSettings") {
            ImGui::SameLine();
            ImGui::AlignTextToFramePadding();
            w::Muted(i18n::Text("Engine-wide; the plugin selection does not apply."));
        }

        const auto& rows = w::Arr(page, "rows");
        const auto valueText = [](const nlohmann::json& row) {
            const auto found = row.find("value");
            return found == row.end() ? std::string() : found->is_string() ? found->get<std::string>() : found->dump();
        };
        const std::array columns{
            w::Column{"Key", "name", 0, true, true,
                      [](const nlohmann::json& row) { return w::First({w::Str(row, "editorID"), w::Str(row, "key"), w::Str(row, "name")}, "—"); }},
            w::Column{"Type", "type", 90},
            w::Column{"Value", "value", 120, true, true, valueText},
            w::Column{"Plugin", "plugin", 0, false, true, [](const nlohmann::json& row) { return PluginLabel(row, i18n::Text("Engine-wide")); }},
            w::Column{"FormID", "formID", 92, true},
        };
        const auto kind = s.variableKind;
        const auto events = w::Table("##variables", columns, rows, table, kind == "gameSettings" ? "key" : "formID", 300, [&](const nlohmann::json& row, int) {
            const bool editable = w::Bool(row, "editable");
            const auto id = w::Str(row, "key") + "|" + w::Str(row, "formID");
            auto& text = s.variableInputs[id];
            if (text.empty()) text = valueText(row);
            char buffer[128]{};
            std::snprintf(buffer, sizeof(buffer), "%s", text.c_str());
            ImGui::BeginDisabled(!editable);
            ImGui::SetNextItemWidth(theme::Px(130));
            if (ImGui::InputText("##value", buffer, sizeof(buffer))) text = buffer;
            ImGui::SameLine(0, theme::Px(4));
            const auto send = [&](bool restore) {
                nlohmann::json value;
                if (w::Str(row, "type") == "Boolean") {
                    auto lower = text;
                    std::ranges::transform(lower, lower.begin(), [](char c) { return static_cast<char>(std::tolower(static_cast<unsigned char>(c))); });
                    value = lower == "1" || lower == "true" || lower == "yes" || lower == "on";
                } else {
                    value = std::strtod(text.c_str(), nullptr);
                }
                auto request = req::VariablesRequest(s, -1);
                request["action"] = "setVariable";
                request["kind"] = kind;
                request["key"] = w::Str(row, "key");
                if (!w::Str(row, "formID").empty()) request["formID"] = w::Str(row, "formID");
                request["value"] = value;
                request["restore"] = restore;
                Post(std::move(request));
                s.variableInputs.erase(id);
            };
            if (w::Button(i18n::Text("Set").c_str(), editable, {theme::Px(56), 0})) send(false);
            ImGui::SameLine(0, theme::Px(4));
            if (w::Button(i18n::Text("Restore").c_str(), editable, {theme::Px(78), 0})) send(true);
            ImGui::EndDisabled();
        });
        if (events.sortChanged) req::Variables(s, 0);
        if (rows.empty()) w::EmptyState(meta.loading ? i18n::Text("Loading variables…") : i18n::Text("No matching variables."));
    }

    void Workbench(UiState& s) {
        const auto workspaceSnapshot = Model::Get().Get(Channel::Workspace);
        const auto& workspace = Or(workspaceSnapshot);
        const auto query = req::Query(s);
        Header(i18n::Text("Bookmarks / History"));
        RightTools(300);
        if (w::Button(i18n::Text("Export diagnostics").c_str())) Post("exportDiagnostics", {{"context", {{"activeTab", Info(s.page).id}, {"plugin", s.plugin}}}});
        ImGui::SameLine();
        if (w::Icon("refresh", icon::Refresh, i18n::Text("Refresh").c_str())) Post("requestWorkspaceState");
        if (const auto path = w::Str(workspace, "statePath"); !path.empty()) w::Muted(i18n::Format("Saved to {}", path));

        const float gap = theme::Px(12);
        const float width = (ImGui::GetContentRegionAvail().x - gap * 2) / 3;
        const auto column = [&](const char* id, const char* title, auto&& body) {
            ImGui::PushStyleColor(ImGuiCol_ChildBg, theme::Surface);
            ImGui::BeginChild(id, {width, 0}, ImGuiChildFlags_Borders | ImGuiChildFlags_AlwaysUseWindowPadding);
            w::Title(i18n::Text(title));
            body();
            ImGui::EndChild();
            ImGui::PopStyleColor();
        };
        const auto card = [](const std::string& title, const std::string& meta, ImU32 color = theme::Text) {
            ImGui::PushStyleColor(ImGuiCol_Text, color);
            ImGui::TextUnformatted(title.c_str());
            ImGui::PopStyleColor();
            w::Muted(meta);
        };

        column("##bookmarks", "Bookmarks", [&] {
            ImGui::SetNextItemWidth(ImGui::GetContentRegionAvail().x);
            ImGui::InputTextWithHint("##label", i18n::Text("Label (optional)").c_str(), s.bookmarkLabel, sizeof(s.bookmarkLabel));
            if (w::Primary(i18n::Text("Bookmark current location").c_str(), true, {-1, 0})) {
                Post("addBookmark", {{"kind", "location"}, {"label", std::string(s.bookmarkLabel)}});
                s.bookmarkLabel[0] = '\0';
            }
            ImGui::Separator();
            int index = 0;
            for (const auto& bookmark : w::Arr(workspace, "bookmarks")) {
                if (!w::Matches(bookmark, query)) continue;
                ImGui::PushID(index++);
                const auto id = w::Str(bookmark, "id");
                ImGui::BeginGroup();
                card(w::Str(bookmark, "label", i18n::Text("Bookmark")), std::format("{} · {}", w::Str(bookmark, "kind"), w::Str(bookmark, "createdAt")));
                ImGui::EndGroup();
                ImGui::SameLine(ImGui::GetContentRegionMax().x - theme::Px(96));
                if (w::Button(i18n::Text("Go").c_str(), true, {theme::Px(50), 0})) Post("teleportBookmark", {{"id", id}});
                ImGui::SameLine(0, theme::Px(4));
                if (w::Icon("remove", icon::Trash, i18n::Text("Remove").c_str())) Post("removeBookmark", {{"id", id}});
                ImGui::PopID();
            }
            if (index == 0) w::Muted(i18n::Text("No saved bookmarks."));
        });
        ImGui::SameLine(0, gap);
        column("##favorites", "Favorites", [&] {
            int index = 0;
            for (const auto& favorite : w::Arr(workspace, "favorites")) {
                if (!w::Matches(favorite, query)) continue;
                ImGui::PushID(index++);
                const auto formID = w::Str(favorite, "formID");
                const auto kind = w::Str(favorite, "kind");
                ImGui::BeginGroup();
                card(w::First({w::Str(favorite, "name"), w::Str(favorite, "editorID"), formID}), std::format("{} · {}", kind, w::Hex(formID)));
                ImGui::EndGroup();
                ImGui::SameLine(ImGui::GetContentRegionMax().x - theme::Px(96));
                if (w::Button(i18n::Text("Use").c_str(), true, {theme::Px(50), 0})) {
                    static const std::map<std::string, std::string, std::less<>> actions{
                        {"creatures", "spawnCreature"}, {"weathers", "forceWeather"}, {"interiors", "teleportInteriorCell"},
                        {"exteriorCells", "teleportExteriorCell"}, {"worldspaces", "teleportWorldspace"}, {"spells", "addSpell"}};
                    const bool inventory = kind == "ammo" || kind == "aid" || kind == "misc" || kind == "keys" || kind == "books" ||
                                           kind == "weapons" || kind == "armor" || kind == "clothing";
                    const auto found = actions.find(kind);
                    Post(inventory ? "addItem" : found != actions.end() ? found->second.c_str() : "spawnForm", {{"formID", formID}, {"count", 1}});
                }
                ImGui::SameLine(0, theme::Px(4));
                if (w::Icon("remove", icon::Trash, i18n::Text("Remove").c_str())) Post("toggleFavorite", {{"formID", formID}, {"kind", kind}});
                ImGui::PopID();
            }
            if (index == 0) w::Muted(i18n::Text("Star forms in the catalogs to keep them here."));
        });
        ImGui::SameLine(0, gap);
        column("##history", "History", [&] {
            if (w::Button(i18n::Text("Clear history").c_str(), true, {-1, 0})) Post("clearHistory");
            ImGui::Separator();
            int index = 0;
            for (const auto& entry : w::Arr(workspace, "history")) {
                if (!w::Matches(entry, query)) continue;
                ++index;
                const bool ok = w::Bool(entry, "success");
                card(std::format("{} · {}", w::Str(entry, "action", i18n::Text("Action")), ok ? i18n::Text("OK") : i18n::Text("Failed")),
                     std::format("{} · {}", w::Str(entry, "time"), w::Str(entry, "message")), ok ? theme::Text : theme::Error);
            }
            if (index == 0) w::Muted(i18n::Text("No actions recorded this session."));
        });
    }
}
