#pragma once

#include <filesystem>
#include <optional>
#include <string>

#include "SKSE/Interfaces.h"

namespace OStimNet::DebugConsole {

/**
 * Captures SKSE runtime and plugin version info reported during SKSEPluginLoad.
 * Safe to call once inside SKSEPluginLoad.
 */
void CaptureLoadInfo(const SKSE::LoadInterface* skse);

/**
 * Registers the `OStimNet` (short alias `OStimNetDebug`) console command in
 * Skyrim's console command table by repurposing an unused retail-stripped dev slot.
 *
 * Usage in Skyrim console (`~`):
 *   ostimnet debug [optional note]
 *   ostimnetdebug [optional note]
 *   ostimnet status
 *   ostimnet help
 *
 * Call once from kDataLoaded.
 */
bool Register();

/**
 * Collects OStimNet/OStim/OStimNavigator/SkyrimNet/Magelight/SKSE/Papyrus logs,
 * safe non-secret configs, and a live in-memory diagnostic snapshot, writes a
 * DEFLATE-compressed .zip archive under `<SKSE log dir>/OStimNet_Debug/`, and
 * returns the absolute path to the generated archive.
 *
 * Must be called on the Skyrim main game thread.
 */
std::optional<std::filesystem::path> CreateDebugBundle(
    const std::string& note = "",
    std::string* outError = nullptr);

}  // namespace OStimNet::DebugConsole
