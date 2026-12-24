#include "ui/Pages.h"

#include "ui/Post.h"
#include "ui/ConsoleSelection.h"
#include "ui/UiText.h"

#include <algorithm>
#include <cmath>
#include <format>

namespace fusiontools::ui::pages {
    void OverrideProperty(const nlohmann::json& form) {
        if (const auto winner = WinningOverride(form); !winner.empty()) w::Property(i18n::Text("Winning override"), winner);
    }

    w::Column PluginColumn() {
        return {"Plugin", "plugin", 0, false, true, [](const nlohmann::json& row) { return PluginLabel(row, "—"); }};
    }

    std::vector<w::Column> WithPluginColumn(const UiState& s, std::span<const w::Column> columns) {
        std::vector<w::Column> result(columns.begin(), columns.end());
        if (!s.allPlugins) return result;
        const auto formID = std::ranges::find_if(result, [](const w::Column& column) { return std::string_view(column.key) == "formID"; });
        result.insert(formID, PluginColumn());
        return result;
    }

    const nlohmann::json& Or(const JsonPtr& value) {
        static const nlohmann::json empty = nlohmann::json::object();
        return value ? *value : empty;
    }

    std::string Thousands(double value) {
        auto digits = std::format("{:.0f}", std::abs(value));
        for (auto i = static_cast<int>(digits.size()) - 3; i > 0; i -= 3) digits.insert(static_cast<std::size_t>(i), ",");
        return value < 0 ? "-" + digits : digits;
    }

    bool IsFavorite(std::string_view formID, std::string_view kind) {
        const auto workspace = Model::Get().Get(Channel::Workspace);
        for (const auto& favorite : w::Arr(Or(workspace), "favorites"))
            if (w::Str(favorite, "formID") == formID && w::Str(favorite, "kind") == kind) return true;
        return false;
    }

    void CopyFormID(std::string_view formID) { Post("copyFormID", {{"formID", formID}}); }

    void AddToSelectedActor(std::string_view formID, int count, bool inventoryItem, ImVec2 size, int ammoCount, bool spell, bool equippable) {
        const auto snapshot = Model::Get().Get(Channel::ConsoleTarget);
        const auto& target = Or(snapshot);
        const auto id = SelectedNpcID(target);
        if (w::Button(i18n::Text("Add to selected actor").c_str(), !id.empty() && !formID.empty() && inventoryItem, size)) {
            if (spell) Post("addSpell", {{"targetID", id}, {"formID", formID}});
            else Post("consoleSelectionAction", {{"operation", "addItem"}, {"targetID", id}, {"formID", formID}, {"count", count}, {"ammoCount", ammoCount}});
        }
        if (equippable && w::Button(i18n::Text("Equip on selected actor").c_str(), !id.empty() && !formID.empty(), size))
            Post("consoleSelectionAction", {{"operation", "addAndEquip"}, {"targetID", id}, {"formID", formID}, {"ammoCount", ammoCount}});
        const auto& reference = w::Obj(target, "reference");
        w::Wrapped(id.empty() ? i18n::Text("Select an NPC in the console to enable this action.") :
            i18n::Format("Selected: {} ({})", w::First({w::Str(reference, "name"), w::Str(reference, "editorID")}, "NPC"), id), theme::Muted);
    }

    void ItemFlags(const nlohmann::json& item) {
        for (const auto& [key, label] : {std::pair{"recordFlags", "Record flags"}, {"weaponFlags", "Weapon flags"}}) {
            const auto& flags = w::Obj(item, key);
            if (flags.empty()) continue;
            w::Heading(i18n::Text(label));
            w::Mono(w::Str(flags, "raw"), theme::Muted);
            std::string names;
            for (const auto& name : w::Arr(flags, "set")) {
                if (!names.empty()) names += ", ";
                names += name.get<std::string>();
            }
            w::Wrapped(names.empty() ? i18n::Text("None set") : names);
        }
    }

    void Header(std::string_view title, std::string_view count) {
        w::Title(title);
        if (!count.empty()) {
            ImGui::SameLine(0, theme::Px(12));
            const float offset = theme::Px(theme::TitleSize - theme::BodySize) * 0.55F;
            ImGui::SetCursorPosY(ImGui::GetCursorPosY() + offset);
            ImGui::PushStyleColor(ImGuiCol_Text, theme::Muted);
            ImGui::TextUnformatted(count.data(), count.data() + count.size());
            ImGui::PopStyleColor();
        }
    }

    void RightTools(float width) {
        ImGui::SameLine();
        const float x = ImGui::GetWindowContentRegionMax().x - theme::Px(width);
        if (x > ImGui::GetCursorPosX()) ImGui::SetCursorPosX(x);
    }

    bool BeginList(float detailWidth) {
        // The detail pane gives up width first on narrow windows so the list keeps its columns.
        const float avail = ImGui::GetContentRegionAvail().x;
        const float width = detailWidth > 0 ? avail - std::min(theme::Px(detailWidth), avail * 0.36F) - theme::Px(14) : 0.0F;
        return ImGui::BeginChild("##list", {width, 0}, ImGuiChildFlags_None, ImGuiWindowFlags_NoScrollbar);
    }

    void EndList() { ImGui::EndChild(); }

    bool BeginDetail(float detailWidth) {
        ImGui::SameLine(0, theme::Px(14));
        ImGui::PushStyleColor(ImGuiCol_ChildBg, theme::Surface);
        ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, {theme::Px(16), theme::Px(14)});
        const bool open = ImGui::BeginChild("##detail", {0, 0}, ImGuiChildFlags_Borders | ImGuiChildFlags_AlwaysUseWindowPadding);
        ImGui::PopStyleVar();
        ImGui::PopStyleColor();
        return open;
    }

    void EndDetail() { ImGui::EndChild(); }

    PageMeta Meta(const nlohmann::json& page, const TableState& table) {
        PageMeta meta;
        meta.page = static_cast<int>(w::Num(page, "page"));
        meta.pageCount = std::max(1, static_cast<int>(w::Num(page, "pageCount", 1)));
        meta.totalMatches = w::Num(page, "totalMatches");
        meta.totalForPlugin = w::Num(page, "totalForPlugin");
        meta.loading = static_cast<std::uint64_t>(w::Num(page, "requestID")) != table.pendingRequest;
        return meta;
    }

    int CountAndPager(const PageMeta& meta, std::string_view noun) {
        const auto text = std::format("{} / {} {}", Thousands(meta.totalMatches), Thousands(meta.totalForPlugin), noun);
        RightTools(ImGui::CalcTextSize(text.c_str()).x / theme::Scale() + 150);
        ImGui::AlignTextToFramePadding();
        ImGui::PushStyleColor(ImGuiCol_Text, meta.loading ? theme::Faint : theme::Muted);
        ImGui::TextUnformatted(text.c_str());
        ImGui::PopStyleColor();
        ImGui::SameLine(0, theme::Px(10));
        return w::Pager("##pager", meta.page, meta.pageCount);
    }
}
