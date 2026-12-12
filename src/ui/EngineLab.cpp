#include "ui/EngineLab.h"

#include "ui/Model.h"
#include "ui/Post.h"
#include "ui/UiText.h"
#include "ui/Widgets.h"

#include <algorithm>
#include <array>
#include <cfloat>
#include <chrono>
#include <format>
#include <vector>

namespace fusiontools::ui::lab {
    namespace {
        using Clock = std::chrono::steady_clock;
        constexpr std::size_t kHistory = 240;

        struct Ring {
            std::array<float, kHistory> values{};
            std::size_t count = 0, next = 0;
            void Push(float value) {
                values[next] = value;
                next = (next + 1) % values.size();
                count = std::min(count + 1, values.size());
            }
            void Clear() { *this = {}; }
            std::vector<float> Ordered() const {
                std::vector<float> result;
                result.reserve(count);
                for (std::size_t i = 0; i < count; ++i) result.push_back(values[(next + values.size() - count + i) % values.size()]);
                return result;
            }
        };

        struct State {
            Clock::time_point nextStreamingRequest{};
            bool streamingPaused = false;
            Ring requested, loaded, references, events;
            std::uint64_t previousLoadingEventCount = 0;
            JsonPtr sampled;
            nlohmann::json cell = nlohmann::json::object();
            nlohmann::json scannedCell;
            nlohmann::json loading = nlohmann::json::object();
            Clock::time_point nextWorldRequest{};
        };

        State& S() {
            static State state;
            return state;
        }

        std::string MetricText(double value, int decimals) {
            if (decimals == 0) return std::format("{:.0f}", value);
            if (decimals == 1) return std::format("{:.1f}", value);
            if (decimals == 2) return std::format("{:.2f}", value);
            return std::format("{:.3f}", value);
        }

        void PlotMetric(const char* label, const std::vector<float>& values, std::string_view unit, int decimals, float scaleMaximum,
                        float height, bool histogram = false) {
            if (values.empty()) return;
            const std::string_view text(label);
            const auto visible = text.substr(0, text.find("##"));
            const auto id = std::format("##plot-{}", text);
            const auto [minimum, maximum] = std::ranges::minmax_element(values);
            double total = 0.0;
            for (const auto value : values) total += value;
            const auto average = total / static_cast<double>(values.size());
            ImGui::PushStyleColor(ImGuiCol_Text, theme::Text);
            ImGui::TextUnformatted(visible.data(), visible.data() + visible.size());
            ImGui::PopStyleColor();
            ImGui::SameLine();
            ImGui::PushStyleColor(ImGuiCol_Text, theme::Muted);
            ImGui::TextUnformatted(i18n::Format("now {} {}   avg {}   min {}   max {}", MetricText(values.back(), decimals), unit,
                                                MetricText(average, decimals), MetricText(*minimum, decimals),
                                                MetricText(*maximum, decimals)).c_str());
            ImGui::PopStyleColor();
            const ImVec2 size{-1.0F, theme::Px(height)};
            if (histogram)
                ImGui::PlotHistogram(id.c_str(), values.data(), static_cast<int>(values.size()), 0, nullptr, 0.0F, scaleMaximum, size);
            else
                ImGui::PlotLines(id.c_str(), values.data(), static_cast<int>(values.size()), 0, nullptr, 0.0F, scaleMaximum, size);
            ImGui::Dummy({0, theme::Px(4)});
        }

        void StatCards(std::initializer_list<std::pair<const char*, std::string>> cards) {
            const float gap = theme::Px(10);
            const float width = (ImGui::GetContentRegionAvail().x - gap * static_cast<float>(cards.size() - 1)) / static_cast<float>(cards.size());
            const float height = theme::Px(62);
            auto* list = ImGui::GetWindowDrawList();
            const auto& fonts = theme::CurrentFonts();
            int i = 0;
            for (const auto& [label, value] : cards) {
                if (i++ > 0) ImGui::SameLine(0, gap);
                const auto pos = ImGui::GetCursorScreenPos();
                list->AddRectFilled(pos, {pos.x + width, pos.y + height}, theme::Surface, theme::Px(6));
                list->AddRect(pos, {pos.x + width, pos.y + height}, theme::Border, theme::Px(6));
                list->AddText(fonts.body, theme::Px(theme::SmallSize), {pos.x + theme::Px(12), pos.y + theme::Px(9)}, theme::Muted, label);
                list->AddText(fonts.bold, theme::Px(theme::HeadingSize), {pos.x + theme::Px(12), pos.y + theme::Px(28)}, theme::Text, value.c_str());
                ImGui::Dummy({width, height});
            }
        }

    }

    void DrawStreaming() {
        auto& s = S();
        const auto now = Clock::now();
        // Draw runs on the render thread, so the engine is read on the game thread and arrives through the channel.
        if (!s.streamingPaused && now >= s.nextStreamingRequest) {
            Post("requestDiagnostics", {{"scanReferences", false}});
            s.nextStreamingRequest = now + std::chrono::milliseconds(500);
        }
        if (const auto diagnostics = Model::Get().Get(Channel::Diagnostics); diagnostics && diagnostics != s.sampled) {
            s.sampled = diagnostics;
            const auto& snapshot = w::Obj(*diagnostics, "cell");
            if (snapshot.contains("referenceScan")) s.scannedCell = snapshot;
            if (!s.streamingPaused) {
                s.cell = snapshot;
                s.loading = w::Obj(*diagnostics, "loading");
                const auto& cell = w::Obj(snapshot, "cell");
                const auto& loading = w::Obj(snapshot, "loading");
                const auto total = static_cast<std::uint64_t>(w::Num(s.loading, "total"));
                s.requested.Push(static_cast<float>(w::Num(loading, "totalToLoad")));
                s.loaded.Push(static_cast<float>(w::Num(loading, "loaded")));
                s.references.Push(static_cast<float>(w::Num(cell, "referenceCount")));
                s.events.Push(static_cast<float>(total >= s.previousLoadingEventCount ? total - s.previousLoadingEventCount : 0));
                s.previousLoadingEventCount = total;
            }
        }
        if (w::Button((s.streamingPaused ? i18n::Text("Resume sampling") : i18n::Text("Pause sampling")).c_str())) s.streamingPaused = !s.streamingPaused;
        ImGui::SameLine();
        if (w::Button(i18n::Text("Reset graphs").c_str())) {
            s.requested.Clear();
            s.loaded.Clear();
            s.references.Clear();
            s.events.Clear();
        }
        ImGui::SameLine();
        if (w::Button(i18n::Text("Scan current cell").c_str())) Post("requestDiagnostics", {{"scanReferences", true}});
        ImGui::SameLine();
        if (w::Button(i18n::Text("Export streaming capture").c_str())) {
            nlohmann::json samples = nlohmann::json::array();
            const auto requested = s.requested.Ordered(), loaded = s.loaded.Ordered(), references = s.references.Ordered(),
                       events = s.events.Ordered();
            for (std::size_t i = 0; i < requested.size(); ++i)
                samples.push_back({{"totalToLoad", requested[i]}, {"loaded", loaded[i]}, {"cellReferences", references[i]}, {"events", events[i]}});
            Post("exportDiagnostics",
                 {{"context", {{"source", "nativeEngineLab"}, {"samplePeriodMilliseconds", 500}, {"streamingGraph", std::move(samples)}}}});
        }

        const auto& cell = w::Obj(s.cell, "cell");
        const auto& loading = w::Obj(s.cell, "loading");
        StatCards({{i18n::Text("Cell").c_str(), w::First({w::Str(cell, "editorID"), w::Str(cell, "name")}, "—")},
                   {i18n::Text("State").c_str(), w::Str(cell, "state", "—")},
                   {i18n::Text("References").c_str(), w::Str(cell, "referenceCount", "—")},
                   {i18n::Text("Loaded / total").c_str(), std::format("{} / {}", w::Str(loading, "loaded", "—"), w::Str(loading, "totalToLoad", "—"))},
                   {i18n::Text("Grid now / queued").c_str(), std::format("{},{}  ·  {},{}", w::Str(loading, "currentGridX", "—"), w::Str(loading, "currentGridY", "—"),
                                                     w::Str(loading, "queuedGridX", "—"), w::Str(loading, "queuedGridY", "—"))}});

        ImGui::BeginChild("##streaming", {0, 0});
        PlotMetric((i18n::Text("TES requested load total") + "##streaming").c_str(), s.requested.Ordered(), i18n::Text("objects"), 0, FLT_MAX, 80.0F);
        PlotMetric((i18n::Text("TES completed load total") + "##streaming").c_str(), s.loaded.Ordered(), i18n::Text("objects"), 0, FLT_MAX, 80.0F);
        PlotMetric((i18n::Text("References in current cell") + "##streaming").c_str(), s.references.Ordered(), i18n::Text("references"), 0, FLT_MAX, 80.0F);
        PlotMetric((i18n::Text("Cell/loading event activity") + "##streaming").c_str(), s.events.Ordered(), i18n::Text("events per 500 ms"), 0, FLT_MAX, 80.0F, true);
        w::Muted(i18n::Text("Rolling window: 120 seconds. These are TES/cell signals, not ResourceDB queue counters.").c_str());

        w::Heading(i18n::Text("Loading event timeline").c_str(), static_cast<int>(w::Arr(s.loading, "events").size()));
        if (ImGui::BeginTable("loading-events", 6, ImGuiTableFlags_RowBg | ImGuiTableFlags_Resizable | ImGuiTableFlags_BordersInnerH |
                                                       ImGuiTableFlags_ScrollY,
                              {0, theme::Px(200)})) {
            ImGui::TableSetupScrollFreeze(0, 1);
            for (const auto* column : {"Time", "Event", "Detail", "Cell", "State", "Worldspace"}) ImGui::TableSetupColumn(i18n::Text(column).c_str());
            ImGui::TableHeadersRow();
            for (const auto& event : w::Arr(s.loading, "events")) {
                const auto& eventCell = w::Obj(event, "cell");
                const auto& worldspace = w::Obj(event, "worldspace");
                ImGui::TableNextRow();
                ImGui::TableSetColumnIndex(0);
                w::Mono(w::Str(event, "time"), theme::Muted);
                ImGui::TableSetColumnIndex(1);
                ImGui::TextUnformatted(w::Str(event, "event").c_str());
                ImGui::TableSetColumnIndex(2);
                ImGui::TextUnformatted(w::Str(event, "detail").c_str());
                ImGui::TableSetColumnIndex(3);
                ImGui::TextUnformatted(w::First({w::Str(eventCell, "editorID"), w::Str(eventCell, "formID")}).c_str());
                ImGui::TableSetColumnIndex(4);
                ImGui::TextUnformatted(w::Str(event, "state").c_str());
                ImGui::TableSetColumnIndex(5);
                ImGui::TextUnformatted(w::First({w::Str(worldspace, "editorID"), w::Str(worldspace, "formID")}).c_str());
            }
            ImGui::EndTable();
        }

        if (!s.scannedCell.is_null()) {
            const auto& scan = w::Obj(s.scannedCell, "referenceScan");
            w::Heading(i18n::Text("Current-cell resource scan").c_str());
            StatCards({{i18n::Text("Scanned").c_str(), w::Str(scan, "scanned", "0")},
                       {i18n::Text("Loaded 3D").c_str(), w::Str(scan, "loaded3D", "0")},
                       {i18n::Text("Model-backed without 3D").c_str(), w::Str(scan, "modelBackedWithout3D", "0")},
                       {i18n::Text("Missing models").c_str(), w::Str(scan, "missingModels", "0")}});
            if (ImGui::BeginTable("cell-resource-candidates", 5,
                                  ImGuiTableFlags_RowBg | ImGuiTableFlags_Resizable | ImGuiTableFlags_BordersInnerH | ImGuiTableFlags_ScrollY,
                                  {0, theme::Px(200)})) {
                ImGui::TableSetupScrollFreeze(0, 1);
                for (const auto* column : {"Reference", "Base", "Model", "Exists", "Reason"}) ImGui::TableSetupColumn(i18n::Text(column).c_str());
                ImGui::TableHeadersRow();
                for (const auto& candidate : w::Arr(s.scannedCell, "candidates")) {
                    const auto& reference = w::Obj(candidate, "reference");
                    const auto& base = w::Obj(candidate, "base");
                    ImGui::TableNextRow();
                    ImGui::TableSetColumnIndex(0);
                    w::Mono(w::Str(reference, "formID"));
                    ImGui::TableSetColumnIndex(1);
                    ImGui::TextUnformatted(w::First({w::Str(base, "editorID"), w::Str(base, "formID")}).c_str());
                    ImGui::TableSetColumnIndex(2);
                    w::Mono(w::Str(candidate, "model"), theme::Muted);
                    ImGui::TableSetColumnIndex(3);
                    ImGui::TextUnformatted(w::Str(candidate, "modelExists", i18n::Text("unchecked").c_str()).c_str());
                    ImGui::TableSetColumnIndex(4);
                    ImGui::TextUnformatted(w::Str(candidate, "reason").c_str());
                }
                ImGui::EndTable();
            }
        }

        w::Heading(i18n::Text("Surviving FO4 diagnostic commands").c_str());
        for (const auto& [label, command] : std::initializer_list<std::pair<const char*, const char*>>{
                 {"Output texture use map", "OutputTextureUseMap"},
                 {"Output archive profile", "OutputArchiveProfile"},
                 {"Output memory stats", "OutputMemStats"},
                 {"Full memory walk", "OutputMemStatsFullWalk"},
                 {"Dump texture palette", "DumpTexturePalette"}}) {
            if (w::Button(i18n::Text(label).c_str())) Post("executeCommand", {{"command", command}});
            ImGui::SameLine();
        }
        ImGui::NewLine();
        w::Muted(i18n::Text("Archive output requires engine archive profiling. Full memory walk can cause a visible hitch.").c_str());
        ImGui::EndChild();
    }

    void DrawWorld() {
        auto& s = S();
        const auto now = Clock::now();
        if (now >= s.nextWorldRequest) {
            Post("requestDiagnostics", {{"scanReferences", false}});
            s.nextWorldRequest = now + std::chrono::milliseconds(250);
        }
        static const nlohmann::json empty = nlohmann::json::object();
        const auto diagnostics = Model::Get().Get(Channel::Diagnostics);
        const auto& world = diagnostics ? w::Obj(*diagnostics, "cell") : empty;
        const auto& player = w::Obj(world, "player");
        const auto& cell = w::Obj(world, "cell");
        StatCards({{i18n::Text("Player").c_str(), w::Hex(w::Str(player, "formID"))},
                   {i18n::Text("Position").c_str(), std::format("{}, {}, {}", w::Str(player, "x", "—"), w::Str(player, "y", "—"), w::Str(player, "z", "—"))},
                   {i18n::Text("Cell").c_str(), w::First({w::Str(cell, "editorID"), w::Str(cell, "name")}, "—")}});
        if (w::BeginProperties("##world")) {
            w::Property(i18n::Text("Cell state").c_str(), w::Str(cell, "state"));
            w::Property(i18n::Text("Attached").c_str(), w::Str(cell, "attached"));
            w::Property(i18n::Text("Havok world").c_str(), w::Str(cell, "havokWorld"));
            w::Property(i18n::Text("Navmesh data").c_str(), w::Str(cell, "navmeshData"));
            w::Property(i18n::Text("LAND data").c_str(), w::Str(cell, "landData"));
            w::EndProperties();
        }
        ImGui::Dummy({0, theme::Px(6)});
        if (w::Primary(i18n::Text("Run LAND / material probe").c_str())) Post("runLandProbe");
        ImGui::SameLine();
        ImGui::AlignTextToFramePadding();
        w::Muted(i18n::Text("The configured LAND hotkey runs the same probe without opening the UI; output goes to the F4SE log.").c_str());
    }

    void DrawDiagnostics() {
        w::Heading(i18n::Text("Port status").c_str());
        const auto row = [](const char* text, w::Tone tone, const char* state) {
            w::Badge(state, tone);
            ImGui::SameLine();
            ImGui::TextUnformatted(text);
        };
        row(i18n::Text("Native ImGui host (FusionUI)").c_str(), w::Tone::Ok, i18n::Text("active").c_str());
        row(i18n::Text("Cell streaming / event telemetry").c_str(), w::Tone::Ok, i18n::Text("active").c_str());
    }

}
