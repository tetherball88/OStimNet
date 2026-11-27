# LLM Evaluations

OStimNet relies heavily on SkyrimNet's LLM to evaluate situations and make decisions. These evaluations happen at various stages, from the moment an action is considered (Action Parameters) to specialized pre-scene and mid-scene custom evaluations.

---

## 1. Action Parameter Evaluations

When the LLM decides to perform an OStimNet action, it must evaluate and provide dynamic parameters required by that action. These are defined in the action YAML configurations.

### `intent` Parameter
Evaluated during actions like `StartNewSex` and `ChangeSexSceneIntent`. The LLM considers the actors' relationships, recent events, and the situation to determine the narrative dynamic (e.g., romantic, lustful, transactional, dom, aggressive). For start actions, it must also provide justification and a participant list.

### `targetActors` Parameter
Evaluated during actions like `InviteToYourSex`. The LLM scans the surroundings and selects which specific nearby NPC(s) would make sense to invite based on the ongoing scene and relationship dynamics.

### `speed` Parameter
Evaluated during `ChangeSexScenePace`. The LLM decides whether to "increase" or "decrease" the pace based on the narrative intensity of the ongoing encounter.

---

## 2. Custom Game Master Evaluations

Once an action is initiated or an event occurs, OStimNet's Game Master takes over. The Game Master uses a set of specialized custom prompts (located in `SKSE/Plugins/SkyrimNet/external/tetherball88.ostimnet/prompts/ostimnet_evaluations`) to manage the granular details of the encounter.

### Pre-Start Sexual Evaluation (`ostimnet_evaluate_prestart_sexual`)
When a sexual scene is initiated by an AI action (e.g. `StartNewSex`), this evaluation runs before the scene actually begins.
- **Intent & Furniture:** Determines the encounter intent and nearby furniture (or open floor).
- **Willingness Filter:** Checks if all proposed actors are truly willing given the determined intent and their personality profiles.
- **Role Assignment & Undressing:** Divides the willing participants into `mainActors` and `secondaryActors` based on the intent's dynamic (e.g. initiators vs responders, dominant vs submissive) and decides whether to begin with an undressing sequence. The initial animation itself is selected via semantic RAG search.

### External Sexual Thread Evaluation (`ostimnet_evaluate_external_sexual_thread`)
Runs when a sexual scene is started by an external source (another mod, or the player directly through OStim), rather than by the AI. 
- **No Willingness Check:** The scene is already happening, so consent/willingness is bypassed.
- **Intent Inference:** The AI reads the situation and infers what the intent of this ongoing scene *must* be.
- **Role Assignment:** It assigns `mainActors` and `secondaryActors` to properly track the scene moving forward.
- **Manual Setup Alternative:** If [External Scenes](Config.md#external-scenes) manual setup is enabled in settings, this automatic evaluation can be bypassed in favor of an interactive in-game menu where the player directly configures the intent and actor roles.

### Pullout Decision Evaluation (`ostimnet_evaluate_pullout_decision`)
Used as an automated fallback when the receiving partner in a vaginal intercourse scene does not manually execute the [PulloutDecision](Actions.md#pulloutdecision) action within the configured decision timeout.
- **Contextual Decision:** Evaluates the receiving partner's personality, relationship with the giver, and cycle/pregnancy risk (integrating with Fertility Mode if installed).
- **Decision Outcome:** Chooses whether to request pulling out (`request_pullout`), allow finishing inside (`allow_finish_inside`), or leave it to passion (`doesnt_care`), allowing OStim Navigator to find an appropriate finishing animation or release the climax stall.

### Location Scan Evaluation (`ostimnet_scan_location`)
Used by the [Location Scan](./Config.md#location-scan) feature when the player enters a new area [or using hotkey](./Config.md#location-scan-hotkey).
- **Organic Encounters:** Evaluates all nearby NPCs to see if a plausible intimate encounter would organically occur right now, without any direct initiation.
- **Comprehensive Setup:** Determines intent, participants, roles, and furniture (with the starting animation selected via RAG).
- **Priority:** Prioritizes NPC life. The player is evaluated equally alongside other NPCs, not automatically included unless an NPC has a genuine reason to pursue them.

### Semantic RAG Scene Selection & Reranking (`ostimnet_generate_scene_query` + `ostimnet_rerank_scene_candidates`)
Used for initial starts, mid-scene changes (`ChangeSexScene`), scheduled [AI Scene Advancement](./Config.md#ai-scene-advancement), post-undress transitions, care scenes, and post-climax afterglow.
- **Stage 1 (Vector Recall):** Generates a concise pose-by-pose query from recent dialogue, NPC thoughts, ongoing scene, and transition goal, embeds it via SkyrimNet, and retrieves the Top-K actor/anatomy/furniture/intent-compatible candidates from OStim Navigator's ABTT-centered embedding index.
- **Stage 2 (Jev Reranking):** Evaluates those Top-K candidate descriptions directly against the real recent dialogue, NPC thoughts, and transition goal via Jev Decisions to pick the closest animation without hardcoded keyword rules or phase locks.

### Invite to Sex Evaluation (`ostimnet_evaluate_invite_to_sex`)
Runs when an actor in an ongoing scene invites bystanders to join (`InviteToYourSex`).
- **Bystander Willingness:** Evaluates whether the invited bystanders are willing to join the specific dynamic of the current scene.
- **Role Integration:** Determines what roles the new participants will take upon joining.

### Join Ongoing Sex Evaluation (`ostimnet_evaluate_join_ongoing_sex`)
Runs when a bystander attempts to join an ongoing scene on their own (`JoinOngoingSex`).
- **Mutual Consent:** Evaluates if the bystander wants to join, and crucially, if the current participants are willing to let them join.

### Non-Sexual Scene Evaluation (`ostimnet_evaluate_nonsexual_scene`)
Used for care scenes initiated by `StartCareScene` (hugging, kissing).
- **Intent & Willingness:** Evaluates intent (`platonic`, `romantic`, `lustful`, or `transactional`) and participant willingness based on the corresponding intent rules.
- **Role Assignment:** Assigns `initiator`/`responder` roles for `platonic`, `romantic`, and `lustful`, or `service recipient`/`service provider` roles for `transactional`, without selecting complex sexual positions.

---

These evaluations work together to ensure that every encounter feels narratively grounded, respects character boundaries, and progresses naturally over time.
