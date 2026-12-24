#include "ui/DevToolsUI.h"

#include "fusionui/Kit.h"
#include "fusionui/Paths.h"
#include "fusionui/Common.h"
#include "fusionui/modern/SkinWidgets.h"
#include "fusionui/modern/Support.h"
#include "ui/EngineLab.h"
#include "ui/Pages.h"
#include "ui/PluginList.h"
#include "ui/Post.h"
#include "ui/Requests.h"
#include "ui/Theme.h"
#include "ui/UiText.h"
#include "ui/Widgets.h"
#include "ui/QuickSettings.h"
#include "ui/ConsoleUI.h"
#include "CharacterView.h"
#include "Hotkeys.h"
#include "client/InputMap.h"

#include <imgui_internal.h>

#include <algorithm>
#include <array>
#include <cstring>
#include <format>

namespace fusiontools::ui {
    namespace {
        namespace sk = ::fusionui::modern::w::skin;
        using Clock = std::chrono::steady_clock;
        using pages::Or;
        using pages::Thousands;
        constexpr auto kSearchDelay = std::chrono::milliseconds(220);
        constexpr auto kResultFade = std::chrono::seconds(6);
        constexpr float kSidebarWidth = 240.0F, kRailWidth = 272.0F, kTopBarHeight = 58.0F, kStatusHeight = 38.0F;
        constexpr float kSidebarCompactWidth = 60.0F, kRailCompactWidth = 48.0F;
        constexpr float kCompactBelow = 150.0F;

        void EaseWidth(float& width, float target) {
            if (width <= 0.0F) width = target;
            width += (target - width) * std::min(1.0F, ImGui::GetIO().DeltaTime * 16.0F);
            if (std::fabs(target - width) < 0.5F) width = target;
        }

        // None for a controller button: it has its own use in this window, and B or Back closes.
        ImGuiKey CloseKey(const hotkeys::Hotkey& hotkey) {
            const int key = hotkeys::Current(hotkey).first;
            if (key >= 256) return key < 256 + ImGuiMouseButton_COUNT ? static_cast<ImGuiKey>(ImGuiKey_MouseLeft + key - 256) : ImGuiKey_None;
            return fusionui::client::KeyFromVk(static_cast<std::uint32_t>(key));
        }

        bool ClosePressed(const hotkeys::Hotkey& hotkey, bool typing) {
            const auto [key, modifiers] = hotkeys::Current(hotkey);
            const auto named = CloseKey(hotkey);
            if (named == ImGuiKey_None || (typing && !hotkeys::WorksWhileTyping(key))) return false;
            return ImGui::IsKeyChordPressed(named | (modifiers & 1 ? ImGuiMod_Shift : 0) | (modifiers & 2 ? ImGuiMod_Ctrl : 0) |
                                            (modifiers & 4 ? ImGuiMod_Alt : 0));
        }

        bool HotPressed(const hotkeys::Hotkey& hotkey) { return fusionui::keys::HotkeyPressed(hotkeys::kProvider, hotkey.id); }

        bool PopupOpen() { return ImGui::IsPopupOpen("", ImGuiPopupFlags_AnyPopupId | ImGuiPopupFlags_AnyPopupLevel); }
    }

    DevToolsUI& DevToolsUI::Get() {
        static DevToolsUI instance;
        return instance;
    }

    void DevToolsUI::Register() {
        fusionui::Register(*this, {"FusionTools", true, true, true});
    }

    void DevToolsUI::Toggle() {
        if (IsOpen()) Close();
        else fusionui::Open(*this);
    }

    void DevToolsUI::OpenAt(Page page) {
        pendingPage_ = static_cast<int>(page);
        if (!fusionui::IsOpen(SharedSettingsClient())) fusionui::Open(*this);
    }

    void DevToolsUI::Close() {
        fusionui::Close(*this);
        fusionui::Close(SharedSettingsClient());
    }

    bool DevToolsUI::IsOpen() const { return fusionui::IsOpen(*this) || fusionui::IsOpen(SharedSettingsClient()); }

    void DevToolsUI::OnContextCreated(const fusionui::FrameContext&) {
        theme::LoadFonts(fusionui::AssetDir() / "fonts");
        ConsoleUI::InstallInput(nativeInput_);
    }

    void DevToolsUI::OnFocusChanged(bool focused) {
        if (focused) opened_ = true;
        else {
            nativeInput_.Reset();
            if (characterView_.exchange(false)) Post("setCharacterView", {{"active", false}});
        }
    }

    void DevToolsUI::PrepareFrame() {
        if (opened_.exchange(false)) OnOpened();
        else if (const int pending = pendingPage_.exchange(-1); pending >= 0) SetPage(static_cast<Page>(pending));
        Sync();
    }

    void DevToolsUI::OnOpened() {
        auto& s = state_;
        s.lastSearch = s.search;
        s.searchDirty = false;
        s.settingsOpen = false;
        settingsToggle_ = false;
        closeArmed_ = false;
        if (const int pending = pendingPage_.exchange(-1); pending >= 0) {
            s.page = static_cast<Page>(pending);
            openedAtPage_ = true;
            Post("setLastPage", {{"page", Info(s.page).id}});
        }
        Post("uiOpened");
        req::Enter(s);
    }

    void DevToolsUI::SelectPlugin(std::string plugin, bool remember) {
        auto& s = state_;
        const bool changed = s.plugin != plugin || s.allPlugins;
        s.plugin = plugin;
        s.allPlugins = false;
        if (remember) {
            s.recentPlugins = plugins::PushRecent(s.recentPlugins, plugin);
            Post("setRecentPlugins", {{"plugins", s.recentPlugins}});
            Post("setLastPlugin", {{"plugin", plugin}});
        }
        if (!changed) return;
        Post("selectPlugin", {{"plugin", plugin}});
        for (auto& [name, table] : s.tables) {
            table.page = 0;
            table.selected.clear();
        }
        s.variableInputs.clear();
        req::Enter(s);
    }

    void DevToolsUI::SetPage(Page page) {
        auto& s = state_;
        if (s.page == page) return;
        s.page = page;
        Post("setLastPage", {{"page", Info(page).id}});
        req::Enter(s);
    }

    void DevToolsUI::Sync() {
        auto& s = state_;
        auto& model = Model::Get();

        if (const auto target = model.Get(Channel::ConsoleTarget); target != consoleTargetSeen_) {
            consoleTargetSeen_ = target;
            if (s.page == Page::Player && s.inspectConsoleSelection) Post("requestConsoleInspector");
        }

        if (const auto settings = model.Get(Channel::Settings); settings && settings != settingsSeen_) {
            settingsSeen_ = settings;
            characterPreview_ = w::Bool(*settings, "characterPreview");
            if (!s.settingsSeeded) {
                s.settingsSeeded = true;
                RestoreTextInputs(s, w::Obj(*settings, "textInputs"));
                lastTextInputs_ = TextInputs(s);
                s.lastSearch = s.search;
                s.recentPlugins.clear();
                for (const auto& plugin : w::Arr(*settings, "recentPlugins"))
                    if (plugin.is_string()) s.recentPlugins.push_back(plugin.get<std::string>());
                s.includeWeaponAmmo = settings->value("includeWeaponAmmo", true);
                s.spawnCount = std::clamp(static_cast<int>(w::Num(*settings, "spawnQuantity", 1)), 1, 10000);
                sidebarCollapsed_ = w::Bool(*settings, "sidebarCollapsed");
                sidebarWidth_ = sidebarCollapsed_ ? kSidebarCompactWidth : kSidebarWidth;
                railCollapsed_ = w::Bool(*settings, "railCollapsed");
                railWidth_ = railCollapsed_ ? kRailCompactWidth : kRailWidth;
                fullscreen_ = w::Bool(*settings, "fullscreen");
                if (const auto last = w::Str(*settings, "lastPlugin"); !last.empty()) lastPlugin_ = last;
                if (!openedAtPage_) {
                    const auto page = PageFromId(w::Str(*settings, "lastPage"), s.page);
                    if (page != s.page) {
                        s.page = page;
                        req::Enter(s);
                    }
                }
            }
        }

        // The first pick waits for the settings so the saved scope applies.
        if (const auto catalogs = model.Get(Channel::Catalogs); catalogs && catalogs != catalogsSeen_ && s.settingsSeeded) {
            catalogsSeen_ = catalogs;
            const auto& list = w::Arr(*catalogs, "plugins");
            if (s.plugin.empty() || !plugins::Contains(list, s.plugin)) {
                const bool all = s.plugin.empty() && lastPlugin_ == "*";
                std::string pick;
                if (plugins::Contains(list, lastPlugin_)) pick = lastPlugin_;
                for (const auto& recent : s.recentPlugins)
                    if (pick.empty() && plugins::Contains(list, recent)) pick = recent;
                if (pick.empty() && plugins::Contains(list, w::Str(*catalogs, "selectedPlugin"))) pick = w::Str(*catalogs, "selectedPlugin");
                if (pick.empty() && !list.empty()) pick = w::Str(list[0], "name");
                if (!pick.empty() && all) {
                    // All plugins still keeps a concrete plugin for the plugin-only pages.
                    s.plugin = pick;
                    s.allPlugins = true;
                    Post("selectPlugin", {{"plugin", pick}});
                    req::Enter(s);
                } else if (!pick.empty()) {
                    SelectPlugin(pick, false);
                }
            } else {
                req::Catalog(s);  // counts or indexes changed on refresh
            }
        }

        if (const auto result = model.LastResult(); result.json && result.serial != s.lastResultSerial) {
            s.lastResultSerial = result.serial;
            const auto action = w::Str(*result.json, "action");
            const bool success = w::Bool(*result.json, "success");
            if (success && s.page == Page::Environment && (action == "forceWeather" || action == "releaseWeatherOverride")) req::Catalog(s);
            if (success && s.page == Page::ActorValues && action == "setActorValue") req::Catalog(s);
            if (s.page == Page::Quests &&
                (action == "forceStartQuest" || action == "setQuestStage" || action == "stopQuest" || action == "resetQuest"))
                req::Catalog(s);
        }

        if (s.lastSearch != s.search) {
            s.lastSearch = s.search;
            s.searchChangedAt = Clock::now();
            s.searchDirty = true;
        }
        if (s.searchDirty && Clock::now() - s.searchChangedAt >= kSearchDelay) {
            s.searchDirty = false;
            if (s.page == Page::Variables) req::Variables(s, 0);
            else req::Catalog(s, 0);
        }
    }

    void DevToolsUI::HandleKeys(bool sharedSettings) {
        auto& s = state_;
        const auto& io = ImGui::GetIO();
        const bool typing = io.WantTextInput;
        const auto pressed = [](ImGuiKey key) { return key != ImGuiKey_None && ImGui::IsKeyPressed(key, false); };

        // The hotkey press that opened the UI reaches its first frames too, so close keys only count
        // once every one of them has been seen up since this open.
        const std::array closeKeys{CloseKey(hotkeys::kWorkbench), CloseKey(hotkeys::kEngineLab), ImGuiKey_Escape,
                                   ImGuiKey_GamepadFaceRight};
        const bool armed = closeArmed_;
        if (std::ranges::none_of(closeKeys, [](ImGuiKey key) { return key != ImGuiKey_None && ImGui::IsKeyDown(key); }) &&
            !fusionui::keys::HotkeyDown(hotkeys::kProvider, hotkeys::kWorkbenchPad.id))
            closeArmed_ = true;
        if (armed && (ClosePressed(hotkeys::kWorkbench, typing) || ClosePressed(hotkeys::kEngineLab, typing))) {
            s.closeRequested = true;
            return;
        }
        if (armed && !PopupOpen() && !typing && (HotPressed(hotkeys::kWorkbenchPad) ||
            (!sharedSettings && (pressed(ImGuiKey_Escape) || pressed(ImGuiKey_GamepadFaceRight))))) {
            s.closeRequested = true;
            return;
        }
        // A plain letter is text while a field has focus; a Ctrl chord or a pad button never is.
        const auto shortcut = [&](const hotkeys::Hotkey& hotkey) {
            const auto [key, modifiers] = hotkeys::Current(hotkey);
            return (!typing || key >= 266 || (modifiers & 2)) && HotPressed(hotkey);
        };
        if (shortcut(hotkeys::kFocusPlugins)) s.focusPluginFilter = true;
        if ((shortcut(hotkeys::kPluginRail) || shortcut(hotkeys::kPluginRailPad)) && Info(s.page).pluginScoped) ToggleRail();
        if (s.focusPluginFilter && railCollapsed_) ToggleRail();
        if (shortcut(hotkeys::kFocusSearch)) s.focusSearch = true;
        if (!sharedSettings && (shortcut(hotkeys::kSidebar) || shortcut(hotkeys::kSidebarPad))) ToggleSidebar();
        if (shortcut(hotkeys::kFocusPad)) (Info(s.page).pluginScoped ? s.focusPluginFilter : s.focusSearch) = true;
        if (shortcut(hotkeys::kQuickSettings) || shortcut(hotkeys::kQuickSettingsPad)) settingsToggle_ = true;

        const int step = pressed(ImGuiKey_GamepadR1) ? 1 : pressed(ImGuiKey_GamepadL1) ? -1 : 0;
        if (step != 0) {
            const int count = static_cast<int>(Page::Count);
            SetPage(static_cast<Page>((static_cast<int>(s.page) + step + count) % count));
        }
        const int pluginStep = pressed(ImGuiKey_GamepadR2) ? 1 : pressed(ImGuiKey_GamepadL2) ? -1 : 0;
        if (pluginStep != 0 && Info(s.page).pluginScoped) {
            const auto catalogs = Model::Get().Get(Channel::Catalogs);
            if (catalogs) {
                const auto next = plugins::Step(w::Arr(*catalogs, "plugins"), s.plugin, plugins::CountKey(s), pluginStep);
                if (next != s.plugin) SelectPlugin(next, true);
            }
        }
    }

    void DevToolsUI::DrawTopBar(const fusionui::FrameContext&, bool sharedSettings) {
        auto& s = state_;
        const auto hint = hotkeys::WithKey(i18n::Format("Search {}", i18n::Text(Info(s.page).label)), hotkeys::kFocusSearch);
        const auto title = i18n::Text("Dev Tools");
        const auto quickTooltip = hotkeys::WithKey(i18n::Text("Quick settings"), hotkeys::kQuickSettingsPad);
        const auto closeTooltip = i18n::Text("Close (Esc)");
        w::QuickSettingsState quick{s.settingsOpen, settingsToggle_, settingsOpenAtClick_};
        w::TopBar bar{.glyph = icon::Code, .title = title.c_str(), .version = "v" FUSIONTOOLS_VERSION,
            .search = s.search, .searchSize = sizeof(s.search), .searchHint = hint.c_str(),
            .focusSearch = std::exchange(s.focusSearch, false), .quick = &quick, .quickRows = DrawQuickSettingsRows,
            .quickTooltip = quickTooltip.c_str(), .quickWidth = 620};
        if (!sharedSettings) {
            bar.leading = [this] {
                const auto tip = hotkeys::WithKey(sidebarCollapsed_ ? i18n::Text("Expand sidebar") : i18n::Text("Collapse sidebar"), hotkeys::kSidebar);
                if (w::Icon("sidebarToggle", icon::Bars, tip.c_str())) ToggleSidebar();
            };
            bar.launcherSelf = this;
            bar.launcherId = "devTools";
            bar.fullscreen = &fullscreen_;
            bar.closeTooltip = closeTooltip.c_str();
        }
        const auto events = w::DrawTopBar(bar);
        s.settingsOpen = quick.open;
        settingsToggle_ = quick.toggleRequested;
        settingsOpenAtClick_ = quick.openAtClick;
        if (events.fullscreenToggled) Post("setFullscreen", {{"enabled", fullscreen_}});
        if (events.close) s.closeRequested = true;
    }

    void DevToolsUI::ToggleSidebar() {
        sidebarCollapsed_ = !sidebarCollapsed_;
        Post("setSidebarCollapsed", {{"enabled", sidebarCollapsed_}});
    }

    void DevToolsUI::ToggleRail() {
        railCollapsed_ = !railCollapsed_;
        Post("setRailCollapsed", {{"enabled", railCollapsed_}});
    }

    void DevToolsUI::DrawSidebar() {
        auto& s = state_;
        const bool compact = ImGui::GetWindowWidth() < theme::Px(kCompactBelow);
        const auto& fonts = theme::CurrentFonts();
        const auto catalogs = Model::Get().Get(Channel::Catalogs);
        const nlohmann::json* current = nullptr;
        if (catalogs)
            for (const auto& plugin : w::Arr(*catalogs, "plugins"))
                if (w::Str(plugin, "name") == s.plugin) current = &plugin;

        const char* group = nullptr;
        UiState probe = {};
        if (!sk::Active()) {
            for (const auto& info : Pages()) {
                if (!group || std::strcmp(group, info.group) != 0) {
                    group = info.group;
                    const bool first = group == Pages()[0].group;
                    if (compact) {
                        ImGui::Dummy({0, theme::Px(first ? 2.0F : 6.0F)});
                        if (!first) {
                            const auto at = ImGui::GetCursorScreenPos();
                            ImGui::GetWindowDrawList()->AddLine({at.x + theme::Px(14), at.y}, {at.x + ImGui::GetWindowWidth() - theme::Px(14), at.y},
                                                                theme::Border);
                            ImGui::Dummy({0, theme::Px(6)});
                        }
                    } else {
                        ImGui::Dummy({0, theme::Px(first ? 2.0F : 8.0F)});
                        ImGui::SetCursorPosX(theme::Px(18));
                        w::FontScope smallFont(fonts.bold, 12);
                        ImGui::PushStyleColor(ImGuiCol_Text, theme::Faint);
                        ImGui::TextUnformatted(i18n::Text(group).c_str());
                        ImGui::PopStyleColor();
                    }
                }
                const bool active = info.page == s.page;
                ImGui::PushID(info.id);
                const auto pos = ImGui::GetCursorScreenPos();
                const float width = ImGui::GetContentRegionAvail().x;
                const float height = theme::Px(34);
                ImGui::PushStyleColor(ImGuiCol_Header, IM_COL32(0, 0, 0, 0));
                ImGui::PushStyleColor(ImGuiCol_HeaderHovered, IM_COL32(0, 0, 0, 0));
                ImGui::PushStyleColor(ImGuiCol_HeaderActive, IM_COL32(0, 0, 0, 0));
                if (ImGui::Selectable("##page", active, ImGuiSelectableFlags_None, {width, height})) SetPage(info.page);
                ImGui::PopStyleColor(3);
                auto* list = ImGui::GetWindowDrawList();
                const ImVec2 min{pos.x + theme::Px(8), pos.y}, max{pos.x + width - theme::Px(8), pos.y + height};
                if (active) {
                    list->AddRectFilled(min, max, theme::AccentSoft, theme::Px(6));
                    list->AddRectFilled({min.x, min.y + theme::Px(7)}, {min.x + theme::Px(3), max.y - theme::Px(7)}, theme::Accent, theme::Px(2));
                } else if (ImGui::IsItemHovered()) {
                    list->AddRectFilled(min, max, IM_COL32(255, 255, 255, 12), theme::Px(6));
                }
                const bool hovered = ImGui::IsItemHovered();
                const float size = theme::Px(theme::BodySize);
                const float y = pos.y + (height - size) / 2;
                const float iconX = compact ? (min.x + max.x - fonts.body->CalcTextSizeA(size, FLT_MAX, 0, info.icon).x) / 2 : min.x + theme::Px(12);
                list->AddText(fonts.body, size, {iconX, y}, active ? theme::Accent : hovered && compact ? theme::Text : theme::Faint, info.icon);
                if (compact) {
                    if (hovered) w::Tooltip(i18n::Text(info.label).c_str());
                    ImGui::PopID();
                    continue;
                }
                list->AddText(fonts.body, size, {min.x + theme::Px(40), y}, active ? theme::Text : theme::Muted, i18n::Text(info.label).c_str());
                if (info.pluginScoped && current) {
                    probe.page = info.page;
                    probe.spawnKind = s.spawnKind;
                    probe.locationKind = info.page == Page::Locations ? std::string("locations") : s.locationKind;
                    const auto count = Thousands(plugins::Count(*current, plugins::CountKey(probe)));
                    const float countSize = theme::Px(12.5F);
                    const auto textSize = fonts.body->CalcTextSizeA(countSize, FLT_MAX, 0, count.c_str());
                    list->AddText(fonts.body, countSize, {max.x - theme::Px(10) - textSize.x, pos.y + (height - countSize) / 2}, theme::Faint,
                                  count.c_str());
                }
                ImGui::PopID();
            }
            return;
        }
        const auto& p = sk::P();
        for (const auto& info : Pages()) {
            if (!group || std::strcmp(group, info.group) != 0) {
                group = info.group;
                if (compact) {
                    if (group != Pages()[0].group) ImGui::Dummy({0, sk::S(sk::kPaneGap)});
                } else {
                    w::NavGroup(i18n::Text(group));
                }
            }
            const bool active = info.page == s.page;
            ImGui::PushID(info.id);
            if (!compact) {
                ImGui::SetNextItemAllowOverlap();
                if (w::NavigationItem("##page", i18n::Text(info.label).c_str(), info.icon, active)) SetPage(info.page);
                if (info.pluginScoped && current) {
                    probe.page = info.page;
                    probe.spawnKind = s.spawnKind;
                    probe.locationKind = info.page == Page::Locations ? std::string("locations") : s.locationKind;
                    const auto count = Thousands(plugins::Count(*current, plugins::CountKey(probe)));
                    const auto mx = ImGui::GetItemRectMax();
                    const float cy = (ImGui::GetItemRectMin().y + mx.y) / 2;
                    sk::Words(ImGui::GetWindowDrawList(), mx.x - sk::S(sk::kHeadTextX), cy, sk::kBadgeText, count,
                              active ? p.inkOnSel : p.dim, false, sk::Al::Right, 0, !active);
                }
                ImGui::PopID();
                continue;
            }
            const float width = ImGui::GetContentRegionAvail().x, height = sk::S(sk::kNavPageH);
            if (ImGui::InvisibleButton("##page", {width, height}, ImGuiButtonFlags_EnableNav)) SetPage(info.page);
            const bool hovered = ImGui::IsItemHovered();
            const auto mn = ImGui::GetItemRectMin(), mx = ImGui::GetItemRectMax();
            auto* list = ImGui::GetWindowDrawList();
            if (active) {
                if (sk::Fo4()) sk::Box(list, mn.x, mn.y, mx.x, mx.y, p.accent);
                else sk::Band(list, mn.x, mn.y, mx.x, mx.y);
            } else if (hovered) {
                sk::Box(list, mn.x, mn.y, mx.x, mx.y, sk::Fo4() ? p.faint : p.cardBg);
            }
            const float size = sk::Px(sk::kTextSize);
            const auto extent = fonts.body->CalcTextSizeA(size, FLT_MAX, 0, info.icon);
            list->AddText(fonts.body, size, {(mn.x + mx.x - extent.x) / 2, (mn.y + mx.y - extent.y) / 2}, active ? p.inkOnSel : p.text,
                          info.icon);
            if (hovered) w::Tooltip(i18n::Text(info.label).c_str());
            ImGui::PopID();
        }
    }

    void DevToolsUI::DrawRail() {
        auto& s = state_;
        const auto& fonts = theme::CurrentFonts();
        const auto catalogs = Model::Get().Get(Channel::Catalogs);
        const auto& list = catalogs ? w::Arr(*catalogs, "plugins") : w::Arr(nlohmann::json::object(), "plugins");
        const auto key = plugins::CountKey(s);

        if (ImGui::GetWindowWidth() < theme::Px(kCompactBelow)) {
            std::string index;
            for (const auto& plugin : list)
                if (w::Str(plugin, "name") == s.plugin) index = w::Str(plugin, "index");
            const auto scope = s.allPlugins ? i18n::Text("All plugins") : s.plugin.empty() ? i18n::Text("No plugin") : s.plugin;
            const auto tip = hotkeys::WithKey(i18n::Format("{}  —  expand plugins", scope), hotkeys::kFocusPlugins);
            ImGui::SetCursorPosX((ImGui::GetWindowWidth() - ImGui::GetFrameHeight()) / 2);
            if (w::Icon("railExpand", icon::Plugin, tip.c_str(), true)) ToggleRail();
            const auto badge = s.allPlugins ? std::string("*") : index;
            if (!badge.empty()) {
                w::FontScope smallFont(fonts.bold, 11);
                ImGui::SetCursorPosX((ImGui::GetWindowWidth() - ImGui::CalcTextSize(badge.c_str()).x) / 2);
                ImGui::PushStyleColor(ImGuiCol_Text, theme::Faint);
                ImGui::TextUnformatted(badge.c_str());
                ImGui::PopStyleColor();
            }
            return;
        }

        const bool skinned = sk::Active();
        const auto& p = sk::P();
        if (!skinned) {
            {
                w::FontScope smallFont(fonts.bold, 12);
                ImGui::PushStyleColor(ImGuiCol_Text, theme::Faint);
                ImGui::AlignTextToFramePadding();
                ImGui::TextUnformatted(i18n::Text("PLUGINS").c_str());
                ImGui::PopStyleColor();
            }
            ImGui::SameLine();
            ImGui::PushStyleColor(ImGuiCol_Text, theme::Faint);
            ImGui::AlignTextToFramePadding();
            ImGui::TextUnformatted(i18n::Format("{} loaded", list.size()).c_str());
            ImGui::PopStyleColor();
            ImGui::SameLine(ImGui::GetContentRegionMax().x - ImGui::GetFrameHeight());
            if (w::Icon("railCollapse", icon::ChevronLeft, i18n::Text("Collapse plugins (R3)").c_str())) ToggleRail();
        } else {
            const auto head = ImGui::GetCursorScreenPos();
            w::NavGroup(i18n::Format("Plugins  {} loaded", list.size()));
            const auto after = ImGui::GetCursorScreenPos();
            const float iconY = head.y + (sk::S(sk::kNavGroupH) - ImGui::GetFrameHeight()) / 2;
            ImGui::SetCursorScreenPos({ImGui::GetItemRectMax().x - ImGui::GetFrameHeight(), iconY});
            if (w::Icon("railCollapse", icon::ChevronLeft, i18n::Text("Collapse plugins (R3)").c_str())) ToggleRail();
            ImGui::SetCursorScreenPos(after);
            ImGui::Dummy({0, sk::S(sk::kPaneGap) - ImGui::GetStyle().ItemSpacing.y});
        }

        if (std::exchange(s.focusPluginFilter, false)) ImGui::SetKeyboardFocusHere();
        const bool enter = [&] {
            const auto pos = ImGui::GetCursorScreenPos();
            ImGui::SetNextItemWidth(-1);
            ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, {theme::Px(28), ImGui::GetStyle().FramePadding.y});
            const bool submitted = ImGui::InputTextWithHint("##pluginFilter", hotkeys::WithKey(i18n::Text("Filter plugins"), hotkeys::kFocusPlugins).c_str(), s.pluginFilter, sizeof(s.pluginFilter),
                                                            ImGuiInputTextFlags_EnterReturnsTrue);
            ImGui::PopStyleVar();
            ImGui::GetWindowDrawList()->AddText({pos.x + theme::Px(9), pos.y + ImGui::GetStyle().FramePadding.y}, skinned ? p.dim : theme::Faint, icon::Plugin);
            return submitted;
        }();
        if (w::Switch(i18n::Text("Hide plugins with no records").c_str(), s.hideEmptyPlugins)) s.hideEmptyPlugins = !s.hideEmptyPlugins;
        ImGui::Dummy({0, theme::Px(2)});

        rail_.Update(catalogs, s.pluginFilter, key, s.hideEmptyPlugins, s.plugin);
        const auto& entries = rail_.Entries();
        if (enter && !entries.empty()) {
            SelectPlugin(entries.front().name, true);
            s.pluginFilter[0] = '\0';
        }

        ImGui::BeginChild("##railList", {0, 0}, ImGuiChildFlags_None);
        const auto railSection = [&](std::string_view name) {
            if (skinned) return w::NavGroup(name);
            w::FontScope smallFont(fonts.bold, 11.5F);
            ImGui::PushStyleColor(ImGuiCol_Text, theme::Faint);
            std::string caps(name);
            std::ranges::transform(caps, caps.begin(), [](unsigned char c) { return static_cast<char>(std::toupper(c)); });
            ImGui::TextUnformatted(caps.c_str());
            ImGui::PopStyleColor();
        };
        const auto row = [&](const char* id, const std::string& label, const std::string& index, int count, bool selected, bool bold) {
            ImGui::PushID(id);
            const auto pos = ImGui::GetCursorScreenPos();
            const float width = ImGui::GetContentRegionAvail().x;
            const float height = skinned ? sk::S(sk::kNavPageH) : theme::Px(30);
            bool pressed = false;
            if (!skinned) {
                ImGui::PushStyleColor(ImGuiCol_Header, theme::AccentSoft);
                ImGui::PushStyleColor(ImGuiCol_HeaderHovered, IM_COL32(255, 255, 255, 12));
                ImGui::PushStyleColor(ImGuiCol_HeaderActive, theme::AccentSoft);
                pressed = ImGui::Selectable("##plugin", selected, ImGuiSelectableFlags_None, {width, height});
                ImGui::PopStyleColor(3);
            } else {
                pressed = ImGui::InvisibleButton("##plugin", {width, height}, ImGuiButtonFlags_EnableNav);
            }
            auto* draw = ImGui::GetWindowDrawList();
            if (!skinned) {
                // Modern: the Selectable paints its own highlight.
            } else if (selected) {
                if (sk::Fo4()) sk::Box(draw, pos.x, pos.y, pos.x + width, pos.y + height, p.accent);
                else sk::Band(draw, pos.x, pos.y, pos.x + width, pos.y + height);
            } else if (ImGui::IsItemHovered()) {
                sk::Box(draw, pos.x, pos.y, pos.x + width, pos.y + height, sk::Fo4() ? p.faint : p.cardBg);
            }
            const ImU32 ink = !skinned ? (selected ? theme::Accent : count == 0 ? theme::Faint : theme::Text)
                             : selected ? p.inkOnSel : count == 0 ? p.dim : p.text;
            const ImU32 quiet = !skinned ? theme::Faint : selected ? p.inkOnSel : p.dim;
            const float size = theme::Px(14.5F);
            const float y = pos.y + (height - size) / 2;
            float x = pos.x + theme::Px(6);
            if (!index.empty()) {
                draw->AddText(fonts.mono, theme::Px(13), {x, y + theme::Px(1)}, quiet, index.c_str());
                x += theme::Px(50);
            }
            const auto countText = count >= 0 ? Thousands(count) : std::string();
            const float countWidth = count >= 0 ? fonts.body->CalcTextSizeA(theme::Px(12.5F), FLT_MAX, 0, countText.c_str()).x : 0.0F;
            draw->PushClipRect({x, pos.y}, {pos.x + width - countWidth - theme::Px(14), pos.y + height}, true);
            draw->AddText(bold ? fonts.bold : fonts.body, size, {x, y}, ink, label.c_str());
            draw->PopClipRect();
            if (count >= 0)
                draw->AddText(fonts.body, theme::Px(12.5F), {pos.x + width - countWidth - theme::Px(6), y + theme::Px(1)}, quiet,
                              countText.c_str());
            if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal)) w::Tooltip(label.c_str());
            ImGui::PopID();
            return pressed;
        };

        if (row("*all", i18n::Text("All plugins"), "", rail_.TotalCount(), s.allPlugins, true) && !s.allPlugins) {
            s.allPlugins = true;
            Post("setLastPlugin", {{"plugin", "*"}});
            Table(s, req::TableName(s)).selected.clear();
            if (s.page == Page::Variables) req::Variables(s, 0);
            else req::Catalog(s, 0);
        }
        ImGui::Dummy({0, theme::Px(4)});

        int recentShown = 0;
        for (const auto& recent : s.recentPlugins) {
            const auto found = std::ranges::find_if(entries, [&](const plugins::Entry& entry) { return entry.name == recent; });
            if (found == entries.end()) continue;
            if (recentShown++ == 0) railSection(i18n::Text("Recent"));
            if (row(("recent" + recent).c_str(), recent, "", found->count, recent == s.plugin && !s.allPlugins, false))
                SelectPlugin(recent, true);
        }
        if (recentShown > 0) {
            ImGui::Dummy({0, theme::Px(4)});
            railSection(i18n::Text("Load order"));
        }
        ImGuiListClipper clipper;
        clipper.Begin(static_cast<int>(entries.size()));
        while (clipper.Step()) for (int i = clipper.DisplayStart; i < clipper.DisplayEnd; ++i) {
            const auto& entry = entries[static_cast<std::size_t>(i)];
            if (row(entry.name.c_str(), entry.name, entry.index, entry.count, entry.name == s.plugin && !s.allPlugins, false))
                SelectPlugin(entry.name, true);
        }
        if (entries.empty()) w::Muted((list.empty() ? i18n::Text("Waiting for the plugin list…") : i18n::Text("No plugins match.")).c_str());
        ImGui::EndChild();
    }

    void DevToolsUI::DrawPage() {
        auto& s = state_;
        switch (s.page) {
        case Page::Quests: pages::Quests(s); break;
        case Page::Locations: pages::Locations(s); break;
        case Page::Environment: pages::Environment(s); break;
        case Page::Loading: pages::Loading(s); break;
        case Page::Creatures: pages::Creatures(s); break;
        case Page::Weapons: pages::Weapons(s); break;
        case Page::Armor: pages::Armor(s); break;
        case Page::Clothing: pages::Clothing(s); break;
        case Page::Support: fusionui::modern::SupportPage(); break;
        case Page::References: pages::References(s); break;
        case Page::Placement: pages::Placement(s); break;
        case Page::LeveledItems:
        case Page::LeveledNpcs: pages::LeveledLists(s); break;
        case Page::StoryManager: pages::StoryManager(s); break;
        case Page::RandomEncounters: pages::RandomEncounters(s); break;
        case Page::Ammo:
        case Page::Spawn: pages::Spawn(s); break;
        case Page::Notes: pages::Notes(s); break;
        case Page::Player: pages::Player(s); break;
        case Page::ActorLab: pages::ActorLab(s); break;
        case Page::ActorValues: pages::ActorValues(s); break;
        case Page::Target: pages::Target(s); break;
        case Page::Selection: pages::Selection(s); break;
        case Page::Commands: pages::Commands(s); break;
        case Page::Variables: pages::Variables(s); break;
        case Page::Workbench: pages::Workbench(s); break;
        case Page::Streaming:
            pages::Header(i18n::Text("Streaming"));
            lab::DrawStreaming();
            break;
        case Page::World:
            pages::Header(i18n::Text("World"));
            lab::DrawWorld();
            break;
        case Page::Diagnostics:
            pages::Header(i18n::Text("Diagnostics"));
            lab::DrawDiagnostics();
            break;
        default: break;
        }
    }

    void DevToolsUI::DrawStatusBar() {
        const auto settingsSnapshot = Model::Get().Get(Channel::Settings);
        const auto& settings = Or(settingsSnapshot);
        const auto result = Model::Get().LastResult();
        const auto& fonts = theme::CurrentFonts();
        auto* list = ImGui::GetWindowDrawList();
        const auto origin = ImGui::GetWindowPos();
        const auto size = ImGui::GetWindowSize();
        const float size14 = theme::Px(14);
        const bool skinned = sk::Active();
        const ImU32 text = skinned ? sk::P().text : theme::Text, dim = skinned ? sk::P().dim : theme::Muted;
        const ImU32 faint = skinned ? sk::P().dim : theme::Faint, accent = skinned ? sk::P().accent : theme::Accent;
        const float y = origin.y + (size.y - size14) / 2;
        float x = origin.x + theme::Px(18);
        if (result.json) {
            const bool ok = w::Bool(*result.json, "success");
            const bool fresh = Clock::now() - result.at < kResultFade;
            const auto color = skinned ? (!ok ? sk::P().red : fresh ? sk::P().accent : sk::P().dim)
                                       : !ok ? theme::Error : fresh ? theme::Ok : theme::Muted;
            list->AddText(fonts.body, size14, {x, y}, color, ok ? icon::Check : icon::Alert);
            x += theme::Px(22);
            const auto message = w::Str(*result.json, "message", (ok ? i18n::Text("Done") : i18n::Text("Action failed")).c_str());
            list->PushClipRect({x, origin.y}, {origin.x + size.x * 0.62F, origin.y + size.y}, true);
            list->AddText(fonts.body, size14, {x, y}, fresh ? text : dim, message.c_str());
            list->PopClipRect();
        } else {
            list->AddText(fonts.body, size14, {x, y}, faint, i18n::Text("Ready").c_str());
        }

        float right = origin.x + size.x - theme::Px(18);
        if (fusionui::kit::ActiveDevice() == FUSIONUI_DEVICE_GAMEPAD) {
            const auto pagePrompt = i18n::Text("Page"), pluginPrompt = i18n::Text("Plugin"), filterPrompt = i18n::Text("Filter"),
                       settingsPrompt = i18n::Text("Settings"), closePrompt = i18n::Text("Close");
            const std::array prompts{fusionui::kit::Prompt{FUSIONUI_PAD_LB, "", pagePrompt.c_str()}, fusionui::kit::Prompt{FUSIONUI_PAD_LT, "", pluginPrompt.c_str()},
                                     fusionui::kit::Prompt{FUSIONUI_PAD_Y, "", filterPrompt.c_str()}, fusionui::kit::Prompt{FUSIONUI_PAD_X, "", settingsPrompt.c_str()},
                                     fusionui::kit::Prompt{FUSIONUI_PAD_B, "", closePrompt.c_str()}};
            fusionui::kit::PromptBar(prompts, FUSIONUI_DEVICE_GAMEPAD, {right, origin.y + size.y - theme::Px(4)});
            return;
        }
        const auto indicator = [&](const std::string& label, bool on) {
            const auto text = std::format("{}  {}", label, on ? i18n::Text("ON") : i18n::Text("OFF"));
            const float width = fonts.body->CalcTextSizeA(theme::Px(13), FLT_MAX, 0, text.c_str()).x;
            right -= width;
            list->AddText(fonts.body, theme::Px(13), {right, y + theme::Px(1)}, on ? accent : faint, text.c_str());
            right -= theme::Px(12);
            list->AddCircleFilled({right + theme::Px(4), origin.y + size.y / 2}, theme::Px(3.5F), on ? accent : (skinned ? sk::P().dim : theme::Border));
            right -= theme::Px(22);
        };
        indicator(i18n::Text("Collision"), w::Bool(settings, "playerCollision", true));
        indicator(i18n::Text("God"), w::Bool(settings, "godMode"));
        const auto hint = hotkeys::WithKey(i18n::Text("Esc close  ·  search"), hotkeys::kFocusSearch) + "  ·  " +
            hotkeys::WithKey(i18n::Text("plugins"), hotkeys::kFocusPlugins);
        const float width = fonts.body->CalcTextSizeA(theme::Px(13), FLT_MAX, 0, hint.c_str()).x;
        list->AddText(fonts.body, theme::Px(13), {right - width, y + theme::Px(1)}, faint, hint.c_str());
    }

    void DevToolsUI::DrawModernBody(ImVec2 origin, ImVec2 size, bool sharedSettings) {
        auto& s = state_;
        auto* list = ImGui::GetWindowDrawList();
        const float bodyHeight = size.y - theme::Px(kTopBarHeight) - theme::Px(kStatusHeight);
        ImGui::SetCursorScreenPos({origin.x, origin.y + theme::Px(kTopBarHeight)});
        if (!sharedSettings) {
            ImGui::PushStyleColor(ImGuiCol_ChildBg, theme::Translucent(theme::Sidebar));
            ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, {0, theme::Px(10)});
            EaseWidth(sidebarWidth_, SidebarCompact() ? kSidebarCompactWidth : kSidebarWidth);
            ImGui::BeginChild("##sidebar", {theme::Px(sidebarWidth_), bodyHeight}, ImGuiChildFlags_AlwaysUseWindowPadding,
                              SidebarCompact() ? ImGuiWindowFlags_NoScrollbar : ImGuiWindowFlags_None);
            ImGui::PopStyleVar();
            DrawSidebar();
            ImGui::EndChild();
            ImGui::PopStyleColor();
            const auto sidebarMax = ImGui::GetItemRectMax();
            list->AddLine({sidebarMax.x, sidebarMax.y - bodyHeight}, {sidebarMax.x, sidebarMax.y}, theme::Border);
            ImGui::SameLine(0, 0);
        }

        if (Info(s.page).pluginScoped) {
            EaseWidth(railWidth_, RailCompact() ? kRailCompactWidth : kRailWidth);
            const bool railCompact = railWidth_ < kCompactBelow;
            ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, {theme::Px(railCompact ? 4.0F : 14.0F), theme::Px(14)});
            ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, {theme::Px(8), theme::Px(8)});
            ImGui::BeginChild("##rail", {theme::Px(railWidth_), bodyHeight}, ImGuiChildFlags_AlwaysUseWindowPadding,
                              railCompact ? ImGuiWindowFlags_NoScrollbar : ImGuiWindowFlags_None);
            DrawRail();
            ImGui::EndChild();
            ImGui::PopStyleVar(2);
            const auto railMax = ImGui::GetItemRectMax();
            list->AddLine({railMax.x, railMax.y - bodyHeight}, {railMax.x, railMax.y}, theme::Border);
            ImGui::SameLine(0, 0);
        }

        ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, {theme::Px(20), theme::Px(16)});
        ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, {theme::Px(10), theme::Px(8)});
        ImGui::BeginChild("##content", {0, bodyHeight}, ImGuiChildFlags_AlwaysUseWindowPadding, ImGuiWindowFlags_NoScrollbar);
        DrawPage();
        ImGui::EndChild();
        ImGui::PopStyleVar(2);
    }

    void DevToolsUI::Draw(const fusionui::FrameContext& frame) {
        if (DrawWorkbench(frame, false)) Close();
    }


    bool DevToolsUI::DrawWorkbench(const fusionui::FrameContext& frame, bool sharedSettings) {
        if (!sharedSettings) {
            theme::Apply(fusionui::common::UiScale());
            ImGui::PushFont(theme::CurrentFonts().body, theme::Px(theme::BodySize));
            if (theme::CurrentAppearance().family != theme::Family::Modern) {
                sk::Begin(fusionui::common::HudColor());
                sk::PushStyle();
            }
        } else {
            theme::SyncColors();
        }
        PrepareFrame();

        auto& s = state_;

        const bool characterView = !sharedSettings && characterPreview_ &&
                                   (s.page == Page::Weapons || s.page == Page::Armor || s.page == Page::Clothing);
        if (characterView_.exchange(characterView) != characterView) Post("setCharacterView", {{"active", characterView}});
        // Narrowing the window's display also stops its scrim at the strip, so the character shows through clear.
        const ImVec2 display{characterView ? frame.width * (1.0F - CharacterView::kStripWidth) : frame.width, frame.height};
        ImVec2 size = sharedSettings ? ImGui::GetContentRegionAvail() : ImVec2{};
        if (sharedSettings || w::BeginAppWindow("##devtools", display, fullscreen_ || characterView, {}, size)) {
            auto* list = ImGui::GetWindowDrawList();
            const auto origin = sharedSettings ? ImGui::GetCursorScreenPos() : ImGui::GetWindowPos();

            DrawTopBar(frame, sharedSettings);
            if (!sk::Active()) DrawModernBody(origin, size, sharedSettings);
            else {

            const float gap = sk::S(sk::kPaneGap), bodyY0 = origin.y + sk::S(sk::kTopBarH) + gap;
            const float bodyY1 = origin.y + size.y - sk::S(sk::kStatusH);
            float x = origin.x;
            const auto pane = [&](float width, bool side) {
                const sk::Rc r{x, bodyY0, width > 0 ? x + width : origin.x + size.x, bodyY1};
                if (side) sk::SidePane(list, r);
                else sk::Pane(list, r);
                ImGui::SetCursorScreenPos({r.x0 + gap, r.y0 + gap});
                x = r.x1 + gap;
                return ImVec2{r.x1 - r.x0 - gap * 2, r.y1 - r.y0 - gap * 2};
            };
            if (!sharedSettings) {
                EaseWidth(sidebarWidth_, SidebarCompact() ? kSidebarCompactWidth : kSidebarWidth);
                ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, {0, 0});
                ImGui::BeginChild("##sidebar", pane(theme::Px(sidebarWidth_), true), ImGuiChildFlags_None,
                                  SidebarCompact() ? ImGuiWindowFlags_NoScrollbar : ImGuiWindowFlags_None);
                DrawSidebar();
                ImGui::EndChild();
                ImGui::PopStyleVar();
            }

            if (Info(s.page).pluginScoped) {
                EaseWidth(railWidth_, RailCompact() ? kRailCompactWidth : kRailWidth);
                const bool railCompact = railWidth_ < kCompactBelow;
                ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, {theme::Px(8), theme::Px(4)});
                ImGui::BeginChild("##rail", pane(theme::Px(railWidth_), true), ImGuiChildFlags_None,
                                  railCompact ? ImGuiWindowFlags_NoScrollbar : ImGuiWindowFlags_None);
                DrawRail();
                ImGui::EndChild();
                ImGui::PopStyleVar();
            }

            ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, {theme::Px(12), theme::Px(8)});
            ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, {theme::Px(10), theme::Px(8)});
            ImGui::BeginChild("##content", pane(0, false), ImGuiChildFlags_AlwaysUseWindowPadding, ImGuiWindowFlags_NoScrollbar);
            DrawPage();
            ImGui::EndChild();
            ImGui::PopStyleVar(2);

            ImGui::SetCursorScreenPos({origin.x, bodyY1});
            ImGui::BeginChild("##status", {size.x, sk::S(sk::kStatusH)}, ImGuiChildFlags_None, ImGuiWindowFlags_NoScrollbar);
            DrawStatusBar();
            ImGui::EndChild();
            }
            if (!sk::Active()) {
                const float statusTop = origin.y + size.y - theme::Px(kStatusHeight);
                list->AddLine({origin.x, statusTop}, {origin.x + size.x, statusTop}, theme::Border);
                ImGui::SetCursorScreenPos({origin.x, statusTop});
                ImGui::BeginChild("##status", {0, theme::Px(kStatusHeight)}, ImGuiChildFlags_None, ImGuiWindowFlags_NoScrollbar);
                DrawStatusBar();
                ImGui::EndChild();
            }
        }
        if (!sharedSettings) {
            ImGui::End();
            if (sk::Active()) {
                sk::PopStyle();
                sk::End();
            }
        }
        HandleKeys(sharedSettings);
        if (!sharedSettings) ImGui::PopFont();

        const auto now = Clock::now();
        if (s.settingsSeeded) {
            auto inputs = TextInputs(s);
            if (inputs != lastTextInputs_) {
                lastTextInputs_ = std::move(inputs);
                textInputsChangedAt_ = now;
                textInputsDirty_ = true;
            }
            if (textInputsDirty_ && (s.closeRequested || now - textInputsChangedAt_ >= kSearchDelay)) {
                Post("setTextInputs", {{"inputs", lastTextInputs_}});
                textInputsDirty_ = false;
            }
        }
        return std::exchange(s.closeRequested, false);
    }

}
