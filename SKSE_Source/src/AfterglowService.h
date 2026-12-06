#pragma once

#include <RE/Skyrim.h>
#include <chrono>
#include <cstdint>
#include <mutex>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include "ThreadRegistry.h"

namespace OStimNet {

/**
 * Manages automatic post-climax afterglow transitions.
 *
 * - Respects OStim's native end-on-orgasm globals (read-only; never overrides them):
 *   if OStim is configured to end the thread on a climax, afterglow is skipped.
 * - Prefetches a posture-relative, non-sexual cuddle/hug/kiss/resting scene via LLM RAG
 *   as soon as a qualifying climax fires.
 * - Waits out climax auto-transitions and intercepts the exit to the bounce-back scene
 *   so actors transition cleanly into afterglow instead of bouncing back into sex.
 * - Optional confirmation modal on player threads with a "Don't ask again in this thread"
 *   checkbox.
 * - Pauses ScheduledEvalService + OStim AutoMode during afterglow, fires a non-interrupting
 *   SkyrimNet afterglow reaction, auto-ends NPC-only afterglow threads after a timer, and
 *   resets cleanly for Round 2 if a sexual scene resumes.
 */
class AfterglowService {
public:
    static AfterglowService& GetSingleton() {
        static AfterglowService instance;
        return instance;
    }

    /// Called on the game thread when OStim emits `ostim_actor_orgasm`.
    void OnClimax(int threadID, const char* sceneID, RE::Actor* actor);

    /// Called on the game thread at the start of `OStimEventListener::HandleSceneChange`
    /// (after initial post-start suppression).
    /// Returns true if `HandleSceneChange` should suppress forwarding `sceneID` to the
    /// debounce queue (e.g. an intercepted climax auto-transition bounce-back scene).
    bool OnSceneChangeImmediate(int threadID, const char* sceneID);

    /// Called periodically (~1s) from ScheduledEvalService's background loop.
    void Tick(const std::vector<int>& activeThreads,
              bool isGamePaused,
              std::chrono::steady_clock::duration dt);

    /// Thread-safe query for whether `threadID` is currently resting in afterglow.
    bool IsInAfterglow(int threadID) const;

    /// Clears per-thread state when a thread ends, continues, or is cancelled.
    void OnThreadEnd(int threadID);

    /// Clears all state on game load / new game.
    void Reset();

    /// Returns true if the scene has explicit sexual actions/tags.
    static bool IsSexualScene(const char* sceneID);

private:
    AfterglowService() = default;

    struct ThreadAfterglowState {
        // Climax cycle tracking
        std::unordered_set<RE::FormID> climaxedActorsThisRound;
        bool                           ostimEndingThread{ false };
        bool                           suppressedForThread{ false };

        // Pending post-climax transition state
        bool                           pending{ false };
        bool                           waitingForTransitionExit{ false };
        bool                           bounceBackIntercepted{ false };
        bool                           searchInFlight{ false };
        bool                           searchDone{ false };
        bool                           modalOpen{ false };
        uint64_t                       searchGeneration{ 0 };
        std::string                    sourceSceneId;
        std::string                    prefetchedSceneId;
        std::string                    prefetchedSceneDesc;
        std::chrono::steady_clock::time_point climaxTriggeredAt{};
        std::chrono::steady_clock::time_point readyAt{};
        std::chrono::steady_clock::time_point minSlowMoReadyAt{};

        // Active afterglow state
        bool                           inAfterglow{ false };
        bool                           awaitingAfterglowWarpScene{ false };
        bool                           afterglowCommentFired{ false };
        std::string                    afterglowSceneId;
        std::string                    afterglowSceneDesc;
        std::chrono::steady_clock::time_point afterglowEnteredAt{};
        bool                           hasNpcEndTimer{ false };
        std::chrono::steady_clock::time_point npcEndAt{};
    };

    static bool ReadOStimGlobalBool(RE::FormID localFormID, bool defaultVal);
    static bool WillOStimEndThreadOnClimax(uint32_t threadID, RE::Actor* climaxActor);
    static bool IsIntentAllowed(Intent intent);
    static std::string ToLowerCopy(std::string_view sv);

    void OnPrefetchComplete(int threadID, uint64_t generation, std::string sceneId);
    void TryProceedToConfirmOrTransition(int threadID);
    void ShowConfirmationModal(int threadID, const std::string& targetSceneId, const std::string& targetSceneDesc);
    void ExecuteAfterglowTransition(int threadID, const std::string& targetSceneId, const std::string& targetSceneDesc);
    void FireAfterglowComment(int threadID, const std::string& sceneId, const std::string& fallbackDesc);
    void StopNpcAfterglowThread(int threadID);

    mutable std::mutex                             m_mutex;
    std::unordered_map<int, ThreadAfterglowState>  m_states;
};

}  // namespace OStimNet
