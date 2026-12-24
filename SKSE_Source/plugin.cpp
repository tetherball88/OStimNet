#include <Windows.h>
#include <spdlog/sinks/basic_file_sink.h>
#include <spdlog/spdlog.h>

#include "PCH.h"
#include "src/Config.h"
#include "src/SkyrimNetIntegration.h"
#include "src/api/OstimNG-API-Thread.h"
#include "src/api/OStimNavigator_PublicAPI.h"
#include "src/Papyrus/PapyrusFunctions.h"
#include "src/OStimEventListener.h"
#include "src/LocationScanService.h"
#include "src/ScheduledEvalService.h"
#include "src/PulloutService.h"
#include "src/OVirginityService.h"
#include "src/RagSceneSearchService.h"
#include "src/RequirementsCheck.h"
#include "src/DebugConsoleCommand.h"
#include "src/ui/ModalManager.h"
#include "src/ui/SessionEpoch.h"
#include "src/ui/UIManager.h"
#include <SKSE/InputMap.h>

using namespace SKSE;

namespace {
    void SetupLogging() {
        auto logDir = SKSE::log::log_directory();
        if (!logDir) {
            if (auto* console = RE::ConsoleLog::GetSingleton()) {
                console->Print("OstimNet: log directory unavailable");
            }
            return;
        }

        std::filesystem::path logPath = *logDir;
        if (!std::filesystem::is_directory(logPath)) {
            logPath = logPath.parent_path();
        }
        logPath /= "OstimNet.log";

        std::error_code ec;
        std::filesystem::create_directories(logPath.parent_path(), ec);
        if (ec) {
            if (auto* console = RE::ConsoleLog::GetSingleton()) {
                console->Print("OstimNet: failed to create log folder (%s)", ec.message().c_str());
            }
            return;
        }

        auto sink = std::make_shared<spdlog::sinks::basic_file_sink_mt>(logPath.string(), true);
        auto logger = std::make_shared<spdlog::logger>("OstimNet", std::move(sink));
        logger->set_level(spdlog::level::debug);
        logger->flush_on(spdlog::level::debug);
        logger->set_pattern("[%H:%M:%S] [%l] %v");

        spdlog::set_default_logger(std::move(logger));
    }

    void PrintToConsole(std::string_view message) {
        SKSE::log::info("{}", message);
        if (auto* console = RE::ConsoleLog::GetSingleton()) {
            console->Print("%s", message.data());
        }
    }

    uint32_t VkToDirectInputKeyCode(int a_vk) {
        if (a_vk <= 0) return 0;
        if (a_vk == VK_PAUSE) return 0xC5;    // DIK_PAUSE
        if (a_vk == VK_NUMLOCK) return 0x45;  // DIK_NUMLOCK

        uint32_t vsc = MapVirtualKeyA(static_cast<uint32_t>(a_vk), MAPVK_VK_TO_VSC_EX);
        if (vsc == 0) {
            vsc = MapVirtualKeyA(static_cast<uint32_t>(a_vk), MAPVK_VK_TO_VSC);
        }
        if (vsc == 0) return 0;

        if ((vsc & 0xFF00) == 0xE000) {
            return (vsc & 0xFF) | 0x80;
        }
        if ((vsc & 0xFF00) != 0) {
            return 0;
        }
        return vsc & 0xFF;
    }
}

class HotkeyInputSink : public RE::BSTEventSink<RE::InputEvent*> {
public:
    static HotkeyInputSink* GetSingleton() {
        static HotkeyInputSink s;
        return &s;
    }

    RE::BSEventNotifyControl ProcessEvent(RE::InputEvent* const* a_events,
                                          RE::BSTEventSource<RE::InputEvent*>*) override {
        if (!a_events) return RE::BSEventNotifyControl::kContinue;
        if (OStimNet::UI::UIManager::GetSingleton().ShouldSuppressGameHotkeys()) {
            return RE::BSEventNotifyControl::kContinue;
        }

        for (auto* event = *a_events; event; event = event->next) {
            auto* btn = event->AsButtonEvent();
            if (!btn || !btn->IsDown()) continue;

            // Check OStim's pullout hotkey in player's thread
            int pulloutKey = OStimNet::PulloutService::GetSingleton().GetOStimPulloutHotkey();
            if (pulloutKey > 0) {
                uint32_t keyCode = btn->GetIDCode();
                RE::INPUT_DEVICE deviceType = btn->GetDevice();
                if (deviceType == RE::INPUT_DEVICE::kMouse) {
                    keyCode = 256 + keyCode;
                } else if (deviceType == RE::INPUT_DEVICE::kGamepad) {
                    keyCode = SKSE::InputMap::GamepadMaskToKeycode(keyCode);
                }

                if (static_cast<int>(keyCode) == pulloutKey) {
                    if (OStimNet::PulloutService::GetSingleton().TriggerPlayerPullout()) {
                        SKSE::log::info("OStimNet: pullout hotkey ({}) triggered immediate pullout for player thread", pulloutKey);
                        return RE::BSEventNotifyControl::kStop;
                    } else {
                        // If player thread is an active OStimNet sexual thread, consume the key to prevent native OStim pullout
                        if (g_ostimThreadInterface && OStimNet::Config::GetSingleton().PulloutEnabled()) {
                            uint32_t threadID = g_ostimThreadInterface->GetPlayerThreadID();
                            if (g_ostimThreadInterface->IsThreadValid(threadID)) {
                                auto& store = OStimNet::ThreadDataStore::GetSingleton();
                                if (store.IsOStimNet(static_cast<int>(threadID)) && store.GetSexual(static_cast<int>(threadID)).value_or(false)) {
                                    SKSE::log::info("OStimNet: pullout hotkey ({}) consumed to prevent native OStim pullout in thread {}", pulloutKey, threadID);
                                    return RE::BSEventNotifyControl::kStop;
                                }
                            }
                        }
                    }
                }
            }

            if (btn->GetDevice() != RE::INPUT_DEVICE::kKeyboard) continue;

            int muteHotkey = OStimNet::Config::GetSingleton().ToggleMuteHotkey();
            if (muteHotkey > 0) {
                uint32_t diCode = VkToDirectInputKeyCode(muteHotkey);
                if (diCode > 0 && btn->GetIDCode() == diCode) {
                    SKSE::log::info("OStimNet: toggleMuteHotkey fired (key={})", muteHotkey);
                    OStimNet::Config::GetSingleton().ToggleMuteSession();
                }
            }

            int scanHotkey = OStimNet::Config::GetSingleton().LocationScanHotkey();
            if (scanHotkey > 0) {
                uint32_t scanDiCode = VkToDirectInputKeyCode(scanHotkey);
                if (scanDiCode > 0 && btn->GetIDCode() == scanDiCode) {
                    OStimNet::LocationScanService::GetSingleton().TriggerManualScan();
                }
            }

            int advanceHotkey = OStimNet::Config::GetSingleton().AdvancePlayerSceneHotkey();
            if (advanceHotkey > 0) {
                uint32_t advanceDiCode = VkToDirectInputKeyCode(advanceHotkey);
                if (advanceDiCode > 0 && btn->GetIDCode() == advanceDiCode) {
                    SKSE::log::info("OStimNet: advancePlayerSceneHotkey fired (key={})", advanceHotkey);
                    OStimNet::ScheduledEvalService::GetSingleton().TriggerPlayerAdvance();
                }
            }
        }
        return RE::BSEventNotifyControl::kContinue;
    }
};

static void RegisterHotkeyInputSink() {
    if (auto* idm = RE::BSInputDeviceManager::GetSingleton()) {
        idm->RemoveEventSink(HotkeyInputSink::GetSingleton());
        idm->PrependEventSink(HotkeyInputSink::GetSingleton());
        SKSE::log::info("OStimNet: hotkey input sink prepended to input dispatcher.");
    }
}

SKSEPluginLoad(const LoadInterface* skse) {
    SKSE::Init(skse);

    SetupLogging();
    SKSE::log::info("OstimNet plugin loading...");
    OStimNet::DebugConsole::CaptureLoadInfo(skse);
    OStimNet::UI::UIManager::GetSingleton().CaptureMainThread();

    // Check if OStim is loaded (it should load before us alphabetically)
    if (const auto* ostimInfo = skse->GetPluginInfo("OStim")) {
        SKSE::log::info("Found OStim plugin version {}.{}.{}",
            ostimInfo->version >> 24,
            (ostimInfo->version >> 16) & 0xFF,
            (ostimInfo->version >> 8) & 0xFF);
    }

    if (const auto* papyrus = SKSE::GetPapyrusInterface()) {
        if (!papyrus->Register(OStimNet::Papyrus::PapyrusFunctions::Register)) {
            SKSE::log::critical("Failed to register Papyrus Decorators.");
            return false;
        }
    } else {
        SKSE::log::critical("Papyrus interface unavailable.");
        return false;
    }

    if (const auto* messaging = SKSE::GetMessagingInterface()) {
        if (!messaging->RegisterListener([](SKSE::MessagingInterface::Message* message) {
                switch (message->type) {
                    case SKSE::MessagingInterface::kPreLoadGame:
                        SKSE::log::info("PreLoadGame...");
                        OStimNet::UI::BumpSessionEpoch();
                        OStimNet::RequirementsCheck::GetSingleton().OnPreLoadGame();
                        OStimNet::UI::ModalManager::GetSingleton().Revert();
                        OStimNet::UI::UIManager::GetSingleton().Revert();
                        OStimNet::Config::GetSingleton().ResetMuteOverride();
                        if (auto* listener = OStimNet::OStimEventListener::GetInstance())
                            listener->Reset();
                        OStimNet::LocationScanService::GetSingleton().Reset();
                        OStimNet::RagSceneSearchService::GetSingleton().Reset();
                        break;

                    case SKSE::MessagingInterface::kNewGame:
                        SKSE::log::info("New game...");
                        OStimNet::UI::BumpSessionEpoch();
                        OStimNet::RequirementsCheck::GetSingleton().OnPreLoadGame();
                        OStimNet::UI::ModalManager::GetSingleton().Revert();
                        OStimNet::UI::UIManager::GetSingleton().Revert();
                        OStimNet::Config::GetSingleton().ResetMuteOverride();
                        if (auto* listener = OStimNet::OStimEventListener::GetInstance())
                            listener->Reset();
                        OStimNet::LocationScanService::GetSingleton().Reset();
                        OStimNet::RagSceneSearchService::GetSingleton().Reset();
                        OStimNet::Config::GetSingleton().InitFromConfig();
                        OStimNet::PulloutService::GetSingleton().SyncOStimPulloutSetting();
                        RegisterHotkeyInputSink();
                        OStimNet::LocationScanService::GetSingleton().OnGameReady();
                        OStimNet::RequirementsCheck::GetSingleton().NotifyOnGameReady();
                        break;

                    case SKSE::MessagingInterface::kPostLoadGame:
                        SKSE::log::info("PostLoadGame...");
                        OStimNet::Config::GetSingleton().InitFromConfig();
                        OStimNet::PulloutService::GetSingleton().SyncOStimPulloutSetting();
                        RegisterHotkeyInputSink();
                        OStimNet::LocationScanService::GetSingleton().OnGameReady();
                        OStimNet::RequirementsCheck::GetSingleton().NotifyOnGameReady();
                        break;

                    case SKSE::MessagingInterface::kDataLoaded: {
                        SKSE::log::info("Data loaded successfully.");

                        // Connect to OStim, OStimNavigator, and SkyrimNet APIs,
                        // then register all SkyrimNet decorators.
                        g_ostimThreadInterface = OstimNG_API::Thread::GetAPI(
                            "OStimNet",
                            SKSE::PluginDeclaration::GetSingleton()->GetVersion());
                        if (g_ostimThreadInterface) {
                            SKSE::log::info("OStim API connected successfully.");
                        } else {
                            SKSE::log::warn("OStim API unavailable — scene description decorator will return empty.");
                        }

                        if (ONavFindFunctions()) {
                            if (!ONavSearchSceneRAG) {
                                SKSE::log::error("OStimNavigator API connected, but ONavSearchSceneRAG is missing — OStimNavigator.dll is outdated (v2.7.0+ required)!");
                            } else if (!ONavHasDanceScenes || !ONavGetMatchingDanceTypes) {
                                SKSE::log::warn("OStimNavigator API connected, but dance exports are missing — update OStimNavigator.dll to v2.7.0+.");
                            } else if (!ONavHasVampireBiteScenes || !ONavHasCompatibleVampireBiteScene) {
                                SKSE::log::warn("OStimNavigator API connected, but vampire bite exports are missing — update OStimNavigator.dll to v2.7.0+.");
                            } else {
                                SKSE::log::info("OStimNavigator API connected successfully.");
                            }
                        } else {
                            SKSE::log::error("OStimNavigator not found — OStim Navigator v2.7.0+ is required for scene selection and descriptions.");
                        }

                        if (OStimNet::SkyrimNetIntegration::InitSkyrimNetAPI()) {
                            SKSE::log::info("SkyrimNet API v{} connected.", OStimNet::SkyrimNetIntegration::GetSkyrimNetAPIVersion());
                        } else {
                            SKSE::log::warn("SkyrimNet not found — decorator registration skipped.");
                        }

                        OStimNet::OVirginityService::GetSingleton().Initialize();
                        OStimNet::SkyrimNetIntegration::Register();
                        OStimNet::Config::GetSingleton().ApplyLogLevel();
                        OStimNet::OStimEventListener::Register();
                        OStimNet::LocationScanService::GetSingleton().Register();
                        OStimNet::PulloutService::GetSingleton().SyncOStimPulloutSetting();
                        RegisterHotkeyInputSink();
                        OStimNet::UI::UIManager::GetSingleton().Initialize();
                        OStimNet::UI::UIManager::GetSingleton().StartListeningMenuEvents();
                        OStimNet::RequirementsCheck::GetSingleton().Evaluate();
                        OStimNet::DebugConsole::Register();

                        break;
                    }

                    default:
                        break;
                }
            })) {
            SKSE::log::critical("Failed to register messaging listener.");
            return false;
        }
    } else {
        SKSE::log::critical("Messaging interface unavailable.");
        return false;
    }

    return true;
}
