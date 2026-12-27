#include "PCH.h"

#include "ConfirmationModal.h"
#include "Config.h"
#include "EventPayloadBuilder.h"
#include "ModEventDispatch.h"
#include "SceneDescriptionUtils.h"
#include "ThreadRegistry.h"
#include "ui/ModalManager.h"
#include "ui/ModalTypes.h"
#include "ui/SessionEpoch.h"
#include "ui/UIManager.h"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <cctype>
#include <format>
#include <sstream>
#include <utility>

namespace OStimNet {

    namespace {

        bool IsPlayer(RE::Actor* actor) {
            if (!actor) return false;
            auto* player = RE::PlayerCharacter::GetSingleton();
            return player && actor->GetFormID() == player->GetFormID();
        }

        std::string ToLowerCopy(std::string_view sv) {
            std::string out(sv);
            std::transform(out.begin(), out.end(), out.begin(), [](unsigned char c) {
                return static_cast<char>(std::tolower(c));
            });
            return out;
        }

        std::string BuildCooldownKey(const char* actionType, RE::FormID formID) {
            std::string lower = ToLowerCopy(actionType ? actionType : "");
            // Treat pre-, post-eval, and after-scan variants as the same cooldown bucket.
            if (lower == "startnewsexpreeval" || lower == "startnewsexposteval" || lower == "startnewsexafterscan") {
                lower = "startnewsex";
            }
            std::ostringstream oss;
            oss << lower << ":" << std::hex << formID;
            return oss.str();
        }

        struct ActionDisplayInfo {
            std::string title;
            UI::ModalTone tone{ UI::ModalTone::Default };
            std::string message;
            std::string detailsText;
        };

        void AppendDetailLine(std::string& details, std::string_view label, std::string_view value) {
            if (value.empty()) return;
            if (!details.empty()) {
                details.push_back('\n');
            }
            details.append(label);
            details.append(": ");
            details.append(value);
        }

        std::string NormalizePapyrusJsonLiterals(const char* rawJson) {
            if (!rawJson || rawJson[0] == '\0') return {};
            std::string normalized(rawJson);
            bool inQuotes = false;
            for (std::size_t i = 0; i < normalized.size(); ++i) {
                if (normalized[i] == '"' && (i == 0 || normalized[i - 1] != '\\')) {
                    inQuotes = !inQuotes;
                } else if (!inQuotes) {
                    normalized[i] = static_cast<char>(std::tolower(static_cast<unsigned char>(normalized[i])));
                }
            }
            return normalized;
        }

        std::string CollapseInlineWhitespace(std::string_view sv) {
            std::string out;
            out.reserve(sv.size());
            bool prevSpace = true;
            for (unsigned char c : sv) {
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
            if (!out.empty() && out.back() == ' ') {
                out.pop_back();
            }
            return out;
        }

        std::string TitleCaseWords(std::string_view sv) {
            std::string out;
            out.reserve(sv.size());
            bool capNext = true;
            for (unsigned char c : sv) {
                if (c == '_' || c == '-') {
                    if (!out.empty() && out.back() != ' ') {
                        out.push_back(' ');
                    }
                    capNext = true;
                } else if (c == ' ') {
                    if (!out.empty() && out.back() != ' ') {
                        out.push_back(' ');
                    }
                    capNext = true;
                } else {
                    out.push_back(static_cast<char>(capNext ? std::toupper(c) : c));
                    capNext = false;
                }
            }
            return out;
        }

        std::string ResolvePositionDisplayName(const std::string& sceneId) {
            if (sceneId.empty()) return "";
            std::string canonical = ExtractPositionFromSceneTags(sceneId.c_str());
            if (canonical.empty()) return "";

            static const std::unordered_map<std::string, std::string> kPrettyPositionNames = {
                { "prone",          "Prone Bone"      },
                { "reversecowgirl", "Reverse Cowgirl" },
                { "matingpress",    "Mating Press"    },
                { "piledriver",     "Pile Driver"     },
                { "reverselotus",   "Reverse Lotus"   },
                { "sixtynine",      "Sixty-Nine"      },
                { "spitroast",      "Spit Roast"      },
                { "doggystyle",     "Doggy Style"     },
                { "facesitting",    "Facesitting"     },
            };

            std::string baseName;
            if (auto pit = kPrettyPositionNames.find(canonical); pit != kPrettyPositionNames.end()) {
                baseName = pit->second;
            } else {
                baseName = TitleCaseWords(canonical);
            }

            // ONavGetPositionDisplayNames() returns parenthetical glosses (e.g. "(missionary, receiver's hips raised)")
            // for non-self-explanatory positions, or "" when the base name needs no gloss.
            const auto& displayMap = OStimNavigatorAPI::GetPositionDisplayNameMap();
            if (auto it = displayMap.find(canonical); it != displayMap.end() && !it->second.empty()) {
                if (it->second.front() == '(') {
                    return baseName + " " + it->second;
                }
                if (ToLowerCopy(it->second) != canonical) {
                    return TitleCaseWords(it->second);
                }
            }
            return baseName;
        }

        std::string PrettifyDanceStyle(std::string_view rawStyle) {
            const std::string lower = CollapseInlineWhitespace(ToLowerCopy(rawStyle));
            if (lower.empty()) return "";
            static const std::unordered_map<std::string, std::string> kPrettyDanceStyles = {
                { "slowdance",      "Slow Dance"     },
                { "slow dance",     "Slow Dance"     },
                { "bellydance",     "Belly Dance"    },
                { "belly dance",    "Belly Dance"    },
                { "lapdance",       "Lap Dance"      },
                { "lap dance",      "Lap Dance"      },
                { "pole",           "Pole Dance"     },
                { "poledance",      "Pole Dance"     },
                { "pole dance",     "Pole Dance"     },
                { "slowfox",        "Foxtrot"        },
                { "slowwaltz",      "Waltz"          },
                { "vienese",        "Viennese Waltz" },
                { "viennese",       "Viennese Waltz" },
                { "viennesewaltz",  "Viennese Waltz" },
                { "viennese waltz", "Viennese Waltz" },
            };
            if (auto it = kPrettyDanceStyles.find(lower); it != kPrettyDanceStyles.end()) {
                return it->second;
            }
            return TitleCaseWords(lower);
        }

        std::string ResolveDanceStyleFromSceneTags(const std::string& sceneId) {
            if (!ONavGetSceneTags || sceneId.empty()) return "";
            const char* raw = ONavGetSceneTags(sceneId.c_str());
            if (!raw || raw[0] == '\0' || (raw[0] == '[' && raw[1] == ']')) return "";
            static const std::unordered_set<std::string> kKnownDanceTags = {
                "waltz", "foxtrot", "tango", "salsa", "bachata", "ballet",
                "slowdance", "swing", "flamenco", "tavern", "folk", "bellydance",
                "lapdance", "pole", "poledance", "strip", "twerk", "twerking",
                "grinding", "shuffle", "slowfox", "slowwaltz", "viennese", "viennesewaltz"
            };
            auto arr = nlohmann::json::parse(raw, nullptr, /*allow_exceptions=*/false);
            if (arr.is_discarded() || !arr.is_array()) return "";
            for (const auto& item : arr) {
                if (!item.is_string()) continue;
                const std::string lower = ToLowerCopy(item.get_ref<const std::string&>());
                if (kKnownDanceTags.count(lower) > 0) {
                    return PrettifyDanceStyle(lower);
                }
            }
            return "";
        }

        std::string_view RoleLeadLabelForIntent(Intent intent) {
            switch (intent) {
                case Intent::Dom:           return "Dominant Actor";
                case Intent::Aggressive:    return "Aggressor";
                case Intent::Transactional: return "Service Receiver";
                case Intent::Platonic:
                case Intent::Romantic:
                case Intent::Lustful:       return "Initiator";
                default:                    return "Leading Actor";
            }
        }

        ActionDisplayInfo BuildActionDisplay(
            const std::string& actionType,
            const std::string& mainActorList,
            const std::string& secondaryActorList,
            Intent intent,
            const std::string& activityStr,
            const std::string& positionsStr,
            const std::string& furnitureStr,
            const std::string& excludedNamesStr,
            const std::string& intentStr,
            const std::string& threadTypeStr,
            const std::string& danceTypeStr,
            const std::string& proposedSceneDesc,
            const std::string& leadActorName,
            const std::string& targetActorName = "") {
            ActionDisplayInfo info;
            const bool hasFurniture = !furnitureStr.empty() && furnitureStr != "floor" && furnitureStr != "none";
            const bool isDance = (threadTypeStr == "dance");
            const bool isCare  = (threadTypeStr == "care");

            if (actionType == "startnewsexposteval") {
                info.title = "Participants Adjusted";
                info.tone = UI::ModalTone::Warning;
                info.message = "After evaluation, the participant list has been adjusted.\n";
                if (secondaryActorList.empty()) {
                    info.message += mainActorList + " will proceed alone.";
                } else {
                    info.message += mainActorList + " will proceed with " + secondaryActorList + ".";
                }
                info.message += "\nDo you want to go ahead?";

                AppendDetailLine(info.detailsText, "Excluded", excludedNamesStr);
                AppendDetailLine(info.detailsText, "Activity", activityStr);
                AppendDetailLine(info.detailsText, "Position", positionsStr);
                if (hasFurniture) AppendDetailLine(info.detailsText, "Furniture", furnitureStr);
                AppendDetailLine(info.detailsText, "Intent", intentStr);
                return info;
            }

            if (actionType == "startnewsexpreeval" || actionType == "startnewsexafterscan") {
                info.title = "Confirm Intimate Encounter";
                info.tone = (intent == Intent::Aggressive) ? UI::ModalTone::Danger : UI::ModalTone::Default;
                if (secondaryActorList.empty()) {
                    info.message = mainActorList + " wants to start a solo sexual encounter.";
                } else {
                    info.message = mainActorList + " wants to start a sexual encounter with " + secondaryActorList + ".";
                }
                if (hasFurniture) AppendDetailLine(info.detailsText, "Furniture", furnitureStr);
                AppendDetailLine(info.detailsText, "Intent", intentStr);
                return info;
            }

            if (actionType == "startcarescene") {
                info.title = "Confirm Affectionate Scene";
                info.tone = UI::ModalTone::Success;
                info.message = mainActorList + " wants to start an affectionate scene";
                if (!secondaryActorList.empty()) {
                    info.message += " with " + secondaryActorList;
                }
                info.message += ".\nDo you accept this?";
                AppendDetailLine(info.detailsText, "Activity", activityStr);
                AppendDetailLine(info.detailsText, "Intent", intentStr);
                return info;
            }

            if (actionType == "startdance") {
                info.title = "Confirm Dance";
                info.tone = UI::ModalTone::Success;
                if (secondaryActorList.empty()) {
                    info.message = mainActorList + " wants to start dancing solo.";
                } else {
                    info.message = mainActorList + " wants to dance with " + secondaryActorList + ".";
                }
                info.message += "\nDo you accept this?";
                AppendDetailLine(info.detailsText, "Dance Style", danceTypeStr);
                AppendDetailLine(info.detailsText, "Intent", intentStr);
                return info;
            }

            if (actionType == "changedance") {
                info.title = "Change Dance Move";
                info.tone = UI::ModalTone::Default;
                info.message = mainActorList + " wants to switch to a different dance move";
                if (!secondaryActorList.empty()) {
                    info.message += " with " + secondaryActorList;
                }
                info.message += ".";
                AppendDetailLine(info.detailsText, "Dance Style", danceTypeStr);
                AppendDetailLine(info.detailsText, "Proposed Dance", proposedSceneDesc);
                return info;
            }

            if (actionType == "startvampirebite") {
                info.title = "Confirm Vampire Bite";
                info.tone = (intent == Intent::Aggressive)
                    ? UI::ModalTone::Danger
                    : ((intent == Intent::Dom) ? UI::ModalTone::Warning : UI::ModalTone::Default);
                info.message = mainActorList + " wants to start a vampire bite scene";
                if (!secondaryActorList.empty()) {
                    info.message += " with " + secondaryActorList;
                }
                info.message += ".\nDo you accept this?";
                AppendDetailLine(info.detailsText, "Biter", leadActorName);
                AppendDetailLine(info.detailsText, "Target", targetActorName);
                AppendDetailLine(info.detailsText, "Intent", intentStr);
                return info;
            }

            if (actionType == "changetovampirebite") {
                info.title = "Change to Vampire Bite";
                info.tone = (intent == Intent::Aggressive)
                    ? UI::ModalTone::Danger
                    : ((intent == Intent::Dom) ? UI::ModalTone::Warning : UI::ModalTone::Default);
                info.message = mainActorList + " wants to switch to a vampire bite";
                if (!secondaryActorList.empty()) {
                    info.message += " with " + secondaryActorList;
                }
                info.message += ".";
                AppendDetailLine(info.detailsText, "Biter", leadActorName);
                AppendDetailLine(info.detailsText, "Target", targetActorName);
                AppendDetailLine(info.detailsText, "Position", positionsStr);
                AppendDetailLine(info.detailsText, "Proposed Scene", proposedSceneDesc);
                return info;
            }

            if (actionType == "escalatetosex") {
                info.title = "Escalate to Sexual Encounter";
                info.tone = (intent == Intent::Aggressive) ? UI::ModalTone::Danger : UI::ModalTone::Warning;
                const std::string fromLabel = isDance ? "dance" : (isCare ? "affectionate moment" : "scene");
                if (secondaryActorList.empty()) {
                    info.message = mainActorList + " wants to escalate the " + fromLabel + " into a solo sexual encounter.";
                } else {
                    info.message = mainActorList + " wants to escalate the " + fromLabel + " into a sexual encounter with " + secondaryActorList + ".";
                }
                info.message += "\nDo you want to escalate?";
                AppendDetailLine(info.detailsText, "Intent", intentStr);
                return info;
            }

            if (actionType == "joinongoingsex") {
                info.title = "Join Ongoing Scene";
                info.tone = (intent == Intent::Aggressive) ? UI::ModalTone::Danger : UI::ModalTone::Default;
                if (secondaryActorList.empty()) {
                    info.message = mainActorList + " wants to join the sexual encounter.";
                } else {
                    info.message = mainActorList + " wants to join " + secondaryActorList + "'s sexual encounter.";
                }
                info.message += "\nDo you want to let them in?";
                AppendDetailLine(info.detailsText, "New Intent", intentStr);
                return info;
            }

            if (actionType == "invitetoyoursex") {
                info.title = "Invite to Scene";
                info.tone = UI::ModalTone::Default;
                const std::string& invited = secondaryActorList.empty() ? "someone" : secondaryActorList;
                info.message = mainActorList + " wants to invite " + invited +
                               " to the ongoing sexual encounter.\nDo you want to accept them?";
                return info;
            }

            if (actionType == "changesexsceneposition") {
                info.title = "Change Scene Activity";
                info.tone = UI::ModalTone::Default;
                info.message = mainActorList + " wants to change the sexual activity";
                if (!secondaryActorList.empty()) {
                    info.message += " with " + secondaryActorList;
                }
                info.message += ".";
                AppendDetailLine(info.detailsText, "Activity", activityStr);
                AppendDetailLine(info.detailsText, "Position", positionsStr);
                AppendDetailLine(info.detailsText, "Proposed Scene", proposedSceneDesc);
                return info;
            }

            if (actionType == "changesexsceneintent") {
                info.title = "Change Scene Intent";
                info.tone = (intent == Intent::Aggressive) ? UI::ModalTone::Danger : UI::ModalTone::Warning;
                info.message = mainActorList + " wants to change the intent of the sexual encounter";
                if (!secondaryActorList.empty()) {
                    info.message += " with " + secondaryActorList;
                }
                info.message += ".\nDo you accept this change?";
                AppendDetailLine(info.detailsText, "Requested Intent", intentStr);
                if (!leadActorName.empty()) {
                    AppendDetailLine(info.detailsText, RoleLeadLabelForIntent(intent), leadActorName);
                }
                AppendDetailLine(info.detailsText, "Position", positionsStr);
                AppendDetailLine(info.detailsText, "Proposed Scene", proposedSceneDesc);
                return info;
            }

            if (actionType == "changesexscenepace") {
                info.title = "Change Scene Pace";
                info.tone = UI::ModalTone::Default;
                info.message = mainActorList + " wants to change the pace of the sexual encounter";
                if (!secondaryActorList.empty()) {
                    info.message += " with " + secondaryActorList;
                }
                info.message += ".";
                AppendDetailLine(info.detailsText, "Activity", activityStr);
                AppendDetailLine(info.detailsText, "Intent", intentStr);
                return info;
            }

            if (actionType == "stopsex") {
                info.title = isDance ? "End Dance" : (isCare ? "End Affectionate Scene" : "End Intimate Scene");
                info.tone = UI::ModalTone::Warning;
                const std::string noun = isDance ? "ongoing dance" : (isCare ? "affectionate scene" : "ongoing sexual encounter");
                info.message = mainActorList + " wants to end the " + noun;
                if (!secondaryActorList.empty()) {
                    info.message += " with " + secondaryActorList;
                }
                info.message += ".";
                return info;
            }

            info.title = "Confirm Scene Action";
            info.tone = UI::ModalTone::Default;
            info.message = mainActorList + " wants to start " + (!actionType.empty() ? actionType : "an activity");
            if (!secondaryActorList.empty()) {
                info.message += " with " + secondaryActorList;
            }
            info.message += ".";
            AppendDetailLine(info.detailsText, "Activity", activityStr);
            AppendDetailLine(info.detailsText, "Position", positionsStr);
            if (hasFurniture) AppendDetailLine(info.detailsText, "Furniture", furnitureStr);
            AppendDetailLine(info.detailsText, "Intent", intentStr);
            return info;
        }

        std::string BuildDeclineMsg(
            const std::string& actionType,
            const std::string& mainActorList,
            const std::string& secondaryActorList,
            const std::string& activity,
            const std::string& intentStr,
            const std::string& threadTypeStr,
            const std::string& proposedSceneDesc) {
            auto* playerActor = RE::PlayerCharacter::GetSingleton();
            std::string player = playerActor ? playerActor->GetDisplayFullName() : "the player";
            std::string withSecondary = secondaryActorList.empty() ? "" : (" with " + secondaryActorList);
            const bool isDance = (threadTypeStr == "dance");
            const bool isCare  = (threadTypeStr == "care");
            const bool playerIsMain = (!player.empty() && mainActorList == player);
            const std::string inlineProposed = CollapseInlineWhitespace(proposedSceneDesc);

            if (actionType == "stopsex") {
                const std::string noun = isDance ? "dance" : (isCare ? "affectionate scene" : "sexual activity");
                return mainActorList + " wanted to stop the " + noun + ", but " + player + " refused to end it.";
            }
            if (actionType == "changesexscenepace") {
                return mainActorList + " wanted to change the pace of the sexual activity" + withSecondary +
                       ", but " + player + " refused the change.";
            }
            if (actionType == "joinongoingsex") {
                std::string targetScene = secondaryActorList.empty() ? "the" : (secondaryActorList + "'s");
                return mainActorList + " wanted to join " + targetScene + " sexual scene, but " + player +
                       " refused to let them in.";
            }
            if (actionType == "invitetoyoursex") {
                return mainActorList + " wanted to invite more people to the scene, but " + player + " refused.";
            }
            if (actionType == "changesexsceneposition") {
                if (!inlineProposed.empty()) {
                    return mainActorList + " wanted to change the sexual activity" + withSecondary +
                           " (" + inlineProposed + "), but " + player + " refused.";
                }
                return mainActorList + " wanted to change the sexual activity" + withSecondary + ", but " + player +
                       " refused.";
            }
            if (actionType == "changesexsceneintent") {
                const std::string toIntent = intentStr.empty() ? "" : (" to " + intentStr);
                if (!inlineProposed.empty()) {
                    return mainActorList + " wanted to change the sexual intent" + toIntent + withSecondary +
                           " (" + inlineProposed + "), but " + player + " refused.";
                }
                return mainActorList + " wanted to change the sexual intent" + toIntent + withSecondary + ", but " +
                       player + " refused.";
            }
            if (actionType == "changedance") {
                if (!inlineProposed.empty()) {
                    return mainActorList + " wanted to switch to a different dance move" + withSecondary +
                           " (" + inlineProposed + "), but " + player + " refused.";
                }
                return mainActorList + " wanted to switch to a different dance move" + withSecondary + ", but " + player +
                       " refused.";
            }
            if (actionType == "changetovampirebite") {
                if (!inlineProposed.empty()) {
                    return mainActorList + " wanted to switch to a vampire bite" + withSecondary +
                           " (" + inlineProposed + "), but " + player + " refused.";
                }
                return mainActorList + " wanted to switch to a vampire bite" + withSecondary + ", but " + player +
                       " refused.";
            }
            if (actionType == "startvampirebite") {
                if (playerIsMain) {
                    return player + " decided not to go through with a vampire bite" + withSecondary + ".";
                }
                return mainActorList + " wanted to start a vampire bite" + withSecondary + ", but " + player +
                       " declined.";
            }
            if (actionType == "startcarescene") {
                const std::string actLabel = activity.empty() ? "an affectionate moment" : activity;
                if (playerIsMain) {
                    return player + " decided not to go through with " + actLabel + withSecondary + ".";
                }
                return mainActorList + " attempted " + actLabel + withSecondary + ", " + player +
                       " did not go through with it.";
            }
            if (actionType == "startdance") {
                if (playerIsMain) {
                    return player + " decided against dancing" + withSecondary + ".";
                }
                if (secondaryActorList.empty()) {
                    return mainActorList + " wanted to dance, but " + player + " declined.";
                }
                return mainActorList + " wanted to dance" + withSecondary + ", but " + player + " declined.";
            }
            if (actionType == "escalatetosex") {
                const std::string fromLabel = isDance ? "dance" : (isCare ? "affectionate moment" : "scene");
                return mainActorList + " tried to escalate the " + fromLabel + " into sex" + withSecondary + ", but " + player + " declined.";
            }
            if (playerIsMain) {
                return player + " decided against starting a sexual encounter" + withSecondary + ".";
            }
            if (secondaryActorList.empty()) {
                return mainActorList + " wanted to start a solo sexual encounter, but " + player + " declined.";
            }
            return mainActorList + " wanted to start a new sexual encounter with " + secondaryActorList +
                   ", but " + player + " declined the proposal.";
        }

    }  // namespace

    ConfirmationModal& ConfirmationModal::GetSingleton() {
        static ConfirmationModal instance;
        return instance;
    }

    bool ConfirmationModal::IsOnCooldown(const char* actionType, RE::Actor* originator) {
        if (IsPlayer(originator)) return false;
        const std::string key = BuildCooldownKey(actionType, originator ? originator->GetFormID() : 0);
        std::shared_lock lock(_cooldownMutex);
        const auto it = _cooldowns.find(key);
        const auto now = std::chrono::steady_clock::now();
        const bool onCooldown = (it != _cooldowns.end() && now < it->second);
        if (onCooldown) {
            const auto remaining = std::chrono::duration_cast<std::chrono::seconds>(it->second - now).count();
            SKSE::log::trace("ConfirmationModal::IsOnCooldown - key='{}' ON COOLDOWN ({}s remaining)", key, remaining);
        } else {
            SKSE::log::trace("ConfirmationModal::IsOnCooldown - key='{}' not on cooldown", key);
        }
        return onCooldown;
    }

    void ConfirmationModal::Reset() {
        std::unique_lock lock(_cooldownMutex);
        _cooldowns.clear();
        SKSE::log::info("ConfirmationModal: reset on game load");
    }

    std::int32_t ConfirmationModal::CheckAndSet(const char* actionType, const std::vector<RE::Actor*>& actors) {
        const int normalSec = Config::GetSingleton().ActionsCooldown();
        std::vector<std::string> keys;
        keys.reserve(actors.size());
        for (RE::Actor* actor : actors) {
            if (!IsPlayer(actor)) {
                keys.push_back(BuildCooldownKey(actionType, actor ? actor->GetFormID() : 0));
            }
        }
        if (keys.empty()) return 0;

        const auto now = std::chrono::steady_clock::now();
        const auto expiry = now + std::chrono::seconds(normalSec);
        std::unique_lock lock(_cooldownMutex);
        for (const auto& key : keys) {
            const auto it = _cooldowns.find(key);
            if (it != _cooldowns.end() && now < it->second) {
                const auto remaining = std::chrono::duration_cast<std::chrono::seconds>(it->second - now).count();
                SKSE::log::info("ConfirmationModal::CheckAndSet - key='{}' blocked by cooldown ({}s remaining)",
                                key,
                                remaining);
                return 1;
            }
        }
        for (const auto& key : keys) {
            _cooldowns[key] = expiry;
            SKSE::log::info("ConfirmationModal::CheckAndSet - key='{}' cooldown set ({}s)", key, normalSec);
        }
        return 0;
    }

    void ConfirmationModal::SetCooldown(const std::string& key, int seconds) {
        const auto expiry = std::chrono::steady_clock::now() + std::chrono::seconds(seconds);
        std::unique_lock lock(_cooldownMutex);
        _cooldowns[key] = expiry;
        SKSE::log::info("ConfirmationModal::SetCooldown - key='{}' set ({}s)", key, seconds);
    }

    void ConfirmationModal::SetCooldownAll(const std::vector<std::string>& keys, int seconds) {
        const auto expiry = std::chrono::steady_clock::now() + std::chrono::seconds(seconds);
        std::unique_lock lock(_cooldownMutex);
        for (const auto& key : keys) {
            _cooldowns[key] = expiry;
            SKSE::log::info("ConfirmationModal::SetCooldownAll - key='{}' set ({}s)", key, seconds);
        }
    }

    RE::BSScript::LatentStatus ConfirmationModal::Show(
        RE::BSScript::Internal::VirtualMachine* vm,
        RE::VMStackID stackID,
        const char* actionType,
        const std::vector<RE::Actor*>& mainActors,
        const std::vector<RE::Actor*>& secondaryActors,
        const char* paramsJson) {
        if (!vm || !SKSE::GetTaskInterface()) {
            SKSE::log::error("ConfirmationModal::Show - VirtualMachine or SKSE TaskInterface unavailable");
            return RE::BSScript::LatentStatus::kFailed;
        }

        const UI::SessionEpoch expectedEpoch = UI::GetSessionEpoch();

        const std::string mainActorList =
            mainActors.empty() ? "Someone" : ThreadDataStore::FormatActorNames(mainActors);
        const std::string secondaryActorList =
            secondaryActors.empty() ? "" : ThreadDataStore::FormatActorNames(secondaryActors);
        const std::string actionTypeLower = ToLowerCopy(actionType ? actionType : "");

        std::string intentStr;
        bool isSexual = false;
        std::string threadTypeStr;
        std::string activityStr;
        std::string positionsStr;
        std::string furnitureStr;
        std::string excludedNamesStr;
        std::string danceTypeStr;
        std::string sceneIdStr;
        std::string leadActorName;
        std::string targetActorName;
        std::string playerStatusStr;

        if (paramsJson && paramsJson[0] != '\0') {
            const std::string normalizedParams = NormalizePapyrusJsonLiterals(paramsJson);
            auto j = nlohmann::json::parse(normalizedParams, nullptr, /*exceptions=*/false);
            if (j.is_object()) {
                if (j.contains("intent") && j["intent"].is_string()) {
                    intentStr = j["intent"].get<std::string>();
                }
                if (j.contains("isSexual")) {
                    if (j["isSexual"].is_boolean()) {
                        isSexual = j["isSexual"].get<bool>();
                    } else if (j["isSexual"].is_number_integer()) {
                        isSexual = (j["isSexual"].get<int>() != 0);
                    }
                }
                if (j.contains("threadType") && j["threadType"].is_string()) {
                    threadTypeStr = ToLowerCopy(j["threadType"].get<std::string>());
                }
                if (j.contains("activity") && j["activity"].is_string()) {
                    activityStr = j["activity"].get<std::string>();
                }
                if (activityStr.empty() && j.contains("sexualActivities") && j["sexualActivities"].is_string()) {
                    activityStr = j["sexualActivities"].get<std::string>();
                }
                if (j.contains("positions") && j["positions"].is_string()) {
                    positionsStr = j["positions"].get<std::string>();
                }
                if (positionsStr.empty() && j.contains("sexualPosition") && j["sexualPosition"].is_string()) {
                    positionsStr = j["sexualPosition"].get<std::string>();
                }
                if (j.contains("furniture") && j["furniture"].is_string()) {
                    furnitureStr = j["furniture"].get<std::string>();
                }
                if (j.contains("danceType") && j["danceType"].is_string()) {
                    danceTypeStr = PrettifyDanceStyle(j["danceType"].get<std::string>());
                }
                if (j.contains("sceneId") && j["sceneId"].is_string()) {
                    sceneIdStr = j["sceneId"].get<std::string>();
                }
                if (j.contains("playerStatus") && j["playerStatus"].is_string()) {
                    playerStatusStr = ToLowerCopy(j["playerStatus"].get<std::string>());
                }
                if (j.contains("leadActorId") && j["leadActorId"].is_number_integer()) {
                    const auto rawId = static_cast<std::uint32_t>(j["leadActorId"].get<std::int64_t>());
                    if (rawId != 0) {
                        if (auto* leadActor = RE::TESForm::LookupByID<RE::Actor>(rawId)) {
                            leadActorName = ThreadDataStore::GetActorDisplayName(leadActor, "");
                        }
                    }
                }
                if (j.contains("targetActorId") && j["targetActorId"].is_number_integer()) {
                    const auto rawId = static_cast<std::uint32_t>(j["targetActorId"].get<std::int64_t>());
                    if (rawId != 0) {
                        if (auto* targetActor = RE::TESForm::LookupByID<RE::Actor>(rawId)) {
                            targetActorName = ThreadDataStore::GetActorDisplayName(targetActor, "");
                        }
                    }
                }
                if (j.contains("excluded") && j["excluded"].is_array()) {
                    std::vector<RE::Actor*> excludedActors;
                    for (const auto& item : j["excluded"]) {
                        if (!item.is_number_integer()) continue;
                        const auto fid = static_cast<std::uint32_t>(item.get<std::int64_t>());
                        if (auto* actor = RE::TESForm::LookupByID<RE::Actor>(fid)) {
                            excludedActors.push_back(actor);
                        }
                    }
                    if (!excludedActors.empty()) {
                        excludedNamesStr = ThreadDataStore::FormatActorNames(excludedActors);
                    }
                }
                if (!isSexual &&
                    (actionTypeLower == "startnewsexpreeval" ||
                     actionTypeLower == "startnewsexposteval" ||
                     actionTypeLower == "escalatetosex")) {
                    isSexual = true;
                }
            }
        }

        Intent intent = IntentFromString(intentStr);
        SKSE::log::info(
            "ConfirmationModal::Show - actionType='{}' intent={} mainActors={} secondaryActors={} activity='{}'",
            actionType ? actionType : "(null)",
            static_cast<int>(intent),
            mainActorList,
            secondaryActorList,
            activityStr);

        const int normalSec = Config::GetSingleton().ActionsCooldown();
        const int declineSec = Config::GetSingleton().ActionsDeclineCooldown();

        std::vector<std::string> keys;
        keys.reserve(mainActors.size() + secondaryActors.size());
        for (RE::Actor* actor : mainActors) {
            if (actor && !IsPlayer(actor)) {
                keys.push_back(BuildCooldownKey(actionType, actor->GetFormID()));
            }
        }
        if (keys.empty()) {
            for (RE::Actor* actor : secondaryActors) {
                if (actor && !IsPlayer(actor)) {
                    keys.push_back(BuildCooldownKey(actionType, actor->GetFormID()));
                }
            }
        }

        auto ReturnNow = [vm, stackID, expectedEpoch](int code) -> RE::BSScript::LatentStatus {
            SKSE::log::info("ConfirmationModal::Show - early return {}", code);
            if (UI::AddEpochTask(expectedEpoch, [vm, stackID, code]() {
                    if (vm && vm->IsWaitingOnLatent(stackID)) {
                        vm->ReturnLatentResult(stackID, code);
                    }
                })) {
                return RE::BSScript::LatentStatus::kStarted;
            }
            return RE::BSScript::LatentStatus::kFailed;
        };

        const bool isStartAction =
            (actionTypeLower == "startnewsexpreeval" ||
             actionTypeLower == "startnewsexposteval" ||
             actionTypeLower == "startnewsexafterscan" ||
             actionTypeLower == "startcarescene" ||
             actionTypeLower == "startdance" ||
             actionTypeLower == "startvampirebite");

        // Player-in-actors & active-thread check
        int associatedThreadId = -1;
        {
            int threadId = -1;
            for (RE::Actor* actor : mainActors) {
                if (actor) {
                    threadId = ThreadDataStore::GetSingleton().GetActorThreadID(actor->GetFormID());
                    if (threadId != -1) break;
                }
            }
            if (threadId == -1) {
                for (RE::Actor* actor : secondaryActors) {
                    if (actor) {
                        threadId = ThreadDataStore::GetSingleton().GetActorThreadID(actor->GetFormID());
                        if (threadId != -1) break;
                    }
                }
            }
            associatedThreadId = threadId;

            if (!isStartAction) {
                const bool threadDead = (associatedThreadId < 0) ||
                    (g_ostimThreadInterface &&
                     !g_ostimThreadInterface->IsThreadValid(static_cast<uint32_t>(associatedThreadId)));
                if (threadDead) {
                    SKSE::log::info(
                        "ConfirmationModal::Show - aborting mid-scene modal '{}' because target thread ended before display",
                        actionTypeLower);
                    return ReturnNow(-1);
                }
            }

            if (threadTypeStr.empty() && threadId != -1) {
                const ThreadType liveType = ThreadDataStore::GetSingleton().GetThreadType(threadId);
                if (liveType != ThreadType::Unset) {
                    threadTypeStr = ThreadTypeToString(liveType);
                }
            }

            if (!isStartAction && intent == Intent::Unset && threadId != -1 && playerStatusStr != "invitee") {
                const Intent liveIntent = ThreadDataStore::GetSingleton().GetIntent(threadId);
                if (liveIntent != Intent::Unset) {
                    intent = liveIntent;
                    if (intentStr.empty()) {
                        intentStr = IntentToString(liveIntent);
                    }
                }
            }

            const bool showWhenNoPlayer =
                Config::GetSingleton().ShowConfirmationModalWithNoPlayer() && isStartAction;

            RE::Actor* player = RE::PlayerCharacter::GetSingleton();
            bool hasPlayer = (threadId == 0);
            for (RE::Actor* actor : mainActors) {
                if (actor && player && actor->GetFormID() == player->GetFormID()) {
                    hasPlayer = true;
                    break;
                }
            }
            if (!hasPlayer) {
                for (RE::Actor* actor : secondaryActors) {
                    if (actor && player && actor->GetFormID() == player->GetFormID()) {
                        hasPlayer = true;
                        break;
                    }
                }
            }
            if (!hasPlayer && !showWhenNoPlayer) {
                SetCooldownAll(keys, normalSec);
                return ReturnNow(4);
            }
        }

        // Intent check — skip modal for aggressive intent unless config says otherwise.
        if (intent == Intent::Aggressive && !Config::GetSingleton().ShowConfirmationModalForAggressiveIntent()) {
            SetCooldownAll(keys, normalSec);
            return ReturnNow(5);
        }

        // Per-action confirmation check — auto-accept (code 0) if disabled.
        {
            bool confirmEnabled = true;
            if (actionTypeLower == "startnewsexpreeval" || actionTypeLower == "startnewsexposteval" ||
                actionTypeLower == "startnewsexafterscan") {
                confirmEnabled = Config::GetSingleton().ConfirmStartNewSex();
            } else if (actionTypeLower == "joinongoingsex") {
                confirmEnabled = Config::GetSingleton().ConfirmJoinOngoingSex();
            } else if (actionTypeLower == "invitetoyoursex") {
                confirmEnabled = Config::GetSingleton().ConfirmInviteToYourSex();
            } else if (actionTypeLower == "changesexsceneposition") {
                confirmEnabled = Config::GetSingleton().ConfirmChangeSexScenePosition();
            } else if (actionTypeLower == "changesexsceneintent") {
                confirmEnabled = Config::GetSingleton().ConfirmChangeSexSceneIntent();
            } else if (actionTypeLower == "changesexscenepace") {
                confirmEnabled = Config::GetSingleton().ConfirmChangeSexScenePace();
            } else if (actionTypeLower == "stopsex") {
                confirmEnabled = Config::GetSingleton().ConfirmStopSex();
            } else if (actionTypeLower == "startcarescene") {
                confirmEnabled = Config::GetSingleton().ConfirmStartCareScene();
            } else if (actionTypeLower == "startdance") {
                confirmEnabled = Config::GetSingleton().ConfirmStartDance();
            } else if (actionTypeLower == "changedance") {
                confirmEnabled = Config::GetSingleton().ConfirmChangeDance();
            } else if (actionTypeLower == "startvampirebite") {
                confirmEnabled = Config::GetSingleton().ConfirmStartVampireBite();
            } else if (actionTypeLower == "changetovampirebite") {
                confirmEnabled = Config::GetSingleton().ConfirmChangeVampireBite();
            } else if (actionTypeLower == "escalatetosex") {
                confirmEnabled = Config::GetSingleton().ConfirmEscalateToSex();
            }

            if (!confirmEnabled) {
                SKSE::log::info("ConfirmationModal::Show - auto-accepting '{}' (confirmation disabled in config)",
                                actionTypeLower);
                SetCooldownAll(keys, normalSec);
                return ReturnNow(0);
            }
        }

        if (!UI::UIManager::GetSingleton().IsInitialized()) {
            SKSE::log::warn("ConfirmationModal::Show - Magelight UI unavailable for '{}'; auto-accepting (0)",
                            actionTypeLower);
            SetCooldownAll(keys, normalSec);
            return ReturnNow(0);
        }

        std::string proposedSceneDesc;
        if (!sceneIdStr.empty() && associatedThreadId >= 0) {
            proposedSceneDesc = GetProposedSceneDescription(static_cast<uint32_t>(associatedThreadId), sceneIdStr);
            if (actionTypeLower == "changedance") {
                if (danceTypeStr.empty()) {
                    danceTypeStr = ResolveDanceStyleFromSceneTags(sceneIdStr);
                }
            } else if (positionsStr.empty()) {
                positionsStr = ResolvePositionDisplayName(sceneIdStr);
            }
            if (proposedSceneDesc.empty()) {
                const auto actorNames = ThreadDataStore::GetSingleton().GetActorNames(associatedThreadId);
                const auto actionLabels = detail::ExtractSceneActionLabels(sceneIdStr, actorNames);
                if (!actionLabels.empty()) {
                    std::ostringstream oss;
                    for (size_t i = 0; i < actionLabels.size(); ++i) {
                        if (i > 0) oss << ", ";
                        oss << actionLabels[i];
                    }
                    proposedSceneDesc = oss.str();
                }
            }
        }

        const ActionDisplayInfo display = BuildActionDisplay(
            actionTypeLower,
            mainActorList,
            secondaryActorList,
            intent,
            activityStr,
            positionsStr,
            furnitureStr,
            excludedNamesStr,
            intentStr,
            threadTypeStr,
            danceTypeStr,
            proposedSceneDesc,
            leadActorName,
            targetActorName);

        UI::ModalRequest req;
        req.modalType = "generic";
        req.title = display.title;
        if (associatedThreadId >= 0 && !isStartAction) {
            req.associatedThreadId = associatedThreadId;
        }
        req.subtitle = secondaryActorList.empty()
                           ? mainActorList
                           : std::format("{} & {}", mainActorList, secondaryActorList);
        req.tone = display.tone;
        req.size = display.detailsText.empty() ? UI::ModalSize::Sm : UI::ModalSize::Md;
        req.message = display.message;

        if (!display.detailsText.empty()) {
            req.controls.push_back(UI::ModalControl::MakeInfoBox(
                "scene_details",
                "Proposed Details",
                display.detailsText,
                display.tone));
        }

        req.buttons.push_back(
            UI::ModalButton::Make("accept", "Accept", UI::ModalButtonVariant::Primary));
        req.buttons.push_back(UI::ModalButton::Make(
            "decline_explain",
            "Decline (Explain)",
            UI::ModalButtonVariant::Outline,
            false,
            "Decline and type a reason for SkyrimNet"));
        req.buttons.push_back(UI::ModalButton::Make(
            "cancel",
            "Cancel",
            UI::ModalButtonVariant::Secondary,
            false,
            "Silently cancel without recording a SkyrimNet event"));

        SKSE::log::info("ConfirmationModal::Show - queuing Magelight modal for '{}': '{}'",
                        actionTypeLower,
                        display.message);

        RE::FormID originatorFormID = 0;
        for (RE::Actor* actor : mainActors) {
            if (actor && !IsPlayer(actor)) {
                originatorFormID = actor->GetFormID();
                break;
            }
        }
        if (originatorFormID == 0) {
            for (RE::Actor* actor : secondaryActors) {
                if (actor && !IsPlayer(actor)) {
                    originatorFormID = actor->GetFormID();
                    break;
                }
            }
        }

        std::vector<uint32_t> participantFIDs;
        participantFIDs.reserve(mainActors.size() + secondaryActors.size());
        for (RE::Actor* a : mainActors) {
            if (a) participantFIDs.push_back(static_cast<uint32_t>(a->GetFormID()));
        }
        for (RE::Actor* a : secondaryActors) {
            if (a) participantFIDs.push_back(static_cast<uint32_t>(a->GetFormID()));
        }

        UI::ModalManager::GetSingleton().ShowModal(
            std::move(req),
            [this,
             vm,
             stackID,
             expectedEpoch,
             keys,
             participantFIDs,
             normalSec,
             declineSec,
             actionTypeLower,
             intent,
             intentStr,
             isSexual,
             threadTypeStr,
             activityStr,
             proposedSceneDesc,
             mainActorList,
             secondaryActorList,
             originatorFormID](const UI::ModalResponse& resp) {
                if (!UI::IsSessionEpochCurrent(expectedEpoch)) {
                    SKSE::log::debug("ConfirmationModal: dropped stale modal response for '{}'", actionTypeLower);
                    return;
                }

                auto resolveLatent = [vm, stackID, expectedEpoch](int code) {
                    UI::AddEpochTask(expectedEpoch, [vm, stackID, code]() {
                        if (vm && vm->IsWaitingOnLatent(stackID)) {
                            vm->ReturnLatentResult(stackID, code);
                        }
                    });
                };

                if (resp.aborted) {
                    SetCooldownAll(keys, normalSec);
                    ThreadDataStore::GetSingleton().ClearPendingWillingnessForActors(participantFIDs);
                    resolveLatent(1);
                    return;
                }

                if (resp.buttonId == "accept") {
                    SetCooldownAll(keys, normalSec);
                    resolveLatent(0);
                    return;
                }

                if (resp.buttonId == "decline_explain") {
                    SetCooldownAll(keys, declineSec);
                    ThreadDataStore::GetSingleton().ClearPendingWillingnessForActors(participantFIDs);

                    const std::string declineMsg = BuildDeclineMsg(
                        actionTypeLower,
                        mainActorList,
                        secondaryActorList,
                        activityStr,
                        intentStr,
                        threadTypeStr,
                        proposedSceneDesc);

                    UI::AddEpochTask(expectedEpoch, [declineMsg, originatorFormID]() {
                        auto* innerVm = RE::BSScript::Internal::VirtualMachine::GetSingleton();
                        if (!innerVm) {
                            SKSE::log::warn("ConfirmationModal: VirtualMachine unavailable for TriggerTextInput");
                            return;
                        }
                        if (!declineMsg.empty()) {
                            RE::BSTSmartPointer<RE::BSScript::IStackCallbackFunctor> nullShortCb;
                            auto* playerActor = static_cast<RE::Actor*>(RE::PlayerCharacter::GetSingleton());
                            auto* origActor   = originatorFormID
                                ? RE::TESForm::LookupByID<RE::Actor>(originatorFormID)
                                : nullptr;
                            auto evId         = RE::BSFixedString("tton_action_decline");
                            auto evType       = RE::BSFixedString("tton_action_decline");
                            auto desc         = RE::BSFixedString(declineMsg);
                            auto data         = RE::BSFixedString("");
                            std::int32_t ttl  = 60000;
                            innerVm->DispatchStaticCall(
                                "SkyrimNetApi",
                                "RegisterShortLivedEvent",
                                RE::MakeFunctionArguments(
                                    std::move(evId), std::move(evType), std::move(desc), std::move(data),
                                    std::move(ttl), std::move(playerActor), std::move(origActor)),
                                nullShortCb);
                        }
                        RE::BSTSmartPointer<RE::BSScript::IStackCallbackFunctor> nullCallback;
                        if (!innerVm->DispatchStaticCall(
                                "SkyrimNetApi",
                                "TriggerTextInput",
                                RE::MakeFunctionArguments(),
                                nullCallback)) {
                            SKSE::log::warn("ConfirmationModal: Failed to dispatch SkyrimNetApi::TriggerTextInput");
                        }
                    });

                    resolveLatent(2);
                    return;
                }

                // Cancel or fallback
                SetCooldownAll(keys, declineSec);
                ThreadDataStore::GetSingleton().ClearPendingWillingnessForActors(participantFIDs);
                resolveLatent(1);
            });

        return RE::BSScript::LatentStatus::kStarted;
    }

}  // namespace OStimNet
