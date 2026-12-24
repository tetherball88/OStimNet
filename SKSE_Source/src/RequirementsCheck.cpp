#include "PCH.h"

#include "RequirementsCheck.h"
#include "SkyrimNetIntegration.h"
#include "api/OStimNavigator_PublicAPI.h"
#include "api/OstimNG-API-Thread.h"
#include "api/SkyrimNet_PublicAPI.h"
#include "ui/ModalManager.h"
#include "ui/ModalTypes.h"
#include "ui/SessionEpoch.h"
#include "ui/UIManager.h"

#include <Windows.h>
#include <winver.h>

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <sstream>
#include <thread>
#include <utility>

namespace OStimNet {

    namespace {

        std::wstring QueryModulePath(HMODULE hMod) {
            if (!hMod) {
                return {};
            }

            std::wstring pathBuf(MAX_PATH, L'\0');
            while (pathBuf.size() <= 32768) {
                const DWORD len = ::GetModuleFileNameW(hMod, pathBuf.data(), static_cast<DWORD>(pathBuf.size()));
                if (len == 0) {
                    return {};
                }
                if (len < pathBuf.size()) {
                    pathBuf.resize(len);
                    return pathBuf;
                }
                pathBuf.resize(pathBuf.size() * 2, L'\0');
            }
            return {};
        }

        std::string QueryDllFileVersion(const wchar_t* moduleName) {
            HMODULE hMod = ::GetModuleHandleW(moduleName);
            const std::wstring modulePath = QueryModulePath(hMod);
            if (modulePath.empty()) {
                return {};
            }

            DWORD handle = 0;
            const DWORD verSize = ::GetFileVersionInfoSizeW(modulePath.c_str(), &handle);
            if (verSize == 0) {
                return {};
            }

            std::vector<std::uint8_t> verData(verSize);
            if (!::GetFileVersionInfoW(modulePath.c_str(), 0, verSize, verData.data())) {
                return {};
            }

            VS_FIXEDFILEINFO* fixed = nullptr;
            UINT fixedLen = 0;
            if (!::VerQueryValueW(verData.data(), L"\\", reinterpret_cast<LPVOID*>(&fixed), &fixedLen) ||
                !fixed || fixedLen < sizeof(VS_FIXEDFILEINFO)) {
                return {};
            }

            const unsigned major = HIWORD(fixed->dwFileVersionMS);
            const unsigned minor = LOWORD(fixed->dwFileVersionMS);
            const unsigned patch = HIWORD(fixed->dwFileVersionLS);
            const unsigned build = LOWORD(fixed->dwFileVersionLS);
            if (major == 0 && minor == 0 && patch == 0 && build == 0) {
                return {};
            }

            char buf[64]{};
            if (build != 0) {
                std::snprintf(buf, sizeof(buf), "v%u.%u.%u.%u", major, minor, patch, build);
            } else {
                std::snprintf(buf, sizeof(buf), "v%u.%u.%u", major, minor, patch);
            }
            return buf;
        }

        std::string FormatInstalledSuffix(const std::string& installedVer) {
            if (installedVer.empty()) {
                return {};
            }
            return " (installed: " + installedVer + ")";
        }

    }  // namespace

    RequirementsCheck& RequirementsCheck::GetSingleton() {
        static RequirementsCheck instance;
        return instance;
    }

    void RequirementsCheck::Evaluate() {
        std::vector<RequirementIssue> found;
        auto* dh = RE::TESDataHandler::GetSingleton();

        // 0. TT_OStimNet.esp (OStimNet's own plugin forms: packages, keywords, pending/spectator factions)
        if (dh && !dh->LookupModByName("TT_OStimNet.esp")) {
            found.push_back({
                RequirementSeverity::Critical,
                "TT_OStimNet.esp",
                "Plugin is missing or disabled in your load order.",
                "Enable TT_OStimNet.esp in your mod manager."
            });
        }

        // 1. OStim Standalone
        if (!g_ostimThreadInterface || (dh && !dh->LookupModByName("OStim.esp"))) {
            const std::string ver = QueryDllFileVersion(L"OStim.dll");
            const bool missingEsp = g_ostimThreadInterface && dh && !dh->LookupModByName("OStim.esp");
            found.push_back({
                RequirementSeverity::Critical,
                "OStim Standalone",
                missingEsp
                    ? "OStim.esp is disabled in your load order."
                    : (ver.empty()
                        ? "Not installed or SKSE Thread API unavailable."
                        : ("SKSE Thread API unavailable" + FormatInstalledSuffix(ver) + ".")),
                "Install or update OStim Standalone and ensure OStim.esp is enabled."
            });
        }

        // 2. OStim Navigator (v2.7.0+ required: v2.5.0+ for semantic RAG search, v2.6.0+ for dance API, v2.7.0+ for directional vampire bite API)
        {
            const bool hasCore = (ONavBuildSceneDescription != nullptr);
            const bool hasRag =
                (ONavSearchSceneRAG != nullptr) &&
                (ONavSearchScenesTopKRAG != nullptr) &&
                (ONavIsRagReady != nullptr) &&
                (ONavFindPulloutSceneRAG != nullptr);
            const bool hasDance =
                (ONavIsDanceScene != nullptr) &&
                (ONavHasDanceScenes != nullptr) &&
                (ONavSceneMatchesDanceFilter != nullptr) &&
                (ONavHasMatchingDanceScenes != nullptr) &&
                (ONavGetMatchingDanceTypes != nullptr);
            const bool hasVampireBite =
                (ONavHasVampireBiteScenes != nullptr) &&
                (ONavHasCompatibleVampireBiteScene != nullptr);

            const std::string ver = QueryDllFileVersion(L"OStimNavigator.dll");
            if (!hasCore) {
                found.push_back({
                    RequirementSeverity::Critical,
                    "OStim Navigator v2.7.0+",
                    "Not installed or failed to load.",
                    "Install OStim Navigator v2.7.0 or newer (required for scene selection, descriptions, pullout, dances, and vampire bites)."
                });
            } else if (!hasRag) {
                found.push_back({
                    RequirementSeverity::Critical,
                    "OStim Navigator v2.7.0+",
                    "Outdated" + FormatInstalledSuffix(ver) + " — missing semantic scene search API (added in v2.5.0). Starting and changing scenes will fail.",
                    "Update OStim Navigator to v2.7.0+ and check that no older OStimNavigator.dll is overwriting it."
                });
            } else if (!hasDance) {
                found.push_back({
                    RequirementSeverity::Warning,
                    "OStim Navigator v2.7.0+",
                    "Outdated" + FormatInstalledSuffix(ver) + " — missing dance and vampire bite APIs (added in v2.6.0–v2.7.0). Dance and vampire bite scenes will be unavailable.",
                    "Update OStim Navigator to v2.7.0+."
                });
            } else if (!hasVampireBite) {
                found.push_back({
                    RequirementSeverity::Warning,
                    "OStim Navigator v2.7.0+",
                    "Outdated" + FormatInstalledSuffix(ver) + " — missing directional vampire bite API (added in v2.7.0). Vampire bite scenes will lack v2.7.0 compatibility checks.",
                    "Update OStim Navigator to v2.7.0+."
                });
            }
        }

        // 3. SkyrimNet (Beta 25+ / Public API v16+ with text embeddings)
        {
            const int snVer = SkyrimNetIntegration::GetSkyrimNetAPIVersion();
            const bool hasRequiredExports =
                (PublicSendCustomPromptToLLM != nullptr) &&
                (PublicSendCustomDecisionToLLM != nullptr) &&
                (PublicEmbedTextsAsync != nullptr);

            if (snVer <= 0) {
                found.push_back({
                    RequirementSeverity::Critical,
                    "SkyrimNet (Beta 25+ / API v16+)",
                    "Not installed or Public API unavailable.",
                    "Install or update SkyrimNet to Beta 25+ (Public API v16+)."
                });
            } else if (snVer < 16 || !hasRequiredExports) {
                found.push_back({
                    RequirementSeverity::Critical,
                    "SkyrimNet (Beta 25+ / API v16+)",
                    "Outdated (installed Public API: v" + std::to_string(snVer) + ") — missing required LLM/embedding exports.",
                    "Update SkyrimNet to Beta 25+ (Public API v16+ with text embeddings support)."
                });
            }
        }

        // 4. OStim Hot Swap (v1.1.0+ for AddActorsToThreadEx)
        {
            HMODULE hHotSwap = ::GetModuleHandleW(L"OStimHotSwap.dll");
            if (!hHotSwap) {
                found.push_back({
                    RequirementSeverity::Warning,
                    "OStim Hot Swap v1.1.0+",
                    "Not installed.",
                    "Install OStim Hot Swap v1.1.0+ for joining and inviting actors to ongoing scenes."
                });
            } else if (!::GetProcAddress(hHotSwap, "OHSAddActorsToThreadEx")) {
                const std::string ver = QueryDllFileVersion(L"OStimHotSwap.dll");
                found.push_back({
                    RequirementSeverity::Warning,
                    "OStim Hot Swap v1.1.0+",
                    "Outdated" + FormatInstalledSuffix(ver) + " — missing target-scene migration API (AddActorsToThreadEx).",
                    "Update OStim Hot Swap to v1.1.0+."
                });
            }
        }

        // 5. PapyrusUtil SE (required for PapyrusUtil, StorageUtil, and ActorUtil package overrides)
        if (!::GetModuleHandleW(L"PapyrusUtil.dll")) {
            found.push_back({
                RequirementSeverity::Critical,
                "PapyrusUtil SE",
                "Not installed or PapyrusUtil.dll failed to load.",
                "Install or update PapyrusUtil SE matching your Skyrim version."
            });
        }

        // 6. powerofthree's Papyrus Extender (required for PO3_SKSEFunctions linked-ref furniture/spectator routing)
        if (!::GetModuleHandleW(L"po3_PapyrusExtender.dll")) {
            found.push_back({
                RequirementSeverity::Critical,
                "powerofthree's Papyrus Extender",
                "Not installed or po3_PapyrusExtender.dll failed to load.",
                "Install or update powerofthree's Papyrus Extender matching your Skyrim version."
            });
        }

        // 7. Magelight UI (v0.28.0+ / MagelightApi4)
        if (!UI::UIManager::GetSingleton().IsInitialized()) {
            HMODULE hMagelight = ::GetModuleHandleW(L"Magelight.dll");
            const std::string ver = QueryDllFileVersion(L"Magelight.dll");
            found.push_back({
                RequirementSeverity::Warning,
                "Magelight UI",
                !hMagelight
                    ? "Not installed or failed to load."
                    : ("Outdated or UI view failed to initialize" + FormatInstalledSuffix(ver) + "."),
                "Install or update Magelight UI (required for confirmation, retry, and scene setup modals)."
            });
        }

        {
            std::lock_guard lock(mutex_);
            issues_ = found;
            evaluated_ = true;
        }

        if (found.empty()) {
            SKSE::log::info("RequirementsCheck: all required dependencies verified.");
            return;
        }

        SKSE::log::error("RequirementsCheck: detected {} missing/outdated requirement(s):", found.size());
        for (const auto& issue : found) {
            const char* sev = (issue.severity == RequirementSeverity::Critical) ? "CRITICAL" : "WARNING";
            SKSE::log::error("  [{}] {}: {} {}", sev, issue.dependency, issue.summary, issue.actionHint);
        }
    }

    void RequirementsCheck::OnPreLoadGame() {
        modalPending_.store(false, std::memory_order_release);
    }

    void RequirementsCheck::NotifyOnGameReady() {
        if (!HasIssues() || notifiedSession_.load(std::memory_order_acquire)) {
            return;
        }

        bool expected = false;
        if (!modalPending_.compare_exchange_strong(expected, true, std::memory_order_acq_rel)) {
            return;
        }

        const UI::SessionEpoch expectedEpoch = UI::GetSessionEpoch();

        // Wait briefly for post-load fade-in to settle before presenting the warning.
        std::thread([this, expectedEpoch]() {
            std::this_thread::sleep_for(std::chrono::milliseconds(1500));
            if (!UI::IsSessionEpochCurrent(expectedEpoch) ||
                notifiedSession_.load(std::memory_order_acquire)) {
                modalPending_.store(false, std::memory_order_release);
                return;
            }
            if (!UI::AddEpochTask(expectedEpoch, [this]() {
                    ShowWarningOnGameThread();
                })) {
                modalPending_.store(false, std::memory_order_release);
            }
        }).detach();
    }

    void RequirementsCheck::ShowWarningOnGameThread() {
        if (notifiedSession_.load(std::memory_order_acquire)) {
            modalPending_.store(false, std::memory_order_release);
            return;
        }

        const auto issues = GetIssues();
        if (issues.empty()) {
            modalPending_.store(false, std::memory_order_release);
            return;
        }

        const bool hasCritical = std::any_of(issues.begin(), issues.end(), [](const RequirementIssue& i) {
            return i.severity == RequirementSeverity::Critical;
        });

        // If Magelight UI is initialized AND its DOM bundle is loaded, show a structured modal once per session.
        // Checking IsDomReady() ensures a missing/broken UI HTML bundle falls back to HUD notifications instead
        // of requesting pausing UI mode on an empty view.
        auto& uiMgr = UI::UIManager::GetSingleton();
        if (uiMgr.IsInitialized() && uiMgr.IsDomReady()) {
            const auto* decl = SKSE::PluginDeclaration::GetSingleton();
            const std::string verStr = decl ? ("OStimNet v" + decl->GetVersion().string()) : "OStimNet";

            UI::ModalRequest req;
            req.modalType = "generic";
            req.title = hasCritical ? "Missing or Outdated Requirements" : "Outdated Requirements Detected";
            req.subtitle = verStr;
            req.tone = hasCritical ? UI::ModalTone::Danger : UI::ModalTone::Warning;
            req.size = UI::ModalSize::Md;
            req.defaultCancelButtonIndex = 0;
            req.message = hasCritical
                ? "One or more required mods are missing or outdated. Core OStimNet features (such as starting or changing scenes) will not work properly until you update them."
                : "One or more required mods are missing or outdated. Some OStimNet features may not work until you update them.";

            std::ostringstream details;
            for (std::size_t i = 0; i < issues.size(); ++i) {
                if (i > 0) {
                    details << "\n\n";
                }
                const auto& issue = issues[i];
                const char* tag = (issue.severity == RequirementSeverity::Critical) ? "[Required] " : "[Warning] ";
                details << tag << issue.dependency << "\n"
                        << issue.summary;
                if (!issue.actionHint.empty()) {
                    details << "\n-> " << issue.actionHint;
                }
            }

            req.controls.push_back(UI::ModalControl::MakeInfoBox(
                "requirements_details",
                "Detected Issues",
                details.str(),
                hasCritical ? UI::ModalTone::Danger : UI::ModalTone::Warning));

            req.buttons.push_back(UI::ModalButton::Make("ok", "OK", UI::ModalButtonVariant::Primary));

            UI::ModalManager::GetSingleton().ShowModal(
                std::move(req),
                [this](const UI::ModalResponse& resp) {
                    modalPending_.store(false, std::memory_order_release);
                    if (!resp.aborted) {
                        notifiedSession_.store(true, std::memory_order_release);
                    }
                });
            return;
        }

        // Fallback when Magelight UI itself is missing/uninitialized: show HUD notification(s).
        notifiedSession_.store(true, std::memory_order_release);
        modalPending_.store(false, std::memory_order_release);

        std::ostringstream names;
        for (std::size_t i = 0; i < issues.size(); ++i) {
            if (i > 0) names << ", ";
            names << issues[i].dependency;
        }
        const std::string hudMsg =
            "OStimNet: Missing/outdated requirements (" + names.str() + "). Check OStimNet.log for details.";
        RE::SendHUDMessage::ShowHUDMessage(hudMsg.c_str());
    }

    std::vector<RequirementIssue> RequirementsCheck::GetIssues() const {
        std::lock_guard lock(mutex_);
        return issues_;
    }

    bool RequirementsCheck::HasIssues() const {
        std::lock_guard lock(mutex_);
        return !issues_.empty();
    }

    bool RequirementsCheck::HasCriticalIssues() const {
        std::lock_guard lock(mutex_);
        return std::any_of(issues_.begin(), issues_.end(), [](const RequirementIssue& i) {
            return i.severity == RequirementSeverity::Critical;
        });
    }

    void RequirementsCheck::NotifyMissingNavigatorRagOnce() {
        if (runtimeRagWarned_.exchange(true, std::memory_order_acq_rel)) {
            return;
        }
        UI::AddCurrentEpochTask([]() {
            RE::SendHUDMessage::ShowHUDMessage(
                "OStimNet: OStim Navigator is missing or outdated — please update to v2.7.0+.");
        });
    }

}  // namespace OStimNet
