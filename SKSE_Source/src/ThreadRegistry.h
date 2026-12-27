#pragma once
#include <chrono>
#include <mutex>
#include <optional>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>
#include "api/OstimNG-API-Thread.h"
#include "api/OStimNavigator_PublicAPI.h"
#include "Config.h"

namespace OStimNet {

// Intent enum and string converters are defined once in OStimNavigator_PublicAPI.h
// (namespace OStimNavigatorAPI) and imported here so the rest of OStimNet can use
// the unqualified OStimNet::Intent, OStimNet::IntentFromString, OStimNet::IntentToString names.
using Intent = OStimNavigatorAPI::Intent;
using OStimNavigatorAPI::IntentFromString;
using OStimNavigatorAPI::IntentToString;

// Joins actor/label names into natural English:
//   {}  → fallback ("" by default)  |  {"Lydia"} → "Lydia"
//   {"Lydia","Farengar"} → "Lydia and Farengar"
//   {"Lydia","Farengar","Ulfric"} → "Lydia, Farengar and Ulfric"
inline std::string FormatActorList(const std::vector<std::string>& names, const std::string& fallback = "") {
    if (names.empty()) return fallback;
    if (names.size() == 1) return names[0];
    std::string result;
    for (size_t i = 0; i + 1 < names.size(); ++i) {
        if (i > 0) result += ", ";
        result += names[i];
    }
    result += " and " + names.back();
    return result;
}

// -------------------------------------------------------------------------
// Thread category — replaces binary sexual/non-sexual split while preserving
// backward-compatible GetSexual() / isSexual helpers (Sexual == true).
// -------------------------------------------------------------------------
enum class ThreadType {
    Unset = -1,
    Sexual,
    Care,
    Dance
};

inline const char* ThreadTypeToString(ThreadType t) {
    switch (t) {
        case ThreadType::Sexual: return "sexual";
        case ThreadType::Care:   return "care";
        case ThreadType::Dance:  return "dance";
        default:                 return "unset";
    }
}

inline ThreadType ThreadTypeFromString(const std::string& s) {
    std::string lower = s;
    std::transform(lower.begin(), lower.end(), lower.begin(),
                   [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    if (lower == "sexual" || lower == "sex") return ThreadType::Sexual;
    if (lower == "care" || lower == "non_sexual" || lower == "nonsexual" || lower == "affection") return ThreadType::Care;
    if (lower == "dance" || lower == "dancing") return ThreadType::Dance;
    return ThreadType::Unset;
}

// -------------------------------------------------------------------------
// Thread lifecycle phases.
//
//  Claiming — a claim token was allocated by ClaimThread before the OStim
//             thread ID is known.  All metadata is pre-stored under the token;
//             once ConfirmClaim() binds token → threadID the entry enters this
//             phase in the main _threads map.
//  Pending  — OStim thread is running but we are still waiting for the LLM
//             to evaluate roles (non-OStimNet / third-party thread path).
//             Times out after 30 s so a stale LLM response cannot leave a
//             thread stuck indefinitely.
//  Active   — fully initialised; accepts scene-change / climax / spectator events.
//  Ended    — thread has finished; entry is kept briefly for continuation
//             detection and then cleared.
// -------------------------------------------------------------------------
enum class ThreadPhase { Claiming, Pending, Active, Ended };

inline const char* ThreadPhaseToString(ThreadPhase p) {
    switch (p) {
        case ThreadPhase::Claiming: return "Claiming";
        case ThreadPhase::Pending:  return "Pending";
        case ThreadPhase::Active:   return "Active";
        case ThreadPhase::Ended:    return "Ended";
        default:                    return "Unknown";
    }
}

// -------------------------------------------------------------------------
// Pullout decision states
// -------------------------------------------------------------------------
enum class PulloutDecision {
    Undecided = 0,
    RequestPullout,
    AllowFinishInside,
    DoesntCare
};

inline const char* PulloutDecisionToString(PulloutDecision d) {
    switch (d) {
        case PulloutDecision::RequestPullout:    return "request_pullout";
        case PulloutDecision::AllowFinishInside: return "allow_finish_inside";
        case PulloutDecision::DoesntCare:        return "doesnt_care";
        default:                                 return "undecided";
    }
}

inline PulloutDecision PulloutDecisionFromString(const std::string& s) {
    if (s == "request_pullout" || s == "pullout") return PulloutDecision::RequestPullout;
    if (s == "allow_finish_inside" || s == "finish_inside") return PulloutDecision::AllowFinishInside;
    if (s == "doesnt_care") return PulloutDecision::DoesntCare;
    return PulloutDecision::Undecided;
}

// -------------------------------------------------------------------------
// Encounter timeline & transient reaction cue structures
// -------------------------------------------------------------------------
enum class TimelineEntryKind {
    Start,
    Scene,
    Continuation,
    IntentChanged,
    Escalated,
    Pullout,
    Climax,
    Milestone,
    Spectator
};

inline const char* TimelineEntryKindToLabel(TimelineEntryKind k) {
    switch (k) {
        case TimelineEntryKind::Start:         return "Start";
        case TimelineEntryKind::Scene:         return "Scene";
        case TimelineEntryKind::Continuation:  return "Joined/Changed";
        case TimelineEntryKind::IntentChanged: return "Dynamic Shift";
        case TimelineEntryKind::Escalated:     return "Escalated";
        case TimelineEntryKind::Pullout:       return "Pullout";
        case TimelineEntryKind::Climax:        return "Climax";
        case TimelineEntryKind::Milestone:     return "Milestone";
        case TimelineEntryKind::Spectator:     return "Spectator";
        default:                               return "Event";
    }
}

struct TimelineEntry {
    TimelineEntryKind kind = TimelineEntryKind::Scene;
    std::string       sceneID;
    std::string       text;
    std::string       paceAnnotation;
};

struct SceneTransitionRecord {
    std::string prevSceneID;
    std::string prevDescription;
    std::string currDescription;
    std::string consumedContextNote;
    uint64_t    generation   = 0;
    bool        sceneChanged = false;
};

struct TransientReactionCue {
    std::string                           type;
    std::string                           cueText;
    RE::FormID                            speakerFormID = 0;
    RE::FormID                            targetFormID  = 0;
    int                                   threadID      = -1;
    std::chrono::steady_clock::time_point expiresAt{};
};

struct CapturedActorPhysicalTraits {
    std::string actorName;
    std::string genitalSize;   // XS, S, M, L, XL, XXL, XXXL (captured while naked)
    std::string breastsTier;   // flat, small, average, large, huge, impossible
    std::string buttTier;      // flat, small, average, large, huge, impossible
    bool        bodyPartsChecked = false;
};

// -------------------------------------------------------------------------
// Per-actor willingness signal preserved from consent evaluations.
//
// Jev `noul` consent evaluations use 0.50 as the pass boundary and 0.75 as
// the enthusiastic boundary:
//   - score <  0.50  -> refused / excluded (not added to thread)
//   - 0.50 <= score < 0.75 -> Neutral (consented; prompt amplifiers stay off)
//   - score >= 0.75 -> Enthusiastic (strongly willing; prompt amplifiers on)
//   - aggressive secondary (victim) -> Forced (non-consensual)
//   - player character -> Player (player agency; unless Forced in aggressive)
//   - unevaluated (external / chat LLM / direct bypass) -> Unknown
// -------------------------------------------------------------------------
inline constexpr double kWillingnessPassThreshold         = 0.50;
inline constexpr double kWillingnessEnthusiasticThreshold = 0.75;
// Mid-thread re-evaluation hysteresis thresholds (evaluating "clearly eager" vs "neutral"):
inline constexpr double kMidThreadWarmUpThreshold         = 0.65;
inline constexpr double kMidThreadPullBackThreshold       = 0.35;

enum class WillingnessStance {
    Unknown = 0,
    Enthusiastic,
    Neutral,
    Forced,
    Player
};

inline const char* WillingnessStanceToString(WillingnessStance s) {
    switch (s) {
        case WillingnessStance::Enthusiastic: return "enthusiastic";
        case WillingnessStance::Neutral:      return "neutral";
        case WillingnessStance::Forced:       return "forced";
        case WillingnessStance::Player:       return "player";
        default:                              return "unknown";
    }
}

inline WillingnessStance WillingnessStanceFromString(const std::string& s) {
    std::string lower = s;
    std::transform(lower.begin(), lower.end(), lower.begin(),
                   [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    if (lower == "enthusiastic") return WillingnessStance::Enthusiastic;
    if (lower == "neutral")      return WillingnessStance::Neutral;
    if (lower == "forced")       return WillingnessStance::Forced;
    if (lower == "player")       return WillingnessStance::Player;
    return WillingnessStance::Unknown;
}

inline WillingnessStance DeriveWillingnessStance(double score, bool isPlayer, bool isAggressiveVictim) {
    if (isAggressiveVictim) return WillingnessStance::Forced;
    if (isPlayer)           return WillingnessStance::Player;
    if (score < 0.0)        return WillingnessStance::Unknown;
    return (score >= kWillingnessEnthusiasticThreshold)
        ? WillingnessStance::Enthusiastic
        : WillingnessStance::Neutral;
}

struct ActorWillingness {
    double            score  = -1.0;  // evaluated Jev noul probability [0.0..1.0], or -1.0 if not scored
    WillingnessStance stance = WillingnessStance::Unknown;
};

struct ActorWillingnessEntry {
    uint32_t          formID = 0;
    std::string       name;
    std::string       role;           // "main" or "secondary"
    WillingnessStance stance = WillingnessStance::Unknown;
    double            score  = -1.0;
};

struct ThreadWillingnessSummary {
    std::vector<ActorWillingnessEntry> entries;
    std::vector<uint32_t>              neutralFormIDs;
    std::string                        neutralActorNames;
    std::string                        neutralMainActorNames;
    std::string                        neutralSecondaryActorNames;
    bool                               hasNeutralParticipant = false;
    bool                               mainNeutral           = false;
    bool                               secondaryNeutral      = false;
    bool                               allSecondaryNeutral   = false;
};

struct EncounterStopSnapshot {
    int                        threadID     = -1;
    bool                       isOStimNet   = false;
    bool                       isSexual     = false;
    ThreadType                 threadType   = ThreadType::Unset;
    Intent                     intent       = Intent::Unset;
    std::string                actorNames;
    std::string                mainActorNames;
    std::string                secondaryActorNames;
    std::string                neutralActorNames;
    std::vector<uint32_t>      actorFormIDs;
    RE::FormID                 speakerFormID = 0;
    std::string                speakerName;
    bool                       skipTrigger  = false;
    bool                       interrupted  = false;
    std::string                interruptReason;
    std::vector<TimelineEntry> timeline;
    std::string                notablePhysicalTraits;
};


// -------------------------------------------------------------------------
// Per-thread data store and lifecycle manager.
//
// Everything is accessed on the game thread; no locking is needed.
// Actor pointers are cached at thread start (HandleStart) and remain valid
// for the entire thread lifetime — OStim ends all threads before actors are
// unloaded (e.g. on cell transition).  Always cleared at HandleEnd via
// ClearThread().
// -------------------------------------------------------------------------
class ThreadRegistry {
public:
    static ThreadRegistry& GetSingleton() {
        static ThreadRegistry instance;
        return instance;
    }

    // =========================================================================
    // Pre-start claim API (ClaimThread / ConfirmThread Papyrus natives)
    // =========================================================================

    // Allocates a claim token and stores all OStimNet thread metadata.
    // Call from ClaimThread / ClaimThreadWithType before OThreadBuilder.Start().
    // Returns a monotonically-increasing token that uniquely identifies this
    // pending start.
    int AllocateClaimToken(Intent intent, ThreadType threadType,
                           std::vector<RE::Actor*> mainActors,
                           std::vector<RE::Actor*> secondaryActors) {
        std::lock_guard<std::recursive_mutex> lock(_mutex);
        const auto now = std::chrono::steady_clock::now();
        for (auto it = _claimRecords.begin(); it != _claimRecords.end();) {
            if (it->second.claimedAt.time_since_epoch().count() > 0 &&
                (now - it->second.claimedAt) > kClaimMaxAge) {
                SKSE::log::warn("ThreadRegistry: pruning expired unconfirmed claim token={}", it->first);
                it = _claimRecords.erase(it);
            } else {
                ++it;
            }
        }
        for (auto it = _confirmedClaims.begin(); it != _confirmedClaims.end();) {
            if (it->second.claimedAt.time_since_epoch().count() > 0 &&
                (now - it->second.claimedAt) > kClaimMaxAge) {
                SKSE::log::warn("ThreadRegistry: pruning expired confirmed claim for threadID={}", it->first);
                it = _confirmedClaims.erase(it);
            } else {
                ++it;
            }
        }

        int token = _nextClaimToken++;
        auto& rec = _claimRecords[token];
        rec.intent           = intent;
        rec.threadType       = (threadType == ThreadType::Unset) ? ThreadType::Sexual : threadType;
        rec.mainActors       = std::move(mainActors);
        rec.secondaryActors  = std::move(secondaryActors);
        rec.claimedAt        = now;
        rec.actorWillingness = ResolvePendingWillingnessUnlocked(rec.mainActors, rec.secondaryActors, intent);
        SKSE::log::info("ThreadRegistry: AllocateClaimToken -> token={} intent={} threadType={} willingnessEntries={}",
            token, IntentToString(intent), ThreadTypeToString(rec.threadType), rec.actorWillingness.size());
        return token;
    }

    int AllocateClaimToken(Intent intent, bool isSexual,
                           std::vector<RE::Actor*> mainActors,
                           std::vector<RE::Actor*> secondaryActors) {
        return AllocateClaimToken(
            intent,
            isSexual ? ThreadType::Sexual : ThreadType::Care,
            std::move(mainActors),
            std::move(secondaryActors));
    }

    // Binds a previously allocated claim token to the actual OStim threadID.
    // Call from the ConfirmThread Papyrus native immediately after
    // OThreadBuilder.Start() returns.  Parks the claim in _confirmedClaims
    // keyed by threadID without mutating _threads[threadID], so an Ended
    // predecessor occupying the same threadID (continuation or grace-period
    // stop finalization) keeps its actors, threadType, overrides, and timeline
    // intact until HandleStart resolves it.
    // Returns false if the token was not found (already consumed or invalid).
    bool ConfirmClaim(int token, int threadID) {
        std::lock_guard<std::recursive_mutex> lock(_mutex);
        auto it = _claimRecords.find(token);
        if (it == _claimRecords.end()) {
            SKSE::log::warn("ThreadRegistry: ConfirmClaim token={} not found", token);
            return false;
        }
        if (threadID < 0) {
            _claimRecords.erase(it);
            SKSE::log::warn("ThreadRegistry: ConfirmClaim token={} discarded due to invalid threadID={}",
                token, threadID);
            return false;
        }
        ClaimRecord rec = std::move(it->second);
        rec.claimToken  = token;
        rec.claimedAt   = std::chrono::steady_clock::now();
        _claimRecords.erase(it);
        const Intent recIntent      = rec.intent;
        const ThreadType recType    = rec.threadType;
        _confirmedClaims[threadID]  = std::move(rec);
        SKSE::log::info("ThreadRegistry: ConfirmClaim token={} -> threadID={} intent={} threadType={}",
            token, threadID, IntentToString(recIntent), ThreadTypeToString(recType));
        return true;
    }

    // Called from HandleStart (or TryActivateClaimedThread when HandleStart ran first):
    // if threadID has a confirmed claim in _confirmedClaims and a Pending entry in
    // _threads, applies the claim metadata and transitions the thread to Active.
    // Returns false when no confirmed claim exists (non-OStimNet path) or
    // when the claim is stale or does not overlap the thread's actors.
    bool ConsumeActiveClaim(int threadID) {
        std::lock_guard<std::recursive_mutex> lock(_mutex);
        auto cit = _confirmedClaims.find(threadID);
        if (cit == _confirmedClaims.end()) {
            return false;
        }
        auto it = _threads.find(threadID);
        if (it == _threads.end() || it->second.phase != ThreadPhase::Pending) {
            return false;
        }
        ClaimRecord rec = std::move(cit->second);
        _confirmedClaims.erase(cit);

        const auto now = std::chrono::steady_clock::now();
        bool stale = (rec.claimedAt.time_since_epoch().count() > 0) &&
                     ((now - rec.claimedAt) > kClaimMaxAge);
        bool actorMatch = true;
        if (!it->second.actors.formIDs.empty() &&
            (!rec.mainActors.empty() || !rec.secondaryActors.empty())) {
            auto matchesAny = [&](const std::vector<RE::Actor*>& list) {
                for (const auto* actor : list) {
                    if (!actor) continue;
                    uint32_t fid = static_cast<uint32_t>(actor->GetFormID());
                    if (std::find(it->second.actors.formIDs.begin(),
                                  it->second.actors.formIDs.end(), fid) !=
                        it->second.actors.formIDs.end()) {
                        return true;
                    }
                }
                return false;
            };
            actorMatch = matchesAny(rec.mainActors) || matchesAny(rec.secondaryActors);
        }
        if (stale || !actorMatch) {
            SKSE::log::warn(
                "ThreadRegistry: discarding stale/mismatched confirmed claim for threadID={} (stale={}, actorMatch={})",
                threadID, stale, actorMatch);
            it->second.phase            = ThreadPhase::Pending;
            it->second.pendingSince     = now;
            return false;
        }
        it->second.claimToken              = rec.claimToken;
        it->second.claimedAt               = rec.claimedAt;
        it->second.intent                  = rec.intent;
        it->second.intentHasBeenSet        = true;
        it->second.threadType              = rec.threadType;
        it->second.mainActors              = std::move(rec.mainActors);
        it->second.secondaryActors         = std::move(rec.secondaryActors);
        it->second.actorWillingness        = std::move(rec.actorWillingness);
        it->second.isOStimNet              = true;
        it->second.phase                   = ThreadPhase::Active;
        it->second.lastWillingnessEvalAt   = now;
        it->second.willingnessEvalInFlight = false;
        NormalizeThreadWillingnessUnlocked(it->second);
        ClearPendingWillingnessForActorsUnlocked(it->second.actors.formIDs);
        SKSE::log::info("ThreadRegistry: ConsumeActiveClaim threadID={} -> Active", threadID);
        return true;
    }

    // Returns true if any unconfirmed claim record (ClaimThread called but
    // ConfirmThread not yet arrived) contains actors whose FormIDs overlap with
    // the provided set.  Used by HandleStart to distinguish the race window
    // (OStimNet thread whose ConfirmThread is in-flight) from a genuine
    // third-party OStim thread that happened to start at the same time as an
    // unrelated claim.
    bool HasPendingClaimForActors(const std::vector<uint32_t>& threadActorFormIDs) const {
        std::lock_guard<std::recursive_mutex> lock(_mutex);
        const auto now = std::chrono::steady_clock::now();
        for (const auto& [token, rec] : _claimRecords) {
            if (rec.claimedAt.time_since_epoch().count() > 0 &&
                (now - rec.claimedAt) > kClaimMaxAge) {
                continue;
            }
            for (const auto* actor : rec.mainActors) {
                if (actor) {
                    uint32_t fid = static_cast<uint32_t>(actor->GetFormID());
                    if (std::find(threadActorFormIDs.begin(), threadActorFormIDs.end(), fid)
                            != threadActorFormIDs.end())
                        return true;
                }
            }
            for (const auto* actor : rec.secondaryActors) {
                if (actor) {
                    uint32_t fid = static_cast<uint32_t>(actor->GetFormID());
                    if (std::find(threadActorFormIDs.begin(), threadActorFormIDs.end(), fid)
                            != threadActorFormIDs.end())
                        return true;
                }
            }
        }
        return false;
    }

    void DiscardPendingClaimsForActors(const std::vector<uint32_t>& threadActorFormIDs) {
        std::lock_guard<std::recursive_mutex> lock(_mutex);
        auto checkList = [&](const std::vector<RE::Actor*>& list) {
            for (const auto* actor : list) {
                if (!actor) continue;
                uint32_t fid = static_cast<uint32_t>(actor->GetFormID());
                if (std::find(threadActorFormIDs.begin(), threadActorFormIDs.end(), fid) != threadActorFormIDs.end()) {
                    return true;
                }
            }
            return false;
        };
        for (auto it = _claimRecords.begin(); it != _claimRecords.end();) {
            if (checkList(it->second.mainActors) || checkList(it->second.secondaryActors)) {
                SKSE::log::info("ThreadRegistry: discarding redundant pending claim token={} (handled by continuation)", it->first);
                it = _claimRecords.erase(it);
            } else {
                ++it;
            }
        }
        for (auto it = _confirmedClaims.begin(); it != _confirmedClaims.end();) {
            if (checkList(it->second.mainActors) || checkList(it->second.secondaryActors)) {
                SKSE::log::info("ThreadRegistry: discarding redundant confirmed claim for threadID={} (handled by continuation)", it->first);
                it = _confirmedClaims.erase(it);
            } else {
                ++it;
            }
        }
    }

    // =========================================================================
    // Phase management
    // =========================================================================

    // Transitions a known thread to the given phase.  When transitioning to
    // Pending, records the current time so GetTimedOutPendingThreadIDs() works.
    void SetPhase(int threadID, ThreadPhase phase) {
        std::lock_guard<std::recursive_mutex> lock(_mutex);
        auto it = _threads.find(threadID);
        if (it == _threads.end()) return;
        it->second.phase = phase;
        if (phase == ThreadPhase::Pending)
            it->second.pendingSince = std::chrono::steady_clock::now();
        else if (phase == ThreadPhase::Active && it->second.lastWillingnessEvalAt.time_since_epoch().count() == 0)
            it->second.lastWillingnessEvalAt = std::chrono::steady_clock::now();
        SKSE::log::info("ThreadRegistry: thread {} -> {}", threadID, ThreadPhaseToString(phase));
    }

    ThreadPhase GetPhase(int threadID) const {
        std::lock_guard<std::recursive_mutex> lock(_mutex);
        auto it = _threads.find(threadID);
        return it != _threads.end() ? it->second.phase : ThreadPhase::Pending;
    }

    bool IsActive(int threadID) const {
        std::lock_guard<std::recursive_mutex> lock(_mutex);
        auto it = _threads.find(threadID);
        return it != _threads.end() && it->second.phase == ThreadPhase::Active;
    }

    bool IsRegistered(int threadID) const {
        std::lock_guard<std::recursive_mutex> lock(_mutex);
        return _threads.find(threadID) != _threads.end();
    }

    bool IsPending(int threadID) const {
        return GetPhase(threadID) == ThreadPhase::Pending;
    }

    // Returns true only if the thread is actually registered in the map AND its
    // phase is Pending.  Unlike IsPending, this returns false for threads that
    // were never registered or have already been cleared by ClearThread().
    bool IsRegisteredAndPending(int threadID) const {
        std::lock_guard<std::recursive_mutex> lock(_mutex);
        auto it = _threads.find(threadID);
        return it != _threads.end() && it->second.phase == ThreadPhase::Pending;
    }

    // Marks that ostim_thread_start arrived in ProcessEvent and its HandleStart
    // task is queued on SKSE::TaskInterface. Closes the 1-frame window where
    // Papyrus OnOStimStart handlers run before HandleStart drains.
    void NotifyStartEventQueued(int threadID) {
        if (threadID < 0) return;
        std::lock_guard<std::recursive_mutex> lock(_mutex);
        ++_queuedStartEvents[threadID];
    }

    void ConsumeQueuedStartEvent(int threadID) {
        std::lock_guard<std::recursive_mutex> lock(_mutex);
        auto it = _queuedStartEvents.find(threadID);
        if (it == _queuedStartEvents.end()) return;
        if (it->second <= 1) {
            _queuedStartEvents.erase(it);
        } else {
            --it->second;
        }
    }

    // Returns true while OStimNet is still resolving/activating a live thread:
    //  - ostim_thread_start arrived and HandleStart has not finished registering yet, OR
    //  - thread is registered in Claiming or Pending phase (not yet Active/Ended/Cleared).
    bool IsPendingResolution(int threadID) const {
        if (threadID < 0) return false;
        std::lock_guard<std::recursive_mutex> lock(_mutex);
        auto qit = _queuedStartEvents.find(threadID);
        if (qit != _queuedStartEvents.end() && qit->second > 0) {
            return true;
        }
        if (_confirmedClaims.contains(threadID)) {
            return true;
        }
        auto it = _threads.find(threadID);
        return it != _threads.end() &&
               (it->second.phase == ThreadPhase::Pending || it->second.phase == ThreadPhase::Claiming);
    }

    // Returns threadIDs that have been in the Pending phase longer than
    // `timeout`.  Used by the event listener to fire ostimnet_start with empty
    // roles when the LLM never responds.
    std::vector<int> GetTimedOutPendingThreadIDs(std::chrono::seconds timeout) const {
        std::lock_guard<std::recursive_mutex> lock(_mutex);
        auto now = std::chrono::steady_clock::now();
        std::vector<int> result;
        for (const auto& [id, state] : _threads) {
            if (state.phase == ThreadPhase::Pending &&
                (now - state.pendingSince) >= timeout) {
                result.push_back(id);
            }
        }
        return result;
    }

    // =========================================================================
    // Undressing state (true while a thread is running its opening undress)
    // =========================================================================

    bool IsUndressing(int threadID) const {
        std::lock_guard<std::recursive_mutex> lock(_mutex);
        auto it = _threads.find(threadID);
        if (it == _threads.end()) return false;
        if (it->second.threadType != ThreadType::Sexual) return false;
        return it->second.isUndressing;
    }

    void SetUndressing(int threadID, bool undressing) {
        std::lock_guard<std::recursive_mutex> lock(_mutex);
        auto it = _threads.find(threadID);
        if (it == _threads.end()) return;
        SKSE::log::info("ThreadRegistry: thread {} SetUndressing -> {}", threadID, undressing);
        it->second.isUndressing = undressing;
    }

    // Returns true if the player character is one of the actors in this thread.
    bool IsPlayerThread(int threadID) const {
        auto* player = RE::PlayerCharacter::GetSingleton();
        if (!player) return false;
        for (auto* actor : GetActorPtrs(threadID))
            if (actor == static_cast<RE::Actor*>(player)) return true;
        return false;
    }

    static float GetTotalPlayerCrimeGold() {
        auto* player = RE::PlayerCharacter::GetSingleton();
        if (!player) return 0.0f;
        float total = 0.0f;
        for (const auto& [faction, gold] : player->GetCrimeValue().crimeGoldMap) {
            if (faction) {
                total += gold.violentCur + gold.nonViolentCur;
            }
        }
        return total;
    }

    float GetPlayerCrimeGoldAtStart(int threadID) const {
        std::lock_guard<std::recursive_mutex> lock(_mutex);
        auto it = _threads.find(threadID);
        return it != _threads.end() ? it->second.playerCrimeGoldAtStart : 0.0f;
    }

    // Returns the threadID of the thread containing the player character, or nullopt if none.
    std::optional<int> GetPlayerThreadID() const {
        if (g_ostimThreadInterface) {
            uint32_t tid = g_ostimThreadInterface->GetPlayerThreadID();
            if (g_ostimThreadInterface->IsThreadValid(tid)) {
                return static_cast<int>(tid);
            }
        }
        auto* player = RE::PlayerCharacter::GetSingleton();
        if (player) {
            int tid = GetActorThreadID(player->GetFormID());
            if (tid != -1) return tid;
        }
        return std::nullopt;
    }

    // Returns true if a newly-started OStimNet sexual thread opens on the standing-apart
    // undressing stub ("OStim2PStandingApartMF") with a non-dom/non-aggressive intent.
    // Must be called from the SKSE game thread; reads the OStim API for scene info.
    bool ResolveStartsUndressing(int threadID) const {
        auto sexual = GetSexual(threadID);
        if (!sexual.value_or(false)) return false;
        Intent intent = GetIntent(threadID);
        if (intent == Intent::Aggressive || intent == Intent::Dom) return false;
        if (g_ostimThreadInterface && g_ostimThreadInterface->IsThreadValid(static_cast<uint32_t>(threadID))) {
            const char* curScene = g_ostimThreadInterface->GetCurrentSceneID(static_cast<uint32_t>(threadID));
            if (curScene && std::string_view(curScene) == "OStim2PStandingApartMF") {
                return true;
            }
        }
        return false;
    }

    // =========================================================================
    // Current sexual position (updated on every scene change in C++)
    // =========================================================================

    void SetCurrentPosition(int threadID, std::string position) {
        std::lock_guard<std::recursive_mutex> lock(_mutex);
        auto it = _threads.find(threadID);
        if (it != _threads.end()) {
            it->second.currentPosition = std::move(position);
        }
    }

    // Returns the previously stored speed, then updates it to newSpeed.
    // Returns -1 if no speed was recorded for this thread yet.
    int32_t ExchangeCurrentSpeed(int threadID, int32_t newSpeed) {
        std::lock_guard<std::recursive_mutex> lock(_mutex);
        auto it = _threads.find(threadID);
        if (it == _threads.end()) return newSpeed;
        int32_t old = it->second.currentSpeed;
        it->second.currentSpeed = newSpeed;
        return old;
    }

    std::string GetCurrentPosition(int threadID) const {
        std::lock_guard<std::recursive_mutex> lock(_mutex);
        auto it = _threads.find(threadID);
        return it != _threads.end() ? it->second.currentPosition : std::string{};
    }

    // =========================================================================
    // Actor data (set once at HandleStart, valid for the thread's lifetime)
    // =========================================================================

    // Single-pass fetch from the OStim API: resolves FormIDs, Actor* pointers,
    // and display names in one call, then stores them.  Returns the FormID list
    // so the caller (OStimEventListener) can use it for continuation detection
    // without needing to know about the API internals.
    //
    // If no pre-claimed entry exists for threadID this also initialises the
    // thread entry with phase = Pending and records pendingSince, ready for the
    // non-OStimNet LLM evaluation path.
    std::vector<uint32_t> FetchAndStoreActors(int threadID) {
        constexpr uint32_t kMaxActors = 8;
        std::vector<uint32_t> formIDs;
        std::vector<RE::Actor*> ptrs;
        std::vector<std::string> names;

        if (g_ostimThreadInterface) {
            OstimNG_API::Thread::ActorData buffer[kMaxActors];
            uint32_t count = g_ostimThreadInterface->GetActors(static_cast<uint32_t>(threadID), buffer, kMaxActors);
            formIDs.reserve(count);
            ptrs.reserve(count);
            names.reserve(count);
            for (uint32_t i = 0; i < count; ++i) {
                formIDs.push_back(buffer[i].formID);
                auto* actor = RE::TESForm::LookupByID<RE::Actor>(buffer[i].formID);
                ptrs.push_back(actor);
                names.push_back(GetActorDisplayName(actor, "Actor" + std::to_string(i)));
            }
        }

        const float currentCrimeGold = GetTotalPlayerCrimeGold();

        // Initialise a Pending entry for new threads that don't have a claim.
        // Threads that went through ClaimThread/ConfirmThread already have a
        // Claiming entry — leave their phase untouched.
        std::lock_guard<std::recursive_mutex> lock(_mutex);
        const bool existed = (_threads.find(threadID) != _threads.end());
        auto& state = _threads[threadID];
        if (state.phase != ThreadPhase::Claiming) {
            if (!existed || state.phase != ThreadPhase::Pending) {
                state.phase        = ThreadPhase::Pending;
                state.pendingSince = std::chrono::steady_clock::now();
            }
        }

        state.actors.formIDs = formIDs;
        state.actors.ptrs   = std::move(ptrs);
        state.actors.names  = std::move(names);
        if (!state.crimeGoldSnapshotted) {
            state.playerCrimeGoldAtStart = currentCrimeGold;
            state.crimeGoldSnapshotted   = true;
        }
        return formIDs;
    }

    // Returns the threadID of a Pending/Active thread that contains actorFormID,
    // or -1 if the actor is not in any running thread.
    int GetActorThreadID(RE::FormID formID) const {
        std::lock_guard<std::recursive_mutex> lock(_mutex);
        for (const auto& [threadID, state] : _threads) {
            if (state.phase != ThreadPhase::Pending && state.phase != ThreadPhase::Active)
                continue;
            for (uint32_t id : state.actors.formIDs)
                if (id == formID) return threadID;
        }
        return -1;
    }

    void SetActors(int threadID, std::vector<RE::Actor*> ptrs, std::vector<std::string> names) {
        std::lock_guard<std::recursive_mutex> lock(_mutex);
        auto& state = _threads[threadID];
        state.actors.ptrs  = std::move(ptrs);
        state.actors.names = std::move(names);
    }

    void SetActors(int threadID, std::vector<uint32_t> formIDs, std::vector<RE::Actor*> ptrs, std::vector<std::string> names) {
        std::lock_guard<std::recursive_mutex> lock(_mutex);
        auto& state = _threads[threadID];
        state.actors.formIDs = std::move(formIDs);
        state.actors.ptrs    = std::move(ptrs);
        state.actors.names   = std::move(names);
    }

    std::vector<RE::Actor*> GetActorPtrs(int threadID) const {
        std::lock_guard<std::recursive_mutex> lock(_mutex);
        auto it = _threads.find(threadID);
        return it != _threads.end() ? it->second.actors.ptrs : std::vector<RE::Actor*>{};
    }

    std::vector<std::string> GetActorNames(int threadID) const {
        std::lock_guard<std::recursive_mutex> lock(_mutex);
        auto it = _threads.find(threadID);
        return it != _threads.end() ? it->second.actors.names : std::vector<std::string>{};
    }

    std::vector<uint32_t> GetActorFormIDs(int threadID) const {
        std::lock_guard<std::recursive_mutex> lock(_mutex);
        auto it = _threads.find(threadID);
        return it != _threads.end() ? it->second.actors.formIDs : std::vector<uint32_t>{};
    }

    // Returns true once HandleStart has registered actors for a new Pending thread
    // awaiting claim activation. False for Ended/Active threads or threads not yet started.
    bool HasStarted(int threadID) const {
        std::lock_guard<std::recursive_mutex> lock(_mutex);
        auto it = _threads.find(threadID);
        return it != _threads.end() &&
               it->second.phase == ThreadPhase::Pending &&
               !it->second.actors.formIDs.empty();
    }

    // Returns true if any thread is currently in the Pending or Active phase.
    bool HasActiveThreads() const {
        std::lock_guard<std::recursive_mutex> lock(_mutex);
        for (const auto& [id, state] : _threads)
            if (state.phase == ThreadPhase::Pending || state.phase == ThreadPhase::Active)
                return true;
        return false;
    }

    // Returns a {threadID → formIDs} snapshot for all Pending/Active threads.
    // Used by SelectPriorityThread and GetActiveScenes.
    std::unordered_map<int, std::vector<uint32_t>> GetActiveThreadActors() const {
        std::lock_guard<std::recursive_mutex> lock(_mutex);
        std::unordered_map<int, std::vector<uint32_t>> result;
        for (const auto& [id, state] : _threads)
            if (state.phase == ThreadPhase::Pending || state.phase == ThreadPhase::Active)
                result.emplace(id, state.actors.formIDs);
        return result;
    }

    // Snapshot of a single active thread for external consumers.
    struct ActiveSceneInfo {
        int                   threadID;
        std::vector<uint32_t> actorFormIDs;
    };

    // Returns a snapshot of all Pending/Active threads (actor FormIDs).
    std::vector<ActiveSceneInfo> GetActiveScenes() const {
        std::lock_guard<std::recursive_mutex> lock(_mutex);
        std::vector<ActiveSceneInfo> result;
        for (const auto& [id, state] : _threads) {
            if (state.phase != ThreadPhase::Pending && state.phase != ThreadPhase::Active)
                continue;
            result.push_back({id, state.actors.formIDs});
        }
        return result;
    }

    // =========================================================================
    // Actor name utilities (static helpers, no thread state)
    // =========================================================================

    static std::string GetActorDisplayName(RE::Actor* actor, const std::string& fallback = "someone") {
        if (actor) {
            const char* n = actor->GetDisplayFullName();
            if (n && n[0]) {
                std::string name = n;
                size_t first = name.find_first_not_of(" \t\n\r");
                if (first == std::string::npos) return fallback;
                size_t last = name.find_last_not_of(" \t\n\r");
                return name.substr(first, (last - first + 1));
            }
        }
        return fallback;
    }

    static std::string FormatActorNames(const std::vector<RE::Actor*>& actors) {
        std::vector<std::string> names;
        names.reserve(actors.size());
        for (auto* actor : actors) {
            std::string name = GetActorDisplayName(actor, "");
            if (!name.empty()) names.push_back(std::move(name));
        }
        if (names.empty()) return "";
        return FormatActorList(names);
    }

    // =========================================================================
    // Papyrus-set metadata (preserved for backward compat; Phase 2 replaces
    // SetIntent/SetSexual/SetMainActors/SetSecondaryActors with ClaimThread)
    // =========================================================================

    void SetIntent(int threadID, Intent intent) {
        std::lock_guard<std::recursive_mutex> lock(_mutex);
        SKSE::log::info("ThreadRegistry: thread {} SetIntent -> {}", threadID, IntentToString(intent));
        auto& state             = _threads[threadID];
        const Intent prevIntent = state.intent;
        state.intent            = intent;
        state.intentHasBeenSet  = true;
        if (prevIntent == Intent::Aggressive && intent != Intent::Aggressive) {
            auto* player = RE::PlayerCharacter::GetSingleton();
            const uint32_t playerFID = player ? static_cast<uint32_t>(player->GetFormID()) : 0;
            for (auto& [fid, w] : state.actorWillingness) {
                if (w.stance == WillingnessStance::Forced) {
                    w.stance = (fid == playerFID) ? WillingnessStance::Player : WillingnessStance::Unknown;
                    w.score  = -1.0;
                }
            }
        }
        NormalizeThreadWillingnessUnlocked(state);
    }

    Intent GetIntent(int threadID) const {
        std::lock_guard<std::recursive_mutex> lock(_mutex);
        auto it = _threads.find(threadID);
        return it != _threads.end() ? it->second.intent : Intent::Unset;
    }

    bool HasIntentBeenSet(int threadID) const {
        std::lock_guard<std::recursive_mutex> lock(_mutex);
        auto it = _threads.find(threadID);
        return it != _threads.end() && it->second.intentHasBeenSet;
    }

    void SetThreadType(int threadID, ThreadType type) {
        std::lock_guard<std::recursive_mutex> lock(_mutex);
        SKSE::log::info("ThreadRegistry: thread {} SetThreadType -> {}", threadID, ThreadTypeToString(type));
        _threads[threadID].threadType = type;
    }

    ThreadType GetThreadType(int threadID) const {
        std::lock_guard<std::recursive_mutex> lock(_mutex);
        auto it = _threads.find(threadID);
        return it != _threads.end() ? it->second.threadType : ThreadType::Unset;
    }

    bool IsSexual(int threadID) const {
        return GetThreadType(threadID) == ThreadType::Sexual;
    }

    bool IsCare(int threadID) const {
        return GetThreadType(threadID) == ThreadType::Care;
    }

    bool IsDance(int threadID) const {
        return GetThreadType(threadID) == ThreadType::Dance;
    }

    void SetSexual(int threadID, bool isSexual) {
        SetThreadType(threadID, isSexual ? ThreadType::Sexual : ThreadType::Care);
    }

    std::optional<bool> GetSexual(int threadID) const {
        std::lock_guard<std::recursive_mutex> lock(_mutex);
        auto it = _threads.find(threadID);
        if (it == _threads.end() || it->second.threadType == ThreadType::Unset) {
            return std::nullopt;
        }
        return it->second.threadType == ThreadType::Sexual;
    }

    void SetContinuation(int threadID, bool isContinuation) {
        std::lock_guard<std::recursive_mutex> lock(_mutex);
        auto& state = _threads[threadID];
        state.continuation = isContinuation;
        if (!isContinuation) {
            state.overrideIntent = Intent::Unset;
            state.overrideThreadType = ThreadType::Unset;
            state.overrideMainActors.clear();
            state.overrideSecondaryActors.clear();
            state.overrideWillingness.clear();
        }
    }

    bool IsContinuation(int threadID) const {
        std::lock_guard<std::recursive_mutex> lock(_mutex);
        auto it = _threads.find(threadID);
        return it != _threads.end() && it->second.continuation;
    }

    // Stores LLM-evaluated actor roles, intent, and optional threadType upgrade to use
    // when the continuation thread starts, instead of copying stale data from the old thread.
    // Call before SetThreadContinuation + the hot-swap or escalation restart that ends the thread.
    void SetContinuationOverride(int threadID, Intent intent,
                                  std::vector<RE::Actor*> mainActors,
                                  std::vector<RE::Actor*> secondaryActors,
                                  ThreadType overrideThreadType = ThreadType::Unset) {
        std::lock_guard<std::recursive_mutex> lock(_mutex);
        auto& state = _threads[threadID];
        state.overrideIntent          = intent;
        state.overrideThreadType      = overrideThreadType;
        state.overrideMainActors      = std::move(mainActors);
        state.overrideSecondaryActors = std::move(secondaryActors);
        state.overrideWillingness     = ResolvePendingWillingnessUnlocked(
            state.overrideMainActors, state.overrideSecondaryActors,
            intent != Intent::Unset ? intent : state.intent,
            /*onlyFreshPending=*/true);
        SKSE::log::info("ThreadRegistry: SetContinuationOverride thread={} intent={} overrideType={} main={} secondary={} overrideWillingness={}",
            threadID, IntentToString(intent), ThreadTypeToString(overrideThreadType),
            FormatActorNames(state.overrideMainActors),
            FormatActorNames(state.overrideSecondaryActors),
            state.overrideWillingness.size());
    }

    // =========================================================================
    // Per-actor willingness storage & summary
    // =========================================================================

    void RecordPendingWillingness(const std::unordered_map<uint32_t, ActorWillingness>& entries) {
        if (entries.empty()) return;
        std::lock_guard<std::recursive_mutex> lock(_mutex);
        const auto now = std::chrono::steady_clock::now();
        PruneExpiredPendingWillingnessUnlocked(now);
        for (const auto& [fid, w] : entries) {
            if (fid == 0) continue;
            _pendingWillingness[fid] = PendingWillingnessEntry{w, now};
        }
    }

    void ClearPendingWillingnessForActors(const std::vector<uint32_t>& formIDs) {
        if (formIDs.empty()) return;
        std::lock_guard<std::recursive_mutex> lock(_mutex);
        ClearPendingWillingnessForActorsUnlocked(formIDs);
    }

    void ClearPendingWillingnessForActors(const std::vector<RE::Actor*>& actors) {
        std::vector<uint32_t> fids;
        fids.reserve(actors.size());
        for (RE::Actor* a : actors) {
            if (a) fids.push_back(static_cast<uint32_t>(a->GetFormID()));
        }
        ClearPendingWillingnessForActors(fids);
    }

    void ApplyPendingWillingnessToThread(int threadID) {
        std::lock_guard<std::recursive_mutex> lock(_mutex);
        auto it = _threads.find(threadID);
        if (it == _threads.end()) return;
        auto& state = it->second;
        auto resolved = ResolvePendingWillingnessUnlocked(
            state.mainActors, state.secondaryActors, state.intent, /*onlyFreshPending=*/true);
        for (const auto& [fid, w] : resolved) {
            state.actorWillingness[fid] = w;
        }
        NormalizeThreadWillingnessUnlocked(state);
        ClearPendingWillingnessForActorsUnlocked(state.actors.formIDs);
    }

    ActorWillingness GetActorWillingnessForActor(int threadID, uint32_t formID) const {
        if (formID == 0) return {};
        std::lock_guard<std::recursive_mutex> lock(_mutex);
        auto it = _threads.find(threadID);
        if (it == _threads.end()) return {};
        const auto& state = it->second;
        auto wit = state.actorWillingness.find(formID);
        ActorWillingness res = (wit != state.actorWillingness.end()) ? wit->second : ActorWillingness{};
        if (state.intent == Intent::Aggressive && IsActorInList(state.secondaryActors, formID)) {
            res.stance = WillingnessStance::Forced;
            return res;
        }
        auto* player = RE::PlayerCharacter::GetSingleton();
        if (player && player->GetFormID() == formID) {
            res.stance = WillingnessStance::Player;
        }
        return res;
    }

    ThreadWillingnessSummary BuildWillingnessSummary(int threadID) const {
        std::lock_guard<std::recursive_mutex> lock(_mutex);
        ThreadWillingnessSummary summary;
        auto it = _threads.find(threadID);
        if (it == _threads.end()) return summary;
        return BuildWillingnessSummaryUnlocked(it->second);
    }

    // Attempts to claim the mid-thread willingness re-evaluation slot for `threadID`.
    // Returns false if the thread is not an active consensual Sexual/Dance thread,
    // is undressing, already has an eval in flight, or is within `cooldownSeconds`.
    bool TryBeginWillingnessEval(int threadID, int cooldownSeconds = 20) {
        std::lock_guard<std::recursive_mutex> lock(_mutex);
        auto it = _threads.find(threadID);
        if (it == _threads.end()) return false;
        auto& state = it->second;
        if (state.phase != ThreadPhase::Active || !state.isOStimNet || state.isUndressing) return false;
        if (state.threadType != ThreadType::Sexual && state.threadType != ThreadType::Dance) return false;
        if (state.intent == Intent::Aggressive) return false;
        if (state.willingnessEvalInFlight) return false;

        const auto now = std::chrono::steady_clock::now();
        if (cooldownSeconds > 0 && state.lastWillingnessEvalAt.time_since_epoch().count() > 0) {
            const auto elapsed = std::chrono::duration_cast<std::chrono::seconds>(now - state.lastWillingnessEvalAt).count();
            if (elapsed < cooldownSeconds) return false;
        }

        state.willingnessEvalInFlight = true;
        state.lastWillingnessEvalAt   = now;
        return true;
    }

    void FinishWillingnessEval(int threadID) {
        std::lock_guard<std::recursive_mutex> lock(_mutex);
        auto it = _threads.find(threadID);
        if (it == _threads.end()) return;
        it->second.willingnessEvalInFlight = false;
        it->second.lastWillingnessEvalAt   = std::chrono::steady_clock::now();
    }

    // Updates an NPC's willingness stance mid-thread using hysteresis so borderline scores
    // around 0.50 don't flap back and forth:
    //   - Neutral -> Enthusiastic when noul >= kMidThreadWarmUpThreshold (0.65)
    //   - Enthusiastic -> Neutral when noul <= kMidThreadPullBackThreshold (0.35)
    //   - Unknown -> Enthusiastic if noul >= 0.50, else Neutral
    // Returns true if the stance actually changed.
    bool UpdateActorWillingnessMidThread(
        int threadID,
        uint32_t formID,
        double noulScore,
        WillingnessStance& outOldStance,
        WillingnessStance& outNewStance) {
        outOldStance = WillingnessStance::Unknown;
        outNewStance = WillingnessStance::Unknown;
        if (formID == 0) return false;
        std::lock_guard<std::recursive_mutex> lock(_mutex);
        auto it = _threads.find(threadID);
        if (it == _threads.end()) return false;
        auto& state = it->second;
        if (state.phase != ThreadPhase::Active || state.intent == Intent::Aggressive) return false;

        auto* player = RE::PlayerCharacter::GetSingleton();
        if (player && static_cast<uint32_t>(player->GetFormID()) == formID) return false;

        auto& entry = state.actorWillingness[formID];
        outOldStance = entry.stance;
        WillingnessStance next = entry.stance;
        if (entry.stance == WillingnessStance::Neutral) {
            if (noulScore >= kMidThreadWarmUpThreshold) {
                next = WillingnessStance::Enthusiastic;
            }
        } else if (entry.stance == WillingnessStance::Enthusiastic) {
            if (noulScore <= kMidThreadPullBackThreshold) {
                next = WillingnessStance::Neutral;
            }
        } else if (entry.stance == WillingnessStance::Unknown) {
            next = (noulScore >= kWillingnessPassThreshold)
                ? WillingnessStance::Enthusiastic
                : WillingnessStance::Neutral;
        }
        entry.score  = noulScore;
        entry.stance = next;
        outNewStance = next;
        return outOldStance != outNewStance;
    }

    ThreadType ConsumeContinuationEscalatedFrom(int threadID) {
        std::lock_guard<std::recursive_mutex> lock(_mutex);
        auto it = _threads.find(threadID);
        if (it == _threads.end()) return ThreadType::Unset;
        ThreadType from = it->second.lastEscalatedFrom;
        it->second.lastEscalatedFrom = ThreadType::Unset;
        return from;
    }

    bool HasContinuationOverride(int threadID) const {
        std::lock_guard<std::recursive_mutex> lock(_mutex);
        auto it = _threads.find(threadID);
        return it != _threads.end() && !it->second.overrideMainActors.empty();
    }

    void SetOStimNet(int threadID, bool value) {
        std::lock_guard<std::recursive_mutex> lock(_mutex);
        SKSE::log::info("ThreadRegistry: thread {} SetOStimNet -> {}", threadID, value);
        _threads[threadID].isOStimNet = value;
    }

    bool IsOStimNet(int threadID) const {
        std::lock_guard<std::recursive_mutex> lock(_mutex);
        auto it = _threads.find(threadID);
        return it != _threads.end() && it->second.isOStimNet;
    }

    // =========================================================================
    // Pullout mechanics
    // =========================================================================

    void SetPulloutDecision(int threadID, PulloutDecision decision) {
        std::lock_guard<std::recursive_mutex> lock(_mutex);
        SKSE::log::info("ThreadRegistry: thread {} SetPulloutDecision -> {}", threadID, PulloutDecisionToString(decision));
        _threads[threadID].pulloutDecision = decision;
    }

    PulloutDecision GetPulloutDecision(int threadID) const {
        std::lock_guard<std::recursive_mutex> lock(_mutex);
        auto it = _threads.find(threadID);
        return it != _threads.end() ? it->second.pulloutDecision : PulloutDecision::Undecided;
    }

    void SetPulloutStallActive(int threadID, bool active) {
        std::lock_guard<std::recursive_mutex> lock(_mutex);
        auto& state = _threads[threadID];
        state.pulloutStallActive = active;
        if (active) {
            state.pulloutStallStartTime = std::chrono::steady_clock::now();
        }
        SKSE::log::info("ThreadRegistry: thread {} SetPulloutStallActive -> {}", threadID, active);
    }

    bool IsPulloutStallActive(int threadID) const {
        std::lock_guard<std::recursive_mutex> lock(_mutex);
        auto it = _threads.find(threadID);
        return it != _threads.end() && it->second.pulloutStallActive;
    }

    void SetPulloutEvaluationPending(int threadID, bool pending) {
        std::lock_guard<std::recursive_mutex> lock(_mutex);
        _threads[threadID].pulloutEvaluationPending = pending;
    }

    bool IsPulloutEvaluationPending(int threadID) const {
        std::lock_guard<std::recursive_mutex> lock(_mutex);
        auto it = _threads.find(threadID);
        return it != _threads.end() && it->second.pulloutEvaluationPending;
    }

    void SetPulloutEvaluatedForCycle(int threadID, bool evaluated) {
        std::lock_guard<std::recursive_mutex> lock(_mutex);
        _threads[threadID].pulloutEvaluatedForCycle = evaluated;
    }

    bool IsPulloutEvaluatedForCycle(int threadID) const {
        std::lock_guard<std::recursive_mutex> lock(_mutex);
        auto it = _threads.find(threadID);
        return it != _threads.end() && it->second.pulloutEvaluatedForCycle;
    }

    void SetPulloutCueFired(int threadID, bool fired) {
        std::lock_guard<std::recursive_mutex> lock(_mutex);
        _threads[threadID].pulloutCueFired = fired;
    }

    bool HasPulloutCueFired(int threadID) const {
        std::lock_guard<std::recursive_mutex> lock(_mutex);
        auto it = _threads.find(threadID);
        return it != _threads.end() && it->second.pulloutCueFired;
    }

    std::chrono::steady_clock::time_point GetPulloutStallStartTime(int threadID) const {
        std::lock_guard<std::recursive_mutex> lock(_mutex);
        auto it = _threads.find(threadID);
        return it != _threads.end() ? it->second.pulloutStallStartTime : std::chrono::steady_clock::time_point{};
    }


    void SetMainActors(int threadID, std::vector<RE::Actor*> actors) {
        SKSE::log::info("ThreadRegistry: thread {} SetMainActors count={}", threadID, actors.size());
        for (auto* a : actors)
            SKSE::log::info("ThreadRegistry: thread {} SetMainActors actor 0x{:08X} ('{}')",
                threadID, a ? a->GetFormID() : 0,
                (a && a->GetDisplayFullName()) ? a->GetDisplayFullName() : "(null)");
        std::lock_guard<std::recursive_mutex> lock(_mutex);
        _threads[threadID].mainActors = std::move(actors);
    }

    std::vector<RE::Actor*> GetMainActors(int threadID) const {
        std::lock_guard<std::recursive_mutex> lock(_mutex);
        auto it = _threads.find(threadID);
        return it != _threads.end() ? it->second.mainActors : std::vector<RE::Actor*>{};
    }

    void SetSecondaryActors(int threadID, std::vector<RE::Actor*> actors) {
        SKSE::log::info("ThreadRegistry: thread {} SetSecondaryActors count={}", threadID, actors.size());
        for (auto* a : actors)
            SKSE::log::info("ThreadRegistry: thread {} SetSecondaryActors actor 0x{:08X} ('{}')",
                threadID, a ? a->GetFormID() : 0,
                (a && a->GetDisplayFullName()) ? a->GetDisplayFullName() : "(null)");
        std::lock_guard<std::recursive_mutex> lock(_mutex);
        _threads[threadID].secondaryActors = std::move(actors);
    }

    std::vector<RE::Actor*> GetSecondaryActors(int threadID) const {
        std::lock_guard<std::recursive_mutex> lock(_mutex);
        auto it = _threads.find(threadID);
        return it != _threads.end() ? it->second.secondaryActors : std::vector<RE::Actor*>{};
    }

    std::string GetFormattedMainActorNames(int threadID) const {
        const auto actors = GetMainActors(threadID);
        SKSE::log::debug("ThreadRegistry: thread {} GetFormattedMainActorNames: {} actor(s) stored",
            threadID, actors.size());
        std::string formatted = FormatActorNames(actors);
        SKSE::log::debug("ThreadRegistry: thread {} GetFormattedMainActorNames -> '{}'", threadID, formatted);
        return formatted;
    }

    std::string GetFormattedSecondaryActorNames(int threadID) const {
        return FormatActorNames(GetSecondaryActors(threadID));
    }

    // =========================================================================
    // Spectator state — game-thread only
    // Spectators are stored per-thread; _alreadyNotified is a global scan-dedup
    // set so the periodic scan doesn't re-add a spectator that was manually added.
    // =========================================================================

    struct SpectatorInfo { RE::FormID targetID; int threadID; };

    // Stores a spectator assignment and marks them as notified so the scan skips them.
    void AddSpectator(int threadID, RE::FormID spectatorID, RE::FormID targetID) {
        std::lock_guard<std::recursive_mutex> lock(_mutex);
        _threads[threadID].spectators[spectatorID] = targetID;
        _alreadyNotified.insert(spectatorID);
    }

    // Marks an actor as externally suppressed from spectator recruitment/actions
    // under the given sourceTag (ref-counted per tag so independent mods never collide).
    void SuppressSpectator(RE::FormID actorID, const std::string& sourceTag = "") {
        if (actorID == 0) return;
        std::lock_guard<std::recursive_mutex> lock(_mutex);
        _suppressedSpectators[actorID].insert(sourceTag.empty() ? "default" : sourceTag);
    }

    // Releases external spectator suppression for an actor (specific sourceTag, or all tags if empty).
    void ReleaseSpectator(RE::FormID actorID, const std::string& sourceTag = "") {
        if (actorID == 0) return;
        std::lock_guard<std::recursive_mutex> lock(_mutex);
        auto it = _suppressedSpectators.find(actorID);
        if (it == _suppressedSpectators.end()) return;
        if (sourceTag.empty()) {
            _suppressedSpectators.erase(it);
        } else {
            it->second.erase(sourceTag);
            if (it->second.empty()) {
                _suppressedSpectators.erase(it);
            }
        }
    }

    bool IsSpectatorSuppressed(RE::FormID actorID) const {
        if (actorID == 0) return false;
        std::lock_guard<std::recursive_mutex> lock(_mutex);
        auto it = _suppressedSpectators.find(actorID);
        return it != _suppressedSpectators.end() && !it->second.empty();
    }

    // Removes a spectator from whichever thread they're assigned to.
    // Returns {targetID, threadID} if found, {0, -1} if not tracked.
    SpectatorInfo RemoveSpectator(RE::FormID spectatorID) {
        std::lock_guard<std::recursive_mutex> lock(_mutex);
        _alreadyNotified.erase(spectatorID);
        for (auto& [tid, state] : _threads) {
            auto it = state.spectators.find(spectatorID);
            if (it != state.spectators.end()) {
                SpectatorInfo info{it->second, tid};
                state.spectators.erase(it);
                return info;
            }
        }
        return {0, -1};
    }

    // Removes all spectators for a thread and returns them as {spectatorID, targetID} pairs.
    // Also removes each from _alreadyNotified so they can be re-detected by the scan.
    std::vector<std::pair<RE::FormID, RE::FormID>> TakeSpectators(int threadID) {
        std::lock_guard<std::recursive_mutex> lock(_mutex);
        auto it = _threads.find(threadID);
        if (it == _threads.end()) return {};
        std::vector<std::pair<RE::FormID, RE::FormID>> result;
        for (const auto& [specID, targetID] : it->second.spectators) {
            _alreadyNotified.erase(specID);
            result.emplace_back(specID, targetID);
        }
        it->second.spectators.clear();
        return result;
    }

    // Continuation (join/swap): carries spectators over from oldThreadID to newThreadID
    // (works for same-ID restarts too). Spectators that are now participants of the new
    // thread are dropped and returned as {spectatorID, targetID} so the caller can fire
    // remove-spectator events for them. _alreadyNotified is kept for carried-over spectators.
    std::vector<std::pair<RE::FormID, RE::FormID>> TransferSpectatorsForContinuation(
            int oldThreadID, int newThreadID, const std::vector<uint32_t>& newParticipantIDs) {
        std::lock_guard<std::recursive_mutex> lock(_mutex);
        std::vector<std::pair<RE::FormID, RE::FormID>> dropped;
        auto oldIt = _threads.find(oldThreadID);
        if (oldIt == _threads.end()) return dropped;

        auto moved = std::move(oldIt->second.spectators);
        oldIt->second.spectators.clear();

        std::unordered_set<uint32_t> participants(newParticipantIDs.begin(), newParticipantIDs.end());
        auto& dst = _threads[newThreadID].spectators;
        for (const auto& [specID, targetID] : moved) {
            if (participants.count(specID) || (targetID != 0 && !participants.count(targetID))) {
                _alreadyNotified.erase(specID);
                dropped.emplace_back(specID, targetID);
            } else {
                dst[specID] = targetID;
            }
        }
        return dropped;
    }

    RE::FormID GetSpectatorTargetFormID(RE::FormID spectatorID) const {
        std::lock_guard<std::recursive_mutex> lock(_mutex);
        for (const auto& [tid, state] : _threads) {
            auto it = state.spectators.find(spectatorID);
            if (it != state.spectators.end()) return it->second;
        }
        return 0;
    }

    int GetSpectatorThreadID(RE::FormID spectatorID) const {
        std::lock_guard<std::recursive_mutex> lock(_mutex);
        for (const auto& [tid, state] : _threads) {
            if (state.spectators.count(spectatorID)) return tid;
        }
        return -1;
    }

    std::vector<RE::FormID> GetSpectatorFormIDs(int threadID) const {
        std::lock_guard<std::recursive_mutex> lock(_mutex);
        auto it = _threads.find(threadID);
        if (it == _threads.end()) return {};
        std::vector<RE::FormID> result;
        for (const auto& [specID, targetID] : it->second.spectators)
            result.push_back(specID);
        return result;
    }

    // Returns all tracked spectator FormIDs (across all threads) for scan pruning.
    std::vector<RE::FormID> GetAllTrackedSpectatorIDs() const {
        std::lock_guard<std::recursive_mutex> lock(_mutex);
        return std::vector<RE::FormID>(_alreadyNotified.begin(), _alreadyNotified.end());
    }

    bool IsSpectatorAlreadyNotified(RE::FormID spectatorID) const {
        std::lock_guard<std::recursive_mutex> lock(_mutex);
        return _alreadyNotified.count(spectatorID) > 0;
    }

    // Clears all spectator state across all threads (called on Stop/Reset).
    void ClearAllSpectators() {
        std::lock_guard<std::recursive_mutex> lock(_mutex);
        for (auto& [tid, state] : _threads)
            state.spectators.clear();
        _alreadyNotified.clear();
    }


    // =========================================================================
    // Lifecycle
    // =========================================================================

    // Called from HandleStart when a continuation is detected.  Copies intent,
    // sexual, isOStimNet, mainActors, and currentPosition from the old thread to
    // the new thread; appends newly-joined actors to secondaryActors; sets the new
    // thread's phase to Active.  Description is always computed live from the
    // OStim API and never stored.
    //
    // Three cases:
    //   override present  — actor-add path; applies LLM override for both same-ID
    //                       (player thread) and different-ID continuations.
    //   no override, different IDs — actor-swap path; copies state from old thread.
    //   no override, same ID       — same-ID restart; state is preserved in place,
    //                               joiner detection appends new actors.
    //
    // preUpdateOldFormIDs: FormIDs of the old thread captured BEFORE
    // FetchAndStoreActors overwrote the store (required for same-ID restarts).
    void CopyStateForContinuation(int oldThreadID, int newThreadID,
                                  const std::vector<uint32_t>& preUpdateOldFormIDs = {}) {
        std::lock_guard<std::recursive_mutex> lock(_mutex);
        SKSE::log::info("ThreadRegistry: CopyStateForContinuation old={} new={}", oldThreadID, newThreadID);
        auto oldIt = _threads.find(oldThreadID);
        if (oldIt == _threads.end()) {
            SKSE::log::warn("ThreadRegistry: CopyStateForContinuation old thread {} not found", oldThreadID);
            return;
        }
        const ThreadState& old = oldIt->second;
        ThreadState& nw        = _threads[newThreadID];

        // Check whether Papyrus pre-set override actors or threadType (actor-add or escalation path).
        // Overrides are set on oldThreadID before stopping it, so read from `old`!
        const bool hasOverride = !old.overrideMainActors.empty() || old.overrideThreadType != ThreadType::Unset;
        const ThreadType prevType = old.threadType;
        const ThreadType nextOverrideType = old.overrideThreadType;
        nw.lastEscalatedFrom = ThreadType::Unset;

        if (hasOverride) {
            nw.intent           = old.overrideIntent != Intent::Unset ? old.overrideIntent : old.intent;
            nw.intentHasBeenSet = true;
            if (nextOverrideType != ThreadType::Unset) {
                nw.threadType = nextOverrideType;
            } else if (oldThreadID != newThreadID) {
                nw.threadType = old.threadType;
            }
            if (oldThreadID != newThreadID) {
                nw.isOStimNet = old.isOStimNet;
            }
            if (prevType != ThreadType::Sexual && nw.threadType == ThreadType::Sexual) {
                nw.lastEscalatedFrom = (prevType == ThreadType::Unset) ? ThreadType::Care : prevType;
            }
            if (!old.overrideMainActors.empty()) {
                nw.mainActors      = old.overrideMainActors;
                nw.secondaryActors = old.overrideSecondaryActors;
            } else if (oldThreadID != newThreadID) {
                nw.mainActors      = old.mainActors;
                nw.secondaryActors = old.secondaryActors;
            }
            SKSE::log::info("ThreadRegistry: CopyStateForContinuation (override{}) intent={} threadType={} escalatedFrom={} isOStimNet={}",
                oldThreadID == newThreadID ? " same-ID" : "",
                IntentToString(nw.intent),
                ThreadTypeToString(nw.threadType),
                ThreadTypeToString(nw.lastEscalatedFrom),
                nw.isOStimNet);
            SKSE::log::info("ThreadRegistry: CopyStateForContinuation (override) mainActors={}", FormatActorNames(nw.mainActors));
            SKSE::log::info("ThreadRegistry: CopyStateForContinuation (override) secondaryActors={}", FormatActorNames(nw.secondaryActors));
        } else if (oldThreadID != newThreadID) {
            // Swap path (different IDs, no override): copy state from old thread.
            nw.intent              = old.intent;
            nw.intentHasBeenSet    = old.intentHasBeenSet;
            nw.threadType          = old.threadType;
            nw.isOStimNet          = old.isOStimNet;
            nw.mainActors          = old.mainActors;
            nw.currentPosition     = old.currentPosition;
            SKSE::log::info("ThreadRegistry: CopyStateForContinuation (swap) intent={} threadType={} isOStimNet={} position='{}'",
                IntentToString(nw.intent),
                ThreadTypeToString(nw.threadType),
                nw.isOStimNet,
                nw.currentPosition);
            SKSE::log::info("ThreadRegistry: CopyStateForContinuation (swap) mainActors={}", FormatActorNames(nw.mainActors));
        } else {
            SKSE::log::info("ThreadRegistry: CopyStateForContinuation same-ID restart, no override, checking for joiners");
        }

        // Copy undressing state & encounter timeline — continuation always inherits predecessor's history.
        nw.isUndressing = (nw.lastEscalatedFrom != ThreadType::Unset) ? false : old.isUndressing;
        const auto savedOverrideWillingness = old.overrideWillingness;
        if (oldThreadID != newThreadID) {
            nw.actorWillingness       = old.actorWillingness;
            nw.playerCrimeGoldAtStart = old.playerCrimeGoldAtStart;
            nw.crimeGoldSnapshotted   = old.crimeGoldSnapshotted;
            nw.lastSceneID            = old.lastSceneID;
            nw.lastSceneDescription   = old.lastSceneDescription;
            nw.lastPaceTier           = old.lastPaceTier;
            nw.timeline               = old.timeline;
            nw.visitedSceneIDs        = old.visitedSceneIDs;
            nw.pendingContextNote     = old.pendingContextNote;
            nw.transitionGen          = old.transitionGen + 1;
            nw.lastCommentAt          = old.lastCommentAt;
            nw.lastWillingnessEvalAt  = old.lastWillingnessEvalAt;
            nw.capturedPhysicalTraits = old.capturedPhysicalTraits;
        } else {
            ++nw.transitionGen;
        }
        nw.willingnessEvalInFlight = false;
        for (const auto& [fid, w] : savedOverrideWillingness) {
            nw.actorWillingness[fid] = w;
        }
        {
            std::unordered_set<uint32_t> activeFids(nw.actors.formIDs.begin(), nw.actors.formIDs.end());
            if (!activeFids.empty()) {
                for (auto wit = nw.actorWillingness.begin(); wit != nw.actorWillingness.end();) {
                    if (!activeFids.count(wit->first)) {
                        wit = nw.actorWillingness.erase(wit);
                    } else {
                        ++wit;
                    }
                }
            }
        }
        ClearPendingWillingnessForActorsUnlocked(nw.actors.formIDs);

        // Clear override fields and consumed continuation marker — for same-ID
        // continuations oldIt and nw reference the same entry, so clearing
        // after all reads prevents continuation = true from sticking until the
        // real thread end.
        oldIt->second.continuation = false;
        oldIt->second.overrideIntent = Intent::Unset;
        oldIt->second.overrideThreadType = ThreadType::Unset;
        oldIt->second.overrideMainActors.clear();
        oldIt->second.overrideSecondaryActors.clear();
        oldIt->second.overrideWillingness.clear();
        nw.continuation            = false;
        nw.overrideIntent          = Intent::Unset;
        nw.overrideThreadType      = ThreadType::Unset;
        nw.overrideMainActors.clear();
        nw.overrideSecondaryActors.clear();
        nw.overrideWillingness.clear();
        nw.pulloutStallActive       = false;
        nw.pulloutEvaluationPending = false;
        nw.pulloutEvaluatedForCycle = false;
        nw.pulloutCueFired          = false;

        // Continuation threads are considered Active immediately.
        nw.phase = ThreadPhase::Active;

        // For the override (add) path, secondaryActors were already set above.
        // For swap and same-ID paths, run the joiner-detection loop as before.
        if (!hasOverride) {
            // Build old FormID set.
            std::unordered_set<uint32_t> oldFormIDs;
            if (!preUpdateOldFormIDs.empty()) {
                for (uint32_t fid : preUpdateOldFormIDs) {
                    SKSE::log::info("ThreadRegistry: CopyStateForContinuation old actor FormID {:08X}", fid);
                    oldFormIDs.insert(fid);
                }
            } else {
                for (auto* a : old.actors.ptrs) {
                    SKSE::log::info("ThreadRegistry: CopyStateForContinuation old actor {} ({:08X})",
                        GetActorDisplayName(a), a ? a->GetFormID() : 0);
                    if (a) oldFormIDs.insert(a->GetFormID());
                }
            }

            // Build current FormID set so actors removed during continuation are pruned.
            std::unordered_set<uint32_t> newFormIDs;
            for (auto* a : nw.actors.ptrs) {
                if (a) newFormIDs.insert(a->GetFormID());
            }

            // Prune departed actors from mainActors.
            nw.mainActors.erase(
                std::remove_if(nw.mainActors.begin(), nw.mainActors.end(),
                               [&newFormIDs](RE::Actor* a) { return !a || !newFormIDs.count(a->GetFormID()); }),
                nw.mainActors.end());

            // secondaryActors = remaining inherited + newly joined actors.
            std::vector<RE::Actor*> secondary;
            for (auto* a : old.secondaryActors) {
                if (a && newFormIDs.count(a->GetFormID())) {
                    secondary.push_back(a);
                }
            }
            for (auto* a : nw.actors.ptrs) {
                SKSE::log::info("ThreadRegistry: CopyStateForContinuation checking actor {} ({:08X}) for joiner status",
                    GetActorDisplayName(a), a ? a->GetFormID() : 0);
                if (a && !oldFormIDs.count(a->GetFormID())) {
                    SKSE::log::info("ThreadRegistry: CopyStateForContinuation new joiner: {} ({:08X})",
                        GetActorDisplayName(a), a->GetFormID());
                    secondary.push_back(a);
                }
            }
            nw.secondaryActors = std::move(secondary);
            // If all previous mainActors departed (e.g. HotSwap remove), promote a remaining
            // participant so mainActorNames is never blank in prompts or event logs.
            if (nw.mainActors.empty()) {
                if (!nw.secondaryActors.empty()) {
                    nw.mainActors.push_back(nw.secondaryActors.front());
                    nw.secondaryActors.erase(nw.secondaryActors.begin());
                } else {
                    for (auto* a : nw.actors.ptrs) {
                        if (a) {
                            nw.mainActors.push_back(a);
                            break;
                        }
                    }
                }
            }
            if (nw.secondaryActors.empty() && nw.mainActors.size() > 1) {
                nw.secondaryActors.push_back(nw.mainActors.back());
                nw.mainActors.pop_back();
            }
            nw.pulloutDecision = old.pulloutDecision;
            SKSE::log::info("ThreadRegistry: CopyStateForContinuation mainActors={} secondaryActors={} pulloutDecision={}",
                FormatActorNames(nw.mainActors), FormatActorNames(nw.secondaryActors),
                PulloutDecisionToString(nw.pulloutDecision));
        }
        NormalizeThreadWillingnessUnlocked(nw);
    }

    // Resets stale per-run metadata on an existing threadID entry when a
    // genuine new start reuses an ID whose prior entry lingered in Ended.
    // Preserves newly fetched actors/phase/pendingSince and spectators.
    void ResetStaleStateForNewStart(int threadID) {
        std::lock_guard<std::recursive_mutex> lock(_mutex);
        auto it = _threads.find(threadID);
        if (it == _threads.end() || it->second.phase == ThreadPhase::Claiming) {
            return;
        }
        auto& state                    = it->second;
        state.continuation             = false;
        state.intent                   = Intent::Unset;
        state.intentHasBeenSet         = false;
        state.threadType               = ThreadType::Unset;
        state.isUndressing             = false;
        state.isOStimNet               = false;
        state.mainActors.clear();
        state.secondaryActors.clear();
        state.actorWillingness.clear();
        state.overrideIntent           = Intent::Unset;
        state.overrideThreadType       = ThreadType::Unset;
        state.lastEscalatedFrom        = ThreadType::Unset;
        state.overrideMainActors.clear();
        state.overrideSecondaryActors.clear();
        state.overrideWillingness.clear();
        state.currentPosition.clear();
        state.currentSpeed             = -1;
        state.pulloutDecision          = PulloutDecision::Undecided;
        state.pulloutStallActive       = false;
        state.pulloutEvaluationPending = false;
        state.pulloutEvaluatedForCycle = false;
        state.pulloutCueFired          = false;
        state.playerCrimeGoldAtStart   = GetTotalPlayerCrimeGold();
        state.crimeGoldSnapshotted     = true;
        state.lastSceneID.clear();
        state.lastSceneDescription.clear();
        state.lastPaceTier.clear();
        state.timeline.clear();
        state.visitedSceneIDs.clear();
        state.pendingContextNote.clear();
        state.capturedPhysicalTraits.clear();
        ++state.transitionGen;
        state.lastCommentAt            = {};
        state.lastWillingnessEvalAt    = {};
        state.willingnessEvalInFlight  = false;
    }

    // =========================================================================
    // Encounter timeline, transition generation, cooldown & transient cues
    // =========================================================================

    void RecordInitialScene(int threadID,
                            const std::string& sceneID,
                            const std::string& baseDesc,
                            const std::string& paceTier) {
        std::lock_guard<std::recursive_mutex> lock(_mutex);
        auto& state                = _threads[threadID];
        state.lastSceneID          = sceneID;
        state.lastSceneDescription = baseDesc;
        state.lastPaceTier         = paceTier;
        state.timeline.clear();
        state.visitedSceneIDs.clear();
        RecordVisitedSceneUnlocked(state.visitedSceneIDs, sceneID);
        state.pendingContextNote.clear();
        state.capturedPhysicalTraits.clear();
        ++state.transitionGen;
        if (!baseDesc.empty()) {
            std::string paceNote = (paceTier == "slow" || paceTier == "fast") ? ("pace: " + paceTier) : "";
            state.timeline.push_back(TimelineEntry{
                TimelineEntryKind::Start, sceneID, baseDesc, std::move(paceNote)});
        }
    }

    SceneTransitionRecord RecordSceneTransition(int threadID,
                                                const std::string& sceneID,
                                                const std::string& baseDesc,
                                                const std::string& paceTier) {
        std::lock_guard<std::recursive_mutex> lock(_mutex);
        auto it = _threads.find(threadID);
        if (it == _threads.end()) return {};
        auto& state = it->second;
        SceneTransitionRecord rec;
        rec.prevSceneID         = state.lastSceneID;
        rec.prevDescription     = state.lastSceneDescription;
        rec.currDescription     = baseDesc;
        rec.consumedContextNote = std::move(state.pendingContextNote);
        state.pendingContextNote.clear();
        rec.sceneChanged        = (rec.prevSceneID != sceneID) || (rec.prevDescription != baseDesc);

        state.lastSceneID          = sceneID;
        state.lastSceneDescription = baseDesc;
        state.lastPaceTier         = paceTier;
        RecordVisitedSceneUnlocked(state.visitedSceneIDs, sceneID);
        if (rec.sceneChanged || !rec.consumedContextNote.empty()) {
            rec.generation = ++state.transitionGen;
        } else {
            rec.generation = state.transitionGen;
        }

        if (!baseDesc.empty()) {
            bool isDuplicateLastScene = false;
            for (auto rit = state.timeline.rbegin(); rit != state.timeline.rend(); ++rit) {
                if (rit->kind == TimelineEntryKind::Scene || rit->kind == TimelineEntryKind::Start) {
                    if ((!sceneID.empty() && rit->sceneID == sceneID) || rit->text == baseDesc) {
                        isDuplicateLastScene = true;
                    }
                    break;
                }
            }
            if (!isDuplicateLastScene) {
                AppendTimelineEntryBounded(state.timeline, TimelineEntry{
                    TimelineEntryKind::Scene,
                    sceneID,
                    baseDesc,
                    (paceTier == "slow" || paceTier == "fast") ? ("pace: " + paceTier) : ""});
            }
        }
        return rec;
    }

    SceneTransitionRecord RecordContinuationTransition(int threadID,
                                                       const std::string& joinSummary,
                                                       const std::string& newSceneID,
                                                       const std::string& newBaseDesc,
                                                       const std::string& paceTier) {
        std::lock_guard<std::recursive_mutex> lock(_mutex);
        auto it = _threads.find(threadID);
        if (it == _threads.end()) return {};
        auto& state = it->second;
        SceneTransitionRecord rec;
        rec.prevSceneID         = state.lastSceneID;
        rec.prevDescription     = state.lastSceneDescription;
        rec.currDescription     = newBaseDesc;
        rec.consumedContextNote = joinSummary;
        if (!state.pendingContextNote.empty()) {
            if (!rec.consumedContextNote.empty()) rec.consumedContextNote += " ";
            rec.consumedContextNote += state.pendingContextNote;
            state.pendingContextNote.clear();
        }
        rec.sceneChanged           = true;
        state.lastSceneID          = newSceneID;
        state.lastSceneDescription = newBaseDesc;
        state.lastPaceTier         = paceTier;
        RecordVisitedSceneUnlocked(state.visitedSceneIDs, newSceneID);
        rec.generation             = ++state.transitionGen;

        if (!joinSummary.empty()) {
            AppendTimelineEntryBounded(state.timeline, TimelineEntry{
                TimelineEntryKind::Continuation, "", joinSummary, ""});
        }
        if (!newBaseDesc.empty()) {
            AppendTimelineEntryBounded(state.timeline, TimelineEntry{
                TimelineEntryKind::Scene,
                newSceneID,
                newBaseDesc,
                (paceTier == "slow" || paceTier == "fast") ? ("pace: " + paceTier) : ""});
        }
        return rec;
    }

    // Updates pace annotation on the latest Scene/Start timeline entry in-place.
    // Returns true if the pace tier or direction represents a meaningful change.
    bool AnnotateCurrentScenePace(int threadID,
                                  const std::string& paceTier,
                                  const std::string& direction) {
        std::lock_guard<std::recursive_mutex> lock(_mutex);
        auto it = _threads.find(threadID);
        if (it == _threads.end()) return false;
        auto& state = it->second;
        bool tierChanged = (!paceTier.empty() && paceTier != state.lastPaceTier);
        if (!paceTier.empty()) state.lastPaceTier = paceTier;

        std::string note = "pace " + direction;
        if (!paceTier.empty()) note += " (" + paceTier + ")";

        for (auto rit = state.timeline.rbegin(); rit != state.timeline.rend(); ++rit) {
            if (rit->kind == TimelineEntryKind::Scene || rit->kind == TimelineEntryKind::Start) {
                rit->paceAnnotation = note;
                break;
            }
        }
        return tierChanged || !direction.empty();
    }

    void AppendTimelineEvent(int threadID,
                             TimelineEntryKind kind,
                             const std::string& text,
                             const std::string& contextNoteForNextScene = "") {
        std::lock_guard<std::recursive_mutex> lock(_mutex);
        auto it = _threads.find(threadID);
        if (it == _threads.end()) return;
        auto& state = it->second;
        if (!text.empty()) {
            AppendTimelineEntryBounded(state.timeline, TimelineEntry{kind, "", text, ""});
        }
        if (!contextNoteForNextScene.empty()) {
            if (!state.pendingContextNote.empty()) state.pendingContextNote += " ";
            state.pendingContextNote += contextNoteForNextScene;
        }
    }

    std::string GetLastSceneID(int threadID) const {
        std::lock_guard<std::recursive_mutex> lock(_mutex);
        auto it = _threads.find(threadID);
        return it != _threads.end() ? it->second.lastSceneID : std::string{};
    }

    std::vector<std::string> GetVisitedSceneIDs(int threadID) const {
        std::lock_guard<std::recursive_mutex> lock(_mutex);
        auto it = _threads.find(threadID);
        return it != _threads.end() ? it->second.visitedSceneIDs : std::vector<std::string>{};
    }

    std::string GetLastSceneDescription(int threadID) const {
        std::lock_guard<std::recursive_mutex> lock(_mutex);
        auto it = _threads.find(threadID);
        return it != _threads.end() ? it->second.lastSceneDescription : std::string{};
    }

    uint64_t GetTransitionGeneration(int threadID) const {
        std::lock_guard<std::recursive_mutex> lock(_mutex);
        auto it = _threads.find(threadID);
        return it != _threads.end() ? it->second.transitionGen : 0;
    }

    uint64_t BumpTransitionGeneration(int threadID) {
        std::lock_guard<std::recursive_mutex> lock(_mutex);
        auto it = _threads.find(threadID);
        return it != _threads.end() ? ++it->second.transitionGen : 0;
    }

    bool TryConsumeCommentCooldown(int threadID, int cooldownSeconds) {
        std::lock_guard<std::recursive_mutex> lock(_mutex);
        auto it = _threads.find(threadID);
        if (it == _threads.end()) return false;
        auto now = std::chrono::steady_clock::now();
        if (cooldownSeconds > 0 && it->second.lastCommentAt.time_since_epoch().count() > 0) {
            auto elapsed = std::chrono::duration_cast<std::chrono::seconds>(now - it->second.lastCommentAt).count();
            if (elapsed < cooldownSeconds) {
                return false;
            }
        }
        it->second.lastCommentAt = now;
        return true;
    }

    void SetActiveCueForActor(RE::FormID speakerFormID,
                              RE::FormID targetFormID,
                              int threadID,
                              std::string type,
                              std::string cueText,
                              std::chrono::seconds ttl = std::chrono::seconds(15)) {
        if (speakerFormID == 0 || cueText.empty()) return;
        std::lock_guard<std::recursive_mutex> lock(_mutex);
        // Clear any prior non-interrupted cues on the same thread so only one speaker holds a cue per beat.
        if (threadID >= 0) {
            for (auto it = _actorCues.begin(); it != _actorCues.end();) {
                if (it->second.threadID == threadID && it->first != speakerFormID && it->second.type != "interrupted") {
                    it = _actorCues.erase(it);
                } else {
                    ++it;
                }
            }
        }
        _actorCues[speakerFormID] = TransientReactionCue{
            std::move(type),
            std::move(cueText),
            speakerFormID,
            targetFormID,
            threadID,
            std::chrono::steady_clock::now() + ttl};
    }

    std::optional<TransientReactionCue> GetActiveCueForActor(RE::FormID actorFormID) const {
        if (actorFormID == 0) return std::nullopt;
        std::lock_guard<std::recursive_mutex> lock(_mutex);
        auto it = _actorCues.find(actorFormID);
        if (it == _actorCues.end()) return std::nullopt;
        if (std::chrono::steady_clock::now() >= it->second.expiresAt) {
            _actorCues.erase(it);
            return std::nullopt;
        }
        return it->second;
    }

    void ConsumeCueForActor(RE::FormID actorFormID) {
        if (actorFormID == 0) return;
        std::lock_guard<std::recursive_mutex> lock(_mutex);
        _actorCues.erase(actorFormID);
    }

    void ClearNonInterruptedCuesForThread(int threadID) {
        std::lock_guard<std::recursive_mutex> lock(_mutex);
        for (auto it = _actorCues.begin(); it != _actorCues.end();) {
            if (it->second.threadID == threadID && it->second.type != "interrupted") {
                it = _actorCues.erase(it);
            } else {
                ++it;
            }
        }
    }

    void GetPhysicalTraitCaptureNeeds(int threadID,
                                      uint32_t formID,
                                      bool& needGenitals,
                                      bool& needBodyParts) const {
        needGenitals  = true;
        needBodyParts = true;
        if (formID == 0) {
            needGenitals  = false;
            needBodyParts = false;
            return;
        }
        std::lock_guard<std::recursive_mutex> lock(_mutex);
        auto it = _threads.find(threadID);
        if (it == _threads.end()) {
            needGenitals  = false;
            needBodyParts = false;
            return;
        }
        auto pit = it->second.capturedPhysicalTraits.find(formID);
        if (pit != it->second.capturedPhysicalTraits.end()) {
            needGenitals  = pit->second.genitalSize.empty();
            needBodyParts = !pit->second.bodyPartsChecked;
        }
    }

    void StoreCapturedGenitalSize(int threadID,
                                  uint32_t formID,
                                  const std::string& actorName,
                                  const std::string& sizeTier) {
        if (formID == 0 || sizeTier.empty()) return;
        std::lock_guard<std::recursive_mutex> lock(_mutex);
        auto it = _threads.find(threadID);
        if (it == _threads.end()) return;
        auto& entry = it->second.capturedPhysicalTraits[formID];
        if (entry.actorName.empty() && !actorName.empty()) entry.actorName = actorName;
        entry.genitalSize = sizeTier;
    }

    void StoreCapturedBodyParts(int threadID,
                                uint32_t formID,
                                const std::string& actorName,
                                const std::string& breastsTier,
                                const std::string& buttTier) {
        if (formID == 0) return;
        std::lock_guard<std::recursive_mutex> lock(_mutex);
        auto it = _threads.find(threadID);
        if (it == _threads.end()) return;
        auto& entry = it->second.capturedPhysicalTraits[formID];
        if (entry.actorName.empty() && !actorName.empty()) entry.actorName = actorName;
        entry.breastsTier      = breastsTier;
        entry.buttTier         = buttTier;
        entry.bodyPartsChecked = true;
    }

    EncounterStopSnapshot SnapshotForStop(int threadID,
                                          RE::Actor* speaker,
                                          bool skipTrigger,
                                          const std::string& interruptReason) const {
        std::lock_guard<std::recursive_mutex> lock(_mutex);
        EncounterStopSnapshot snap;
        snap.threadID        = threadID;
        snap.speakerFormID   = speaker ? speaker->GetFormID() : 0;
        snap.speakerName     = GetActorDisplayName(speaker, "");
        snap.skipTrigger     = skipTrigger;
        snap.interrupted     = !interruptReason.empty();
        snap.interruptReason = interruptReason;

        auto it = _threads.find(threadID);
        if (it != _threads.end()) {
            const auto& state          = it->second;
            snap.isOStimNet            = state.isOStimNet;
            snap.threadType            = state.threadType;
            snap.isSexual              = (state.threadType == ThreadType::Sexual);
            snap.intent                = state.intent;
            snap.actorFormIDs          = state.actors.formIDs;
            snap.actorNames            = FormatActorList(state.actors.names);
            snap.mainActorNames        = FormatActorNames(state.mainActors);
            snap.secondaryActorNames   = FormatActorNames(state.secondaryActors);
            snap.neutralActorNames     = BuildWillingnessSummaryUnlocked(state).neutralActorNames;
            snap.timeline              = state.timeline;
            snap.notablePhysicalTraits = FormatNotablePhysicalTraits(state);
            if (snap.mainActorNames.empty() && !state.actors.names.empty()) {
                snap.mainActorNames = state.actors.names[0];
            }
        }
        return snap;
    }

    // Call from HandleEnd to free all per-thread state.
    // Preserves any freshly confirmed incoming claim in _confirmedClaims for a
    // replacement thread reusing this threadID unless clearConfirmedClaim is true
    // or the confirmed claim belongs to the exact same token being cleared.
    void ClearThread(int threadID, bool clearConfirmedClaim = false) {
        std::lock_guard<std::recursive_mutex> lock(_mutex);
        ClearNonInterruptedCuesForThread(threadID);
        int clearedToken = -1;
        auto it = _threads.find(threadID);
        if (it != _threads.end()) {
            clearedToken = it->second.claimToken;
            if (clearedToken != -1) _claimRecords.erase(clearedToken);
            for (const auto& [specID, targetID] : it->second.spectators)
                _alreadyNotified.erase(specID);
            _threads.erase(it);
        }
        auto cit = _confirmedClaims.find(threadID);
        if (cit != _confirmedClaims.end() &&
            (clearConfirmedClaim || (clearedToken != -1 && cit->second.claimToken == clearedToken))) {
            _confirmedClaims.erase(cit);
        }
    }

    // Call from OStimEventListener::Reset() on game load to wipe all state.
    void ClearAll() {
        std::lock_guard<std::recursive_mutex> lock(_mutex);
        _threads.clear();
        _claimRecords.clear();
        _confirmedClaims.clear();
        _pendingWillingness.clear();
        _queuedStartEvents.clear();
        _alreadyNotified.clear();
        _suppressedSpectators.clear();
        _actorCues.clear();
    }

    struct DebugThreadSnapshot {
        int                        threadID                 = -1;
        ThreadPhase                phase                    = ThreadPhase::Pending;
        bool                       isOStimNet               = false;
        std::optional<bool>        sexual;
        ThreadType                 threadType               = ThreadType::Unset;
        Intent                     intent                   = Intent::Unset;
        bool                       intentHasBeenSet         = false;
        bool                       isUndressing             = false;
        bool                       continuation             = false;
        int32_t                    currentSpeed             = -1;
        std::string                currentPosition;
        std::string                lastSceneID;
        std::string                lastSceneDescription;
        std::string                lastPaceTier;
        PulloutDecision            pulloutDecision          = PulloutDecision::Undecided;
        bool                       pulloutStallActive       = false;
        bool                       pulloutEvaluationPending = false;
        bool                       pulloutEvaluatedForCycle = false;
        bool                       pulloutCueFired          = false;
        size_t                     spectatorCount           = 0;
        size_t                     visitedSceneCount        = 0;
        uint64_t                   transitionGen            = 0;
        std::vector<uint32_t>      actorFormIDs;
        std::vector<std::string>   actorNames;
        std::string                mainActorNames;
        std::string                secondaryActorNames;
        std::string                neutralActorNames;
        std::string                notablePhysicalTraits;
        std::vector<TimelineEntry> timeline;
    };

    struct DebugRegistryOverview {
        size_t                           pendingClaimCount = 0;
        size_t                           activeCueCount    = 0;
        std::vector<DebugThreadSnapshot> threads;
    };

    DebugRegistryOverview GetDebugOverview() const {
        std::lock_guard<std::recursive_mutex> lock(_mutex);
        DebugRegistryOverview out;
        out.pendingClaimCount = _claimRecords.size() + _confirmedClaims.size();
        out.activeCueCount    = _actorCues.size();
        out.threads.reserve(_threads.size());

        for (const auto& [tid, state] : _threads) {
            DebugThreadSnapshot snap;
            snap.threadID                 = tid;
            snap.phase                    = state.phase;
            snap.isOStimNet               = state.isOStimNet;
            snap.threadType               = state.threadType;
            snap.sexual                   = (state.threadType == ThreadType::Unset)
                                              ? std::nullopt
                                              : std::optional<bool>(state.threadType == ThreadType::Sexual);
            snap.intent                   = state.intent;
            snap.intentHasBeenSet         = state.intentHasBeenSet;
            snap.isUndressing             = state.isUndressing;
            snap.continuation             = state.continuation;
            snap.currentSpeed             = state.currentSpeed;
            snap.currentPosition          = state.currentPosition;
            snap.lastSceneID              = state.lastSceneID;
            snap.lastSceneDescription     = state.lastSceneDescription;
            snap.lastPaceTier             = state.lastPaceTier;
            snap.pulloutDecision          = state.pulloutDecision;
            snap.pulloutStallActive       = state.pulloutStallActive;
            snap.pulloutEvaluationPending = state.pulloutEvaluationPending;
            snap.pulloutEvaluatedForCycle = state.pulloutEvaluatedForCycle;
            snap.pulloutCueFired          = state.pulloutCueFired;
            snap.spectatorCount           = state.spectators.size();
            snap.visitedSceneCount        = state.visitedSceneIDs.size();
            snap.transitionGen            = state.transitionGen;
            snap.actorFormIDs             = state.actors.formIDs;
            snap.actorNames               = state.actors.names;
            snap.mainActorNames           = FormatActorNames(state.mainActors);
            snap.secondaryActorNames      = FormatActorNames(state.secondaryActors);
            snap.neutralActorNames        = BuildWillingnessSummaryUnlocked(state).neutralActorNames;
            snap.notablePhysicalTraits    = FormatNotablePhysicalTraits(state);
            snap.timeline                 = state.timeline;
            out.threads.push_back(std::move(snap));
        }

        std::sort(out.threads.begin(), out.threads.end(),
                  [](const DebugThreadSnapshot& a, const DebugThreadSnapshot& b) {
                      return a.threadID < b.threadID;
                  });
        return out;
    }

private:
    static constexpr auto kClaimMaxAge              = std::chrono::seconds(120);
    static constexpr auto kPendingWillingnessMaxAge = std::chrono::seconds(180);

    struct PendingWillingnessEntry {
        ActorWillingness                      willingness;
        std::chrono::steady_clock::time_point recordedAt{};
    };

    // -----------------------------------------------------------------
    // Pre-start claim record — lives in _claimRecords until ConfirmClaim
    // moves it into _threads keyed by the real threadID.
    // -----------------------------------------------------------------
    struct ClaimRecord {
        int                                            claimToken      = -1;
        Intent                                         intent          = Intent::Unset;
        ThreadType                                     threadType      = ThreadType::Sexual;
        std::vector<RE::Actor*>                        mainActors;
        std::vector<RE::Actor*>                        secondaryActors;
        std::unordered_map<uint32_t, ActorWillingness> actorWillingness;
        std::chrono::steady_clock::time_point          claimedAt{};
    };

    struct ActorEntry {
        std::vector<uint32_t>    formIDs;
        std::vector<RE::Actor*>  ptrs;
        std::vector<std::string> names;
    };

    struct ThreadState {
        // --- lifecycle ---
        ThreadPhase             phase            = ThreadPhase::Pending;
        int                     claimToken       = -1;
        std::chrono::steady_clock::time_point claimedAt{};
        std::string             currentPosition;
        int32_t                 currentSpeed     = -1;
        float                   playerCrimeGoldAtStart = 0.0f;
        bool                    crimeGoldSnapshotted   = false;
        std::chrono::steady_clock::time_point pendingSince;

        // --- undressing state ---
        bool                    isUndressing     = false;

        // --- existing fields ---
        ActorEntry              actors;
        Intent                  intent           = Intent::Unset;
        bool                    intentHasBeenSet = false;
        ThreadType              threadType       = ThreadType::Unset;
        bool                    continuation     = false;
        bool                    isOStimNet       = false;
        std::vector<RE::Actor*> mainActors;
        std::vector<RE::Actor*> secondaryActors;
        std::unordered_map<uint32_t, ActorWillingness> actorWillingness;
        // Continuation override: set by SetContinuationOverride() before an actor-add
        // hot-swap or escalation restart. When non-empty, CopyStateForContinuation uses
        // these values instead of copying from the old thread, and skips stale currentPosition.
        Intent                  overrideIntent         = Intent::Unset;
        ThreadType              overrideThreadType     = ThreadType::Unset;
        ThreadType              lastEscalatedFrom      = ThreadType::Unset;
        std::vector<RE::Actor*> overrideMainActors;
        std::vector<RE::Actor*> overrideSecondaryActors;
        std::unordered_map<uint32_t, ActorWillingness> overrideWillingness;
        // Per-thread spectators: spectatorFormID → targetActorFormID
        std::unordered_map<RE::FormID, RE::FormID> spectators;

        // --- pullout mechanics ---
        PulloutDecision         pulloutDecision          = PulloutDecision::Undecided;
        bool                    pulloutStallActive       = false;
        bool                    pulloutEvaluationPending = false;
        bool                    pulloutEvaluatedForCycle = false;
        bool                    pulloutCueFired          = false;
        std::chrono::steady_clock::time_point pulloutStallStartTime;

        // --- encounter timeline & transition tracking ---
        std::string                lastSceneID;
        std::string                lastSceneDescription;
        std::string                lastPaceTier;
        std::vector<TimelineEntry> timeline;
        std::vector<std::string>   visitedSceneIDs;
        std::string                pendingContextNote;
        uint64_t                   transitionGen = 0;
        std::chrono::steady_clock::time_point lastCommentAt{};
        std::chrono::steady_clock::time_point lastWillingnessEvalAt{};
        bool                       willingnessEvalInFlight = false;
        std::unordered_map<uint32_t, CapturedActorPhysicalTraits> capturedPhysicalTraits;
    };

    static std::string FormatNotablePhysicalTraits(const ThreadState& state) {
        if (state.capturedPhysicalTraits.empty()) return "";

        auto mapGenitalSize = [](const std::string& tier) -> const char* {
            if (tier == "XS")   return "very small penis";
            if (tier == "S")    return "small penis";
            if (tier == "L")    return "large penis";
            if (tier == "XL")   return "very large penis";
            if (tier == "XXL")  return "massive penis";
            if (tier == "XXXL") return "monstrous penis";
            return nullptr;
        };

        auto isNotablePartTier = [](const std::string& tier) -> bool {
            return tier == "flat" || tier == "small" || tier == "large" ||
                   tier == "huge" || tier == "impossible";
        };

        std::string out;
        auto appendActorTraits = [&](uint32_t fid, const CapturedActorPhysicalTraits& t) {
            std::vector<std::string> parts;
            if (const char* g = mapGenitalSize(t.genitalSize)) {
                parts.emplace_back(g);
            }
            if (isNotablePartTier(t.breastsTier)) {
                parts.emplace_back(t.breastsTier + " breasts");
            }
            if (isNotablePartTier(t.buttTier)) {
                parts.emplace_back(t.buttTier + " butt");
            }
            if (parts.empty()) return;

            std::string name = t.actorName;
            if (name.empty()) {
                for (size_t i = 0; i < state.actors.formIDs.size() && i < state.actors.names.size(); ++i) {
                    if (state.actors.formIDs[i] == fid) {
                        name = state.actors.names[i];
                        break;
                    }
                }
            }
            if (name.empty()) return;

            if (!out.empty()) out += "; ";
            out += name + ": ";
            for (size_t i = 0; i < parts.size(); ++i) {
                if (i > 0) out += ", ";
                out += parts[i];
            }
        };

        std::unordered_set<uint32_t> emitted;
        for (uint32_t fid : state.actors.formIDs) {
            auto it = state.capturedPhysicalTraits.find(fid);
            if (it != state.capturedPhysicalTraits.end()) {
                appendActorTraits(fid, it->second);
                emitted.insert(fid);
            }
        }
        for (const auto& [fid, traits] : state.capturedPhysicalTraits) {
            if (!emitted.count(fid)) {
                appendActorTraits(fid, traits);
            }
        }
        return out;
    }

    static void RecordVisitedSceneUnlocked(std::vector<std::string>& visited, const std::string& sceneID) {
        if (sceneID.empty()) return;
        std::string lower = sceneID;
        std::transform(lower.begin(), lower.end(), lower.begin(),
                       [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
        if (std::find(visited.begin(), visited.end(), lower) == visited.end()) {
            visited.push_back(std::move(lower));
        }
    }

    static constexpr size_t kMaxTimelineEntries = 24;

    static void AppendTimelineEntryBounded(std::vector<TimelineEntry>& vec, TimelineEntry entry) {
        if (vec.size() >= kMaxTimelineEntries) {
            // Preserve index 0 ([Start]) and drop the oldest mid-thread Scene entry if possible.
            auto dropIt = vec.begin() + 1;
            for (auto it = vec.begin() + 1; it != vec.end(); ++it) {
                if (it->kind == TimelineEntryKind::Scene) {
                    dropIt = it;
                    break;
                }
            }
            vec.erase(dropIt);
        }
        vec.push_back(std::move(entry));
    }

    static bool IsActorInList(const std::vector<RE::Actor*>& list, uint32_t formID) {
        for (const auto* a : list) {
            if (a && static_cast<uint32_t>(a->GetFormID()) == formID) return true;
        }
        return false;
    }

    void PruneExpiredPendingWillingnessUnlocked(std::chrono::steady_clock::time_point now) {
        for (auto it = _pendingWillingness.begin(); it != _pendingWillingness.end();) {
            if (it->second.recordedAt.time_since_epoch().count() > 0 &&
                (now - it->second.recordedAt) > kPendingWillingnessMaxAge) {
                it = _pendingWillingness.erase(it);
            } else {
                ++it;
            }
        }
    }

    void ClearPendingWillingnessForActorsUnlocked(const std::vector<uint32_t>& formIDs) {
        for (uint32_t fid : formIDs) {
            _pendingWillingness.erase(fid);
        }
    }

    std::unordered_map<uint32_t, ActorWillingness> ResolvePendingWillingnessUnlocked(
        const std::vector<RE::Actor*>& mainActors,
        const std::vector<RE::Actor*>& secondaryActors,
        Intent intent,
        bool onlyFreshPending = false) {
        const auto now = std::chrono::steady_clock::now();
        PruneExpiredPendingWillingnessUnlocked(now);
        std::unordered_map<uint32_t, ActorWillingness> out;
        auto* player = RE::PlayerCharacter::GetSingleton();
        const uint32_t playerFID = player ? static_cast<uint32_t>(player->GetFormID()) : 0;

        auto collect = [&](const std::vector<RE::Actor*>& actors, bool isSecondary) {
            for (const auto* a : actors) {
                if (!a) continue;
                const uint32_t fid = static_cast<uint32_t>(a->GetFormID());
                if (fid == 0) continue;
                auto pit = _pendingWillingness.find(fid);
                const bool isAggVictim = (intent == Intent::Aggressive && isSecondary);
                const bool isPl        = (fid == playerFID);
                if (pit != _pendingWillingness.end()) {
                    ActorWillingness w = pit->second.willingness;
                    if (isAggVictim) w.stance = WillingnessStance::Forced;
                    else if (isPl)   w.stance = WillingnessStance::Player;
                    out[fid] = w;
                } else if (!onlyFreshPending) {
                    if (isAggVictim) {
                        out[fid] = ActorWillingness{-1.0, WillingnessStance::Forced};
                    } else if (isPl) {
                        out[fid] = ActorWillingness{-1.0, WillingnessStance::Player};
                    }
                }
            }
        };
        collect(mainActors, false);
        collect(secondaryActors, true);
        return out;
    }

    static void NormalizeThreadWillingnessUnlocked(ThreadState& state) {
        auto* player = RE::PlayerCharacter::GetSingleton();
        const uint32_t playerFID = player ? static_cast<uint32_t>(player->GetFormID()) : 0;
        const bool isAgg = (state.intent == Intent::Aggressive);

        auto normalizeList = [&](const std::vector<RE::Actor*>& list, bool isSecondary) {
            for (const auto* a : list) {
                if (!a) continue;
                const uint32_t fid = static_cast<uint32_t>(a->GetFormID());
                if (fid == 0) continue;
                if (isAgg && isSecondary) {
                    auto& w = state.actorWillingness[fid];
                    w.stance = WillingnessStance::Forced;
                } else if (fid == playerFID) {
                    auto& w = state.actorWillingness[fid];
                    w.stance = WillingnessStance::Player;
                }
            }
        };
        normalizeList(state.mainActors, false);
        normalizeList(state.secondaryActors, true);
    }

    static ThreadWillingnessSummary BuildWillingnessSummaryUnlocked(const ThreadState& state) {
        ThreadWillingnessSummary summary;
        auto* player = RE::PlayerCharacter::GetSingleton();
        const uint32_t playerFID = player ? static_cast<uint32_t>(player->GetFormID()) : 0;
        const bool isAgg = (state.intent == Intent::Aggressive);

        const auto& effectiveMain = state.mainActors.empty() ? state.actors.ptrs : state.mainActors;
        const auto& effectiveSec  = state.secondaryActors;

        std::unordered_set<uint32_t> seen;
        std::vector<std::string> neutralAll;
        std::vector<std::string> neutralMain;
        std::vector<std::string> neutralSec;
        size_t secTotal = 0;

        auto processList = [&](const std::vector<RE::Actor*>& actors, const char* role, bool isSecondary) {
            for (RE::Actor* a : actors) {
                if (!a) continue;
                const uint32_t fid = static_cast<uint32_t>(a->GetFormID());
                if (fid == 0 || !seen.insert(fid).second) continue;
                std::string name = GetActorDisplayName(a, "");
                ActorWillingness w;
                auto wit = state.actorWillingness.find(fid);
                if (wit != state.actorWillingness.end()) {
                    w = wit->second;
                }
                if (isAgg && isSecondary) {
                    w.stance = WillingnessStance::Forced;
                } else if (fid == playerFID) {
                    w.stance = WillingnessStance::Player;
                }

                ActorWillingnessEntry entry;
                entry.formID = fid;
                entry.name   = name;
                entry.role   = role;
                entry.stance = w.stance;
                entry.score  = w.score;
                summary.entries.push_back(entry);

                if (isSecondary) ++secTotal;
                if (w.stance == WillingnessStance::Neutral) {
                    summary.neutralFormIDs.push_back(fid);
                    if (!name.empty()) {
                        neutralAll.push_back(name);
                        if (isSecondary) neutralSec.push_back(name);
                        else             neutralMain.push_back(name);
                    }
                    summary.hasNeutralParticipant = true;
                    if (isSecondary) summary.secondaryNeutral = true;
                    else             summary.mainNeutral      = true;
                }
            }
        };

        processList(effectiveMain, "main", false);
        processList(effectiveSec, "secondary", true);

        summary.neutralActorNames          = FormatActorList(neutralAll);
        summary.neutralMainActorNames      = FormatActorList(neutralMain);
        summary.neutralSecondaryActorNames = FormatActorList(neutralSec);
        summary.allSecondaryNeutral        = (secTotal > 0 && neutralSec.size() == secTotal);
        return summary;
    }

    mutable std::recursive_mutex                             _mutex;
    int _nextClaimToken = 1;
    std::unordered_map<int, ClaimRecord>                     _claimRecords;       // token  -> pre-start data
    std::unordered_map<int, ClaimRecord>                     _confirmedClaims;    // threadID -> confirmed claim awaiting HandleStart
    std::unordered_map<uint32_t, PendingWillingnessEntry>    _pendingWillingness; // formID -> freshly evaluated willingness
    std::unordered_map<int, ThreadState>                     _threads;            // threadID -> runtime state
    std::unordered_map<int, uint32_t>     _queuedStartEvents; // threadID -> in-flight ostim_thread_start AddTask count
    // Global scan-dedup: spectatorFormIDs that have been assigned (ostimnet_add_spectator fired).
    // Not per-thread because a spectator can only watch one thread at a time.
    std::unordered_set<RE::FormID>        _alreadyNotified;
    // External spectator suppressions keyed by actorFormID -> active sourceTags
    // (populated via ostimnet_suppress_spectator / cleared via ostimnet_release_spectator).
    std::unordered_map<RE::FormID, std::unordered_set<std::string>> _suppressedSpectators;
    mutable std::unordered_map<RE::FormID, TransientReactionCue> _actorCues;
};

// Backward-compatibility alias — callers use ThreadDataStore::GetSingleton().
using ThreadDataStore = ThreadRegistry;

}  // namespace OStimNet
