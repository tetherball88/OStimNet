#pragma once
#include <optional>
#include <string>
#include <unordered_map>

namespace OStimNet {

/**
 * Runtime configuration backed by SkyrimNet's plugin config system.
 * Source: SKSE/Plugins/SkyrimNet/config/plugins/OStimNet/manifest.yaml
 *
 * Each getter calls PublicGetPluginConfigValue directly so values always
 * reflect the current state of the config (e.g., after the user edits it
 * in SkyrimNet's MCM/UI without reloading the game).
 */
struct Config {
    static Config& GetSingleton() {
        static Config instance;
        return instance;
    }

    // -------------------------------------------------------------------------
    // Settings
    // -------------------------------------------------------------------------

    /// When true, scene descriptions from custom node YAML files are used.
    /// When false, only auto-generated descriptions are produced.
    bool UseCustomDescriptions() const;

    /// When true, automated scene selection allows Spawned Furniture prop scenes (default false).
    bool AllowSpawnedFurniture() const;

    /// When true, the opening sexual animation of a new encounter (and the first animation after
    /// undressing) avoids vaginal/anal intercourse, preferring foreplay (falling back to oral if
    /// no foreplay animations exist for the setup).
    bool ForceSlowStart() const;

    /// When true, scene selection enforces intent compatibility blacklists.
    bool OstimScenesIntentRule() const;

    /// When true, ostimnet_scene_change only fires for the nearest thread to the player.
    /// If the player is in a thread, that thread always takes priority.
    bool CommentsPrioritizeNearestThread() const;

    /// Speaker gender probability for scene change events (0 = always male, 100 = always female).
    int CommentGenderPriority() const;

    /// Minimum seconds between mid-scene spoken transition/pace comments per thread.
    int CommentCooldownSeconds() const;

    /// When true, debounced speed/pace changes can trigger mid-scene spoken NPC reactions.
    bool EnablePaceChangeComments() const;

    /// Cooldown in seconds per action per originator actor before the same action can be shown again.
    int ActionsCooldown() const;

    /// Cooldown in seconds per action per originator actor when the action was declined by the player.
    int ActionsDeclineCooldown() const;

    /// When true, the spectator scanner runs while OStim threads are active,
    /// looking for nearby actors with romantic/marital relationships to actors in those threads.
    bool EnableSpectators() const;

    /// How often (in seconds) to scan for new spectators while scenes are running.
    int SpectatorScanIntervalSeconds() const;

    /// Search radius in game units to find potential spectators.
    float SpectatorScanRadius() const;

    /// When OStimNet receives a scene change, wait this many seconds of silence before firing.
    int OstimSceneChangeDebounce() const;

    /// Wait this many seconds after climax before dispatching the batch.
    int ClimaxDebounceSeconds() const;

    /// When true, adds a dedicated prompt cue for internal climaxes (different for male and female).
    bool EnableInternalClimaxPromptCue() const;

    /// When true, adds action-specific physical impact cues during sex based on Body Language part sizes.
    bool EnableBodyPartSizeCues() const;

    /// Wait this many seconds after speed changes before dispatching the change.
    int SpeedChangeDebounceSeconds() const;

    /// When true, the confirmation modal is shown even for aggressive/dom intent actions.
    /// When false, aggressive intent skips the modal and auto-accepts.
    bool ShowConfirmationModalForAggressiveIntent() const;

    /// When true, the confirmation modal is shown even when the player is not a
    /// participant in the scene (NPC-only scenes). When false, such scenes auto-accept.
    bool ShowConfirmationModalWithNoPlayer() const;

    // -------------------------------------------------------------------------
    // Action Confirmations
    // -------------------------------------------------------------------------
    // Per-action toggles. When false, the confirmation modal is skipped for that
    // action and it auto-accepts (returns code 0) as if the player approved it.

    bool ConfirmStartNewSex() const;
    bool ConfirmJoinOngoingSex() const;
    bool ConfirmInviteToYourSex() const;
    bool ConfirmChangeSexScenePosition() const;
    bool ConfirmChangeSexSceneIntent() const;
    bool ConfirmChangeSexScenePace() const;
    bool ConfirmStopSex() const;
    bool ConfirmStartCareScene() const;
    bool ConfirmStartDance() const;
    bool ConfirmChangeDance() const;
    bool ConfirmStartVampireBite() const;
    bool ConfirmChangeVampireBite() const;
    bool ConfirmEscalateToSex() const;

    /// Player dance duration in seconds (0 = unlimited / open-ended).
    int DanceDuration() const;

    /// NPC-only dance duration in seconds (always finite: 15..600, default 120).
    int DanceNpcDurationSeconds() const;

    /// Comma-separated OStim scene tags / action names required for Dance threads (default "ballroom").
    std::string DanceRequiredTags() const;

    /// Comma-separated OStim scene tags / action names excluded from Dance threads.
    std::string DanceExcludedTags() const;

    /// When true, passes OStim's NoUndressing flag on Dance threads.
    bool DanceNoUndressing() const;

    /// When true, navigating to a non-matching animation in a Dance thread bounces back with a toast.
    bool DanceRestrictNavigation() const;

    /// When true, OStimNet considers aggressive intent when selecting scenes.
    bool EnableAggressiveIntent() const;

    // -------------------------------------------------------------------------
    // Pullout Mechanics
    // -------------------------------------------------------------------------

    /// When true, automated pullout evaluation and climax stalling are enabled.
    bool PulloutEnabled() const;

    /// Excitement threshold (0-100) of the vaginal giver at which climax is stalled.
    float PulloutExcitementThreshold() const;

    /// Seconds to wait for actor's dialogue and PulloutDecision action call before fallback to LLM evaluation.
    float PulloutEvalTimeoutSeconds() const;

    /// When true, fires a sensory cue (ostimnet_partner_near_edge) at threshold.
    bool PulloutNarrateCue() const;

    /// Scene intents that disallow pullout mechanics ("none", "aggressive", "aggressive_dom").
    std::string PulloutProhibitedIntents() const;

    // -------------------------------------------------------------------------
    // Afterglow (Post-Climax Transition)
    // -------------------------------------------------------------------------

    bool AfterglowEnabled() const;
    bool AfterglowOnMaleClimax() const;
    bool AfterglowOnFemaleClimax() const;
    bool AfterglowOnPlayerClimax() const;
    bool AfterglowOnAllClimax() const;
    bool AfterglowConfirmPlayerThread() const;
    int  AfterglowDelaySeconds() const;
    int  AfterglowNpcDurationSeconds() const;
    bool AfterglowAllowRomantic() const;
    bool AfterglowAllowLustful() const;
    bool AfterglowAllowTransactional() const;
    bool AfterglowAllowDom() const;
    bool AfterglowAllowAggressive() const;

    // -------------------------------------------------------------------------
    // Controls
    // -------------------------------------------------------------------------

    /// When true, all NPC comments are muted (events are still logged, but skipTrigger is set to true).
    bool IsMuted() const;

    /// VK code for the toggle-mute hotkey. 0 means not configured.
    int ToggleMuteHotkey() const;

    /// VK code for the manual player scene advance hotkey. 0 means not configured.
    int AdvancePlayerSceneHotkey() const;

    /// Toggles the session-level mute override based on the current effective mute state.
    /// Persists until ResetMuteOverride() is called (e.g., on game reload).
    void ToggleMuteSession();

    /// Explicitly sets the session-level mute override.
    void SetMutedSession(bool muted);

    /// Clears the session-level mute override so IsMuted() falls back to the config value.
    void ResetMuteOverride();

    /// Clears any session mute override and applies config defaults (log level, etc.). Call on every game/new-game load.
    void InitFromConfig();

    /// Reads tton.settings.logLevel from config and applies it to the spdlog default logger.
    /// Safe to call at any time after SkyrimNet API is connected.
    void ApplyLogLevel() const;

    // -------------------------------------------------------------------------
    // Location Scan
    // -------------------------------------------------------------------------

    /// When true, OStimNet scans nearby NPCs for willing participants after
    /// every location change and fires ostimnet_location_scan_result.
    bool LocationScanEnabled() const;

    /// Player selection mode in location scan evaluation ("regular", "reduced", "never").
    std::string LocationScanPlayerSelectionChance() const;

    /// Seconds to wait after a loading screen closes before running the scan.
    /// Allows time for NPCs to fully spawn and AI to initialise.
    int LocationScanDelay() const;

    /// Minimum seconds that must pass between two automatic location scans.
    /// A value of 0 disables the cooldown.
    int LocationScanCooldown() const;

    // Location type filters — each controls whether the scan runs when the
    // player is in that category of location.
    bool LocationScanInSettlements() const;  // towns, cities, settlements
    bool LocationScanInInns() const;
    bool LocationScanInGuilds() const;
    bool LocationScanInPlayerHomes() const;  // LocTypePlayerHouse
    bool LocationScanInDwellings() const;   // LocTypeDwelling or LocTypeHouse
    bool LocationScanInDungeons() const;
    bool LocationScanInOther() const;  // unrecognised / no location

    /// When true, location scans only run and start scenes when a bed is present
    /// nearby, restricting scenes to beds only.
    bool LocationScanStartOnlyInBeds() const;

    /// VK code for the manual location-scan hotkey. 0 means not configured.
    int LocationScanHotkey() const;

    // -------------------------------------------------------------------------
    // Nearby Actors
    // -------------------------------------------------------------------------

    /// Search radius in game units used by get_nearby_actors_in_ostim and
    /// get_nearby_actors_not_in_ostim decorators.
    /// Default: 2000 units (≈ 28 m in Skyrim scale).
    float NearbyActorsRadius() const;

    /// When true, GetNearbyActors only returns humanoid actors (with ActorTypeNPC keyword).
    /// When false, non-humanoid actors (animals, creatures) are also included.
    bool NearbyActorsHumanoidOnly() const;

    // -------------------------------------------------------------------------
    // Game Master
    // -------------------------------------------------------------------------

    /// SkyrimNet LLM variant used for Game Master evaluations.
    std::string GmLlmVariant() const;

    /// SkyrimNet fast LLM variant used for plain-text scene transition diffs and encounter summaries.
    std::string FastLlmVariant() const;

    /// SkyrimNet LLM variant used to generate semantic RAG scene search queries (defaults to "meta").
    std::string RagQueryLlmVariant() const;

    /// When true, OStimNet uses SkyrimNet's typed Jev Decisions API (prompts/decisions/*)
    /// for evaluations instead of regular Game Master chat prompts, with automatic fallback.
    bool UseDecisions() const;

    bool ScheduledEvalPlayerThread() const;
    bool ScheduledEvalNpcThreads() const;
    int ScheduledEvalIntervalSeconds() const;
    float ProximityPauseRadius() const;

    // -------------------------------------------------------------------------
    // Undressing
    // -------------------------------------------------------------------------

    /// When false the Undressing phase is skipped for threads that include the player.
    bool EnableUndressingPlayer() const;

    /// When false the Undressing phase is skipped for NPC-only threads.
    bool EnableUndressingNpc() const;

    /// Undressing approach for player threads ("OStim", "OARE", "OSA", "OSAFirstFast").
    std::string UndressingApproachPlayer() const;

    /// Undressing approach for NPC-only threads.
    std::string UndressingApproachNpc() const;

    // -------------------------------------------------------------------------
    // External scenes
    // -------------------------------------------------------------------------

    /// When true, external player threads prompt the player for intent and actor roles.
    bool ExternalScenesPlayerThread() const;

    /// When true, external NPC-only threads prompt the player for intent and actor roles.
    bool ExternalScenesNpcThreads() const;

private:
    std::optional<bool> m_muteOverride;
    std::unordered_map<std::string, std::string> m_defaults;

    // Parses manifest.yaml and populates m_defaults.
    void LoadManifestDefaults();

    // Returns GetPluginConfigValue(path), using m_defaults as the fallback
    // (falls back to hardcodedFallback only if the path isn't in m_defaults).
    std::string GetValue(const char* path, const char* hardcodedFallback) const;
};

}  // namespace OStimNet
