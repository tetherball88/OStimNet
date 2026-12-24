#include "PCH.h"

#include "RagSceneSearchService.h"
#include "ActorUtils.h"
#include "Config.h"
#include "RequirementsCheck.h"
#include "SceneDescriptionUtils.h"
#include "ThreadRegistry.h"
#include "api/OStimNavigator_PublicAPI.h"
#include "api/OstimNG-API-Thread.h"
#include "api/SkyrimNet_PublicAPI.h"

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cstdio>
#include <nlohmann/json.hpp>
#include <random>
#include <unordered_set>

namespace OStimNet {

namespace {

bool IsWordBoundaryChar(char c) {
    unsigned char uc = static_cast<unsigned char>(c);
    return std::isalnum(uc) || uc == '_';
}

std::string CleanLlmQueryText(const char* raw) {
    if (!raw || raw[0] == '\0') return {};
    std::string s(raw);

    // Strip <think>...</think> blocks if a reasoning model is configured.
    for (;;) {
        size_t openPos = s.find("<think>");
        if (openPos == std::string::npos) break;
        size_t closePos = s.find("</think>", openPos + 7);
        if (closePos == std::string::npos) {
            s.erase(openPos);
            break;
        }
        s.erase(openPos, (closePos + 8) - openPos);
    }

    // Collapse whitespace and strip code fences.
    std::string out;
    out.reserve(s.size());
    bool prevSpace = true;
    for (size_t i = 0; i < s.size(); ++i) {
        if (i + 2 < s.size() && s[i] == '`' && s[i + 1] == '`' && s[i + 2] == '`') {
            i += 2;
            continue;
        }
        unsigned char c = static_cast<unsigned char>(s[i]);
        if (c == '\r' || c == '\n' || c == '\t' || c == ' ') {
            if (!prevSpace) {
                out.push_back(' ');
                prevSpace = true;
            }
        } else {
            out.push_back(static_cast<char>(c));
            prevSpace = false;
        }
    }
    while (!out.empty() && out.back() == ' ') out.pop_back();

    while (out.size() >= 2 &&
           ((out.front() == '"' && out.back() == '"') ||
            (out.front() == '\'' && out.back() == '\'') ||
            (out.front() == '`' && out.back() == '`'))) {
        out = out.substr(1, out.size() - 2);
        while (!out.empty() && out.front() == ' ') out.erase(out.begin());
        while (!out.empty() && out.back() == ' ') out.pop_back();
    }

    return out;
}

void ReturnLatentString(
    RE::BSScript::Internal::VirtualMachine* vm,
    RE::VMStackID stackID,
    UI::SessionEpoch epoch,
    std::string value) {
    UI::AddEpochTask(epoch, [vm, stackID, val = std::move(value)]() {
        if (vm && vm->IsWaitingOnLatent(stackID)) {
            vm->ReturnLatentResult(stackID, RE::BSFixedString(val.c_str()));
        }
    });
}

bool IsActorSchlongified(RE::Actor* actor) {
    return ActorUtils::HasSchlong(actor);
}

std::string ResolveActorSexLabel(RE::Actor* actor, bool& outIsMale, bool& outHasPenis) {
    outIsMale   = false;
    outHasPenis = false;
    if (!actor) return "unknown";
    if (auto* base = actor->GetActorBase()) {
        outIsMale = (base->GetSex() == RE::SEX::kMale);
    }
    bool schlong = IsActorSchlongified(actor);
    outHasPenis  = schlong;
    if (outIsMale) return "male";
    return schlong ? "futa" : "female";
}

std::string DescribeAnatomyForPrompt(const std::string& sexLabel) {
    if (sexLabel == "male") return "male (has cock, no vagina)";
    if (sexLabel == "futa") {
        if (ActorUtils::IsFutaMaleRoleEnabled()) {
            return "futa female (has cock, pussy, and breasts; can take male/straight penetrating or female roles)";
        }
        return "futa female (has cock, pussy, and breasts)";
    }
    if (sexLabel == "female") return "female (has pussy and breasts, no cock)";
    return sexLabel;
}

bool ComputeIsFemDom(RE::Actor* leadMain, uint32_t slot0FormID) {
    if (!leadMain) return false;
    auto* base = leadMain->GetActorBase();
    if (!base || base->GetSex() != RE::SEX::kFemale) return false;
    // A futa with futaUseMaleRole occupying Slot 0 is already in the standard dominant/male slot
    // (whether leading a female, another futa, or a male); requiring the "femdom" tag would pick
    // MF scenes where Slot 1 (the submissive) dominates Slot 0. Only treat a male-role futa as
    // femdom when another schlonged actor occupies Slot 0 ahead of her (e.g. an ongoing [Male, Futa]
    // thread shifting intent to futa-led dom).
    if (ActorUtils::HasSchlong(leadMain) && ActorUtils::IsFutaMaleRoleEnabled()) {
        return slot0FormID != 0 && slot0FormID != leadMain->GetFormID();
    }
    return true;
}

// Collapses whitespace/newlines into single spaces for Jev `[ criteria ]` lines (`key: desc`).
std::string SanitizeCriteriaLine(const std::string& raw, const std::string& fallback) {
    std::string out;
    out.reserve(raw.size());
    bool prevSpace = true;
    for (unsigned char c : raw) {
        if (c == '\r' || c == '\n' || c == '\t' || c == ' ') {
            if (!prevSpace) {
                out.push_back(' ');
                prevSpace = true;
            }
        } else {
            out.push_back(static_cast<char>(c));
            prevSpace = false;
        }
    }
    while (!out.empty() && out.back() == ' ') out.pop_back();
    return out.empty() ? fallback : out;
}

// Single-pass left-to-right replacement of "Actor N" placeholders with live display names.
std::string ResolveNormalizedActorNames(
    const std::string& desc,
    const std::vector<std::string>& slotNames) {
    if (desc.empty() || slotNames.empty()) return desc;

    std::string out;
    out.reserve(desc.size() + 32);

    const size_t n = desc.size();
    size_t i = 0;
    while (i < n) {
        bool replaced = false;
        if ((i == 0 || !IsWordBoundaryChar(desc[i - 1])) &&
            i + 7 <= n &&
            (desc[i] == 'A' || desc[i] == 'a') &&
            (desc[i + 1] == 'c' || desc[i + 1] == 'C') &&
            (desc[i + 2] == 't' || desc[i + 2] == 'T') &&
            (desc[i + 3] == 'o' || desc[i + 3] == 'O') &&
            (desc[i + 4] == 'r' || desc[i + 4] == 'R') &&
            desc[i + 5] == ' ' &&
            std::isdigit(static_cast<unsigned char>(desc[i + 6]))) {
            size_t j = i + 6;
            size_t slotIdx = 0;
            while (j < n && std::isdigit(static_cast<unsigned char>(desc[j]))) {
                slotIdx = slotIdx * 10 + static_cast<size_t>(desc[j] - '0');
                ++j;
            }
            if ((j >= n || !IsWordBoundaryChar(desc[j])) &&
                slotIdx < slotNames.size() && !slotNames[slotIdx].empty()) {
                out += slotNames[slotIdx];
                i = j;
                replaced = true;
            }
        }
        if (!replaced) {
            out.push_back(desc[i]);
            ++i;
        }
    }
    return out;
}

nlohmann::json BuildNavigatorConstraintsJson(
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
    bool inferThreadFurniture,
    const std::string& currentSceneIdOverride,
    bool slowStart = false,
    const std::string& danceType = "",
    int biterSlot = -1,
    int targetSlot = -1) {
    nlohmann::json constraints;
    constraints["mode"]                  = mode;
    constraints["threadId"]              = threadID;
    constraints["actorFormIds"]          = slotFormIDs;
    constraints["sortActors"]            = sortActorsInNav;
    constraints["furnitureType"]         = furnitureType;
    constraints["forceFurniture"]        = forceFurniture;
    constraints["inferThreadFurniture"]  = inferThreadFurniture;
    constraints["activity"]              = activity;
    constraints["intent"]                = intent;
    constraints["useIntentRule"]         = Config::GetSingleton().OstimScenesIntentRule();
    constraints["isFemDom"]              = isFemDom;
    constraints["dominantSlots"]         = dominantSlots;
    constraints["initiatorSlot"]         = initiatorSlot;
    if (biterSlot >= 0) {
        constraints["biterSlot"] = biterSlot;
    }
    if (targetSlot >= 0) {
        constraints["targetSlot"] = targetSlot;
    }
    constraints["excludeClimaxStages"]   = true;
    constraints["slowStart"]             = slowStart;
    constraints["allowSpawnedFurniture"] = Config::GetSingleton().AllowSpawnedFurniture();
    constraints["queryText"]             = normalizedQuery;
    if (mode == "dance") {
        constraints["requiredTags"] = Config::GetSingleton().DanceRequiredTags();
        constraints["excludedTags"] = Config::GetSingleton().DanceExcludedTags();
        if (!danceType.empty()) {
            constraints["danceType"] = danceType;
        }
    }

    if (threadID >= 0) {
        auto& store = ThreadDataStore::GetSingleton();
        constraints["currentSceneId"]  = !currentSceneIdOverride.empty()
            ? currentSceneIdOverride
            : store.GetLastSceneID(threadID);
        constraints["excludeSceneIds"] = store.GetVisitedSceneIDs(threadID);
    } else if (!currentSceneIdOverride.empty()) {
        constraints["currentSceneId"] = currentSceneIdOverride;
    }
    return constraints;
}

// Builds a clean anatomical ownership constraint (for "sex") or affectionate care hint
// so smaller query LLMs never invert participant organs.
std::string BuildActionDirectionHint(
    const std::string& mode,
    const std::string& activityCsv,
    const std::string& displayNamesJoined,
    const std::vector<std::pair<std::string, std::string>>& nameAndSex,
    const std::string& danceType = "",
    int biterSlot = -1,
    int targetSlot = -1) {
    if (nameAndSex.empty()) return {};

    auto resolveTargetLabel = [&](int bSlot, int tSlot) -> std::string {
        if (tSlot >= 0 && static_cast<size_t>(tSlot) < nameAndSex.size() && tSlot != bSlot) {
            return nameAndSex[static_cast<size_t>(tSlot)].first;
        }
        std::vector<std::string> targetNames;
        for (size_t i = 0; i < nameAndSex.size(); ++i) {
            if (static_cast<int>(i) != bSlot) targetNames.push_back(nameAndSex[i].first);
        }
        return FormatActorList(targetNames);
    };

    if (mode == "vampire_bite_nonsexual") {
        if (biterSlot >= 0 && static_cast<size_t>(biterSlot) < nameAndSex.size() && nameAndSex.size() >= 2) {
            const std::string& biterName = nameAndSex[static_cast<size_t>(biterSlot)].first;
            const std::string targetList = resolveTargetLabel(biterSlot, targetSlot);
            return biterName + " sinks their fangs into " + targetList +
                   "'s neck in a non-sexual vampire bite / blood-feeding embrace "
                   "(no intercourse, oral sex, or genital acts — never invert who bites whom).";
        }
        return displayNamesJoined + " engage in a non-sexual vampire neck bite / blood-feeding embrace (no genital acts).";
    }

    if (mode == "dance") {
        if (!danceType.empty()) {
            if (nameAndSex.size() == 1) {
                return nameAndSex[0].first + " dances (" + danceType + ") solo.";
            }
            return displayNamesJoined + " dance (" + danceType + ") together.";
        }
        if (nameAndSex.size() == 1) {
            return nameAndSex[0].first + " dances solo.";
        }
        return displayNamesJoined + " dance together.";
    }

    if (mode == "care") {
        std::string act = activityCsv;
        size_t comma = act.find(',');
        if (comma != std::string::npos) act.resize(comma);
        while (!act.empty() && act.front() == ' ') act.erase(act.begin());
        while (!act.empty() && act.back() == ' ') act.pop_back();
        if (act == "kissing" || act == "frenchkissing") {
            return displayNamesJoined + " kiss on the lips.";
        }
        if (act == "hugging" || act == "cuddling" || act == "holdingbody") {
            return displayNamesJoined + " hold each other in a close embrace.";
        }
        return {};
    }

    if (mode != "sex" && mode != "vampire_bite_sexual") return {};

    std::string bitePrefix;
    if (mode == "vampire_bite_sexual" && biterSlot >= 0 &&
        static_cast<size_t>(biterSlot) < nameAndSex.size() && nameAndSex.size() >= 2) {
        const std::string& biterName = nameAndSex[static_cast<size_t>(biterSlot)].first;
        const std::string targetList = resolveTargetLabel(biterSlot, targetSlot);
        bitePrefix = biterName + " sinks their fangs into " + targetList +
                     "'s neck in a vampire bite (never invert who bites whom). ";
    }

    auto hasCock  = [&](size_t i) { return nameAndSex[i].second == "male" || nameAndSex[i].second == "futa"; };
    auto hasPussy = [&](size_t i) { return nameAndSex[i].second == "female" || nameAndSex[i].second == "futa"; };

    std::vector<std::string> cockNames;
    std::vector<std::string> pussyNames;
    for (size_t i = 0; i < nameAndSex.size(); ++i) {
        if (hasCock(i)) cockNames.push_back(nameAndSex[i].first);
        if (hasPussy(i)) pussyNames.push_back(nameAndSex[i].first);
    }
    const std::string cockList  = FormatActorList(cockNames);
    const std::string pussyList = FormatActorList(pussyNames);

    if (!cockList.empty() && !pussyList.empty()) {
        return bitePrefix + "Only " + cockList + (cockNames.size() == 1 ? " has a cock" : " have cocks") +
               ", and only " + pussyList +
               (pussyNames.size() == 1 ? " has a pussy and breasts" : " have pussies and breasts") +
               " — never invert organs.";
    }
    if (cockList.empty() && !pussyList.empty()) {
        return bitePrefix + "No participant has a cock — describe actions matching female anatomy on " + pussyList + ".";
    }
    if (!cockList.empty() && pussyList.empty()) {
        return bitePrefix + "All participants (" + cockList + ") are male (have cocks, no pussies).";
    }
    return bitePrefix;
}

}  // namespace

void RagSceneSearchService::Reset() {
    std::lock_guard<std::mutex> lock(m_mutex);
    m_postUndressPrefetches.clear();
}

bool RagSceneSearchService::IsLlmRagAvailable() const {
    if (!ONavSearchSceneRAG) {
        SKSE::log::warn("RagSceneSearchService: unavailable (ONavSearchSceneRAG missing — update OStimNavigator.dll)");
        return false;
    }
    if (!PublicSendCustomPromptToLLM) {
        SKSE::log::warn("RagSceneSearchService: PublicSendCustomPromptToLLM unavailable — falling back to direct Navigator search");
        return false;
    }
    return true;
}

std::string RagSceneSearchService::NormalizeQueryActorNames(
    const std::string& rawQuery,
    const std::vector<std::string>& slotDisplayNames) {
    if (rawQuery.empty()) return {};

    struct AliasEntry {
        std::string needleLower;
        std::string replacement;
    };
    std::vector<AliasEntry> aliases;

    // Collect full names and unambiguous first/last tokens (>= 3 chars).
    std::unordered_map<std::string, int> tokenOwner;
    auto toLower = [](std::string_view sv) {
        std::string s(sv);
        std::transform(s.begin(), s.end(), s.begin(),
                       [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
        return s;
    };

    for (size_t slot = 0; slot < slotDisplayNames.size(); ++slot) {
        const std::string& full = slotDisplayNames[slot];
        if (full.empty()) continue;
        std::string lowerFull = toLower(full);
        aliases.push_back({lowerFull, "Actor " + std::to_string(slot)});

        // Split into words for short-name matching (e.g. "Aela the Huntress" -> "Aela").
        size_t pos = 0;
        while (pos < lowerFull.size()) {
            while (pos < lowerFull.size() && !IsWordBoundaryChar(lowerFull[pos])) ++pos;
            size_t end = pos;
            while (end < lowerFull.size() && IsWordBoundaryChar(lowerFull[end])) ++end;
            if (end > pos) {
                std::string word = lowerFull.substr(pos, end - pos);
                if (word.size() >= 3 && word != "the" && word != "jarl" && word != "lady" &&
                    word != "lord" && word != "actor" && word != "guard" && word != "bandit") {
                    auto it = tokenOwner.find(word);
                    if (it == tokenOwner.end()) {
                        tokenOwner[word] = static_cast<int>(slot);
                    } else if (it->second != static_cast<int>(slot)) {
                        it->second = -1;  // ambiguous across multiple participants
                    }
                }
            }
            pos = end;
        }
    }

    for (const auto& [word, ownerSlot] : tokenOwner) {
        if (ownerSlot >= 0) {
            aliases.push_back({word, "Actor " + std::to_string(ownerSlot)});
        }
    }

    // Also normalize compact "actor0", "actor_0" mentions if the LLM emitted them.
    for (size_t slot = 0; slot < slotDisplayNames.size(); ++slot) {
        aliases.push_back({"actor" + std::to_string(slot), "Actor " + std::to_string(slot)});
        aliases.push_back({"actor_" + std::to_string(slot), "Actor " + std::to_string(slot)});
        aliases.push_back({"actor " + std::to_string(slot), "Actor " + std::to_string(slot)});
    }

    // Sort longest needle first so full names match before single-word short names, and deduplicate.
    std::sort(aliases.begin(), aliases.end(), [](const AliasEntry& a, const AliasEntry& b) {
        if (a.needleLower.size() != b.needleLower.size()) {
            return a.needleLower.size() > b.needleLower.size();
        }
        return a.needleLower < b.needleLower;
    });
    aliases.erase(
        std::unique(aliases.begin(), aliases.end(),
                    [](const AliasEntry& a, const AliasEntry& b) { return a.needleLower == b.needleLower; }),
        aliases.end());

    // Single-pass left-to-right scan so inserted "Actor N" labels are never re-matched.
    std::string lowerSrc = toLower(rawQuery);
    std::string result;
    result.reserve(rawQuery.size() + 32);

    size_t i = 0;
    while (i < rawQuery.size()) {
        bool matched = false;
        if (i == 0 || !IsWordBoundaryChar(lowerSrc[i - 1])) {
            for (const auto& entry : aliases) {
                const size_t nLen = entry.needleLower.size();
                if (nLen == 0 || i + nLen > lowerSrc.size()) continue;
                if (lowerSrc.compare(i, nLen, entry.needleLower) == 0) {
                    const size_t endPos = i + nLen;
                    if (endPos == lowerSrc.size() || !IsWordBoundaryChar(lowerSrc[endPos])) {
                        result += entry.replacement;
                        i = endPos;
                        matched = true;
                        break;
                    }
                }
            }
        }
        if (!matched) {
            result.push_back(rawQuery[i]);
            ++i;
        }
    }

    return result;
}

void RagSceneSearchService::RunAsyncQueryAndEmbed(
    const std::string& promptContextJson,
    const std::vector<std::string>& slotNames,
    std::function<void(std::string normalizedQuery, std::vector<float> queryVec)> onComplete) {
    const std::string promptName = "ostimnet_evaluations/ostimnet_generate_scene_query";
    std::string variant          = Config::GetSingleton().RagQueryLlmVariant();
    if (slotNames.size() >= 3 && variant == "meta") {
        std::string fastVar = Config::GetSingleton().FastLlmVariant();
        variant = (!fastVar.empty() && fastVar != "meta") ? std::move(fastVar) : std::string("gamemaster_evaluation");
    }
    const auto tStart = std::chrono::steady_clock::now();

    bool queued = PublicSendCustomPromptToLLM(
        promptName.c_str(),
        variant.c_str(),
        promptContextJson.c_str(),
        [slotNames, onComplete, variant, tStart](const char* response, int success) {
            const auto tAfterLlm = std::chrono::steady_clock::now();
            const auto llmMs = std::chrono::duration_cast<std::chrono::milliseconds>(tAfterLlm - tStart).count();

            if (!success || !response || response[0] == '\0') {
                SKSE::log::warn("RagSceneSearchService: query prompt failed or returned empty (variant='{}', {}ms)",
                                variant, llmMs);
                onComplete({}, {});
                return;
            }

            std::string cleaned    = CleanLlmQueryText(response);
            std::string normalized = NormalizeQueryActorNames(cleaned, slotNames);
            if (normalized.empty()) {
                onComplete({}, {});
                return;
            }

            SKSE::log::info("RagSceneSearchService: LLM({}ms, variant='{}') raw='{}' -> normalized='{}'",
                            llmMs, variant, cleaned, normalized);

            if (!PublicEmbedTextsAsync) {
                onComplete(std::move(normalized), {});
                return;
            }

            const char* textPtr = normalized.c_str();
            bool embedQueued = PublicEmbedTextsAsync(
                &textPtr,
                1,
                /*isQuery=*/true,
                [normalized, onComplete, tAfterLlm](
                    const float* flatVec, size_t outCount, size_t dim, const char* fingerprint, int embedOk) mutable {
                    const auto embedMs = std::chrono::duration_cast<std::chrono::milliseconds>(
                        std::chrono::steady_clock::now() - tAfterLlm).count();
                    std::vector<float> vec;
                    if (embedOk && flatVec && outCount == 1 && dim > 0) {
                        vec.assign(flatVec, flatVec + dim);
                        SKSE::log::debug("RagSceneSearchService: query embedded in {}ms (dim={}, producer='{}')",
                                         embedMs, dim, fingerprint ? fingerprint : "");
                    } else {
                        SKSE::log::warn(
                            "RagSceneSearchService: query embedding unavailable (ok={}, dim={}, {}ms), using structural RAG fallback",
                            embedOk, dim, embedMs);
                    }
                    onComplete(std::move(normalized), std::move(vec));
                });

            if (!embedQueued) {
                SKSE::log::warn("RagSceneSearchService: PublicEmbedTextsAsync returned false, using structural RAG fallback");
                onComplete(std::move(normalized), {});
            }
        });

    if (!queued) {
        SKSE::log::warn("RagSceneSearchService: PublicSendCustomPromptToLLM returned false");
        onComplete({}, {});
    }
}

std::string RagSceneSearchService::ExecuteNavigatorRagSearchOnGameThread(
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
    bool inferThreadFurniture,
    const std::string& currentSceneIdOverride,
    bool slowStart,
    const std::string& danceType,
    int biterSlot,
    int targetSlot) {
    if (!ONavSearchSceneRAG || slotFormIDs.empty()) return {};

    const nlohmann::json constraints = BuildNavigatorConstraintsJson(
        slotFormIDs, sortActorsInNav, mode, furnitureType, forceFurniture,
        activity, intent, isFemDom, dominantSlots, initiatorSlot, threadID,
        normalizedQuery, inferThreadFurniture, currentSceneIdOverride, slowStart, danceType, biterSlot, targetSlot);

    const std::string constraintsStr = constraints.dump();
    const float* vecPtr              = queryVector.empty() ? nullptr : queryVector.data();
    const uint32_t vecDim            = static_cast<uint32_t>(queryVector.size());

    const char* res = ONavSearchSceneRAG(constraintsStr.c_str(), vecPtr, vecDim);
    return (res && res[0] != '\0') ? std::string(res) : std::string{};
}

RagSceneSearchService::RagTopKResult RagSceneSearchService::ExecuteNavigatorRagTopKOnGameThread(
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
    bool inferThreadFurniture,
    const std::string& currentSceneIdOverride,
    bool slowStart,
    const std::string& danceType,
    int biterSlot,
    int targetSlot) {
    RagTopKResult out;
    if (!ONavSearchScenesTopKRAG || slotFormIDs.empty()) return out;

    const nlohmann::json constraints = BuildNavigatorConstraintsJson(
        slotFormIDs, sortActorsInNav, mode, furnitureType, forceFurniture,
        activity, intent, isFemDom, dominantSlots, initiatorSlot, threadID,
        normalizedQuery, inferThreadFurniture, currentSceneIdOverride, slowStart, danceType, biterSlot, targetSlot);

    const std::string constraintsStr = constraints.dump();
    const float* vecPtr              = queryVector.empty() ? nullptr : queryVector.data();
    const uint32_t vecDim            = static_cast<uint32_t>(queryVector.size());

    const char* raw = ONavSearchScenesTopKRAG(constraintsStr.c_str(), vecPtr, vecDim, maxCandidates);
    if (!raw || raw[0] == '\0') return out;

    auto parsed = nlohmann::json::parse(raw, nullptr, /*allow_exceptions=*/false);
    if (parsed.is_discarded() || !parsed.is_object()) {
        SKSE::log::warn("RagSceneSearchService: failed to parse ONavSearchScenesTopKRAG response JSON");
        return out;
    }

    out.tier            = parsed.value("tier", "");
    out.pool            = parsed.value("pool", size_t(0));
    out.usedVectors     = parsed.value("usedVectors", false);
    out.usedCentered    = parsed.value("usedCentered", false);
    out.fallbackSceneId = parsed.value("fallbackSceneId", "");

    if (parsed.contains("candidates") && parsed["candidates"].is_array()) {
        out.candidates.reserve(parsed["candidates"].size());
        for (const auto& item : parsed["candidates"]) {
            if (!item.is_object()) continue;
            RagCandidate c;
            c.id = item.value("id", "");
            if (c.id.empty()) continue;

            std::string rawDesc = item.value("description", "");
            c.description       = ResolveNormalizedActorNames(rawDesc, slotNames);
            if (item.contains("actions") && item["actions"].is_array()) {
                for (const auto& a : item["actions"]) {
                    if (a.is_string() && !a.get_ref<const std::string&>().empty()) {
                        c.actions.push_back(a.get<std::string>());
                    }
                }
            }
            if (item.contains("stances") && item["stances"].is_array()) {
                for (const auto& s : item["stances"]) {
                    c.stances.push_back(s.is_string() ? s.get<std::string>() : std::string{});
                }
            }
            c.score = item.value("score", 0.0f);
            c.sem   = item.value("sem", 0.0f);
            out.candidates.push_back(std::move(c));
        }
    }
    return out;
}

void RagSceneSearchService::ResolveTopKAndRerankOnGameThread(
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
    bool inferThreadFurniture,
    const std::string& currentSceneIdOverride,
    bool slowStart,
    const std::string& danceType,
    int biterSlot,
    int targetSlot) {
    const auto tNavStart = std::chrono::steady_clock::now();

    // Backwards compatibility when running against an older OStimNavigator.dll without Top-K export.
    if (!ONavSearchScenesTopKRAG) {
        std::string sceneId = ExecuteNavigatorRagSearchOnGameThread(
            slotFormIDs, sortActorsInNav, mode, furnitureType, forceFurniture,
            activity, intent, isFemDom, dominantSlots, initiatorSlot, threadID,
            normalizedQuery, queryVector, inferThreadFurniture, currentSceneIdOverride, slowStart, danceType, biterSlot, targetSlot);
        const auto navUs = std::chrono::duration_cast<std::chrono::microseconds>(
            std::chrono::steady_clock::now() - tNavStart).count();
        const auto totalMs = std::chrono::duration_cast<std::chrono::milliseconds>(
            std::chrono::steady_clock::now() - tSearchStart).count();
        if (!sceneId.empty()) {
            SKSE::log::info("RagSceneSearchService: resolved scene='{}' (single-stage nav={}us, total={}ms)",
                            sceneId, navUs, totalMs);
        } else {
            SKSE::log::warn("RagSceneSearchService: 0 compatible scenes found after {}ms", totalMs);
        }
        if (onResolvedOnGameThread) onResolvedOnGameThread(std::move(sceneId));
        return;
    }

    const uint32_t kMaxCandidates = (mode == "sex" || mode == "vampire_bite_sexual") ? 15u : 10u;
    RagTopKResult topK = ExecuteNavigatorRagTopKOnGameThread(
        slotFormIDs, slotNames, sortActorsInNav, mode, furnitureType, forceFurniture,
        activity, intent, isFemDom, dominantSlots, initiatorSlot, threadID,
        normalizedQuery, queryVector, kMaxCandidates, inferThreadFurniture, currentSceneIdOverride, slowStart, danceType, biterSlot, targetSlot);

    const auto navUs = std::chrono::duration_cast<std::chrono::microseconds>(
        std::chrono::steady_clock::now() - tNavStart).count();

    std::string fallbackSceneId = !topK.fallbackSceneId.empty()
        ? topK.fallbackSceneId
        : (!topK.candidates.empty() ? topK.candidates[0].id : std::string{});

    auto finishWithSingleStage = [&]() {
        if (ONavRecordRagSelection && !fallbackSceneId.empty()) {
            ONavRecordRagSelection(fallbackSceneId.c_str());
        }
        const auto totalMs = std::chrono::duration_cast<std::chrono::milliseconds>(
            std::chrono::steady_clock::now() - tSearchStart).count();
        if (!fallbackSceneId.empty()) {
            SKSE::log::info("RagSceneSearchService: resolved scene='{}' (stage1-only nav={}us, total={}ms)",
                            fallbackSceneId, navUs, totalMs);
        } else {
            SKSE::log::warn("RagSceneSearchService: 0 compatible scenes found after {}ms", totalMs);
        }
        if (onResolvedOnGameThread) onResolvedOnGameThread(std::move(fallbackSceneId));
    };

    const bool canJevRerank =
        (PublicSendCustomDecisionToLLM != nullptr) &&
        Config::GetSingleton().UseDecisions() &&
        topK.usedVectors &&
        topK.candidates.size() >= 2;

    if (!canJevRerank) {
        finishWithSingleStage();
        return;
    }

    // Snapshot visited scene IDs on the game thread for tie-band freshness damping.
    std::unordered_set<std::string> visitedSet;
    if (threadID >= 0) {
        for (const auto& v : ThreadDataStore::GetSingleton().GetVisitedSceneIDs(threadID)) {
            std::string lv = v;
            std::transform(lv.begin(), lv.end(), lv.begin(),
                           [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
            if (!lv.empty()) visitedSet.insert(std::move(lv));
        }
    }

    // Build Jev criteria list: clean alphanumeric keys (`s1`..`sK`) + resolved descriptions + OStim metadata.
    nlohmann::json candidatesList = nlohmann::json::array();
    std::unordered_map<std::string, size_t> keyToIndex;
    keyToIndex.reserve(topK.candidates.size());

    for (size_t i = 0; i < topK.candidates.size(); ++i) {
        const auto& c = topK.candidates[i];
        const std::string key = "s" + std::to_string(i + 1);
        keyToIndex[key] = i;

        std::string metaParts;
        if (!c.actions.empty()) {
            metaParts += "actions: ";
            for (size_t a = 0; a < c.actions.size(); ++a) {
                if (a > 0) metaParts += ", ";
                metaParts += c.actions[a];
            }
        }
        std::string stanceStr;
        for (size_t s = 0; s < c.stances.size(); ++s) {
            if (c.stances[s].empty()) continue;
            if (!stanceStr.empty()) stanceStr += ", ";
            std::string label = (s < slotNames.size() && !slotNames[s].empty())
                ? slotNames[s]
                : ("Actor " + std::to_string(s));
            stanceStr += label + " " + c.stances[s];
        }
        if (!stanceStr.empty()) {
            if (!metaParts.empty()) metaParts += "; ";
            metaParts += "stances: " + stanceStr;
        }

        std::string fullDesc = !c.description.empty() ? c.description : c.id;
        if (!metaParts.empty()) {
            fullDesc += " (" + metaParts + ")";
        }

        nlohmann::json entry;
        entry["key"]  = key;
        entry["desc"] = SanitizeCriteriaLine(fullDesc, c.id);
        candidatesList.push_back(std::move(entry));
    }

    rerankBaseCtx["candidatesList"] = std::move(candidatesList);
    const std::string rerankCtxStr  = rerankBaseCtx.dump();
    const int maxProbs              = static_cast<int>(topK.candidates.size());
    const auto tRerankStart         = std::chrono::steady_clock::now();

    auto candidatesShared = std::make_shared<std::vector<RagCandidate>>(std::move(topK.candidates));
    auto keyMapShared     = std::make_shared<std::unordered_map<std::string, size_t>>(std::move(keyToIndex));
    auto visitedShared    = std::make_shared<std::unordered_set<std::string>>(std::move(visitedSet));

    bool queued = PublicSendCustomDecisionToLLM(
        "ostimnet_rerank_scene_candidates",
        rerankCtxStr.c_str(),
        maxProbs,
        [expectedEpoch, tSearchStart, tRerankStart, navUs, fallbackSceneId,
         candidatesShared, keyMapShared, visitedShared, onResolvedOnGameThread](
            const char* answer, const char* resultJson, int success) {
            const auto rerankMs = std::chrono::duration_cast<std::chrono::milliseconds>(
                std::chrono::steady_clock::now() - tRerankStart).count();

            std::string chosenId = fallbackSceneId;
            bool usedJevChoice   = false;

            if (success && ((resultJson && resultJson[0] != '\0') || (answer && answer[0] != '\0'))) {
                std::string bestKey = (answer && answer[0] != '\0') ? std::string(answer) : std::string{};
                std::vector<std::pair<std::string, double>> rankedProbs;

                if (resultJson && resultJson[0] != '\0') {
                    auto j = nlohmann::json::parse(resultJson, nullptr, /*allow_exceptions=*/false);
                    if (!j.is_discarded() && j.is_object() &&
                        j.contains("answers") && j["answers"].is_object() &&
                        j["answers"].contains("scene") && j["answers"]["scene"].is_object()) {
                        const auto& q = j["answers"]["scene"];
                        if (q.contains("choice") && q["choice"].is_string()) {
                            bestKey = q["choice"].get<std::string>();
                        }
                        if (q.contains("probabilities") && q["probabilities"].is_object()) {
                            for (auto it = q["probabilities"].begin(); it != q["probabilities"].end(); ++it) {
                                if (it.value().is_number() && keyMapShared->count(it.key()) > 0) {
                                    rankedProbs.emplace_back(it.key(), it.value().get<double>());
                                }
                            }
                            std::sort(rankedProbs.begin(), rankedProbs.end(),
                                      [](const auto& a, const auto& b) { return a.second > b.second; });
                            if ((bestKey.empty() || !keyMapShared->count(bestKey)) && !rankedProbs.empty()) {
                                bestKey = rankedProbs[0].first;
                            }
                        }
                    }
                }

                auto bestIt = keyMapShared->find(bestKey);
                if (bestIt != keyMapShared->end()) {
                    size_t chosenCandIdx = bestIt->second;
                    double bestProb      = 1.0;
                    for (const auto& [k, p] : rankedProbs) {
                        if (k == bestKey) {
                            bestProb = p;
                            break;
                        }
                    }

                    // Sample only among genuine high-confidence near-ties with Jev's top pick;
                    // clear winners remain deterministic.
                    std::vector<size_t> tieIndices;
                    std::vector<double> tieWeights;
                    if (rankedProbs.size() > 1 && bestProb > 0.0) {
                        for (const auto& [k, p] : rankedProbs) {
                            if (p < bestProb * 0.72 || p < 0.15) continue;
                            auto kit = keyMapShared->find(k);
                            if (kit == keyMapShared->end()) continue;
                            const size_t cIdx = kit->second;
                            double w = p;
                            if (visitedShared->count((*candidatesShared)[cIdx].id) > 0) {
                                w *= 0.50;
                            }
                            tieIndices.push_back(cIdx);
                            tieWeights.push_back(w);
                        }
                        if (tieIndices.size() > 1) {
                            thread_local std::mt19937 s_rng{std::random_device{}()};
                            std::discrete_distribution<size_t> dist(tieWeights.begin(), tieWeights.end());
                            chosenCandIdx = tieIndices[dist(s_rng)];
                        }
                    }

                    chosenId      = (*candidatesShared)[chosenCandIdx].id;
                    usedJevChoice = true;

                    std::string probSummary;
                    const size_t previewN = (std::min)(rankedProbs.size(), size_t(4));
                    for (size_t i = 0; i < previewN; ++i) {
                        auto kit = keyMapShared->find(rankedProbs[i].first);
                        if (kit == keyMapShared->end()) continue;
                        if (!probSummary.empty()) probSummary += ", ";
                        char buf[160];
                        std::snprintf(buf, sizeof(buf), "%s:%s=%.2f",
                                      rankedProbs[i].first.c_str(),
                                      (*candidatesShared)[kit->second].id.c_str(),
                                      rankedProbs[i].second);
                        probSummary += buf;
                    }
                    const std::string chosenKey = "s" + std::to_string(chosenCandIdx + 1);
                    SKSE::log::info(
                        "RagSceneSearchService: Jev rerank({}ms) picked '{}' [{} (stage1 #{}), tieBand={}] "
                        "from {} candidates (probs: {})",
                        rerankMs, chosenId, chosenKey, chosenCandIdx + 1,
                        (std::max)(tieIndices.size(), size_t(1)),
                        candidatesShared->size(),
                        probSummary.empty() ? bestKey : probSummary);
                } else {
                    SKSE::log::warn(
                        "RagSceneSearchService: Jev rerank({}ms) returned unrecognized key '{}' — falling back to Stage 1 '{}'",
                        rerankMs, bestKey, fallbackSceneId);
                }
            } else {
                SKSE::log::warn(
                    "RagSceneSearchService: Jev rerank failed after {}ms (success={}) — falling back to Stage 1 '{}'",
                    rerankMs, success, fallbackSceneId);
            }

            UI::AddEpochTask(
                expectedEpoch,
                [chosenId = std::move(chosenId), navUs, rerankMs, usedJevChoice,
                 tSearchStart, onResolvedOnGameThread]() mutable {
                    if (ONavRecordRagSelection && !chosenId.empty()) {
                        ONavRecordRagSelection(chosenId.c_str());
                    }
                    const auto totalMs = std::chrono::duration_cast<std::chrono::milliseconds>(
                        std::chrono::steady_clock::now() - tSearchStart).count();
                    if (!chosenId.empty()) {
                        SKSE::log::info(
                            "RagSceneSearchService: resolved scene='{}' (nav={}us, rerank={}ms{}, total={}ms)",
                            chosenId, navUs, rerankMs, usedJevChoice ? "" : "/fallback", totalMs);
                    } else {
                        SKSE::log::warn("RagSceneSearchService: 0 compatible scenes found after {}ms", totalMs);
                    }
                    if (onResolvedOnGameThread) {
                        onResolvedOnGameThread(std::move(chosenId));
                    }
                });
        });

    if (!queued) {
        SKSE::log::warn("RagSceneSearchService: PublicSendCustomDecisionToLLM failed to queue — falling back to Stage 1 '{}'",
                        fallbackSceneId);
        finishWithSingleStage();
    }
}

RE::BSScript::LatentStatus RagSceneSearchService::SearchSceneLatent(
    RE::BSScript::Internal::VirtualMachine* vm,
    RE::VMStackID stackID,
    RagSearchRequestParams params) {
    const UI::SessionEpoch expectedEpoch = UI::GetSessionEpoch();

    if (!ONavSearchSceneRAG || params.actors.empty()) {
        if (!ONavSearchSceneRAG) {
            SKSE::log::error(
                "RagSceneSearchService: ONavSearchSceneRAG missing — OStim Navigator is missing or outdated (v2.6.0+ required)");
            RequirementsCheck::GetSingleton().NotifyMissingNavigatorRagOnce();
        }
        ReturnLatentString(vm, stackID, expectedEpoch, "");
        return RE::BSScript::LatentStatus::kStarted;
    }

    // Build slot snapshots on the game thread and sort into OStim slot order if needed.
    std::unordered_set<uint32_t> mainFIDs;
    for (RE::Actor* m : params.mainActors) {
        if (m) mainFIDs.insert(m->GetFormID());
    }

    std::vector<SlotSnapshot> slots;
    slots.reserve(params.actors.size());
    auto* player = RE::PlayerCharacter::GetSingleton();

    for (size_t i = 0; i < params.actors.size(); ++i) {
        RE::Actor* actor = params.actors[i];
        if (!actor) continue;

        SlotSnapshot snap;
        snap.formID      = actor->GetFormID();
        snap.uuid        = PublicFormIDToUUID ? PublicFormIDToUUID(snap.formID) : 0;
        snap.displayName = ThreadDataStore::GetActorDisplayName(actor, "Actor " + std::to_string(i));
        bool isMale = false, hasPenis = false;
        snap.sexLabel    = ResolveActorSexLabel(actor, isMale, hasPenis);
        snap.isMain      = mainFIDs.count(snap.formID) > 0;
        // Match OStim ActorUtil::sort: schlonged actors (males & futas) always sort before non-schlonged actors.
        snap.rank        = hasPenis ? 0 : 1;
        slots.push_back(std::move(snap));
    }

    if (slots.empty()) {
        ReturnLatentString(vm, stackID, expectedEpoch, "");
        return RE::BSScript::LatentStatus::kStarted;
    }

    if (!params.alreadySorted && slots.size() > 1) {
        std::stable_sort(slots.begin(), slots.end(),
                         [](const SlotSnapshot& a, const SlotSnapshot& b) { return a.rank < b.rank; });
    }

    // Extract slot arrays and role strings for prompt + Navigator search.
    std::vector<uint32_t>    slotFormIDs;
    std::vector<std::string> slotNames;
    std::vector<std::string> mainNameVec;
    std::vector<std::string> secNameVec;
    std::vector<int>         dominantSlots;
    nlohmann::json           actorUUIDs       = nlohmann::json::array();
    nlohmann::json           participantsJson = nlohmann::json::array();
    int                      initiatorSlot    = -1;
    int                      biterSlot        = -1;
    int                      targetSlot       = -1;
    bool                     isFemDom         = false;

    const uint32_t initiatorFID = params.initiator ? params.initiator->GetFormID() : 0;
    if (!params.mainActors.empty() && params.mainActors[0]) {
        const uint32_t slot0FID = slots.empty() ? 0 : slots[0].formID;
        isFemDom = ComputeIsFemDom(params.mainActors[0], slot0FID);
    }

    std::vector<std::pair<std::string, std::string>> nameAndSex;
    for (size_t i = 0; i < slots.size(); ++i) {
        const auto& s = slots[i];
        slotFormIDs.push_back(s.formID);
        slotNames.push_back(s.displayName);
        nameAndSex.emplace_back(s.displayName, s.sexLabel);
        if (s.uuid != 0) actorUUIDs.push_back(s.uuid);

        if (s.isMain) {
            mainNameVec.push_back(s.displayName);
            dominantSlots.push_back(static_cast<int>(i));
        } else {
            secNameVec.push_back(s.displayName);
        }
        if (initiatorFID != 0 && s.formID == initiatorFID) {
            initiatorSlot = static_cast<int>(i);
        }
        if (params.biterFormID != 0 && s.formID == params.biterFormID) {
            biterSlot = static_cast<int>(i);
        }
        if (params.targetFormID != 0 && s.formID == params.targetFormID) {
            targetSlot = static_cast<int>(i);
        }

        nlohmann::json pObj;
        pObj["slot"]    = static_cast<int>(i);
        pObj["name"]    = s.displayName;
        pObj["sex"]     = s.sexLabel;
        pObj["anatomy"] = DescribeAnatomyForPrompt(s.sexLabel);
        pObj["role"]    = s.isMain ? "leading" : "receptive/supporting";
        participantsJson.push_back(std::move(pObj));
    }

    // If biterSlot wasn't explicitly resolved in vampire_bite_* modes and requirement checks are active,
    // infer the sole vampire participant as the biter when unambiguous.
    if (biterSlot < 0 &&
        (params.mode == "vampire_bite_nonsexual" || params.mode == "vampire_bite_sexual") &&
        !ActorUtils::IsUnrestrictedNavigation()) {
        int soleVampSlot = -1;
        int vampCount = 0;
        for (size_t i = 0; i < slots.size(); ++i) {
            if (auto* a = RE::TESForm::LookupByID<RE::Actor>(slots[i].formID); a && ActorUtils::IsVampire(a)) {
                soleVampSlot = static_cast<int>(i);
                ++vampCount;
            }
        }
        if (vampCount == 1) {
            biterSlot = soleVampSlot;
        }
    }
    if (targetSlot == biterSlot) {
        targetSlot = -1;
    }
    if (targetSlot < 0 && biterSlot >= 0 && slots.size() == 2 &&
        (params.mode == "vampire_bite_nonsexual" || params.mode == "vampire_bite_sexual")) {
        targetSlot = (biterSlot == 0) ? 1 : 0;
    }

    // Fetch recent npc_thoughts from the requesting NPC — or, when the player is the initiator,
    // from the primary non-player participant so their live physical reaction/intent is visible.
    uint64_t requestorUUID = 0;
    std::string requestorName;
    RE::Actor* reqActor = params.initiator;
    if (!reqActor && !params.mainActors.empty()) reqActor = params.mainActors[0];
    if (reqActor && (!player || reqActor != static_cast<RE::Actor*>(player))) {
        requestorUUID = PublicFormIDToUUID ? PublicFormIDToUUID(reqActor->GetFormID()) : 0;
        requestorName = ThreadDataStore::GetActorDisplayName(reqActor, "");
    }
    if (requestorUUID == 0) {
        const uint32_t playerFID = player ? player->GetFormID() : 0;
        for (const auto& s : slots) {
            if (s.uuid != 0 && s.formID != playerFID) {
                requestorUUID = s.uuid;
                requestorName = s.displayName;
                break;
            }
        }
    }

    std::string currentSceneDesc;
    if (params.threadID >= 0 && !params.isStart) {
        currentSceneDesc = GetSceneDescription(static_cast<uint32_t>(params.threadID));
    }

    std::string furnDisplay = (params.furnitureType.empty() || params.furnitureType == "none" || params.furnitureType == "floor")
        ? "floor / standing (no furniture)"
        : params.furnitureType;

    const bool isVampireBiteMode =
        (params.mode == "vampire_bite_nonsexual" || params.mode == "vampire_bite_sexual");
    const std::string effectiveActivity =
        (params.mode == "care") ? params.activity
                                : (params.mode == "dance" ? std::string("dancing")
                                                          : (isVampireBiteMode ? std::string("vampirebiting")
                                                                               : std::string{}));

    const std::string formattedActorNames = FormatActorList(slotNames);
    const std::string actionDirectionHint = BuildActionDirectionHint(
        params.mode, effectiveActivity, formattedActorNames, nameAndSex, params.danceType, biterSlot, targetSlot);

    const bool slowStart =
        (params.mode == "sex" && params.isStart && !params.isGroupJoin &&
         Config::GetSingleton().ForceSlowStart());

    nlohmann::json promptCtx;
    promptCtx["actorUUIDs"]              = std::move(actorUUIDs);
    promptCtx["participants"]            = std::move(participantsJson);
    promptCtx["actorNames"]              = formattedActorNames;
    promptCtx["mainActorNames"]          = FormatActorList(mainNameVec);
    promptCtx["secondaryActorNames"]     = FormatActorList(secNameVec);
    promptCtx["requestorUUID"]           = requestorUUID;
    promptCtx["requestorName"]           = requestorName;
    promptCtx["mode"]                    = params.mode;
    promptCtx["isStart"]                 = params.isStart;
    promptCtx["isGroupJoin"]             = params.isGroupJoin;
    promptCtx["slowStart"]               = slowStart;
    promptCtx["currentSceneDescription"] = currentSceneDesc;
    promptCtx["intent"]                  = params.intent;
    promptCtx["furniture"]               = furnDisplay;
    promptCtx["activity"]                = effectiveActivity;
    promptCtx["positionGeometry"]        = "";
    promptCtx["actionDirectionHint"]     = actionDirectionHint;
    promptCtx["reasoning"]               = params.reasoning;

    std::string slotSummary;
    for (size_t i = 0; i < slots.size(); ++i) {
        if (!slotSummary.empty()) slotSummary += ", ";
        slotSummary += "Actor " + std::to_string(i) + "='" + slots[i].displayName + "'(" + slots[i].sexLabel +
                       (slots[i].isMain ? ",main)" : ",sec)");
    }
    SKSE::log::info(
        "RagSceneSearchService: start mode='{}' thread={} isStart={} isGroupJoin={} slowStart={} furn='{}'(force={}) "
        "act='{}' intent='{}' danceType='{}' biterSlot={} targetSlot={} slots=[{}]",
        params.mode, params.threadID, params.isStart, params.isGroupJoin, slowStart,
        params.furnitureType, params.forceFurniture,
        effectiveActivity, params.intent, params.danceType, biterSlot, targetSlot, slotSummary);

    const auto tSearchStart        = std::chrono::steady_clock::now();
    const std::string modeCopy     = params.mode;
    const std::string furnCopy     = params.furnitureType;
    const bool        forceFurn    = params.forceFurniture;
    const std::string activityCopy = effectiveActivity;
    const std::string intentCopy   = params.intent;
    const std::string danceTypeCopy = params.danceType;
    const int         threadID     = params.threadID;

    const std::string promptCtxStr = promptCtx.dump();
    auto resolveOnGameThread = [this, vm, stackID, expectedEpoch, slotFormIDs, slotNames,
                                modeCopy, furnCopy, forceFurn, activityCopy, intentCopy, danceTypeCopy,
                                isFemDom, dominantSlots, initiatorSlot, biterSlot, targetSlot, threadID, slowStart, tSearchStart,
                                rerankBaseCtx = std::move(promptCtx)](
                                   std::string normQuery, std::vector<float> queryVec) mutable {
        UI::AddEpochTask(
            expectedEpoch,
            [this, vm, stackID, expectedEpoch, slotFormIDs, slotNames, modeCopy, furnCopy,
             forceFurn, activityCopy, intentCopy, danceTypeCopy, isFemDom, dominantSlots, initiatorSlot,
             biterSlot, targetSlot, threadID, slowStart, tSearchStart, rerankBaseCtx = std::move(rerankBaseCtx),
             normQuery = std::move(normQuery), queryVec = std::move(queryVec)]() mutable {
                ResolveTopKAndRerankOnGameThread(
                    expectedEpoch,
                    tSearchStart,
                    slotFormIDs,
                    slotNames,
                    /*sortActorsInNav=*/false,
                    modeCopy,
                    furnCopy,
                    forceFurn,
                    activityCopy,
                    intentCopy,
                    isFemDom,
                    dominantSlots,
                    initiatorSlot,
                    threadID,
                    normQuery,
                    queryVec,
                    std::move(rerankBaseCtx),
                    [vm, stackID](std::string sceneId) {
                        if (vm && vm->IsWaitingOnLatent(stackID)) {
                            vm->ReturnLatentResult(stackID, RE::BSFixedString(sceneId.c_str()));
                        }
                    },
                    /*inferThreadFurniture=*/false,
                    /*currentSceneIdOverride=*/"",
                    slowStart,
                    danceTypeCopy,
                    biterSlot,
                    targetSlot);
            });
    };

    if (!IsLlmRagAvailable()) {
        resolveOnGameThread({}, {});
        return RE::BSScript::LatentStatus::kStarted;
    }

    RunAsyncQueryAndEmbed(promptCtxStr, slotNames, std::move(resolveOnGameThread));
    return RE::BSScript::LatentStatus::kStarted;
}

void RagSceneSearchService::PrefetchPostUndressScene(
    int threadID,
    const std::vector<RE::Actor*>& actors,
    const std::string& intent) {
    if (threadID < 0 || !IsLlmRagAvailable() || actors.size() < 2) {
        return;
    }

    const UI::SessionEpoch expectedEpoch = UI::GetSessionEpoch();
    auto& store = ThreadDataStore::GetSingleton();
    auto mainActors = store.GetMainActors(threadID);
    std::unordered_set<uint32_t> mainFIDs;
    for (RE::Actor* m : mainActors) {
        if (m) mainFIDs.insert(m->GetFormID());
    }

    std::vector<SlotSnapshot> slots;
    auto* player = RE::PlayerCharacter::GetSingleton();
    for (size_t i = 0; i < actors.size(); ++i) {
        RE::Actor* a = actors[i];
        if (!a) continue;
        SlotSnapshot snap;
        snap.formID      = a->GetFormID();
        snap.uuid        = PublicFormIDToUUID ? PublicFormIDToUUID(snap.formID) : 0;
        snap.displayName = ThreadDataStore::GetActorDisplayName(a, "Actor " + std::to_string(i));
        bool isMale = false, hasPenis = false;
        snap.sexLabel    = ResolveActorSexLabel(a, isMale, hasPenis);
        snap.isMain      = mainFIDs.count(snap.formID) > 0;
        // Match OStim ActorUtil::sort: schlonged actors (males & futas) always sort before non-schlonged actors.
        snap.rank        = hasPenis ? 0 : 1;
        slots.push_back(std::move(snap));
    }
    if (slots.size() > 1) {
        std::stable_sort(slots.begin(), slots.end(),
                         [](const SlotSnapshot& a, const SlotSnapshot& b) { return a.rank < b.rank; });
    }

    std::vector<std::string> slotNames;
    std::vector<std::string> mainNameVec;
    std::vector<std::string> secNameVec;
    std::vector<std::pair<std::string, std::string>> nameAndSex;
    nlohmann::json actorUUIDs       = nlohmann::json::array();
    nlohmann::json participantsJson = nlohmann::json::array();

    for (size_t i = 0; i < slots.size(); ++i) {
        const auto& s = slots[i];
        slotNames.push_back(s.displayName);
        nameAndSex.emplace_back(s.displayName, s.sexLabel);
        if (s.uuid != 0) actorUUIDs.push_back(s.uuid);
        if (s.isMain) mainNameVec.push_back(s.displayName);
        else          secNameVec.push_back(s.displayName);

        nlohmann::json pObj;
        pObj["slot"]    = static_cast<int>(i);
        pObj["name"]    = s.displayName;
        pObj["sex"]     = s.sexLabel;
        pObj["anatomy"] = DescribeAnatomyForPrompt(s.sexLabel);
        pObj["role"]    = s.isMain ? "leading" : "receptive/supporting";
        participantsJson.push_back(std::move(pObj));
    }

    uint64_t requestorUUID = 0;
    std::string requestorName;
    if (!mainActors.empty() && mainActors[0] && (!player || mainActors[0] != static_cast<RE::Actor*>(player))) {
        requestorUUID = PublicFormIDToUUID ? PublicFormIDToUUID(mainActors[0]->GetFormID()) : 0;
        requestorName = ThreadDataStore::GetActorDisplayName(mainActors[0], "");
    }
    if (requestorUUID == 0) {
        const uint32_t playerFID = player ? player->GetFormID() : 0;
        for (const auto& s : slots) {
            if (s.uuid != 0 && s.formID != playerFID) {
                requestorUUID = s.uuid;
                requestorName = s.displayName;
                break;
            }
        }
    }

    const std::string formattedActorNames = FormatActorList(slotNames);
    const std::string actionDirectionHint = BuildActionDirectionHint(
        "sex", "", formattedActorNames, nameAndSex);

    const bool slowStart = Config::GetSingleton().ForceSlowStart();

    nlohmann::json promptCtx;
    promptCtx["actorUUIDs"]              = std::move(actorUUIDs);
    promptCtx["participants"]            = std::move(participantsJson);
    promptCtx["actorNames"]              = formattedActorNames;
    promptCtx["mainActorNames"]          = FormatActorList(mainNameVec);
    promptCtx["secondaryActorNames"]     = FormatActorList(secNameVec);
    promptCtx["requestorUUID"]           = requestorUUID;
    promptCtx["requestorName"]           = requestorName;
    promptCtx["mode"]                    = "sex";
    promptCtx["isStart"]                 = true;
    promptCtx["isGroupJoin"]             = false;
    promptCtx["slowStart"]               = slowStart;
    promptCtx["currentSceneDescription"] = "";
    promptCtx["intent"]                  = intent;
    promptCtx["furniture"]               = "floor / standing (no furniture)";
    promptCtx["activity"]                = "";
    promptCtx["positionGeometry"]        = "";
    promptCtx["actionDirectionHint"]     = actionDirectionHint;
    promptCtx["reasoning"]               = "Undressing finishes and the first intimate stage begins.";

    const std::string promptCtxStr = promptCtx.dump();
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        auto& entry         = m_postUndressPrefetches[threadID];
        entry               = PostUndressPrefetch{};
        entry.epoch         = expectedEpoch;
        entry.inFlight      = true;
        entry.slotNames     = slotNames;
        entry.rerankBaseCtx = std::move(promptCtx);
    }

    SKSE::log::info("RagSceneSearchService: pre-firing post-undress RAG query for thread {}", threadID);

    RunAsyncQueryAndEmbed(
        promptCtxStr,
        slotNames,
        [this, threadID, expectedEpoch](std::string normQuery, std::vector<float> queryVec) {
            std::function<void(std::string, std::vector<float>)> waiter;
            {
                std::lock_guard<std::mutex> lock(m_mutex);
                auto it = m_postUndressPrefetches.find(threadID);
                if (it == m_postUndressPrefetches.end() || it->second.epoch != expectedEpoch) {
                    return;
                }
                it->second.inFlight        = false;
                it->second.ready           = true;
                it->second.normalizedQuery = normQuery;
                it->second.queryVector     = queryVec;
                waiter                     = std::move(it->second.waiter);
                if (waiter) {
                    m_postUndressPrefetches.erase(it);
                }
            }
            if (waiter) {
                waiter(std::move(normQuery), std::move(queryVec));
            }
        });
}

RE::BSScript::LatentStatus RagSceneSearchService::ConsumePostUndressSceneLatent(
    RE::BSScript::Internal::VirtualMachine* vm,
    RE::VMStackID stackID,
    int threadID,
    const std::vector<RE::Actor*>& sortedActors,
    const std::string& intent) {
    const UI::SessionEpoch expectedEpoch = UI::GetSessionEpoch();
    if (!ONavSearchSceneRAG || sortedActors.empty()) {
        if (!ONavSearchSceneRAG) {
            SKSE::log::error(
                "RagSceneSearchService: ONavSearchSceneRAG missing during post-undress search — OStim Navigator is missing or outdated (v2.6.0+ required)");
            RequirementsCheck::GetSingleton().NotifyMissingNavigatorRagOnce();
        }
        ClearPrefetchedPostUndressScene(threadID);
        ReturnLatentString(vm, stackID, expectedEpoch, "");
        return RE::BSScript::LatentStatus::kStarted;
    }

    std::vector<uint32_t> slotFormIDs;
    for (RE::Actor* a : sortedActors) {
        if (a) slotFormIDs.push_back(a->GetFormID());
    }

    auto mainActors = ThreadDataStore::GetSingleton().GetMainActors(threadID);
    bool isFemDom   = false;
    std::vector<int> dominantSlots;
    if (!mainActors.empty() && mainActors[0]) {
        const uint32_t slot0FID = slotFormIDs.empty() ? 0 : slotFormIDs[0];
        isFemDom = ComputeIsFemDom(mainActors[0], slot0FID);
        for (size_t i = 0; i < slotFormIDs.size(); ++i) {
            for (RE::Actor* m : mainActors) {
                if (m && m->GetFormID() == slotFormIDs[i]) {
                    dominantSlots.push_back(static_cast<int>(i));
                }
            }
        }
    }

    const auto tSearchStart = std::chrono::steady_clock::now();
    std::vector<std::string> fallbackSlotNames;
    fallbackSlotNames.reserve(sortedActors.size());
    for (size_t i = 0; i < sortedActors.size(); ++i) {
        if (sortedActors[i]) {
            fallbackSlotNames.push_back(
                ThreadDataStore::GetActorDisplayName(sortedActors[i], "Actor " + std::to_string(i)));
        }
    }

    const bool slowStart = Config::GetSingleton().ForceSlowStart();

    auto makeResolver = [this, vm, stackID, expectedEpoch, tSearchStart, slotFormIDs,
                         intent, isFemDom, dominantSlots, threadID, slowStart](
                            std::vector<std::string> slotNames,
                            nlohmann::json rerankBaseCtx) {
        rerankBaseCtx["slowStart"] = slowStart;
        return [this, vm, stackID, expectedEpoch, tSearchStart, slotFormIDs,
                slotNames = std::move(slotNames), rerankBaseCtx = std::move(rerankBaseCtx),
                intent, isFemDom, dominantSlots, threadID, slowStart](
                   std::string normQuery, std::vector<float> queryVec) mutable {
            UI::AddEpochTask(
                expectedEpoch,
                [this, vm, stackID, expectedEpoch, tSearchStart, slotFormIDs,
                 slotNames = std::move(slotNames), rerankBaseCtx = std::move(rerankBaseCtx),
                 intent, isFemDom, dominantSlots, threadID, slowStart,
                 normQuery = std::move(normQuery), queryVec = std::move(queryVec)]() mutable {
                    ResolveTopKAndRerankOnGameThread(
                        expectedEpoch,
                        tSearchStart,
                        slotFormIDs,
                        slotNames,
                        /*sortActorsInNav=*/false,
                        "sex",
                        "",
                        false,
                        "",
                        intent,
                        isFemDom,
                        dominantSlots,
                        -1,
                        threadID,
                        normQuery,
                        queryVec,
                        std::move(rerankBaseCtx),
                        [vm, stackID, threadID](std::string sceneId) {
                            if (ThreadDataStore::GetSingleton().IsUndressing(threadID)) {
                                ThreadDataStore::GetSingleton().SetUndressing(threadID, false);
                                SKSE::log::info(
                                    "RagSceneSearchService: cleared undressing state on post-undress handoff for thread {} -> '{}'",
                                    threadID, sceneId);
                            }
                            if (vm && vm->IsWaitingOnLatent(stackID)) {
                                vm->ReturnLatentResult(stackID, RE::BSFixedString(sceneId.c_str()));
                            }
                        },
                        /*inferThreadFurniture=*/false,
                        /*currentSceneIdOverride=*/"",
                        slowStart);
                });
        };
    };

    {
        std::lock_guard<std::mutex> lock(m_mutex);
        auto it = m_postUndressPrefetches.find(threadID);
        if (it != m_postUndressPrefetches.end() && it->second.epoch == expectedEpoch) {
            if (it->second.ready) {
                std::string q             = std::move(it->second.normalizedQuery);
                std::vector<float> v      = std::move(it->second.queryVector);
                auto prefetchedSlotNames  = !it->second.slotNames.empty()
                    ? std::move(it->second.slotNames)
                    : std::move(fallbackSlotNames);
                nlohmann::json rerankCtx  = std::move(it->second.rerankBaseCtx);
                m_postUndressPrefetches.erase(it);
                SKSE::log::info("RagSceneSearchService: consumed ready post-undress prefetch for thread {} (zero wait)",
                                threadID);
                auto resolveAndReturn = makeResolver(std::move(prefetchedSlotNames), std::move(rerankCtx));
                resolveAndReturn(std::move(q), std::move(v));
                return RE::BSScript::LatentStatus::kStarted;
            }
            if (it->second.inFlight) {
                SKSE::log::info("RagSceneSearchService: awaiting in-flight post-undress prefetch for thread {}",
                                threadID);
                auto prefetchedSlotNames = !it->second.slotNames.empty()
                    ? it->second.slotNames
                    : fallbackSlotNames;
                nlohmann::json rerankCtx = it->second.rerankBaseCtx;
                it->second.waiter = makeResolver(std::move(prefetchedSlotNames), std::move(rerankCtx));
                return RE::BSScript::LatentStatus::kStarted;
            }
        }
    }

    // No prefetch existed — run a regular latent RAG search.
    RagSearchRequestParams fallbackParams;
    fallbackParams.actors        = sortedActors;
    fallbackParams.alreadySorted = true;
    fallbackParams.mode          = "sex";
    fallbackParams.isStart       = true;
    fallbackParams.intent        = intent;
    fallbackParams.mainActors    = mainActors;
    fallbackParams.threadID      = threadID;
    return SearchSceneLatent(vm, stackID, std::move(fallbackParams));
}

void RagSceneSearchService::ClearPrefetchedPostUndressScene(int threadID) {
    std::lock_guard<std::mutex> lock(m_mutex);
    m_postUndressPrefetches.erase(threadID);
}

void RagSceneSearchService::SearchAfterglowSceneAsync(
    int threadID,
    const std::string& sourceSceneId,
    std::function<void(std::string sceneId)> onComplete) {
    const UI::SessionEpoch expectedEpoch = UI::GetSessionEpoch();

    auto finishEmpty = [expectedEpoch, onComplete]() {
        if (!onComplete) return;
        UI::AddEpochTask(expectedEpoch, [onComplete]() {
            onComplete(std::string{});
        });
    };

    if (threadID < 0 || !g_ostimThreadInterface ||
        !g_ostimThreadInterface->IsThreadValid(static_cast<uint32_t>(threadID)) ||
        !ONavSearchSceneRAG) {
        finishEmpty();
        return;
    }

    constexpr uint32_t kMaxActors = 16;
    OstimNG_API::Thread::ActorData actorBuf[kMaxActors]{};
    const uint32_t actorCount = g_ostimThreadInterface->GetActors(
        static_cast<uint32_t>(threadID), actorBuf, kMaxActors);
    if (actorCount < 2) {
        finishEmpty();
        return;
    }

    auto& store = ThreadDataStore::GetSingleton();
    const auto mainActors = store.GetMainActors(threadID);
    std::unordered_set<uint32_t> mainFIDs;
    for (RE::Actor* m : mainActors) {
        if (m) mainFIDs.insert(m->GetFormID());
    }

    std::vector<uint32_t>    slotFormIDs;
    std::vector<std::string> slotNames;
    std::vector<std::string> mainNameVec;
    std::vector<std::string> secNameVec;
    std::vector<int>         dominantSlots;
    nlohmann::json           actorUUIDs       = nlohmann::json::array();
    nlohmann::json           participantsJson = nlohmann::json::array();
    slotFormIDs.reserve(actorCount);
    slotNames.reserve(actorCount);

    for (uint32_t i = 0; i < actorCount; ++i) {
        RE::Actor* actor = RE::TESForm::LookupByID<RE::Actor>(actorBuf[i].formID);
        if (!actor) continue;

        const uint32_t fid = actor->GetFormID();
        const uint64_t uuid = PublicFormIDToUUID ? PublicFormIDToUUID(fid) : 0;
        const std::string displayName = ThreadDataStore::GetActorDisplayName(actor, "Actor " + std::to_string(i));
        bool isMale = false, hasPenis = false;
        const std::string sexLabel = ResolveActorSexLabel(actor, isMale, hasPenis);
        const bool isMain = mainFIDs.count(fid) > 0;

        slotFormIDs.push_back(fid);
        slotNames.push_back(displayName);
        if (uuid != 0) actorUUIDs.push_back(uuid);
        if (isMain) {
            mainNameVec.push_back(displayName);
            dominantSlots.push_back(static_cast<int>(slotFormIDs.size() - 1));
        } else {
            secNameVec.push_back(displayName);
        }

        nlohmann::json pObj;
        pObj["slot"]    = static_cast<int>(slotFormIDs.size() - 1);
        pObj["name"]    = displayName;
        pObj["sex"]     = sexLabel;
        pObj["anatomy"] = DescribeAnatomyForPrompt(sexLabel);
        pObj["role"]    = isMain ? "leading" : "receptive/supporting";
        participantsJson.push_back(std::move(pObj));
    }

    if (slotFormIDs.size() < 2) {
        finishEmpty();
        return;
    }

    bool isFemDom = false;
    if (!mainActors.empty() && mainActors[0]) {
        isFemDom = ComputeIsFemDom(mainActors[0], slotFormIDs[0]);
    }

    std::string effectiveSourceScene = sourceSceneId;
    if (effectiveSourceScene.empty()) {
        effectiveSourceScene = store.GetLastSceneID(threadID);
    }
    if (effectiveSourceScene.empty()) {
        const char* cur = g_ostimThreadInterface->GetCurrentSceneID(static_cast<uint32_t>(threadID));
        if (cur && cur[0] != '\0') effectiveSourceScene = cur;
    }

    std::string currentSceneDesc = !effectiveSourceScene.empty()
        ? GetSceneDescriptionWithoutPace(static_cast<uint32_t>(threadID), effectiveSourceScene)
        : GetSceneDescriptionWithoutPace(static_cast<uint32_t>(threadID));

    // Infer posture hint from the active scene so the query LLM describes matching afterglow geometry.
    std::string postureHint = "matching their current body posture (cuddling, hugging, kissing softly, or resting)";
    if (ONavSceneHasActorWithTag && !effectiveSourceScene.empty()) {
        const char* sid = effectiveSourceScene.c_str();
        if (ONavSceneHasActorWithTag(sid, "lyingback") ||
            ONavSceneHasActorWithTag(sid, "lyingside") ||
            ONavSceneHasActorWithTag(sid, "lyingfront")) {
            postureHint = "lying down close together (cuddling, spooning, embracing, or resting side by side)";
        } else if (ONavSceneHasActorWithTag(sid, "sitting") ||
                   ONavSceneHasActorWithTag(sid, "kneeling")) {
            postureHint = "sitting or kneeling close together (embracing, cuddling, kissing softly, or resting)";
        } else if (ONavSceneHasActorWithTag(sid, "standing")) {
            postureHint = "standing close together (hugging, holding each other, or kissing softly)";
        }
    }

    // Infer readable surface label for the query LLM from scene description/furniture flag.
    std::string furnDisplay = "floor / same surface";
    {
        std::string lowerDesc = currentSceneDesc;
        std::transform(lowerDesc.begin(), lowerDesc.end(), lowerDesc.begin(),
                       [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
        if (lowerDesc.find("bed") != std::string::npos)         furnDisplay = "bed";
        else if (lowerDesc.find("bench") != std::string::npos)  furnDisplay = "bench";
        else if (lowerDesc.find("chair") != std::string::npos)  furnDisplay = "chair";
        else if (lowerDesc.find("throne") != std::string::npos) furnDisplay = "throne";
        else if (lowerDesc.find("couch") != std::string::npos)  furnDisplay = "couch";
        else if (lowerDesc.find("table") != std::string::npos)  furnDisplay = "table";
        else if (lowerDesc.find("wall") != std::string::npos)   furnDisplay = "wall";
        else if (ONavSceneHasFurniture && !effectiveSourceScene.empty() &&
                 ONavSceneHasFurniture(effectiveSourceScene.c_str())) {
            furnDisplay = "same furniture as ongoing scene";
        }
    }

    Intent intentEnum = store.GetIntent(threadID);
    std::string intentStr = (intentEnum != Intent::Unset) ? std::string(IntentToString(intentEnum)) : std::string{};

    auto* player = RE::PlayerCharacter::GetSingleton();
    uint64_t requestorUUID = 0;
    std::string requestorName;
    for (RE::Actor* m : mainActors) {
        if (m && (!player || m != static_cast<RE::Actor*>(player))) {
            requestorUUID = PublicFormIDToUUID ? PublicFormIDToUUID(m->GetFormID()) : 0;
            requestorName = ThreadDataStore::GetActorDisplayName(m, "");
            break;
        }
    }
    if (requestorUUID == 0) {
        for (uint32_t fid : slotFormIDs) {
            RE::Actor* a = RE::TESForm::LookupByID<RE::Actor>(fid);
            if (a && (!player || a != static_cast<RE::Actor*>(player))) {
                requestorUUID = PublicFormIDToUUID ? PublicFormIDToUUID(fid) : 0;
                requestorName = ThreadDataStore::GetActorDisplayName(a, "");
                break;
            }
        }
    }

    const auto tSearchStart = std::chrono::steady_clock::now();

    nlohmann::json promptCtx;
    promptCtx["actorUUIDs"]              = std::move(actorUUIDs);
    promptCtx["participants"]            = std::move(participantsJson);
    promptCtx["actorNames"]              = FormatActorList(slotNames);
    promptCtx["mainActorNames"]          = FormatActorList(mainNameVec);
    promptCtx["secondaryActorNames"]     = FormatActorList(secNameVec);
    promptCtx["requestorUUID"]           = requestorUUID;
    promptCtx["requestorName"]           = requestorName;
    promptCtx["mode"]                    = "afterglow";
    promptCtx["isStart"]                 = false;
    promptCtx["isGroupJoin"]             = false;
    promptCtx["slowStart"]               = false;
    promptCtx["currentSceneDescription"] = currentSceneDesc;
    promptCtx["intent"]                  = intentStr;
    promptCtx["furniture"]               = furnDisplay;
    promptCtx["activity"]                = "";
    promptCtx["positionGeometry"]        = postureHint;
    promptCtx["actionDirectionHint"]     = "";
    promptCtx["reasoning"]               =
        "Climax just finished. Move into a calm, non-sexual post-climax afterglow pose "
        "(cuddling, hugging, gentle kissing, spooning, or resting together) matching their current posture and emotional tone.";

    const std::string promptCtxStr = promptCtx.dump();

    auto runNavOnGameThread = [this, expectedEpoch, threadID, slotFormIDs, slotNames,
                               intentStr, isFemDom, dominantSlots, effectiveSourceScene,
                               tSearchStart, onComplete, rerankBaseCtx = std::move(promptCtx)](
                                  std::string normQuery, std::vector<float> queryVec) mutable {
        UI::AddEpochTask(
            expectedEpoch,
            [this, expectedEpoch, threadID, slotFormIDs, slotNames, intentStr, isFemDom,
             dominantSlots, effectiveSourceScene, tSearchStart, onComplete,
             rerankBaseCtx = std::move(rerankBaseCtx),
             normQuery = std::move(normQuery), queryVec = std::move(queryVec)]() mutable {
                if (!g_ostimThreadInterface ||
                    !g_ostimThreadInterface->IsThreadValid(static_cast<uint32_t>(threadID))) {
                    if (onComplete) onComplete(std::string{});
                    return;
                }
                ResolveTopKAndRerankOnGameThread(
                    expectedEpoch,
                    tSearchStart,
                    slotFormIDs,
                    slotNames,
                    /*sortActorsInNav=*/false,
                    "afterglow",
                    "",
                    /*forceFurniture=*/true,
                    "",
                    intentStr,
                    isFemDom,
                    dominantSlots,
                    /*initiatorSlot=*/-1,
                    threadID,
                    normQuery,
                    queryVec,
                    std::move(rerankBaseCtx),
                    [threadID, effectiveSourceScene, tSearchStart, onComplete](std::string sceneId) {
                        if (!g_ostimThreadInterface ||
                            !g_ostimThreadInterface->IsThreadValid(static_cast<uint32_t>(threadID))) {
                            sceneId.clear();
                        }
                        const auto totalMs = std::chrono::duration_cast<std::chrono::milliseconds>(
                            std::chrono::steady_clock::now() - tSearchStart).count();
                        SKSE::log::info(
                            "RagSceneSearchService: afterglow resolved scene='{}' for thread {} (source='{}', total={}ms)",
                            sceneId, threadID, effectiveSourceScene, totalMs);
                        if (onComplete) {
                            onComplete(std::move(sceneId));
                        }
                    },
                    /*inferThreadFurniture=*/true,
                    effectiveSourceScene);
            });
    };

    if (!IsLlmRagAvailable()) {
        SKSE::log::info(
            "RagSceneSearchService: afterglow RAG LLM unavailable for thread {} — running direct Navigator afterglow search",
            threadID);
        runNavOnGameThread({}, {});
        return;
    }

    SKSE::log::info(
        "RagSceneSearchService: starting afterglow RAG search for thread {} (source='{}', intent='{}', furn='{}')",
        threadID, effectiveSourceScene, intentStr, furnDisplay);

    RunAsyncQueryAndEmbed(promptCtxStr, slotNames, std::move(runNavOnGameThread));
}

}  // namespace OStimNet
