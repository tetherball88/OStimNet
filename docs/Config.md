# Configuration

All settings live in the SkyrimNet mod menu under the **OStimNet** plugin.

---

## General

### Use custom descriptions (default: on)

OStimNet can describe what's happening in a scene in two ways. **Custom descriptions** are hand-authored and generally read more naturally, but use fixed pronouns and anatomy terms — so a strap-on will always be called a penis, for example. **Auto-generated descriptions** are produced by OStim Navigator using OStim's scene tags and actions. They as precise as scenes author made them. They usually less accurate or miss some details but more suitable for player who uses non regular setup like futa, female actors in male roles or don't want **custom descriptions**'s pronounces.

### Force slow start (default: off)

When enabled, the first sexual animation of a new encounter (including the first animation after undressing) excludes vaginal and anal intercourse, preferring foreplay instead. If no foreplay animations exist for the current actor/furniture setup, it falls back to oral (still avoiding intercourse), and only falls back to any compatible scene if neither exists. Does not restrict mid-scene transitions or joining an ongoing scene.

### Care scene duration (seconds) (default: 20s)

How long a non-sexual care scene (a hug, a kiss) lasts before it ends automatically. The default is 20 seconds. This only applies to scenes started by the [StartCareScene](Actions.md#startcarescene) action — the LLM doesn't manually end them.

### OStim scene change debounce (seconds) (default: 2s)

OStimNet waits a short moment before reacting to rapid events so it doesn't fire a dozen eventes in a row when someone changes positions twice in quick succession. 2s work well in practice. Raise them if you're seeing comment spam; lower them if reactions feel sluggish.

### Climax debounce (seconds) (default: 2s)

OStim can fire multiple climax events in a row. If multiple climax events happened in this 2 seconds they all we be fired as single SkyrimNet event describing everyone climax details. OStimNet waits this long before reacting to another climax event. The default of 2 seconds works well in practice. Raise it if you're seeing comment spam; lower it if reactions feel sluggish.

### Speed change debounce (seconds) (default: 5s)

OStim can fire multiple speed change events in a row. OStimNet waits this long before reacting to another speed change event. The default of 5 seconds works well in practice. Raise it if you're seeing comment spam; lower it if reactions feel sluggish.

### Game Master LLM variant (default: `gamemaster_evaluation`)

Which AI profile the Game Master uses when running chat-based evaluations. The default (`gamemaster_evaluation`) is tuned for scene decisions. Only change this if you have a specific reason — for example, using a lighter model for performance. Keep in mind it requires capable models of processing complex prompts.

### RAG scene query LLM variant (default: `meta`)

Which LLM variant generates concise natural-language search queries for semantic RAG animation matching. `meta` is recommended for 1–2 actor scenes; for 3+ actor group scenes, `meta` automatically promotes to the Fast LLM variant (e.g. `gamemaster_evaluation`) so SkyrimNet's 100-token `meta` cap never truncates multi-actor queries.

### Use Jev Decisions for evaluations (default: on)

When enabled, OStimNet uses SkyrimNet's fast typed Decisions API (Jev) and templates under `prompts/decisions/` for scene evaluations and Stage-2 RAG candidate reranking, with automatic fallback when no decisions route is configured.

### Nearby actors scan radius (default: 2000 units)

When an NPC considers starting a scene, OStimNet scans for potential partners within this distance. The default (2000 units, roughly 28 metres) covers most indoor spaces comfortably. Increase it if NPCs in large open areas seem to ignore each other; decrease it if you want scenes to only happen between NPCs who are physically close.

### Proximity pause radius (default: 200 units)

With OStimNet you have 2 ways to advance npc scenes. Vanilla OStim auto-mode, where scenes change on a timer, or scheduled [AI Scene Advancement](#ai-scene-advancement). This setting pauses automatic scene advancement when the player is within a certain distance from any NPC in the scene so you can engage without being interrupted. Set it to 0 to never pause scenes. 1 game unit ≈ 14.3 mm. Default 200 ≈ 2.8 m.

---

## Hot Keys

### Toggle mute

A hotkey to silence all NPC comments mid-session. Useful if you want a quiet moment without changing the permanent setting. It resets when you reload the game, so your saved **Mute comments** preference is restored.

### Location scan hotkey

Manually fires a location participant scan at any time. Handy if you fast-travelled somewhere and the automatic scan already fired before the NPCs you wanted were in range. Manual scans always bypass the cooldown.

### Advance player scene hotkey

Manually triggers the Game Master LLM to evaluate and advance the player's active scene immediately, without waiting for the scheduled advancement timer or an NPC action.

---

## Intents

Scenes and threads in OStim can carry an intent tag — romantic, lustful, transactional, dom, or aggressive — which reflects the dynamic of the animation. OStimNet uses this to pick animations that match the mood of the encounter.

### OStim scenes intent rule (default: on)

When this is on (the default), OStimNet only picks animations that make sense for the chosen intent. A romantic encounter won't pull a rough dom animation; an aggressive scene won't default to gentle lovemaking. The matching is intentionally permissive — romantic allows lustful scenes, transactional allows romantic ones — so you still get variety without jarring mismatches. Turn this off only if you want completely random animation selection regardless of context.

### Enable aggressive intent (default: off)

When enabled, the LLM can start or shift a scene to an aggressive dynamic — for example, if an NPC's personality and the current situation make a non-consensual encounter narratively plausible. **Disable this if you don't want any aggressive scenes under any circumstances.** It acts as a hard block regardless of what the LLM decides.

---

## Comments

### Comments prioritize nearest thread

When multiple scenes are running at once (e.g. the player's scene and a nearby NPC scene), this makes OStimNet prefer the closest scene to the player when deciding who speaks. The player's own scene always wins outright. Without this, whichever scene fires an event first claims the comment slot, which can leave your scene silent while a distant NPC pair chatters away.

### Comment gender priority(0 - always male, 100 - alway female) (default: 50)

When choosing which actor in a scene delivers a comment, this sets how often the female actor is picked over the male. The default 50 is a coin flip. Set it toward 100 if you want women to speak more often, toward 0 for men. Climax comments ignore this setting and use their own smarter logic (who climaxed hardest, who was the target, etc.).

### Mute comments (default: off)

Turns off all NPC scene commentary. It is permanent setting carried over between reloads. Can also be toggled in-game with the mute hotkey without touching this setting permanently.

### Internal climax prompt cue (default: on)

When enabled, includes a conception & pregnancy awareness reminder during active vaginal intercourse scenes, with distinct behavioral guidance for male (fathering/impregnating) and female (conceiving/becoming pregnant) participants. Automatically omitted during non-vaginal acts (foreplay, handjobs, oral, anal, solo).

---

## Spectators

When a scene starts, OStimNet can make nearby NPCs discover and react to it — a jealous spouse walking in, a lover who wasn't expecting this, a stranger who happens to be nearby. See [Spectators.md](Spectators.md) for a full breakdown of how it works.

### Enable spectators (default: on)

Master switch. Turn this off if you want scenes to be entirely private with no automatic interruptions from other NPCs.

### Spectator scan interval (seconds) (default: 5s)

How often OStimNet checks for new potential spectators while a scene is active. Lower values mean a jealous NPC finds out sooner; higher values mean more breathing room before anyone notices. The default of 5 seconds is a reasonable balance.

### Spectator scan radius (default: 3000 units)

How far away a potential spectator can be and still be detected. The default (roughly 43 metres) covers most dungeon rooms and inn interiors. Reduce it if you want only NPCs in the immediate area to notice. 1 game unit ≈ 14.3 mm. Default 3000 ≈ 43 m.

---

## Actions

See [Actions.md](Actions.md) for a full list of what actions the LLM can take.

### Actions cooldown (seconds) (default: 20s)

After an NPC takes an action — say, changing the scene or inviting someone to join — they can't take that same action again for this many seconds. This prevents an NPC from spamming the same move over and over. The default of 20 seconds gives time for the scene to settle before the AI reconsiders. If your LLM or TTS takes longer to produce dialogue increase this cooldown.

### Actions decline cooldown (seconds) (default: 40s)

When you decline an NPC's proposed action, a longer cooldown applies specifically to that NPC for that action. Setting this higher than the normal cooldown makes a refusal feel meaningful — the NPC backs off properly rather than immediately trying again. Default is 40 seconds.

---

## Action Confirmations

OStimNet can show a popup before any NPC-initiated action takes effect, letting you accept, cancel, or decline and explain why. The confirmation system has three independent gates — **all must be open** for a modal to appear:

1. **Per-action toggle** — is this specific action type set to show a modal?
2. **NPC-only gate** — if the player isn't in the scene, is the NPC-only modal enabled?
3. **Aggressive-intent gate** — if the action carries aggressive intent, is the aggressive modal enabled?

If any gate is closed the action auto-accepts silently (return code 0). This means you can, for example, always skip confirmations for position changes while keeping them for new encounters.

### Confirmation modal for NPC-only scenes (default: off)

When NPCs start a scene among themselves (no player involved), this controls whether you get a confirmation popup first. Off by default — NPC scenes just happen. Turn it on if you want the ability to veto NPC scenes before they start. Only applies to action types that also have their individual confirmation toggle enabled.

### Show confirmation modal for actions with aggressive intent (default: off)

If aggressive intent is enabled and an NPC takes an aggressive action, by default no confirmation modal appears. Enable this to get a popup for aggressive actions too, giving you a chance to refuse even if the LLM decided it made sense. Only applies to action types that also have their individual confirmation toggle enabled.

### Confirm: Start new sex (default: on)

Whether to show a confirmation modal when an NPC initiates a new sexual encounter with the player. Covers the pre-evaluation check (before participant roles are assigned) and the post-evaluation check (after the LLM may have adjusted the actor list). Disable to let new encounters begin without any prompt.

### Confirm: Join ongoing sex (default: on)

Whether to show a confirmation modal when an NPC wants to join a scene the player is already in. Disable if you're happy for other NPCs to join without asking.

### Confirm: Invite to your sex (default: on)

Whether to show a confirmation modal when an NPC in your current scene wants to invite additional actors. Disable to let the scene grow without prompting you.

### Confirm: Change sex scene position (default: on)

Whether to show a confirmation modal when an NPC wants to switch to a different position or activity mid-scene. Disable if you want scene changes to happen automatically without interruption.

### Confirm: Change sex scene intent (default: on)

Whether to show a confirmation modal when an NPC wants to change the intent of the current encounter (e.g. shifting from romantic to lustful). Disable to allow intent shifts without prompting.

### Confirm: Change sex scene pace (default: on)

Whether to show a confirmation modal when an NPC wants to change the pace of the scene. Disable to let pace changes happen silently.

### Confirm: Stop sex (default: on)

Whether to show a confirmation modal when an NPC wants to end the current sexual encounter. Disable to allow NPCs to stop scenes without asking first.

### Confirm: Start care scene (default: on)

Whether to show a confirmation modal when an NPC wants to start a non-sexual care scene (a hug, a kiss, comfort) with the player. Disable to let care scenes begin without prompting.

---

## Location Scan

Every time you pass through a loading screen into a new area, OStimNet can scan the surroundings and ask the LLM whether any NPCs nearby are likely candidates for an intimate scene. This is what drives "organic" encounters where NPCs approach you or each other shortly after you arrive somewhere.

### Enable location scan (default: on)

Master switch. Disable if you only want scenes to start through direct NPC actions, not from automatic location-entry suggestions.

### Player selection mode (default: reduced)

Controls how the player character is evaluated during location scans:
- **`regular`**: Player is treated as a regular candidate alongside NPCs.
- **`reduced`**: NPC selection chances are elevated over the player. The player is only selected if an NPC has explicit/overwhelming justification (e.g. spouse/lover) and no valid NPC-NPC scene can be formed.
- **`never`**: Player character is strictly excluded from being selected as a candidate in location scans.

### Location scan delay (seconds) (default: 8s)

After the loading screen closes, OStimNet waits this many seconds before scanning. This exists because NPCs take a moment to fully spawn and settle into their routines — scanning too early can miss half the room. Increase it (up to 60s) if you're on a slow machine or in a heavily scripted area where NPCs are late to load.

### Location scan cooldown (seconds) (default: 120s)

Minimum time between automatic scans. Prevents every loading screen from producing a suggestion. The default of 120 seconds (2 minutes) means back-to-back fast travel won't spam you with scene prompts. Set it to 0 to remove the cooldown entirely, or raise it if suggestions feel too frequent.

### Location type filters

Controls which types of locations trigger a scan at all. By default, towns, cities, inns, guilds, and unnamed locations are enabled; dungeons are disabled. Enabling dungeons means OStimNet will also scan for willing participants when you enter a dungeon, which can make for interesting encounters but may feel tonally out of place depending on your playstyle.

#### Scan in settlements (default: on)

Should scans fire in towns and cities. This includes any location with a settlement keyword, including villages, towns, and cities.

#### Scan in inns (default: on)

Should scans fire in inns, taverns. This includes any location with an inn keyword.

#### Scan in guilds (default: on)

Should scans fire in guild halls. This includes any location with a guild keyword.

#### Scan in player homes (default: on)

Should scans fire in the player's own home. This includes any location with the `LocTypePlayerHouse` keyword — Breezehome, Honeyside, Hjerim, etc.

#### Scan in dwellings (default: on)

Should scans fire in generic dwellings and houses. This includes any location with a `LocTypeDwelling` or `LocTypeHouse` keyword — NPC homes, farmhouses, and other residential interiors that aren't inns or player-owned.

#### Scan in dungeons (default: off)

Should scans fire in dungeons. This includes any location with a dungeon keyword.

#### Scan in other locations (default: on)

Should scans fire in locations that do not match any recognized type or have no named location.

---

## AI Scene Advancement

Normally, OStim auto-mode changes scenes on a timer, or an NPC triggers [ChangeSexScene](Actions.md#changesexscene) from dialogue. AI Scene Advancement is an alternative: OStimNet disables OStim's random auto-mode and semantically selects the next animation via RAG every N seconds based on the ongoing scene, intent, and recent dialogue.

### Player thread (default: off)

Whether automatic advancement applies to scenes the player is in. Off by default — most players prefer control over their own scene. Enable it if you want the scene to evolve on its own without any input.

### NPC threads (default: on)

Whether automatic advancement applies to NPC-only scenes. On by default. This makes NPC scenes feel alive and progressing naturally even when the player isn't paying attention.

### Interval (seconds) (default: 60s)

How many seconds between each automatic advancement. The default of 60 seconds gives scenes time to breathe. Lower it (minimum 10s) for faster-paced scenes; raise it (up to 600s) if you want long stretches on the same position before anything changes.

---

## Undressing

### Enable undressing(player thread) (default: on)

Enable dedicated undressing sequence before sexual contact in player threads.

### Enable undressing(npc thread) (default: on)

Enable dedicated undressing sequence before sexual contact in NPC threads.

### Undressing approach(player thread) (default: OStim)

Select the undressing approach to use in player thread.
- **OStim**: Default undressing approach, second actor undresses themself, second actor undresses first.
- **OARE**: Normal undressing speed, second actor mostly undresses themself, first actor helps with top cloth. Second actor undresses first.
- **OSA**: Slowest undressing, first actor helps second actor to undress all parts of clothing. Second actor helps first actor to undress all parts of clothing. First actor undresses first.
- **OSAFirstFast**: Faster than OSA undressing, first actor helps second actor to undress all parts of clothing. Second actor helps first actor to undress fast.

### Undressing approach(npc thread) (default: OStim)

Select the undressing approach to use in npc-npc thread.
- **OStim**: Default undressing approach, second actor undresses themself, second actor undresses first.
- **OARE**: Normal undressing speed, second actor mostly undresses themself, first actor helps with top cloth. Second actor undresses first.
- **OSA**: Slowest undressing, first actor helps second actor to undress all parts of clothing. Second actor helps first actor to undress all parts of clothing. First actor undresses first.
- **OSAFirstFast**: Faster than OSA undressing, first actor helps second actor to undress all parts of clothing. Second actor helps first actor to undress fast.

---

## Pullout Mechanics

OStimNet can monitor vaginal intercourse scenes and stall climax when the giving partner is about to finish, allowing the partner to react, converse, and decide whether to request pulling out or allow finishing inside. When pulling out is chosen, OStim Navigator finds an appropriate non-vaginal climax scene (such as a handjob, boobjob, male masturbation, or cum-on animation) matching the current actor poses.

### Enable pullout mechanics (default: on)

Turns the automated pullout evaluation and climax stalling system on or off. When enabled, OStimNet synchronizes with OStim's native pullout configuration by disabling conflicting native random pullout chances (`autoModePulloutChance`). When disabled, native OStim behavior is restored.

### Pullout excitement threshold (default: 85)

The excitement level (0–100) of the vaginal giver at which climax is stalled to evaluate pullout. The default of 85 gives enough time for a verbal exchange and decision before orgasm.

### Pullout actor decision timeout (seconds) (default: 25s)

How many seconds OStimNet waits for the receiving actor to respond to the near-edge sensory prompt and execute the `PulloutDecision` action before falling back to an automated LLM evaluation.

### Sensory narration cue at threshold (default: on)

When enabled, dispatches an `ostimnet_partner_near_edge` sensory event to SkyrimNet when the giver's excitement crosses the threshold. This alerts the partner that climax is imminent and prompts an immediate in-character dialogue reaction.

### Prohibited intents (default: `aggressive_dom`)

Controls which scene intents disallow pullout mechanics:
- **`none`**: Pullout mechanics are permitted across all scene intents.
- **`aggressive`**: Pullout is disallowed in aggressive scenes.
- **`aggressive_dom`** (default): Pullout is disallowed in both aggressive and dominant scenes.

---

## External Scenes

Controls how OStimNet handles OStim scenes that were started outside of OStimNet (e.g. manually through the OStim UI, hotkeys, or third-party mods). Normally, OStimNet runs an automated retroactive LLM evaluation to determine intent and actor roles. These settings allow you to intercept those scenes and configure them manually via an in-game menu.

### Player thread (default: off)

When enabled, starting an external scene that includes the player character opens an interactive **Magelight UI** modal to manually configure the scene:
- Choose whether the scene is **Sexual** or **Non-Sexual**.
- Select the scene **Intent** (Romantic, Lustful, Transactional, Dom, Aggressive, or "Let AI decide").
- Select which participants are **Main Actors** (initiators/dominants) and **Secondary Actors** (responders/submissives).
- Option to cancel setup and cleanly discard the pending thread.

When disabled (default), external scenes with the player are evaluated automatically by the Game Master LLM.

### NPC threads (default: off)

When enabled, prompts the player with the same manual configuration menu when an external NPC-only scene starts. Off by default so background NPC scenes continue uninterrupted.
