#include "PCH.h"

#include "Config.h"
#include "SkyrimNetIntegration.h"

#include <algorithm>
#include <filesystem>
#include <spdlog/spdlog.h>
#include <yaml-cpp/yaml.h>

namespace OStimNet {

// -----------------------------------------------------------------------------
// Manifest defaults loader
// -----------------------------------------------------------------------------

void Config::LoadManifestDefaults() {
    const std::filesystem::path manifestPath =
        "Data/SKSE/Plugins/SkyrimNet/config/plugins/OStimNet/manifest.yaml";

    if (!std::filesystem::exists(manifestPath)) {
        SKSE::log::warn("OStimNet: manifest.yaml not found at '{}', using hardcoded defaults",
                        manifestPath.string());
        return;
    }

    try {
        YAML::Node root   = YAML::LoadFile(manifestPath.string());
        YAML::Node fields = root["schema"]["fields"];
        if (!fields || !fields.IsSequence()) {
            SKSE::log::warn("OStimNet: manifest.yaml has no schema.fields sequence");
            return;
        }

        m_defaults.clear();
        for (const auto& field : fields) {
            if (!field["path"] || !field["defaultValue"]) continue;
            m_defaults[field["path"].as<std::string>()] =
                field["defaultValue"].as<std::string>();
        }

        SKSE::log::info("OStimNet: loaded {} default(s) from manifest.yaml", m_defaults.size());
    } catch (const YAML::Exception& e) {
        SKSE::log::error("OStimNet: failed to parse manifest.yaml: {}", e.what());
    }
}

std::string Config::GetValue(const char* path, const char* hardcodedFallback) const {
    auto it  = m_defaults.find(path);
    const char* def = (it != m_defaults.end()) ? it->second.c_str() : hardcodedFallback;
    return SkyrimNetIntegration::GetPluginConfigValue("OStimNet", path, def);
}

// -----------------------------------------------------------------------------
// Nearby Actors
// -----------------------------------------------------------------------------

float Config::NearbyActorsRadius() const {
    try { return std::stof(GetValue("tton.nearbyActors.radius", "2000")); }
    catch (...) { return 2000.f; }
}

bool Config::NearbyActorsHumanoidOnly() const {
    std::string val = GetValue("tton.nearbyActors.humanoidOnly", "true");
    return val == "true" || val == "1";
}


// -----------------------------------------------------------------------------
// Settings
// -----------------------------------------------------------------------------

bool Config::UseCustomDescriptions() const {
    std::string val = GetValue("tton.settings.useCustomDescriptions", "true");
    return val == "true" || val == "1";
}

bool Config::AllowSpawnedFurniture() const {
    std::string val = GetValue("tton.settings.allowSpawnedFurniture", "false");
    return val == "true" || val == "1";
}

bool Config::ForceSlowStart() const {
    std::string val = GetValue("tton.settings.forceSlowStart", "false");
    return val == "true" || val == "1";
}

bool Config::OstimScenesIntentRule() const {
    std::string val = GetValue("tton.settings.ostimScenesIntentRule", "true");
    return val == "true" || val == "1";
}

std::string Config::GmLlmVariant() const {
    return GetValue("tton.gm.gmLlmVariant", "gamemaster_evaluation");
}

std::string Config::FastLlmVariant() const {
    return GetValue("tton.gm.fastLlmVariant", "gamemaster_evaluation");
}

std::string Config::RagQueryLlmVariant() const {
    return GetValue("tton.gm.ragQueryLlmVariant", "meta");
}

bool Config::UseDecisions() const {
    std::string val = GetValue("tton.gm.useDecisions", "true");
    return val == "true" || val == "1";
}

bool Config::ScheduledEvalPlayerThread() const {
    std::string val = GetValue("tton.gameMaster.scheduledEvalPlayerThread", "false");
    return val == "true" || val == "1";
}

bool Config::ScheduledEvalNpcThreads() const {
    std::string val = GetValue("tton.gameMaster.scheduledEvalNpcThreads", "true");
    return val == "true" || val == "1";
}

int Config::ScheduledEvalIntervalSeconds() const {
    try { return std::stoi(GetValue("tton.gameMaster.scheduledEvalIntervalSeconds", "60")); }
    catch (...) { return 60; }
}

float Config::ProximityPauseRadius() const {
    try { return std::stof(GetValue("tton.settings.proximityPauseRadius", "200")); }
    catch (...) { return 200.f; }
}

bool Config::CommentsPrioritizeNearestThread() const {
    std::string val = GetValue("tton.settings.commentsPrioritizeNearestThread", "true");
    return val == "true" || val == "1";
}

int Config::CommentGenderPriority() const {
    try { return std::stoi(GetValue("tton.settings.commentGenderPriority", "50")); }
    catch (...) { return 50; }
}

int Config::CommentCooldownSeconds() const {
    try { return std::stoi(GetValue("tton.settings.commentCooldownSeconds", "20")); }
    catch (...) { return 20; }
}

bool Config::EnablePaceChangeComments() const {
    std::string val = GetValue("tton.settings.enablePaceChangeComments", "false");
    return val == "true" || val == "1";
}

bool Config::EnableSpectators() const {
    std::string val = GetValue("tton.settings.enableSpectators", "true");
    return val == "true" || val == "1";
}

int Config::SpectatorScanIntervalSeconds() const {
    try { return std::stoi(GetValue("tton.spectators.scanIntervalSeconds", "5")); }
    catch (...) { return 5; }
}

float Config::SpectatorScanRadius() const {
    try { return std::stof(GetValue("tton.spectators.scanRadius", "3000")); }
    catch (...) { return 3000.f; }
}

int Config::OstimSceneChangeDebounce() const {
    try { return std::stoi(GetValue("tton.settings.ostimSceneChangeDebounce", "2")); }
    catch (...) { return 2; }
}

int Config::ClimaxDebounceSeconds() const {
    try { return std::stoi(GetValue("tton.settings.climaxDebounce", "2")); }
    catch (...) { return 2; }
}

bool Config::EnableInternalClimaxPromptCue() const {
    std::string val = GetValue("tton.settings.internalClimaxPromptCue", "true");
    return val == "true" || val == "1";
}

bool Config::EnableBodyPartSizeCues() const {
    std::string val = GetValue("tton.settings.bodyPartSizeCues", "true");
    return val == "true" || val == "1";
}

int Config::SpeedChangeDebounceSeconds() const {
    try { return std::stoi(GetValue("tton.settings.speedChangeDebounce", "5")); }
    catch (...) { return 5; }
}

int Config::ActionsCooldown() const {
    try { return std::stoi(GetValue("tton.settings.actionsCooldown", "20")); }
    catch (...) { return 20; }
}

int Config::ActionsDeclineCooldown() const {
    try { return std::stoi(GetValue("tton.settings.actionsDeclineCooldown", "40")); }
    catch (...) { return 40; }
}

bool Config::ShowConfirmationModalForAggressiveIntent() const {
    std::string val = GetValue("tton.settings.showConfirmationModalForAggressiveIntent", "false");
    return val == "true" || val == "1";
}

bool Config::ShowConfirmationModalWithNoPlayer() const {
    std::string val = GetValue("tton.settings.showConfirmationModalWithNoPlayer", "false");
    return val == "true" || val == "1";
}

bool Config::EnableAggressiveIntent() const {
    std::string val = GetValue("tton.settings.enableAggressiveIntent", "false");
    return val == "true" || val == "1";
}

// -----------------------------------------------------------------------------
// Pullout Mechanics
// -----------------------------------------------------------------------------

bool Config::PulloutEnabled() const {
    std::string val = GetValue("tton.pullout.enabled", "true");
    return val == "true" || val == "1";
}

float Config::PulloutExcitementThreshold() const {
    try { return std::stof(GetValue("tton.pullout.excitementThreshold", "85")); }
    catch (...) { return 85.0f; }
}

float Config::PulloutEvalTimeoutSeconds() const {
    try { return std::stof(GetValue("tton.pullout.evalTimeoutSeconds", "25")); }
    catch (...) { return 25.0f; }
}

bool Config::PulloutNarrateCue() const {
    std::string val = GetValue("tton.pullout.narrateCue", "true");
    return val == "true" || val == "1";
}

std::string Config::PulloutProhibitedIntents() const {
    return GetValue("tton.pullout.prohibitedIntents", "aggressive_dom");
}

// -----------------------------------------------------------------------------
// Afterglow (Post-Climax Transition)
// -----------------------------------------------------------------------------

bool Config::AfterglowEnabled() const {
    std::string val = GetValue("tton.afterglow.enabled", "true");
    return val == "true" || val == "1";
}

bool Config::AfterglowOnMaleClimax() const {
    std::string val = GetValue("tton.afterglow.onMaleClimax", "true");
    return val == "true" || val == "1";
}

bool Config::AfterglowOnFemaleClimax() const {
    std::string val = GetValue("tton.afterglow.onFemaleClimax", "false");
    return val == "true" || val == "1";
}

bool Config::AfterglowOnPlayerClimax() const {
    std::string val = GetValue("tton.afterglow.onPlayerClimax", "false");
    return val == "true" || val == "1";
}

bool Config::AfterglowOnAllClimax() const {
    std::string val = GetValue("tton.afterglow.onAllClimax", "false");
    return val == "true" || val == "1";
}

bool Config::AfterglowConfirmPlayerThread() const {
    std::string val = GetValue("tton.afterglow.confirmPlayerThread", "true");
    return val == "true" || val == "1";
}

int Config::AfterglowDelaySeconds() const {
    try { return std::clamp(std::stoi(GetValue("tton.afterglow.delaySeconds", "5")), 0, 30); }
    catch (...) { return 5; }
}

int Config::AfterglowNpcDurationSeconds() const {
    try { return std::clamp(std::stoi(GetValue("tton.afterglow.npcDurationSeconds", "30")), 10, 300); }
    catch (...) { return 30; }
}

bool Config::AfterglowAllowRomantic() const {
    std::string val = GetValue("tton.afterglow.allowRomantic", "true");
    return val == "true" || val == "1";
}

bool Config::AfterglowAllowLustful() const {
    std::string val = GetValue("tton.afterglow.allowLustful", "true");
    return val == "true" || val == "1";
}

bool Config::AfterglowAllowTransactional() const {
    std::string val = GetValue("tton.afterglow.allowTransactional", "false");
    return val == "true" || val == "1";
}

bool Config::AfterglowAllowDom() const {
    std::string val = GetValue("tton.afterglow.allowDom", "false");
    return val == "true" || val == "1";
}

bool Config::AfterglowAllowAggressive() const {
    std::string val = GetValue("tton.afterglow.allowAggressive", "false");
    return val == "true" || val == "1";
}

// -----------------------------------------------------------------------------
// Controls
// -----------------------------------------------------------------------------

bool Config::IsMuted() const {
    if (m_muteOverride.has_value()) return *m_muteOverride;
    std::string val = GetValue("tton.controls.toggleMute", "false");
    return val == "true" || val == "1";
}

void Config::ToggleMuteSession() {
    bool newMute = !IsMuted();
    SetMutedSession(newMute);
}

void Config::SetMutedSession(bool muted) {
    m_muteOverride = muted;
    SKSE::log::info("OStimNet: mute set (session override = {})", *m_muteOverride);
    RE::SendHUDMessage::ShowHUDMessage(*m_muteOverride ? "OStimNet: all actors muted" : "OStimNet: all actors unmuted");
}

void Config::ResetMuteOverride() {
    m_muteOverride.reset();
    SKSE::log::info("OStimNet: mute session override cleared (config value takes effect).");
}

void Config::InitFromConfig() {
    LoadManifestDefaults();

    m_muteOverride.reset();
    SKSE::log::info("OStimNet: mute initialised from config (muted = {})", IsMuted());

    ApplyLogLevel();
}

void Config::ApplyLogLevel() const {
    std::string level = GetValue("tton.settings.logLevel", "info");
    spdlog::level::level_enum spdLevel = spdlog::level::info;
    if      (level == "debug") spdLevel = spdlog::level::debug;
    else if (level == "warn")  spdLevel = spdlog::level::warn;
    else if (level == "error") spdLevel = spdlog::level::err;
    spdlog::default_logger()->set_level(spdLevel);
    SKSE::log::info("OStimNet: log level set to '{}'", level);
}

int Config::ToggleMuteHotkey() const {
    try { return std::stoi(GetValue("tton.controls.toggleMuteHotkey", "0")); }
    catch (...) { return 0; }
}

int Config::AdvancePlayerSceneHotkey() const {
    try { return std::stoi(GetValue("tton.controls.advancePlayerSceneHotkey", "0")); }
    catch (...) { return 0; }
}

// -----------------------------------------------------------------------------
// Action Confirmations
// -----------------------------------------------------------------------------

bool Config::ConfirmStartNewSex() const {
    std::string val = GetValue("tton.confirmations.startNewSex", "true");
    return val == "true" || val == "1";
}

bool Config::ConfirmJoinOngoingSex() const {
    std::string val = GetValue("tton.confirmations.joinOngoingSex", "true");
    return val == "true" || val == "1";
}

bool Config::ConfirmInviteToYourSex() const {
    std::string val = GetValue("tton.confirmations.inviteToYourSex", "true");
    return val == "true" || val == "1";
}

bool Config::ConfirmChangeSexScenePosition() const {
    std::string val = GetValue("tton.confirmations.changeSexScenePosition", "true");
    return val == "true" || val == "1";
}

bool Config::ConfirmChangeSexSceneIntent() const {
    std::string val = GetValue("tton.confirmations.changeSexSceneIntent", "true");
    return val == "true" || val == "1";
}

bool Config::ConfirmChangeSexScenePace() const {
    std::string val = GetValue("tton.confirmations.changeSexScenePace", "true");
    return val == "true" || val == "1";
}

bool Config::ConfirmStopSex() const {
    std::string val = GetValue("tton.confirmations.stopSex", "true");
    return val == "true" || val == "1";
}

bool Config::ConfirmStartCareScene() const {
    std::string val = GetValue("tton.confirmations.startCareScene", "true");
    return val == "true" || val == "1";
}

bool Config::ConfirmStartDance() const {
    std::string val = GetValue("tton.confirmations.startDance", "true");
    return val == "true" || val == "1";
}

bool Config::ConfirmChangeDance() const {
    std::string val = GetValue("tton.confirmations.changeDance", "true");
    return val == "true" || val == "1";
}

bool Config::ConfirmStartVampireBite() const {
    std::string val = GetValue("tton.confirmations.startVampireBite", "true");
    return val == "true" || val == "1";
}

bool Config::ConfirmChangeVampireBite() const {
    std::string val = GetValue("tton.confirmations.changeVampireBite", "true");
    return val == "true" || val == "1";
}

bool Config::ConfirmEscalateToSex() const {
    std::string val = GetValue("tton.confirmations.escalateToSex", "true");
    return val == "true" || val == "1";
}

int Config::DanceDuration() const {
    try { return std::clamp(std::stoi(GetValue("tton.settings.danceDuration", "0")), 0, 600); }
    catch (...) { return 0; }
}

int Config::DanceNpcDurationSeconds() const {
    try { return std::clamp(std::stoi(GetValue("tton.dance.npcDurationSeconds", "120")), 15, 600); }
    catch (...) { return 120; }
}

std::string Config::DanceRequiredTags() const {
    return GetValue("tton.dance.requiredTags", "ballroom");
}

std::string Config::DanceExcludedTags() const {
    return GetValue("tton.dance.excludedTags", "");
}

bool Config::DanceNoUndressing() const {
    std::string val = GetValue("tton.dance.noUndressing", "true");
    return val == "true" || val == "1";
}

bool Config::DanceRestrictNavigation() const {
    std::string val = GetValue("tton.dance.restrictNavigation", "true");
    return val == "true" || val == "1";
}

// -----------------------------------------------------------------------------
// Location Scan
// -----------------------------------------------------------------------------

bool Config::LocationScanEnabled() const {
    std::string val = GetValue("tton.locationScan.enabled", "false");
    return val == "true" || val == "1";
}

std::string Config::LocationScanPlayerSelectionChance() const {
    return GetValue("tton.locationScan.playerSelectionChance", "reduced");
}

int Config::LocationScanDelay() const {
    try { return std::stoi(GetValue("tton.locationScan.delaySeconds", "8")); }
    catch (...) { return 8; }
}

int Config::LocationScanCooldown() const {
    try { return std::stoi(GetValue("tton.locationScan.cooldownSeconds", "120")); }
    catch (...) { return 120; }
}

bool Config::LocationScanInSettlements() const {
    std::string v = GetValue("tton.locationScan.scanInSettlements", "true");
    return v == "true" || v == "1";
}

bool Config::LocationScanInInns() const {
    std::string v = GetValue("tton.locationScan.scanInInns", "true");
    return v == "true" || v == "1";
}

bool Config::LocationScanInGuilds() const {
    std::string v = GetValue("tton.locationScan.scanInGuilds", "true");
    return v == "true" || v == "1";
}

bool Config::LocationScanInPlayerHomes() const {
    std::string v = GetValue("tton.locationScan.scanInPlayerHomes", "true");
    return v == "true" || v == "1";
}

bool Config::LocationScanInDwellings() const {
    std::string v = GetValue("tton.locationScan.scanInDwellings", "true");
    return v == "true" || v == "1";
}

bool Config::LocationScanInDungeons() const {
    std::string v = GetValue("tton.locationScan.scanInDungeons", "false");
    return v == "true" || v == "1";
}

bool Config::LocationScanInOther() const {
    std::string v = GetValue("tton.locationScan.scanInOther", "true");
    return v == "true" || v == "1";
}

bool Config::LocationScanStartOnlyInBeds() const {
    std::string v = GetValue("tton.locationScan.startOnlyInBeds", "false");
    return v == "true" || v == "1";
}

int Config::LocationScanHotkey() const {
    try { return std::stoi(GetValue("tton.controls.locationScanHotkey", "0")); }
    catch (...) { return 0; }
}

// -----------------------------------------------------------------------------
// Undressing
// -----------------------------------------------------------------------------

bool Config::EnableUndressingPlayer() const {
    std::string val = GetValue("tton.undress.enableUndressingPlayer", "true");
    return val == "true" || val == "1";
}

bool Config::EnableUndressingNpc() const {
    std::string val = GetValue("tton.undress.enableUndressingNpc", "true");
    return val == "true" || val == "1";
}

std::string Config::UndressingApproachPlayer() const {
    return GetValue("tton.undress.undressingApproachPlayer", "OStim");
}

std::string Config::UndressingApproachNpc() const {
    return GetValue("tton.undress.undressingApproachNpc", "OStim");
}

// -----------------------------------------------------------------------------
// External scenes
// -----------------------------------------------------------------------------

bool Config::ExternalScenesPlayerThread() const {
    std::string val = GetValue("tton.externalScenes.playerThread", "false");
    return val == "true" || val == "1";
}

bool Config::ExternalScenesNpcThreads() const {
    std::string val = GetValue("tton.externalScenes.npcThreads", "false");
    return val == "true" || val == "1";
}

}  // namespace OStimNet
