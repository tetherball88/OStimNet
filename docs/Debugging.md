# 🛠️ Debugging & Debug Console Command

When something goes wrong in **OStimNet** (a scene fails to start, an NPC doesn't react, RAG picks an unexpected position, or a modal gets stuck), you don't need to hunt through folders for logs by hand. OStimNet includes a built-in in-game console command that collects all relevant logs, safe configs, and a live diagnostic snapshot into a single `.zip` archive ready to share.

---

## 🚀 Quick Start (Reporting a Bug)

1. *(Recommended)* If you can reproduce the issue, set **Log Level** to `debug` under **SkyrimNet Settings → Plugins → OStimNet** (see [Configuration Settings](Config.md)) before reproducing it.
2. As soon as the issue happens—**before closing or restarting Skyrim**—open the in-game console (`~`).
3. Type one of the following commands and press **Enter**:
   ```text
   ostimnet debug
   ```
   Or include a short note describing what happened:
   ```text
   ostimnet debug "Serana froze after climax"
   ```
   *(You can also use the shorter alias `ostimnetdebug` or `ostimnetdebug "note"`.)*
4. OStimNet prints the exact `.zip` path in the console **and automatically copies it to your Windows clipboard**.
5. Open Discord / GitHub / Nexus or Windows File Explorer, press **Ctrl+V** to locate or attach the `.zip`, and send it with your bug report.

---

## 💻 Console Commands Reference

| Command | Description |
|---|---|
| `ostimnet debug [note]` | Flushes `OStimNet.log`, captures live runtime diagnostics, bundles all relevant logs and safe configs into a `.zip`, prints the archive path, and copies the path to the clipboard. Optional `note` is written into `diagnostics/diagnostics.txt`. |
| `ostimnetdebug [note]` | Short alias for `ostimnet debug [note]`. |
| `ostimnet status` | Prints a concise live health summary directly to the console (OStimNet/Skyrim versions, OStim/OStimNavigator/SkyrimNet/Magelight API readiness, RAG status, active modal, and tracked threads). |
| `ostimnet help` | Displays command usage in the console. *(Running bare `ostimnet` also shows help.)* |

### Example Console Output

```text
========================================================================
[OStimNet] Debug bundle created in 84 ms (18 files, 2.41 MB -> 312.6 KB):
  C:\Users\YourName\Documents\My Games\Skyrim Special Edition\SKSE\OStimNet_Debug\OStimNet_Debug_2026-11-30_14-22-05.zip
[OStimNet] Path copied to clipboard! Paste into File Explorer or Discord to share.
========================================================================
```

---

## 📁 Where Archives Are Saved

Archives are saved directly to your real Documents folder (outside MO2's virtual Overwrite directory, so they are always easy to find):

```text
Documents\My Games\<Skyrim Edition>\SKSE\OStimNet_Debug\OStimNet_Debug_YYYY-MM-DD_HH-MM-SS.zip
```

`<Skyrim Edition>` is resolved automatically via SKSE (`Skyrim Special Edition`, `Skyrim Special Edition GOG`, or `Skyrim VR`).

---

## 📦 What's Inside the Debug `.zip`

All files are read in-process with Windows shared-read access (safe while Skyrim is actively writing to logs) and compressed with standard DEFLATE. Missing optional files are simply skipped and noted in `bundle_manifest.txt`.

### 1. Core & Supporting Logs (`logs/`)

| File | Tail Cap | Purpose |
|---|---|---|
| `logs/OStimNet.log` | 16 MB | OStimNet SKSE plugin log (flushed right before reading so the latest lines are included). |
| `logs/OStim.log` | 16 MB | OStim Standalone thread, scene, and alignment log. |
| `logs/OStimNavigator.log` | 16 MB | OStim Navigator scene database, RAG embedding index, and description builder log. |
| `logs/SkyrimNet.log` | 12 MB | SkyrimNet core framework, action, trigger, and decorator log. |
| `logs/Magelight.log` | 8 MB | Magelight UI host/frontend log (critical for debugging missing or stuck confirmation/setup modals). |
| `logs/skse64.log` *(or `sksevr.log`)* | 4 MB | SKSE loader report showing exact loaded DLLs, versions, and load failures. |
| `logs/BodyLanguage.log` | 4 MB | Optional soft-dependency log for body-part size cues (included if present). |
| `logs/Papyrus.0.log` | 8 MB | Active Papyrus script log if Papyrus logging is enabled in `Skyrim.ini`. |

### 2. SkyrimNet LLM & Conversation Logs (`skyrimnet_logs/`)

| File | Tail Cap | Purpose |
|---|---|---|
| `skyrimnet_logs/openrouter_input.log` | 4 MB | Recent rendered prompts sent to the LLM (shows decorators, Jev decisions, RAG queries, and actions). |
| `skyrimnet_logs/openrouter_output.log` | 4 MB | Recent raw LLM responses returned to SkyrimNet/OStimNet. |
| `skyrimnet_logs/conversation_log.log` | 2 MB | Recent in-game dialogue and internal thoughts leading up to the issue. |

> **Size Management:** If any single log exceeds its cap above, only the most recent portion (aligned cleanly to a line break) is included with a truncation header at the top. This keeps the final `.zip` compact and well under Discord's attachment limit.

### 3. Safe Non-Secret Configs (`config/`)

- `config/ostimnet_settings.yaml` — User overrides for OStimNet settings.
- `config/OStimNavigator.ini` — OStim Navigator hotkey and log-level configuration.
- `config/skyrimnet_content_registry.json` — Shows whether `tetherball88.ostimnet` and `tetherball88.ostimnavigator` are enabled, their priority order, and any pinned/disabled items.
- `config/skyrimnet_events.yaml` — SkyrimNet event enable/disable settings.
- `config/ostim_ui_settings.json` — OStim UI settings.

### 4. Live Diagnostic Snapshot (`diagnostics/` & Root)

- `diagnostics/diagnostics.txt` — Generated live from in-memory game state:
  - Timestamp, optional user note, Skyrim runtime version (`SE`/`AE`/`VR`), SKSE version, and loaded DLL PE file versions/paths (`OStimNet.dll`, `OStim.dll`, `OStimNavigator.dll`, `SkyrimNet.dll`, `Magelight.dll`, `BodyLanguage.dll`, `OBody.dll`).
  - API health for OStim Thread API, OStimNavigator (`ONavIsRagReady`, loaded positions/actions count), SkyrimNet (API version, memory system readiness, embedding producer fingerprint & dimension, Decisions/LLM endpoints), Magelight UI (`initialized`, `domReady`, `focusOwned`, `modalBlocked`, active/queued modals), and OVirginity.
  - Presence and load index of key plugins (`TT_OStimNet.esp`, `OStim.esp`, `SkyrimNet.esp`, `OVirginity.esp`, `OCum.esp`, `OBody.esp`).
  - Active log level, mute override state, and key runtime config flags.
  - Player state (cell, location, worldspace, combat/sneak/sit flags).
  - Detailed dump of every active OStimNet & OStim thread (phase, intent, sexual flag, scene ID, speed, pullout state, actors with sex/schlong/excitement/climaxes/busy state, spectators, and encounter timeline).
  - Installation health checks: installed OStim scene packs, animation description JSON files, `scene_embeddings.bin` cache presence/size, Beta 25 external content roots, **automatic detection of stale legacy `SkyrimNet/prompts/ostim*` overrides**, and filenames of any crash logs written in the last 24 hours.
- `diagnostics/ostimnet_effective_config.json` — Full resolved runtime configuration returned by SkyrimNet plus effective runtime overrides.
- `diagnostics/load_order.txt` — Active regular (`ESM`/`ESP`) and light (`ESL`) plugin load order directly from the game engine.
- `bundle_manifest.txt` — Summary of every attempted file (`[GENERATED]`, `[INCLUDED]`, `[TRUNCATED]`, `[MISSING]`, or `[ERROR]`) with original and compressed sizes.

---

## 🔒 Privacy & What Is Never Included

OStimNet explicitly **excludes** sensitive credentials and large unrelated files:

- ❌ **Never included:** `OpenRouter.yaml`, `Auth.yaml`, `ElevenLabs.yaml`, `Inworld.yaml`, `FatelessTTS.yaml`, `OpenAICompatibleTTS.yaml`, `Chatterbox.yaml`, or any other API-key / provider config files.
- ❌ **Never included:** Save games, screenshots, crash dumps, or `scene_embeddings.bin`.
- ℹ️ **Note on roleplay text & paths:** `OStimNet.log`, `SkyrimNet.log`, `skyrimnet_logs/*`, and `diagnostics.txt` contain in-game character dialogue, LLM prompts/responses, scene descriptions, and your local Skyrim/Windows mod file paths. You are always free to open the `.zip` and inspect or remove any file before sharing it.

---

## 💡 Tips for Useful Bug Reports

- **Run it before restarting Skyrim:** Restarting the game overwrites `OStimNet.log`, `OStim.log`, `OStimNavigator.log`, and `SkyrimNet.log` and clears live thread state.
- **Keep `debug` logging on while testing:** In **SkyrimNet Settings → Plugins → OStimNet**, set **Log Level** to `debug` (and optionally set `LogLevel=debug` in `Data/SKSE/Plugins/OStimNavigator.ini` for scene-selection/RAG issues).
- **Use `ostimnet status` for quick self-checks:** Running `ostimnet status` immediately tells you if an API failed to connect (e.g., `OStimNavigator=MISSING`, `RAG not ready`, or `Magelight=OFF`) or if a modal/thread is stuck.

---

## ❓ Troubleshooting the Command

- **Console says `Script command "ostimnet" not found`:**
  - Verify `OStimNet.dll` loaded cleanly in `Documents\My Games\<Skyrim Edition>\SKSE\OStimNet.log`.
  - Look for the startup line: `DebugConsoleCommand: registered 'OStimNet' (alias 'OStimNetDebug') using slot '...'`.
  - Make sure you are on an OStimNet build that includes the debug console command and that no older `OStimNet.dll` is overwriting it in your mod manager.
- **`Papyrus.0.log` shows `[MISSING]` in `bundle_manifest.txt`:**
  - This is normal if Papyrus logging is disabled in `Skyrim.ini`. For Papyrus script issues, enable `[Papyrus]` → `bEnableLogging=1` and `bEnableTrace=1` in `Skyrim.ini` before reproducing.
