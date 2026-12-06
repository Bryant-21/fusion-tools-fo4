#pragma once
namespace fusionui { class Client; }
namespace fusiontools::ui {
    fusionui::Client& SharedSettingsClient();
    void RegisterSettingsPanel();
    void DrawQuickSettingsRows();
    // MOD SETTINGS also opens from the title menu, with no player or world yet: only the saved settings show there.
    void SetGameLoaded(bool loaded);
}
