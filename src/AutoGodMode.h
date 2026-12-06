#pragma once

namespace fusiontools {
    // Protected by the service's godModeMutex_; polling runs on the game thread.
    class AutoGodModeLoadState {
    public:
        void BeginLoad() { loading_ = true; pending_ = false; }
        void FinishLoad(bool success, bool enabled) {
            if (!loading_) return;  // Ignore duplicate/stale completion messages.
            loading_ = false;
            pending_ = success && enabled;
        }
        void Cancel() { pending_ = false; }
        [[nodiscard]] bool Pending() const { return pending_; }
        bool TakeEnableRequest(bool enabled, bool playerReady, bool godMode, bool changing) {
            if (!enabled) Cancel();
            if (!pending_ || !playerReady || changing) return false;
            pending_ = false;  // One attempt per load; never enforce it during ordinary play.
            return !godMode;
        }

    private:
        bool loading_{false};
        bool pending_{false};
    };
}
