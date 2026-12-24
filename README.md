# 🔮 SkyrimNet-OStim Integration 🔥

## Overview

This integration mod creates a powerful bridge between **SkyrimNet** AI framework and **OStim** adult framework for Skyrim, enabling natural language control over intimate encounters. Simply chat with NPCs and the AI will intelligently interpret your dialogue to initiate, modify, or end intimate scenes! 🗣️💬

> 📝 **NOTE**: This integration does NOT alter the main SkyrimNet prompt to make NPCs more sexually forward or explicit. NPCs will maintain their established personalities and relationship boundaries. The mod simply adds capabilities for the AI to understand and interact with OStim functionality when appropriate within character.

## ✨ Features

- **[📚 Available Actions](docs/Actions.md)**
- **[⚙️ Configuration Settings](docs/Config.md)**
- **[🎭 Intents, Roles, Scenes & Threads](docs/Intents.md)**
- **[👀 Spectators System](docs/Spectators.md)**
- **[🧠 AI Encounter Evaluations](docs/Evaluations.md)**
- **[📝 Scene Descriptions](docs/Descriptions.md)**
- **[💬 Confirmation Messages](docs/ConfirmationMessages.md)**
- **[🛠️ Debugging & Debug Console Command](docs/Debugging.md)**
- **🌙 Post-Climax Afterglow** - Automatically transitions into posture- and furniture-matched cuddle, hug, kiss, or resting animations after qualifying climaxes via semantic RAG (with configurable triggers, delay, confirmation modal, and per-intent toggles).
- **🌊 Pullout Mechanic** - Monitors excitement during intercourse, stalling climax to allow dialogue reactions and decisions to pull out into non-vaginal finish scenes via OStim Navigator.
- **🎮 Manual External Scene Setup** - In-game selection menus to configure intent and participant roles for scenes started manually or by third-party mods.
- **💦 OCum Integration** - Enhances AI awareness with fluid overlays and generates more immersive climax narratives.

## 📋 Requirements

### [Recommended animation packs](docs/AnimationPacks.md)

- [SkyrimNet](https://github.com/MinLL/SkyrimNet-GamePlugin/tree/main) *(Beta 25+ / Public API v16+ with text embeddings)* - Core LLM framework
- [OStim Standalone](https://www.nexusmods.com/skyrimspecialedition/mods/98163) - Adult framework
- [OStim Navigator v2.7.0+](https://github.com/tetherball88/OStimNavigator/releases/latest) - Core dependency providing OStim scene metadata (furniture, tags, actions, dance styles, vampire bite compatibility), semantic RAG vector search, pullout lookup, and scene description building.
- [OStim Hot Swap](https://www.nexusmods.com/skyrimspecialedition/mods/174565) - for joining/inviting to scene.
- [OCum Ascended](https://www.nexusmods.com/skyrimspecialedition/mods/77506) - Uses it to generate better female orgams descriptions, adds descriptions for cum overlay on npcs in their appearance description
- [PapyrusUtil SE](https://www.nexusmods.com/skyrimspecialedition/mods/13048) - Modders Scripting Utility Functions
- [powerofthree's Papyrus Extender](https://www.nexusmods.com/skyrimspecialedition/mods/22854) - Scripting utility
- [Magelight UI](https://www.nexusmods.com/skyrimspecialedition/mods/177790) *(or latest Magelight UI)* - Powers in-game confirmation, retry, and scene setup modals (mouse, keyboard, and controller friendly)

### Optional Integrations

- **TT Body Language** (`v2.3.0+`) - Optional action-specific body part size cues during ongoing scenes based on participants' penis, breast, butt, and thigh sizes.
- **OVirginity Reflowered** (`OVirginity.esp`) - Optional virginity awareness in bios/evaluations/dialogue, gentle initial pacing, mid-scene reactions, memories, and diary entries.
- **Fertility Mode** (`Fertility Mode.esm`) - Optional cycle & conception risk awareness during dialogue and pullout decisions.

## 🔧 How It Works

The mod creates a seamless bridge between SkyrimNet and OStim through several key systems:

1. **The Game Master AI & Semantic RAG Scene Search**:
   - Evaluates whether characters are genuinely willing based on their personality and relationship dynamics before a scene starts.
   - Automatically assigns distinct roles (e.g., dominant/submissive, initiator/responder) and infers the scene's *Intent* (Romantic, Lustful, Transactional, Dom, Aggressive).
   - Selects and transitions animations using natural-language semantic RAG (vector retrieval in OStim Navigator + Jev reranking) grounded directly in recent dialogue, thoughts, furniture, and intent — and can also advance scenes automatically over time.

2. **Data layer on top of OStim threads** - OStimNet enreaches OStim threads with additional metadata, allowing the AI to understand the context of ongoing encounters and make informed decisions about how to proceed. It adds to each thread intent evaluated by LLM, tracks thread continuation, tracks climax participants and their climax descriptions.

3. **Action Registration**: Registers specialized actions allowing NPCs to control OStim functionality organically.
   - When you chat with NPCs, the AI can trigger new encounters, change positions, adjust the pace, or invite others to join based on the conversation.
   - Player confirmation modals allow you to accept or decline proposed actions, with the AI reacting naturally to your refusal.

4. **Organic Encounters (Location Scanning)**: The world feels alive even when you aren't involved.
   - When entering a new location (like an inn or a town), the AI invisibly scans nearby NPCs and evaluates if a plausible intimate encounter would naturally occur between them based on their relationships and personalities.

5. **Dynamic Spectators System**: NPCs can discover and react to ongoing scenes.
   - NPCs with existing relationships (spouses, lovers) to participants can automatically discover scenes if they are nearby.
   - The AI can also explicitly command an NPC to become a spectator if it fits the narrative (e.g., a jealous ex, a curious bystander). Spectators might comment, watch, or flee in embarrassment.

6. **Context Enrichment & Event Triggers**: NPCs are fully aware of what's happening to them and around them.
   - Exact animation descriptions provide the LLM with details of the ongoing positions and activities.
   - NPCs dynamically comment during scenes (when starting, changing positions, or climaxing) using intelligent speaker selection.
   - Deep OCum integration enables the LLM to recognize physical fluid layers on actors and dramatically improves the detail of climax scene descriptions.

7. **Intelligent Pullout System**: Dynamically monitors excitement during vaginal sex and pauses climax build-up as orgasm approaches.
   - Dispatches near-edge sensory narration cues so partners react verbally in the heat of the moment.
   - Allows participants to execute `PulloutDecision` (`request_pullout`, `allow_finish_inside`, `doesnt_care`) with automated LLM fallback.
   - Smoothly transitions to matching non-vaginal finishing positions (handjob, boobjob, masturbation, cum-on) powered by OStim Navigator.

8. **External Scene Interception & Setup**: Full compatibility with third-party sex/animation mods and manual OStim hotkeys.
   - Can either retroactively deduce scene dynamic through the Game Master LLM or present an interactive in-game selection menu to assign intent and actor roles.

## 📚 Usage Examples

Simply engage in conversation with NPCs and let the AI interpret your dialogue naturally:

- 💬 *"Would you like to join me somewhere more private?"* might trigger `StartNewSex`
- 💬 During an encounter, saying *"Let's try something different"* might trigger `ChangeSexScene` (via `ManageIntimateScenes`)
- 💬 *"Perhaps we should invite Lydia to join us"* could trigger `InviteToYourSex`

## 💡 Tips

- NPCs will respond according to their personality, relationship status, and current situation
- Conversations in appropriate locations (inns, homes) may yield more positive responses
- The integration respects character boundaries established in their AI personality

## ⚠️ Note

This mod is intended for adult users and requires all components to be properly installed and configured. Please refer to individual mod pages for specific installation instructions.

---

## 📜 License & Permissions ⚖️

**Copyright © 2025–2026 tetherball88. All Rights Reserved** *(Source-Available — see [LICENSE](LICENSE) for full terms).*

- ✅ **Contributions Welcome:** You are welcome and encouraged to fork this repository on GitHub, inspect the code, and submit **Pull Requests** or bug reports.
- ✅ **Patches & Third-Party Integrations:** You may freely create and publish compatibility patches, JSON/YAML configs, animation description packs, SkyrimNet prompt/action extensions, and add-on mods that require the official OStimNet release as a dependency. The public interop file (`Scripts/Source/OStimNet.psc`) is explicitly provided under the **MIT License** so third-party mods can compile against it freely.
- ✅ **Translations:** Community translations may be published as standalone translation patches that require the original OStimNet mod and credit the original page.
- ❌ **No Standalone Redistribution or Re-uploading:** You may **not** copy, repackage, re-upload, or publish OStimNet (or modified standalone forks of its DLL, ESP, SkyrimNet bundles, or scripts) as your own mod on Nexus Mods or any other platform without explicit written permission from the author.

---

*Bringing natural intelligence to intimate encounters in Skyrim!* 🏹❤️
