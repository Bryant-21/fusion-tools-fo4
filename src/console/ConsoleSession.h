#pragma once

#include <algorithm>
#include <cctype>
#include <cstdint>
#include <deque>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "GameText.h"
#include "TargetedConsoleCommand.h"

namespace fusiontools::console {
    inline std::string Fold(std::string_view text) {
        std::string result(text);
        for (auto& ch : result) ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
        return result;
    }

    struct Command {
        std::string name, alias, help, usage;
        bool referenceRequired{};
    };

    struct Completion {
        std::string text, name, help, usage;
        bool referenceRequired{}, argument{};
    };

    // Complete only the command token. Preserve an explicit player/FormID target and arguments.
    inline std::vector<Completion> Complete(const std::vector<Command>& commands,
        std::string_view input, std::size_t caret, std::size_t limit = 12) {
        caret = std::min(caret, input.size());
        const auto start = input.find_first_not_of(" \t");
        if (start == std::string_view::npos || caret < start || limit == 0) return {};
        auto end = input.find_first_of(" \t", start);
        if (end == std::string_view::npos) end = input.size();
        if (caret > end) return {};
        const auto dot = input.substr(start, caret - start).find_last_of('.');
        const auto token = dot == std::string_view::npos ? start : start + dot + 1;
        const auto prefix = Fold(input.substr(token, caret - token));
        // A bare "target." keeps the list open, reference functions first, so typing the dot never hides it.
        const bool afterTarget = prefix.empty() && dot != std::string_view::npos;
        if (prefix.empty() && !afterTarget) return {};
        std::vector<Completion> result;
        for (const auto& command : commands) {
            if (command.name.empty() || (!Fold(command.name).starts_with(prefix) &&
                    (command.alias.empty() || !Fold(command.alias).starts_with(prefix)))) continue;
            result.push_back({std::string(input.substr(0, token)) + command.name + std::string(input.substr(end)),
                command.name, command.help, command.usage, command.referenceRequired});
        }
        std::sort(result.begin(), result.end(), [afterTarget](const auto& a, const auto& b) {
            if (afterTarget && a.referenceRequired != b.referenceRequired) return a.referenceRequired;
            const auto fa = Fold(a.name), fb = Fold(b.name);
            return fa == fb ? a.name < b.name : fa < fb;
        });
        result.erase(std::unique(result.begin(), result.end(), [](const auto& a, const auto& b) {
            return Fold(a.name) == Fold(b.name);
        }), result.end());
        if (result.size() > limit) result.resize(limit);
        return result;
    }

    inline const Command* ActiveCommand(const std::vector<Command>& commands, std::string_view input, std::size_t caret) {
        const auto start = input.find_first_not_of(" \t");
        if (start == std::string_view::npos) return nullptr;
        const auto end = input.find_first_of(" \t", start);
        if (end == std::string_view::npos || std::min(caret, input.size()) <= end) return nullptr;
        const auto token = input.substr(start, end - start);
        const auto dot = token.find_last_of('.');
        const auto name = Fold(dot == std::string_view::npos ? token : token.substr(dot + 1));
        const auto found = std::find_if(commands.begin(), commands.end(), [&](const Command& command) {
            return Fold(command.name) == name || (!command.alias.empty() && Fold(command.alias) == name);
        });
        return found == commands.end() ? nullptr : &*found;
    }

    // Travel commands name their destination by EditorID.
    inline bool TakesEditorIDArgument(std::string_view input) {
        const auto start = input.find_first_not_of(" \t");
        if (start == std::string_view::npos) return false;
        const auto verb = Fold(input.substr(start, input.find_first_of(" \t", start) - start));
        return verb == "coc" || verb == "centeroncell" || verb == "cow" || verb == "centeronworld";
    }

    // Native buffers can roll over, so keep only the text that wasn't there at the previous end.
    inline std::string BufferDelta(std::string_view before, std::string_view after) {
        if (after.starts_with(before)) return std::string(after.substr(before.size()));
        if (after.empty()) return {};
        // KMP finds the longest before-suffix/after-prefix in linear time.
        std::vector<std::size_t> prefix(after.size());
        for (std::size_t i = 1, matched = 0; i < after.size(); ++i) {
            while (matched && after[i] != after[matched]) matched = prefix[matched - 1];
            if (after[i] == after[matched]) ++matched;
            prefix[i] = matched;
        }
        std::size_t matched = 0;
        for (const char ch : before) {
            while (matched && (matched == after.size() || ch != after[matched])) matched = prefix[matched - 1];
            if (ch == after[matched]) ++matched;
        }
        return std::string(after.substr(matched));
    }

    struct OutputLine {
        std::uint64_t serial{};
        std::string kind, text; // Native output is preserved; severity is a display hint, not execution status.
        std::vector<std::string> result; // native lines that followed the submitted command
        bool error{};
    };

    // Game-thread owner; render/input code receives immutable snapshots through ui::Model.
    class Session {
    public:
        static constexpr std::size_t kMaxCommand = 512, kMaxHistory = 100, kMaxOutput = 500;

        void Configure(bool enabled) {
            if (enabled_ == enabled) return;
            enabled_ = enabled;
            if (!enabled) Close();
            ++generation_;
        }
        void SetReady(bool ready) {
            ready_ = ready && !loading_;
            if (!ready_) Close();
        }
        bool Open() {
            if (!enabled_ || !ready_ || loading_) return false;
            if (!open_) { open_ = true; lastRequest_ = 0; ++generation_; }
            return true;
        }
        void Close() {
            if (!open_) return;
            open_ = false;
            lastRequest_ = 0;
            ++generation_;
            ResetHistory();
        }
        void BeginLoad() {
            Close();
            ++generation_;
            loading_ = true;
            ready_ = false;
            input_.clear();
            lines_.clear();
            ++outputRevision_;
            buffer_.clear();
            pendingLine_.clear();
            ResetHistory();
        }
        void FinishLoad() { loading_ = false; }
        [[nodiscard]] bool Enabled() const { return enabled_; }
        [[nodiscard]] bool IsOpen() const { return open_; }
        [[nodiscard]] bool Loading() const { return loading_; }
        [[nodiscard]] bool Ready() const { return ready_; }
        [[nodiscard]] std::uint64_t Generation() const { return generation_; }
        [[nodiscard]] const std::string& Input() const { return input_; }
        [[nodiscard]] const std::vector<std::string>& History() const { return history_; }
        void RestoreHistory(std::vector<std::string> history) { history_ = std::move(history); ResetHistory(); }
        [[nodiscard]] const std::deque<OutputLine>& Lines() const { return lines_; }
        [[nodiscard]] std::uint64_t OutputRevision() const { return outputRevision_; }
        void ClearOutput() { lines_.clear(); pendingLine_.clear(); collecting_ = 0; ++outputRevision_; }
        bool ReserveRequest(std::uint64_t generation, std::uint64_t request) {
            if (!Accepts(generation) || request == 0 || request <= lastRequest_) return false;
            lastRequest_ = request;
            return true;
        }
        bool RecordSubmitted(std::uint64_t generation, const std::string& command) {
            if (!Accepts(generation)) return false;
            input_.clear(); ResetHistory(); AddLine("command", command);
            collecting_ = lines_.back().serial; echoPending_ = true;
            return true;
        }

        bool SetInput(std::uint64_t generation, std::string text) {
            if (!Accepts(generation) || text.size() > kMaxCommand || text.find_first_of("\r\n") != std::string::npos ||
                text.find('\0') != std::string::npos) return false;
            input_ = std::move(text);
            ResetHistory();
            return true;
        }

        bool Navigate(std::uint64_t generation, int direction) {
            if (!Accepts(generation) || history_.empty() || (direction != -1 && direction != 1)) return false;
            if (historyIndex_ == history_.size()) draft_ = input_;
            if (direction < 0 && historyIndex_ > 0) --historyIndex_;
            else if (direction > 0 && historyIndex_ < history_.size()) ++historyIndex_;
            input_ = historyIndex_ < history_.size() ? history_[historyIndex_] : draft_;
            return true;
        }

        // A monotonically increasing per-open request ID makes repeated queued Enter events harmless.
        std::optional<std::string> Submit(std::uint64_t generation, std::uint64_t request,
            std::string command, bool userEntered = false) {
            if (!Accepts(generation) || request == 0 || request <= lastRequest_) return std::nullopt;
            const auto first = command.find_first_not_of(" \t");
            if (first == std::string::npos || command.size() > kMaxCommand || command.find_first_of("\r\n") != std::string::npos ||
                command.find('\0') != std::string::npos || HasFormatCode(command)) return std::nullopt;
            command = command.substr(first, command.find_last_not_of(" \t") - first + 1);
            lastRequest_ = request;
            if (userEntered && (history_.empty() || history_.back() != command)) {
                history_.push_back(command);
                if (history_.size() > kMaxHistory) history_.erase(history_.begin());
            }
            RecordSubmitted(generation, command);
            return command;
        }

        // Closed too: the stock console empties the buffer as it opens and at each print while closed.
        bool ObserveBuffer(std::string text) {
            if (!enabled_) return false;
            constexpr std::size_t maxBuffer = 65536;
            if (text.size() > maxBuffer) text.erase(0, text.size() - maxBuffer);
            auto delta = BufferDelta(buffer_, text);
            bool changed = !delta.empty();
            if (!buffer_.empty() && !text.starts_with(buffer_) && delta.size() == text.size() && !pendingLine_.empty()) {
                AddNativeLine(pendingLine_);
                pendingLine_.clear();
                changed = true;
            }
            buffer_ = std::move(text);
            for (const char ch : delta) {
                if (ch == '\r') continue;
                if (ch == '\n') { AddNativeLine(pendingLine_); pendingLine_.clear(); }
                else {
                    if (pendingLine_.size() == 4096) { AddNativeLine(pendingLine_); pendingLine_.clear(); }
                    pendingLine_ += ch;
                }
            }
            return changed;
        }
        [[nodiscard]] const std::string& PendingOutput() const { return pendingLine_; }

    private:
        bool Accepts(std::uint64_t generation) const {
            return enabled_ && open_ && ready_ && !loading_ && generation == generation_;
        }
        void ResetHistory() { historyIndex_ = history_.size(); draft_.clear(); }
        void AddLine(std::string kind, std::string text) {
            lines_.push_back({++lineSerial_, std::move(kind), std::move(text)});
            if (lines_.size() > kMaxOutput) lines_.pop_front();
            ++outputRevision_;
        }
        // The engine's buffer holds code-page text; the UI, clipboard and JSON need UTF-8.
        void AddNativeLine(std::string_view native) {
            const auto text = Utf8(native);
            const auto folded = Fold(text);
            const bool error = folded.find("error") != std::string::npos || folded.find("unknown command") != std::string::npos ||
                folded.find("not found") != std::string::npos || folded.find("invalid") != std::string::npos;
            // Output after a submission belongs to that command until the next one; attribution goes by timing only.
            if (collecting_ && !lines_.empty() && lines_.back().serial == collecting_) {
                auto& command = lines_.back();
                // The engine echoes the submitted line before running it.
                if (std::exchange(echoPending_, false) && text == command.text) return;
                if (command.result.size() < kMaxOutput) {
                    command.result.push_back(text);
                    ++outputRevision_;
                    command.error = command.error || error;
                    return;
                }
                collecting_ = 0;
            }
            AddLine(error ? "error" : "output", text);
        }
        bool enabled_{false}, open_{false}, ready_{false}, loading_{false}, echoPending_{false};
        std::uint64_t generation_{1}, lastRequest_{0}, lineSerial_{0}, collecting_{0}, outputRevision_{0};
        std::string input_, draft_, buffer_, pendingLine_;
        std::size_t historyIndex_{0};
        std::vector<std::string> history_;
        std::deque<OutputLine> lines_;
    };
}
