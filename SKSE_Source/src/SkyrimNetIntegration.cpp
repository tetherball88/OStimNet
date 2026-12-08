#include "PCH.h"

#include "SkyrimNetIntegration.h"
#include "SkyrimNetDecisions.h"
#include "api/OstimNG-API-Thread.h"
#include "api/OStimNavigator_PublicAPI.h"
#include "api/SkyrimNet_PublicAPI.h"
#include "ConfirmationModal.h"
#include "JsonService.h"
#include "OCumOverlayReader.h"
#include "OStimEventHelpers.h"
#include "OStimEventListener.h"
#include "ActorUtils.h"
#include "LocationScanService.h"
#include "PulloutService.h"
#include "OVirginityService.h"
#include "ui/RetryModal.h"
#include "ui/SessionEpoch.h"

#include <algorithm>
#include <map>
#include <unordered_set>

// Definition for the extern declared in api/OstimNG-API-Thread.h.
// All other files that include api/OstimNG-API-Thread.h reference this.
OstimNG_API::Thread::IThreadInterface* g_ostimThreadInterface = nullptr;

namespace OStimNet::SkyrimNetIntegration {

bool InitSkyrimNetAPI() {
    return FindFunctions();
}

int GetSkyrimNetAPIVersion() {
    return PublicGetVersion ? PublicGetVersion() : 0;
}

std::string GetPluginConfig(const char* plugin) {
    if (!PublicGetPluginConfig) return {};
    return PublicGetPluginConfig(plugin);
}

std::string GetPluginConfigValue(const char* plugin, const char* path, const char* defaultValue) {
    if (!PublicGetPluginConfigValue) return defaultValue;
    return PublicGetPluginConfigValue(plugin, path, defaultValue);
}

namespace {
// Wraps PublicRegisterDecorator + success/failure logging in one call.
void RegisterDecorator(const char* name, const char* description,
                       std::function<std::string(RE::Actor*)> callback) {
    bool ok = PublicRegisterDecorator(name, description, std::move(callback));
    if (ok)
        SKSE::log::info("SkyrimNetIntegration::Register: decorator '{}' registered successfully", name);
    else
        SKSE::log::error("SkyrimNetIntegration::Register: failed to register decorator '{}' (name conflict or null callback)", name);
}

// Returns true (and trace-logs) if actor is NOT in OStimActorCountFaction.
// Use as a pre-check for decorators that require an active ongoing encounter.
bool IsNotInOngoingEncounter(RE::Actor* actor, const char* decoratorName) {
    if (!ActorUtils::IsInFactionByEditorID(actor, "OStimActorCountFaction")) {
        SKSE::log::trace("{}: actor '{}' (0x{:08X}) -> unavailable (not in OStimActorCountFaction)",
            decoratorName, actor->GetName() ? actor->GetName() : "(unnamed)", actor->GetFormID());
        return true;
    }
    return false;
}

// Returns the SkyrimNet UUID for an actor pointer,
// using the actor's base FormID (which SkyrimNet tracks by base, not ref).
// Returns 0 if actor is null or PublicFormIDToUUID is null.
uint64_t ActorToUUID(RE::Actor* actor) {
    if (!actor || !PublicFormIDToUUID) {
        SKSE::log::info("ActorToUUID: null actor or PublicFormIDToUUID");
        return 0;
    }
    uint64_t uuid = PublicFormIDToUUID(actor->GetFormID());
    return uuid;
}

// Returns the SkyrimNet UUID for an actor identified by their reference FormID,
// using the actor's base FormID (which SkyrimNet tracks by base, not ref).
// Returns 0 if the actor cannot be found or PublicFormIDToUUID is null.
uint64_t ActorRefIDToUUID(RE::FormID refFormID) {
    if (!PublicFormIDToUUID) {
        SKSE::log::info("ActorRefIDToUUID: PublicFormIDToUUID is null, returning 0 for refFormID=0x{:08X}", refFormID);
        return 0;
    }
    auto* actor = RE::TESForm::LookupByID<RE::Actor>(refFormID);
    if (!actor) {
        SKSE::log::info("ActorRefIDToUUID: actor lookup failed for refFormID=0x{:08X}", refFormID);
        return 0;
    }
    return ActorToUUID(actor);
}

// Appends a SkyrimNet Actions v2.0 `choicesFrom` actor object
// ({value, uuid, label, display}) to `arr`, deduplicated by UUID.
void AppendActorChoice(nlohmann::json& arr, std::unordered_set<uint64_t>& seen, RE::Actor* a) {
    if (!a) return;
    const uint64_t uuid = ActorToUUID(a);
    if (uuid == 0 || !seen.insert(uuid).second) return;
    const std::string name = OStimNet::ThreadDataStore::GetActorDisplayName(a, "");
    if (name.empty()) return;
    auto* player = static_cast<RE::Actor*>(RE::PlayerCharacter::GetSingleton());
    const bool isPlayer = (player && a == player);
    arr.push_back({
        {"value", uuid},
        {"uuid", uuid},
        {"label", isPlayer ? (name + " (Player)") : name},
        {"display", name}
    });
}

// Builds a SkyrimNet Actions v2.0 `choicesFrom` array of enabled sexual intents,
// optionally excluding `excludeIntent` (lowercased, e.g. the thread's current intent).
nlohmann::json BuildSexualIntentChoices(const std::string& excludeIntent) {
    auto arr = nlohmann::json::array();
    auto pushIntent = [&](const char* value, const char* label) {
        if (!excludeIntent.empty() && excludeIntent == value) return;
        arr.push_back({{"value", value}, {"label", label}, {"display", value}});
    };
    pushIntent("romantic", "romantic — consensual and affectionate (requires emotional investment)");
    pushIntent("lustful", "lustful — consensual, purely physical desire (no emotional strings)");
    pushIntent("transactional", "transactional — sex as a service exchanged for coin, favor, leverage, or desperation");
    pushIntent("dom", "dom — consensual dominant/submissive power dynamic (both parties must suit their role)");
    if (OStimNet::Config::GetSingleton().EnableAggressiveIntent()) {
        pushIntent("aggressive", "aggressive — non-consensual encounter (assault; NEVER a consensual dom power dynamic)");
    }
    return arr;
}

// Builds a SkyrimNet Actions v2.0 `choicesFrom` array of enabled non-sexual vampire bite intents.
nlohmann::json BuildVampireBiteIntentChoices() {
    auto arr = nlohmann::json::array();
    auto pushIntent = [&](const char* value, const char* label) {
        arr.push_back({{"value", value}, {"label", label}, {"display", value}});
    };
    pushIntent("platonic", "platonic — pragmatic, survival, or trusted ally blood donation without romantic or erotic charge");
    pushIntent("romantic", "romantic — tender, devoted, emotionally intimate blood-sharing embrace");
    pushIntent("lustful", "lustful — sensual, intoxicating, physically charged neck bite driven by desire");
    pushIntent("transactional", "transactional — blood feeding given or taken in exchange for coin, favors, protection, or a bargain");
    pushIntent("dom", "dom — consensual dominant/submissive blood-feeding dynamic (commanding master/mistress and willingly yielding thrall/partner)");
    if (OStimNet::Config::GetSingleton().EnableAggressiveIntent()) {
        pushIntent("aggressive", "aggressive — non-consensual, predatory, or forceful vampire feeding overpowering or coercing the target");
    }
    return arr;
}



bool HasInstalledDanceScenes() {
    if (ONavHasMatchingDanceScenes) {
        const auto& cfg = OStimNet::Config::GetSingleton();
        return ONavHasMatchingDanceScenes(
            cfg.DanceRequiredTags().c_str(),
            cfg.DanceExcludedTags().c_str());
    }
    if (ONavHasDanceScenes) {
        return ONavHasDanceScenes();
    }
    if (ONavGetAllActions) {
        const char* allActions = ONavGetAllActions("");
        if (allActions && std::string_view(allActions).find("\"dancing\"") != std::string_view::npos) {
            return true;
        }
    }
    return false;
}

std::vector<std::string> GetInstalledDanceTypes(uint32_t actorCount, const std::string& excludeSceneId) {
    std::vector<std::string> out;
    if (!ONavGetMatchingDanceTypes) return out;
    const auto& cfg = OStimNet::Config::GetSingleton();
    const char* raw = ONavGetMatchingDanceTypes(
        cfg.DanceRequiredTags().c_str(),
        cfg.DanceExcludedTags().c_str(),
        actorCount,
        excludeSceneId.c_str());
    if (!raw || raw[0] == '\0') return out;
    auto parsed = nlohmann::json::parse(raw, nullptr, /*allow_exceptions=*/false);
    if (!parsed.is_array()) return out;
    out.reserve(parsed.size());
    for (const auto& item : parsed) {
        if (item.is_string()) {
            const std::string s = item.get<std::string>();
            if (!s.empty()) out.push_back(s);
        }
    }
    return out;
}

std::string JoinDanceTypesCsv(const std::vector<std::string>& types) {
    std::string out;
    for (size_t i = 0; i < types.size(); ++i) {
        if (i > 0) out += ", ";
        out += types[i];
    }
    return out;
}

bool HasInstalledVampireBiteScenes(bool allowSexual, bool allowNonSexual) {
    if (ONavHasVampireBiteScenes) {
        return ONavHasVampireBiteScenes(allowSexual, allowNonSexual);
    }
    if (ONavGetAllActions) {
        const char* allActions = ONavGetAllActions("");
        if (allActions && std::string_view(allActions).find("\"vampirebiting\"") != std::string_view::npos) {
            return true;
        }
    }
    return false;
}

bool CanPairVampireBiteDirection(RE::Actor* biter, RE::Actor* target) {
    if (!biter || !target || biter == target || biter->IsChild() || target->IsChild()) return false;
    if (!OStimNet::ActorUtils::IsVampire(biter)) return false;

    const uint32_t fids[2] = {biter->GetFormID(), target->GetFormID()};
    const bool allowSF = OStimNet::Config::GetSingleton().AllowSpawnedFurniture();
    if (ONavHasCompatibleVampireBiteScene) {
        return ONavHasCompatibleVampireBiteScene(
            fids, 2, /*sortActorsForOStim=*/true, "none", /*inferThreadFurniture=*/false,
            /*allowSexual=*/false, /*allowNonSexual=*/true, allowSF, "",
            biter->GetFormID(), target->GetFormID());
    }
    if (ONavGetSetupActions) {
        const char* raw = ONavGetSetupActions(fids, 2, "none", "");
        if (raw && std::string_view(raw).find("\"vampirebiting\"") != std::string_view::npos) {
            return true;
        }
        const uint32_t swapped[2] = {target->GetFormID(), biter->GetFormID()};
        const char* rawSwapped = ONavGetSetupActions(swapped, 2, "none", "");
        return rawSwapped && std::string_view(rawSwapped).find("\"vampirebiting\"") != std::string_view::npos;
    }
    return false;
}

bool CanPairVampireBitePreStart(RE::Actor* a, RE::Actor* b) {
    if (!a || !b || a == b || a->IsChild() || b->IsChild()) return false;
    return CanPairVampireBiteDirection(a, b) || CanPairVampireBiteDirection(b, a);
}

bool CanThreadVampireBite(int threadID, uint32_t requiredBiterFID = 0, uint32_t requiredTargetFID = 0) {
    if (threadID < 0) return false;
    if (requiredBiterFID != 0 && requiredBiterFID == requiredTargetFID) return false;

    auto& store = OStimNet::ThreadDataStore::GetSingleton();
    const ThreadType tt = store.GetThreadType(threadID);
    if (tt == ThreadType::Unset || store.IsUndressing(threadID)) return false;

    std::vector<uint32_t> fids;
    if (g_ostimThreadInterface && g_ostimThreadInterface->IsThreadValid(static_cast<uint32_t>(threadID))) {
        constexpr uint32_t kMaxActors = 16;
        OstimNG_API::Thread::ActorData buf[kMaxActors]{};
        const uint32_t count = g_ostimThreadInterface->GetActors(static_cast<uint32_t>(threadID), buf, kMaxActors);
        fids.reserve(count);
        for (uint32_t i = 0; i < count; ++i) {
            if (buf[i].formID != 0) fids.push_back(buf[i].formID);
        }
    }
    if (fids.empty()) {
        for (RE::FormID fid : store.GetActorFormIDs(threadID)) {
            if (fid != 0) fids.push_back(fid);
        }
    }
    if (fids.size() < 2) return false;

    auto containsFID = [&](uint32_t fid) {
        return std::find(fids.begin(), fids.end(), fid) != fids.end();
    };
    if (requiredTargetFID != 0 && !containsFID(requiredTargetFID)) {
        return false;
    }

    std::vector<uint32_t> candidateBiterFIDs;
    if (requiredBiterFID != 0) {
        if (!containsFID(requiredBiterFID)) return false;
        auto* biterActor = RE::TESForm::LookupByID<RE::Actor>(requiredBiterFID);
        if (!biterActor || !OStimNet::ActorUtils::IsVampire(biterActor)) return false;
        candidateBiterFIDs.push_back(requiredBiterFID);
    } else {
        for (uint32_t fid : fids) {
            if (fid == requiredTargetFID) continue;
            if (auto* a = RE::TESForm::LookupByID<RE::Actor>(fid); a && OStimNet::ActorUtils::IsVampire(a)) {
                candidateBiterFIDs.push_back(fid);
            }
        }
    }
    if (candidateBiterFIDs.empty()) return false;

    const bool isSexualThread = (tt == ThreadType::Sexual);
    const bool allowSexual    = isSexualThread;
    const bool allowNonSexual = true;
    const bool allowSF        = OStimNet::Config::GetSingleton().AllowSpawnedFurniture();

    std::string curScene = store.GetLastSceneID(threadID);
    if (curScene.empty() && g_ostimThreadInterface &&
        g_ostimThreadInterface->IsThreadValid(static_cast<uint32_t>(threadID))) {
        if (const char* live = g_ostimThreadInterface->GetCurrentSceneID(static_cast<uint32_t>(threadID))) {
            curScene = live;
        }
    }

    if (ONavHasCompatibleVampireBiteScene) {
        for (uint32_t biterFID : candidateBiterFIDs) {
            if (ONavHasCompatibleVampireBiteScene(
                    fids.data(), static_cast<uint32_t>(fids.size()),
                    /*sortActorsForOStim=*/false, "", /*inferThreadFurniture=*/true,
                    allowSexual, allowNonSexual, allowSF, curScene.c_str(),
                    biterFID, requiredTargetFID)) {
                return true;
            }
        }
        return false;
    }
    if (ONavGetThreadActions) {
        const char* raw = ONavGetThreadActions(static_cast<uint32_t>(threadID), "");
        return raw && std::string_view(raw).find("\"vampirebiting\"") != std::string_view::npos;
    }
    return false;
}

std::string ComputeThreadPaceTier(int threadID, ThreadType threadType) {
    if (threadType != ThreadType::Sexual || !g_ostimThreadInterface) return "";
    uint32_t uid = static_cast<uint32_t>(threadID);
    if (!g_ostimThreadInterface->IsThreadValid(uid) || g_ostimThreadInterface->IsTransition(uid)) return "";
    if (OStimNet::ThreadDataStore::GetSingleton().IsUndressing(threadID)) {
        return "";
    }
    int32_t maxSpeed = g_ostimThreadInterface->GetMaxSpeed(uid);
    if (maxSpeed <= 0) return "";
    int32_t currentSpeed = std::clamp(g_ostimThreadInterface->GetCurrentSpeed(uid), 0, maxSpeed);
    float norm = static_cast<float>(currentSpeed) / static_cast<float>(maxSpeed);
    if (norm <= 0.25f) return "slow";
    if (norm >= 0.66f) return "fast";
    return "moderate";
}

// Resolves penis/breast/butt/thigh-focused actions in the thread's current OStim scene
// to [{"action": "...", "part": "penis"|"breasts"|"butt"|"thighs", "actorUUID": <owner>, "partnerUUID": <other>}], deduplicated.
nlohmann::json ComputeActiveBodyParts(int threadID) {
    auto out = nlohmann::json::array();
    if (!g_ostimThreadInterface || !ONavGetSceneActionsDetailed || !PublicFormIDToUUID) return out;

    const uint32_t uid = static_cast<uint32_t>(threadID);
    if (!g_ostimThreadInterface->IsThreadValid(uid) || g_ostimThreadInterface->IsTransition(uid)) return out;

    const char* sceneId = g_ostimThreadInterface->GetCurrentSceneID(uid);
    if (!sceneId || sceneId[0] == '\0') return out;

    constexpr uint32_t kMaxActors = 16;
    OstimNG_API::Thread::ActorData actorBuf[kMaxActors]{};
    const uint32_t actorCount = g_ostimThreadInterface->GetActors(uid, actorBuf, kMaxActors);
    if (actorCount == 0) return out;

    const char* detailedJson = ONavGetSceneActionsDetailed(sceneId);
    if (!detailedJson || detailedJson[0] == '\0') return out;

    try {
        auto parsed = nlohmann::json::parse(detailedJson);
        if (!parsed.is_array()) return out;

        auto resolveSlotUUID = [&](const nlohmann::json& item, const char* field) -> uint64_t {
            if (!item.contains(field) || !item[field].is_number_integer()) return 0;
            const int slot = item[field].get<int>();
            if (slot < 0 || static_cast<uint32_t>(slot) >= actorCount) return 0;
            return ActorRefIDToUUID(actorBuf[slot].formID);
        };

        std::unordered_set<std::string> seen;
        std::unordered_set<std::string> deepthroatPairs;
        auto pushEntry = [&](const char* actionGroup, const char* part, const nlohmann::json& item, const char* ownerField) {
            const char* partnerField = (std::string_view(ownerField) == "actor") ? "target" : "actor";
            const uint64_t ownerUUID = resolveSlotUUID(item, ownerField);
            const uint64_t partnerUUID = resolveSlotUUID(item, partnerField);
            if (ownerUUID == 0 || partnerUUID == 0) return;
            const std::string dedupKey = std::string(actionGroup) + ":" + std::to_string(ownerUUID) + ":" + std::to_string(partnerUUID);
            if (!seen.insert(dedupKey).second) return;
            out.push_back({{"action", actionGroup}, {"part", part}, {"actorUUID", ownerUUID}, {"partnerUUID", partnerUUID}});
        };

        // First pass: detect deepthroating so we can suppress duplicate blowjob cues for the same pair.
        for (const auto& item : parsed) {
            if (!item.is_object() || !item.contains("type") || !item["type"].is_string()) continue;
            std::string action = item["type"].get<std::string>();
            std::transform(action.begin(), action.end(), action.begin(),
                           [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
            if (action == "deepthroating") {
                const uint64_t ownerUUID = resolveSlotUUID(item, "target");
                const uint64_t partnerUUID = resolveSlotUUID(item, "actor");
                if (ownerUUID != 0 && partnerUUID != 0) {
                    deepthroatPairs.insert(std::to_string(ownerUUID) + ":" + std::to_string(partnerUUID));
                }
            }
        }

        for (const auto& item : parsed) {
            if (!item.is_object() || !item.contains("type") || !item["type"].is_string()) continue;

            std::string action = item["type"].get<std::string>();
            std::transform(action.begin(), action.end(), action.begin(),
                           [](unsigned char c) { return static_cast<char>(std::tolower(c)); });

            // Penis
            if (action == "vaginalsex") {
                pushEntry("vaginalsex", "penis", item, "actor");
            } else if (action == "analsex") {
                pushEntry("analsex", "penis", item, "actor");
            } else if (action == "deepthroating") {
                pushEntry("deepthroating", "penis", item, "target");
            } else if (action == "blowjob" || action == "3pp_kissfellatio1" || action == "3pp_kissfellatio2") {
                const uint64_t ownerUUID = resolveSlotUUID(item, "target");
                const uint64_t partnerUUID = resolveSlotUUID(item, "actor");
                if (ownerUUID != 0 && partnerUUID != 0 &&
                    !deepthroatPairs.contains(std::to_string(ownerUUID) + ":" + std::to_string(partnerUUID))) {
                    pushEntry("blowjob", "penis", item, "target");
                }
            } else if (action == "penilelicking" || action == "3pp_lickingpenis") {
                pushEntry("penilelicking", "penis", item, "target");
            } else if (action == "handjob") {
                pushEntry("handjob", "penis", item, "target");
            } else if (action == "footjob") {
                pushEntry("footjob", "penis", item, "target");
            } else if (action == "tailjob") {
                pushEntry("tailjob", "penis", item, "target");
            } else if (action == "rubbingpenisagainstface") {
                pushEntry("rubbingpenisagainstface", "penis", item, "actor");
            } else if (action == "grindingpenis") {
                pushEntry("grindingpenis", "penis", item, "target");
            } else if (action == "gropingtesticles" || action == "3pp_gropingtesticles") {
                pushEntry("gropingtesticles", "penis", item, "target");
            } else if (action == "testicularlicking") {
                pushEntry("testicularlicking", "penis", item, "target");
            }
            // Breasts
            else if (action == "boobjob" || action == "3pp_boobjob") {
                pushEntry("boobjob", "breasts", item, "actor");
                pushEntry("boobjob_penis", "penis", item, "target");
            } else if (action == "breastsmothering") {
                pushEntry("breastsmothering", "breasts", item, "actor");
            } else if (action == "breastsliding") {
                pushEntry("breastsliding", "breasts", item, "actor");
            } else if (action == "gropingbreast" || action == "3pp_gropingbreast") {
                pushEntry("gropingbreast", "breasts", item, "target");
            } else if (action == "breastslapping") {
                pushEntry("breastslapping", "breasts", item, "target");
            } else if (action == "suckingnipple" || action == "lickingnipple") {
                pushEntry("suckingnipple", "breasts", item, "target");
            }
            // Butt
            else if (action == "buttjob" || action == "3pp_buttjob") {
                pushEntry("buttjob", "butt", item, "actor");
                pushEntry("buttjob_penis", "penis", item, "target");
            } else if (action == "buttsmothering") {
                pushEntry("buttsmothering", "butt", item, "actor");
            } else if (action == "gropingbutt" || action == "3pp_gropingbutt") {
                pushEntry("gropingbutt", "butt", item, "target");
            } else if (action == "spanking") {
                pushEntry("spanking", "butt", item, "target");
            } else if (action == "rimjob" || action == "anallicking") {
                pushEntry("rimjob", "butt", item, "target");
            }
            // Thighs
            else if (action == "thighjob") {
                pushEntry("thighjob", "thighs", item, "actor");
                pushEntry("thighjob_penis", "penis", item, "target");
            } else if (action == "grindingthigh") {
                pushEntry("grindingthigh", "thighs", item, "target");
            } else if (action == "holdingthigh") {
                pushEntry("holdingthigh", "thighs", item, "target");
            }
        }
    } catch (const std::exception& e) {
        SKSE::log::warn("ComputeActiveBodyParts: failed to parse detailed actions for '{}': {}", sceneId, e.what());
    }

    return out;
}

// Returns the deduplicated SkyrimNet UUIDs of actors actively involved in a canonical
// `vaginalsex` action in the thread's current OStim scene (empty for foreplay/oral/anal/solo).
nlohmann::json ComputeVaginalIntercourseActors(int threadID) {
    auto out = nlohmann::json::array();
    if (!g_ostimThreadInterface || !ONavGetSceneActionsDetailed || !PublicFormIDToUUID) return out;

    const uint32_t uid = static_cast<uint32_t>(threadID);
    if (!g_ostimThreadInterface->IsThreadValid(uid) || g_ostimThreadInterface->IsTransition(uid)) return out;

    const char* sceneId = g_ostimThreadInterface->GetCurrentSceneID(uid);
    if (!sceneId || sceneId[0] == '\0') return out;

    constexpr uint32_t kMaxActors = 16;
    OstimNG_API::Thread::ActorData actorBuf[kMaxActors]{};
    const uint32_t actorCount = g_ostimThreadInterface->GetActors(uid, actorBuf, kMaxActors);
    if (actorCount < 2) return out;

    const char* detailedJson = ONavGetSceneActionsDetailed(sceneId);
    if (!detailedJson || detailedJson[0] == '\0') return out;

    auto parsed = nlohmann::json::parse(detailedJson, nullptr, /*allow_exceptions=*/false);
    if (parsed.is_discarded() || !parsed.is_array()) return out;

    std::unordered_set<uint64_t> seen;
    auto addSlot = [&](const nlohmann::json& item, const char* field) {
        if (!item.contains(field) || !item[field].is_number_integer()) return;
        const int slot = item[field].get<int>();
        if (slot < 0 || static_cast<uint32_t>(slot) >= actorCount) return;
        const uint64_t uuid = ActorRefIDToUUID(actorBuf[slot].formID);
        if (uuid != 0 && seen.insert(uuid).second) {
            out.push_back(uuid);
        }
    };

    for (const auto& item : parsed) {
        if (!item.is_object() || !item.contains("type") || !item["type"].is_string()) continue;
        std::string action = item["type"].get<std::string>();
        std::transform(action.begin(), action.end(), action.begin(),
                       [](unsigned char c) { return static_cast<char>(std::tolower(static_cast<unsigned char>(c))); });
        if (action == "vaginalsex") {
            addSlot(item, "actor");
            addSlot(item, "target");
        }
    }
    return out;
}

// Builds the JSON object for a single active scene (shared by ostimnet_active_scenes
// and ostimnet_actor_scene).
nlohmann::json BuildSceneJson(const OStimNet::ThreadDataStore::ActiveSceneInfo& scene) {
    nlohmann::json s;
    s["threadID"]    = scene.threadID;
    s["description"] = OStimNet::GetSceneDescription(static_cast<uint32_t>(scene.threadID));
    s["intent"]      = OStimNet::IntentToString(OStimNet::ThreadDataStore::GetSingleton().GetIntent(scene.threadID));
    auto& store      = OStimNet::ThreadDataStore::GetSingleton();
    const ThreadType tt = store.GetThreadType(scene.threadID);
    bool isSexualVal = (tt == ThreadType::Sexual);
    s["isSexual"]    = isSexualVal;
    s["threadType"]  = ThreadTypeToString(tt);
    s["paceTier"]    = ComputeThreadPaceTier(scene.threadID, tt);
    s["activeBodyParts"] = (isSexualVal && OStimNet::Config::GetSingleton().EnableBodyPartSizeCues())
        ? ComputeActiveBodyParts(scene.threadID)
        : nlohmann::json::array();
    auto vaginalActors = isSexualVal ? ComputeVaginalIntercourseActors(scene.threadID) : nlohmann::json::array();
    s["hasVaginalIntercourse"] = !vaginalActors.empty();
    s["vaginalActors"]         = std::move(vaginalActors);

    auto actors = nlohmann::json::array();
    for (auto formID : scene.actorFormIDs) {
        uint64_t uuid = ActorRefIDToUUID(formID);
        if (uuid != 0) actors.push_back(uuid);
    }
    s["actors"] = std::move(actors);

    auto spectators = nlohmann::json::array();
    for (auto formID : OStimNet::ThreadDataStore::GetSingleton().GetSpectatorFormIDs(scene.threadID)) {
        uint64_t uuid = ActorRefIDToUUID(formID);
        if (uuid != 0) spectators.push_back(uuid);
    }
    s["spectators"] = std::move(spectators);

    auto mainActors = nlohmann::json::array();
    std::vector<std::string> mainActorNames;
    if (PublicFormIDToUUID) {
        const auto assignedMain = store.GetMainActors(scene.threadID);
        // Fall back to all actors when roles haven't been assigned yet
        // (e.g. LLM evaluation still in flight, or non-OStimNet thread).
        const auto sourcePtrs = assignedMain.empty()
            ? store.GetActorPtrs(scene.threadID)
            : assignedMain;
        for (auto* actor : sourcePtrs) {
            if (!actor) continue;
            uint64_t uuid = ActorToUUID(actor);
            if (uuid != 0) {
                mainActors.push_back(uuid);
                mainActorNames.push_back(OStimNet::ThreadDataStore::GetActorDisplayName(actor, ""));
            }
        }
    }
    s["mainActors"]     = std::move(mainActors);
    s["mainActorNames"] = OStimNet::FormatActorList(mainActorNames);

    auto secondaryActors = nlohmann::json::array();
    std::vector<std::string> secondaryActorNames;
    if (PublicFormIDToUUID) {
        for (auto* actor : OStimNet::ThreadDataStore::GetSingleton().GetSecondaryActors(scene.threadID)) {
            if (!actor) continue;
            uint64_t uuid = ActorToUUID(actor);
            if (uuid != 0) {
                secondaryActors.push_back(uuid);
                secondaryActorNames.push_back(OStimNet::ThreadDataStore::GetActorDisplayName(actor, ""));
            }
        }
    }
    s["secondaryActors"]     = std::move(secondaryActors);
    s["secondaryActorNames"] = OStimNet::FormatActorList(secondaryActorNames);

    const auto wSummary = store.BuildWillingnessSummary(scene.threadID);
    auto willingnessArr = nlohmann::json::array();
    auto neutralUUIDs   = nlohmann::json::array();
    for (const auto& entry : wSummary.entries) {
        const uint64_t uuid = ActorRefIDToUUID(entry.formID);
        if (uuid == 0) continue;
        nlohmann::json item;
        item["actorUUID"] = uuid;
        item["name"]      = entry.name;
        item["role"]      = entry.role;
        item["stance"]    = OStimNet::WillingnessStanceToString(entry.stance);
        item["score"]     = entry.score;
        willingnessArr.push_back(std::move(item));
        if (entry.stance == OStimNet::WillingnessStance::Neutral) {
            neutralUUIDs.push_back(uuid);
        }
    }
    s["actorWillingness"]           = std::move(willingnessArr);
    s["neutralActors"]              = std::move(neutralUUIDs);
    s["neutralActorNames"]          = wSummary.neutralActorNames;
    s["neutralMainActorNames"]      = wSummary.neutralMainActorNames;
    s["neutralSecondaryActorNames"] = wSummary.neutralSecondaryActorNames;
    s["hasNeutralParticipant"]      = wSummary.hasNeutralParticipant;
    s["mainNeutral"]                = wSummary.mainNeutral;
    s["secondaryNeutral"]           = wSummary.secondaryNeutral;
    s["allSecondaryNeutral"]        = wSummary.allSecondaryNeutral;

    return s;
}

void ShowLLMRetryModal(const std::string& evaluationType,
                       const std::string& description,
                       std::function<void()> onRetry,
                       std::function<void()> onIgnore)
{
    OStimNet::UI::RetryModal::Show(
        "LLM Request Failed",
        evaluationType,
        description,
        std::move(onRetry),
        std::move(onIgnore));
}
}  // namespace

void Register() {
    if (!PublicRegisterDecorator) {
        SKSE::log::warn("SkyrimNetIntegration::Register: PublicRegisterDecorator is null (SkyrimNet v5+ required), skipping decorator registration");
        return;
    }

    RegisterDecorator(
        "ocum_description",
        "One or more sentences describing all active OCum overlays on this actor across "
        "every body area (face, breasts, butt, anal, vagina, legs, hands, feet). "
        "Sentences are space-separated. Empty when no cum is applied.",
        [](RE::Actor* actor) -> std::string {
            return OStimNet::GetOCumDescription(actor);
        });

    RegisterDecorator(
        "ovirginity_is_virgin",
        "Returns 'true' if the female actor is tracked as a virgin by OVirginity Reflowered, "
        "'false' if non-virgin, or '' if OVirginity is not installed or the actor is ineligible (male/child).",
        [](RE::Actor* actor) -> std::string {
            auto val = OStimNet::OVirginityService::GetSingleton().GetCachedVirginity(actor);
            return val.has_value() ? (*val ? "true" : "false") : "";
        });

    // BodyLanguage registers ttlb_get_genitals and ttlb_get_body_parts during kPostPostLoad
    // (before OStimNet's kDataLoaded). If BodyLanguage is not installed, register no-op stubs
    // so prompts calling them still parse cleanly in Inja.
    if (PublicHasDecorator && !PublicHasDecorator("ttlb_get_genitals")) {
        RegisterDecorator(
            "ttlb_get_genitals",
            "Fallback stub when BodyLanguage is not installed. Always returns {\"hasGenitals\":false}.",
            [](RE::Actor*) -> std::string {
                return "{\"hasGenitals\":false}";
            });
    }
    if (PublicHasDecorator && !PublicHasDecorator("ttlb_get_body_parts")) {
        RegisterDecorator(
            "ttlb_get_body_parts",
            "Fallback stub when BodyLanguage is not installed. Always returns {\"valid\":false}.",
            [](RE::Actor*) -> std::string {
                return "{\"valid\":false}";
            });
    }

    RegisterDecorator(
        "ostimnet_active_scenes",
        "JSON object listing all currently active OStim scenes. "
        "Each entry contains a human-readable description, the SkyrimNet UUIDs of participating actors, "
        "spectating actors, main actors (primary participants), and secondary actors (supporting participants). "
        "Empty scenes array when no OStim thread is running.",
        [](RE::Actor*) -> std::string {
            nlohmann::json j;
            auto arr = nlohmann::json::array();
            for (const auto& scene : OStimNet::ThreadDataStore::GetSingleton().GetActiveScenes())
                arr.push_back(BuildSceneJson(scene));
            j["scenes"] = std::move(arr);
            return j.dump();
        });

    RegisterDecorator(
        "ostimnet_actor_thread_id",
        "Returns the OStim thread ID that this actor is currently participating in, or -1 if the actor is not in any active OStim scene.",
        [](RE::Actor* actor) -> std::string {
            if (!actor) return "-1";
            int threadID = OStimNet::ThreadDataStore::GetSingleton().GetActorThreadID(actor->GetFormID());
            SKSE::log::debug("ostimnet_actor_thread_id: actor '{}' (0x{:08X}) -> threadID={}",
                actor->GetName() ? actor->GetName() : "(unnamed)", actor->GetFormID(), threadID);
            return std::to_string(threadID);
        });

    RegisterDecorator(
        "ostimnet_spectator_thread_id",
        "Returns the OStim thread ID that this actor is currently spectating, or -1 if the actor is not a spectator of any active OStim scene.",
        [](RE::Actor* actor) -> std::string {
            if (!actor) return "-1";
            return std::to_string(OStimNet::ThreadDataStore::GetSingleton().GetSpectatorThreadID(actor->GetFormID()));
        });

    RegisterDecorator(
        "ostimnet_actor_thread_intent",
        "Returns the intent of the OStim scene that this actor is currently participating in "
        "(e.g. 'romantic', 'transactional', 'dom', 'aggressive'), or an empty string if the actor is not in any active OStim scene.",
        [](RE::Actor* actor) -> std::string {
            if (!actor) return "";
            int threadID = OStimNet::ThreadDataStore::GetSingleton().GetActorThreadID(actor->GetFormID());
            if (threadID == -1) return "";
            return OStimNet::IntentToString(OStimNet::ThreadDataStore::GetSingleton().GetIntent(threadID));
        });

    RegisterDecorator(
        "ostimnet_actor_is_sexual",
        "Returns 'true' if the OStim scene that this actor is currently participating in is sexual, "
        "'false' if it is not sexual, or an empty string if the actor is not in any active OStim scene.",
        [](RE::Actor* actor) -> std::string {
            if (!actor) return "";
            int threadID = OStimNet::ThreadDataStore::GetSingleton().GetActorThreadID(actor->GetFormID());
            if (threadID == -1) {
                SKSE::log::debug("ostimnet_actor_is_sexual: actor '{}' (0x{:08X}) is not in any active thread",
                    actor->GetName() ? actor->GetName() : "(unnamed)", actor->GetFormID());
                return "";
            }
            auto sexual = OStimNet::ThreadDataStore::GetSingleton().GetSexual(threadID);
            bool result = sexual.value_or(false);
            SKSE::log::debug("ostimnet_actor_is_sexual: actor '{}' (0x{:08X}) threadID={} isSexual={}",
                actor->GetName() ? actor->GetName() : "(unnamed)", actor->GetFormID(), threadID, result);
            return result ? "true" : "false";
        });

    RegisterDecorator(
        "ostimnet_actor_thread_type",
        "Returns the thread type of the OStim scene that this actor is currently participating in "
        "('sexual', 'care', 'dance'), or an empty string if the actor is not in any active OStim scene.",
        [](RE::Actor* actor) -> std::string {
            if (!actor) return "";
            int threadID = OStimNet::ThreadDataStore::GetSingleton().GetActorThreadID(actor->GetFormID());
            if (threadID == -1) return "";
            const ThreadType tt = OStimNet::ThreadDataStore::GetSingleton().GetThreadType(threadID);
            return (tt == ThreadType::Unset) ? "" : ThreadTypeToString(tt);
        });

    RegisterDecorator(
        "is_start_dance_available",
        "Returns 'available' if the actor can start a dancing scene (not busy, not child, not in combat, "
        "at least one dance animation is installed, and StartDance is not on cooldown). Returns 'unavailable' otherwise.",
        [](RE::Actor* actor) -> std::string {
            if (!actor) return "unavailable";
            if (ActorUtils::IsBlockedForNewEncounter(actor, "is_start_dance_available")) return "unavailable";
            auto* global = RE::TESForm::LookupByEditorID<RE::TESGlobal>("skyrimnet_sexlab_ostim_player");
            if (global && static_cast<int>(global->value) != 1) return "unavailable";
            if (actor->IsChild() || actor->IsInCombat()) return "unavailable";
            if (!HasInstalledDanceScenes()) return "unavailable";
            return OStimNet::ConfirmationModal::GetSingleton().IsOnCooldown("StartDance", actor)
                ? "unavailable" : "available";
        });

    RegisterDecorator(
        "is_change_dance_available",
        "Returns 'available' if this actor is currently in a Dance OStim scene (not undressing), and ChangeDance is not on cooldown. Returns 'unavailable' otherwise.",
        [](RE::Actor* actor) -> std::string {
            if (!actor) return "unavailable";
            if (IsNotInOngoingEncounter(actor, "is_change_dance_available")) return "unavailable";
            auto& store = OStimNet::ThreadDataStore::GetSingleton();
            int threadID = store.GetActorThreadID(actor->GetFormID());
            if (threadID == -1) return "unavailable";
            if (store.GetThreadType(threadID) != ThreadType::Dance) return "unavailable";
            if (store.IsUndressing(threadID)) return "unavailable";
            return OStimNet::ConfirmationModal::GetSingleton().IsOnCooldown("ChangeDance", actor)
                ? "unavailable" : "available";
        });

    RegisterDecorator(
        "ostimnet_available_dance_types",
        "Returns a comma-separated list of installed dance styles/types matching current dance filter settings (e.g. 'bachata, ballet, foxtrot, salsa, tango, waltz'), or empty string if none.",
        [](RE::Actor*) -> std::string {
            return JoinDanceTypesCsv(GetInstalledDanceTypes(0, ""));
        });

    RegisterDecorator(
        "ostimnet_switchable_dance_types",
        "Returns a comma-separated list of installed dance styles/types available to switch to for this actor's current Dance thread (matching actor count, excluding single-scene current styles).",
        [](RE::Actor* actor) -> std::string {
            if (!actor) return "";
            auto& store = OStimNet::ThreadDataStore::GetSingleton();
            const int threadID = store.GetActorThreadID(actor->GetFormID());
            if (threadID == -1 || store.GetThreadType(threadID) != ThreadType::Dance) return "";
            const uint32_t actorCount = static_cast<uint32_t>(store.GetActorFormIDs(threadID).size());
            const std::string curScene = store.GetLastSceneID(threadID);
            auto types = GetInstalledDanceTypes(actorCount, curScene);
            if (types.empty()) {
                types = GetInstalledDanceTypes(actorCount, "");
            }
            return JoinDanceTypesCsv(types);
        });

    RegisterDecorator(
        "is_start_vampire_bite_available",
        "Returns 'available' if the actor can start a new non-sexual vampire bite / blood-feeding OStim scene "
        "(not busy, not child, not in combat, non-sexual vampire bite animations are installed, at least one nearby "
        "non-busy partner forms a compatible vampire-bite pair, and StartVampireBite is not on cooldown).",
        [](RE::Actor* actor) -> std::string {
            if (!actor) return "unavailable";
            if (ActorUtils::IsBlockedForNewEncounter(actor, "is_start_vampire_bite_available")) return "unavailable";
            auto* global = RE::TESForm::LookupByEditorID<RE::TESGlobal>("skyrimnet_sexlab_ostim_player");
            if (global && static_cast<int>(global->value) != 1) return "unavailable";
            if (actor->IsChild() || actor->IsInCombat()) return "unavailable";
            if (!HasInstalledVampireBiteScenes(/*allowSexual=*/false, /*allowNonSexual=*/true)) return "unavailable";
            if (OStimNet::ConfirmationModal::GetSingleton().IsOnCooldown("StartVampireBite", actor)) {
                return "unavailable";
            }
            const float radius = OStimNet::Config::GetSingleton().NearbyActorsRadius();
            const auto nearby = OStimNet::ActorUtils::GetNearbyActors(
                actor, radius, OStimNet::ActorUtils::OStimCondition::OnlyNotInOStim);
            for (RE::Actor* candidate : nearby) {
                if (candidate && !candidate->IsInCombat() &&
                    !ActorUtils::IsBlockedForNewEncounter(candidate, "is_start_vampire_bite_available") &&
                    CanPairVampireBitePreStart(actor, candidate)) {
                    return "available";
                }
            }
            return "unavailable";
        });

    RegisterDecorator(
        "ostimnet_vampire_bite_partners",
        "JSON object listing nearby non-busy partners who have at least one compatible non-sexual vampire bite scene "
        "with this actor, plus directional vampire/biter guidance for prompt construction.",
        [](RE::Actor* actor) -> std::string {
            nlohmann::json j;
            j["partnersString"]        = "";
            j["biterTargetsString"]    = "";
            j["vampirePartnersString"] = "";
            j["actorIsVampire"]        = false;
            j["canActorBiteAny"]       = false;
            if (!actor) return j.dump();

            const bool actorVamp = ActorUtils::IsVampire(actor);
            j["actorIsVampire"] = actorVamp;

            const float radius = OStimNet::Config::GetSingleton().NearbyActorsRadius();
            const auto nearby = OStimNet::ActorUtils::GetNearbyActors(
                actor, radius, OStimNet::ActorUtils::OStimCondition::OnlyNotInOStim);

            std::vector<std::string> partners;
            std::vector<std::string> biterTargets;
            std::vector<std::string> vampPartners;
            for (RE::Actor* candidate : nearby) {
                if (!candidate || candidate->IsInCombat()) continue;
                if (ActorUtils::IsBlockedForNewEncounter(candidate, "ostimnet_vampire_bite_partners")) continue;

                const bool actorCanBiteCand = actorVamp && CanPairVampireBiteDirection(actor, candidate);
                const bool candCanBiteActor = CanPairVampireBiteDirection(candidate, actor);
                if (!actorCanBiteCand && !candCanBiteActor) continue;

                std::string name = OStimNet::ThreadDataStore::GetActorDisplayName(candidate, "");
                if (name.empty()) continue;

                partners.push_back(name);
                if (actorCanBiteCand) {
                    biterTargets.push_back(name);
                }
                if (candCanBiteActor) {
                    vampPartners.push_back(std::move(name));
                }
            }
            j["canActorBiteAny"]       = !biterTargets.empty();
            j["partnersString"]        = OStimNet::FormatActorList(partners);
            j["biterTargetsString"]    = OStimNet::FormatActorList(biterTargets);
            j["vampirePartnersString"] = OStimNet::FormatActorList(vampPartners);
            return j.dump();
        });

    RegisterDecorator(
        "is_change_vampire_bite_available",
        "Returns 'available' if this actor is in an active OStim thread (sexual, care, or dance; not undressing) "
        "that has at least one compatible vampire bite animation matching the thread's furniture and sexual/non-sexual filter.",
        [](RE::Actor* actor) -> std::string {
            if (!actor) return "unavailable";
            if (IsNotInOngoingEncounter(actor, "is_change_vampire_bite_available")) return "unavailable";
            if (actor->IsChild() || actor->IsInCombat()) return "unavailable";
            auto& store = OStimNet::ThreadDataStore::GetSingleton();
            const int threadID = store.GetActorThreadID(actor->GetFormID());
            if (threadID == -1) return "unavailable";
            if (OStimNet::ConfirmationModal::GetSingleton().IsOnCooldown("ChangeToVampireBite", actor)) {
                return "unavailable";
            }
            return CanThreadVampireBite(threadID) ? "available" : "unavailable";
        });

    RegisterDecorator(
        "ostimnet_thread_vampire_biters",
        "Returns a JSON object with actorIsVampire, bitersString, targetsString, participantsString, and otherParticipantsString "
        "for this actor's active OStim thread (filtered to directionally compatible biters and targets).",
        [](RE::Actor* actor) -> std::string {
            nlohmann::json j;
            j["actorIsVampire"]          = false;
            j["bitersString"]            = "";
            j["targetsString"]           = "";
            j["participantsString"]      = "";
            j["otherParticipantsString"] = "";
            if (!actor) return j.dump();
            auto& store = OStimNet::ThreadDataStore::GetSingleton();
            const int threadID = store.GetActorThreadID(actor->GetFormID());
            if (threadID == -1) return j.dump();
            j["actorIsVampire"] = ActorUtils::IsVampire(actor);

            struct ThreadMember {
                RE::Actor* actor = nullptr;
                uint32_t fid = 0;
                std::string name;
                bool canBite = false;
            };
            std::vector<ThreadMember> members;
            std::vector<std::string> biters;
            std::vector<std::string> participants;
            std::vector<std::string> others;
            for (RE::FormID fid : store.GetActorFormIDs(threadID)) {
                auto* a = RE::TESForm::LookupByID<RE::Actor>(fid);
                if (!a) continue;
                std::string name = OStimNet::ThreadDataStore::GetActorDisplayName(a, "");
                if (name.empty()) continue;
                const bool canBite = ActorUtils::IsVampire(a) && CanThreadVampireBite(threadID, a->GetFormID(), 0);
                participants.push_back(name);
                if (a->GetFormID() != actor->GetFormID()) {
                    others.push_back(name);
                }
                if (canBite) {
                    biters.push_back(name);
                }
                members.push_back(ThreadMember{a, a->GetFormID(), std::move(name), canBite});
            }

            std::vector<std::string> targets;
            for (const auto& tgt : members) {
                bool canBeBitten = false;
                for (const auto& btr : members) {
                    if (btr.canBite && btr.fid != tgt.fid &&
                        CanThreadVampireBite(threadID, btr.fid, tgt.fid)) {
                        canBeBitten = true;
                        break;
                    }
                }
                if (canBeBitten) {
                    targets.push_back(tgt.name);
                }
            }

            j["bitersString"]            = OStimNet::FormatActorList(biters);
            j["targetsString"]           = OStimNet::FormatActorList(targets);
            j["participantsString"]      = OStimNet::FormatActorList(targets.empty() ? participants : targets);
            j["otherParticipantsString"] = OStimNet::FormatActorList(others);
            return j.dump();
        });

    RegisterDecorator(
        "is_escalate_to_sex_available",
        "Returns 'available' if this actor is currently in a non-platonic (romantic/lustful/transactional/dom/aggressive) "
        "partner Care or Dance OStim scene and can escalate it into a sexual encounter. Returns 'unavailable' otherwise.",
        [](RE::Actor* actor) -> std::string {
            if (!actor) return "unavailable";
            if (IsNotInOngoingEncounter(actor, "is_escalate_to_sex_available")) return "unavailable";
            auto* global = RE::TESForm::LookupByEditorID<RE::TESGlobal>("skyrimnet_sexlab_ostim_player");
            if (global && static_cast<int>(global->value) != 1) return "unavailable";
            if (actor->IsChild() || actor->IsInCombat()) return "unavailable";
            auto& store = OStimNet::ThreadDataStore::GetSingleton();
            int threadID = store.GetActorThreadID(actor->GetFormID());
            if (threadID == -1) return "unavailable";
            const ThreadType tt = store.GetThreadType(threadID);
            if (tt != ThreadType::Care && tt != ThreadType::Dance) return "unavailable";
            if (store.GetActorFormIDs(threadID).size() < 2) return "unavailable";
            const Intent intent = store.GetIntent(threadID);
            const bool allowAgg = OStimNet::Config::GetSingleton().EnableAggressiveIntent();
            if (intent != Intent::Romantic && intent != Intent::Lustful && intent != Intent::Transactional &&
                intent != Intent::Dom && !(allowAgg && intent == Intent::Aggressive)) {
                return "unavailable";
            }
            if (store.IsUndressing(threadID)) return "unavailable";
            return OStimNet::ConfirmationModal::GetSingleton().IsOnCooldown("EscalateToSex", actor)
                ? "unavailable" : "available";
        });

    RegisterDecorator(
        "ostimnet_actor_scene",
        "JSON object describing the single OStim scene that this actor is currently participating in. "
        "Contains the same fields as entries in ostimnet_active_scenes (threadID, description, intent, isSexual, "
        "actors, spectators, mainActors, mainActorNames, secondaryActors, secondaryActorNames). "
        "Returns '{\"scene\":null}' if the actor is not in any active OStim scene.",
        [](RE::Actor* actor) -> std::string {
            if (!actor) {
                SKSE::log::warn("ostimnet_actor_scene: null actor");
                return "{\"scene\":null}";
            }
            const char* actorName = actor->GetName();
            int threadID = OStimNet::ThreadDataStore::GetSingleton().GetActorThreadID(actor->GetFormID());
            if (threadID == -1) {
                SKSE::log::debug("ostimnet_actor_scene: actor '{}' (0x{:08X}) is not in any active thread",
                    actorName ? actorName : "(unnamed)", actor->GetFormID());
                return "{\"scene\":null}";
            }

            const auto scenes = OStimNet::ThreadDataStore::GetSingleton().GetActiveScenes();
            auto it = std::find_if(scenes.begin(), scenes.end(),
                                   [threadID](const auto& sc) { return sc.threadID == threadID; });
            if (it == scenes.end()) {
                SKSE::log::warn("ostimnet_actor_scene: actor '{}' (0x{:08X}) maps to threadID={} but no matching scene found in {} active scene(s)",
                    actorName ? actorName : "(unnamed)", actor->GetFormID(), threadID, scenes.size());
                return "{\"scene\":null}";
            }

            SKSE::log::debug("ostimnet_actor_scene: building scene JSON for actor '{}' (0x{:08X}) in threadID={}",
                actorName ? actorName : "(unnamed)", actor->GetFormID(), threadID);
            nlohmann::json j;
            j["scene"] = BuildSceneJson(*it);
            return j.dump();
        });

    RegisterDecorator(
        "get_nearby_actors_in_ostim",
        "JSON object listing all nearby actors (within the configured nearbyActors.radius) that are currently "
        "participating in an OStim scene (in OStimActorCountFaction). "
        "Fields: actorIds (array of SkyrimNet UUIDs), actorsNameString (formatted name list like 'A, B and C'). "
        "actorIds is empty when no qualifying actors are found.",
        [](RE::Actor* actor) -> std::string {
            nlohmann::json j;
            j["actorIds"]        = nlohmann::json::array();
            j["actorsNameString"] = "";
            if (!actor || !PublicFormIDToUUID) return j.dump();

            const float radius = OStimNet::Config::GetSingleton().NearbyActorsRadius();
            const auto nearby = OStimNet::ActorUtils::GetNearbyActors(
                actor, radius, OStimNet::ActorUtils::OStimCondition::OnlyInOStim);

            std::vector<std::string> names;
            for (RE::Actor* a : nearby) {
                uint64_t uuid = ActorToUUID(a);
                if (uuid != 0) {
                    j["actorIds"].push_back(uuid);
                    if (const char* n = a->GetName(); n && n[0])
                        names.push_back(n);
                }
            }
            j["actorsNameString"] = OStimNet::FormatActorList(names);
            return j.dump();
        });

    RegisterDecorator(
        "get_nearby_actors_not_in_ostim",
        "JSON object listing all nearby actors (within the configured nearbyActors.radius) that are NOT currently "
        "participating in an OStim scene (not in OStimActorCountFaction). "
        "Fields: actorIds (array of SkyrimNet UUIDs), actorsNameString (formatted name list like 'A, B and C'). "
        "actorIds is empty when no qualifying actors are found.",
        [](RE::Actor* actor) -> std::string {
            nlohmann::json j;
            j["actorIds"]        = nlohmann::json::array();
            j["actorsNameString"] = "";
            if (!actor || !PublicFormIDToUUID) return j.dump();

            const float radius = OStimNet::Config::GetSingleton().NearbyActorsRadius();
            const auto nearby = OStimNet::ActorUtils::GetNearbyActors(
                actor, radius, OStimNet::ActorUtils::OStimCondition::OnlyNotInOStim);

            std::vector<std::string> names;
            for (RE::Actor* a : nearby) {
                uint64_t uuid = ActorToUUID(a);
                if (uuid != 0) {
                    j["actorIds"].push_back(uuid);
                    if (const char* n = a->GetName(); n && n[0])
                        names.push_back(n);
                }
            }
            j["actorsNameString"] = OStimNet::FormatActorList(names);
            return j.dump();
        });

    RegisterDecorator(
        "is_start_care_scene_available",
        "Returns 'available' if all of the following are true: the OStim/SkyrimNet sex integration global "
        "(skyrimnet_sexlab_ostim_player) is set to 1, the actor is not a child, the actor is not in combat, "
        "and the StartCareScene action is not on cooldown for this actor. Returns 'unavailable' otherwise.",
        [](RE::Actor* actor) -> std::string {
            SKSE::log::trace("is_start_care_scene_available: checking availability.");
            if (!actor) return "unavailable";
            const char* actorName = actor->GetName();
            // Faction checks.
            if (ActorUtils::IsBlockedForNewEncounter(actor, "is_start_care_scene_available")) return "unavailable";
            // Check global flag.
            auto* global = RE::TESForm::LookupByEditorID<RE::TESGlobal>("skyrimnet_sexlab_ostim_player");
            if (global && static_cast<int>(global->value) != 1) {
                SKSE::log::trace("is_start_care_scene_available: actor '{}' (0x{:08X}) -> unavailable (global flag not set, value={})",
                    actorName ? actorName : "(unnamed)", actor->GetFormID(), static_cast<int>(global->value));
                return "unavailable";
            }
            // Child check.
            if (actor->IsChild()) {
                SKSE::log::trace("is_start_care_scene_available: actor '{}' (0x{:08X}) -> unavailable (is child)",
                    actorName ? actorName : "(unnamed)", actor->GetFormID());
                return "unavailable";
            }
            // Combat check.
            if (actor->IsInCombat()) {
                SKSE::log::trace("is_start_care_scene_available: actor '{}' (0x{:08X}) -> unavailable (in combat)",
                    actorName ? actorName : "(unnamed)", actor->GetFormID());
                return "unavailable";
            }
            // Cooldown check.
            bool onCooldown = OStimNet::ConfirmationModal::GetSingleton().IsOnCooldown("StartCareScene", actor);
            SKSE::log::trace("is_start_care_scene_available: actor '{}' (0x{:08X}) -> {} (cooldown={})",
                actorName ? actorName : "(unnamed)", actor->GetFormID(), onCooldown ? "unavailable" : "available", onCooldown);
            return onCooldown ? "unavailable" : "available";
        });

    RegisterDecorator(
        "is_start_new_sex_available",
        "Returns 'available' if all of the following are true: the OStim/SkyrimNet sex integration global "
        "(skyrimnet_sexlab_ostim_player) is set to 1, the actor is not in SexLabAnimatingFaction, "
        "OStimActorCountFaction, or TTON_OStimPending, the actor is not a child, the actor is not in combat, "
        "and the StartNewSex action is not on cooldown for this actor. Returns 'unavailable' otherwise.",
        [](RE::Actor* actor) -> std::string {
            SKSE::log::trace("is_start_new_sex_available: checking availability.");
            if (!actor) return "unavailable";
            const char* actorName = actor->GetName();
            // Faction checks.
            if (ActorUtils::IsBlockedForNewEncounter(actor, "is_start_new_sex_available")) return "unavailable";
            // Check global flag.
            auto* global = RE::TESForm::LookupByEditorID<RE::TESGlobal>("skyrimnet_sexlab_ostim_player");
            if (global && static_cast<int>(global->value) != 1) {
                SKSE::log::trace("is_start_new_sex_available: actor '{}' (0x{:08X}) -> unavailable (global flag not set, value={})",
                    actorName ? actorName : "(unnamed)", actor->GetFormID(), static_cast<int>(global->value));
                return "unavailable";
            }
            // Child check.
            if (actor->IsChild()) {
                SKSE::log::trace("is_start_new_sex_available: actor '{}' (0x{:08X}) -> unavailable (is child)",
                    actorName ? actorName : "(unnamed)", actor->GetFormID());
                return "unavailable";
            }
            // Combat check.
            if (actor->IsInCombat()) {
                SKSE::log::trace("is_start_new_sex_available: actor '{}' (0x{:08X}) -> unavailable (in combat)",
                    actorName ? actorName : "(unnamed)", actor->GetFormID());
                return "unavailable";
            }
            // Cooldown check.
            bool onCooldown = OStimNet::ConfirmationModal::GetSingleton().IsOnCooldown("StartNewSex", actor);
            SKSE::log::trace("is_start_new_sex_available: actor '{}' (0x{:08X}) -> {} (cooldown={})",
                actorName ? actorName : "(unnamed)", actor->GetFormID(), onCooldown ? "unavailable" : "available", onCooldown);
            return onCooldown ? "unavailable" : "available";
        });

    RegisterDecorator(
        "is_spectate_sex_available",
        "Returns 'available' if all of the following are true: the TTON_IsOstimActive global is set to 1, "
        "the actor is not in OStimActorCountFaction, the actor is not in TTON_SpectatorFaction, "
        "the actor is not a child, the actor is not in combat, "
        "and the SpectatorOfSex action is not on cooldown for this actor. Returns 'unavailable' otherwise.",
        [](RE::Actor* actor) -> std::string {
            SKSE::log::trace("is_spectate_sex_available: checking availability.");
            if (!actor) return "unavailable";
            const char* actorName = actor->GetName();

            // Faction checks.
            if (ActorUtils::IsInFactionByEditorID(actor, "OStimActorCountFaction")) {
                SKSE::log::trace("is_spectate_sex_available: actor '{}' (0x{:08X}) -> unavailable (in OStimActorCountFaction)",
                    actorName ? actorName : "(unnamed)", actor->GetFormID());
                return "unavailable";
            }
            if (ActorUtils::IsInFactionByEditorID(actor, "TTON_SpectatorFaction")) {
                SKSE::log::trace("is_spectate_sex_available: actor '{}' (0x{:08X}) -> unavailable (in TTON_SpectatorFaction)",
                    actorName ? actorName : "(unnamed)", actor->GetFormID());
                return "unavailable";
            }

            // Active thread check — only Sexual and Dance threads can be spectated (not brief Care hugs).
            auto& store = OStimNet::ThreadDataStore::GetSingleton();
            if (store.IsSpectatorSuppressed(actor->GetFormID())) {
                SKSE::log::trace("is_spectate_sex_available: actor '{}' (0x{:08X}) -> unavailable (externally suppressed)",
                    actorName ? actorName : "(unnamed)", actor->GetFormID());
                return "unavailable";
            }
            bool hasSpectatable = false;
            for (const auto& sc : store.GetActiveScenes()) {
                const ThreadType tt = store.GetThreadType(sc.threadID);
                if (tt == ThreadType::Sexual || tt == ThreadType::Dance) {
                    hasSpectatable = true;
                    break;
                }
            }
            if (!hasSpectatable) {
                SKSE::log::trace("is_spectate_sex_available: actor '{}' (0x{:08X}) -> unavailable (no active sexual/dance scenes)",
                    actorName ? actorName : "(unnamed)", actor->GetFormID());
                return "unavailable";
            }

            // Child check.
            if (actor->IsChild()) {
                SKSE::log::trace("is_spectate_sex_available: actor '{}' (0x{:08X}) -> unavailable (is child)",
                    actorName ? actorName : "(unnamed)", actor->GetFormID());
                return "unavailable";
            }

            // Combat check.
            if (actor->IsInCombat()) {
                SKSE::log::trace("is_spectate_sex_available: actor '{}' (0x{:08X}) -> unavailable (in combat)",
                    actorName ? actorName : "(unnamed)", actor->GetFormID());
                return "unavailable";
            }

            return "available";
        });

    RegisterDecorator(
        "is_spectate_sex_flee_available",
        "Returns 'available' if the actor is in TTON_SpectatorFaction and not in TTON_SpectatorFleeFaction. Returns 'unavailable' otherwise.",
        [](RE::Actor* actor) -> std::string {
            SKSE::log::trace("is_spectate_sex_flee_available: checking availability.");
            if (!actor) return "unavailable";
            const char* actorName = actor->GetName();

            if (!ActorUtils::IsInFactionByEditorID(actor, "TTON_SpectatorFaction")) {
                SKSE::log::trace("is_spectate_sex_flee_available: actor '{}' (0x{:08X}) -> unavailable (not in TTON_SpectatorFaction)",
                    actorName ? actorName : "(unnamed)", actor->GetFormID());
                return "unavailable";
            }

            if (ActorUtils::IsInFactionByEditorID(actor, "TTON_SpectatorFleeFaction")) {
                SKSE::log::trace("is_spectate_sex_flee_available: actor '{}' (0x{:08X}) -> unavailable (in TTON_SpectatorFleeFaction)",
                    actorName ? actorName : "(unnamed)", actor->GetFormID());
                return "unavailable";
            }

            // Audience watching a Dance thread shouldn't flee in shock like a public sex spectator.
            int specThreadID = OStimNet::ThreadDataStore::GetSingleton().GetSpectatorThreadID(actor->GetFormID());
            if (specThreadID != -1 && OStimNet::ThreadDataStore::GetSingleton().IsDance(specThreadID)) {
                return "unavailable";
            }

            return "available";
        });
    RegisterDecorator(
        "is_join_ongoing_sex_available",
        "Returns 'available' if all of the following are true: the OStim/SkyrimNet sex integration global "
        "(skyrimnet_sexlab_ostim_player) is set to 1, the actor is not a child, the actor is not in combat, "
        "at least one OStim thread is currently running, "
        "and the JoinOngoingSex action is not on cooldown for this actor. Returns 'unavailable' otherwise.",
        [](RE::Actor* actor) -> std::string {
            if (!actor) return "unavailable";
            // Faction checks.
            if (ActorUtils::IsBlockedForNewEncounter(actor, "is_join_ongoing_sex_available")) return "unavailable";
            // Check global flag.
            auto* global = RE::TESForm::LookupByEditorID<RE::TESGlobal>("skyrimnet_sexlab_ostim_player");
            if (global && static_cast<int>(global->value) != 1) return "unavailable";
            // Child check.
            if (actor->IsChild()) return "unavailable";
            // Combat check.
            if (actor->IsInCombat()) return "unavailable";
            // Active thread check — allow joining Sexual threads with < 5 participants.
            auto& store = OStimNet::ThreadDataStore::GetSingleton();
            bool hasJoinable = false;
            for (const auto& sc : store.GetActiveScenes()) {
                if (store.GetThreadType(sc.threadID) == ThreadType::Sexual && sc.actorFormIDs.size() < 5) {
                    hasJoinable = true;
                    break;
                }
            }
            if (!hasJoinable) return "unavailable";
            // Cooldown check.
            return OStimNet::ConfirmationModal::GetSingleton().IsOnCooldown("JoinOngoingSex", actor)
                ? "unavailable" : "available";
        });

    RegisterDecorator(
        "is_sex_scene_position_change_available",
        "Returns 'available' if this actor is currently in a sexual OStim scene (OStimActorCountFaction) and the ChangeSexScenePosition action is not on cooldown for them. "
        "Returns 'unavailable' otherwise (actor not in OStimActorCountFaction, not in a scene, scene is not sexual, or action is on cooldown).",
        [](RE::Actor* actor) -> std::string {
            SKSE::log::trace("is_sex_scene_position_change_available: checking availability.");
            if (!actor) return "unavailable";
            const char* actorName = actor->GetName();
            if (IsNotInOngoingEncounter(actor, "is_sex_scene_position_change_available")) return "unavailable";
            int threadID = OStimNet::ThreadDataStore::GetSingleton().GetActorThreadID(actor->GetFormID());
            if (threadID == -1) {
                SKSE::log::trace("is_sex_scene_position_change_available: actor '{}' (0x{:08X}) -> unavailable (not in a scene)",
                    actorName ? actorName : "(unnamed)", actor->GetFormID());
                return "unavailable";
            }
            auto sexual = OStimNet::ThreadDataStore::GetSingleton().GetSexual(threadID);
            if (!sexual.value_or(false)) {
                SKSE::log::trace("is_sex_scene_position_change_available: actor '{}' (0x{:08X}) threadID={} -> unavailable (scene is not sexual)",
                    actorName ? actorName : "(unnamed)", actor->GetFormID(), threadID);
                return "unavailable";
            }
            bool onCooldown = OStimNet::ConfirmationModal::GetSingleton().IsOnCooldown("ChangeSexScenePosition", actor);
            SKSE::log::trace("is_sex_scene_position_change_available: actor '{}' (0x{:08X}) threadID={} -> {} (cooldown={})",
                actorName ? actorName : "(unnamed)", actor->GetFormID(), threadID, onCooldown ? "unavailable" : "available", onCooldown);
            return onCooldown ? "unavailable" : "available";
        });

    RegisterDecorator(
        "is_rag_sex_scene_change_available",
        "Returns 'available' if this actor is currently in a sexual OStim scene (not undressing), and ChangeSexScene is not on cooldown.",
        [](RE::Actor* actor) -> std::string {
            if (!actor) return "unavailable";
            if (IsNotInOngoingEncounter(actor, "is_rag_sex_scene_change_available")) return "unavailable";
            auto& store = OStimNet::ThreadDataStore::GetSingleton();
            int threadID = store.GetActorThreadID(actor->GetFormID());
            if (threadID == -1) return "unavailable";
            if (store.GetThreadType(threadID) != ThreadType::Sexual) return "unavailable";
            if (store.IsUndressing(threadID)) return "unavailable";
            return OStimNet::ConfirmationModal::GetSingleton().IsOnCooldown("ChangeSexScenePosition", actor)
                ? "unavailable" : "available";
        });

    RegisterDecorator(
        "is_sex_scene_intent_change_available",
        "Returns 'available' if this actor is currently in a sexual OStim scene (not undressing) and the ChangeSexSceneIntent action is not on cooldown for them. "
        "Returns 'unavailable' otherwise (actor not in a scene, scene is not sexual, undressing, or action is on cooldown).",
        [](RE::Actor* actor) -> std::string {
            if (!actor) return "unavailable";
            if (IsNotInOngoingEncounter(actor, "is_sex_scene_intent_change_available")) return "unavailable";
            auto& store = OStimNet::ThreadDataStore::GetSingleton();
            int threadID = store.GetActorThreadID(actor->GetFormID());
            if (threadID == -1) return "unavailable";
            if (store.GetThreadType(threadID) != ThreadType::Sexual) return "unavailable";
            if (store.IsUndressing(threadID)) return "unavailable";
            return OStimNet::ConfirmationModal::GetSingleton().IsOnCooldown("ChangeSexSceneIntent", actor)
                ? "unavailable" : "available";
        });

    RegisterDecorator(
        "is_pullout_decision_available",
        "Returns 'available' if this actor is female, currently in a sexual OStim scene, pullout mechanics are enabled, and thread intent is not prohibited by configuration. Returns 'unavailable' otherwise.",
        [](RE::Actor* actor) -> std::string {
            return PulloutService::GetSingleton().IsPulloutAvailable(actor) ? "available" : "unavailable";
        });


    RegisterDecorator(
        "is_sex_scene_pace_change_available",
        "Returns 'available' if this actor is currently in a sexual OStim scene, the scene has multiple animation speeds, "
        "and the ChangeSexPace action is not on cooldown for them. "
        "Returns 'unavailable' otherwise (actor not in a scene, scene is not sexual, only one speed available, or action is on cooldown).",
        [](RE::Actor* actor) -> std::string {
            if (!actor) return "unavailable";
            if (IsNotInOngoingEncounter(actor, "is_sex_scene_pace_change_available")) return "unavailable";
            auto& store = OStimNet::ThreadDataStore::GetSingleton();
            int threadID = store.GetActorThreadID(actor->GetFormID());
            if (threadID == -1) return "unavailable";
            if (store.GetThreadType(threadID) != ThreadType::Sexual) return "unavailable";
            if (!g_ostimThreadInterface) return "unavailable";
            int32_t maxSpeed = g_ostimThreadInterface->GetMaxSpeed(static_cast<uint32_t>(threadID));
            if (maxSpeed <= 0) return "unavailable";
            return OStimNet::ConfirmationModal::GetSingleton().IsOnCooldown("ChangeSexPace", actor)
                ? "unavailable" : "available";
        });

    RegisterDecorator(
        "ostimnet_sex_pace_direction",
        "Returns the available pace-change direction(s) for the sexual OStim scene this actor is currently in. "
        "'increase' when at minimum speed (can only go faster), "
        "'decrease' when at maximum speed (can only go slower), "
        "'both' when somewhere in between. "
        "Returns an empty string if the actor is not in a sexual scene or the scene has only one speed.",
        [](RE::Actor* actor) -> std::string {
            if (!actor) return "";
            auto& store = OStimNet::ThreadDataStore::GetSingleton();
            int threadID = store.GetActorThreadID(actor->GetFormID());
            if (threadID == -1) return "";
            if (store.GetThreadType(threadID) != ThreadType::Sexual) return "";
            if (!g_ostimThreadInterface) return "";
            int32_t maxSpeed     = g_ostimThreadInterface->GetMaxSpeed(static_cast<uint32_t>(threadID));
            if (maxSpeed <= 0) return "";
            int32_t currentSpeed = g_ostimThreadInterface->GetCurrentSpeed(static_cast<uint32_t>(threadID));
            if (currentSpeed <= 0)  return "increase";
            if (currentSpeed >= maxSpeed) return "decrease";
            return "both";
        });

    RegisterDecorator(
        "is_invite_to_your_sex_available",
        "Returns 'available' if all of the following are true: this actor is currently in a sexual OStim scene, "
        "the scene has fewer than 5 participants, and the InviteToYourSex action is not on cooldown for them. "
        "Returns 'unavailable' otherwise (actor not in a scene, scene is not sexual, scene is full, or action is on cooldown).",
        [](RE::Actor* actor) -> std::string {
            if (!actor) return "unavailable";
            if (IsNotInOngoingEncounter(actor, "is_invite_to_your_sex_available")) return "unavailable";
            auto& store = OStimNet::ThreadDataStore::GetSingleton();
            int threadID = store.GetActorThreadID(actor->GetFormID());
            if (threadID == -1) return "unavailable";
            if (store.GetThreadType(threadID) != ThreadType::Sexual) return "unavailable";
            if (store.GetActorPtrs(threadID).size() >= 5) return "unavailable";
            return OStimNet::ConfirmationModal::GetSingleton().IsOnCooldown("InviteToYourSex", actor)
                ? "unavailable" : "available";
        });

    RegisterDecorator(
        "is_stop_sex_available",
        "Returns 'available' if this actor is currently in an active OStim scene (sexual, dance, or care) and the StopSex action is not on cooldown for them. "
        "Returns 'unavailable' otherwise.",
        [](RE::Actor* actor) -> std::string {
            if (!actor) return "unavailable";
            if (IsNotInOngoingEncounter(actor, "is_stop_sex_available")) return "unavailable";
            auto& store = OStimNet::ThreadDataStore::GetSingleton();
            int threadID = store.GetActorThreadID(actor->GetFormID());
            if (threadID == -1) return "unavailable";
            const ThreadType tt = store.GetThreadType(threadID);
            if (tt == ThreadType::Unset) return "unavailable";
            return OStimNet::ConfirmationModal::GetSingleton().IsOnCooldown("StopSex", actor)
                ? "unavailable" : "available";
        });

    RegisterDecorator(
        "ostimnet_settings",
        "JSON object containing current OStimNet settings relevant to scene behaviour. "
        "Fields: enableAggressiveIntent (bool), playerSelectionChance (string: 'regular', 'reduced', 'never'), locationScanStartOnlyInBeds (bool), internalClimaxPromptCue (bool), bodyPartSizeCues (bool).",
        [](RE::Actor*) -> std::string {
            nlohmann::json j;
            j["enableAggressiveIntent"]      = OStimNet::Config::GetSingleton().EnableAggressiveIntent();
            j["playerSelectionChance"]       = OStimNet::Config::GetSingleton().LocationScanPlayerSelectionChance();
            j["locationScanStartOnlyInBeds"] = OStimNet::Config::GetSingleton().LocationScanStartOnlyInBeds();
            j["internalClimaxPromptCue"]     = OStimNet::Config::GetSingleton().EnableInternalClimaxPromptCue();
            j["bodyPartSizeCues"]            = OStimNet::Config::GetSingleton().EnableBodyPartSizeCues();
            return j.dump();
        });

    RegisterDecorator(
        "ostimnet_available_furniture_types",
        "Comma-separated list of furniture types that have at least 5 associated sexual scenes "
        "nearby (within 3200 units of the actor), with their distance in Skyrim units appended "
        "(e.g. 'bed:250,chair:180'). Requires OStimNavigator. Empty when OStimNavigator is not installed "
        "or no furniture type meets the threshold.",
        [](RE::Actor* actor) -> std::string {
            if (!ONavGetFurnitureTypesWithSexScenes) return "";
            uint32_t centerRefID = actor ? actor->GetFormID() : 0;
            const char* raw = ONavGetFurnitureTypesWithSexScenes(5, centerRefID, 3200.0f);
            if (!raw || raw[0] == '\0') return "";
            try {
                auto j = nlohmann::json::parse(raw);
                if (!j.is_array()) return "";
                std::string result;
                for (const auto& item : j) {
                    if (!item.is_object()) continue;
                    auto idIt = item.find("id");
                    if (idIt == item.end() || !idIt->is_string()) continue;
                    if (!result.empty()) result += ",";
                    result += idIt->get<std::string>();
                    auto distIt = item.find("distance");
                    if (distIt != item.end() && distIt->is_number()) {
                        float dist = distIt->get<float>();
                        if (dist >= 0.0f) {
                            float meters = dist * (1.8288f / 128.0f);
                            char buf[32];
                            std::snprintf(buf, sizeof(buf), "%.1f", meters);
                            result += "(distance " + std::string(buf) + "m)";
                        }
                    }
                }
                return result;
            } catch (...) {
                return "";
            }
        });

    RegisterDecorator(
        "ostimnet_transient_cue",
        "Returns a JSON object describing any active one-shot transient reaction cue for this actor "
        "({\"hasCue\":bool,\"type\":\"...\",\"cue\":\"...\"}). Cleared automatically after the actor speaks.",
        [](RE::Actor* actor) -> std::string {
            if (!actor) return "{\"hasCue\":false,\"type\":\"\",\"cue\":\"\"}";
            auto cue = OStimNet::ThreadDataStore::GetSingleton().GetActiveCueForActor(actor->GetFormID());
            if (!cue.has_value()) {
                return "{\"hasCue\":false,\"type\":\"\",\"cue\":\"\"}";
            }
            nlohmann::json j;
            j["hasCue"] = true;
            j["type"]   = cue->type;
            j["cue"]    = cue->cueText;
            return j.dump();
        });

    // -------------------------------------------------------------------------
    // SkyrimNet Actions v2.0 `choicesFrom` decorators
    // Each returns a JSON array of {value, label, display} (plus uuid for actors).
    // -------------------------------------------------------------------------

    RegisterDecorator(
        "ostimnet_available_partner_choices",
        "Actions v2.0 choicesFrom array of nearby humanoid actors NOT currently in an OStim/SexLab/pending scene (excluding the speaker).",
        [](RE::Actor* actor) -> std::string {
            auto arr = nlohmann::json::array();
            if (!actor || !PublicFormIDToUUID) return arr.dump();
            const float radius = OStimNet::Config::GetSingleton().NearbyActorsRadius();
            const auto nearby = OStimNet::ActorUtils::GetNearbyActors(
                actor, radius, OStimNet::ActorUtils::OStimCondition::OnlyNotInOStim);
            std::unordered_set<uint64_t> seen;
            for (RE::Actor* a : nearby) {
                AppendActorChoice(arr, seen, a);
            }
            return arr.dump();
        });

    RegisterDecorator(
        "ostimnet_available_partner_or_self_choices",
        "Actions v2.0 choicesFrom array containing the speaker followed by nearby eligible actors NOT in an OStim scene (for initiator selection).",
        [](RE::Actor* actor) -> std::string {
            auto arr = nlohmann::json::array();
            if (!actor || !PublicFormIDToUUID) return arr.dump();
            std::unordered_set<uint64_t> seen;
            AppendActorChoice(arr, seen, actor);
            const float radius = OStimNet::Config::GetSingleton().NearbyActorsRadius();
            const auto nearby = OStimNet::ActorUtils::GetNearbyActors(
                actor, radius, OStimNet::ActorUtils::OStimCondition::OnlyNotInOStim);
            for (RE::Actor* a : nearby) {
                AppendActorChoice(arr, seen, a);
            }
            return arr.dump();
        });

    RegisterDecorator(
        "ostimnet_joinable_sex_actor_choices",
        "Actions v2.0 choicesFrom array of nearby actors currently participating in a joinable sexual OStim scene (< 5 participants, not undressing).",
        [](RE::Actor* actor) -> std::string {
            auto arr = nlohmann::json::array();
            if (!actor || !PublicFormIDToUUID) return arr.dump();
            auto& store = OStimNet::ThreadDataStore::GetSingleton();
            const float radius = OStimNet::Config::GetSingleton().NearbyActorsRadius();
            const auto nearby = OStimNet::ActorUtils::GetNearbyActors(
                actor, radius, OStimNet::ActorUtils::OStimCondition::OnlyInOStim);
            std::unordered_set<uint64_t> seen;
            for (RE::Actor* a : nearby) {
                if (!a) continue;
                const int tid = store.GetActorThreadID(a->GetFormID());
                if (tid == -1) continue;
                if (store.GetThreadType(tid) != ThreadType::Sexual) continue;
                if (store.IsUndressing(tid)) continue;
                if (store.GetActorPtrs(tid).size() >= 5) continue;
                AppendActorChoice(arr, seen, a);
            }
            return arr.dump();
        });

    RegisterDecorator(
        "ostimnet_spectatable_scene_actor_choices",
        "Actions v2.0 choicesFrom array of nearby actors currently participating in a spectatable OStim scene (sexual or dance).",
        [](RE::Actor* actor) -> std::string {
            auto arr = nlohmann::json::array();
            if (!actor || !PublicFormIDToUUID) return arr.dump();
            auto& store = OStimNet::ThreadDataStore::GetSingleton();
            if (store.IsSpectatorSuppressed(actor->GetFormID())) return arr.dump();
            const float radius = OStimNet::Config::GetSingleton().NearbyActorsRadius();
            const auto nearby = OStimNet::ActorUtils::GetNearbyActors(
                actor, radius, OStimNet::ActorUtils::OStimCondition::OnlyInOStim);
            std::unordered_set<uint64_t> seen;
            for (RE::Actor* a : nearby) {
                if (!a) continue;
                const int tid = store.GetActorThreadID(a->GetFormID());
                if (tid == -1) continue;
                const ThreadType tt = store.GetThreadType(tid);
                if (tt != ThreadType::Sexual && tt != ThreadType::Dance) continue;
                AppendActorChoice(arr, seen, a);
            }
            return arr.dump();
        });

    RegisterDecorator(
        "ostimnet_thread_actor_choices",
        "Actions v2.0 choicesFrom array of all actors currently participating in this actor's own OStim thread (including the speaker).",
        [](RE::Actor* actor) -> std::string {
            auto arr = nlohmann::json::array();
            if (!actor || !PublicFormIDToUUID) return arr.dump();
            auto& store = OStimNet::ThreadDataStore::GetSingleton();
            const int tid = store.GetActorThreadID(actor->GetFormID());
            if (tid == -1) return arr.dump();
            std::unordered_set<uint64_t> seen;
            for (RE::Actor* a : store.GetActorPtrs(tid)) {
                AppendActorChoice(arr, seen, a);
            }
            return arr.dump();
        });

    RegisterDecorator(
        "ostimnet_available_sexual_intent_choices",
        "Actions v2.0 choicesFrom array of enabled sexual intents based on current OStimNet configuration.",
        [](RE::Actor*) -> std::string {
            return BuildSexualIntentChoices("").dump();
        });

    RegisterDecorator(
        "ostimnet_switchable_sexual_intent_choices",
        "Actions v2.0 choicesFrom array of enabled sexual intents excluding the actor's current thread intent.",
        [](RE::Actor* actor) -> std::string {
            std::string currentIntent;
            if (actor) {
                auto& store = OStimNet::ThreadDataStore::GetSingleton();
                const int tid = store.GetActorThreadID(actor->GetFormID());
                if (tid != -1) {
                    currentIntent = OStimNet::IntentToString(store.GetIntent(tid));
                    std::transform(currentIntent.begin(), currentIntent.end(), currentIntent.begin(),
                                   [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
                }
            }
            return BuildSexualIntentChoices(currentIntent).dump();
        });

    RegisterDecorator(
        "ostimnet_sex_pace_choices",
        "Actions v2.0 choicesFrom array of valid pace-change directions ('increase' and/or 'decrease') for the actor's current sexual scene.",
        [](RE::Actor* actor) -> std::string {
            auto arr = nlohmann::json::array();
            if (!actor || !g_ostimThreadInterface) return arr.dump();
            auto& store = OStimNet::ThreadDataStore::GetSingleton();
            const int tid = store.GetActorThreadID(actor->GetFormID());
            if (tid == -1 || store.GetThreadType(tid) != ThreadType::Sexual) return arr.dump();
            const int32_t maxSpeed = g_ostimThreadInterface->GetMaxSpeed(static_cast<uint32_t>(tid));
            if (maxSpeed <= 0) return arr.dump();
            const int32_t curSpeed = g_ostimThreadInterface->GetCurrentSpeed(static_cast<uint32_t>(tid));
            if (curSpeed < maxSpeed) {
                arr.push_back({
                    {"value", "increase"},
                    {"label", "increase — speed up or intensify the current position without changing acts"},
                    {"display", "faster pace"}
                });
            }
            if (curSpeed > 0) {
                arr.push_back({
                    {"value", "decrease"},
                    {"label", "decrease — slow down or soften the current position without changing acts"},
                    {"display", "slower pace"}
                });
            }
            return arr.dump();
        });

    RegisterDecorator(
        "ostimnet_available_dance_type_choices",
        "Actions v2.0 choicesFrom array of installed dance styles/types matching current dance filter settings (e.g. waltz, foxtrot, tango, salsa, bachata, ballet).",
        [](RE::Actor*) -> std::string {
            auto arr = nlohmann::json::array();
            for (const auto& t : GetInstalledDanceTypes(0, "")) {
                arr.push_back({
                    {"value", t},
                    {"label", t},
                    {"display", t}
                });
            }
            return arr.dump();
        });

    RegisterDecorator(
        "ostimnet_switchable_dance_type_choices",
        "Actions v2.0 choicesFrom array of installed dance styles/types available to switch to for this actor's current Dance thread.",
        [](RE::Actor* actor) -> std::string {
            auto arr = nlohmann::json::array();
            if (!actor) return arr.dump();
            auto& store = OStimNet::ThreadDataStore::GetSingleton();
            const int tid = store.GetActorThreadID(actor->GetFormID());
            if (tid == -1 || store.GetThreadType(tid) != ThreadType::Dance) return arr.dump();
            const uint32_t actorCount = static_cast<uint32_t>(store.GetActorFormIDs(tid).size());
            const std::string curScene = store.GetLastSceneID(tid);
            auto types = GetInstalledDanceTypes(actorCount, curScene);
            if (types.empty()) {
                types = GetInstalledDanceTypes(actorCount, "");
            }
            for (const auto& t : types) {
                arr.push_back({
                    {"value", t},
                    {"label", t},
                    {"display", t}
                });
            }
            return arr.dump();
        });

    RegisterDecorator(
        "ostimnet_vampire_bite_biter_choices",
        "Actions v2.0 choicesFrom array of actors eligible to act as the vampire biter in a new StartVampireBite scene with the speaker.",
        [](RE::Actor* actor) -> std::string {
            auto arr = nlohmann::json::array();
            if (!actor || !PublicFormIDToUUID) return arr.dump();
            const bool actorVamp = ActorUtils::IsVampire(actor);
            const float radius = OStimNet::Config::GetSingleton().NearbyActorsRadius();
            const auto nearby = OStimNet::ActorUtils::GetNearbyActors(
                actor, radius, OStimNet::ActorUtils::OStimCondition::OnlyNotInOStim);
            bool actorCanBiteAny = false;
            std::vector<RE::Actor*> vampPartners;
            for (RE::Actor* candidate : nearby) {
                if (!candidate || candidate->IsInCombat()) continue;
                if (ActorUtils::IsBlockedForNewEncounter(candidate, "ostimnet_vampire_bite_biter_choices")) continue;
                if (actorVamp && !actorCanBiteAny && CanPairVampireBiteDirection(actor, candidate)) {
                    actorCanBiteAny = true;
                }
                if (CanPairVampireBiteDirection(candidate, actor)) {
                    vampPartners.push_back(candidate);
                }
            }
            std::unordered_set<uint64_t> seen;
            if (actorCanBiteAny) {
                AppendActorChoice(arr, seen, actor);
            }
            for (RE::Actor* v : vampPartners) {
                AppendActorChoice(arr, seen, v);
            }
            return arr.dump();
        });

    RegisterDecorator(
        "ostimnet_vampire_bite_target_choices",
        "Actions v2.0 choicesFrom array of actors eligible to be bitten (target) in a new StartVampireBite scene with the speaker.",
        [](RE::Actor* actor) -> std::string {
            auto arr = nlohmann::json::array();
            if (!actor || !PublicFormIDToUUID) return arr.dump();
            const bool actorVamp = ActorUtils::IsVampire(actor);
            const float radius = OStimNet::Config::GetSingleton().NearbyActorsRadius();
            const auto nearby = OStimNet::ActorUtils::GetNearbyActors(
                actor, radius, OStimNet::ActorUtils::OStimCondition::OnlyNotInOStim);
            bool anyCanBiteActor = false;
            std::vector<RE::Actor*> biterTargets;
            for (RE::Actor* candidate : nearby) {
                if (!candidate || candidate->IsInCombat()) continue;
                if (ActorUtils::IsBlockedForNewEncounter(candidate, "ostimnet_vampire_bite_target_choices")) continue;
                if (actorVamp && CanPairVampireBiteDirection(actor, candidate)) {
                    biterTargets.push_back(candidate);
                }
                if (!anyCanBiteActor && CanPairVampireBiteDirection(candidate, actor)) {
                    anyCanBiteActor = true;
                }
            }
            std::unordered_set<uint64_t> seen;
            for (RE::Actor* t : biterTargets) {
                AppendActorChoice(arr, seen, t);
            }
            if (anyCanBiteActor) {
                AppendActorChoice(arr, seen, actor);
            }
            return arr.dump();
        });

    RegisterDecorator(
        "ostimnet_vampire_bite_intent_choices",
        "Actions v2.0 choicesFrom array of enabled non-sexual vampire bite intents based on current OStimNet configuration.",
        [](RE::Actor*) -> std::string {
            return BuildVampireBiteIntentChoices().dump();
        });

    RegisterDecorator(
        "ostimnet_thread_vampire_biter_choices",
        "Actions v2.0 choicesFrom array of vampire participants in this actor's active OStim thread who have a compatible vampire bite animation.",
        [](RE::Actor* actor) -> std::string {
            auto arr = nlohmann::json::array();
            if (!actor || !PublicFormIDToUUID) return arr.dump();
            auto& store = OStimNet::ThreadDataStore::GetSingleton();
            const int tid = store.GetActorThreadID(actor->GetFormID());
            if (tid == -1) return arr.dump();
            std::unordered_set<uint64_t> seen;
            for (RE::FormID fid : store.GetActorFormIDs(tid)) {
                auto* a = RE::TESForm::LookupByID<RE::Actor>(fid);
                if (!a) continue;
                if (ActorUtils::IsVampire(a) && CanThreadVampireBite(tid, a->GetFormID(), 0)) {
                    AppendActorChoice(arr, seen, a);
                }
            }
            return arr.dump();
        });

    RegisterDecorator(
        "ostimnet_thread_vampire_target_choices",
        "Actions v2.0 choicesFrom array of participants in this actor's active OStim thread who can be bitten by a qualifying vampire participant in the thread.",
        [](RE::Actor* actor) -> std::string {
            auto arr = nlohmann::json::array();
            if (!actor || !PublicFormIDToUUID) return arr.dump();
            auto& store = OStimNet::ThreadDataStore::GetSingleton();
            const int tid = store.GetActorThreadID(actor->GetFormID());
            if (tid == -1) return arr.dump();
            struct ThreadMember {
                RE::Actor* actor = nullptr;
                uint32_t fid = 0;
                bool canBite = false;
            };
            std::vector<ThreadMember> members;
            for (RE::FormID fid : store.GetActorFormIDs(tid)) {
                auto* a = RE::TESForm::LookupByID<RE::Actor>(fid);
                if (!a) continue;
                const bool canBite = ActorUtils::IsVampire(a) && CanThreadVampireBite(tid, a->GetFormID(), 0);
                members.push_back(ThreadMember{a, a->GetFormID(), canBite});
            }
            std::unordered_set<uint64_t> seen;
            for (const auto& tgt : members) {
                for (const auto& btr : members) {
                    if (btr.canBite && btr.fid != tgt.fid &&
                        CanThreadVampireBite(tid, btr.fid, tgt.fid)) {
                        AppendActorChoice(arr, seen, tgt.actor);
                        break;
                    }
                }
            }
            if (arr.empty()) {
                for (const auto& m : members) {
                    AppendActorChoice(arr, seen, m.actor);
                }
            }
            return arr.dump();
        });

    static bool s_dialogueCallbacksRegistered = false;
    if (!s_dialogueCallbacksRegistered && PublicRegisterEventCallback) {
        auto extractOriginatorFormId = [](const char* eventJson) -> uint32_t {
            if (!eventJson || eventJson[0] == '\0') return 0;
            auto j = nlohmann::json::parse(eventJson, nullptr, /*allow_exceptions=*/false);
            if (j.is_discarded() || !j.is_object()) return 0;
            if (j.contains("originatingActorFormId") && j["originatingActorFormId"].is_number_unsigned()) {
                return j["originatingActorFormId"].get<uint32_t>();
            }
            if (j.contains("originatingActorUUID") && j["originatingActorUUID"].is_number_unsigned() && PublicUUIDToFormID) {
                return PublicUUIDToFormID(j["originatingActorUUID"].get<uint64_t>());
            }
            return 0;
        };

        auto maybeQueueMidThreadWillingnessEval = [](uint32_t formId) {
            if (formId == 0 || !SkyrimNetDecisions::IsAvailable()) return;
            auto& store = OStimNet::ThreadDataStore::GetSingleton();
            const int threadID = store.GetActorThreadID(static_cast<RE::FormID>(formId));
            if (threadID < 0) return;
            const auto expectedEpoch = UI::GetSessionEpoch();
            UI::AddEpochTask(expectedEpoch, [threadID]() {
                SkyrimNetDecisions::EvaluateThreadWillingness(threadID);
            });
        };

        auto onDialogueRegistered = [extractOriginatorFormId, maybeQueueMidThreadWillingnessEval](const char* eventJson) {
            const uint32_t formId = extractOriginatorFormId(eventJson);
            if (formId != 0) {
                OStimNet::ThreadDataStore::GetSingleton().ConsumeCueForActor(static_cast<RE::FormID>(formId));
                maybeQueueMidThreadWillingnessEval(formId);
            }
        };
        auto onThoughtsRegistered = [extractOriginatorFormId, maybeQueueMidThreadWillingnessEval](const char* eventJson) {
            const uint32_t formId = extractOriginatorFormId(eventJson);
            if (formId != 0) {
                maybeQueueMidThreadWillingnessEval(formId);
            }
        };

        uint64_t cb1 = PublicRegisterEventCallback("dialogue", onDialogueRegistered);
        uint64_t cb2 = PublicRegisterEventCallback("dialogue_npc", onDialogueRegistered);
        uint64_t cb3 = PublicRegisterEventCallback("npc_thoughts", onThoughtsRegistered);
        s_dialogueCallbacksRegistered = (cb1 != 0 || cb2 != 0 || cb3 != 0);
        SKSE::log::info("SkyrimNetIntegration::Register: registered event callbacks (dialogue={}, dialogue_npc={}, npc_thoughts={}) for cue auto-clear and mid-thread willingness refresh",
                        cb1, cb2, cb3);
    }
}

// SanitizeLLMJson is defined in JsonService.h and shared across all translation units.

static bool EvaluatePreStartSexualSceneImpl(const std::vector<RE::FormID>& participantFormIDs, const std::string& evalId, const std::string& reason, bool forceChat) {
    if (!forceChat && SkyrimNetDecisions::IsAvailable()) {
        return SkyrimNetDecisions::EvaluatePreStartSexualScene(
            participantFormIDs, evalId, reason,
            [participantFormIDs, evalId, reason]() {
                EvaluatePreStartSexualScene(participantFormIDs, evalId, reason, /*forceChat=*/true);
            });
    }
    if (!PublicSendCustomPromptToLLM) {
        SKSE::log::warn("EvaluatePreStartSexualScene: PublicSendCustomPromptToLLM unavailable (SkyrimNet v8+ required).");
        return false;
    }

    // Build name→FormID map and actors name list from the participant list.
    // Captured by value into the callback so name resolution works without
    // walking all loaded forms.
    std::map<std::string, RE::FormID> nameToFormID;
    nlohmann::json actorUUIDs = nlohmann::json::array();
    std::vector<std::string> actorNameVec;

    for (RE::FormID fid : participantFormIDs) {
        std::string displayName;
        if (auto* actor = RE::TESForm::LookupByID<RE::Actor>(fid))
            displayName = OStimNet::ThreadDataStore::GetActorDisplayName(actor, "");
        if (!displayName.empty()) {
            nameToFormID[displayName] = fid;
            actorNameVec.push_back(displayName);
            uint64_t uuid = ActorRefIDToUUID(fid);
            if (uuid != 0) actorUUIDs.push_back(uuid);
        }
    }

    // Build context JSON for the prompt template.
    bool hasPlayer = false;
    auto* playerRef = RE::PlayerCharacter::GetSingleton();
    for (RE::FormID fid : participantFormIDs) {
        if (playerRef && playerRef->GetFormID() == fid) hasPlayer = true;
    }

    bool isMaleFemalePair = OStimNet::ActorUtils::IsMaleRoleFemalePair(participantFormIDs);

    bool askUndress = (hasPlayer
        ? OStimNet::Config::GetSingleton().EnableUndressingPlayer()
        : OStimNet::Config::GetSingleton().EnableUndressingNpc()) && isMaleFemalePair;

    nlohmann::json ctx;
    ctx["actors"]            = actorUUIDs;
    ctx["eventFilterUUIDs"]  = actorUUIDs;
    ctx["actorNames"]        = OStimNet::FormatActorList(actorNameVec);
    ctx["participant_count"] = static_cast<int>(participantFormIDs.size());
    ctx["reason"]            = reason;
    ctx["askUndress"]        = askUndress;

    // Also inject flat slots in case the prompt template needs them.
    for (int i = 0; i < 5; ++i) {
        std::string keyId   = "participant" + std::to_string(i + 1) + "_formid";
        std::string keyName = "participant" + std::to_string(i + 1) + "_name";
        if (i < static_cast<int>(participantFormIDs.size())) {
            RE::FormID fid = participantFormIDs[i];
            ctx[keyId] = static_cast<uint32_t>(fid);
            auto it = std::find_if(nameToFormID.begin(), nameToFormID.end(),
                                   [fid](const auto& p) { return p.second == fid; });
            ctx[keyName] = (it != nameToFormID.end()) ? it->first : "";
        } else {
            ctx[keyId]   = 0;
            ctx[keyName] = "";
        }
    }

    // Snapshot originalParticipants as uint32 array for the result JSON.
    nlohmann::json originalParticipants = nlohmann::json::array();
    for (RE::FormID fid : participantFormIDs)
        originalParticipants.push_back(static_cast<uint32_t>(fid));

    std::string contextJson = ctx.dump();
    SKSE::log::info("EvaluatePreStartSexualScene: queuing LLM prompt, participants={}",
                    participantFormIDs.size());

    std::string promptName = "ostimnet_evaluations/ostimnet_evaluate_prestart_sexual";
    std::string llmVariant = OStimNet::Config::GetSingleton().GmLlmVariant();

    auto callbackHolder = std::make_shared<std::function<void(const char*, int)>>();

    *callbackHolder = [callbackHolder, nameToFormID, originalParticipants, askUndress, evalId, reason,
                       contextJson, promptName, llmVariant](const char* response, int success) {
        SKSE::log::info("EvaluatePreStartSexualScene callback: success={}", success);

        auto retryAction = [callbackHolder, promptName, llmVariant, contextJson]() {
            SKSE::log::info("EvaluatePreStartSexualScene: retrying LLM request.");
            if (PublicSendCustomPromptToLLM)
                PublicSendCustomPromptToLLM(
                    promptName.c_str(), llmVariant.c_str(),
                    contextJson.c_str(), *callbackHolder);
        };
        auto ignoreAction = [originalParticipants, evalId]() {
            SKSE::log::info("EvaluatePreStartSexualScene: player chose to ignore failed evaluation.");
            nlohmann::json ignoreResult;
            ignoreResult["originalParticipants"] = originalParticipants;
            ignoreResult["evalId"]               = evalId;
            OStimNet::FireModEvent("ostimnet_sexual_evaluation_finished", ignoreResult.dump().c_str(), 0.0f);
        };

        if (!success || !response || response[0] == '\0') {
            SKSE::log::warn("EvaluatePreStartSexualScene: LLM returned failure or empty response.");
            ShowLLMRetryModal(
                "Pre-Start Sexual Scene",
                "The LLM evaluation failed (HTTP or connection error).",
                retryAction, ignoreAction);
            return;
        }

        nlohmann::json resp = nlohmann::json::parse(response, nullptr, /*exceptions=*/false);
        if (resp.is_discarded()) {
            // LLM may have wrapped the JSON in markdown fences or added prose — try to salvage it.
            SKSE::log::warn("EvaluatePreStartSexualScene: raw response was not valid JSON, attempting sanitization.");
            std::string sanitized = JsonService::SanitizeLLMJson(response);
            if (!sanitized.empty())
                resp = nlohmann::json::parse(sanitized, nullptr, /*exceptions=*/false);
        }
        if (resp.is_discarded()) {
            SKSE::log::warn("EvaluatePreStartSexualScene: LLM response was not valid JSON (even after sanitization). Raw: {}",
                            response ? response : "(null)");
            ShowLLMRetryModal(
                "Pre-Start Sexual Scene",
                "The LLM returned an unreadable response.",
                retryAction, ignoreAction);
            return;
        }

        auto resolveNames = [&](const nlohmann::json& src, const char* key) {
            return JsonService::ResolveNamesToFormIDs(src, key, nameToFormID, "EvaluatePreStartSexualScene");
        };

        // Prompt returns {"reason":..., "scene": {"intent":..., "mainActors":[...], "secondaryActors":[...], ...}}
        // "scene" is null when the LLM determines no viable role assignments are possible.
        if (!resp.contains("scene") || resp["scene"].is_null()) {
            SKSE::log::info("EvaluatePreStartSexualScene: LLM returned scene=null (not enough willing participants).");
            nlohmann::json nullResult;
            nullResult["originalParticipants"] = originalParticipants;
            OStimNet::FireModEvent("ostimnet_sexual_evaluation_finished", nullResult.dump().c_str(), 2.0f);
            return;
        }
        const nlohmann::json& scene = resp["scene"];

        std::string resolvedIntent = scene.value("intent", "");
        if (resolvedIntent.empty()) resolvedIntent = "lustful";
        std::string resolvedFurniture = scene.value("furniture", "");
        if (resolvedFurniture == "floor") resolvedFurniture = "";

        auto mainFormIDs = resolveNames(scene, "mainActors");
        auto secFormIDs  = resolveNames(scene, "secondaryActors");

        // Guardrail: LLMs sometimes place all actors in mainActors and leave secondaryActors empty.
        // If secondary is empty and main has more than one actor, move the last main actor to secondary.
        if (secFormIDs.empty() && mainFormIDs.size() > 1) {
            SKSE::log::info("EvaluatePreStartSexualScene: secondary actors empty with {} main actors — moving last main actor to secondary.",
                            mainFormIDs.size());
            secFormIDs.push_back(mainFormIDs.back());
            mainFormIDs.erase(mainFormIDs.size() - 1);
        }

        std::size_t totalActors = mainFormIDs.size() + secFormIDs.size();
        std::string intentLower = resolvedIntent;
        std::transform(intentLower.begin(), intentLower.end(), intentLower.begin(),
                       [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
        const bool intentAllowsUndress = (intentLower != "aggressive" && intentLower != "dom");
        bool useUndress = askUndress && intentAllowsUndress && totalActors == 2 && resolvedFurniture.empty() &&
                          scene.contains("undress") && scene["undress"].is_boolean() && scene["undress"].get<bool>();

        nlohmann::json result;
        result["originalParticipants"] = originalParticipants;
        result["intent"]               = resolvedIntent;
        result["furniture"]            = resolvedFurniture;
        result["evalId"]               = evalId;
        result["undressMode"]          = useUndress ? "true" : "false";
        result["main"]                 = std::move(mainFormIDs);
        result["secondary"]            = std::move(secFormIDs);
        result["reason"]               = resp.value("reason", reason);
        bool actorsExcluded = (totalActors < originalParticipants.size());

        // Build excluded FormID array: originalParticipants minus (main ∪ secondary).
        nlohmann::json excluded = nlohmann::json::array();
        if (actorsExcluded) {
            for (const auto& origFID : originalParticipants) {
                uint32_t fidVal = origFID.get<uint32_t>();
                bool found = false;
                for (const auto& m : result["main"])
                    if (m.get<uint32_t>() == fidVal) { found = true; break; }
                if (!found)
                    for (const auto& s : result["secondary"])
                        if (s.get<uint32_t>() == fidVal) { found = true; break; }
                if (!found) excluded.push_back(fidVal);
            }
        }
        result["excluded"] = excluded;

        std::string resultJson = result.dump();
        SKSE::log::info("EvaluatePreStartSexualScene: result built, totalActors={}, actorsExcluded={}, result={}",
                        totalActors, actorsExcluded, resultJson);

        if (originalParticipants.size() > 1 && totalActors <= 1) {
            SKSE::log::info("EvaluatePreStartSexualScene: only {} actor(s) after evaluation, aborting.", totalActors);
            OStimNet::FireModEvent("ostimnet_sexual_evaluation_finished", resultJson.c_str(), 2.0f);
        } else if (actorsExcluded) {
            SKSE::log::info("EvaluatePreStartSexualScene: LLM excluded actor(s), final={} vs original={}.",
                            totalActors, originalParticipants.size());
            OStimNet::FireModEvent("ostimnet_sexual_evaluation_finished", resultJson.c_str(), 3.0f);
        } else {
            OStimNet::FireModEvent("ostimnet_sexual_evaluation_finished", resultJson.c_str(), 1.0f);
        }
    };

    bool queued = PublicSendCustomPromptToLLM(
        promptName.c_str(), llmVariant.c_str(), contextJson.c_str(), *callbackHolder);

    if (!queued)
        SKSE::log::warn("EvaluatePreStartSexualScene: PublicSendCustomPromptToLLM returned false (immediate failure).");
    return queued;
}

bool EvaluatePreStartSexualScene(const std::vector<RE::FormID>& participantFormIDs, const std::string& evalId, const std::string& reason, bool forceChat) {
    if (!forceChat && OStimNet::OVirginityService::GetSingleton().IsLoaded()) {
        OStimNet::OVirginityService::GetSingleton().EnsureActorsResolved(
            participantFormIDs,
            [participantFormIDs, evalId, reason]() {
                if (!EvaluatePreStartSexualSceneImpl(participantFormIDs, evalId, reason, false)) {
                    nlohmann::json fail;
                    nlohmann::json orig = nlohmann::json::array();
                    for (RE::FormID fid : participantFormIDs) {
                        orig.push_back(static_cast<uint32_t>(fid));
                    }
                    fail["originalParticipants"] = std::move(orig);
                    fail["evalId"] = evalId;
                    OStimNet::FireModEvent("ostimnet_sexual_evaluation_finished", fail.dump().c_str(), 0.0f);
                }
            },
            true);
        return true;
    }
    return EvaluatePreStartSexualSceneImpl(participantFormIDs, evalId, reason, forceChat);
}

static bool EvaluateExternalSexualThreadImpl(const std::vector<RE::FormID>& participantFormIDs,
                                              int threadID,
                                              bool forceChat) {
    if (!forceChat && SkyrimNetDecisions::IsAvailable()) {
        const auto fallbackEpoch = OStimNet::UI::GetSessionEpoch();
        return SkyrimNetDecisions::EvaluateExternalSexualThread(
            participantFormIDs, threadID,
            [participantFormIDs, threadID, fallbackEpoch]() {
                if (!EvaluateExternalSexualThread(participantFormIDs, threadID, /*forceChat=*/true)) {
                    OStimNet::OStimEventListener::CancelPendingThreadOnGameThread(fallbackEpoch, threadID);
                }
            });
    }
    if (!PublicSendCustomPromptToLLM) {
        SKSE::log::warn("EvaluateExternalSexualThread: PublicSendCustomPromptToLLM unavailable (SkyrimNet v8+ required).");
        return false;
    }

    // Build name→FormID map and actors name list from the participant list.
    // Captured by value into the callback so name resolution works without
    // walking all loaded forms.
    std::map<std::string, RE::FormID> nameToFormID;
    nlohmann::json actorUUIDs = nlohmann::json::array();
    std::vector<std::string> actorNameVec;

    for (RE::FormID fid : participantFormIDs) {
        std::string displayName;
        if (auto* actor = RE::TESForm::LookupByID<RE::Actor>(fid))
            displayName = OStimNet::ThreadDataStore::GetActorDisplayName(actor, "");
        if (!displayName.empty()) {
            nameToFormID[displayName] = fid;
            actorNameVec.push_back(displayName);
            uint64_t uuid = ActorRefIDToUUID(fid);
            if (uuid != 0) actorUUIDs.push_back(uuid);
        }
    }

    // Build context JSON for the prompt template.
    nlohmann::json ctx;
    ctx["actors"]            = actorUUIDs;
    ctx["eventFilterUUIDs"]  = actorUUIDs;
    ctx["actorNames"]        = OStimNet::FormatActorList(actorNameVec);
    ctx["participant_count"] = static_cast<int>(participantFormIDs.size());
    ctx["threadID"]          = threadID;
    ctx["sceneDescription"]  = OStimNet::GetSceneDescription(static_cast<uint32_t>(threadID));

    // Also inject flat slots in case the prompt template needs them.
    for (int i = 0; i < 5; ++i) {
        std::string keyId   = "participant" + std::to_string(i + 1) + "_formid";
        std::string keyName = "participant" + std::to_string(i + 1) + "_name";
        if (i < static_cast<int>(participantFormIDs.size())) {
            RE::FormID fid = participantFormIDs[i];
            ctx[keyId] = static_cast<uint32_t>(fid);
            auto it = std::find_if(nameToFormID.begin(), nameToFormID.end(),
                                   [fid](const auto& p) { return p.second == fid; });
            ctx[keyName] = (it != nameToFormID.end()) ? it->first : "";
        } else {
            ctx[keyId]   = 0;
            ctx[keyName] = "";
        }
    }

    std::string contextJson = ctx.dump();
    SKSE::log::info("EvaluateExternalSexualThread: queuing LLM prompt, threadID={}, participants={}",
                    threadID, participantFormIDs.size());

    std::string promptName = "ostimnet_evaluations/ostimnet_evaluate_external_sexual_thread";
    std::string llmVariant = OStimNet::Config::GetSingleton().GmLlmVariant();

    const auto expectedEpoch = OStimNet::UI::GetSessionEpoch();
    auto callbackHolder = std::make_shared<std::function<void(const char*, int)>>();

    *callbackHolder = [callbackHolder, nameToFormID, threadID, expectedEpoch, contextJson, promptName, llmVariant](const char* response, int success) {
        SKSE::log::info("EvaluateExternalSexualThread callback: success={}", success);

        auto retryAction = [callbackHolder, promptName, llmVariant, contextJson]() {
            SKSE::log::info("EvaluateExternalSexualThread: retrying LLM request.");
            if (PublicSendCustomPromptToLLM)
                PublicSendCustomPromptToLLM(
                    promptName.c_str(), llmVariant.c_str(),
                    contextJson.c_str(), *callbackHolder);
        };
        auto ignoreAction = [expectedEpoch, threadID]() {
            SKSE::log::info("EvaluateExternalSexualThread: player chose to ignore failed evaluation for thread {}.", threadID);
            OStimNet::OStimEventListener::CancelPendingThreadOnGameThread(expectedEpoch, threadID);
        };

        if (!success || !response || response[0] == '\0') {
            SKSE::log::warn("EvaluateExternalSexualThread: LLM returned failure or empty response.");
            ShowLLMRetryModal(
                "External Sexual Thread",
                "The LLM evaluation failed (HTTP or connection error).",
                retryAction, ignoreAction);
            return;
        }

        nlohmann::json resp = nlohmann::json::parse(response, nullptr, /*exceptions=*/false);
        if (resp.is_discarded()) {
            // LLM may have wrapped the JSON in markdown fences or added prose — try to salvage it.
            SKSE::log::warn("EvaluateExternalSexualThread: raw response was not valid JSON, attempting sanitization.");
            std::string sanitized = JsonService::SanitizeLLMJson(response);
            if (!sanitized.empty())
                resp = nlohmann::json::parse(sanitized, nullptr, /*exceptions=*/false);
        }
        if (resp.is_discarded()) {
            SKSE::log::warn("EvaluateExternalSexualThread: LLM response was not valid JSON (even after sanitization). Raw: {}",
                            response ? response : "(null)");
            ShowLLMRetryModal(
                "External Sexual Thread",
                "The LLM returned an unreadable response.",
                retryAction, ignoreAction);
            return;
        }

        auto resolveNames = [&](const nlohmann::json& src, const char* key) {
            return JsonService::ResolveNamesToFormIDs(src, key, nameToFormID, "EvaluateExternalSexualThread");
        };

        // Prompt returns {"reason":..., "scene": {"intent":..., "mainActors":[...], "secondaryActors":[...], ...}}
        // "scene" is null when the LLM determines no viable role assignments are possible.
        if (!resp.contains("scene") || resp["scene"].is_null()) {
            SKSE::log::info("EvaluateExternalSexualThread: LLM returned scene=null (not enough willing participants) for thread {}.", threadID);
            OStimNet::OStimEventListener::CancelPendingThreadOnGameThread(expectedEpoch, threadID);
            return;
        }
        const nlohmann::json& scene = resp["scene"];
        std::string effectiveIntent = scene.value("intent", "");

        nlohmann::json result;
        result["main"]      = resolveNames(scene, "mainActors");
        result["secondary"] = resolveNames(scene, "secondaryActors");

        // Guardrail: LLMs sometimes place all actors in mainActors and leave secondaryActors empty.
        // If secondary is empty and main has more than one actor, move the last main actor to secondary.
        if (result["secondary"].empty() && result["main"].size() > 1) {
            SKSE::log::info("EvaluateExternalSexualThread: secondary actors empty with {} main actors — moving last main actor to secondary.",
                            result["main"].size());
            result["secondary"].push_back(result["main"].back());
            result["main"].erase(result["main"].size() - 1);
        }

        SKSE::log::info("EvaluateExternalSexualThread: result built, threadID={}", threadID);

        OStimNet::UI::AddEpochTask(expectedEpoch, [threadID, effectiveIntent = std::move(effectiveIntent), result = std::move(result)]() {
            auto& store = OStimNet::ThreadDataStore::GetSingleton();
            if (!store.IsRegisteredAndPending(threadID)) {
                SKSE::log::info("EvaluateExternalSexualThread: thread {} no longer pending (ended before LLM response), discarding.", threadID);
                return;
            }
            if (g_ostimThreadInterface && !g_ostimThreadInterface->IsThreadValid(static_cast<uint32_t>(threadID))) {
                SKSE::log::warn("EvaluateExternalSexualThread: thread {} is no longer valid, discarding.", threadID);
                if (auto* listener = OStimNet::OStimEventListener::GetInstance()) {
                    listener->CancelPendingThread(threadID);
                } else {
                    store.ClearThread(threadID);
                }
                return;
            }

            SKSE::log::info("EvaluateExternalSexualThread: claiming thread {} as OStimNet", threadID);
            store.SetOStimNet(threadID, true);
            store.SetIntent(threadID, OStimNet::IntentFromString(effectiveIntent));
            store.SetSexual(threadID, true);

            // Resolve role arrays (already stored in `result` as uint32_t FormIDs) back to Actor*.
            auto resolveActors = [&](const char* key) -> std::vector<RE::Actor*> {
                std::vector<RE::Actor*> actors;
                if (!result.contains(key) || !result[key].is_array()) return actors;
                for (const auto& item : result[key]) {
                    if (!item.is_number_unsigned()) continue;
                    auto* actor = RE::TESForm::LookupByID<RE::Actor>(item.get<uint32_t>());
                    if (actor) actors.push_back(actor);
                }
                return actors;
            };

            store.SetMainActors(threadID, resolveActors("main"));
            store.SetSecondaryActors(threadID, resolveActors("secondary"));

            auto* listener = OStimNet::OStimEventListener::GetInstance();
            if (listener) {
                listener->ClaimPendingNonOStimNetThread(threadID);
            } else {
                SKSE::log::warn("EvaluateExternalSexualThread: listener is null, cannot claim thread {}", threadID);
            }
        });
    };

    bool queued = PublicSendCustomPromptToLLM(
        promptName.c_str(), llmVariant.c_str(), contextJson.c_str(), *callbackHolder);

    if (!queued)
        SKSE::log::warn("EvaluateExternalSexualThread: PublicSendCustomPromptToLLM returned false (immediate failure).");
    return queued;
}

bool EvaluateExternalSexualThread(const std::vector<RE::FormID>& participantFormIDs,
                                   int threadID,
                                   bool forceChat) {
    if (!forceChat && OStimNet::OVirginityService::GetSingleton().IsLoaded()) {
        const auto expectedEpoch = OStimNet::UI::GetSessionEpoch();
        OStimNet::OVirginityService::GetSingleton().EnsureActorsResolved(
            participantFormIDs,
            [participantFormIDs, threadID, expectedEpoch]() {
                if (!EvaluateExternalSexualThreadImpl(participantFormIDs, threadID, false)) {
                    OStimNet::OStimEventListener::CancelPendingThreadOnGameThread(expectedEpoch, threadID);
                }
            },
            false);
        return true;
    }
    return EvaluateExternalSexualThreadImpl(participantFormIDs, threadID, forceChat);
}

bool EvaluateNonSexualScene(const std::vector<RE::FormID>& participantFormIDs, const std::string& activity, const std::string& intent, RE::FormID initiatorFormID, const std::string& evalId, const std::string& reason, bool forceChat) {
    if (!forceChat && SkyrimNetDecisions::IsAvailable()) {
        return SkyrimNetDecisions::EvaluateNonSexualScene(
            participantFormIDs, activity, intent, initiatorFormID, evalId, reason,
            [participantFormIDs, activity, intent, initiatorFormID, evalId, reason]() {
                EvaluateNonSexualScene(participantFormIDs, activity, intent, initiatorFormID, evalId, reason, /*forceChat=*/true);
            });
    }
    if (!PublicSendCustomPromptToLLM) {
        SKSE::log::warn("EvaluateNonSexualScene: PublicSendCustomPromptToLLM unavailable (SkyrimNet v8+ required).");
        return false;
    }

    // Build name→FormID map and actors name list from the participant list.
    std::map<std::string, RE::FormID> nameToFormID;
    nlohmann::json actorUUIDs = nlohmann::json::array();
    std::vector<std::string> actorNameVec;

    for (RE::FormID fid : participantFormIDs) {
        std::string displayName;
        if (auto* actor = RE::TESForm::LookupByID<RE::Actor>(fid))
            displayName = OStimNet::ThreadDataStore::GetActorDisplayName(actor, "");
        if (!displayName.empty()) {
            nameToFormID[displayName] = fid;
            actorNameVec.push_back(displayName);
            uint64_t uuid = ActorRefIDToUUID(fid);
            if (uuid != 0) actorUUIDs.push_back(uuid);
        }
    }

    // Build context JSON for the prompt template.
    const bool isVampireBite = (activity == "vampirebiting");
    const bool enableAggressive = OStimNet::Config::GetSingleton().EnableAggressiveIntent();
    nlohmann::json ctx;
    ctx["actors"]                 = actorUUIDs;
    ctx["eventFilterUUIDs"]       = actorUUIDs;
    ctx["actorNames"]             = OStimNet::FormatActorList(actorNameVec);
    ctx["participant_count"]      = static_cast<int>(participantFormIDs.size());
    ctx["activity"]               = activity;
    ctx["isDance"]                = (activity == "dancing");
    ctx["isVampireBite"]          = isVampireBite;
    ctx["enableAggressiveIntent"] = enableAggressive;
    ctx["intent"]                 = intent;
    ctx["reason"]                 = reason;
    if (initiatorFormID != 0) {
        uint64_t uuid = ActorRefIDToUUID(initiatorFormID);
        ctx["initiator"] = uuid != 0 ? uuid : static_cast<uint64_t>(0);
    } else {
        ctx["initiator"] = nullptr;
    }

    // Also inject flat slots in case the prompt template needs them.
    for (int i = 0; i < 5; ++i) {
        std::string keyId   = "participant" + std::to_string(i + 1) + "_formid";
        std::string keyName = "participant" + std::to_string(i + 1) + "_name";
        if (i < static_cast<int>(participantFormIDs.size())) {
            RE::FormID fid = participantFormIDs[i];
            ctx[keyId] = static_cast<uint32_t>(fid);
            auto it = std::find_if(nameToFormID.begin(), nameToFormID.end(),
                                   [fid](const auto& p) { return p.second == fid; });
            ctx[keyName] = (it != nameToFormID.end()) ? it->first : "";
        } else {
            ctx[keyId]   = 0;
            ctx[keyName] = "";
        }
    }

    std::string contextJson = ctx.dump();
    SKSE::log::info("EvaluateNonSexualScene: queuing LLM prompt, participants={}",
                    participantFormIDs.size());

    std::string promptName = "ostimnet_evaluations/ostimnet_evaluate_nonsexual_scene";
    std::string llmVariant = OStimNet::Config::GetSingleton().GmLlmVariant();

    auto callbackHolder = std::make_shared<std::function<void(const char*, int)>>();

    *callbackHolder = [callbackHolder, nameToFormID, initiatorFormID, participantFormIDs, intent, activity, evalId, reason,
                       contextJson, promptName, llmVariant](const char* response, int success) {
        SKSE::log::info("EvaluateNonSexualScene callback: success={}", success);

        auto retryAction = [callbackHolder, promptName, llmVariant, contextJson]() {
            SKSE::log::info("EvaluateNonSexualScene: retrying LLM request.");
            if (PublicSendCustomPromptToLLM)
                PublicSendCustomPromptToLLM(
                    promptName.c_str(), llmVariant.c_str(),
                    contextJson.c_str(), *callbackHolder);
        };
        auto ignoreAction = [participantFormIDs, initiatorFormID, intent, activity, evalId]() {
            SKSE::log::info("EvaluateNonSexualScene: player chose to ignore failed evaluation.");
            nlohmann::json ignoreResult;
            auto origArr = nlohmann::json::array();
            for (RE::FormID fid : participantFormIDs)
                origArr.push_back(static_cast<uint32_t>(fid));
            ignoreResult["originalParticipants"] = std::move(origArr);
            ignoreResult["initiator"]            = static_cast<uint32_t>(initiatorFormID);
            ignoreResult["intent"]               = intent;
            ignoreResult["evalId"]               = evalId;
            ignoreResult["activity"]             = activity;
            OStimNet::FireModEvent("ostimnet_nonsexual_evaluation_finished", ignoreResult.dump().c_str(), 0.0f);
        };

        if (!success || !response || response[0] == '\0') {
            SKSE::log::warn("EvaluateNonSexualScene: LLM returned failure or empty response.");
            ShowLLMRetryModal(
                "Non-Sexual Scene",
                "The LLM evaluation failed (HTTP or connection error).",
                retryAction, ignoreAction);
            return;
        }

        nlohmann::json resp = nlohmann::json::parse(response, nullptr, /*exceptions=*/false);
        if (resp.is_discarded()) {
            // LLM may have wrapped the JSON in markdown fences or added prose — try to salvage it.
            SKSE::log::warn("EvaluateNonSexualScene: raw response was not valid JSON, attempting sanitization.");
            std::string sanitized = JsonService::SanitizeLLMJson(response);
            if (!sanitized.empty())
                resp = nlohmann::json::parse(sanitized, nullptr, /*exceptions=*/false);
        }
        if (resp.is_discarded()) {
            SKSE::log::warn("EvaluateNonSexualScene: LLM response was not valid JSON (even after sanitization). Raw: {}",
                            response ? response : "(null)");
            ShowLLMRetryModal(
                "Non-Sexual Scene",
                "The LLM returned an unreadable response.",
                retryAction, ignoreAction);
            return;
        }

        const bool isVampAct = (activity == "vampirebiting");
        const bool allowAgg  = OStimNet::Config::GetSingleton().EnableAggressiveIntent();
        auto normalizeNonSexIntent = [isVampAct, allowAgg](const std::string& raw) -> std::string {
            if (raw == "romantic" || raw == "platonic" || raw == "lustful" || raw == "transactional") {
                return raw;
            }
            if (isVampAct) {
                if (raw == "dom") return "dom";
                if (raw == "aggressive") return allowAgg ? "aggressive" : "dom";
            }
            return {};
        };
        std::string resolvedIntent = normalizeNonSexIntent(intent);
        if (resolvedIntent.empty()) {
            resolvedIntent = isVampAct ? "lustful" : "romantic";
        }
        if (resp.contains("intent") && resp["intent"].is_string()) {
            std::string respIntent = resp["intent"].get<std::string>();
            std::transform(respIntent.begin(), respIntent.end(), respIntent.begin(), [](unsigned char c) {
                return static_cast<char>(std::tolower(c));
            });
            std::string normResp = normalizeNonSexIntent(respIntent);
            if (!normResp.empty()) {
                resolvedIntent = std::move(normResp);
            }
        }

        // Build originalParticipants array once — reused in all result branches.
        auto origParticipants = nlohmann::json::array();
        for (RE::FormID fid : participantFormIDs)
            origParticipants.push_back(static_cast<uint32_t>(fid));

        bool start = resp.value("start", false);
        if (!start) {
            SKSE::log::info("EvaluateNonSexualScene: LLM returned start=false (scene should not start).");
            nlohmann::json noStartResult;
            noStartResult["start"]                = false;
            noStartResult["intent"]               = resolvedIntent;
            noStartResult["evalId"]               = evalId;
            noStartResult["activity"]             = activity;
            noStartResult["originalParticipants"] = origParticipants;
            noStartResult["initiator"]            = static_cast<uint32_t>(initiatorFormID);
            OStimNet::FireModEvent("ostimnet_nonsexual_evaluation_finished", noStartResult.dump().c_str(), 2.0f);
            return;
        }

        auto mainArr      = nlohmann::json::array();
        auto secondaryArr = nlohmann::json::array();

        if (resolvedIntent == "transactional" ||
            (isVampAct && (resolvedIntent == "dom" || resolvedIntent == "aggressive"))) {
            auto mainFormIDs = JsonService::ResolveNamesToFormIDs(resp, "mainActors", nameToFormID, "EvaluateNonSexualScene");
            auto secFormIDs  = JsonService::ResolveNamesToFormIDs(resp, "secondaryActors", nameToFormID, "EvaluateNonSexualScene");

            if (secFormIDs.empty() && mainFormIDs.size() > 1) {
                secFormIDs.push_back(mainFormIDs.back());
                mainFormIDs.erase(mainFormIDs.size() - 1);
            } else if (mainFormIDs.empty() && secFormIDs.size() > 1) {
                mainFormIDs.push_back(secFormIDs.front());
                secFormIDs.erase(0);
            }

            if ((!mainFormIDs.empty() && !secFormIDs.empty()) ||
                (participantFormIDs.size() == 1 && !mainFormIDs.empty())) {
                mainArr      = std::move(mainFormIDs);
                secondaryArr = std::move(secFormIDs);
            }
        }

        if (mainArr.empty() && secondaryArr.empty()) {
            // main = initiator; secondary = all other participants
            if (initiatorFormID != 0)
                mainArr.push_back(static_cast<uint32_t>(initiatorFormID));

            for (RE::FormID fid : participantFormIDs) {
                if (fid != initiatorFormID)
                    secondaryArr.push_back(static_cast<uint32_t>(fid));
            }
        }

        nlohmann::json result;
        result["start"]                = true;
        result["intent"]               = resolvedIntent;
        result["evalId"]               = evalId;
        result["activity"]             = activity;
        result["main"]                 = std::move(mainArr);
        result["secondary"]            = std::move(secondaryArr);
        result["originalParticipants"] = std::move(origParticipants);
        result["initiator"]            = static_cast<uint32_t>(initiatorFormID);
        result["reason"]               = resp.value("reason", reason);

        std::string resultJson = result.dump();
        SKSE::log::info("EvaluateNonSexualScene: result built, result={}", resultJson);
        OStimNet::FireModEvent("ostimnet_nonsexual_evaluation_finished", resultJson.c_str(), 1.0f);
    };

    bool queued = PublicSendCustomPromptToLLM(
        promptName.c_str(), llmVariant.c_str(), contextJson.c_str(), *callbackHolder);

    if (!queued)
        SKSE::log::warn("EvaluateNonSexualScene: PublicSendCustomPromptToLLM returned false (immediate failure).");
    return queued;
}

static bool EvaluateJoinOngoingSexImpl(RE::FormID joinerFormID,
                                       int threadID,
                                       const std::string& evalId,
                                       const std::string& reason,
                                       bool forceChat) {
    if (!forceChat && SkyrimNetDecisions::IsAvailable()) {
        return SkyrimNetDecisions::EvaluateJoinOngoingSex(
            joinerFormID, threadID, evalId, reason,
            [joinerFormID, threadID, evalId, reason]() {
                EvaluateJoinOngoingSex(joinerFormID, threadID, evalId, reason, /*forceChat=*/true);
            });
    }
    if (!PublicSendCustomPromptToLLM) {
        SKSE::log::warn("EvaluateJoinOngoingSex: PublicSendCustomPromptToLLM unavailable (SkyrimNet v8+ required).");
        return false;
    }

    // Fetch current participants and intent from ThreadDataStore.
    auto& store = OStimNet::ThreadDataStore::GetSingleton();
    const auto& currentActorPtrs = store.GetActorPtrs(threadID);
    std::string currentIntent = OStimNet::IntentToString(store.GetIntent(threadID));

    std::vector<RE::FormID> currentParticipantFormIDs;
    currentParticipantFormIDs.reserve(currentActorPtrs.size());
    for (RE::Actor* a : currentActorPtrs)
        if (a) currentParticipantFormIDs.push_back(a->GetFormID());

    if (joinerFormID == 0 || currentParticipantFormIDs.empty() ||
        std::find(currentParticipantFormIDs.begin(), currentParticipantFormIDs.end(), joinerFormID) !=
            currentParticipantFormIDs.end()) {
        SKSE::log::warn("EvaluateJoinOngoingSex: invalid or already-participating joiner 0x{:08X} for thread {}",
                        static_cast<uint32_t>(joinerFormID), threadID);
        return false;
    }

    // Captured by value into the callback so name resolution works without
    // walking all loaded forms.
    std::map<std::string, RE::FormID> nameToFormID;
    nlohmann::json currentActorUUIDs = nlohmann::json::array();
    std::vector<std::string> currentActorNameVec;

    for (RE::FormID fid : currentParticipantFormIDs) {
        std::string displayName;
        if (auto* actor = RE::TESForm::LookupByID<RE::Actor>(fid))
            displayName = OStimNet::ThreadDataStore::GetActorDisplayName(actor, "");
        if (!displayName.empty()) {
            nameToFormID[displayName] = fid;
            currentActorNameVec.push_back(displayName);
            uint64_t uuid = ActorRefIDToUUID(fid);
            if (uuid != 0) currentActorUUIDs.push_back(uuid);
        }
    }

    std::string joinerName;
    uint64_t joinerUUID = 0;
    if (auto* joiner = RE::TESForm::LookupByID<RE::Actor>(joinerFormID)) {
        joinerName = OStimNet::ThreadDataStore::GetActorDisplayName(joiner, "");
        joinerUUID = ActorToUUID(joiner);
    }
    if (!joinerName.empty())
        nameToFormID[joinerName] = joinerFormID;

    // Build context JSON for the prompt template.
    nlohmann::json joinEventFilter = currentActorUUIDs;
    joinEventFilter.push_back(joinerUUID);

    nlohmann::json ctx;
    ctx["currentActors"]     = currentActorUUIDs;
    ctx["eventFilterUUIDs"]  = std::move(joinEventFilter);
    ctx["currentActorNames"] = OStimNet::FormatActorList(currentActorNameVec);
    ctx["joiner"]            = joinerUUID;
    ctx["joinerName"]        = joinerName;
    ctx["joinerFormID"]      = static_cast<uint32_t>(joinerFormID);
    ctx["currentIntent"]     = currentIntent;
    ctx["threadType"]        = ThreadTypeToString(store.GetThreadType(threadID));
    ctx["threadID"]          = threadID;
    ctx["participant_count"] = static_cast<int>(currentParticipantFormIDs.size()) + 1;
    ctx["reason"]            = reason;

    std::string contextJson = ctx.dump();
    SKSE::log::info("EvaluateJoinOngoingSex: queuing LLM prompt, threadID={}, joiner='{}', currentParticipants={}",
                    threadID, joinerName, currentParticipantFormIDs.size());

    std::string promptName = "ostimnet_evaluations/ostimnet_evaluate_join_ongoing_sex";
    std::string llmVariant = OStimNet::Config::GetSingleton().GmLlmVariant();

    auto callbackHolder = std::make_shared<std::function<void(const char*, int)>>();

    *callbackHolder = [callbackHolder, nameToFormID, threadID, joinerFormID, currentParticipantFormIDs, evalId, reason,
                       contextJson, promptName, llmVariant](const char* response, int success) {
        SKSE::log::info("EvaluateJoinOngoingSex callback: success={}", success);

        auto retryAction = [callbackHolder, promptName, llmVariant, contextJson]() {
            SKSE::log::info("EvaluateJoinOngoingSex: retrying LLM request.");
            if (PublicSendCustomPromptToLLM)
                PublicSendCustomPromptToLLM(
                    promptName.c_str(), llmVariant.c_str(),
                    contextJson.c_str(), *callbackHolder);
        };
        auto ignoreAction = [threadID, joinerFormID, currentParticipantFormIDs, evalId]() {
            SKSE::log::info("EvaluateJoinOngoingSex: player chose to ignore failed evaluation.");
            nlohmann::json ignoreResult;
            ignoreResult["threadID"] = threadID;
            ignoreResult["joiner"]   = static_cast<uint32_t>(joinerFormID);
            ignoreResult["evalId"]   = evalId;
            auto curArr = nlohmann::json::array();
            for (RE::FormID fid : currentParticipantFormIDs)
                curArr.push_back(static_cast<uint32_t>(fid));
            ignoreResult["currentParticipants"] = std::move(curArr);
            OStimNet::FireModEvent("ostimnet_join_sex_evaluation_finished", ignoreResult.dump().c_str(), 0.0f);
        };

        if (!success || !response || response[0] == '\0') {
            SKSE::log::warn("EvaluateJoinOngoingSex: LLM returned failure or empty response.");
            ShowLLMRetryModal(
                "Join Ongoing Sex",
                "The LLM evaluation failed (HTTP or connection error).",
                retryAction, ignoreAction);
            return;
        }

        nlohmann::json resp = nlohmann::json::parse(response, nullptr, /*exceptions=*/false);
        if (resp.is_discarded()) {
            SKSE::log::warn("EvaluateJoinOngoingSex: raw response was not valid JSON, attempting sanitization.");
            std::string sanitized = JsonService::SanitizeLLMJson(response);
            if (!sanitized.empty())
                resp = nlohmann::json::parse(sanitized, nullptr, /*exceptions=*/false);
        }
        if (resp.is_discarded()) {
            SKSE::log::warn("EvaluateJoinOngoingSex: LLM response was not valid JSON (even after sanitization). Raw: {}",
                            response ? response : "(null)");
            ShowLLMRetryModal(
                "Join Ongoing Sex",
                "The LLM returned an unreadable response.",
                retryAction, ignoreAction);
            return;
        }

        auto resolveNames = [&](const nlohmann::json& src, const char* key) {
            return JsonService::ResolveNamesToFormIDs(src, key, nameToFormID, "EvaluateJoinOngoingSex");
        };

        auto joinCurArr = nlohmann::json::array();
        for (RE::FormID fid : currentParticipantFormIDs)
            joinCurArr.push_back(static_cast<uint32_t>(fid));

        if (!resp.contains("scene") || resp["scene"].is_null()) {
            SKSE::log::info("EvaluateJoinOngoingSex: LLM returned scene=null (decided not to proceed).");
            nlohmann::json noJoinResult;
            noJoinResult["threadID"]           = threadID;
            noJoinResult["joiner"]             = static_cast<uint32_t>(joinerFormID);
            noJoinResult["evalId"]             = evalId;
            noJoinResult["currentParticipants"] = joinCurArr;
            OStimNet::FireModEvent("ostimnet_join_sex_evaluation_finished", noJoinResult.dump().c_str(), 2.0f);
            return;
        }
        const nlohmann::json& scene = resp["scene"];

        nlohmann::json result;
        result["threadID"]           = threadID;
        result["joiner"]             = static_cast<uint32_t>(joinerFormID);
        result["evalId"]             = evalId;
        result["currentParticipants"] = std::move(joinCurArr);
        result["intent"]             = scene.value("intent", "");
        result["main"]               = resolveNames(scene, "mainActors");
        result["secondary"]          = resolveNames(scene, "secondaryActors");
        result["reason"]             = resp.value("reason", reason);

        // Guardrail: LLMs sometimes place all actors in mainActors and leave secondaryActors empty.
        // If secondary is empty and main has more than one actor, move the last main actor to secondary.
        if (result["secondary"].empty() && result["main"].size() > 1) {
            SKSE::log::info("EvaluateJoinOngoingSex: secondary actors empty with {} main actors — moving last main actor to secondary.",
                            result["main"].size());
            result["secondary"].push_back(result["main"].back());
            result["main"].erase(result["main"].size() - 1);
        }

        std::string resultJson = result.dump();
        SKSE::log::info("EvaluateJoinOngoingSex: result built, threadID={}, result={}", threadID, resultJson);
        OStimNet::FireModEvent("ostimnet_join_sex_evaluation_finished", resultJson.c_str(), 1.0f);
    };

    bool queued = PublicSendCustomPromptToLLM(
        promptName.c_str(), llmVariant.c_str(), contextJson.c_str(), *callbackHolder);

    if (!queued)
        SKSE::log::warn("EvaluateJoinOngoingSex: PublicSendCustomPromptToLLM returned false (immediate failure).");
    return queued;
}

bool EvaluateJoinOngoingSex(RE::FormID joinerFormID,
                            int threadID,
                            const std::string& evalId,
                            const std::string& reason,
                            bool forceChat) {
    if (joinerFormID == 0) return false;
    const auto currentActorPtrs = OStimNet::ThreadDataStore::GetSingleton().GetActorPtrs(threadID);
    if (currentActorPtrs.empty()) {
        SKSE::log::warn("EvaluateJoinOngoingSex: thread {} has no active participants", threadID);
        return false;
    }
    for (RE::Actor* a : currentActorPtrs) {
        if (a && a->GetFormID() == joinerFormID) {
            SKSE::log::warn("EvaluateJoinOngoingSex: joiner 0x{:08X} is already in thread {}",
                            static_cast<uint32_t>(joinerFormID), threadID);
            return false;
        }
    }

    if (!forceChat && OStimNet::OVirginityService::GetSingleton().IsLoaded()) {
        std::vector<RE::FormID> allFormIDs;
        allFormIDs.reserve(currentActorPtrs.size() + 1);
        for (RE::Actor* a : currentActorPtrs) {
            if (a) allFormIDs.push_back(a->GetFormID());
        }
        allFormIDs.push_back(joinerFormID);

        OStimNet::OVirginityService::GetSingleton().EnsureActorsResolved(
            allFormIDs,
            [joinerFormID, threadID, evalId, reason]() {
                if (!EvaluateJoinOngoingSexImpl(joinerFormID, threadID, evalId, reason, false)) {
                    nlohmann::json fail;
                    fail["threadID"] = threadID;
                    fail["joiner"] = static_cast<uint32_t>(joinerFormID);
                    fail["evalId"] = evalId;
                    nlohmann::json cur = nlohmann::json::array();
                    for (RE::Actor* a : OStimNet::ThreadDataStore::GetSingleton().GetActorPtrs(threadID)) {
                        if (a) cur.push_back(static_cast<uint32_t>(a->GetFormID()));
                    }
                    fail["currentParticipants"] = std::move(cur);
                    OStimNet::FireModEvent("ostimnet_join_sex_evaluation_finished", fail.dump().c_str(), 0.0f);
                }
            },
            true);
        return true;
    }
    return EvaluateJoinOngoingSexImpl(joinerFormID, threadID, evalId, reason, forceChat);
}

static bool EvaluateInviteToSexImpl(RE::FormID inviterFormID,
                                    const std::vector<RE::FormID>& inviteeFormIDs,
                                    int threadID,
                                    const std::string& evalId,
                                    const std::string& reason,
                                    bool forceChat) {
    if (!forceChat && SkyrimNetDecisions::IsAvailable()) {
        return SkyrimNetDecisions::EvaluateInviteToSex(
            inviterFormID, inviteeFormIDs, threadID, evalId, reason,
            [inviterFormID, inviteeFormIDs, threadID, evalId, reason]() {
                EvaluateInviteToSex(inviterFormID, inviteeFormIDs, threadID, evalId, reason, /*forceChat=*/true);
            });
    }
    if (!PublicSendCustomPromptToLLM) {
        SKSE::log::warn("EvaluateInviteToSex: PublicSendCustomPromptToLLM unavailable (SkyrimNet v8+ required).");
        return false;
    }

    // Fetch current participants and intent from ThreadDataStore.
    auto& store = OStimNet::ThreadDataStore::GetSingleton();
    const auto& currentActorPtrs = store.GetActorPtrs(threadID);
    std::string currentIntent = OStimNet::IntentToString(store.GetIntent(threadID));

    std::vector<RE::FormID> currentParticipantFormIDs;
    currentParticipantFormIDs.reserve(currentActorPtrs.size());
    for (RE::Actor* a : currentActorPtrs)
        if (a) currentParticipantFormIDs.push_back(a->GetFormID());

    if (currentParticipantFormIDs.empty()) {
        SKSE::log::warn("EvaluateInviteToSex: thread {} has no active participants", threadID);
        return false;
    }

    // Build a combined name→FormID map: current participants + invitees.
    // Captured by value into the callback so name resolution works without
    // walking all loaded forms.
    std::map<std::string, RE::FormID> nameToFormID;
    nlohmann::json currentActorUUIDs = nlohmann::json::array();
    std::vector<std::string> currentActorNameVec;

    for (RE::FormID fid : currentParticipantFormIDs) {
        std::string displayName;
        if (auto* actor = RE::TESForm::LookupByID<RE::Actor>(fid))
            displayName = OStimNet::ThreadDataStore::GetActorDisplayName(actor, "");
        if (!displayName.empty()) {
            nameToFormID[displayName] = fid;
            currentActorNameVec.push_back(displayName);
            uint64_t uuid = ActorRefIDToUUID(fid);
            if (uuid != 0) currentActorUUIDs.push_back(uuid);
        }
    }

    nlohmann::json inviteeUUIDs = nlohmann::json::array();
    std::vector<std::string> inviteeNameVec;
    for (RE::FormID fid : inviteeFormIDs) {
        std::string displayName;
        if (auto* actor = RE::TESForm::LookupByID<RE::Actor>(fid))
            displayName = OStimNet::ThreadDataStore::GetActorDisplayName(actor, "");
        if (!displayName.empty()) {
            nameToFormID[displayName] = fid;
            inviteeNameVec.push_back(displayName);
            uint64_t uuid = ActorRefIDToUUID(fid);
            if (uuid != 0) inviteeUUIDs.push_back(uuid);
        }
    }

    std::string inviterName;
    uint64_t inviterUUID = 0;
    if (auto* inviter = RE::TESForm::LookupByID<RE::Actor>(inviterFormID)) {
        inviterName = OStimNet::ThreadDataStore::GetActorDisplayName(inviter, "");
        inviterUUID = ActorToUUID(inviter);
    }

    // Build context JSON for the prompt template.
    nlohmann::json invEventFilter = currentActorUUIDs;
    for (const auto& u : inviteeUUIDs) invEventFilter.push_back(u);

    nlohmann::json ctx;
    ctx["currentActors"]     = currentActorUUIDs;
    ctx["eventFilterUUIDs"]  = std::move(invEventFilter);
    ctx["currentActorNames"] = OStimNet::FormatActorList(currentActorNameVec);
    ctx["inviter"]           = inviterUUID;
    ctx["inviterName"]       = inviterName;
    ctx["inviterFormID"]     = static_cast<uint32_t>(inviterFormID);
    ctx["invitees"]          = inviteeUUIDs;
    ctx["inviteeNames"]      = OStimNet::FormatActorList(inviteeNameVec);
    ctx["currentIntent"]     = currentIntent;
    ctx["threadType"]        = ThreadTypeToString(store.GetThreadType(threadID));
    ctx["threadID"]          = threadID;
    ctx["participant_count"] = static_cast<int>(currentParticipantFormIDs.size()) + static_cast<int>(inviteeFormIDs.size());
    ctx["reason"]            = reason;

    std::string contextJson = ctx.dump();
    SKSE::log::info("EvaluateInviteToSex: queuing LLM prompt, threadID={}, inviter='{}', invitees={}",
                    threadID, inviterName, inviteeFormIDs.size());

    std::string promptName = "ostimnet_evaluations/ostimnet_evaluate_invite_to_sex";
    std::string llmVariant = OStimNet::Config::GetSingleton().GmLlmVariant();

    auto callbackHolder = std::make_shared<std::function<void(const char*, int)>>();

    *callbackHolder = [callbackHolder, nameToFormID, threadID, inviterFormID, inviteeFormIDs, currentParticipantFormIDs, evalId, reason,
                       contextJson, promptName, llmVariant](const char* response, int success) {

        auto retryAction = [callbackHolder, promptName, llmVariant, contextJson]() {
            SKSE::log::info("EvaluateInviteToSex: retrying LLM request.");
            if (PublicSendCustomPromptToLLM)
                PublicSendCustomPromptToLLM(
                    promptName.c_str(), llmVariant.c_str(),
                    contextJson.c_str(), *callbackHolder);
        };
        auto ignoreAction = [threadID, inviterFormID, inviteeFormIDs, currentParticipantFormIDs, evalId]() {
            SKSE::log::info("EvaluateInviteToSex: player chose to ignore failed evaluation.");
            nlohmann::json ignoreResult;
            ignoreResult["threadID"] = threadID;
            ignoreResult["inviter"]  = static_cast<uint32_t>(inviterFormID);
            ignoreResult["evalId"]   = evalId;
            nlohmann::json inviteesArr = nlohmann::json::array();
            for (RE::FormID fid : inviteeFormIDs)
                inviteesArr.push_back(static_cast<uint32_t>(fid));
            ignoreResult["invitees"] = std::move(inviteesArr);
            auto curArr = nlohmann::json::array();
            for (RE::FormID fid : currentParticipantFormIDs)
                curArr.push_back(static_cast<uint32_t>(fid));
            ignoreResult["currentParticipants"] = std::move(curArr);
            OStimNet::FireModEvent("ostimnet_invite_sex_evaluation_finished", ignoreResult.dump().c_str(), 0.0f);
        };

        if (!success || !response || response[0] == '\0') {
            SKSE::log::warn("EvaluateInviteToSex: LLM returned failure or empty response.");
            ShowLLMRetryModal(
                "Invite to Sex",
                "The LLM evaluation failed (HTTP or connection error).",
                retryAction, ignoreAction);
            return;
        }

        nlohmann::json resp = nlohmann::json::parse(response, nullptr, /*exceptions=*/false);
        if (resp.is_discarded()) {
            SKSE::log::warn("EvaluateInviteToSex: raw response was not valid JSON, attempting sanitization.");
            std::string sanitized = JsonService::SanitizeLLMJson(response);
            if (!sanitized.empty())
                resp = nlohmann::json::parse(sanitized, nullptr, /*exceptions=*/false);
        }
        if (resp.is_discarded()) {
            SKSE::log::warn("EvaluateInviteToSex: LLM response was not valid JSON (even after sanitization). Raw: {}",
                            response ? response : "(null)");
            ShowLLMRetryModal(
                "Invite to Sex",
                "The LLM returned an unreadable response.",
                retryAction, ignoreAction);
            return;
        }

        auto resolveNames = [&](const nlohmann::json& src, const char* key) {
            return JsonService::ResolveNamesToFormIDs(src, key, nameToFormID, "EvaluateInviteToSex");
        };

        auto invCurArr = nlohmann::json::array();
        for (RE::FormID fid : currentParticipantFormIDs)
            invCurArr.push_back(static_cast<uint32_t>(fid));

        if (!resp.contains("scene") || resp["scene"].is_null()) {
            SKSE::log::info("EvaluateInviteToSex: LLM returned scene=null (decided not to proceed).");
            nlohmann::json noInviteResult;
            noInviteResult["threadID"] = threadID;
            noInviteResult["inviter"]  = static_cast<uint32_t>(inviterFormID);
            noInviteResult["evalId"]   = evalId;
            nlohmann::json inviteesArrNo = nlohmann::json::array();
            for (RE::FormID fid : inviteeFormIDs)
                inviteesArrNo.push_back(static_cast<uint32_t>(fid));
            noInviteResult["invitees"]            = std::move(inviteesArrNo);
            noInviteResult["currentParticipants"] = invCurArr;
            OStimNet::FireModEvent("ostimnet_invite_sex_evaluation_finished", noInviteResult.dump().c_str(), 2.0f);
            return;
        }
        const nlohmann::json& scene = resp["scene"];

        nlohmann::json mainArr      = resolveNames(scene, "mainActors");
        nlohmann::json secondaryArr = resolveNames(scene, "secondaryActors");

        // Guardrail: if secondary is empty and main has more than one actor, move the last main actor to secondary.
        if (secondaryArr.empty() && mainArr.size() > 1) {
            SKSE::log::info("EvaluateInviteToSex: secondary actors empty with {} main actors — moving last main actor to secondary.",
                            mainArr.size());
            secondaryArr.push_back(mainArr.back());
            mainArr.erase(mainArr.size() - 1);
        }

        std::unordered_set<uint32_t> includedRoleFIDs;
        for (const auto& item : mainArr) {
            if (item.is_number_unsigned()) includedRoleFIDs.insert(item.get<uint32_t>());
        }
        for (const auto& item : secondaryArr) {
            if (item.is_number_unsigned()) includedRoleFIDs.insert(item.get<uint32_t>());
        }

        nlohmann::json acceptedInviteesArr = nlohmann::json::array();
        nlohmann::json excludedInviteesArr = nlohmann::json::array();
        nlohmann::json allInviteesArr      = nlohmann::json::array();
        for (RE::FormID fid : inviteeFormIDs) {
            uint32_t ufid = static_cast<uint32_t>(fid);
            allInviteesArr.push_back(ufid);
            if (includedRoleFIDs.count(ufid)) {
                acceptedInviteesArr.push_back(ufid);
            } else {
                excludedInviteesArr.push_back(ufid);
            }
        }

        if (acceptedInviteesArr.empty()) {
            SKSE::log::info("EvaluateInviteToSex: LLM included 0 invitees in scene roles — treating as declined.");
            nlohmann::json noInviteResult;
            noInviteResult["threadID"]            = threadID;
            noInviteResult["inviter"]             = static_cast<uint32_t>(inviterFormID);
            noInviteResult["evalId"]              = evalId;
            noInviteResult["invitees"]            = std::move(allInviteesArr);
            noInviteResult["currentParticipants"] = std::move(invCurArr);
            OStimNet::FireModEvent("ostimnet_invite_sex_evaluation_finished", noInviteResult.dump().c_str(), 2.0f);
            return;
        }

        nlohmann::json result;
        result["threadID"]            = threadID;
        result["inviter"]             = static_cast<uint32_t>(inviterFormID);
        result["evalId"]              = evalId;
        result["currentParticipants"] = std::move(invCurArr);
        result["invitees"]            = std::move(acceptedInviteesArr);
        result["excluded"]            = std::move(excludedInviteesArr);
        result["intent"]              = scene.value("intent", "");
        result["main"]                = std::move(mainArr);
        result["secondary"]           = std::move(secondaryArr);
        result["reason"]              = resp.value("reason", reason);

        std::string resultJson = result.dump();
        SKSE::log::info("EvaluateInviteToSex: result built, threadID={}, result={}", threadID, resultJson);
        OStimNet::FireModEvent("ostimnet_invite_sex_evaluation_finished", resultJson.c_str(), 1.0f);
    };

    bool queued = PublicSendCustomPromptToLLM(
        promptName.c_str(), llmVariant.c_str(), contextJson.c_str(), *callbackHolder);

    if (!queued)
        SKSE::log::warn("EvaluateInviteToSex: PublicSendCustomPromptToLLM returned false (immediate failure).");
    return queued;
}

bool EvaluateInviteToSex(RE::FormID inviterFormID,
                         const std::vector<RE::FormID>& inviteeFormIDs,
                         int threadID,
                         const std::string& evalId,
                         const std::string& reason,
                         bool forceChat) {
    const auto currentActorPtrs = OStimNet::ThreadDataStore::GetSingleton().GetActorPtrs(threadID);
    if (currentActorPtrs.empty()) {
        SKSE::log::warn("EvaluateInviteToSex: thread {} has no active participants", threadID);
        return false;
    }

    std::unordered_set<RE::FormID> excludedOrSeen;
    if (inviterFormID != 0) excludedOrSeen.insert(inviterFormID);
    for (RE::Actor* a : currentActorPtrs) {
        if (a) excludedOrSeen.insert(a->GetFormID());
    }

    std::vector<RE::FormID> cleanInvitees;
    cleanInvitees.reserve(inviteeFormIDs.size());
    for (RE::FormID fid : inviteeFormIDs) {
        if (fid == 0 || !excludedOrSeen.insert(fid).second) {
            SKSE::log::warn(
                "EvaluateInviteToSex: skipping duplicate or already-participating invitee 0x{:08X} for thread {}",
                static_cast<uint32_t>(fid), threadID);
            continue;
        }
        if (!RE::TESForm::LookupByID<RE::Actor>(fid)) {
            SKSE::log::warn("EvaluateInviteToSex: could not resolve invitee FormID 0x{:08X}",
                            static_cast<uint32_t>(fid));
            continue;
        }
        cleanInvitees.push_back(fid);
    }

    if (cleanInvitees.empty()) {
        SKSE::log::warn("EvaluateInviteToSex: no valid outside invitees remain for thread {}", threadID);
        return false;
    }

    if (!forceChat && OStimNet::OVirginityService::GetSingleton().IsLoaded()) {
        std::vector<RE::FormID> allFormIDs;
        allFormIDs.reserve(currentActorPtrs.size() + 1 + cleanInvitees.size());
        for (RE::Actor* a : currentActorPtrs) {
            if (a) allFormIDs.push_back(a->GetFormID());
        }
        if (inviterFormID != 0) allFormIDs.push_back(inviterFormID);
        allFormIDs.insert(allFormIDs.end(), cleanInvitees.begin(), cleanInvitees.end());

        OStimNet::OVirginityService::GetSingleton().EnsureActorsResolved(
            allFormIDs,
            [inviterFormID, cleanInvitees, threadID, evalId, reason]() {
                if (!EvaluateInviteToSexImpl(inviterFormID, cleanInvitees, threadID, evalId, reason, false)) {
                    nlohmann::json fail;
                    fail["threadID"] = threadID;
                    fail["inviter"] = static_cast<uint32_t>(inviterFormID);
                    fail["evalId"] = evalId;
                    nlohmann::json inv = nlohmann::json::array();
                    for (RE::FormID fid : cleanInvitees) {
                        inv.push_back(static_cast<uint32_t>(fid));
                    }
                    fail["invitees"] = std::move(inv);
                    nlohmann::json cur = nlohmann::json::array();
                    for (RE::Actor* a : OStimNet::ThreadDataStore::GetSingleton().GetActorPtrs(threadID)) {
                        if (a) cur.push_back(static_cast<uint32_t>(a->GetFormID()));
                    }
                    fail["currentParticipants"] = std::move(cur);
                    OStimNet::FireModEvent("ostimnet_invite_sex_evaluation_finished", fail.dump().c_str(), 0.0f);
                }
            },
            true);
        return true;
    }
    return EvaluateInviteToSexImpl(inviterFormID, cleanInvitees, threadID, evalId, reason, forceChat);
}

bool EvaluateLocationScan(const std::string& contextJson,
                          const std::map<std::string, RE::FormID>& nameToFormID,
                          uint64_t scanGen,
                          bool forceChat) {
    if (!forceChat && SkyrimNetDecisions::IsAvailable()) {
        return SkyrimNetDecisions::EvaluateLocationScan(
            contextJson, nameToFormID, scanGen,
            [contextJson, nameToFormID, scanGen]() {
                EvaluateLocationScan(contextJson, nameToFormID, scanGen, /*forceChat=*/true);
            });
    }
    if (!PublicSendCustomPromptToLLM) {
        SKSE::log::warn("EvaluateLocationScan: PublicSendCustomPromptToLLM is null (SkyrimNet v8+ required), scan skipped");
        return false;
    }

    SKSE::log::info("EvaluateLocationScan: queuing LLM scan (context={})", contextJson);

    std::string promptName = "ostimnet_evaluations/ostimnet_scan_location";
    std::string llmVariant = OStimNet::Config::GetSingleton().GmLlmVariant();

    auto callbackHolder = std::make_shared<std::function<void(const char*, int)>>();

    *callbackHolder = [callbackHolder, nameToFormID, contextJson, promptName, llmVariant, scanGen](const char* response, int success) {
        // Discard the result if the player moved to a new location while the
        // LLM was processing — the generation counter was bumped by ScheduleScan.
        if (OStimNet::LocationScanService::GetSingleton().GetGeneration() != scanGen) {
            SKSE::log::info(
                "EvaluateLocationScan callback: scan gen={} superseded (current={}), discarding result",
                scanGen, OStimNet::LocationScanService::GetSingleton().GetGeneration());
            return;
        }

        SKSE::log::info("EvaluateLocationScan callback: success={}", success);

        auto retryAction = [callbackHolder, promptName, llmVariant, contextJson]() {
            SKSE::log::info("EvaluateLocationScan: retrying LLM request.");
            if (PublicSendCustomPromptToLLM)
                PublicSendCustomPromptToLLM(
                    promptName.c_str(), llmVariant.c_str(),
                    contextJson.c_str(), *callbackHolder);
        };
        auto ignoreAction = [nameToFormID]() {
            SKSE::log::info("EvaluateLocationScan: player chose to ignore failed evaluation.");
            nlohmann::json ignoreResult;
            auto origArr = nlohmann::json::array();
            for (const auto& [name, fid] : nameToFormID)
                origArr.push_back(static_cast<uint32_t>(fid));
            ignoreResult["originalParticipants"] = std::move(origArr);
            FireModEvent("ostimnet_location_scan_result", ignoreResult.dump().c_str(), 0.0f);
        };

        if (!success || !response || response[0] == '\0') {
            SKSE::log::warn("EvaluateLocationScan: LLM returned failure or empty response");
            ShowLLMRetryModal(
                "Location Scan",
                "The LLM evaluation failed (HTTP or connection error).",
                retryAction, ignoreAction);
            return;
        }

        nlohmann::json resp = nlohmann::json::parse(response, nullptr, /*exceptions=*/false);
        if (resp.is_discarded()) {
            SKSE::log::warn("EvaluateLocationScan: raw response was not valid JSON, attempting sanitization");
            std::string sanitized = JsonService::SanitizeLLMJson(response);
            if (!sanitized.empty())
                resp = nlohmann::json::parse(sanitized, nullptr, /*exceptions=*/false);
        }

        if (resp.is_discarded()) {
            SKSE::log::warn("EvaluateLocationScan: LLM response was not valid JSON (even after sanitization). Raw: {}",
                            response ? response : "(null)");
            ShowLLMRetryModal(
                "Location Scan",
                "The LLM returned an unreadable response.",
                retryAction, ignoreAction);
            return;
        }

        // Prompt returns {"reason":..., "scene": {"intent":..., "mainActors":[...], "secondaryActors":[...], ...}}
        // "scene" is null when the LLM determines no viable role assignments are possible.
        if (!resp.contains("scene") || resp["scene"].is_null()) {
            SKSE::log::info("EvaluateLocationScan: LLM returned scene=null (not enough willing participants).");
            OStimNet::FireModEvent("ostimnet_location_scan_result", "", 2.0f);
            return;
        }
        const nlohmann::json& scene = resp["scene"];

        auto resolveNames = [&](const nlohmann::json& src, const char* key) {
            return JsonService::ResolveNamesToFormIDs(src, key, nameToFormID, "EvaluateLocationScan");
        };

        const bool startOnlyInBeds = OStimNet::Config::GetSingleton().LocationScanStartOnlyInBeds();

        nlohmann::json result;
        result["intent"]           = scene.value("intent", "");
        result["main"]             = resolveNames(scene, "mainActors");
        result["secondary"]        = resolveNames(scene, "secondaryActors");
        result["furniture"]        = startOnlyInBeds ? std::string("bed") : scene.value("furniture", "bed");

        // Guardrail: LLMs sometimes place all actors in mainActors and leave secondaryActors empty.
        // If secondary is empty and main has more than one actor, move the last main actor to secondary.
        if (result["secondary"].empty() && result["main"].size() > 1) {
            SKSE::log::info("EvaluateLocationScan: secondary actors empty with {} main actors — moving last main actor to secondary.",
                            result["main"].size());
            result["secondary"].push_back(result["main"].back());
            result["main"].erase(result["main"].size() - 1);
        }

        std::size_t totalActors = result["main"].size() + result["secondary"].size();

        bool hasPlayer = false;
        for (const auto& fidVal : result["main"]) {
            if (fidVal.is_number_unsigned() && fidVal.get<uint32_t>() == 0x14) hasPlayer = true;
        }
        for (const auto& fidVal : result["secondary"]) {
            if (fidVal.is_number_unsigned() && fidVal.get<uint32_t>() == 0x14) hasPlayer = true;
        }
        const std::string resolvedFurn = result["furniture"].get<std::string>();
        std::string intentLower = result["intent"].get<std::string>();
        std::transform(intentLower.begin(), intentLower.end(), intentLower.begin(),
                       [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
        const bool intentAllowsUndress = (intentLower != "aggressive" && intentLower != "dom");
        const bool undressingEnabled = hasPlayer
            ? OStimNet::Config::GetSingleton().EnableUndressingPlayer()
            : OStimNet::Config::GetSingleton().EnableUndressingNpc();
        const bool useUndress = undressingEnabled && intentAllowsUndress && totalActors == 2 &&
                                (resolvedFurn.empty() || resolvedFurn == "floor") &&
                                scene.contains("undress") && scene["undress"].is_boolean() && scene["undress"].get<bool>();
        result["undressMode"]      = useUndress ? "true" : "false";
        result["reason"]           = resp.value("reason", "");
        std::size_t suggestedActorsCount = 0;
        if (scene.contains("mainActors") && scene["mainActors"].is_array()) suggestedActorsCount += scene["mainActors"].size();
        if (scene.contains("secondaryActors") && scene["secondaryActors"].is_array()) suggestedActorsCount += scene["secondaryActors"].size();

        std::string jsonStr = result.dump();
        float numArg;
        if (totalActors < suggestedActorsCount) {
            numArg = 3.0f;
            SKSE::log::info("EvaluateLocationScan: result — missing participants (resolved {} of {} suggested) | reason: {}",
                            totalActors, suggestedActorsCount, resp.value("reason", "(none)"));
        } else if (totalActors >= 1 && !result["main"].empty()) {
            numArg = 1.0f;
            SKSE::log::info("EvaluateLocationScan: result — participants found (resolved {}) | reason: {}",
                            totalActors, resp.value("reason", "(none)"));
        } else {
            numArg = 2.0f;
            SKSE::log::info("EvaluateLocationScan: result — not enough participants (resolved {}) | reason: {}",
                            totalActors, resp.value("reason", "(none)"));
        }

        FireModEvent("ostimnet_location_scan_result", jsonStr.c_str(), numArg);
    };

    bool queued = PublicSendCustomPromptToLLM(
        promptName.c_str(), llmVariant.c_str(), contextJson.c_str(), *callbackHolder);

    if (!queued)
        SKSE::log::warn("EvaluateLocationScan: PublicSendCustomPromptToLLM returned false (immediate failure)");
    return queued;
}

bool EvaluateScheduledSceneAdvance(int threadID, std::function<void()> onDone, bool /*forceChat*/) {
    if (!g_ostimThreadInterface || !g_ostimThreadInterface->IsThreadValid(static_cast<uint32_t>(threadID)) ||
        !ThreadDataStore::GetSingleton().IsOStimNet(threadID) ||
        !ThreadDataStore::GetSingleton().GetSexual(threadID).value_or(false)) {
        SKSE::log::info("EvaluateScheduledSceneAdvance: thread {} invalid or non-sexual, skipping", threadID);
        onDone();
        return false;
    }
    if (ThreadDataStore::GetSingleton().IsUndressing(threadID)) {
        SKSE::log::info("EvaluateScheduledSceneAdvance: thread {} is currently undressing, skipping", threadID);
        onDone();
        return false;
    }
    nlohmann::json result;
    result["threadID"] = threadID;
    result["reason"]   = "Scheduled progression: shift to a fresh pose or next natural stage fitting recent dialogue and mood.";
    std::string jsonStr = result.dump();
    SKSE::log::info("EvaluateScheduledSceneAdvance: triggering RAG scene advance for thread {}", threadID);
    FireModEvent("ostimnet_scene_change_schedule_finished", jsonStr.c_str(), 1.0f);
    onDone();
    return true;
}

bool EvaluatePulloutDecision(int threadID, bool forceChat) {
    if (!forceChat && SkyrimNetDecisions::IsAvailable()) {
        return SkyrimNetDecisions::EvaluatePulloutDecision(
            threadID,
            [threadID]() {
                EvaluatePulloutDecision(threadID, /*forceChat=*/true);
            });
    }
    if (!PublicSendCustomPromptToLLM) {
        SKSE::log::warn("EvaluatePulloutDecision: PublicSendCustomPromptToLLM unavailable");
        PulloutService::GetSingleton().OnLLMFailure(threadID);
        return false;
    }

    if (!g_ostimThreadInterface || !g_ostimThreadInterface->IsThreadValid(static_cast<uint32_t>(threadID)) ||
        !ThreadDataStore::GetSingleton().IsOStimNet(threadID)) {
        SKSE::log::info("EvaluatePulloutDecision: thread {} is no longer valid", threadID);
        PulloutService::GetSingleton().OnLLMFailure(threadID);
        return false;
    }

    auto allActors = ThreadDataStore::GetSingleton().GetActorPtrs(threadID);
    if (allActors.empty()) {
        PulloutService::GetSingleton().OnLLMFailure(threadID);
        return false;
    }

    std::vector<RE::Actor*> actors;
    const char* curScene = g_ostimThreadInterface->GetCurrentSceneID(static_cast<uint32_t>(threadID));
    auto pairs = PulloutService::GetVaginalPairs(curScene);

    constexpr uint32_t kMaxActors = 8;
    OstimNG_API::Thread::ActorData buffer[kMaxActors];
    uint32_t count = g_ostimThreadInterface->GetActors(static_cast<uint32_t>(threadID), buffer, kMaxActors);

    int peakingGiverSlot = -1;
    int matchingReceiverSlot = -1;
    float maxEx = -1.0f;
    for (const auto& pair : pairs) {
        if (pair.giverSlot >= 0 && static_cast<uint32_t>(pair.giverSlot) < count) {
            float ex = buffer[pair.giverSlot].excitement;
            if (ex > maxEx) {
                maxEx = ex;
                peakingGiverSlot = pair.giverSlot;
                matchingReceiverSlot = pair.receiverSlot;
            }
        }
    }

    if (peakingGiverSlot >= 0 && matchingReceiverSlot >= 0) {
        if (static_cast<uint32_t>(peakingGiverSlot) < count) {
            auto* a = RE::TESForm::LookupByID<RE::Actor>(buffer[peakingGiverSlot].formID);
            if (a) actors.push_back(a);
        }
        if (static_cast<uint32_t>(matchingReceiverSlot) < count) {
            auto* a = RE::TESForm::LookupByID<RE::Actor>(buffer[matchingReceiverSlot].formID);
            if (a && (actors.empty() || a != actors.front())) actors.push_back(a);
        }
    }

    if (actors.empty()) {
        actors = allActors;
    }

    nlohmann::json actorUUIDs = nlohmann::json::array();
    std::vector<std::string> actorNameVec;
    for (auto* actor : actors) {
        if (!actor) continue;
        uint64_t uuid = ActorToUUID(actor);
        if (uuid != 0) {
            actorUUIDs.push_back(uuid);
            actorNameVec.push_back(ThreadDataStore::GetActorDisplayName(actor, ""));
        }
    }

    nlohmann::json contextJson;
    contextJson["actors"] = std::move(actorUUIDs);
    contextJson["actorNames"] = OStimNet::FormatActorList(actorNameVec);
    contextJson["intent"] = OStimNet::IntentToString(ThreadDataStore::GetSingleton().GetIntent(threadID));
    contextJson["currentSceneDescription"] = OStimNet::GetSceneDescription(static_cast<uint32_t>(threadID));
    contextJson["threadID"] = threadID;

    std::string contextStr = contextJson.dump();
    std::string promptName = "ostimnet_evaluations/ostimnet_evaluate_pullout_decision";
    std::string llmVariant = OStimNet::Config::GetSingleton().GmLlmVariant();

    auto callbackHolder = std::make_shared<std::function<void(const char*, int)>>();
    *callbackHolder = [threadID, promptName, llmVariant, contextStr, callbackHolder](const char* responseJsonStr, int success) {
        if (!g_ostimThreadInterface || !g_ostimThreadInterface->IsThreadValid(static_cast<uint32_t>(threadID)) ||
            !ThreadDataStore::GetSingleton().IsOStimNet(threadID)) {
            SKSE::log::info("EvaluatePulloutDecision: thread {} is no longer valid during LLM wait", threadID);
            PulloutService::GetSingleton().OnLLMFailure(threadID);
            return;
        }

        auto retryAction = [threadID, promptName, llmVariant, contextStr, callbackHolder]() {
            SKSE::log::info("EvaluatePulloutDecision: retrying prompt for thread {}", threadID);
            PublicSendCustomPromptToLLM(promptName.c_str(), llmVariant.c_str(), contextStr.c_str(), *callbackHolder);
        };
        auto ignoreAction = [threadID]() {
            SKSE::log::info("EvaluatePulloutDecision: player chose to ignore failed pullout evaluation for thread {}", threadID);
            PulloutService::GetSingleton().OnLLMFailure(threadID);
        };

        if (!success || !responseJsonStr || responseJsonStr[0] == '\0') {
            SKSE::log::error("EvaluatePulloutDecision: LLM request failed for thread {}", threadID);
            ShowLLMRetryModal("Pullout Decision", "The LLM request failed or returned an empty response.", retryAction, ignoreAction);
            return;
        }

        nlohmann::json resp = nlohmann::json::parse(responseJsonStr, nullptr, /*exceptions=*/false);
        if (resp.is_discarded()) {
            std::string sanitized = JsonService::SanitizeLLMJson(responseJsonStr);
            if (!sanitized.empty())
                resp = nlohmann::json::parse(sanitized, nullptr, /*exceptions=*/false);
        }

        if (resp.is_discarded()) {
            SKSE::log::error("EvaluatePulloutDecision: failed to parse response JSON: {}", responseJsonStr ? responseJsonStr : "(null)");
            ShowLLMRetryModal("Pullout Decision", "Failed to parse the LLM response.", retryAction, ignoreAction);
            return;
        }

        std::string decision = "finish_inside";
        if (resp.contains("decision") && resp["decision"].is_string()) {
            decision = resp["decision"].get<std::string>();
        }

        SKSE::log::info("EvaluatePulloutDecision: LLM returned decision='{}' for thread {}", decision, threadID);
        PulloutService::GetSingleton().OnLLMDecision(threadID, decision);
    };

    bool queued = PublicSendCustomPromptToLLM(promptName.c_str(), llmVariant.c_str(), contextStr.c_str(), *callbackHolder);
    if (!queued) {
        SKSE::log::warn("EvaluatePulloutDecision: PublicSendCustomPromptToLLM returned false");
        PulloutService::GetSingleton().OnLLMFailure(threadID);
        return false;
    }
    return true;
}

namespace {

// Cleans plain-text responses from fast ("meta") LLMs:
// - Strips `<think>...</think>` blocks if a reasoning model is configured
// - Strips markdown code fences and surrounding quotes
// - Collapses internal newlines/tabs to single spaces and trims whitespace
std::string SanitizePlainTextLLMOutput(const char* raw, size_t maxChars = 420) {
    if (!raw || raw[0] == '\0') return "";
    std::string s(raw);

    // Strip any <think>...</think> blocks (case-sensitive common tag).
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

    // Strip markdown code fences if present.
    if (s.find("```") != std::string::npos) {
        std::string noFences;
        noFences.reserve(s.size());
        size_t i = 0;
        while (i < s.size()) {
            if (i + 2 < s.size() && s[i] == '`' && s[i + 1] == '`' && s[i + 2] == '`') {
                i += 3;
                while (i < s.size() && s[i] != '\n' && s[i] != ' ') ++i;
                continue;
            }
            noFences.push_back(s[i++]);
        }
        s = std::move(noFences);
    }

    // Collapse whitespace and newlines into clean single spaces.
    std::string collapsed;
    collapsed.reserve(s.size());
    bool prevSpace = true;
    for (unsigned char c : s) {
        if (c == '\r' || c == '\n' || c == '\t' || c == ' ') {
            if (!prevSpace) {
                collapsed.push_back(' ');
                prevSpace = true;
            }
        } else {
            collapsed.push_back(static_cast<char>(c));
            prevSpace = false;
        }
    }
    while (!collapsed.empty() && collapsed.back() == ' ') collapsed.pop_back();

    // Strip surrounding matching quotes or backticks.
    while (collapsed.size() >= 2 &&
           ((collapsed.front() == '"' && collapsed.back() == '"') ||
            (collapsed.front() == '\'' && collapsed.back() == '\'') ||
            (collapsed.front() == '`' && collapsed.back() == '`'))) {
        collapsed = collapsed.substr(1, collapsed.size() - 2);
        while (!collapsed.empty() && collapsed.front() == ' ') collapsed.erase(collapsed.begin());
        while (!collapsed.empty() && collapsed.back() == ' ') collapsed.pop_back();
    }

    if (collapsed.size() > maxChars) {
        size_t cut = collapsed.rfind('.', maxChars);
        if (cut != std::string::npos && cut > maxChars / 2) {
            collapsed.resize(cut + 1);
        } else {
            collapsed.resize(maxChars);
            while (!collapsed.empty() && collapsed.back() == ' ') collapsed.pop_back();
            if (!collapsed.empty() && collapsed.back() != '.') collapsed += '.';
        }
    }

    return collapsed;
}

RE::Actor* ResolveDefaultReactionTarget(int threadID, RE::Actor* speaker) {
    if (!speaker || threadID < 0) return nullptr;
    auto* player = RE::PlayerCharacter::GetSingleton();
    const auto actors = ThreadDataStore::GetSingleton().GetActorPtrs(threadID);

    if (player && speaker != static_cast<RE::Actor*>(player)) {
        for (RE::Actor* a : actors) {
            if (a == static_cast<RE::Actor*>(player)) {
                return player;
            }
        }
    }
    for (RE::Actor* a : actors) {
        if (a && a != speaker) {
            return a;
        }
    }
    return nullptr;
}

std::string BuildDeterministicEncounterSummary(const EncounterStopSnapshot& snap) {
    const std::string participants = !snap.actorNames.empty()
        ? snap.actorNames
        : (!snap.mainActorNames.empty() ? snap.mainActorNames : "Participants");

    if (snap.threadType != ThreadType::Sexual && snap.threadType != ThreadType::Dance) {
        if (snap.interrupted) {
            return (snap.interruptReason == "arrest")
                ? ("The intimate moment involving " + participants + " was abruptly cut short by crime and guard intervention.")
                : ("The intimate moment involving " + participants + " was abruptly interrupted by sudden combat and danger.");
        }
        for (const auto& entry : snap.timeline) {
            if (!entry.text.empty()) return entry.text;
        }
        return "";
    }

    if (snap.timeline.empty()) {
        if (snap.interrupted) {
            const std::string noun = (snap.threadType == ThreadType::Dance)
                ? "The dance involving " : "The sexual encounter involving ";
            return (snap.interruptReason == "arrest")
                ? (noun + participants + " was abruptly cut short by crime and guard intervention.")
                : (noun + participants + " was abruptly interrupted by sudden combat and danger.");
        }
        return "";
    }

    // Single-stage non-interrupted encounter: return the scene description directly without LLM call.
    if (snap.timeline.size() == 1 && !snap.interrupted) {
        std::string out = snap.timeline[0].text;
        if (!snap.timeline[0].paceAnnotation.empty()) {
            out += " (" + snap.timeline[0].paceAnnotation + ").";
        }
        return out;
    }

    // Multi-stage deterministic fallback: keep opening stage, key milestones/climaxes, latest scene, and interruption.
    std::string out;
    auto appendSentence = [&](std::string part) {
        while (!part.empty() && part.back() == ' ') part.pop_back();
        if (part.empty()) return;
        if (part.back() != '.' && part.back() != '!') part.push_back('.');
        if (!out.empty()) out.push_back(' ');
        out += part;
    };

    const TimelineEntry* firstScene = nullptr;
    const TimelineEntry* lastScene  = nullptr;
    for (const auto& e : snap.timeline) {
        if (e.kind == TimelineEntryKind::Start || e.kind == TimelineEntryKind::Scene) {
            if (!firstScene) firstScene = &e;
            lastScene = &e;
        }
    }

    if (firstScene) {
        appendSentence(firstScene->text);
    }
    for (const auto& e : snap.timeline) {
        if (e.kind == TimelineEntryKind::Continuation ||
            e.kind == TimelineEntryKind::IntentChanged ||
            e.kind == TimelineEntryKind::Escalated ||
            e.kind == TimelineEntryKind::Pullout ||
            e.kind == TimelineEntryKind::Milestone ||
            e.kind == TimelineEntryKind::Climax) {
            appendSentence(e.text);
        }
    }
    if (lastScene && lastScene != firstScene) {
        appendSentence(lastScene->text);
    }
    if (snap.interrupted) {
        appendSentence(snap.interruptReason == "arrest"
            ? "The encounter was abruptly cut short by crime and guard intervention"
            : "The encounter was abruptly interrupted mid-act by sudden combat and danger");
    }
    return out;
}

class PurgeThenNarrateCallback : public RE::BSScript::IStackCallbackFunctor {
public:
    PurgeThenNarrateCallback(UI::SessionEpoch epoch, RE::FormID speakerFID, RE::FormID targetFID)
        : m_epoch(epoch), m_speakerFID(speakerFID), m_targetFID(targetFID) {}

    void operator()(RE::BSScript::Variable) override {
        UI::AddEpochTask(m_epoch, [speakerFID = m_speakerFID, targetFID = m_targetFID]() {
            auto* spk = speakerFID ? RE::TESForm::LookupByID<RE::Actor>(speakerFID) : nullptr;
            if (!spk) return;
            auto* tgt = targetFID ? RE::TESForm::LookupByID<RE::Actor>(targetFID) : nullptr;
            auto* vm  = RE::BSScript::Internal::VirtualMachine::GetSingleton();
            if (!vm) return;
            RE::BSTSmartPointer<RE::BSScript::IStackCallbackFunctor> nullCallback;
            auto emptyContent = RE::BSFixedString("");
            bool ok = vm->DispatchStaticCall(
                "SkyrimNetApi",
                "DirectNarration",
                RE::MakeFunctionArguments(std::move(emptyContent), std::move(spk), std::move(tgt)),
                nullCallback);
            SKSE::log::info("DispatchTransientReaction: post-purge DirectNarration('', speaker=0x{:08X}, target=0x{:08X}) -> ok={}",
                            speakerFID, targetFID, ok);
        });
    }

    void SetObject(const RE::BSTSmartPointer<RE::BSScript::Object>&) override {}

private:
    UI::SessionEpoch m_epoch;
    RE::FormID       m_speakerFID;
    RE::FormID       m_targetFID;
};

}  // namespace

void DispatchTransientReaction(
    int threadID,
    RE::Actor* speaker,
    RE::Actor* target,
    const std::string& cueType,
    const std::string& cueText,
    bool interrupt,
    const std::string& shortLivedKey,
    const std::string& shortLivedDesc,
    int shortLivedTtlMs) {
    if (!speaker || cueText.empty()) return;

    RE::Actor* resolvedTarget = target ? target : ResolveDefaultReactionTarget(threadID, speaker);
    RE::FormID speakerFID     = speaker->GetFormID();
    RE::FormID targetFID      = resolvedTarget ? resolvedTarget->GetFormID() : 0;

    ThreadDataStore::GetSingleton().SetActiveCueForActor(
        speakerFID,
        targetFID,
        threadID,
        cueType,
        cueText,
        std::chrono::seconds(15));

    SKSE::log::info("DispatchTransientReaction: thread={} type='{}' speaker='{}' (0x{:08X}) target=0x{:08X} interrupt={} cue='{}'",
                    threadID,
                    cueType,
                    ThreadDataStore::GetActorDisplayName(speaker, "Speaker"),
                    speakerFID,
                    targetFID,
                    interrupt,
                    cueText);

    const UI::SessionEpoch epoch = UI::GetSessionEpoch();
    auto dispatchToSkyrimNet = [epoch, speakerFID, targetFID, interrupt, shortLivedKey, shortLivedDesc, shortLivedTtlMs]() {
        auto* spk = speakerFID ? RE::TESForm::LookupByID<RE::Actor>(speakerFID) : nullptr;
        if (!spk) return;
        auto* tgt = targetFID ? RE::TESForm::LookupByID<RE::Actor>(targetFID) : nullptr;
        auto* vm  = RE::BSScript::Internal::VirtualMachine::GetSingleton();
        if (!vm) {
            SKSE::log::warn("DispatchTransientReaction: VirtualMachine unavailable");
            return;
        }

        if (!shortLivedKey.empty() && !shortLivedDesc.empty() && shortLivedTtlMs > 0) {
            RE::BSTSmartPointer<RE::BSScript::IStackCallbackFunctor> nullCb;
            auto evId     = RE::BSFixedString(shortLivedKey);
            auto evType   = RE::BSFixedString("tton_short_lived");
            auto desc     = RE::BSFixedString(shortLivedDesc);
            auto data     = RE::BSFixedString("");
            std::int32_t ttl = shortLivedTtlMs;
            auto spkShort = spk;
            auto tgtShort = tgt;
            vm->DispatchStaticCall(
                "SkyrimNetApi",
                "RegisterShortLivedEvent",
                RE::MakeFunctionArguments(
                    std::move(evId), std::move(evType), std::move(desc), std::move(data),
                    std::move(ttl), std::move(spkShort), std::move(tgtShort)),
                nullCb);
        }

        if (interrupt) {
            RE::BSTSmartPointer<RE::BSScript::IStackCallbackFunctor> purgeCb =
                RE::make_smart<PurgeThenNarrateCallback>(epoch, speakerFID, targetFID);
            bool deferToFinished = false;
            bool ok = vm->DispatchStaticCall(
                "SkyrimNetApi",
                "PurgeDialogue",
                RE::MakeFunctionArguments(std::move(deferToFinished)),
                purgeCb);
            if (!ok) {
                RE::BSTSmartPointer<RE::BSScript::IStackCallbackFunctor> nullCb;
                auto emptyContent = RE::BSFixedString("");
                vm->DispatchStaticCall(
                    "SkyrimNetApi",
                    "DirectNarration",
                    RE::MakeFunctionArguments(std::move(emptyContent), std::move(spk), std::move(tgt)),
                    nullCb);
            }
            return;
        }

        RE::BSTSmartPointer<RE::BSScript::IStackCallbackFunctor> nullCb;
        auto emptyContent = RE::BSFixedString("");
        bool ok = vm->DispatchStaticCall(
            "SkyrimNetApi",
            "DirectNarration",
            RE::MakeFunctionArguments(std::move(emptyContent), std::move(spk), std::move(tgt)),
            nullCb);
        SKSE::log::info("DispatchTransientReaction: dispatched DirectNarration('', speaker=0x{:08X}, target=0x{:08X}) -> ok={}",
                        speakerFID, targetFID, ok);
    };

    if (UI::IsInGameTaskScope()) {
        dispatchToSkyrimNet();
    } else {
        UI::AddEpochTask(epoch, std::move(dispatchToSkyrimNet));
    }
}

void TriggerSceneTransitionReaction(
    int threadID,
    const SceneTransitionRecord& transition,
    const std::string& cueType) {
    auto& store = ThreadDataStore::GetSingleton();
    if (!store.IsActive(threadID)) return;

    // Ensure at least one non-player participant exists before queuing LLM calls.
    if (!SelectSpeakerActor(threadID, Config::GetSingleton().CommentGenderPriority())) {
        SKSE::log::debug("TriggerSceneTransitionReaction: thread {} has no non-player speaker, skipping", threadID);
        return;
    }

    const std::string currSceneID = store.GetLastSceneID(threadID);
    const StructuralSceneDiff structDiff = BuildStructuralSceneDiff(
        static_cast<uint32_t>(threadID), transition.prevSceneID, currSceneID);

    std::string fallbackCue;
    if (!transition.consumedContextNote.empty() && !structDiff.fallbackCue.empty()) {
        fallbackCue = transition.consumedContextNote + " " + structDiff.fallbackCue;
    } else if (!structDiff.fallbackCue.empty()) {
        fallbackCue = structDiff.fallbackCue;
    } else {
        fallbackCue = transition.currDescription;
    }

    struct TransitionJoinState {
        std::atomic<int> remaining{2};
        std::mutex       mtx;
        std::string      diffText;
        RE::FormID       speakerFormID = 0;
        int              threadID      = -1;
        uint64_t         generation    = 0;
        UI::SessionEpoch epoch         = 0;
        std::string      cueType;
        std::string      fallbackCue;
    };

    auto joinState         = std::make_shared<TransitionJoinState>();
    joinState->threadID    = threadID;
    joinState->generation  = transition.generation;
    joinState->epoch       = UI::GetSessionEpoch();
    joinState->cueType     = cueType;
    joinState->fallbackCue = std::move(fallbackCue);

    auto finishBranch = [](const std::shared_ptr<TransitionJoinState>& st) {
        if (st->remaining.fetch_sub(1, std::memory_order_acq_rel) != 1) return;

        UI::AddEpochTask(st->epoch, [st]() {
            auto& reg = ThreadDataStore::GetSingleton();
            if (!reg.IsActive(st->threadID)) {
                SKSE::log::debug("TriggerSceneTransitionReaction: thread {} no longer active, dropping cue", st->threadID);
                return;
            }
            if (reg.GetTransitionGeneration(st->threadID) != st->generation) {
                SKSE::log::info("TriggerSceneTransitionReaction: thread {} transition gen {} superseded by {}, dropping stale cue",
                                st->threadID, st->generation, reg.GetTransitionGeneration(st->threadID));
                return;
            }
            if (Config::GetSingleton().IsMuted()) return;

            RE::Actor* speaker = st->speakerFormID ? RE::TESForm::LookupByID<RE::Actor>(st->speakerFormID) : nullptr;
            if (!speaker) {
                speaker = SelectSpeakerActor(st->threadID, Config::GetSingleton().CommentGenderPriority());
            }
            if (!speaker) return;

            std::string finalCue;
            {
                std::lock_guard<std::mutex> lock(st->mtx);
                finalCue = !st->diffText.empty() ? st->diffText : st->fallbackCue;
            }
            if (finalCue.empty()) return;

            DispatchTransientReaction(st->threadID, speaker, nullptr, st->cueType, finalCue, /*interrupt=*/false);
        });
    };

    // Branch 1: LLM plain-text physical transition diff.
    const bool canRunMetaDiff = PublicSendCustomPromptToLLM != nullptr &&
                                !transition.currDescription.empty() &&
                                (!transition.prevDescription.empty() || !transition.consumedContextNote.empty());
    if (canRunMetaDiff) {
        const auto actorNamesVec = store.GetActorNames(threadID);
        nlohmann::json ctx;
        ctx["actorNames"]          = FormatActorList(actorNamesVec);
        ctx["participantCount"]    = static_cast<int>(actorNamesVec.size());
        ctx["mainActorNames"]      = store.GetFormattedMainActorNames(threadID);
        ctx["secondaryActorNames"] = store.GetFormattedSecondaryActorNames(threadID);
        ctx["intent"]              = IntentToString(store.GetIntent(threadID));
        ctx["threadType"]          = ThreadTypeToString(store.GetThreadType(threadID));
        ctx["previousDescription"] = transition.prevDescription;
        ctx["currentDescription"]  = transition.currDescription;
        ctx["contextNote"]         = transition.consumedContextNote;
        ctx["structuralHints"]     = structDiff.hintSummary;
        ctx["isContinuation"]      = (cueType == "continue_join");

        std::string ctxStr     = ctx.dump();
        std::string promptName = "ostimnet_evaluations/ostimnet_scene_delta";
        std::string variant    = Config::GetSingleton().FastLlmVariant();

        bool queued = PublicSendCustomPromptToLLM(
            promptName.c_str(),
            variant.c_str(),
            ctxStr.c_str(),
            [joinState, finishBranch](const char* response, int success) {
                if (success && response && response[0] != '\0') {
                    std::string cleaned = SanitizePlainTextLLMOutput(response, 650);
                    if (!cleaned.empty()) {
                        std::lock_guard<std::mutex> lock(joinState->mtx);
                        joinState->diffText = std::move(cleaned);
                    }
                } else {
                    SKSE::log::warn("TriggerSceneTransitionReaction: scene_delta prompt failed on thread {}, falling back to structural diff",
                                    joinState->threadID);
                }
                finishBranch(joinState);
            });
        if (!queued) {
            SKSE::log::warn("TriggerSceneTransitionReaction: PublicSendCustomPromptToLLM returned false on thread {}, using structural diff",
                            threadID);
            finishBranch(joinState);
        }
    } else {
        finishBranch(joinState);
    }

    // Branch 2: Parallel Jev speaker selection (0 LLM calls when <= 1 NPC).
    SkyrimNetDecisions::SelectTransitionSpeaker(
        threadID,
        transition.prevDescription,
        transition.currDescription,
        transition.consumedContextNote,
        [joinState, finishBranch](RE::FormID fid) {
            {
                std::lock_guard<std::mutex> lock(joinState->mtx);
                joinState->speakerFormID = fid;
            }
            finishBranch(joinState);
        });
}

void TriggerPaceChangeReaction(
    int threadID,
    const std::string& direction,
    const std::string& paceTier) {
    auto& store = ThreadDataStore::GetSingleton();
    if (!store.IsActive(threadID)) return;
    if (!SelectSpeakerActor(threadID, Config::GetSingleton().CommentGenderPriority())) return;

    std::string cue = "The pace just " + direction;
    if (!paceTier.empty()) {
        cue += " into a " + paceTier + " rhythm.";
    } else {
        cue += ".";
    }

    const uint64_t expectedGen     = store.GetTransitionGeneration(threadID);
    const UI::SessionEpoch epoch   = UI::GetSessionEpoch();
    const std::string currBaseDesc = store.GetLastSceneDescription(threadID);

    SkyrimNetDecisions::SelectTransitionSpeaker(
        threadID,
        currBaseDesc,
        currBaseDesc,
        cue,
        [threadID, expectedGen, epoch, cue](RE::FormID fid) {
            UI::AddEpochTask(epoch, [threadID, expectedGen, fid, cue]() {
                auto& reg = ThreadDataStore::GetSingleton();
                if (!reg.IsActive(threadID) || reg.GetTransitionGeneration(threadID) != expectedGen) return;
                if (Config::GetSingleton().IsMuted()) return;

                RE::Actor* speaker = fid ? RE::TESForm::LookupByID<RE::Actor>(fid) : nullptr;
                if (!speaker) {
                    speaker = SelectSpeakerActor(threadID, Config::GetSingleton().CommentGenderPriority());
                }
                if (!speaker) return;

                DispatchTransientReaction(threadID, speaker, nullptr, "pace_change", cue, /*interrupt=*/false);
            });
        });
}

void CaptureThreadPhysicalTraits(int threadID) {
    if (!Config::GetSingleton().EnableBodyPartSizeCues()) return;

    auto& store = ThreadDataStore::GetSingleton();
    if (!store.GetSexual(threadID).value_or(false)) return;

    using GetActorJsonFn = size_t (*)(RE::Actor*, char*, size_t);
    static GetActorJsonFn s_getGenitals  = nullptr;
    static GetActorJsonFn s_getBodyParts = nullptr;
    static bool           s_resolved     = false;

    if (!s_resolved) {
        s_resolved = true;
        if (HMODULE hMod = GetModuleHandleW(L"BodyLanguage.dll")) {
            s_getGenitals = reinterpret_cast<GetActorJsonFn>(
                GetProcAddress(hMod, "BodyLanguage_GetActorGenitalsJson"));
            s_getBodyParts = reinterpret_cast<GetActorJsonFn>(
                GetProcAddress(hMod, "BodyLanguage_GetActorBodyPartsJson"));
            SKSE::log::info("CaptureThreadPhysicalTraits: BodyLanguage.dll exports genitals={} bodyParts={}",
                            s_getGenitals != nullptr, s_getBodyParts != nullptr);
        } else {
            SKSE::log::debug("CaptureThreadPhysicalTraits: BodyLanguage.dll not loaded");
        }
    }

    if (!s_getGenitals && !s_getBodyParts) return;

    const auto actorPtrs  = store.GetActorPtrs(threadID);
    const auto actorNames = store.GetActorNames(threadID);
    char buf[512];

    for (size_t i = 0; i < actorPtrs.size(); ++i) {
        RE::Actor* actor = actorPtrs[i];
        if (!actor || actor->IsDeleted()) continue;

        const uint32_t fid = static_cast<uint32_t>(actor->GetFormID());
        const std::string name = (i < actorNames.size() && !actorNames[i].empty())
            ? actorNames[i]
            : ThreadDataStore::GetActorDisplayName(actor, "");

        bool needGenitals  = false;
        bool needBodyParts = false;
        store.GetPhysicalTraitCaptureNeeds(threadID, fid, needGenitals, needBodyParts);

        if (needGenitals && s_getGenitals) {
            const size_t n = s_getGenitals(actor, buf, sizeof(buf));
            if (n > 0 && n < sizeof(buf)) {
                auto j = nlohmann::json::parse(buf, buf + n, nullptr, /*allow_exceptions=*/false);
                if (!j.is_discarded() && j.is_object() && j.value("hasGenitals", false)) {
                    const std::string sz = j.value("size", "");
                    if (!sz.empty()) {
                        store.StoreCapturedGenitalSize(threadID, fid, name, sz);
                        SKSE::log::debug("CaptureThreadPhysicalTraits: thread {} captured genital size '{}' for '{}'",
                                         threadID, sz, name);
                    }
                }
            }
        }

        if (needBodyParts && s_getBodyParts) {
            const size_t n = s_getBodyParts(actor, buf, sizeof(buf));
            if (n > 0 && n < sizeof(buf)) {
                auto j = nlohmann::json::parse(buf, buf + n, nullptr, /*allow_exceptions=*/false);
                if (!j.is_discarded() && j.is_object() && j.value("valid", false)) {
                    const std::string breasts = j.value("breasts", "");
                    const std::string butt    = j.value("butt", "");
                    store.StoreCapturedBodyParts(threadID, fid, name, breasts, butt);
                    SKSE::log::debug("CaptureThreadPhysicalTraits: thread {} captured body parts (breasts='{}', butt='{}') for '{}'",
                                     threadID, breasts, butt, name);
                }
            }
        }
    }
}

void SummarizeEncounterAndFireStop(EncounterStopSnapshot snapshot) {
    const UI::SessionEpoch expectedEpoch = UI::GetSessionEpoch();
    const std::string fallbackSummary    = BuildDeterministicEncounterSummary(snapshot);

    auto fireStopOnMain = [expectedEpoch](const EncounterStopSnapshot& snap, const std::string& summary) {
        auto dispatchNow = [snap, summary]() {
            RE::Actor* speaker = snap.speakerFormID ? RE::TESForm::LookupByID<RE::Actor>(snap.speakerFormID) : nullptr;
            std::string json   = EventPayloadBuilder::BuildStopFromSnapshot(snap, summary);
            SKSE::log::info("SummarizeEncounterAndFireStop: firing ostimnet_stop for thread {} (summary='{}')",
                            snap.threadID, summary);
            FireModEvent("ostimnet_stop", json.c_str(), static_cast<float>(snap.threadID), speaker);
        };
        if (UI::IsInGameTaskScope()) {
            dispatchNow();
        } else {
            UI::AddEpochTask(expectedEpoch, std::move(dispatchNow));
        }
    };

    const bool needsMetaRecap = (snapshot.threadType == ThreadType::Sexual || snapshot.threadType == ThreadType::Dance) &&
                                (snapshot.timeline.size() > 1 || (snapshot.interrupted && !snapshot.timeline.empty())) &&
                                PublicSendCustomPromptToLLM != nullptr;

    if (!needsMetaRecap) {
        fireStopOnMain(snapshot, fallbackSummary);
        return;
    }

    nlohmann::json timelineArr = nlohmann::json::array();
    for (size_t i = 0; i < snapshot.timeline.size(); ++i) {
        const auto& e = snapshot.timeline[i];
        std::string line = std::to_string(i + 1) + ". [" + TimelineEntryKindToLabel(e.kind) + "] " + e.text;
        if (!e.paceAnnotation.empty()) {
            line += " (" + e.paceAnnotation + ")";
        }
        timelineArr.push_back(std::move(line));
    }

    nlohmann::json ctx;
    ctx["actorNames"]          = snapshot.actorNames;
    ctx["participantCount"]    = static_cast<int>(snapshot.actorFormIDs.size());
    ctx["mainActorNames"]        = snapshot.mainActorNames;
    ctx["secondaryActorNames"]   = snapshot.secondaryActorNames;
    ctx["neutralActorNames"]     = snapshot.neutralActorNames;
    ctx["intent"]                = IntentToString(snapshot.intent);
    ctx["threadType"]          = ThreadTypeToString(snapshot.threadType);
    ctx["interrupted"]           = snapshot.interrupted;
    ctx["interruptReason"]       = snapshot.interruptReason;
    ctx["notablePhysicalTraits"] = snapshot.notablePhysicalTraits;
    ctx["timelineEntries"]       = std::move(timelineArr);

    std::string ctxStr     = ctx.dump();
    std::string promptName = "ostimnet_evaluations/ostimnet_summarize_encounter";
    std::string variant    = Config::GetSingleton().FastLlmVariant();

    SKSE::log::info("SummarizeEncounterAndFireStop: queuing encounter recap for thread {} ({} timeline entries, variant='{}')",
                    snapshot.threadID, snapshot.timeline.size(), variant);

    bool queued = PublicSendCustomPromptToLLM(
        promptName.c_str(),
        variant.c_str(),
        ctxStr.c_str(),
        [snapshot, fallbackSummary, fireStopOnMain](const char* response, int success) {
            std::string summary = fallbackSummary;
            if (success && response && response[0] != '\0') {
                std::string cleaned = SanitizePlainTextLLMOutput(response, 1100);
                if (!cleaned.empty()) {
                    summary = std::move(cleaned);
                }
            } else {
                SKSE::log::warn("SummarizeEncounterAndFireStop: encounter recap failed for thread {}, using C++ fallback",
                                snapshot.threadID);
            }
            fireStopOnMain(snapshot, summary);
        });

    if (!queued) {
        SKSE::log::warn("SummarizeEncounterAndFireStop: PublicSendCustomPromptToLLM returned false for thread {}, using C++ fallback",
                        snapshot.threadID);
        fireStopOnMain(snapshot, fallbackSummary);
    }
}

bool CanActorsVampireBite(
    const std::vector<RE::Actor*>& actors,
    int threadID,
    RE::Actor* requiredBiter,
    RE::Actor* requiredTarget) {
    const uint32_t biterFID  = requiredBiter ? requiredBiter->GetFormID() : 0;
    const uint32_t targetFID = requiredTarget ? requiredTarget->GetFormID() : 0;
    if (threadID >= 0) {
        return CanThreadVampireBite(threadID, biterFID, targetFID);
    }
    std::vector<RE::Actor*> valid;
    valid.reserve(actors.size());
    for (RE::Actor* a : actors) {
        if (a) valid.push_back(a);
    }
    if (valid.size() != 2) return false;
    if (!HasInstalledVampireBiteScenes(/*allowSexual=*/false, /*allowNonSexual=*/true)) {
        return false;
    }
    if (requiredBiter) {
        RE::Actor* partner = nullptr;
        if (valid[0]->GetFormID() == biterFID) partner = valid[1];
        else if (valid[1]->GetFormID() == biterFID) partner = valid[0];
        else return false;
        if (requiredTarget && partner->GetFormID() != targetFID) return false;
        return CanPairVampireBiteDirection(requiredBiter, partner);
    }
    if (requiredTarget) {
        RE::Actor* partner = nullptr;
        if (valid[0]->GetFormID() == targetFID) partner = valid[1];
        else if (valid[1]->GetFormID() == targetFID) partner = valid[0];
        else return false;
        return CanPairVampireBiteDirection(partner, requiredTarget);
    }
    return CanPairVampireBitePreStart(valid[0], valid[1]);
}

}  // namespace OStimNet::SkyrimNetIntegration

