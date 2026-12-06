#pragma once
#include "console/ConsoleSession.h"

namespace fusiontools::console {
    // Render-side editing owns no game object. Its history/catalog are immutable backend copies.
    struct InputEditor {
        std::vector<Command> commands;
        // Backend EditorID matches for the word being typed; used when no command name matches.
        std::vector<Completion> arguments;
        std::vector<std::string> history;
        std::string text, draft;
        std::size_t caret{}, historyIndex{};
        int selected{};
        bool Edited(std::string value, std::size_t cursor) {
            const bool changed = value != text;
            text = std::move(value);
            caret = std::min(cursor, text.size());
            if (changed) { historyIndex = history.size(); draft.clear(); selected = 0; }
            return changed;
        }
        [[nodiscard]] std::vector<Completion> Matches() const {
            auto matches = Complete(commands, text, caret);
            return matches.empty() ? arguments : matches;
        }
        bool History(int direction) {
            if (history.empty()) return false;
            if (historyIndex == history.size()) draft = text;
            if (direction < 0 && historyIndex > 0) --historyIndex;
            else if (direction > 0 && historyIndex < history.size()) ++historyIndex;
            text = historyIndex < history.size() ? history[historyIndex] : draft;
            caret = text.size(); selected = 0;
            return true;
        }
        bool CompleteSelected() {
            const auto matches = Matches();
            if (matches.empty()) return false;
            const auto& match = matches[std::clamp(selected, 0, static_cast<int>(matches.size()) - 1)];
            text = match.text;
            const auto start = text.find_first_not_of(" \t");
            caret = match.argument ? text.size() : text.find_first_of(" \t", start);
            if (caret == std::string::npos) { text += ' '; caret = text.size(); }
            arguments.clear();
            historyIndex = history.size(); draft.clear(); selected = 0;
            return true;
        }
    };
}
