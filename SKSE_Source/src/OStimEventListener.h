#pragma once
#include <optional>
#include <unordered_map>
#include <unordered_set>
#include "api/OstimNG-API-Thread.h"
#include "api/OStimNavigator_PublicAPI.h"
#include "DebounceQueue.h"
#include "EventPayloadBuilder.h"
#include "OStimEventHelpers.h"
#include "SceneDescriptionUtils.h"
#include "SkyrimNetIntegration.h"
#include "SpeakerSelector.h"
#include "ThreadRegistry.h"
#include "OCumOverlayReader.h"
#include "ScheduledEvalService.h"
#include "PulloutService.h"
#include "AfterglowService.h"
#include "OVirginityService.h"
#include "ConfirmationModal.h"
#include "ui/ModalManager.h"
#include "ui/ThreadSetupModal.h"
#include "ui/UIManager.h"
namespace OStimNet {

class OStimEventListener : public RE::BSTEventSink<SKSE::ModCallbackEvent> {
public:
    static void Register() {
        static OStimEventListener instance;
        s_instance = &instance;
        if (auto* source = SKSE::GetModCallbackEventSource()) {
            source->AddEventSink(&instance);
            SKSE::log::info("OStimEventListener: registered for OStim mod callback events.");
        } else {
            SKSE::log::error("OStimEventListener: ModCallbackEventSource unavailable.");
        }
    }

    static OStimEventListener* GetInstance() { return s_instance; }

    // Called when the LLM callback or manual setup modal determines intent+roles for a non-OStimNet thread.
    // Transitions the thread to Active and fires ostimnet_start (without triggering OStimNet SmartUndress).
    void ClaimPendingNonOStimNetThread(int threadID) {
        ThreadRegistry::GetSingleton().SetPhase(threadID, ThreadPhase::Active);
        SKSE::log::info("OStimEventListener: thread {} claimed as OStimNet (external start), firing ostimnet_start", threadID);
        OnNewThreadStart(threadID, /*isExternalStart=*/true);
    }

    // Called from ConfirmThread native after ConfirmClaim() succeeds.
    // If HandleStart already ran and left the thread Pending (waiting for claim binding),
    // this applies the claim data to the thread and fires ostimnet_start immediately.
    // If HandleStart hasn't run yet, the claim will be consumed there instead.
    void TryActivateClaimedThread(int threadID) {
        // If HandleStart hasn't fired yet, the thread won't have actor data in the registry.
        // Do nothing — ConsumeActiveClaim will be called from HandleStart.
        if (!ThreadRegistry::GetSingleton().HasStarted(threadID)) {
            SKSE::log::info("OStimEventListener: TryActivateClaimedThread thread {} HandleStart hasn't fired yet, claim will be consumed there", threadID);
            return;
        }
        auto& registry = OStimNet::ThreadRegistry::GetSingleton();
        if (!registry.ConsumeActiveClaim(threadID)) {
            SKSE::log::warn("OStimEventListener: TryActivateClaimedThread thread {} no Claiming entry to consume", threadID);
            return;
        }
        SKSE::log::info("OStimEventListener: TryActivateClaimedThread thread {} claim consumed, firing ostimnet_start", threadID);
        OnNewThreadStart(threadID);
    }

    // Called from Papyrus OcumApplied native. Appends cum-applied data to the thread's
    // pending climax batch and resets the debounce timer.
    void RegisterOcumApplied(int threadID, RE::FormID orgasmerID, RE::FormID targetID,
                             float amountML, const std::string& area, const std::string& sceneID) {
        if (_ignoredThreads.contains(threadID)) return;
        _dq.PostClimaxOcumApplied(threadID, orgasmerID, targetID, amountML, area, sceneID);
    }

    // Called from Papyrus OcumSquirt native. Appends a squirt entry to the thread's
    // pending climax batch and resets the debounce timer.
    void RegisterOcumSquirt(int threadID, RE::FormID actorID, const std::string& sceneID, const std::string& squirtType) {
        if (_ignoredThreads.contains(threadID)) return;
        _dq.PostClimaxSquirt(threadID, actorID, sceneID, squirtType);
    }

    // Called on kPreLoadGame to discard all in-flight state. OStim threads are
    // dead after a game load, so we must not carry over actors, pending sets, or
    // continuation data from the previous session.
    void Reset() {
        _dq.Stop();
        _ignoredThreads.clear();
        _optOutChecks.clear();
        _pendingEnds.clear();
        _suppressNextSceneChange.clear();
        _suppressNextSpeedChange.clear();
        _skipNextSceneTrigger.clear();
        ThreadDataStore::GetSingleton().ClearAll();
        ScheduledEvalService::GetSingleton().Reset();
        PulloutService::GetSingleton().Reset();
        AfterglowService::GetSingleton().Reset();
        OVirginityService::GetSingleton().Reset();
        ConfirmationModal::GetSingleton().Reset();
        SKSE::log::info("OStimEventListener: reset on game load.");
    }

    // Called when the user cancels external thread setup or the thread is discarded.
    void CancelPendingThread(int threadID) {
        _pendingEnds.erase(threadID);
        _dq.CancelThreadEndGrace(threadID);
        _suppressNextSceneChange.erase(threadID);
        _suppressNextSpeedChange.erase(threadID);
        _skipNextSceneTrigger.erase(threadID);
        ThreadDataStore::GetSingleton().ClearThread(threadID);
        AfterglowService::GetSingleton().OnThreadEnd(threadID);
        OVirginityService::GetSingleton().ClearThread(threadID);
        SKSE::log::info("OStimEventListener: thread {} cancelled and cleared", threadID);
    }

    /// Suppresses the next scene-change narration trigger for `threadID` (e.g. after virginity loss).
    void MarkSkipNextSceneTrigger(int threadID) {
        _skipNextSceneTrigger.insert(threadID);
    }

    /// Clears any pending one-shot scene-change trigger suppression for `threadID`.
    void ClearSkipNextSceneTrigger(int threadID) {
        _skipNextSceneTrigger.erase(threadID);
    }


protected:
    // ProcessEvent must return as fast as possible — OStim's BSTEventSource holds
    // its BSSpinLock for the entire duration of the notification, and any re-entry
    // into OStim (GetActors, GetCurrentSceneID, etc.) or back into SendEvent will
    // deadlock. Copy all event data here and dispatch everything via AddTask so
    // our handlers run on the next game frame, outside the lock.
    RE::BSEventNotifyControl ProcessEvent(const SKSE::ModCallbackEvent* event,
                                          RE::BSTEventSource<SKSE::ModCallbackEvent>*) override {
        if (!event) return RE::BSEventNotifyControl::kContinue;

        const std::string name(event->eventName);
        if (name != "ostim_thread_start" &&
            name != "ostim_thread_scenechanged" &&
            name != "ostim_thread_speedchanged" &&
            name != "ostim_actor_orgasm" &&
            name != "ostim_thread_end") {
            return RE::BSEventNotifyControl::kContinue;
        }

        const int      numArg   = static_cast<int>(event->numArg);
        const std::string strArg(event->strArg.c_str());
        const RE::FormID senderID = event->sender ? event->sender->GetFormID() : 0;

        if (auto* taskIF = SKSE::GetTaskInterface()) {
            taskIF->AddTask([this, name, numArg, strArg, senderID]() {
                UI::ScopedGameTask gameTaskScope;
                RouteEvent({ name, numArg, strArg, senderID });
            });
        }

        return RE::BSEventNotifyControl::kContinue;
    }

private:
    static constexpr float kContinuationGraceSeconds = 5.0f;

    struct OStimEvent {
        std::string name;
        int         threadID;
        std::string strArg;
        RE::FormID  senderID;
    };

    // Thread metadata a mod can set on its OThreadBuilder (SetMetadata / SetMetadataCSV) to keep OStimNet out of
    // that thread entirely: it is never registered, so no setup modal, LLM evaluation, claim, undressing,
    // narration, scheduled evaluation or actions.
    static constexpr const char* kIgnoreMetadata = "ostimnet:ignore";

    // Threads that opted out with kIgnoreMetadata. Game-thread only.
    std::unordered_set<int> _ignoredThreads;

    // Threads whose kIgnoreMetadata check is still running; their events wait here and are
    // replayed in order once the answer is in. Game-thread only.
    std::unordered_map<int, std::vector<OStimEvent>> _optOutChecks;

    void RouteEvent(const OStimEvent& ev) {
        if (auto it = _optOutChecks.find(ev.threadID); it != _optOutChecks.end()) {
            it->second.push_back(ev);
            return;
        }
        if (ev.name == "ostim_thread_start") {
            CheckOptOutThenStart(ev.threadID);
            return;
        }
        if (_ignoredThreads.contains(ev.threadID)) {
            if (ev.name == "ostim_thread_end") _ignoredThreads.erase(ev.threadID);
            return;
        }
        DispatchEvent(ev);
    }

    void DispatchEvent(const OStimEvent& ev) {
        const int numArg = ev.threadID;
        const auto& name = ev.name;
        const auto& strArg = ev.strArg;
        if (name == "ostim_thread_start") {
            HandleStart(numArg);
        } else if (name == "ostim_thread_scenechanged") {
            HandleSceneChange(numArg, strArg.c_str());
        } else if (name == "ostim_thread_speedchanged") {
            int speed = strArg.empty() ? 0 : std::stoi(strArg);
            OnSpeedChanged(numArg, speed);
        } else if (name == "ostim_actor_orgasm") {
            auto* actor = ev.senderID ? RE::TESForm::LookupByID<RE::Actor>(ev.senderID) : nullptr;
            OnClimax(numArg, strArg.c_str(), actor);
        } else if (name == "ostim_thread_end") {
            HandleEnd(numArg);
        }
    }

    // OThread.HasMetadata is Papyrus-only, so it is dispatched to the VM and answered on a later frame.
    class OptOutCheckCallback : public RE::BSScript::IStackCallbackFunctor {
    public:
        explicit OptOutCheckCallback(int threadID) : _threadID(threadID) {}
        void operator()(RE::BSScript::Variable result) override {
            const bool ignore = result.IsBool() && result.GetBool();
            const int threadID = _threadID;
            if (auto* taskIF = SKSE::GetTaskInterface()) {
                taskIF->AddTask([threadID, ignore]() {
                    UI::ScopedGameTask gameTaskScope;
                    if (auto* self = OStimEventListener::GetInstance()) self->FinishOptOutCheck(threadID, ignore);
                });
            }
        }
        void SetObject(const RE::BSTSmartPointer<RE::BSScript::Object>&) override {}

    private:
        int _threadID;
    };

    void CheckOptOutThenStart(int threadID) {
        _ignoredThreads.erase(threadID);
        auto* vm = RE::BSScript::Internal::VirtualMachine::GetSingleton();
        RE::BSTSmartPointer<RE::BSScript::IStackCallbackFunctor> cb(new OptOutCheckCallback(threadID));
        if (vm && vm->DispatchStaticCall("OThread", "HasMetadata",
                RE::MakeFunctionArguments(std::int32_t{ threadID }, RE::BSFixedString(kIgnoreMetadata)), cb)) {
            _optOutChecks[threadID];
            return;
        }
        SKSE::log::warn("OStimEventListener: thread {} metadata check could not be dispatched, handling it normally", threadID);
        HandleStart(threadID);
    }

    void FinishOptOutCheck(int threadID, bool ignore) {
        auto node = _optOutChecks.extract(threadID);
        if (node.empty()) return;  // cleared by a game load meanwhile
        if (ignore) {
            _ignoredThreads.insert(threadID);
            SKSE::log::info("OStimEventListener: thread {} has metadata '{}', leaving it alone", threadID, kIgnoreMetadata);
        } else {
            HandleStart(threadID);
        }
        for (const auto& ev : node.mapped()) RouteEvent(ev);
    }

    // Tracks recently ended threads whose ostimnet_stop is deferred during the
    // 5-second continuation grace period (actor add/remove/swap or quick restart).
    // Game-thread only.
    struct PendingEnd {
        int                                   oldThreadID;
        std::vector<uint32_t>                 oldFormIDs;
        bool                                  explicitContinuation{false};
        std::chrono::steady_clock::time_point recordedAt;
    };
    std::unordered_map<int, PendingEnd> _pendingEnds;

    // Threads whose first ostim_thread_scenechanged should be suppressed
    // (fired automatically by OStim right after thread start).
    std::unordered_set<int> _suppressNextSceneChange;

    // Threads whose first ostim_thread_speedchanged should be suppressed
    // (fired automatically by OStim right after thread start).
    std::unordered_set<int> _suppressNextSpeedChange;

    // Threads whose next scene change should have skipTrigger forced to true.
    // Set when a thread transitions through a scene where at least one actor
    // has the 'climaxing' tag (i.e. the post-climax transition scene).
    // Consumed (and cleared) the next time OnSceneChanged fires for that thread.
    std::unordered_set<int> _skipNextSceneTrigger;

    // Unified background service: debounces scene changes, climax batches, speed
    // changes, and thread-end grace timers, and runs periodic spectator/proximity scans.
    DebounceQueue _dq{
        [this](int tid, const std::string& sid, bool fromEndFlush) { OnSceneChanged(tid, sid, fromEndFlush); },
        [this](int tid, const DebounceQueue::ClimaxBatchData& data, bool suppressReaction) { OnClimaxBatch(tid, data, suppressReaction); },
        [this](int tid, int32_t speed, bool fromEndFlush) { OnSpeedChangeFired(tid, speed, fromEndFlush); },
        [this](int tid) { OnThreadEndGraceExpired(tid); },
        []() {
            auto activeActors = ThreadRegistry::GetSingleton().GetActiveThreadActors();
            DebounceQueue::ActiveThreadList result;
            result.reserve(activeActors.size());
            for (const auto& [tid, formIDs] : activeActors)
                result.emplace_back(tid, formIDs);
            return result;
        }
    };

    inline static OStimEventListener* s_instance = nullptr;

    // Queries current actor FormIDs for a thread directly from OStim without
    // mutating ThreadRegistry (so pending-end state on the same threadID stays
    // intact until continuation vs unrelated reuse is resolved).
    static std::vector<uint32_t> PeekOStimActorFormIDs(int threadID) {
        std::vector<uint32_t> formIDs;
        if (!g_ostimThreadInterface) return formIDs;
        constexpr uint32_t kMaxActors = 8;
        OstimNG_API::Thread::ActorData buffer[kMaxActors];
        uint32_t count = g_ostimThreadInterface->GetActors(static_cast<uint32_t>(threadID), buffer, kMaxActors);
        formIDs.reserve(count);
        for (uint32_t i = 0; i < count; ++i) {
            formIDs.push_back(buffer[i].formID);
        }
        return formIDs;
    }

    // Finds a non-expired pending end matching `newActors` (overlap >= max(1, old.size()-1)).
    // Also finalizes any already-expired pending ends opportunistically.
    int FindMatchingPendingEnd(const std::vector<uint32_t>& newActors) {
        const auto now = std::chrono::steady_clock::now();
        std::vector<int> expiredIDs;
        int matchedSourceID = -1;

        for (const auto& [oldID, pending] : _pendingEnds) {
            float age = std::chrono::duration<float>(now - pending.recordedAt).count();
            if (age > kContinuationGraceSeconds) {
                expiredIDs.push_back(oldID);
                continue;
            }
            if (matchedSourceID != -1) continue;

            const auto& old = pending.oldFormIDs;
            uint32_t required = old.size() > 1 ? static_cast<uint32_t>(old.size()) - 1 : 1u;
            uint32_t matches  = 0;
            for (uint32_t fid : old) {
                if (std::find(newActors.begin(), newActors.end(), fid) != newActors.end()) {
                    ++matches;
                }
            }
            if (matches >= required) {
                matchedSourceID = oldID;
            }
        }

        for (int expID : expiredIDs) {
            _pendingEnds.erase(expID);
            _dq.CancelThreadEndGrace(expID);
            FinalizeThreadEnd(expID, "");
        }

        return matchedSourceID;
    }

    // Called when ostim_thread_start fires. Resolves genuine start vs continuation.
    void HandleStart(int threadID) {
        // Peek incoming actors BEFORE FetchAndStoreActors mutates _threads[threadID],
        // so if an unrelated thread reuses `threadID` while its previous run is still
        // in the 5s stop grace period, we can finalize the old run with its intact data.
        const auto incomingActors = PeekOStimActorFormIDs(threadID);
        const int sourceID = FindMatchingPendingEnd(incomingActors);

        if (sourceID != -1) {
            // Continuation matched: cancel the deferred stop so ostimnet_stop never fires
            // and the predecessor's state remains intact for CopyStateForContinuation.
            _pendingEnds.erase(sourceID);
            _dq.CancelThreadEndGrace(sourceID);

            // Edge case: if a DIFFERENT unrelated pending end was occupying `threadID`,
            // finalize it before FetchAndStoreActors overwrites `_threads[threadID]`.
            if (sourceID != threadID && _pendingEnds.contains(threadID)) {
                _pendingEnds.erase(threadID);
                _dq.CancelThreadEndGrace(threadID);
                FinalizeThreadEnd(threadID, "");
            }

            // Snapshot old FormIDs BEFORE FetchAndStoreActors overwrites the store.
            // Critical for same-ID continuations so CopyStateForContinuation can
            // identify joiners and departed actors.
            std::vector<uint32_t> preUpdateFormIDs = ThreadRegistry::GetSingleton().GetActorFormIDs(threadID);
            auto newActors = ThreadDataStore::GetSingleton().FetchAndStoreActors(threadID);
            _dq.Start();
            if (ThreadRegistry::GetSingleton().IsPlayerThread(threadID)) {
                UI::UIManager::GetSingleton().NotifyPlayerSceneTransition(1500);
            }

            SKSE::log::info("OStimEventListener: thread {} is continuation of thread {} (deferred stop cancelled)",
                            threadID, sourceID);
            std::vector<uint32_t> oldActorFIDs = (sourceID == threadID)
                ? preUpdateFormIDs
                : ThreadRegistry::GetSingleton().GetActorFormIDs(sourceID);
            ThreadDataStore::GetSingleton().CopyStateForContinuation(sourceID, threadID, preUpdateFormIDs);
            _suppressNextSpeedChange.insert(threadID);
            OnThreadContinued(sourceID, threadID, oldActorFIDs);
            AfterglowService::GetSingleton().OnThreadEnd(sourceID);
            OVirginityService::GetSingleton().TransferForContinuation(sourceID, threadID, newActors);
            // Carry non-participant spectators over; drop the ones who just joined the scene.
            for (auto [specID, targetID] : ThreadRegistry::GetSingleton().TransferSpectatorsForContinuation(sourceID, threadID, newActors))
                DebounceQueue::FireRemoveSpectatorEvent(specID, targetID, sourceID);
            if (sourceID != threadID) {
                ThreadDataStore::GetSingleton().ClearThread(sourceID);
            }
            return;
        }

        // Not a continuation. If `threadID` itself had a pending stop grace timer from
        // an unrelated prior run, finalize it now BEFORE FetchAndStoreActors overwrites it.
        if (_pendingEnds.contains(threadID)) {
            _pendingEnds.erase(threadID);
            _dq.CancelThreadEndGrace(threadID);
            FinalizeThreadEnd(threadID, "");
        }

        const bool hadEndedEntry = (ThreadRegistry::GetSingleton().GetPhase(threadID) == ThreadPhase::Ended);
        auto newActors = ThreadDataStore::GetSingleton().FetchAndStoreActors(threadID);
        _dq.Start();
        if (ThreadRegistry::GetSingleton().IsPlayerThread(threadID)) {
            UI::UIManager::GetSingleton().NotifyPlayerSceneTransition(1500);
        }

        if (hadEndedEntry) {
            ThreadRegistry::GetSingleton().ResetStaleStateForNewStart(threadID);
        }

        SKSE::log::info("OStimEventListener: thread {} is a new start", threadID);

        // Suppress the automatic post-start scene change and speed change now, regardless of
        // deferral, so the events don't slip through while we wait for Papyrus metadata.
        _suppressNextSceneChange.insert(threadID);
        _suppressNextSpeedChange.insert(threadID);
        OVirginityService::GetSingleton().OnThreadStart(threadID, newActors);

        // --- Fast path: ClaimThread/ConfirmThread already arrived (Phase-2 protocol) ---
        // ConfirmClaim binds a pre-allocated claim token to this threadID.
        // If that already happened before HandleStart fired, ConsumeActiveClaim applies
        // the pre-set intent/sexual/actors and transitions the thread to Active immediately.
        if (ThreadRegistry::GetSingleton().ConsumeActiveClaim(threadID)) {
            SKSE::log::info("OStimEventListener: thread {} claim consumed in HandleStart, firing ostimnet_start immediately", threadID);
            OnNewThreadStart(threadID);
            return;
        }

        // Non-OStimNet path: FetchAndStoreActors already set the phase to Pending.
        // Queue LLM evaluation to determine intent + actor roles.
        // ostimnet_start fires when ClaimPendingNonOStimNetThread() is called by the callback.
        std::vector<RE::FormID> actorFormIDs;
        for (uint32_t fid : newActors) actorFormIDs.push_back(static_cast<RE::FormID>(fid));

        if (ThreadRegistry::GetSingleton().HasPendingClaimForActors(newActors)) {
            // The incoming actors match an unconfirmed claim token — this is an OStimNet-owned
            // thread in the race window between OThreadBuilder.Start() firing ostim_thread_start
            // and Papyrus calling ConfirmThread.  Do not queue a non-OStimNet LLM evaluation;
            // ConfirmThread -> TryActivateClaimedThread will consume the claim and fire
            // ostimnet_start when it arrives.
            SKSE::log::info("OStimEventListener: thread {} waiting for ConfirmThread — actors match pending claim, skipping non-OStimNet LLM eval", threadID);
            return;
        }

        bool isPlayer = ThreadRegistry::GetSingleton().IsPlayerThread(threadID);
        bool manualSetup = isPlayer
            ? Config::GetSingleton().ExternalScenesPlayerThread()
            : Config::GetSingleton().ExternalScenesNpcThreads();

        if (manualSetup) {
            SKSE::log::info("OStimEventListener: thread {} is non-OStimNet (isPlayer={}), manual setup enabled — opening Magelight setup modal",
                            threadID, isPlayer);
            UI::ThreadSetupModal::GetSingleton().ShowExternalThreadSetup(threadID);
        } else {
            SKSE::log::info("OStimEventListener: thread {} is non-OStimNet, queuing LLM evaluation", threadID);
            SkyrimNetIntegration::EvaluateExternalSexualThread(actorFormIDs, threadID);
        }
    }

    // Called when ostim_thread_end fires.
    void HandleEnd(int threadID) {
        const bool isCont    = ThreadDataStore::GetSingleton().IsContinuation(threadID);
        const bool wasActive = (ThreadRegistry::GetSingleton().GetPhase(threadID) == ThreadPhase::Active);
        const std::string interruptReason = isCont ? "" : DetectThreadInterruptionReason(threadID);
        auto formIDs = ThreadRegistry::GetSingleton().GetActorFormIDs(threadID);

        ThreadRegistry::GetSingleton().SetPhase(threadID, ThreadPhase::Ended);

        // Always stop the scheduled eval timer when a thread physically ends —
        // the timer is independent of continuation data and must not keep firing
        // for a dead OStim thread.
        ScheduledEvalService::GetSingleton().OnThreadEnd(threadID);

        // Defer ostimnet_stop for 5s on non-interrupted multi-actor active threads
        // (and explicit OStimNet continuations) so actor add/remove/swap or quick
        // restarts preserve thread state (sexual, intent, timeline, spectators) and
        // never emit a premature ostimnet_stop.
        const bool shouldDeferStop = interruptReason.empty() &&
            ((wasActive && formIDs.size() >= 2) || (!formIDs.empty() && isCont));

        if (shouldDeferStop) {
            // Flush pending scene/speed changes into timeline silently so they don't
            // fire stale reactions on a dead OStim thread during the 5s grace window.
            _dq.FlushSceneChange(threadID);
            _dq.FlushSpeedChange(threadID);

            _pendingEnds[threadID] = PendingEnd{
                threadID, std::move(formIDs), isCont, std::chrono::steady_clock::now()};
            _dq.Start();
            _dq.PostThreadEndGrace(
                threadID,
                std::chrono::milliseconds(static_cast<int>(kContinuationGraceSeconds * 1000.0f)));
            SKSE::log::info("OStimEventListener: thread {} ended — deferring stop for {:.0f}s continuation grace period (explicitCont={})",
                            threadID, kContinuationGraceSeconds, isCont);
        } else {
            _pendingEnds.erase(threadID);
            _dq.CancelThreadEndGrace(threadID);
            FinalizeThreadEnd(threadID, interruptReason);
        }
    }

    // Called on the game thread when a thread's 5-second stop grace timer expires.
    void OnThreadEndGraceExpired(int threadID) {
        auto it = _pendingEnds.find(threadID);
        if (it == _pendingEnds.end()) {
            // Already consumed by HandleStart as a continuation, or already finalized.
            return;
        }
        _pendingEnds.erase(it);
        SKSE::log::info("OStimEventListener: thread {} continuation grace period expired — finalizing stop", threadID);
        FinalizeThreadEnd(threadID, "");
    }

    // Runs full end-of-encounter teardown and fires ostimnet_stop.
    void FinalizeThreadEnd(int threadID, const std::string& interruptReason) {
        SKSE::log::info("OStimEventListener: thread {} finalized end (interruptReason='{}')", threadID, interruptReason);
        UI::ModalManager::GetSingleton().CancelModalsForThread(threadID);
        OnThreadEnd(threadID, interruptReason);
        ThreadDataStore::GetSingleton().ClearThread(threadID);
        if (!ThreadRegistry::GetSingleton().HasActiveThreads() && !_dq.HasPendingThreadEnds()) {
            _dq.Stop();
        }
    }

    // Fired when the scene (node) of a thread changes.
    // Fires papyrus mod event: ostimnet_scene_change
    //   numArg = threadID  |  strArg = sceneID  |  sender = None
    // Suppressed once per thread immediately after ostimnet_start.
    // Debounced: registers a pending entry; the poll thread calls OnSceneChanged after 2s of silence.
    void HandleSceneChange(int threadID, const char* sceneID) {
        if (_suppressNextSceneChange.erase(threadID) > 0) {
            SKSE::log::info("OStimEventListener: suppressing initial scene change for thread {}", threadID);
            if (sceneID && sceneID[0] != '\0' &&
                !(ONavIsIdle && ONavIsTransit && (ONavIsIdle(sceneID) || ONavIsTransit(sceneID)))) {
                OVirginityService::GetSingleton().OnSceneChanged(threadID, sceneID);
            }
            return;
        }
        // Let AfterglowService intercept climax auto-transition exits, track warp landing,
        // and detect Round 2 transitions out of afterglow.
        if (AfterglowService::GetSingleton().OnSceneChangeImmediate(threadID, sceneID)) {
            _dq.CancelSceneChange(threadID);
            SKSE::log::info("OStimEventListener: thread {} bounce-back scene '{}' suppressed by afterglow interception",
                            threadID, sceneID ? sceneID : "");
            return;
        }
        // Skip idle/intro/transition scenes — they are not meaningful scene changes.
        // However, if this transition has at least one actor with the 'climaxing' tag,
        // mark the thread so the *next* real scene change will have skipTrigger=true.
        if (ONavIsIdle && ONavIsIntro && ONavIsTransit && sceneID) {
            bool isIdleOrTransit = ONavIsIdle(sceneID) || ONavIsTransit(sceneID);
            SKSE::log::info("OStimEventListener: thread {} isIdleOrTransit({}) = {}", threadID, sceneID, isIdleOrTransit);
            if (isIdleOrTransit) {
                _dq.CancelSceneChange(threadID);
                if (ONavSceneHasActorWithTag && ONavSceneHasActorWithTag(sceneID, "climaxing")) {
                    _skipNextSceneTrigger.insert(threadID);
                    SKSE::log::info("OStimEventListener: thread {} transition scene has 'climaxing' actor, marking skipTrigger for next scene change", threadID);
                }
                return;
            }
        } else {
            SKSE::log::info("OStimEventListener: thread {} ONavIsIdle/ONavIsIntro/ONavIsTransit not resolved or sceneID null, skipping filter", threadID);
        }
        OVirginityService::GetSingleton().OnSceneChanged(threadID, sceneID ? sceneID : "");
        _dq.PostSceneChange(threadID, sceneID ? sceneID : "");
        SKSE::log::info("OStimEventListener: thread {} scene change pending ({})", threadID, sceneID ? sceneID : "");
    }

    // --- event handlers -------------------------------------------------------

    // Fires ostimnet_start for a new (non-continuation) thread.
    // Called from HandleStart when the claim is consumed (OStimNet path), or from
    // ClaimPendingNonOStimNetThread when the LLM callback resolves (non-OStimNet path).
    void OnNewThreadStart(int threadID, bool isExternalStart = false) {
        SKSE::log::info("OStimEventListener: firing ostimnet_start for thread {} (externalStart={})", threadID, isExternalStart);
        ScheduledEvalService::GetSingleton().OnThreadStart(threadID);

        const bool undressingEnabled = ThreadRegistry::GetSingleton().IsPlayerThread(threadID)
            ? Config::GetSingleton().EnableUndressingPlayer()
            : Config::GetSingleton().EnableUndressingNpc();
        bool startsWithUndressing = !isExternalStart && undressingEnabled &&
            ThreadRegistry::GetSingleton().ResolveStartsUndressing(threadID);
        if (startsWithUndressing) {
            OStimNet::ThreadDataStore::GetSingleton().SetUndressing(threadID, true);
            SKSE::log::info("OStimEventListener: thread {} undressing state initialised -> true", threadID);
        }
        if (g_ostimThreadInterface && g_ostimThreadInterface->IsThreadValid(static_cast<uint32_t>(threadID))) {
            if (const char* curScene = g_ostimThreadInterface->GetCurrentSceneID(static_cast<uint32_t>(threadID));
                curScene && curScene[0] != '\0') {
                OVirginityService::GetSingleton().ClampInitialVirginSpeed(threadID, curScene);
            }
        }


        // Build start event — use approach-specific description when opening with undressing.
        std::string curSceneID;
        if (g_ostimThreadInterface && g_ostimThreadInterface->IsThreadValid(static_cast<uint32_t>(threadID))) {
            const char* rawScene = g_ostimThreadInterface->GetCurrentSceneID(static_cast<uint32_t>(threadID));
            if (rawScene) curSceneID = rawScene;
        }

        RE::Actor* speaker = SelectSpeakerActor(threadID, Config::GetSingleton().CommentGenderPriority());
        std::string startJson;
        std::string initialBaseDesc;
        if (startsWithUndressing) {
            const auto& actorPtrs = ThreadRegistry::GetSingleton().GetActorPtrs(threadID);
            std::string name0 = actorPtrs.size() > 0
                ? ThreadRegistry::GetActorDisplayName(actorPtrs[0], "Actor 1") : "Actor 1";
            std::string name1 = actorPtrs.size() > 1
                ? ThreadRegistry::GetActorDisplayName(actorPtrs[1], "Actor 2") : "Actor 2";
            bool isOStimApproach = (ThreadRegistry::GetSingleton().IsPlayerThread(threadID)
                ? OStimNet::Config::GetSingleton().UndressingApproachPlayer()
                : OStimNet::Config::GetSingleton().UndressingApproachNpc()) == "OStim";
            if (isOStimApproach)
                initialBaseDesc = name1 + " undresses themselves. " + name1 + " undresses " + name0 + ". Both actors are standing.";
            else
                initialBaseDesc = name0 + " undresses " + name1 + " and " + name1 + " undresses " + name0 + ". Both actors are standing.";
            SKSE::log::info("OStimEventListener: thread {} undressing start msg (approach={}): {}",
                threadID, isOStimApproach ? "OStim" : "non-OStim", initialBaseDesc);
            startJson = EventPayloadBuilder::BuildStart(threadID, initialBaseDesc, speaker);
        } else {
            initialBaseDesc = GetSceneDescriptionWithoutPace(static_cast<uint32_t>(threadID), curSceneID);
            startJson = EventPayloadBuilder::BuildStart(threadID, speaker);
        }

        const std::string initialPace = startsWithUndressing
            ? ""
            : ComputeScenePaceTier(static_cast<uint32_t>(threadID));
        if (!curSceneID.empty()) {
            ThreadDataStore::GetSingleton().SetCurrentPosition(
                threadID, ExtractPositionFromSceneTags(curSceneID.c_str()));
        }
        ThreadDataStore::GetSingleton().RecordInitialScene(threadID, curSceneID, initialBaseDesc, initialPace);
        SkyrimNetIntegration::CaptureThreadPhysicalTraits(threadID);

        FireModEvent("ostimnet_start", startJson.c_str(), static_cast<float>(threadID), speaker);
    }

    // Fired when a thread starts that continues an older thread (actor was added/removed).
    // oldThreadID: the thread that just ended
    // newThreadID: the new thread that replaced it
    void OnThreadContinued(int oldThreadID, int newThreadID, const std::vector<uint32_t>& oldActorFIDs) {
        SKSE::log::info("OStimEventListener: thread {} continued as {}, firing ostimnet_continue_thread", oldThreadID, newThreadID);
        ScheduledEvalService::GetSingleton().OnThreadStart(newThreadID);

        std::string curSceneID;
        if (g_ostimThreadInterface && g_ostimThreadInterface->IsThreadValid(static_cast<uint32_t>(newThreadID))) {
            const char* rawScene = g_ostimThreadInterface->GetCurrentSceneID(static_cast<uint32_t>(newThreadID));
            if (rawScene) curSceneID = rawScene;
        }
        if (!curSceneID.empty()) {
            ThreadDataStore::GetSingleton().SetCurrentPosition(
                newThreadID, ExtractPositionFromSceneTags(curSceneID.c_str()));
        }

        RE::Actor* speaker = SelectSpeakerActor(newThreadID, Config::GetSingleton().CommentGenderPriority());
        std::string json = EventPayloadBuilder::BuildContinueThread(oldThreadID, newThreadID, oldActorFIDs, speaker);

        std::string joinSummary;
        {
            auto parsed = nlohmann::json::parse(json, nullptr, /*allow_exceptions=*/false);
            if (!parsed.is_discarded() && parsed.is_object()) {
                joinSummary = parsed.value("msg", "");
            }
        }

        const std::string newBaseDesc = GetSceneDescriptionWithoutPace(static_cast<uint32_t>(newThreadID), curSceneID);
        const std::string paceTier    = ComputeScenePaceTier(static_cast<uint32_t>(newThreadID));
        auto transition = ThreadDataStore::GetSingleton().RecordContinuationTransition(
            newThreadID, joinSummary, curSceneID, newBaseDesc, paceTier);
        SkyrimNetIntegration::CaptureThreadPhysicalTraits(newThreadID);

        // Concise 1-line persistent milestone in recent_events (skipTrigger=true).
        FireModEvent("ostimnet_continue_thread", json.c_str(), static_cast<float>(newThreadID), speaker);

        // Trigger spoken transition reaction via "meta" diff + Jev speaker if unmuted & priority thread.
        bool skipTrigger = Config::GetSingleton().IsMuted() ||
                           !ThreadDataStore::GetSingleton().GetSexual(newThreadID).value_or(false);
        if (!skipTrigger && Config::GetSingleton().CommentsPrioritizeNearestThread()) {
            int priorityThread = SelectPriorityThread(ThreadRegistry::GetSingleton().GetActiveThreadActors());
            if (priorityThread != -1 && priorityThread != newThreadID) {
                skipTrigger = true;
            }
        }
        if (!skipTrigger) {
            ThreadDataStore::GetSingleton().TryConsumeCommentCooldown(newThreadID, 0);
            SkyrimNetIntegration::TriggerSceneTransitionReaction(newThreadID, transition, "continue_join");
        }
    }

    // Called by the poll thread (via AddTask) and by OnThreadEnd flush when debounce resolves.
    // Records settled scene in timeline; triggers non-persistent "meta" diff + Jev speaker reaction when eligible.
    void OnSceneChanged(int threadID, const std::string& sceneID, bool fromEndFlush = false) {
        SKSE::log::info("OStimEventListener: thread {} scene change fired ({}, fromEndFlush={})",
                        threadID, sceneID, fromEndFlush);

        std::string position = ExtractPositionFromSceneTags(sceneID.c_str());
        ThreadDataStore::GetSingleton().SetCurrentPosition(threadID, position);

        // Clear temporary Undressing state once the thread moves into a real non-undressing scene.
        if (OStimNet::ThreadDataStore::GetSingleton().IsUndressing(threadID)) {
            std::string lowerScene = sceneID;
            std::transform(lowerScene.begin(), lowerScene.end(), lowerScene.begin(),
                           [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
            bool isUndressScene = (sceneID == "OStim2PStandingApartMF") ||
                                  (lowerScene.find("undress") != std::string::npos) ||
                                  (lowerScene.find("attire_sy6") != std::string::npos);
            if (!isUndressScene && ONavGetSceneTags) {
                const char* tagsJson = ONavGetSceneTags(sceneID.c_str());
                if (tagsJson && std::string_view(tagsJson).find("\"undressing\"") != std::string_view::npos) {
                    isUndressScene = true;
                }
            }
            if (!isUndressScene) {
                OStimNet::ThreadDataStore::GetSingleton().SetUndressing(threadID, false);
                SKSE::log::info("OStimEventListener: thread {} exited undressing into scene '{}' — cleared undressing state",
                    threadID, sceneID);
            }
        }

        if (!fromEndFlush) {
            ScheduledEvalService::GetSingleton().OnSceneChanged(threadID);
        }

        if (!position.empty())
            SKSE::log::info("OStimEventListener: thread {} position = '{}'", threadID, position);

        const std::string baseDesc = GetSceneDescriptionWithoutPace(static_cast<uint32_t>(threadID), sceneID);
        const std::string paceTier = ComputeScenePaceTier(static_cast<uint32_t>(threadID));
        auto transition = ThreadDataStore::GetSingleton().RecordSceneTransition(threadID, sceneID, baseDesc, paceTier);
        if (!fromEndFlush) {
            SkyrimNetIntegration::CaptureThreadPhysicalTraits(threadID);
        }

        const bool postSpecialSkip = (_skipNextSceneTrigger.erase(threadID) > 0);
        if (fromEndFlush) {
            return;
        }

        if (!transition.sceneChanged && transition.consumedContextNote.empty()) {
            SKSE::log::info("OStimEventListener: thread {} settled on unchanged scene '{}', skipping reaction",
                            threadID, sceneID);
            return;
        }

        bool skipTrigger = Config::GetSingleton().IsMuted() ||
                           postSpecialSkip ||
                           !ThreadDataStore::GetSingleton().GetSexual(threadID).value_or(false);
        if (postSpecialSkip) {
            SKSE::log::info("OStimEventListener: thread {} scene change skipTrigger=true (post-climax/virginity transition)", threadID);
        }
        if (!skipTrigger && Config::GetSingleton().CommentsPrioritizeNearestThread()) {
            int priorityThread = SelectPriorityThread(ThreadRegistry::GetSingleton().GetActiveThreadActors());
            if (priorityThread != -1 && priorityThread != threadID) {
                SKSE::log::info("OStimEventListener: thread {} scene change skipTrigger=true (priority thread is {})",
                                threadID, priorityThread);
                skipTrigger = true;
            }
        }

        if (skipTrigger) {
            return;
        }

        const int cooldownSec = Config::GetSingleton().CommentCooldownSeconds();
        if (!ThreadDataStore::GetSingleton().TryConsumeCommentCooldown(threadID, cooldownSec)) {
            SKSE::log::info("OStimEventListener: thread {} scene change comment on cooldown ({}s), recorded in timeline only",
                            threadID, cooldownSec);
            return;
        }

        SkyrimNetIntegration::TriggerSceneTransitionReaction(threadID, transition, "scene_change");
    }

    // Fired when the animation speed of a thread changes.
    // Posts to the debounce queue — only the last speed in a burst is fired.
    void OnSpeedChanged(int threadID, int speed) {
        if (_suppressNextSpeedChange.erase(threadID) > 0) {
            SKSE::log::info("OStimEventListener: suppressing initial speed change for thread {}", threadID);
            return;
        }
        SKSE::log::info("OStimEventListener: thread {} speed change posted (speed={})", threadID, speed);
        _dq.PostSpeedChange(threadID, static_cast<int32_t>(speed));
    }

    // Called by DebounceQueue (via AddTask) when the speed-change debounce resolves.
    void OnSpeedChangeFired(int threadID, int32_t speed, bool fromEndFlush = false) {
        if (speed == 0) {
            SKSE::log::info("OStimEventListener: thread {} speed change ignored (speed=0)", threadID);
            return;
        }
        int32_t oldSpeed = ThreadDataStore::GetSingleton().ExchangeCurrentSpeed(threadID, speed);
        if (speed == oldSpeed) {
            SKSE::log::info("OStimEventListener: thread {} speed change ignored (unchanged={})", threadID, speed);
            return;
        }
        SKSE::log::info("OStimEventListener: thread {} speed change fired {} -> {} (fromEndFlush={})",
                        threadID, oldSpeed, speed, fromEndFlush);

        const std::string direction = (oldSpeed < 0 || speed > oldSpeed) ? "increased" : "decreased";
        const std::string paceTier  = ComputeScenePaceTier(static_cast<uint32_t>(threadID));
        ThreadDataStore::GetSingleton().AnnotateCurrentScenePace(threadID, paceTier, direction);

        if (fromEndFlush || !Config::GetSingleton().EnablePaceChangeComments()) {
            return;
        }

        bool skipTrigger = Config::GetSingleton().IsMuted() ||
                           !ThreadDataStore::GetSingleton().GetSexual(threadID).value_or(false);
        if (!skipTrigger && Config::GetSingleton().CommentsPrioritizeNearestThread()) {
            int priorityThread = SelectPriorityThread(ThreadRegistry::GetSingleton().GetActiveThreadActors());
            if (priorityThread != -1 && priorityThread != threadID) {
                SKSE::log::info("OStimEventListener: thread {} speed change skipTrigger=true (priority thread is {})",
                                threadID, priorityThread);
                skipTrigger = true;
            }
        }
        if (skipTrigger) {
            return;
        }

        const int cooldownSec = Config::GetSingleton().CommentCooldownSeconds();
        if (!ThreadDataStore::GetSingleton().TryConsumeCommentCooldown(threadID, cooldownSec)) {
            SKSE::log::info("OStimEventListener: thread {} pace change comment on cooldown ({}s)", threadID, cooldownSec);
            return;
        }

        SkyrimNetIntegration::TriggerPaceChangeReaction(threadID, direction, paceTier);
    }

    // Fired when an actor climaxes. Registers the event with the climax debouncer;
    // the batch handler fires after 2s of silence on this thread.
    //   numArg = threadID  |  strArg = sceneID  |  sender = orgasming actor
    void OnClimax(int threadID, const char* sceneID, RE::Actor* actor) {
        SKSE::log::info("OStimEventListener: actor climax registered on thread {} scene {}", threadID, sceneID ? sceneID : "");
        _dq.PostClimaxEvent(threadID, actor ? actor->GetFormID() : 0, sceneID ? sceneID : "");
        RefreshOCumCacheForThread(threadID);

        bool isTransition = false;
        if (g_ostimThreadInterface && g_ostimThreadInterface->IsThreadValid(threadID)) {
            isTransition = g_ostimThreadInterface->IsTransition(threadID);
        }

        if (isTransition) {
            // Suppress the scene change comment that immediately follows a climax on a transition.
            _skipNextSceneTrigger.insert(threadID);
            SKSE::log::info("OStimEventListener: thread {} climax on transition — marking skipTrigger for next scene change", threadID);
        } else {
            SKSE::log::info("OStimEventListener: thread {} climax on main scene — NOT marking skipTrigger", threadID);
        }

        AfterglowService::GetSingleton().OnClimax(threadID, sceneID, actor);
    }

    // Called by DebounceQueue (via AddTask) and by OnThreadEnd flush when the climax debounce resolves.
    // Records climax in timeline and triggers non-persistent climax reaction + 2-min short-lived context event.
    void OnClimaxBatch(int threadID, const DebounceQueue::ClimaxBatchData& data, bool suppressReaction = false) {
        SKSE::log::info("OStimEventListener: thread {} climax batch fired ({} climax, {} cum applied, {} squirts, suppressReaction={})",
                        threadID, data.climaxEvents.size(), data.cumApplied.size(), data.squirts.size(), suppressReaction);

        ClimaxActorSnapshot snapshot;
        if (g_ostimThreadInterface) {
            snapshot.count = g_ostimThreadInterface->GetActors(
                static_cast<uint32_t>(threadID), snapshot.buffer, ClimaxActorSnapshot::kMaxActors);
        }
        auto actorResults    = BuildClimaxActorData(data, snapshot);
        std::string humanMsg = FormatClimaxMessage(threadID, actorResults, snapshot);

        auto& store = ThreadDataStore::GetSingleton();
        store.AppendTimelineEvent(threadID, TimelineEntryKind::Climax, humanMsg);
        store.BumpTransitionGeneration(threadID);

        if (suppressReaction || Config::GetSingleton().IsMuted() || humanMsg.empty()) {
            return;
        }

        RE::Actor* speaker = SelectClimaxSpeakerActor(threadID, data);
        if (!speaker) return;

        SkyrimNetIntegration::DispatchTransientReaction(
            threadID,
            speaker,
            nullptr,
            "climax",
            humanMsg,
            /*interrupt=*/true,
            "tton_climax_" + std::to_string(threadID),
            humanMsg,
            120000);
    }

    // Detects whether an ending OStim thread was forcibly interrupted by combat or arrest
    // rather than stopping naturally. Returns "arrest", "combat", or "".
    std::string DetectThreadInterruptionReason(int threadID) const {
        auto& store = ThreadDataStore::GetSingleton();
        const auto& actorPtrs = store.GetActorPtrs(threadID);

        std::unordered_set<RE::FormID> participantIDs;
        for (RE::Actor* a : actorPtrs) {
            if (a) participantIDs.insert(a->GetFormID());
        }

        // Arrest checks take priority so violent/resisted bounty arrests classify as "arrest".
        for (RE::Actor* a : actorPtrs) {
            if (!a) continue;
            if (auto* proc = a->GetActorRuntimeData().currentProcess; proc && proc->IsArrested()) {
                return "arrest";
            }
        }

        if (store.IsPlayerThread(threadID) &&
            ThreadDataStore::GetTotalPlayerCrimeGold() > store.GetPlayerCrimeGoldAtStart(threadID) + 0.5f) {
            return "arrest";
        }

        std::vector<RE::Actor*> activeHostiles;
        if (auto* pl = RE::ProcessLists::GetSingleton()) {
            for (auto& handle : pl->highActorHandles) {
                if (!handle) continue;
                auto otherPtr = handle.get();
                RE::Actor* other = otherPtr.get();
                if (!other || participantIDs.contains(other->GetFormID()) || other->IsDead()) continue;

                if (other->IsGuard()) {
                    if (auto* proc = other->GetActorRuntimeData().currentProcess; proc && proc->arrestTarget != 0) {
                        RE::TESObjectREFRPtr targetRef;
                        if (RE::TESObjectREFR::LookupByHandle(proc->arrestTarget, targetRef) && targetRef &&
                            participantIDs.contains(targetRef->GetFormID())) {
                            return "arrest";
                        }
                    }
                }
                if (other->IsInCombat()) {
                    activeHostiles.push_back(other);
                }
            }
        }

        for (RE::Actor* a : actorPtrs) {
            if (!a) continue;
            const auto* actorState = a->AsActorState();
            if (a->IsInCombat() || a->IsDead() || (actorState && actorState->IsBleedingOut())) {
                return "combat";
            }
        }

        for (RE::Actor* hostile : activeHostiles) {
            for (RE::Actor* participant : actorPtrs) {
                if (participant && hostile->IsCombatTarget(participant)) {
                    return "combat";
                }
            }
        }

        return "";
    }

    // Fired when any OStim thread ends (after continuation check).
    // Snapshots the timeline, fires immediate interrupted cue if busted/attacked, and condenses sex_stop.
    void OnThreadEnd(int threadID, const std::string& interruptReason = "") {
        SKSE::log::info("OStimEventListener: thread {} ended (interruptReason='{}')", threadID, interruptReason);
        PulloutService::GetSingleton().OnThreadEnd(threadID);
        AfterglowService::GetSingleton().OnThreadEnd(threadID);
        OVirginityService::GetSingleton().OnThreadEnd(threadID);
        _suppressNextSceneChange.erase(threadID);  // clean up if thread ended before first scene change
        _suppressNextSpeedChange.erase(threadID);  // clean up if thread ended before first speed change
        _skipNextSceneTrigger.erase(threadID);     // clean up if thread ended before the marked scene change

        const bool isInterrupted = !interruptReason.empty();
        bool flushedClimaxSpoke  = false;
        if (isInterrupted) {
            _dq.CancelSceneChange(threadID);
            _dq.FlushClimax(threadID, /*suppressReaction=*/true);
            _dq.CancelSpeedChange(threadID);
        } else {
            _dq.FlushSceneChange(threadID);
            flushedClimaxSpoke = _dq.FlushClimax(threadID, /*suppressReaction=*/false) &&
                                 !Config::GetSingleton().IsMuted();
            _dq.FlushSpeedChange(threadID);
        }

        for (auto [specID, targetID] : ThreadRegistry::GetSingleton().TakeSpectators(threadID))
            DebounceQueue::FireRemoveSpectatorEvent(specID, targetID, threadID);

        RE::Actor* speaker = SelectSpeakerActor(threadID, Config::GetSingleton().CommentGenderPriority());
        bool skipStopTrigger = Config::GetSingleton().IsMuted() || flushedClimaxSpoke;

        if (isInterrupted) {
            skipStopTrigger = true;
            if (!Config::GetSingleton().IsMuted() && speaker) {
                std::string interruptCue = (interruptReason == "arrest")
                    ? "The intimate encounter was just abruptly busted by law enforcement / crime intervention! Participants hastily broke apart."
                    : "The intimate encounter was just violently interrupted mid-act by sudden combat and danger! Participants broke apart immediately to face the threat.";
                SkyrimNetIntegration::DispatchTransientReaction(
                    threadID, speaker, nullptr, "interrupted", interruptCue, /*interrupt=*/true);
            }
        }

        EncounterStopSnapshot snapshot = ThreadDataStore::GetSingleton().SnapshotForStop(
            threadID, speaker, skipStopTrigger, interruptReason);
        SkyrimNetIntegration::SummarizeEncounterAndFireStop(std::move(snapshot));
    }
};

}  // namespace OStimNet
