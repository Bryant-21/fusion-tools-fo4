#pragma once

#include "console/ConsoleSession.h"
#include "ui/UiText.h"

namespace fusiontools::console {
    struct ParsedBatch {
        std::vector<std::string> commands;
        std::string error;
    };
    inline ParsedBatch ParseBatch(std::string_view text) {
        constexpr std::size_t maxText = 128 * 1024, maxCommands = 256;
        ParsedBatch result;
        if (text.size() > maxText || text.find('\0') != std::string_view::npos) return {{}, i18n::Text("Batch exceeds 128 KiB or contains a null character")};
        std::size_t start = 0;
        while (start < text.size()) {
            const auto end = std::min(text.find_first_of("\r\n", start), text.size());
            auto line = text.substr(start, end - start);
            const auto first = line.find_first_not_of(" \t");
            if (first != std::string_view::npos) {
                line = line.substr(first, line.find_last_not_of(" \t") - first + 1);
                if (line.size() > Session::kMaxCommand) return {{}, i18n::Text("A command exceeds 512 bytes")};
                if (HasFormatCode(line)) return {{}, i18n::Text("Commands cannot contain %, which the game console reads as a format code")};
                result.commands.emplace_back(line); // Preserve case, arguments and all leading FormID zeros.
                if (result.commands.size() > maxCommands) return {{}, i18n::Text("Batch exceeds 256 commands")};
            }
            start = end + 1;
            if (end < text.size() && text[end] == '\r' && start < text.size() && text[start] == '\n') ++start;
        }
        if (result.commands.empty()) result.error = i18n::Text("Batch contains no commands");
        return result;
    }

    struct BatchEntry {
        std::string command, status{"pending"}, output;
    };
    class Batch {
    public:
        bool Start(std::uint64_t generation, std::vector<std::string> commands) {
            if (Running() || commands.empty()) return false;
            entries_.clear();
            for (auto& command : commands) entries_.push_back({std::move(command)});
            generation_ = generation; next_ = 0; capturedBytes_ = 0; active_.reset(); cancelled_ = false; baseline_.clear();
            return true;
        }
        [[nodiscard]] bool Running() const { return active_.has_value() || (!cancelled_ && next_ < entries_.size()); }
        [[nodiscard]] std::size_t Submitted() const { return next_; }
        [[nodiscard]] bool Cancelled() const { return cancelled_; }
        [[nodiscard]] const std::vector<BatchEntry>& Entries() const { return entries_; }
        void ObserveBuffer(std::uint64_t nowMs, const std::string& buffer) {
            if (!active_) return;
            const auto delta = BufferDelta(baseline_, buffer);
            baseline_ = buffer;
            if (delta.empty()) return;
            auto& entry = entries_[*active_];
            constexpr std::size_t maxOutput = 65536;
            const auto count = std::min({delta.size(), maxOutput - entry.output.size(), 256 * 1024 - capturedBytes_});
            entry.output += delta.substr(0, count); capturedBytes_ += count;
            lastOutput_ = nowMs;
        }
        void Cancel() {
            if (!Running()) return;
            cancelled_ = true;
            for (std::size_t i = next_; i < entries_.size(); ++i) entries_[i].status = "cancelled before submission";
            if (active_) entries_[*active_].status = "submitted; collection stopped";
            active_.reset();
        }
        // At most one dispatch per poll. A quiet window collects native output without treating it as success. Other mods
        // can write into the same buffer, so output is attributed by timing only.
        template <class Dispatch>
        void Poll(std::uint64_t nowMs, std::uint64_t generation, bool ready, const std::string& buffer, Dispatch dispatch) {
            if (!Running()) return;
            if (generation != generation_ || !ready) { Cancel(); return; }
            if (active_) {
                ObserveBuffer(nowMs, buffer);
                if (nowMs - started_ < 400 || (nowMs - lastOutput_ < 400 && nowMs - started_ < 2500)) return;
                auto& entry = entries_[*active_];
                entry.status = entry.output.empty() ? "submitted; no output observed" : "submitted; output collected";
                active_.reset();
            }
            if (cancelled_ || next_ == entries_.size()) return;
            baseline_ = buffer; started_ = lastOutput_ = nowMs;
            active_ = next_++;
            entries_[*active_].status = "submitted; collecting native output";
            dispatch(entries_[*active_].command);
        }
    private:
        std::vector<BatchEntry> entries_;
        std::optional<std::size_t> active_;
        std::size_t next_{0};
        std::size_t capturedBytes_{0};
        std::uint64_t generation_{0}, started_{0}, lastOutput_{0};
        bool cancelled_{false};
        std::string baseline_;
    };
}
