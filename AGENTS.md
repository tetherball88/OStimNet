# AGENTS.md

## Build & Verification Policy

- **C++, Papyrus & Magelight UI Build Without Path-Hunting:** Never search the filesystem for `cmake.exe`, Visual Studio, `vcpkg`, `CommonLibSSE`, or `pyro.exe`. Activate [.agents/skills/ostimnet-build](.agents/skills/ostimnet-build/SKILL.md) and run:
  `powershell -NoProfile -ExecutionPolicy Bypass -File ".agents/skills/ostimnet-build/scripts/build.ps1" -Target dll` (use `-Target papyrus` when `.psc` scripts changed, `-Target ui` when `ui-src/` changed, or `-Target all` to build all targets; add `-Reconfigure` when changing CMake files).
- **Locked Target DLL (`SkyrimSE.exe` Open):** If Skyrim is running, `SKSE/Plugins/OStimNet.dll` is locked by Windows, causing CMake's `POST_BUILD` copy (`MSB3073`) to fail *after* `SKSE_Source/build/release/Release/OStimNet.dll` compiles and links cleanly. `build.ps1` detects this automatically—treat compilation as **succeeded**, never retry in a loop, and never kill `SkyrimSE.exe`; simply note that copying the new DLL awaits closing Skyrim.
- **Papyrus Scripts (`.psc` -> `.pex`):** Always compile Papyrus scripts (`-Target papyrus`) after editing `.psc` files under `Scripts/Source/`.
- **Version Release Preparation:** When preparing a new `vX.Y.Z` release, bumping versions, or auditing release readiness, activate [.agents/skills/ostimnet-release](.agents/skills/ostimnet-release/SKILL.md) and run `prepare_release.ps1`.
- **Magelight UI Modals Only:** All confirmations, retry/ignore prompts, and scene/role dialogs must use `OStimNet::UI::ModalManager` <-> `ui-src` (`<ModalHost />`), never native `RE::MessageBoxMenu` or `UIExtensions`.

## Coding Guidelines & Conventions

- **No Unsolicited Alias Functions:** Do NOT create alias functions, duplicate alternative names, or unsolicited wrapper functions for APIs / Papyrus native functions unless explicitly asked by the user. Implement only the exact requested function names.
- **Minimal & Clean APIs:** Keep Papyrus native declarations and C++ bindings 1:1 and strictly aligned with specified requirements without adding extra naming variations.
- **PCH & Header Hygiene:** Every `.cpp` under `SKSE_Source/src/` must begin with `#include "PCH.h"`, and headers under `SKSE_Source/src/` must never contain `using namespace`.

## RAG & Natural-Language Search Policy

- **NEVER Use Hardcoded Words, Keywords, Phrase Lists, or Synonym Tables in RAG Search:** Natural-language RAG search (`SceneRagSearch`, `SceneRagDatabase`, `RagSceneSearchService`, and any future RAG/embedding pipeline) MUST rely strictly on neural embeddings / vector math (e.g. cosine similarity, ABTT/PCA centering, re-rankers) and non-linguistic OStim structural metadata (actor count, sex/anatomy requirements, furniture compatibility, structured intent/scene tags, slot indices, and OStim action/posture metadata on scenes).
- **Zero String-Matching on Natural-Language Queries:** Do NOT parse, regex-match, or score natural-language RAG query text using hardcoded English words, keyword lists, phrase matchers, or hardcoded word-canonicalization/synonym maps (`kCanon`, `kCues`, `QueryContainsAny`, etc.).
- **Fix Retrieval Architecture, Not Keyword Hacks:** If semantic retrieval misses a nuance, address the retrieval architecture (embedding model, centering/whitening, cross-encoder reranker, indexed document structure, structured OStim constraints, or prompt quality) — NEVER bolt on hardcoded English keyword bonuses or penalties.

## SkyrimNet Implementation Guides

Refer to [`docs\SkyrimNet`](docs/SkyrimNet) whenever implementing or modifying SkyrimNet concepts:
- `docs\SkyrimNet\WORKFLOW_ACTIONS.md` — Defining and implementing SkyrimNet actions (`.yaml`, parameters, eligibility rules, Papyrus execution).
- `docs\SkyrimNet\WORKFLOW_PROMPTS.md` — Prompt templates, evaluations, Jev decision templates (`[ state ]`, `[ question ]`, `[ criteria ]`), and LLM calls.
- `docs\SkyrimNet\WORKFLOW_TRIGGERS.md` — SkyrimNet events and triggers.
- `docs\SkyrimNet\WORKFLOW_MOD_INTEGRATION.md` — Mod integration patterns with SkyrimNet.
- `docs\SkyrimNet\prompts-and-decorators.md` & `docs\SkyrimNet\prompt-file-syntax.md` — Inja template syntax and custom decorators.
- `docs\SkyrimNet\CONTENT_ROOTS.md` & `docs\SkyrimNet\MIGRATING_TO_BETA25.md` — External content root layout (`SKSE/Plugins/SkyrimNet/external/...`) and Beta 25 conventions.
