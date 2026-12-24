#pragma once

#include <RE/Skyrim.h>
#include <chrono>
#include <cstdint>
#include <functional>
#include <mutex>
#include <nlohmann/json.hpp>
#include <string>
#include <unordered_map>
#include <vector>
#include "ui/SessionEpoch.h"

namespace OStimNet {

struct RagSearchRequestParams {
    std::vector<RE::Actor*> actors;
    bool                    alreadySorted = false;
    std::string             mode          = "sex";  // "sex" or "care"
    std::string             furnitureType;
    bool                    forceFurniture = false;
    std::string             activity;       // used by "care" mode (e.g. "kissing", "hugging")
    std::string             intent;
    std::string             danceType;      // optional dance style filter (e.g. "waltz", "foxtrot")
    uint32_t                biterFormID   = 0;  // optional vampire biter FormID for vampire_bite_* modes
    uint32_t                targetFormID  = 0;  // optional bitten target FormID for vampire_bite_* modes
    std::vector<RE::Actor*> mainActors;
    RE::Actor*              initiator = nullptr;
    std::string             reasoning;
    bool                    isStart      = false;
    bool                    isGroupJoin  = false;
    int                     threadID     = -1;
};

class RagSceneSearchService {
public:
    static RagSceneSearchService& GetSingleton() {
        static RagSceneSearchService instance;
        return instance;
    }

    // Clears any pending post-undress prefetches on game load / new game.
    void Reset();

    // Latent Papyrus helper: asynchronously generates a physical scene query with the
    // Fast LLM variant, normalizes actor names -> "Actor N" in OStim slot order, embeds
    // via SkyrimNet v16+, searches OStimNavigator's RAG index on the game thread, and
    // resumes the Papyrus stack with the winning sceneId (or "" on fallback).
    RE::BSScript::LatentStatus SearchSceneLatent(
        RE::BSScript::Internal::VirtualMachine* vm,
        RE::VMStackID stackID,
        RagSearchRequestParams params);

    // Pre-fires the async RAG query + embedding in the background when SmartUndress begins
    // so the post-undress transition has zero latency once clothes come off.
    void PrefetchPostUndressScene(
        int threadID,
        const std::vector<RE::Actor*>& actors,
        const std::string& intent);

    // Consumes the prefetched post-undress query vector (or awaits it if still in flight)
    // and resolves the post-undress scene on the game thread.
    RE::BSScript::LatentStatus ConsumePostUndressSceneLatent(
        RE::BSScript::Internal::VirtualMachine* vm,
        RE::VMStackID stackID,
        int threadID,
        const std::vector<RE::Actor*>& sortedActors,
        const std::string& intent);

    void ClearPrefetchedPostUndressScene(int threadID);

    // Asynchronously generates a post-climax afterglow query via LLM + embeddings and resolves
    // the best non-sexual cuddle/hug/kiss/resting scene relative to `sourceSceneId` and thread
    // furniture. Invokes `onComplete(sceneId)` on the SKSE game thread (or "" if none matched).
    void SearchAfterglowSceneAsync(
        int threadID,
        const std::string& sourceSceneId,
        std::function<void(std::string sceneId)> onComplete);

    // Replaces participant names (full display names + unambiguous first names) with
    // "Actor 0", "Actor 1", ... matching sorted OStim slot indices.
    static std::string NormalizeQueryActorNames(
        const std::string& rawQuery,
        const std::vector<std::string>& slotDisplayNames);

private:
    RagSceneSearchService() = default;

    struct SlotSnapshot {
        uint32_t    formID = 0;
        uint64_t    uuid   = 0;
        std::string displayName;
        std::string sexLabel;  // "male", "female", or "futa"
        bool        isMain = false;
        int         rank   = 2;
    };

    struct PostUndressPrefetch {
        UI::SessionEpoch                                   epoch    = 0;
        bool                                               inFlight = false;
        bool                                               ready    = false;
        std::string                                        normalizedQuery;
        std::vector<float>                                 queryVector;
        std::vector<std::string>                           slotNames;
        nlohmann::json                                     rerankBaseCtx;
        std::function<void(std::string, std::vector<float>)> waiter;
    };

    struct RagCandidate {
        std::string              id;
        std::string              description;
        std::vector<std::string> actions;
        std::vector<std::string> stances;
        float                    score = 0.0f;
        float                    sem   = 0.0f;
    };

    struct RagTopKResult {
        std::string               tier;
        size_t                    pool         = 0;
        bool                      usedVectors  = false;
        bool                      usedCentered = false;
        std::string               fallbackSceneId;
        std::vector<RagCandidate> candidates;
    };

    bool IsLlmRagAvailable() const;

    void RunAsyncQueryAndEmbed(
        const std::string& promptContextJson,
        const std::vector<std::string>& slotNames,
        std::function<void(std::string normalizedQuery, std::vector<float> queryVec)> onComplete);

    std::string ExecuteNavigatorRagSearchOnGameThread(
        const std::vector<uint32_t>& slotFormIDs,
        bool sortActorsInNav,
        const std::string& mode,
        const std::string& furnitureType,
        bool forceFurniture,
        const std::string& activity,
        const std::string& intent,
        bool isFemDom,
        const std::vector<int>& dominantSlots,
        int initiatorSlot,
        int threadID,
        const std::string& normalizedQuery,
        const std::vector<float>& queryVector,
        bool inferThreadFurniture = false,
        const std::string& currentSceneIdOverride = "",
        bool slowStart = false,
        const std::string& danceType = "",
        int biterSlot = -1,
        int targetSlot = -1);

    RagTopKResult ExecuteNavigatorRagTopKOnGameThread(
        const std::vector<uint32_t>& slotFormIDs,
        const std::vector<std::string>& slotNames,
        bool sortActorsInNav,
        const std::string& mode,
        const std::string& furnitureType,
        bool forceFurniture,
        const std::string& activity,
        const std::string& intent,
        bool isFemDom,
        const std::vector<int>& dominantSlots,
        int initiatorSlot,
        int threadID,
        const std::string& normalizedQuery,
        const std::vector<float>& queryVector,
        uint32_t maxCandidates,
        bool inferThreadFurniture = false,
        const std::string& currentSceneIdOverride = "",
        bool slowStart = false,
        const std::string& danceType = "",
        int biterSlot = -1,
        int targetSlot = -1);

    void ResolveTopKAndRerankOnGameThread(
        UI::SessionEpoch expectedEpoch,
        std::chrono::steady_clock::time_point tSearchStart,
        const std::vector<uint32_t>& slotFormIDs,
        const std::vector<std::string>& slotNames,
        bool sortActorsInNav,
        const std::string& mode,
        const std::string& furnitureType,
        bool forceFurniture,
        const std::string& activity,
        const std::string& intent,
        bool isFemDom,
        const std::vector<int>& dominantSlots,
        int initiatorSlot,
        int threadID,
        const std::string& normalizedQuery,
        const std::vector<float>& queryVector,
        nlohmann::json rerankBaseCtx,
        std::function<void(std::string chosenSceneId)> onResolvedOnGameThread,
        bool inferThreadFurniture = false,
        const std::string& currentSceneIdOverride = "",
        bool slowStart = false,
        const std::string& danceType = "",
        int biterSlot = -1,
        int targetSlot = -1);

    mutable std::mutex                             m_mutex;
    std::unordered_map<int, PostUndressPrefetch>   m_postUndressPrefetches;
};

}  // namespace OStimNet
