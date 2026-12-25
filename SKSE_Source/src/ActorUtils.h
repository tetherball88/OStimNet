#pragma once

#include <vector>
#include "RE/Skyrim.h"
#include "KeywordUtils.h"
#include "Config.h"


namespace OStimNet::ActorUtils {

/// Returns true if actor is a member of the faction identified by editorID.
inline bool IsInFactionByEditorID(RE::Actor* actor, const char* editorID) {
    if (!actor) return false;
    auto* faction = RE::TESForm::LookupByEditorID<RE::TESFaction>(editorID);
    return faction && actor->IsInFaction(faction);
}

namespace detail {

inline bool ReadOStimGlobalBool(RE::FormID localFormID, bool defaultVal) {
    if (auto* dh = RE::TESDataHandler::GetSingleton()) {
        if (auto* global = dh->LookupForm<RE::TESGlobal>(localFormID, "OStim.esp")) {
            return global->value != 0.0f;
        }
    }
    return defaultVal;
}

inline bool IsSoSInstalled() {
    auto* dh = RE::TESDataHandler::GetSingleton();
    return dh && dh->GetLoadedModIndex("Schlongs of Skyrim.esp").has_value();
}

inline bool IsTNGInstalled() {
    auto* dh = RE::TESDataHandler::GetSingleton();
    return dh && (dh->GetLoadedLightModIndex("TheNewGentleman.esp").has_value() ||
                  dh->GetLoadedModIndex("TheNewGentleman.esp").has_value());
}

}  // namespace detail

/// Returns true when OStim has SoS or TNG custom genital gender detection active
/// (mirrors OStim's OSexIntegrationMCM.psc: (SoSInstalled && UseSoSSex) || (TNGInstalled && UseTNGSex)).
inline bool IsCustomGenitalSexEnabled() {
    const bool sosActive = detail::IsSoSInstalled() && detail::ReadOStimGlobalBool(0xE04, true);
    const bool tngActive = detail::IsTNGInstalled() && detail::ReadOStimGlobalBool(0xECC, true);
    return sosActive || tngActive;
}

/// Returns true when OStim's "Futas use male role" (OStim.esp 0xE48) is active for SoS or TNG.
inline bool IsFutaMaleRoleEnabled() {
    return IsCustomGenitalSexEnabled() && detail::ReadOStimGlobalBool(0xE48, true);
}

/// Returns true when OStim's "Futas use male climax" (OStim.esp 0xE17) is active for SoS or TNG.
inline bool IsFutaMaleClimaxEnabled() {
    return IsCustomGenitalSexEnabled() && detail::ReadOStimGlobalBool(0xE17, true);
}

/// Returns true if the actor has a real schlong, working BOTH before and during an OStim thread.
/// Mirrors OStim's CompatibilityTable::hasSchlong (OSchlongifiedFaction, SoS minus no-schlong
/// addons, TNG gentified/ungentified, and fallback to base male sex).
inline bool HasSchlong(RE::Actor* actor) {
    if (!actor) return false;
    auto* dh = RE::TESDataHandler::GetSingleton();

    // 1. Active OStim thread temporary schlongified faction (OStim.esp 0xE9C)
    if (dh) {
        if (auto* schlongFaction = dh->LookupForm<RE::TESFaction>(0xE9C, "OStim.esp")) {
            if (actor->IsInFaction(schlongFaction)) {
                return true;
            }
        }
    }

    auto* base = actor->GetActorBase();
    const bool isMale = base && (base->GetSex() == RE::SEX::kMale);

    // 2. Schlongs of Skyrim (when installed and OStim useSoSSex 0xE04 is enabled)
    if (dh && detail::IsSoSInstalled() && detail::ReadOStimGlobalBool(0xE04, true)) {
        auto* sosFaction = dh->LookupForm<RE::TESFaction>(0x00AFF8, "Schlongs of Skyrim.esp");
        if (!sosFaction || !actor->IsInFaction(sosFaction)) {
            return false;
        }
        if (auto* noFuta = dh->LookupForm<RE::TESFaction>(0x000D63, "SOS - No Futanari Schlong - Addon.esp")) {
            if (actor->IsInFaction(noFuta)) return false;
        }
        if (auto* noFutaEsl = dh->LookupForm<RE::TESFaction>(0x000801, "SOS - No Futanari Schlong - Addon ESL.esp")) {
            if (actor->IsInFaction(noFutaEsl)) return false;
        }
        if (dh->GetLoadedModIndex("SOS - Pubic Hair for Females Addon.esp").has_value()) {
            static constexpr RE::FormID kPubicHairFactions[] = {
                0x000836, 0x00087D, 0x0008C4, 0x000954, 0x000959, 0x0009A1,
                0x0009EA, 0x000A1F, 0x000A20, 0x000A63, 0x000AA0, 0x000D63
            };
            for (RE::FormID fid : kPubicHairFactions) {
                if (auto* f = dh->LookupForm<RE::TESFaction>(fid, "SOS - Pubic Hair for Females Addon.esp")) {
                    if (actor->IsInFaction(f)) return false;
                }
            }
        }
        if (dh->GetLoadedLightModIndex("SOS - Female Pubics.esp").has_value()) {
            static constexpr RE::FormID kFemalePubicsFactions[] = {
                0x000802, 0x000849, 0x000890, 0x0008D7, 0x00091E, 0x000965,
                0x0009AC, 0x0009F3, 0x000A3A, 0x000A83, 0x000B02, 0x000D63
            };
            for (RE::FormID fid : kFemalePubicsFactions) {
                if (auto* f = dh->LookupForm<RE::TESFaction>(fid, "SOS - Female Pubics.esp")) {
                    if (actor->IsInFaction(f)) return false;
                }
            }
        }
        return true;
    }

    // 3. The New Gentleman (when installed and OStim useTNGSex 0xECC is enabled)
    // TNG_Gentified (0xE00) and TNG_Ungentified (0xE01) are RE::BGSListForm (formlists),
    // matching OStim's CompatibilityTable (GameList::contains checks actor, actorBase, and race).
    if (dh && detail::IsTNGInstalled() && detail::ReadOStimGlobalBool(0xECC, true)) {
        auto* race = actor->GetRace();
        auto listContainsActor = [actor, base, race](RE::BGSListForm* list) -> bool {
            if (!list) return false;
            return list->HasForm(actor) ||
                   (base && list->HasForm(base)) ||
                   (race && list->HasForm(race));
        };
        if (isMale) {
            auto* ungentified = dh->LookupForm<RE::BGSListForm>(0xE01, "TheNewGentleman.esp");
            return !listContainsActor(ungentified);
        } else {
            auto* gentified = dh->LookupForm<RE::BGSListForm>(0xE00, "TheNewGentleman.esp");
            return listContainsActor(gentified);
        }
    }

    return isMale;
}

/// Returns true when OStim's "Unrestricted Navigation" (OStim.esp 0xECD) is enabled,
/// disabling intendedSex and actor-property requirement checks.
inline bool IsUnrestrictedNavigation() {
    return detail::ReadOStimGlobalBool(0xECD, false);
}

/// Returns true if the actor meets OStim's "vampire" requirement (evaluates OStimVampireCondition
/// perk OStim.esp|0xEDA, with fallback to the vanilla "Vampire" keyword).
inline bool IsVampire(RE::Actor* actor) {
    if (!actor) return false;
    if (auto* dh = RE::TESDataHandler::GetSingleton()) {
        if (auto* vampPerk = dh->LookupForm<RE::BGSPerk>(0xEDA, "OStim.esp")) {
            if (vampPerk->perkConditions) {
                return vampPerk->perkConditions.IsTrue(actor, actor);
            }
        }
    }
    return actor->HasKeywordString("Vampire");
}

/// Returns true if the actor is female with a real schlong (futa).
inline bool IsFuta(RE::Actor* actor) {
    if (!actor) return false;
    auto* base = actor->GetActorBase();
    return base && (base->GetSex() == RE::SEX::kFemale) && HasSchlong(actor);
}

/// Returns true if the actor can occupy OStim's schlonged male slot (schlonged male, or futa with futaUseMaleRole).
inline bool CanTakeMaleRole(RE::Actor* actor) {
    if (!actor) return false;
    auto* base = actor->GetActorBase();
    if (!base || !HasSchlong(actor)) return false;
    if (base->GetSex() == RE::SEX::kMale) return true;
    return base->GetSex() == RE::SEX::kFemale && IsFutaMaleRoleEnabled();
}

/// Returns true if a 2-actor group forms a male-role + female-role pair that OActorUtil.Sort
/// places in [male-role, female] order for MF scenes such as OStim2PStandingApartMF
/// (accounting for OStim's PlayerAlwaysDomStraight 0xDEF and PlayerAlwaysSubStraight 0xDF0).
inline bool IsMaleRoleFemalePair(const std::vector<uint32_t>& participantFIDs) {
    if (participantFIDs.size() != 2) return false;
    RE::Actor* a0 = RE::TESForm::LookupByID<RE::Actor>(participantFIDs[0]);
    RE::Actor* a1 = RE::TESForm::LookupByID<RE::Actor>(participantFIDs[1]);
    if (!a0 || !a1) return false;
    auto isNonSchlongFemale = [](RE::Actor* a) {
        auto* base = a->GetActorBase();
        return base && (base->GetSex() == RE::SEX::kFemale) && !HasSchlong(a);
    };

    RE::Actor* maleRole   = nullptr;
    RE::Actor* femaleRole = nullptr;
    if (CanTakeMaleRole(a0) && isNonSchlongFemale(a1)) {
        maleRole   = a0;
        femaleRole = a1;
    } else if (CanTakeMaleRole(a1) && isNonSchlongFemale(a0)) {
        maleRole   = a1;
        femaleRole = a0;
    } else {
        return false;
    }

    // Mirror OStim ActorUtil::sort straight-pair player slot overrides:
    // - PlayerAlwaysDomStraight (0xDEF) swaps a female player to Slot 0 -> [female, maleRole]
    // - PlayerAlwaysSubStraight (0xDF0, when !0xDEF) swaps a male-role player to Slot 1 -> [female, maleRole]
    const bool playerAlwaysDomStraight = detail::ReadOStimGlobalBool(0xDEF, false);
    if (femaleRole->IsPlayerRef() && playerAlwaysDomStraight) {
        return false;
    }
    if (maleRole->IsPlayerRef() && !playerAlwaysDomStraight &&
        detail::ReadOStimGlobalBool(0xDF0, false)) {
        return false;
    }
    return true;
}

/// Returns true (and trace-logs) if actor is blocked from starting a new encounter
/// because they are already in SexLabAnimatingFaction, OStimActorCountFaction, or TTON_OStimPending.
inline bool IsBlockedForNewEncounter(RE::Actor* actor, const char* decoratorName) {
    if (!actor) return false;
    const char* actorName = actor->GetName();
    if (IsInFactionByEditorID(actor, "SexLabAnimatingFaction")) {
        SKSE::log::trace("{}: actor '{}' (0x{:08X}) -> unavailable (in SexLabAnimatingFaction)",
            decoratorName, actorName ? actorName : "(unnamed)", actor->GetFormID());
        return true;
    }
    if (IsInFactionByEditorID(actor, "OStimActorCountFaction")) {
        SKSE::log::trace("{}: actor '{}' (0x{:08X}) -> unavailable (in OStimActorCountFaction)",
            decoratorName, actorName ? actorName : "(unnamed)", actor->GetFormID());
        return true;
    }
    if (IsInFactionByEditorID(actor, "TTON_OStimPending")) {
        SKSE::log::trace("{}: actor '{}' (0x{:08X}) -> unavailable (in TTON_OStimPending)",
            decoratorName, actorName ? actorName : "(unnamed)", actor->GetFormID());
        return true;
    }
    return false;
}


/// Controls how GetNearbyActors filters actors based on OStim participation.
enum class OStimCondition {
    /// Only include actors currently in OStimActorCountFaction (i.e. in an OStim scene).
    OnlyInOStim,
    /// Only include actors NOT in OStimActorCountFaction (i.e. not in an OStim scene).
    OnlyNotInOStim,
    /// No OStim filter — include actors regardless of faction membership.
    Any
};

/// Scans the high-actor process list for actors within @p radius game units of
/// @p center and returns them.
///
/// Must be called on the game thread.
///
/// @param center         The actor used as the origin of the distance check.
/// @param radius         Search radius in game units (1 unit ≈ 14.3 mm in Skyrim).
/// @param ostimCondition Controls whether results are restricted to actors that are
///                       in OStim (OnlyInOStim), not in OStim (OnlyNotInOStim),
///                       or unrestricted (Any).
/// @return               Vector of raw Actor* pointers for actors within the radius.
///                       The center actor itself is never included.
///                       The player is included if they are within radius and pass all filters.
inline std::vector<RE::Actor*> GetNearbyActors(
    RE::Actor*      center,
    float           radius,
    OStimCondition  ostimCondition = OStimCondition::Any)
{
    std::vector<RE::Actor*> result;

    if (!center) {
        SKSE::log::warn("GetNearbyActors: center actor is null");
        return result;
    }

    if (!center->GetActorRuntimeData().currentProcess) {
        SKSE::log::warn("GetNearbyActors: center actor has no runtime process");
        return result;
    }

    const auto processLists = RE::ProcessLists::GetSingleton();
    if (!processLists) {
        SKSE::log::warn("GetNearbyActors: failed to get ProcessLists singleton");
        return result;
    }

    // Resolve the OStim faction once up front (null-safe: LookupByEditorID returns nullptr
    // if the faction isn't loaded, in which case all OStim checks will simply be false).
    RE::TESFaction* ostimFaction = nullptr;
    if (ostimCondition != OStimCondition::Any) {
        ostimFaction = RE::TESForm::LookupByEditorID<RE::TESFaction>("OStimActorCountFaction");
    }

    // Build a reusable filter that applies all per-actor checks except the distance test.
    // Returns true if the actor should be considered a candidate.
    auto PassesFilters = [&](RE::Actor* target) -> bool {
        if (!target || target == center) return false;
        if (!target->GetActorRuntimeData().currentProcess) return false;
        if (target->IsDead()) return false;
        if (target->GetCurrentScene()) return false;
        if (target->IsInCombat()) return false;
        if (target->IsChild()) return false;

        // Reject non-humanoid actors (animals, creatures, etc.) by checking
        // for the ActorTypeNPC keyword, which all humanoid races carry, unless disabled in config.
        if (Config::GetSingleton().NearbyActorsHumanoidOnly()) {
            const auto* race = target->GetRace();
            if (!race) return false;
            static RE::BGSKeyword* s_kwActorTypeNPC =
                RE::TESForm::LookupByEditorID<RE::BGSKeyword>("ActorTypeNPC");
            if (!KeywordUtils::FormHasKeyword(race, s_kwActorTypeNPC)) return false;
        }
        if (IsInFactionByEditorID(target, "SexLabAnimatingFaction")) return false;
        if (IsInFactionByEditorID(target, "TTON_OStimPending")) return false;
        if (ostimCondition != OStimCondition::Any) {
            const bool inOStim = IsInFactionByEditorID(target, "OStimActorCountFaction");
            SKSE::log::info("GetNearbyActors: actor '{}' (0x{:08X}) inOStim={} ostimCondition={}",
                target->GetName() ? target->GetName() : "(unnamed)", target->GetFormID(), inOStim,
                ostimCondition == OStimCondition::OnlyInOStim ? "OnlyInOStim" :
                ostimCondition == OStimCondition::OnlyNotInOStim ? "OnlyNotInOStim" : "Any");
            if (ostimCondition == OStimCondition::OnlyInOStim && !inOStim) return false;
            if (ostimCondition == OStimCondition::OnlyNotInOStim && inOStim) return false;
        }
        return true;
    };

    for (const auto& handle : processLists->highActorHandles) {
        if (!handle) continue;
        auto targetPtr = handle.get();
        if (!targetPtr) continue;
        RE::Actor* target = targetPtr.get();

        if (!PassesFilters(target)) continue;

        const float distance = center->GetPosition().GetDistance(target->GetPosition());
        if (distance >= radius) continue;

        result.push_back(target);
    }

    // The player is not in highActorHandles — check them separately.
    if (auto* player = RE::PlayerCharacter::GetSingleton()) {
        if (PassesFilters(player)) {
            const float distance = center->GetPosition().GetDistance(player->GetPosition());
            if (distance < radius) {
                result.push_back(player);
            }
        }
    }

    return result;
}

}  // namespace OStimNet::ActorUtils
