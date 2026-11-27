#include "PCH.h"

#include "AfterglowService.h"
#include "Config.h"
#include "OStimEventListener.h"
#include "RagSceneSearchService.h"
#include "SceneDescriptionUtils.h"
#include "ScheduledEvalService.h"
#include "SkyrimNetDecisions.h"
#include "SkyrimNetIntegration.h"
#include "SpeakerSelector.h"
#include "api/OStimNavigator_PublicAPI.h"
#include "api/OstimNG-API-Thread.h"
#include "ui/ModalManager.h"
#include "ui/ModalTypes.h"
#include "ui/SessionEpoch.h"
#include "ui/UIManager.h"

#include <algorithm>
#include <cctype>
#include <nlohmann/json.hpp>

namespace OStimNet {

namespace {

// OStim.esp global FormIDs (read-only mirror of OStim's MCMTable.h / ThreadActorClimax.cpp)
constexpr RE::FormID kOStimGlobalEndOnMaleOrgasm       = 0xDF9;
constexpr RE::FormID kOStimGlobalEndOnFemaleOrgasm     = 0xDFA;
constexpr RE::FormID kOStimGlobalEndOnAllOrgasm        = 0xDFB;
constexpr RE::FormID kOStimGlobalSlowMotionOnOrgasm    = 0xDFC;
constexpr RE::FormID kOStimGlobalUseSoSSex             = 0xE04;
constexpr RE::FormID kOStimGlobalFutaUseMaleClimax     = 0xE17;
constexpr RE::FormID kOStimGlobalUseFades              = 0xE19;
constexpr RE::FormID kOStimGlobalEndOnPlayerOrgasm     = 0xE30;
constexpr RE::FormID kOStimGlobalEndNPCSceneOnOrgasm   = 0xE31;

std::string TruncatePreview(const std::string& text, size_t maxChars) {
    if (text.size() <= maxChars) return text;
    size_t cut = text.rfind(' ', maxChars);
    if (cut == std::string::npos || cut < maxChars / 2) cut = maxChars;
    return text.substr(0, cut) + "...";
}

}  // namespace

std::string AfterglowService::ToLowerCopy(std::string_view sv) {
    std::string out(sv);
    std::transform(out.begin(), out.end(), out.begin(),
                   [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return out;
}

bool AfterglowService::ReadOStimGlobalBool(RE::FormID localFormID, bool defaultVal) {
    if (auto* dataHandler = RE::TESDataHandler::GetSingleton()) {
        if (auto* global = dataHandler->LookupForm<RE::TESGlobal>(localFormID, "OStim.esp")) {
            return global->value != 0.0f;
        }
    }
    return defaultVal;
}

bool AfterglowService::WillOStimEndThreadOnClimax(uint32_t threadID, RE::Actor* climaxActor) {
    if (!g_ostimThreadInterface || !g_ostimThreadInterface->IsThreadValid(threadID)) {
        return false;
    }

    constexpr uint32_t kMaxActors = 16;
    OstimNG_API::Thread::ActorData buf[kMaxActors]{};
    const uint32_t count = g_ostimThreadInterface->GetActors(threadID, buf, kMaxActors);
    if (count == 0) return false;

    auto* player = RE::PlayerCharacter::GetSingleton();
    const uint32_t playerFID = player ? player->GetFormID() : 0;
    const uint32_t climaxFID = climaxActor ? climaxActor->GetFormID() : 0;

    bool isPlayerThread = false;
    int climaxIdx = -1;
    for (uint32_t i = 0; i < count; ++i) {
        if (playerFID != 0 && buf[i].formID == playerFID) {
            isPlayerThread = true;
        }
        if (climaxFID != 0 && buf[i].formID == climaxFID) {
            climaxIdx = static_cast<int>(i);
        }
    }

    // Mirrors ThreadActorClimax.cpp:132
    if (!isPlayerThread && ReadOStimGlobalBool(kOStimGlobalEndNPCSceneOnOrgasm, true)) {
        return true;
    }

    // Mirrors ThreadActorClimax.cpp:113-131
    if (ReadOStimGlobalBool(kOStimGlobalEndOnAllOrgasm, false)) {
        bool allClimaxed = true;
        for (uint32_t i = 0; i < count; ++i) {
            if (buf[i].timesClimaxed == 0 && buf[i].formID != climaxFID) {
                allClimaxed = false;
                break;
            }
        }
        if (allClimaxed) return true;
    } else if (climaxIdx >= 0) {
        const auto& a = buf[climaxIdx];
        const bool isPlayer = (playerFID != 0 && a.formID == playerFID);
        if (isPlayer && ReadOStimGlobalBool(kOStimGlobalEndOnPlayerOrgasm, false)) {
            return true;
        }
        const bool futaMale = ReadOStimGlobalBool(kOStimGlobalUseSoSSex, true) &&
                              ReadOStimGlobalBool(kOStimGlobalFutaUseMaleClimax, true);
        const bool treatsAsMale = !a.isFemale || (a.hasSchlong && futaMale);
        if (treatsAsMale
                ? ReadOStimGlobalBool(kOStimGlobalEndOnMaleOrgasm, true)
                : ReadOStimGlobalBool(kOStimGlobalEndOnFemaleOrgasm, false)) {
            return true;
        }
    }

    return false;
}

bool AfterglowService::IsIntentAllowed(Intent intent) {
    const auto& cfg = Config::GetSingleton();
    switch (intent) {
        case Intent::Romantic:      return cfg.AfterglowAllowRomantic();
        case Intent::Lustful:       return cfg.AfterglowAllowLustful();
        case Intent::Transactional: return cfg.AfterglowAllowTransactional();
        case Intent::Dom:           return cfg.AfterglowAllowDom();
        case Intent::Aggressive:    return cfg.AfterglowAllowAggressive();
        case Intent::Platonic:
        case Intent::Unset:
        default:                    return true;
    }
}

bool AfterglowService::IsSexualScene(const char* sceneID) {
    if (!sceneID || sceneID[0] == '\0') return false;
    if (ONavGetScenePhaseRank && ONavGetScenePhaseRank(sceneID) >= 1) {
        return true;
    }
    if (ONavGetSceneActions) {
        const char* raw = ONavGetSceneActions(sceneID);
        if (raw && raw[0] != '\0') {
            auto arr = nlohmann::json::parse(raw, nullptr, /*allow_exceptions=*/false);
            if (!arr.is_discarded() && arr.is_array()) {
                static const std::unordered_set<std::string> kSexualActs = {
                    "vaginalsex", "sex", "analsex", "tribbing", "fisting",
                    "blowjob", "deepthroating", "cunnilingus", "rimjob", "anallicking",
                    "handjob", "footjob", "boobjob", "buttjob", "thighjob",
                    "vaginalfingering", "analfingering", "rubbingclitoris",
                    "suckingnipple", "lickingnipple", "gropingbreast", "gropingbutt",
                    "malemasturbation", "femalemasturbation", "spanking"
                };
                for (const auto& item : arr) {
                    if (item.is_string() && kSexualActs.count(ToLowerCopy(item.get<std::string>())) > 0) {
                        return true;
                    }
                }
            }
        }
    }
    return false;
}

bool AfterglowService::IsInAfterglow(int threadID) const {
    std::lock_guard<std::mutex> lock(m_mutex);
    auto it = m_states.find(threadID);
    return it != m_states.end() && it->second.inAfterglow;
}

void AfterglowService::OnClimax(int threadID, const char* sceneID, RE::Actor* actor) {
    const auto& cfg = Config::GetSingleton();
    if (!cfg.AfterglowEnabled()) return;
    if (!g_ostimThreadInterface || !g_ostimThreadInterface->IsThreadValid(static_cast<uint32_t>(threadID))) return;

    auto& store = ThreadDataStore::GetSingleton();
    if (!store.GetSexual(threadID).value_or(false)) return;

    const uint32_t uid = static_cast<uint32_t>(threadID);

    // Always respect OStim's native end-on-orgasm settings first: if OStim is scheduled to
    // end this thread on this climax, mark ostimEndingThread and cancel any pending afterglow.
    if (WillOStimEndThreadOnClimax(uid, actor)) {
        std::lock_guard<std::mutex> lock(m_mutex);
        auto& st = m_states[threadID];
        st.ostimEndingThread = true;
        st.pending           = false;
        st.searchInFlight    = false;
        ++st.searchGeneration;
        SKSE::log::info("AfterglowService: thread {} will end natively via OStim end-on-orgasm settings — skipping afterglow",
                        threadID);
        return;
    }

    // Gather live actor info for trigger rule evaluation.
    constexpr uint32_t kMaxActors = 16;
    OstimNG_API::Thread::ActorData buf[kMaxActors]{};
    const uint32_t count = g_ostimThreadInterface->GetActors(uid, buf, kMaxActors);
    if (count < 2) return;

    auto* player = RE::PlayerCharacter::GetSingleton();
    const uint32_t playerFID = player ? player->GetFormID() : 0;
    const RE::FormID climaxFID = actor ? actor->GetFormID() : 0;

    bool isPlayerThread = false;
    int climaxIdx = -1;
    for (uint32_t i = 0; i < count; ++i) {
        if (playerFID != 0 && buf[i].formID == playerFID) isPlayerThread = true;
        if (climaxFID != 0 && buf[i].formID == climaxFID) climaxIdx = static_cast<int>(i);
    }

    const bool isTransition = g_ostimThreadInterface->IsTransition(uid);
    const auto now = std::chrono::steady_clock::now();
    const int delaySec = cfg.AfterglowDelaySeconds();
    const bool slowMoFloor = isPlayerThread && ReadOStimGlobalBool(kOStimGlobalSlowMotionOnOrgasm, true);

    bool needStartSearch = false;
    uint64_t searchGen = 0;
    std::string sourceSceneId;

    {
        std::lock_guard<std::mutex> lock(m_mutex);
        auto& st = m_states[threadID];

        if (climaxFID != 0) {
            st.climaxedActorsThisRound.insert(climaxFID);
        }

        if (st.ostimEndingThread || st.suppressedForThread || st.inAfterglow || st.modalOpen) {
            SKSE::log::debug(
                "AfterglowService: thread {} climax skipped (ostimEnding={}, suppressed={}, inAfterglow={}, modalOpen={})",
                threadID, st.ostimEndingThread, st.suppressedForThread, st.inAfterglow, st.modalOpen);
            return;
        }

        const Intent intent = store.GetIntent(threadID);
        if (!IsIntentAllowed(intent)) {
            SKSE::log::info("AfterglowService: thread {} intent '{}' disallowed by afterglow settings — skipping",
                            threadID, IntentToString(intent));
            return;
        }

        // Mirror OStim's exact combination rule:
        // If onAllClimax is enabled, wait until every participant in the thread has climaxed
        // at least once this round; otherwise check player / male / female checkboxes.
        bool triggerMatched = false;
        if (cfg.AfterglowOnAllClimax()) {
            triggerMatched = true;
            for (uint32_t i = 0; i < count; ++i) {
                if (!st.climaxedActorsThisRound.count(buf[i].formID)) {
                    triggerMatched = false;
                    break;
                }
            }
        } else if (climaxIdx >= 0) {
            const auto& a = buf[climaxIdx];
            const bool isPlayer = (playerFID != 0 && a.formID == playerFID);
            if (isPlayer && cfg.AfterglowOnPlayerClimax()) {
                triggerMatched = true;
            }
            const bool futaMale = ReadOStimGlobalBool(kOStimGlobalUseSoSSex, true) &&
                                  ReadOStimGlobalBool(kOStimGlobalFutaUseMaleClimax, true);
            const bool treatsAsMale = !a.isFemale || (a.hasSchlong && futaMale);
            if (treatsAsMale ? cfg.AfterglowOnMaleClimax() : cfg.AfterglowOnFemaleClimax()) {
                triggerMatched = true;
            }
        }

        if (!triggerMatched) {
            SKSE::log::debug("AfterglowService: thread {} climax did not meet afterglow trigger condition yet ({}/{} climaxed)",
                             threadID, st.climaxedActorsThisRound.size(), count);
            return;
        }

        // Prefer the pre-transition main scene as the posture/furniture anchor when climaxing on a transition.
        if (isTransition) {
            sourceSceneId = store.GetLastSceneID(threadID);
        }
        if (sourceSceneId.empty() && sceneID && sceneID[0] != '\0') {
            sourceSceneId = sceneID;
        }
        if (sourceSceneId.empty()) {
            sourceSceneId = store.GetLastSceneID(threadID);
        }

        st.climaxTriggeredAt = now;
        st.readyAt           = now + std::chrono::seconds(delaySec);
        st.minSlowMoReadyAt  = slowMoFloor ? (now + std::chrono::milliseconds(2600)) : now;
        if (isTransition) {
            st.waitingForTransitionExit = true;
        }

        if (!st.pending) {
            st.pending               = true;
            st.bounceBackIntercepted = false;
            st.sourceSceneId         = sourceSceneId;
            st.prefetchedSceneId.clear();
            st.prefetchedSceneDesc.clear();
            st.searchDone            = false;
            st.searchInFlight        = true;
            searchGen                = ++st.searchGeneration;
            needStartSearch          = true;
        } else {
            // Second actor climaxed right after the first while already pending:
            // extend readyAt so we don't interrupt their climax, reusing the in-flight prefetch.
            SKSE::log::info("AfterglowService: thread {} additional climax extended afterglow timer (delay={}s, isTransition={})",
                            threadID, delaySec, isTransition);
        }
    }

    if (needStartSearch) {
        SKSE::log::info(
            "AfterglowService: thread {} climax triggered afterglow prefetch (source='{}', isTransition={}, delay={}s)",
            threadID, sourceSceneId, isTransition, delaySec);

        RagSceneSearchService::GetSingleton().SearchAfterglowSceneAsync(
            threadID,
            sourceSceneId,
            [this, threadID, searchGen](std::string selectedSceneId) {
                OnPrefetchComplete(threadID, searchGen, std::move(selectedSceneId));
            });
    }
}

void AfterglowService::OnPrefetchComplete(int threadID, uint64_t generation, std::string sceneId) {
    bool readyNow = false;
    const auto now = std::chrono::steady_clock::now();

    std::string previewDesc;
    if (!sceneId.empty() && g_ostimThreadInterface &&
        g_ostimThreadInterface->IsThreadValid(static_cast<uint32_t>(threadID))) {
        previewDesc = GetSceneDescriptionWithoutPace(static_cast<uint32_t>(threadID), sceneId);
    }

    {
        std::lock_guard<std::mutex> lock(m_mutex);
        auto it = m_states.find(threadID);
        if (it == m_states.end() || it->second.searchGeneration != generation) {
            return;
        }
        auto& st = it->second;
        st.searchInFlight = false;
        st.searchDone     = true;

        if (!st.pending || st.ostimEndingThread || st.suppressedForThread || st.inAfterglow) {
            st.pending = false;
            return;
        }

        if (sceneId.empty()) {
            SKSE::log::warn("AfterglowService: no compatible afterglow scene found for thread {} — skipping", threadID);
            st.pending = false;
            return;
        }

        st.prefetchedSceneId   = std::move(sceneId);
        st.prefetchedSceneDesc = std::move(previewDesc);

        const auto effectiveReadyAt = st.bounceBackIntercepted
            ? st.minSlowMoReadyAt
            : (std::max)(st.readyAt, st.minSlowMoReadyAt);

        if (!st.waitingForTransitionExit && !st.modalOpen && now >= effectiveReadyAt) {
            readyNow = true;
        }
    }

    if (readyNow) {
        TryProceedToConfirmOrTransition(threadID);
    }
}

bool AfterglowService::OnSceneChangeImmediate(int threadID, const char* sceneID) {
    if (!sceneID || sceneID[0] == '\0') return false;

    const bool isTransit =
        (ONavIsTransit && ONavIsTransit(sceneID)) ||
        (g_ostimThreadInterface && g_ostimThreadInterface->IsThreadValid(static_cast<uint32_t>(threadID)) &&
         g_ostimThreadInterface->IsTransition(static_cast<uint32_t>(threadID)));

    bool fireAfterglowCommentNow = false;
    std::string commentSceneId;
    std::string commentFallbackDesc;
    bool proceedNow = false;
    bool exitedToRound2 = false;
    bool suppressBounceBack = false;

    const std::string incomingLower = ToLowerCopy(sceneID);
    const auto now = std::chrono::steady_clock::now();

    {
        std::lock_guard<std::mutex> lock(m_mutex);
        auto it = m_states.find(threadID);
        if (it == m_states.end()) return false;
        auto& st = it->second;

        // 1. Pending afterglow + climax transition handling & bounce-back interception.
        if (st.pending && !st.ostimEndingThread && !st.suppressedForThread && !st.inAfterglow) {
            if (isTransit) {
                if (ONavSceneHasActorWithTag && ONavSceneHasActorWithTag(sceneID, "climaxing")) {
                    st.waitingForTransitionExit = true;
                    SKSE::log::info("AfterglowService: thread {} entered climax transition '{}' — will intercept exit",
                                    threadID, sceneID);
                }
            } else if (st.waitingForTransitionExit) {
                st.waitingForTransitionExit = false;
                st.bounceBackIntercepted    = true;
                suppressBounceBack          = true;

                SKSE::log::info(
                    "AfterglowService: thread {} intercepted climax auto-transition exit to '{}' (searchDone={}, prefetched='{}')",
                    threadID, sceneID, st.searchDone, st.prefetchedSceneId);

                if (st.searchDone && !st.prefetchedSceneId.empty() && !st.modalOpen && now >= st.minSlowMoReadyAt) {
                    proceedNow = true;
                }
            }
        }

        // 2. Active afterglow handling: own warp landing vs Round 2 exit back to sexual scene.
        if (st.inAfterglow) {
            if (st.awaitingAfterglowWarpScene && incomingLower == ToLowerCopy(st.afterglowSceneId)) {
                st.awaitingAfterglowWarpScene = false;
                if (!st.afterglowCommentFired) {
                    st.afterglowCommentFired = true;
                    fireAfterglowCommentNow  = true;
                    commentSceneId           = st.afterglowSceneId;
                    commentFallbackDesc      = st.afterglowSceneDesc;
                }
            } else if (!isTransit && incomingLower != ToLowerCopy(st.afterglowSceneId) && IsSexualScene(sceneID)) {
                // Round 2: thread moved back into a sexual animation (e.g. ChangeSexScene or manual navigation).
                st.inAfterglow                = false;
                st.awaitingAfterglowWarpScene = false;
                st.afterglowCommentFired      = false;
                st.hasNpcEndTimer             = false;
                st.afterglowSceneId.clear();
                st.afterglowSceneDesc.clear();
                st.climaxedActorsThisRound.clear();
                st.pending                    = false;
                st.waitingForTransitionExit   = false;
                st.bounceBackIntercepted      = false;
                exitedToRound2                = true;
            }
        }
    }

    if (exitedToRound2) {
        if (auto* listener = OStimEventListener::GetInstance()) {
            listener->ClearSkipNextSceneTrigger(threadID);
        }
        ScheduledEvalService::GetSingleton().ResumeThread(threadID);
        SKSE::log::info("AfterglowService: thread {} exited afterglow into sexual scene '{}' — Round 2 active",
                        threadID, sceneID);
    }

    if (fireAfterglowCommentNow) {
        FireAfterglowComment(threadID, commentSceneId, commentFallbackDesc);
    }

    if (proceedNow) {
        TryProceedToConfirmOrTransition(threadID);
    }

    return suppressBounceBack;
}

void AfterglowService::Tick(
    const std::vector<int>& activeThreads,
    bool isGamePaused,
    std::chrono::steady_clock::duration dt) {
    const auto now = std::chrono::steady_clock::now();

    std::vector<int> readyToProceed;
    std::vector<std::tuple<int, std::string, std::string>> fallbackComments;
    std::vector<int> npcThreadsToStop;

    {
        std::lock_guard<std::mutex> lock(m_mutex);
        if (isGamePaused) {
            for (auto& [tid, st] : m_states) {
                if (st.pending) {
                    st.readyAt          += dt;
                    st.minSlowMoReadyAt += dt;
                    st.climaxTriggeredAt += dt;
                }
                if (st.inAfterglow) {
                    st.afterglowEnteredAt += dt;
                    if (st.hasNpcEndTimer) {
                        st.npcEndAt += dt;
                    }
                }
            }
            return;
        }

        for (int tid : activeThreads) {
            auto it = m_states.find(tid);
            if (it == m_states.end()) continue;
            auto& st = it->second;

            if (st.pending && !st.ostimEndingThread && !st.suppressedForThread && !st.inAfterglow && !st.modalOpen) {
                // Safety escape: if waitingForTransitionExit somehow missed an exit event, check live flag
                // or release after 12s.
                if (st.waitingForTransitionExit) {
                    const bool stillTransit = g_ostimThreadInterface &&
                        g_ostimThreadInterface->IsThreadValid(static_cast<uint32_t>(tid)) &&
                        g_ostimThreadInterface->IsTransition(static_cast<uint32_t>(tid));
                    const auto sinceClimax = std::chrono::duration_cast<std::chrono::seconds>(now - st.climaxTriggeredAt).count();
                    if (!stillTransit || sinceClimax >= 12) {
                        st.waitingForTransitionExit = false;
                        st.bounceBackIntercepted    = true;
                    }
                }

                if (!st.waitingForTransitionExit && st.searchDone && !st.prefetchedSceneId.empty()) {
                    const auto effectiveReadyAt = st.bounceBackIntercepted
                        ? st.minSlowMoReadyAt
                        : (std::max)(st.readyAt, st.minSlowMoReadyAt);
                    if (now >= effectiveReadyAt) {
                        readyToProceed.push_back(tid);
                    }
                }
            }

            if (st.inAfterglow) {
                if (!st.afterglowCommentFired &&
                    std::chrono::duration_cast<std::chrono::milliseconds>(now - st.afterglowEnteredAt).count() >= 2000) {
                    st.awaitingAfterglowWarpScene = false;
                    st.afterglowCommentFired      = true;
                    fallbackComments.emplace_back(tid, st.afterglowSceneId, st.afterglowSceneDesc);
                }

                if (st.hasNpcEndTimer && now >= st.npcEndAt) {
                    st.hasNpcEndTimer = false;
                    npcThreadsToStop.push_back(tid);
                }
            }
        }
    }

    if (readyToProceed.empty() && fallbackComments.empty() && npcThreadsToStop.empty()) {
        return;
    }

    const UI::SessionEpoch epoch = UI::GetSessionEpoch();
    UI::AddEpochTask(
        epoch,
        [this,
         readyToProceed = std::move(readyToProceed),
         fallbackComments = std::move(fallbackComments),
         npcThreadsToStop = std::move(npcThreadsToStop)]() {
            for (int tid : readyToProceed) {
                TryProceedToConfirmOrTransition(tid);
            }
            for (const auto& [tid, sid, desc] : fallbackComments) {
                FireAfterglowComment(tid, sid, desc);
            }
            for (int tid : npcThreadsToStop) {
                StopNpcAfterglowThread(tid);
            }
        });
}

void AfterglowService::TryProceedToConfirmOrTransition(int threadID) {
    if (!g_ostimThreadInterface || !g_ostimThreadInterface->IsThreadValid(static_cast<uint32_t>(threadID))) {
        OnThreadEnd(threadID);
        return;
    }

    auto& store = ThreadDataStore::GetSingleton();
    if (!store.IsActive(threadID) || !store.GetSexual(threadID).value_or(false)) {
        return;
    }

    std::string targetSceneId;
    std::string targetSceneDesc;
    bool shouldConfirm = false;

    {
        std::lock_guard<std::mutex> lock(m_mutex);
        auto it = m_states.find(threadID);
        if (it == m_states.end()) return;
        auto& st = it->second;

        if (!st.pending || st.ostimEndingThread || st.suppressedForThread ||
            st.inAfterglow || st.modalOpen || !st.searchDone || st.prefetchedSceneId.empty()) {
            return;
        }

        targetSceneId   = st.prefetchedSceneId;
        targetSceneDesc = st.prefetchedSceneDesc;
        st.pending      = false;

        const bool isPlayerThread = store.IsPlayerThread(threadID);
        shouldConfirm = isPlayerThread &&
                        Config::GetSingleton().AfterglowConfirmPlayerThread() &&
                        UI::UIManager::GetSingleton().IsInitialized();
        if (shouldConfirm) {
            st.modalOpen = true;
        }
    }

    if (shouldConfirm) {
        ShowConfirmationModal(threadID, targetSceneId, targetSceneDesc);
    } else {
        ExecuteAfterglowTransition(threadID, targetSceneId, targetSceneDesc);
    }
}

void AfterglowService::ShowConfirmationModal(
    int threadID,
    const std::string& targetSceneId,
    const std::string& targetSceneDesc) {
    const UI::SessionEpoch expectedEpoch = UI::GetSessionEpoch();
    auto& store = ThreadDataStore::GetSingleton();

    UI::ModalRequest req;
    req.modalType          = "generic";
    req.title              = "Post-Climax Afterglow";
    req.subtitle           = ThreadDataStore::FormatActorNames(store.GetActorPtrs(threadID));
    req.tone               = UI::ModalTone::Default;
    req.size               = UI::ModalSize::Md;
    req.associatedThreadId = threadID;

    std::string msg = "Transition into a post-climax afterglow scene?";
    if (!targetSceneDesc.empty()) {
        msg += "\n" + TruncatePreview(targetSceneDesc, 200);
    }
    req.message = std::move(msg);

    req.controls.push_back(UI::ModalControl::MakeCheckbox(
        "dont_ask_thread",
        "Don't ask again in this thread",
        false));

    req.buttons.push_back(UI::ModalButton::Make("accept", "Transition", UI::ModalButtonVariant::Primary));
    req.buttons.push_back(UI::ModalButton::Make("decline", "Stay Here", UI::ModalButtonVariant::Secondary));

    SKSE::log::info("AfterglowService: showing confirmation modal for thread {} (target='{}')",
                    threadID, targetSceneId);

    UI::ModalManager::GetSingleton().ShowModal(
        std::move(req),
        [this, expectedEpoch, threadID, targetSceneId, targetSceneDesc](const UI::ModalResponse& resp) {
            if (!UI::IsSessionEpochCurrent(expectedEpoch)) return;

            bool accepted = false;
            bool suppressThread = false;
            {
                std::lock_guard<std::mutex> lock(m_mutex);
                auto it = m_states.find(threadID);
                if (it == m_states.end()) return;
                auto& st = it->second;
                st.modalOpen = false;

                if (resp.aborted) {
                    SKSE::log::info("AfterglowService: modal aborted for thread {}", threadID);
                    return;
                }

                suppressThread = resp.GetBool("dont_ask_thread", false);
                if (suppressThread) {
                    st.suppressedForThread = true;
                }

                accepted = (resp.buttonId == "accept" || resp.buttonIndex == 0);
                if (!accepted) {
                    st.climaxedActorsThisRound.clear();
                }
            }

            if (accepted) {
                SKSE::log::info("AfterglowService: player accepted afterglow for thread {} (suppressFuture={})",
                                threadID, suppressThread);
                ExecuteAfterglowTransition(threadID, targetSceneId, targetSceneDesc);
            } else {
                SKSE::log::info("AfterglowService: player declined afterglow for thread {} (suppressThread={})",
                                threadID, suppressThread);
            }
        });
}

void AfterglowService::ExecuteAfterglowTransition(
    int threadID,
    const std::string& targetSceneId,
    const std::string& targetSceneDesc) {
    if (targetSceneId.empty() || !g_ostimThreadInterface ||
        !g_ostimThreadInterface->IsThreadValid(static_cast<uint32_t>(threadID))) {
        return;
    }

    auto& store = ThreadDataStore::GetSingleton();
    const bool isPlayerThread = store.IsPlayerThread(threadID);
    const auto now = std::chrono::steady_clock::now();

    {
        std::lock_guard<std::mutex> lock(m_mutex);
        auto& st = m_states[threadID];
        if (st.ostimEndingThread) return;

        st.pending                    = false;
        st.waitingForTransitionExit   = false;
        st.bounceBackIntercepted      = false;
        st.inAfterglow                = true;
        st.awaitingAfterglowWarpScene = true;
        st.afterglowCommentFired      = false;
        st.afterglowSceneId           = targetSceneId;
        st.afterglowSceneDesc         = targetSceneDesc;
        st.afterglowEnteredAt         = now;
        st.climaxedActorsThisRound.clear();

        if (!isPlayerThread) {
            const int npcSecs = Config::GetSingleton().AfterglowNpcDurationSeconds();
            st.hasNpcEndTimer = true;
            st.npcEndAt       = now + std::chrono::seconds(npcSecs);
            SKSE::log::info("AfterglowService: NPC-only thread {} will auto-end after {}s of afterglow",
                            threadID, npcSecs);
        } else {
            st.hasNpcEndTimer = false;
        }
    }

    // Pause OStimNet scheduled scene advances and stop OStim AutoMode so nothing jumps back into sex.
    ScheduledEvalService::GetSingleton().PauseThread(threadID);
    if (auto* listener = OStimEventListener::GetInstance()) {
        const bool targetIsIdle = (ONavIsIdle && ONavIsIdle(targetSceneId.c_str()));
        if (targetIsIdle) {
            // Idle scenes are ignored by HandleSceneChange; clear any stale climax skip flag
            // so a future Round 2 sexual scene change still narrates normally.
            listener->ClearSkipNextSceneTrigger(threadID);
        } else {
            listener->MarkSkipNextSceneTrigger(threadID);
        }
    }

    const bool useFades = isPlayerThread && ReadOStimGlobalBool(kOStimGlobalUseFades, true);
    const bool wasAutoMode = g_ostimThreadInterface->IsAutoMode(static_cast<uint32_t>(threadID));

    SKSE::log::info(
        "AfterglowService: warping thread {} to afterglow scene '{}' (isPlayer={}, wasAutoMode={}, useFades={})",
        threadID, targetSceneId, isPlayerThread, wasAutoMode, useFades);

    if (auto* vm = RE::BSScript::Internal::VirtualMachine::GetSingleton()) {
        if (wasAutoMode) {
            RE::BSTSmartPointer<RE::BSScript::IStackCallbackFunctor> nullCb;
            int argTid = threadID;
            vm->DispatchStaticCall(
                "OThread", "StopAutoMode",
                RE::MakeFunctionArguments(std::move(argTid)), nullCb);
        }

        RE::BSTSmartPointer<RE::BSScript::IStackCallbackFunctor> nullCb;
        int argTid = threadID;
        RE::BSFixedString argScene(targetSceneId.c_str());
        bool argFades = useFades;
        vm->DispatchStaticCall(
            "OThread", "WarpTo",
            RE::MakeFunctionArguments(std::move(argTid), std::move(argScene), std::move(argFades)),
            nullCb);
    } else {
        // Fallback if Papyrus VM is somehow unavailable
        g_ostimThreadInterface->NavigateToSearchResult(static_cast<uint32_t>(threadID), targetSceneId.c_str());
    }
}

void AfterglowService::FireAfterglowComment(
    int threadID,
    const std::string& sceneId,
    const std::string& fallbackDesc) {
    if (!g_ostimThreadInterface || !g_ostimThreadInterface->IsThreadValid(static_cast<uint32_t>(threadID))) {
        return;
    }

    auto& store = ThreadDataStore::GetSingleton();
    if (!store.IsActive(threadID)) return;

    std::string desc = !sceneId.empty()
        ? GetSceneDescriptionWithoutPace(static_cast<uint32_t>(threadID), sceneId)
        : std::string{};
    if (desc.empty()) desc = fallbackDesc;

    const std::string timelineText = !desc.empty()
        ? ("Settled into post-climax afterglow: " + desc)
        : std::string("Settled into post-climax afterglow.");
    store.AppendTimelineEvent(threadID, TimelineEntryKind::Milestone, timelineText);
    const uint64_t expectedGen = store.BumpTransitionGeneration(threadID);

    if (Config::GetSingleton().IsMuted()) return;

    if (Config::GetSingleton().CommentsPrioritizeNearestThread()) {
        int priorityThread = SelectPriorityThread(ThreadRegistry::GetSingleton().GetActiveThreadActors());
        if (priorityThread != -1 && priorityThread != threadID) {
            SKSE::log::info("AfterglowService: thread {} afterglow comment skipped (priority thread is {})",
                            threadID, priorityThread);
            return;
        }
    }

    if (!SelectSpeakerActor(threadID, Config::GetSingleton().CommentGenderPriority())) {
        return;
    }

    const std::string cueText = !desc.empty()
        ? ("After climaxing, you settled into post-climax afterglow: " + desc)
        : std::string("After climaxing, you settled quietly into post-climax afterglow together.");

    const UI::SessionEpoch epoch = UI::GetSessionEpoch();
    const std::string prevDesc   = store.GetLastSceneDescription(threadID);

    SkyrimNetDecisions::SelectTransitionSpeaker(
        threadID,
        prevDesc,
        desc,
        cueText,
        [threadID, expectedGen, epoch, cueText, timelineText](RE::FormID fid) {
            UI::AddEpochTask(epoch, [threadID, expectedGen, fid, cueText, timelineText]() {
                auto& reg = ThreadDataStore::GetSingleton();
                if (!reg.IsActive(threadID) || reg.GetTransitionGeneration(threadID) != expectedGen) return;
                if (Config::GetSingleton().IsMuted()) return;

                RE::Actor* speaker = fid ? RE::TESForm::LookupByID<RE::Actor>(fid) : nullptr;
                if (!speaker) {
                    speaker = SelectSpeakerActor(threadID, Config::GetSingleton().CommentGenderPriority());
                }
                if (!speaker) return;

                SkyrimNetIntegration::DispatchTransientReaction(
                    threadID,
                    speaker,
                    nullptr,
                    "afterglow",
                    cueText,
                    /*interrupt=*/false,
                    "tton_afterglow_" + std::to_string(threadID),
                    timelineText,
                    90000);
            });
        });
}

void AfterglowService::StopNpcAfterglowThread(int threadID) {
    if (!g_ostimThreadInterface || !g_ostimThreadInterface->IsThreadValid(static_cast<uint32_t>(threadID))) {
        return;
    }
    if (!IsInAfterglow(threadID) || ThreadDataStore::GetSingleton().IsPlayerThread(threadID)) {
        return;
    }

    SKSE::log::info("AfterglowService: NPC afterglow duration elapsed for thread {} — stopping thread", threadID);
    if (auto* vm = RE::BSScript::Internal::VirtualMachine::GetSingleton()) {
        RE::BSTSmartPointer<RE::BSScript::IStackCallbackFunctor> nullCb;
        int argTid = threadID;
        vm->DispatchStaticCall(
            "OThread", "Stop",
            RE::MakeFunctionArguments(std::move(argTid)), nullCb);
    }
}

void AfterglowService::OnThreadEnd(int threadID) {
    std::lock_guard<std::mutex> lock(m_mutex);
    m_states.erase(threadID);
}

void AfterglowService::Reset() {
    std::lock_guard<std::mutex> lock(m_mutex);
    m_states.clear();
    SKSE::log::info("AfterglowService: reset on game load");
}

}  // namespace OStimNet
