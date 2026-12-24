#pragma once

#include <atomic>
#include <mutex>
#include <string>
#include <vector>

namespace OStimNet {

    enum class RequirementSeverity {
        Warning,
        Critical
    };

    struct RequirementIssue {
        RequirementSeverity severity{ RequirementSeverity::Warning };
        std::string dependency;
        std::string summary;
        std::string actionHint;
    };

    /// Evaluates required SKSE/mod dependencies once at kDataLoaded, logs actionable
    /// diagnostics, and displays an in-game Magelight modal (or HUD fallback if
    /// Magelight itself is unavailable) once per session when requirements are missing
    /// or outdated.
    class RequirementsCheck {
    public:
        static RequirementsCheck& GetSingleton();

        RequirementsCheck(const RequirementsCheck&) = delete;
        RequirementsCheck& operator=(const RequirementsCheck&) = delete;

        /// Runs all dependency/export checks. Call once during kDataLoaded after
        /// OStim, OStimNavigator, SkyrimNet, and Magelight UI have been initialized.
        void Evaluate();

        /// Clears transient in-flight modal state on PreLoadGame.
        void OnPreLoadGame();

        /// Schedules the one-time-per-session in-game warning if any issues were found.
        /// Call on kPostLoadGame and kNewGame.
        void NotifyOnGameReady();

        /// Returns a snapshot of detected missing/outdated requirement issues.
        [[nodiscard]] std::vector<RequirementIssue> GetIssues() const;

        [[nodiscard]] bool HasIssues() const;
        [[nodiscard]] bool HasCriticalIssues() const;

        /// Emits a one-time HUD notification when RAG scene search fails due to a
        /// missing or outdated OStimNavigator.dll.
        void NotifyMissingNavigatorRagOnce();

    private:
        RequirementsCheck() = default;
        ~RequirementsCheck() = default;

        void ShowWarningOnGameThread();

        mutable std::mutex mutex_;
        std::vector<RequirementIssue> issues_;
        bool evaluated_{ false };

        std::atomic<bool> notifiedSession_{ false };
        std::atomic<bool> modalPending_{ false };
        std::atomic<bool> runtimeRagWarned_{ false };
    };

}  // namespace OStimNet
