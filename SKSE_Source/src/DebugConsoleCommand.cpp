#include "PCH.h"

#include "DebugConsoleCommand.h"

#include "ActorUtils.h"
#include "Config.h"
#include "OVirginityService.h"
#include "RequirementsCheck.h"
#include "SkyrimNetIntegration.h"
#include "ThreadRegistry.h"
#include "api/OStimNavigator_PublicAPI.h"
#include "api/OstimNG-API-Thread.h"
#include "api/SkyrimNet_PublicAPI.h"
#include "ui/ModalManager.h"
#include "ui/UIManager.h"

#include <Windows.h>
#include <winver.h>
#include <zlib.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <mutex>
#include <nlohmann/json.hpp>
#include <sstream>
#include <string>
#include <string_view>
#include <unordered_set>
#include <vector>

#include <spdlog/spdlog.h>

namespace OStimNet::DebugConsole {

namespace {

// =============================================================================
// Captured load-time plugin metadata
// =============================================================================

struct LoadInfoSnapshot {
    uint32_t    skseVersion = 0;
    std::string runtimeVersion;
    std::vector<std::pair<std::string, std::string>> sksePluginVersions;
};

std::mutex       g_loadInfoMutex;
LoadInfoSnapshot g_loadInfo;
std::atomic<bool> g_bundleInProgress{ false };

// =============================================================================
// Small helpers
// =============================================================================

void ConsolePrintLine(const std::string& line) {
    if (auto* console = RE::ConsoleLog::GetSingleton()) {
        console->Print("%s", line.c_str());
    }
}

void ConsolePrintMultiline(const std::string& text) {
    std::istringstream iss(text);
    std::string line;
    while (std::getline(iss, line)) {
        if (!line.empty() && line.back() == '\r') {
            line.pop_back();
        }
        ConsolePrintLine(line);
    }
}

std::string ToLowerAscii(std::string_view sv) {
    std::string out(sv);
    std::transform(out.begin(), out.end(), out.begin(), [](unsigned char c) {
        return static_cast<char>(std::tolower(c));
    });
    return out;
}

std::string TrimAscii(std::string_view sv) {
    size_t start = 0;
    while (start < sv.size() && std::isspace(static_cast<unsigned char>(sv[start]))) {
        ++start;
    }
    size_t end = sv.size();
    while (end > start && std::isspace(static_cast<unsigned char>(sv[end - 1]))) {
        --end;
    }
    return std::string(sv.substr(start, end - start));
}

std::string FormatBytes(uint64_t bytes) {
    char buf[64]{};
    if (bytes >= 1024ULL * 1024ULL) {
        std::snprintf(buf, sizeof(buf), "%.2f MB", static_cast<double>(bytes) / (1024.0 * 1024.0));
    } else if (bytes >= 1024ULL) {
        std::snprintf(buf, sizeof(buf), "%.1f KB", static_cast<double>(bytes) / 1024.0);
    } else {
        std::snprintf(buf, sizeof(buf), "%llu B", static_cast<unsigned long long>(bytes));
    }
    return buf;
}

std::string FormatFormID(uint32_t formID) {
    char buf[16]{};
    std::snprintf(buf, sizeof(buf), "0x%08X", formID);
    return buf;
}

std::string FormatPackedSKSEVersion(uint32_t v) {
    char buf[48]{};
    std::snprintf(buf, sizeof(buf), "%u.%u.%u.%u",
                  (v >> 24) & 0xFFu,
                  (v >> 16) & 0xFFu,
                  (v >> 4) & 0xFFFu,
                  v & 0xFu);
    return buf;
}

std::string FormatPluginVersion(uint32_t v) {
    char buf[48]{};
    if (v <= 0xFFFFu) {
        std::snprintf(buf, sizeof(buf), "%u (0x%X)", v, v);
    } else {
        std::snprintf(buf, sizeof(buf), "%u.%u.%u.%u",
                      (v >> 24) & 0xFFu,
                      (v >> 16) & 0xFFu,
                      (v >> 8) & 0xFFu,
                      v & 0xFFu);
    }
    return buf;
}

std::tm GetLocalTimeNow() {
    std::time_t t = std::time(nullptr);
    std::tm tmLocal{};
    localtime_s(&tmLocal, &t);
    return tmLocal;
}

std::string FormatTimestampFilename(const std::tm& tmLocal) {
    char buf[32]{};
    std::snprintf(buf, sizeof(buf), "%04d-%02d-%02d_%02d-%02d-%02d",
                  tmLocal.tm_year + 1900, tmLocal.tm_mon + 1, tmLocal.tm_mday,
                  tmLocal.tm_hour, tmLocal.tm_min, tmLocal.tm_sec);
    return buf;
}

std::string FormatTimestampHuman(const std::tm& tmLocal) {
    char buf[32]{};
    std::snprintf(buf, sizeof(buf), "%04d-%02d-%02d %02d:%02d:%02d",
                  tmLocal.tm_year + 1900, tmLocal.tm_mon + 1, tmLocal.tm_mday,
                  tmLocal.tm_hour, tmLocal.tm_min, tmLocal.tm_sec);
    return buf;
}

std::string WideToUtf8(std::wstring_view ws) {
    if (ws.empty()) return {};
    int needed = ::WideCharToMultiByte(CP_UTF8, 0, ws.data(), static_cast<int>(ws.size()),
                                       nullptr, 0, nullptr, nullptr);
    if (needed <= 0) return {};
    std::string out(static_cast<size_t>(needed), '\0');
    ::WideCharToMultiByte(CP_UTF8, 0, ws.data(), static_cast<int>(ws.size()),
                          out.data(), needed, nullptr, nullptr);
    return out;
}

bool CopyTextToClipboard(const std::wstring& text) {
    if (text.empty()) return false;
    if (!::OpenClipboard(nullptr)) {
        return false;
    }
    struct ClipboardGuard {
        ~ClipboardGuard() { ::CloseClipboard(); }
    } guard;

    if (!::EmptyClipboard()) {
        return false;
    }
    const size_t bytes = (text.size() + 1) * sizeof(wchar_t);
    HGLOBAL hMem = ::GlobalAlloc(GMEM_MOVEABLE, bytes);
    if (!hMem) {
        return false;
    }
    void* dst = ::GlobalLock(hMem);
    if (!dst) {
        ::GlobalFree(hMem);
        return false;
    }
    std::memcpy(dst, text.c_str(), bytes);
    ::GlobalUnlock(hMem);

    if (!::SetClipboardData(CF_UNICODETEXT, hMem)) {
        ::GlobalFree(hMem);
        return false;
    }
    // Ownership of hMem transfers to Windows on SetClipboardData success.
    return true;
}

// Queries loaded DLL path and PE FileVersion info (if present).
struct LoadedModuleInfo {
    bool        loaded = false;
    std::string version;
    std::string path;
};

LoadedModuleInfo QueryLoadedModule(const wchar_t* moduleName) {
    LoadedModuleInfo info;
    HMODULE hMod = ::GetModuleHandleW(moduleName);
    if (!hMod) {
        return info;
    }
    info.loaded = true;

    wchar_t pathBuf[MAX_PATH * 2]{};
    DWORD pathLen = ::GetModuleFileNameW(hMod, pathBuf, static_cast<DWORD>(std::size(pathBuf)));
    if (pathLen > 0 && pathLen < std::size(pathBuf)) {
        info.path = WideToUtf8(std::wstring_view(pathBuf, pathLen));

        DWORD dummy = 0;
        DWORD verSize = ::GetFileVersionInfoSizeW(pathBuf, &dummy);
        if (verSize > 0) {
            std::vector<uint8_t> verData(verSize);
            if (::GetFileVersionInfoW(pathBuf, 0, verSize, verData.data())) {
                VS_FIXEDFILEINFO* fixed = nullptr;
                UINT fixedLen = 0;
                if (::VerQueryValueW(verData.data(), L"\\", reinterpret_cast<LPVOID*>(&fixed), &fixedLen) &&
                    fixed && fixedLen >= sizeof(VS_FIXEDFILEINFO)) {
                    char vbuf[64]{};
                    std::snprintf(vbuf, sizeof(vbuf), "%u.%u.%u.%u",
                                  HIWORD(fixed->dwFileVersionMS),
                                  LOWORD(fixed->dwFileVersionMS),
                                  HIWORD(fixed->dwFileVersionLS),
                                  LOWORD(fixed->dwFileVersionLS));
                    info.version = vbuf;
                }
            }
        }
    }
    return info;
}

std::filesystem::path GetSkseLogDirectory() {
    auto logDir = SKSE::log::log_directory();
    if (!logDir) {
        return {};
    }
    std::filesystem::path p = *logDir;
    std::error_code ec;
    if (!std::filesystem::is_directory(p, ec)) {
        p = p.parent_path();
    }
    return p;
}

// =============================================================================
// Shared-read file loader with optional line-aligned tail truncation
// =============================================================================

struct ReadFileResult {
    bool        found        = false;
    bool        ok           = false;
    bool        truncated    = false;
    uint64_t    originalSize = 0;
    std::string error;
    std::vector<uint8_t> data;
};

ReadFileResult ReadFileShared(const std::filesystem::path& path, uint64_t maxTailBytes) {
    ReadFileResult res;

    HANDLE hFile = ::CreateFileW(
        path.c_str(),
        GENERIC_READ,
        FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
        nullptr,
        OPEN_EXISTING,
        FILE_ATTRIBUTE_NORMAL | FILE_FLAG_SEQUENTIAL_SCAN,
        nullptr);

    if (hFile == INVALID_HANDLE_VALUE) {
        const DWORD err = ::GetLastError();
        if (err == ERROR_FILE_NOT_FOUND || err == ERROR_PATH_NOT_FOUND) {
            res.found = false;
            res.error = "not found";
        } else {
            res.found = true;
            res.error = "CreateFileW failed (Win32 error " + std::to_string(err) + ")";
        }
        return res;
    }

    struct HandleGuard {
        HANDLE h;
        ~HandleGuard() { ::CloseHandle(h); }
    } guard{ hFile };

    res.found = true;

    LARGE_INTEGER liSize{};
    if (!::GetFileSizeEx(hFile, &liSize) || liSize.QuadPart < 0) {
        res.error = "GetFileSizeEx failed";
        return res;
    }

    res.originalSize = static_cast<uint64_t>(liSize.QuadPart);
    uint64_t bytesToRead = res.originalSize;

    if (maxTailBytes > 0 && res.originalSize > maxTailBytes) {
        res.truncated = true;
        bytesToRead = maxTailBytes;

        LARGE_INTEGER offset{};
        offset.QuadPart = static_cast<LONGLONG>(res.originalSize - maxTailBytes);
        if (!::SetFilePointerEx(hFile, offset, nullptr, FILE_BEGIN)) {
            res.error = "SetFilePointerEx failed";
            return res;
        }
    }

    std::vector<uint8_t> raw;
    raw.reserve(static_cast<size_t>(bytesToRead));

    constexpr DWORD kChunkSize = 64 * 1024;
    uint8_t chunk[kChunkSize];
    uint64_t remaining = bytesToRead;

    while (remaining > 0) {
        DWORD toRead = static_cast<DWORD>(std::min<uint64_t>(remaining, kChunkSize));
        DWORD bytesRead = 0;
        if (!::ReadFile(hFile, chunk, toRead, &bytesRead, nullptr)) {
            const DWORD err = ::GetLastError();
            res.error = "ReadFile failed (Win32 error " + std::to_string(err) + ")";
            return res;
        }
        if (bytesRead == 0) {
            break;
        }
        raw.insert(raw.end(), chunk, chunk + bytesRead);
        remaining -= bytesRead;
    }

    if (res.truncated && !raw.empty()) {
        // Align cut to the next newline within the first 4 KB so we don't start mid-line.
        size_t cutPos = 0;
        const size_t scanLimit = std::min<size_t>(raw.size(), 4096);
        for (size_t i = 0; i < scanLimit; ++i) {
            if (raw[i] == '\n') {
                cutPos = i + 1;
                break;
            }
        }

        std::string banner =
            "[OStimNet Debug] Log truncated to keep archive compact: showing last " +
            FormatBytes(raw.size() - cutPos) + " of " + FormatBytes(res.originalSize) +
            " total.\r\n\r\n";

        res.data.reserve(banner.size() + (raw.size() - cutPos));
        res.data.insert(res.data.end(), banner.begin(), banner.end());
        res.data.insert(res.data.end(), raw.begin() + static_cast<std::ptrdiff_t>(cutPos), raw.end());
    } else {
        res.data = std::move(raw);
    }

    res.ok = true;
    return res;
}

// =============================================================================
// Standard PKZIP writer using zlib raw DEFLATE + CRC-32 (zero subprocesses)
// =============================================================================

class ZipWriter {
public:
    struct AddedEntryInfo {
        uint32_t uncompressedSize = 0;
        uint32_t compressedSize   = 0;
        uint16_t method           = 0;
    };

    bool Open(const std::filesystem::path& path, const std::tm& timestamp) {
        Close();
        m_path = path;
        m_dosTime = static_cast<uint16_t>(
            ((timestamp.tm_hour & 0x1F) << 11) |
            ((timestamp.tm_min & 0x3F) << 5) |
            ((timestamp.tm_sec / 2) & 0x1F));
        const int dosYear = std::max(timestamp.tm_year + 1900, 1980) - 1980;
        m_dosDate = static_cast<uint16_t>(
            ((dosYear & 0x7F) << 9) |
            (((timestamp.tm_mon + 1) & 0x0F) << 5) |
            (timestamp.tm_mday & 0x1F));

        m_file.open(path, std::ios::binary | std::ios::trunc);
        m_offset = 0;
        m_entries.clear();
        m_finalized = false;
        return m_file.is_open();
    }

    bool AddEntry(const std::string& archivePath,
                  const void* data,
                  size_t size,
                  AddedEntryInfo* outInfo = nullptr) {
        if (!m_file.is_open() || m_finalized) return false;
        if (size > 0xFFFFFFFFULL || m_offset > 0xFFFFFFFFULL) return false;

        std::string normName = archivePath;
        std::replace(normName.begin(), normName.end(), '\\', '/');
        if (normName.size() > 0xFFFFu) return false;

        const auto* bytes = static_cast<const uint8_t*>(data);

        // Compute CRC-32
        uLong crcVal = ::crc32(0L, Z_NULL, 0);
        if (bytes && size > 0) {
            size_t pos = 0;
            while (pos < size) {
                uInt chunk = static_cast<uInt>(std::min<size_t>(size - pos, 0x40000000u));
                crcVal = ::crc32(crcVal, bytes + pos, chunk);
                pos += chunk;
            }
        }

        // Compress with raw DEFLATE (-MAX_WBITS), falling back to STORE if larger or empty
        std::vector<uint8_t> compressed;
        uint16_t method = 0;  // 0 = STORE, 8 = DEFLATE

        if (bytes && size > 0) {
            std::vector<uint8_t> deflateBuf;
            if (DeflateRaw(bytes, size, deflateBuf) && deflateBuf.size() < size) {
                compressed = std::move(deflateBuf);
                method = 8;
            }
        }

        const uint8_t* payloadPtr = (method == 8) ? compressed.data() : bytes;
        const uint32_t compressedSize = static_cast<uint32_t>((method == 8) ? compressed.size() : size);
        const uint32_t uncompressedSize = static_cast<uint32_t>(size);
        const uint32_t localHeaderOffset = static_cast<uint32_t>(m_offset);
        const uint32_t crc32Value = static_cast<uint32_t>(crcVal);

        // Local File Header (30 bytes + filename)
        WriteU32(0x04034B50u);  // signature
        WriteU16(20u);          // version needed (2.0)
        WriteU16(0x0800u);      // UTF-8 filename flag
        WriteU16(method);
        WriteU16(m_dosTime);
        WriteU16(m_dosDate);
        WriteU32(crc32Value);
        WriteU32(compressedSize);
        WriteU32(uncompressedSize);
        WriteU16(static_cast<uint16_t>(normName.size()));
        WriteU16(0u);  // extra field length
        WriteBytes(normName.data(), normName.size());

        if (payloadPtr && compressedSize > 0) {
            WriteBytes(payloadPtr, compressedSize);
        }

        if (!m_file.good()) {
            return false;
        }

        CentralDirEntry entry;
        entry.name              = std::move(normName);
        entry.method            = method;
        entry.crc               = crc32Value;
        entry.compressedSize    = compressedSize;
        entry.uncompressedSize  = uncompressedSize;
        entry.localHeaderOffset = localHeaderOffset;
        m_entries.push_back(std::move(entry));

        if (outInfo) {
            outInfo->uncompressedSize = uncompressedSize;
            outInfo->compressedSize   = compressedSize;
            outInfo->method           = method;
        }
        return true;
    }

    bool AddTextEntry(const std::string& archivePath,
                      std::string_view text,
                      AddedEntryInfo* outInfo = nullptr) {
        return AddEntry(archivePath, text.data(), text.size(), outInfo);
    }

    bool Finalize() {
        if (!m_file.is_open() || m_finalized) return false;
        if (m_offset > 0xFFFFFFFFULL || m_entries.size() > 0xFFFFu) return false;

        const uint32_t cdOffset = static_cast<uint32_t>(m_offset);

        for (const auto& e : m_entries) {
            // Central Directory File Header (46 bytes + filename)
            WriteU32(0x02014B50u);  // signature
            WriteU16(20u);          // version made by
            WriteU16(20u);          // version needed
            WriteU16(0x0800u);      // UTF-8 filename flag
            WriteU16(e.method);
            WriteU16(m_dosTime);
            WriteU16(m_dosDate);
            WriteU32(e.crc);
            WriteU32(e.compressedSize);
            WriteU32(e.uncompressedSize);
            WriteU16(static_cast<uint16_t>(e.name.size()));
            WriteU16(0u);  // extra length
            WriteU16(0u);  // comment length
            WriteU16(0u);  // disk number start
            WriteU16(0u);  // internal attrs
            WriteU32(0u);  // external attrs
            WriteU32(e.localHeaderOffset);
            WriteBytes(e.name.data(), e.name.size());
        }

        const uint32_t cdSize = static_cast<uint32_t>(m_offset - cdOffset);

        // End of Central Directory Record (22 bytes)
        WriteU32(0x06054B50u);
        WriteU16(0u);  // disk number
        WriteU16(0u);  // disk with CD
        WriteU16(static_cast<uint16_t>(m_entries.size()));
        WriteU16(static_cast<uint16_t>(m_entries.size()));
        WriteU32(cdSize);
        WriteU32(cdOffset);
        WriteU16(0u);  // comment length

        m_file.flush();
        const bool ok = m_file.good();
        m_file.close();
        m_finalized = ok;
        return ok;
    }

    void Close() {
        if (m_file.is_open()) {
            m_file.close();
        }
    }

    uint64_t BytesWritten() const noexcept { return m_offset; }
    size_t   EntryCount() const noexcept { return m_entries.size(); }

private:
    struct CentralDirEntry {
        std::string name;
        uint16_t    method            = 0;
        uint32_t    crc               = 0;
        uint32_t    compressedSize    = 0;
        uint32_t    uncompressedSize  = 0;
        uint32_t    localHeaderOffset = 0;
    };

    static bool DeflateRaw(const uint8_t* src, size_t srcLen, std::vector<uint8_t>& out) {
        z_stream zs{};
        if (::deflateInit2(&zs, Z_DEFAULT_COMPRESSION, Z_DEFLATED, -MAX_WBITS, 8, Z_DEFAULT_STRATEGY) != Z_OK) {
            return false;
        }
        struct StreamGuard {
            z_stream* s;
            ~StreamGuard() { ::deflateEnd(s); }
        } guard{ &zs };

        zs.next_in  = const_cast<Bytef*>(reinterpret_cast<const Bytef*>(src));
        zs.avail_in = static_cast<uInt>(srcLen);

        constexpr size_t kOutChunk = 64 * 1024;
        uint8_t tmp[kOutChunk];
        out.clear();
        out.reserve(std::min<size_t>(srcLen / 4 + 256, 1024 * 1024));

        int ret = Z_OK;
        while (ret == Z_OK) {
            zs.next_out  = tmp;
            zs.avail_out = static_cast<uInt>(kOutChunk);
            ret = ::deflate(&zs, Z_FINISH);
            const size_t produced = kOutChunk - zs.avail_out;
            if (produced > 0) {
                out.insert(out.end(), tmp, tmp + produced);
            }
        }
        return ret == Z_STREAM_END;
    }

    void WriteBytes(const void* ptr, size_t len) {
        if (len == 0) return;
        m_file.write(static_cast<const char*>(ptr), static_cast<std::streamsize>(len));
        m_offset += len;
    }

    void WriteU16(uint16_t v) {
        uint8_t b[2] = {
            static_cast<uint8_t>(v & 0xFFu),
            static_cast<uint8_t>((v >> 8) & 0xFFu)
        };
        WriteBytes(b, 2);
    }

    void WriteU32(uint32_t v) {
        uint8_t b[4] = {
            static_cast<uint8_t>(v & 0xFFu),
            static_cast<uint8_t>((v >> 8) & 0xFFu),
            static_cast<uint8_t>((v >> 16) & 0xFFu),
            static_cast<uint8_t>((v >> 24) & 0xFFu)
        };
        WriteBytes(b, 4);
    }

    std::filesystem::path        m_path;
    std::ofstream                m_file;
    uint16_t                     m_dosTime   = 0;
    uint16_t                     m_dosDate   = 0;
    uint64_t                     m_offset    = 0;
    bool                         m_finalized = false;
    std::vector<CentralDirEntry> m_entries;
};

// =============================================================================
// Live Diagnostic Report Builders (must be called on the Skyrim game thread)
// =============================================================================

std::string BuildLoadOrderText() {
    std::ostringstream os;
    auto* dh = RE::TESDataHandler::GetSingleton();
    if (!dh) {
        os << "TESDataHandler unavailable.\n";
        return os.str();
    }

    const uint8_t regularCount = dh->GetLoadedModCount();
    const uint16_t lightCount  = dh->GetLoadedLightModCount();
    const auto* regularMods    = dh->GetLoadedMods();
    const auto* lightMods      = dh->GetLoadedLightMods();

    os << "# Active Plugins Load Order\n";
    os << "# Regular (ESM/ESP): " << static_cast<unsigned>(regularCount)
       << " | Light (ESL): " << lightCount << "\n\n";

    os << "[Regular Plugins]\n";
    if (regularMods) {
        for (uint8_t i = 0; i < regularCount; ++i) {
            if (const auto* f = regularMods[i]) {
                char idx[16]{};
                std::snprintf(idx, sizeof(idx), "[%02X] ", f->GetCompileIndex());
                os << idx << f->GetFilename() << "\n";
            }
        }
    }

    os << "\n[Light (ESL) Plugins]\n";
    if (lightMods) {
        for (uint16_t i = 0; i < lightCount; ++i) {
            if (const auto* f = lightMods[i]) {
                char idx[16]{};
                std::snprintf(idx, sizeof(idx), "[FE:%03X] ", f->GetSmallFileCompileIndex());
                os << idx << f->GetFilename() << "\n";
            }
        }
    }

    return os.str();
}

std::string BuildEffectiveConfigJson() {
    nlohmann::json root;
    auto& cfg = Config::GetSingleton();

    std::string rawPluginCfg = SkyrimNetIntegration::GetPluginConfig("OStimNet");
    if (!rawPluginCfg.empty()) {
        try {
            root["skyrimNetPluginConfig"] = nlohmann::json::parse(rawPluginCfg);
        } catch (...) {
            root["skyrimNetPluginConfigRaw"] = rawPluginCfg;
        }
    } else {
        root["skyrimNetPluginConfig"] = nullptr;
    }

    std::string activeLogLevel = "unknown";
    if (auto logger = spdlog::default_logger()) {
        auto sv = spdlog::level::to_string_view(logger->level());
        activeLogLevel.assign(sv.data(), sv.size());
    }

    root["effectiveRuntime"] = {
        { "activeLogLevel", activeLogLevel },
        { "isMutedEffective", cfg.IsMuted() },
        { "useDecisions", cfg.UseDecisions() },
        { "useCustomDescriptions", cfg.UseCustomDescriptions() },
        { "allowSpawnedFurniture", cfg.AllowSpawnedFurniture() },
        { "forceSlowStart", cfg.ForceSlowStart() },
        { "ostimScenesIntentRule", cfg.OstimScenesIntentRule() },
        { "gmLlmVariant", cfg.GmLlmVariant() },
        { "fastLlmVariant", cfg.FastLlmVariant() },
        { "ragQueryLlmVariant", cfg.RagQueryLlmVariant() },
        { "scheduledEvalPlayerThread", cfg.ScheduledEvalPlayerThread() },
        { "scheduledEvalNpcThreads", cfg.ScheduledEvalNpcThreads() },
        { "scheduledEvalIntervalSeconds", cfg.ScheduledEvalIntervalSeconds() },
        { "proximityPauseRadius", cfg.ProximityPauseRadius() },
        { "enableAggressiveIntent", cfg.EnableAggressiveIntent() },
        { "enableSpectators", cfg.EnableSpectators() },
        { "locationScanEnabled", cfg.LocationScanEnabled() },
        { "locationScanPlayerSelectionChance", cfg.LocationScanPlayerSelectionChance() },
        { "locationScanStartOnlyInBeds", cfg.LocationScanStartOnlyInBeds() },
        { "pulloutEnabled", cfg.PulloutEnabled() },
        { "pulloutExcitementThreshold", cfg.PulloutExcitementThreshold() },
        { "afterglowEnabled", cfg.AfterglowEnabled() },
        { "enableUndressingPlayer", cfg.EnableUndressingPlayer() },
        { "enableUndressingNpc", cfg.EnableUndressingNpc() },
        { "undressingApproachPlayer", cfg.UndressingApproachPlayer() },
        { "undressingApproachNpc", cfg.UndressingApproachNpc() },
        { "externalScenesPlayerThread", cfg.ExternalScenesPlayerThread() },
        { "externalScenesNpcThreads", cfg.ExternalScenesNpcThreads() },
        { "enableBodyPartSizeCues", cfg.EnableBodyPartSizeCues() },
        { "enableInternalClimaxPromptCue", cfg.EnableInternalClimaxPromptCue() },
        { "danceDuration", cfg.DanceDuration() },
        { "danceNpcDurationSeconds", cfg.DanceNpcDurationSeconds() },
        { "danceRequiredTags", cfg.DanceRequiredTags() },
        { "danceExcludedTags", cfg.DanceExcludedTags() },
        { "danceNoUndressing", cfg.DanceNoUndressing() },
        { "danceRestrictNavigation", cfg.DanceRestrictNavigation() },
        { "confirmStartDance", cfg.ConfirmStartDance() },
        { "confirmChangeDance", cfg.ConfirmChangeDance() },
        { "confirmStartVampireBite", cfg.ConfirmStartVampireBite() },
        { "confirmChangeVampireBite", cfg.ConfirmChangeVampireBite() },
        { "confirmEscalateToSex", cfg.ConfirmEscalateToSex() }
    };

    return root.dump(2) + "\n";
}

size_t CountJsonArrayLength(const char* rawJson) {
    if (!rawJson || rawJson[0] == '\0') return 0;
    try {
        auto parsed = nlohmann::json::parse(rawJson);
        if (parsed.is_array()) return parsed.size();
    } catch (...) {
    }
    return 0;
}

std::string BuildDiagnosticsText(const std::string& note,
                                 const std::tm& timestamp,
                                 const std::filesystem::path& skseLogDir) {
    std::ostringstream os;

    os << "========================================================================\n";
    os << "OStimNet Debug Diagnostic Snapshot\n";
    os << "========================================================================\n";
    os << "Generated:     " << FormatTimestampHuman(timestamp) << " (local)\n";
    if (!note.empty()) {
        os << "User Note:     " << note << "\n";
    }

    // 1. Runtime & Plugin Versions
    os << "\n--- 1. Runtime & Versions ---\n";
    const char* runtimeFlavor = REL::Module::IsVR() ? "VR" : (REL::Module::IsAE() ? "AE" : "SE");
    os << "Skyrim Runtime: " << REL::Module::get().version().string() << " (" << runtimeFlavor << ")\n";
    if (const auto* decl = SKSE::PluginDeclaration::GetSingleton()) {
        os << "OStimNet DLL:   " << decl->GetVersion().string() << "\n";
    }
    {
        std::lock_guard<std::mutex> lock(g_loadInfoMutex);
        if (g_loadInfo.skseVersion != 0) {
            os << "SKSE Version:   " << FormatPackedSKSEVersion(g_loadInfo.skseVersion) << "\n";
        }
        for (const auto& [name, ver] : g_loadInfo.sksePluginVersions) {
            os << "SKSE Plugin '" << name << "': " << ver << "\n";
        }
    }

    static constexpr const wchar_t* kTrackedDlls[] = {
        L"OStimNet.dll",
        L"OStim.dll",
        L"OStimNavigator.dll",
        L"SkyrimNet.dll",
        L"Magelight.dll",
        L"BodyLanguage.dll",
        L"OBody.dll"
    };
    os << "\nLoaded DLL Modules:\n";
    for (const wchar_t* dll : kTrackedDlls) {
        auto mod = QueryLoadedModule(dll);
        std::string nameUtf8 = WideToUtf8(dll);
        if (mod.loaded) {
            os << "  [LOADED]  " << nameUtf8
               << " | fileVersion=" << (mod.version.empty() ? "n/a" : mod.version)
               << " | path=" << mod.path << "\n";
        } else {
            os << "  [ABSENT]  " << nameUtf8 << "\n";
        }
    }

    // 2. Connected API Health
    os << "\n--- 2. Connected APIs & Services ---\n";
    os << "OStim Thread API:    " << (g_ostimThreadInterface ? "CONNECTED" : "UNAVAILABLE") << "\n";
    if (g_ostimThreadInterface) {
        os << "  PlayerThreadID:          " << g_ostimThreadInterface->GetPlayerThreadID()
           << " (valid=" << (g_ostimThreadInterface->IsThreadValid(g_ostimThreadInterface->GetPlayerThreadID()) ? "true" : "false") << ")\n";
        os << "  UnrestrictedNavigation:  " << (g_ostimThreadInterface->IsUnrestrictedNavigation() ? "true" : "false") << "\n";
        os << "  IntendedSexOnly:         " << (g_ostimThreadInterface->IsIntendedSexOnly() ? "true" : "false") << "\n";
        os << "  FutaSettings:            sos=" << (ActorUtils::detail::IsSoSInstalled() ? "1" : "0")
           << " useSoSSex=" << (ActorUtils::detail::ReadOStimGlobalBool(0xE04, true) ? "1" : "0")
           << " tng=" << (ActorUtils::detail::IsTNGInstalled() ? "1" : "0")
           << " useTNGSex=" << (ActorUtils::detail::ReadOStimGlobalBool(0xECC, true) ? "1" : "0")
           << " futaUseMaleRole=" << (ActorUtils::detail::ReadOStimGlobalBool(0xE48, true) ? "1" : "0")
           << " effectiveFutaMaleRole=" << (ActorUtils::IsFutaMaleRoleEnabled() ? "true" : "false") << "\n";
    }

    const bool onavConnected = (ONavBuildSceneDescription != nullptr);
    os << "OStimNavigator API:  " << (onavConnected ? "CONNECTED" : "UNAVAILABLE") << "\n";
    if (onavConnected) {
        os << "  ONavIsRagReady:          " << (ONavIsRagReady ? (ONavIsRagReady() ? "true" : "false") : "export missing") << "\n";
        os << "  ONavSearchSceneRAG:      " << (ONavSearchSceneRAG ? "available" : "missing") << "\n";
        os << "  ONavSearchScenesTopKRAG: " << (ONavSearchScenesTopKRAG ? "available" : "missing") << "\n";
        os << "  ONavHasDanceScenes:      " << (ONavHasDanceScenes ? "available" : "missing") << "\n";
        os << "  ONavGetMatchingDanceTypes: " << (ONavGetMatchingDanceTypes ? "available" : "missing") << "\n";
        os << "  ONavHasVampireBiteScenes: " << (ONavHasVampireBiteScenes ? "available" : "missing") << "\n";
        os << "  ONavHasCompatibleVampireBiteScene: " << (ONavHasCompatibleVampireBiteScene ? "available" : "missing") << "\n";
        if (ONavGetAllPositions) {
            const char* posJson = ONavGetAllPositions();
            os << "  Loaded Positions Count:  " << CountJsonArrayLength(posJson) << "\n";
        }
        if (ONavGetAllActions) {
            const char* allActJson = ONavGetAllActions("");
            const char* sexActJson = ONavGetAllActions("sexual");
            os << "  Loaded Actions Count:    " << CountJsonArrayLength(allActJson)
               << " (sexual=" << CountJsonArrayLength(sexActJson) << ")\n";
        }
    }

    const int snApiVer = SkyrimNetIntegration::GetSkyrimNetAPIVersion();
    os << "SkyrimNet API:       " << (snApiVer > 0 ? ("CONNECTED (v" + std::to_string(snApiVer) + ")") : "UNAVAILABLE") << "\n";
    if (snApiVer > 0) {
        os << "  MemorySystemReady:       " << (PublicIsMemorySystemReady ? (PublicIsMemorySystemReady() ? "true" : "false") : "n/a") << "\n";
        os << "  CustomPromptToLLM (v8):  " << (PublicSendCustomPromptToLLM ? "available" : "missing") << "\n";
        os << "  CustomDecision (v12):    " << (PublicSendCustomDecisionToLLM ? "available" : "missing") << "\n";
        os << "  EmbedTextsAsync (v16):   " << (PublicEmbedTextsAsync ? "available" : "missing") << "\n";
        if (PublicGetEmbeddingProducerInfo) {
            char fp[512]{};
            int dim = 0;
            bool embReady = PublicGetEmbeddingProducerInfo(fp, sizeof(fp), &dim);
            os << "  EmbeddingProducer:       ready=" << (embReady ? "true" : "false")
               << " dim=" << dim
               << " fingerprint='" << fp << "'\n";
        }
    }

    auto& ui = UI::UIManager::GetSingleton();
    auto& modals = UI::ModalManager::GetSingleton();
    os << "Magelight UI:        initialized=" << (ui.IsInitialized() ? "true" : "false")
       << " domReady=" << (ui.IsDomReady() ? "true" : "false")
       << " focusOwned=" << (ui.IsFocusOwned() ? "true" : "false")
       << " modalBlocked=" << (ui.IsModalDisplayBlocked() ? "true" : "false")
       << " sceneTransitionHold=" << (ui.IsInSceneTransitionWindow() ? "true" : "false")
       << " activeModal=" << (modals.HasActiveModal() ? modals.GetActiveModalId() : "none")
       << " queuedModals=" << modals.GetQueuedModalCount() << "\n";

    const auto reqIssues = RequirementsCheck::GetSingleton().GetIssues();
    os << "Requirements Check:  " << (reqIssues.empty() ? "OK" : (std::to_string(reqIssues.size()) + " issue(s)")) << "\n";
    for (const auto& issue : reqIssues) {
        const char* sev = (issue.severity == RequirementSeverity::Critical) ? "CRITICAL" : "WARNING";
        os << "  [" << sev << "] " << issue.dependency << ": " << issue.summary << "\n";
    }

    os << "OVirginity Service:  " << (OVirginityService::GetSingleton().IsLoaded() ? "LOADED" : "not loaded") << "\n";

    // Key ESP/ESM presence check
    if (auto* dh = RE::TESDataHandler::GetSingleton()) {
        static constexpr const char* kKeyPlugins[] = {
            "TT_OStimNet.esp",
            "OStim.esp",
            "SkyrimNet.esp",
            "OVirginity.esp",
            "OCum.esp",
            "OBody.esp"
        };
        os << "\nKey ESP/ESM Status:\n";
        for (const char* esp : kKeyPlugins) {
            if (const auto* f = dh->LookupModByName(esp)) {
                char idx[24]{};
                if (f->IsLight()) {
                    std::snprintf(idx, sizeof(idx), "FE:%03X", f->GetSmallFileCompileIndex());
                } else {
                    std::snprintf(idx, sizeof(idx), "%02X", f->GetCompileIndex());
                }
                os << "  [LOADED]  " << esp << " (index=" << idx << ")\n";
            } else {
                os << "  [ABSENT]  " << esp << "\n";
            }
        }
    }

    // 3. Active Logging & Key Runtime Config
    os << "\n--- 3. Active Logging & Key Config ---\n";
    if (auto logger = spdlog::default_logger()) {
        auto sv = spdlog::level::to_string_view(logger->level());
        os << "OStimNet Log Level:   " << std::string_view(sv.data(), sv.size()) << "\n";
    }
    auto& cfg = Config::GetSingleton();
    os << "Muted (Effective):    " << (cfg.IsMuted() ? "true" : "false") << "\n";
    os << "UseDecisions:         " << (cfg.UseDecisions() ? "true" : "false") << "\n";
    os << "LLM Variants:         gm='" << cfg.GmLlmVariant()
       << "' fast='" << cfg.FastLlmVariant()
       << "' ragQuery='" << cfg.RagQueryLlmVariant() << "'\n";
    os << "Scheduled Eval:       player=" << (cfg.ScheduledEvalPlayerThread() ? "true" : "false")
       << " npc=" << (cfg.ScheduledEvalNpcThreads() ? "true" : "false")
       << " interval=" << cfg.ScheduledEvalIntervalSeconds() << "s\n";
    os << "Location Scan:        enabled=" << (cfg.LocationScanEnabled() ? "true" : "false")
       << " playerChance='" << cfg.LocationScanPlayerSelectionChance() << "'\n";
    os << "Pullout / Afterglow:  pullout=" << (cfg.PulloutEnabled() ? "true" : "false")
       << " afterglow=" << (cfg.AfterglowEnabled() ? "true" : "false")
       << " aggressive=" << (cfg.EnableAggressiveIntent() ? "true" : "false") << "\n";

    // 4. Player State
    os << "\n--- 4. Player State ---\n";
    if (auto* player = RE::PlayerCharacter::GetSingleton()) {
        const char* pName = player->GetDisplayFullName();
        os << "Player:      " << (pName ? pName : "<null>")
           << " (" << FormatFormID(player->GetFormID()) << ")\n";
        if (auto* cell = player->GetParentCell()) {
            const char* cName = cell->GetName();
            const char* cEdid = cell->GetFormEditorID();
            os << "Cell:        '" << (cName ? cName : "") << "' edid='" << (cEdid ? cEdid : "")
               << "' (" << FormatFormID(cell->GetFormID())
               << ", interior=" << (cell->IsInteriorCell() ? "true" : "false") << ")\n";
        }
        if (auto* loc = player->GetCurrentLocation()) {
            const char* lName = loc->GetName();
            os << "Location:    '" << (lName ? lName : "") << "' (" << FormatFormID(loc->GetFormID()) << ")\n";
        }
        if (auto* ws = player->GetWorldspace()) {
            const char* wName = ws->GetName();
            const char* wEdid = ws->GetFormEditorID();
            os << "Worldspace:  '" << (wName ? wName : "") << "' edid='" << (wEdid ? wEdid : "")
               << "' (" << FormatFormID(ws->GetFormID()) << ")\n";
        }
        os << "Flags:       inCombat=" << (player->IsInCombat() ? "true" : "false")
           << " sneaking=" << (player->IsSneaking() ? "true" : "false")
           << " sitSleepState=" << static_cast<int>(player->AsActorState()->GetSitSleepState()) << "\n";
    } else {
        os << "PlayerCharacter unavailable (main menu or loading).\n";
    }

    // 5. Active Threads (OStimNet ThreadRegistry + Live OStim Thread API)
    os << "\n--- 5. Active OStim / OStimNet Threads ---\n";
    auto overview = ThreadDataStore::GetSingleton().GetDebugOverview();
    os << "Tracked Threads: " << overview.threads.size()
       << " | Pending Claim Tokens: " << overview.pendingClaimCount
       << " | Active Transient Cues: " << overview.activeCueCount << "\n";

    std::unordered_set<uint32_t> reportedThreadIds;
    for (const auto& t : overview.threads) {
        if (t.threadID >= 0) {
            reportedThreadIds.insert(static_cast<uint32_t>(t.threadID));
        }
        os << "\n[Thread " << t.threadID << "]\n";
        os << "  Phase:             " << ThreadPhaseToString(t.phase)
           << " | isOStimNet=" << (t.isOStimNet ? "true" : "false")
           << " | type=" << ThreadTypeToString(t.threadType)
           << " | sexual=" << (t.sexual.has_value() ? (*t.sexual ? "true" : "false") : "unset")
           << " | intent=" << IntentToString(t.intent) << " (set=" << (t.intentHasBeenSet ? "true" : "false") << ")\n";
        os << "  Undressing:        " << (t.isUndressing ? "true" : "false")
           << " | continuation=" << (t.continuation ? "true" : "false")
           << " | speed=" << t.currentSpeed
           << " | paceTier='" << t.lastPaceTier << "'\n";
        os << "  LastSceneID:       '" << t.lastSceneID
           << "' | currentPos='" << t.currentPosition
           << "' | visitedScenes=" << t.visitedSceneCount
           << " | transitionGen=" << t.transitionGen << "\n";
        os << "  Pullout:           decision=" << PulloutDecisionToString(t.pulloutDecision)
           << " stallActive=" << (t.pulloutStallActive ? "true" : "false")
           << " evalPending=" << (t.pulloutEvaluationPending ? "true" : "false")
           << " evalDoneCycle=" << (t.pulloutEvaluatedForCycle ? "true" : "false")
           << " cueFired=" << (t.pulloutCueFired ? "true" : "false") << "\n";
        os << "  Spectators:        " << t.spectatorCount
           << " | Main: [" << t.mainActorNames << "]"
           << " | Secondary: [" << t.secondaryActorNames << "]\n";
        if (!t.neutralActorNames.empty()) {
            os << "  NeutralActors:     " << t.neutralActorNames << "\n";
        }
        if (!t.notablePhysicalTraits.empty()) {
            os << "  PhysicalTraits:    " << t.notablePhysicalTraits << "\n";
        }
        if (!t.lastSceneDescription.empty()) {
            os << "  LastDescription:   " << t.lastSceneDescription << "\n";
        }

        // Live OStim query for this thread
        if (g_ostimThreadInterface && t.threadID >= 0) {
            const uint32_t tid = static_cast<uint32_t>(t.threadID);
            const bool valid = g_ostimThreadInterface->IsThreadValid(tid);
            os << "  OStim Live:        valid=" << (valid ? "true" : "false");
            if (valid) {
                const char* sid = g_ostimThreadInterface->GetCurrentSceneID(tid);
                const char* nname = g_ostimThreadInterface->GetCurrentNodeName(tid);
                os << " sceneID='" << (sid ? sid : "")
                   << "' nodeName='" << (nname ? nname : "")
                   << "' speed=" << g_ostimThreadInterface->GetCurrentSpeed(tid)
                   << "/" << g_ostimThreadInterface->GetMaxSpeed(tid)
                   << " transition=" << (g_ostimThreadInterface->IsTransition(tid) ? "true" : "false")
                   << " sequence=" << (g_ostimThreadInterface->IsInSequence(tid) ? "true" : "false")
                   << " autoMode=" << (g_ostimThreadInterface->IsAutoMode(tid) ? "true" : "false")
                   << " playerCtrlDisabled=" << (g_ostimThreadInterface->IsPlayerControlDisabled(tid) ? "true" : "false");
            }
            os << "\n";

            if (valid) {
                OstimNG_API::Thread::ActorData actors[16]{};
                uint32_t count = g_ostimThreadInterface->GetActors(tid, actors, 16);
                for (uint32_t i = 0; i < count; ++i) {
                    std::string actorName = (i < t.actorNames.size()) ? t.actorNames[i] : "";
                    if (actorName.empty()) {
                        if (auto* a = RE::TESForm::LookupByID<RE::Actor>(actors[i].formID)) {
                            if (const char* dn = a->GetDisplayFullName()) actorName = dn;
                        }
                    }
                    bool busy = (PublicIsActorBusy != nullptr) && PublicIsActorBusy(actors[i].formID);
                    os << "    Slot " << i << ": " << actorName
                       << " (" << FormatFormID(actors[i].formID) << ")"
                       << " female=" << (actors[i].isFemale ? "1" : "0")
                       << " schlong=" << (actors[i].hasSchlong ? "1" : "0")
                       << " excitement=" << std::fixed << std::setprecision(1) << actors[i].excitement
                       << " climaxes=" << actors[i].timesClimaxed
                       << " snBusy=" << (busy ? "true" : "false") << "\n";
                }
            }
        } else if (!t.actorFormIDs.empty()) {
            for (size_t i = 0; i < t.actorFormIDs.size(); ++i) {
                std::string nm = (i < t.actorNames.size()) ? t.actorNames[i] : "";
                os << "    Actor " << i << ": " << nm << " (" << FormatFormID(t.actorFormIDs[i]) << ")\n";
            }
        }

        if (!t.timeline.empty()) {
            os << "  Timeline (" << t.timeline.size() << " entries):\n";
            for (const auto& entry : t.timeline) {
                os << "    - [" << TimelineEntryKindToLabel(entry.kind) << "]";
                if (!entry.sceneID.empty()) os << " (" << entry.sceneID << ")";
                if (!entry.paceAnnotation.empty()) os << " <" << entry.paceAnnotation << ">";
                os << " " << entry.text << "\n";
            }
        }
    }

    // Also report player's OStim thread if OStim says it's active but ThreadRegistry doesn't track it
    if (g_ostimThreadInterface) {
        const uint32_t playerTid = g_ostimThreadInterface->GetPlayerThreadID();
        if (g_ostimThreadInterface->IsThreadValid(playerTid) && !reportedThreadIds.count(playerTid)) {
            const char* sid = g_ostimThreadInterface->GetCurrentSceneID(playerTid);
            os << "\n[Untracked OStim Player Thread " << playerTid << "]\n";
            os << "  sceneID='" << (sid ? sid : "")
               << "' actors=" << g_ostimThreadInterface->GetActorCount(playerTid)
               << " speed=" << g_ostimThreadInterface->GetCurrentSpeed(playerTid)
               << "/" << g_ostimThreadInterface->GetMaxSpeed(playerTid) << "\n";
        }
    }

    // 6. Content & Installation Health Checks
    os << "\n--- 6. Content & Installation Health ---\n";
    auto listDirSummary = [&](const char* label, const std::filesystem::path& dir, bool dirsOnly) {
        std::error_code ec;
        if (!std::filesystem::exists(dir, ec)) {
            os << label << ": MISSING (" << dir.string() << ")\n";
            return;
        }
        std::vector<std::string> names;
        for (const auto& entry : std::filesystem::directory_iterator(dir, ec)) {
            if (dirsOnly && !entry.is_directory(ec)) continue;
            if (!dirsOnly && !entry.is_regular_file(ec)) continue;
            names.push_back(WideToUtf8(entry.path().filename().wstring()));
        }
        std::sort(names.begin(), names.end());
        os << label << ": " << names.size() << " item(s)\n";
        for (const auto& n : names) {
            os << "  - " << n << "\n";
        }
    };

    listDirSummary("OStim Scene Packs (Data/SKSE/Plugins/OStim/scenes)",
                   "Data/SKSE/Plugins/OStim/scenes", true);
    listDirSummary("OStimNet Animation Descriptions (Data/SKSE/Plugins/OStimNet/animationsDescriptions)",
                   "Data/SKSE/Plugins/OStimNet/animationsDescriptions", false);

    // Check scene_embeddings.bin cache
    {
        std::error_code ec;
        std::filesystem::path embPath = "Data/SKSE/Plugins/OStimNet/scene_embeddings.bin";
        if (std::filesystem::exists(embPath, ec)) {
            auto sz = std::filesystem::file_size(embPath, ec);
            os << "RAG Embeddings Cache (scene_embeddings.bin): PRESENT (" << FormatBytes(sz) << ")\n";
        } else {
            os << "RAG Embeddings Cache (scene_embeddings.bin): ABSENT\n";
        }
    }

    // Check Beta 25 external content roots
    auto checkExternalRoot = [&](const char* name, const std::filesystem::path& p) {
        std::error_code ec;
        if (!std::filesystem::exists(p, ec)) {
            os << "External Content Root '" << name << "': MISSING\n";
            return;
        }
        size_t fileCount = 0;
        for (const auto& entry : std::filesystem::recursive_directory_iterator(p, ec)) {
            if (entry.is_regular_file(ec)) ++fileCount;
        }
        os << "External Content Root '" << name << "': PRESENT (" << fileCount << " files)\n";
    };
    checkExternalRoot("tetherball88.ostimnet", "Data/SKSE/Plugins/SkyrimNet/external/tetherball88.ostimnet");
    checkExternalRoot("tetherball88.ostimnavigator", "Data/SKSE/Plugins/SkyrimNet/external/tetherball88.ostimnavigator");

    // Check for stale legacy prompt overrides shadowing Beta 25 external prompts
    {
        std::error_code ec;
        std::filesystem::path legacyPrompts = "Data/SKSE/Plugins/SkyrimNet/prompts";
        std::vector<std::string> staleEntries;
        if (std::filesystem::exists(legacyPrompts, ec)) {
            for (const auto& entry : std::filesystem::directory_iterator(legacyPrompts, ec)) {
                std::string fname = WideToUtf8(entry.path().filename().wstring());
                std::string lower = ToLowerAscii(fname);
                if (lower.find("ostimnet") != std::string::npos || lower.find("ostim") != std::string::npos) {
                    staleEntries.push_back(fname + (entry.is_directory(ec) ? "/" : ""));
                }
            }
        }
        std::sort(staleEntries.begin(), staleEntries.end());
        if (staleEntries.empty()) {
            os << "Legacy Prompt Overrides (Data/SKSE/Plugins/SkyrimNet/prompts/ostim*): none detected\n";
        } else {
            os << "WARNING - Legacy Prompt Overrides Detected (may shadow Beta 25 external prompts):\n";
            for (const auto& s : staleEntries) {
                os << "  ! " << s << "\n";
            }
        }
    }

    // Check for recent crash logs (within last 24 hours) in SKSE log dir (name & timestamp only)
    if (!skseLogDir.empty()) {
        std::error_code ec;
        const auto nowSys = std::filesystem::file_time_type::clock::now();
        std::vector<std::string> recentCrashes;
        for (const auto& entry : std::filesystem::directory_iterator(skseLogDir, ec)) {
            if (!entry.is_regular_file(ec)) continue;
            std::string fname = WideToUtf8(entry.path().filename().wstring());
            std::string lower = ToLowerAscii(fname);
            if (lower.rfind("crash-", 0) == 0 && lower.ends_with(".log")) {
                auto ftime = entry.last_write_time(ec);
                if (!ec && (nowSys - ftime) <= std::chrono::hours(24)) {
                    auto sz = entry.file_size(ec);
                    recentCrashes.push_back(fname + " (" + FormatBytes(sz) + ")");
                }
            }
        }
        if (!recentCrashes.empty()) {
            std::sort(recentCrashes.begin(), recentCrashes.end());
            os << "\nRecent Crash Logs (< 24h in SKSE dir, not bundled automatically):\n";
            for (const auto& c : recentCrashes) {
                os << "  - " << c << "\n";
            }
        }
    }

    return os.str();
}

// =============================================================================
// Console `ostimnet status` lightweight summary
// =============================================================================

void PrintStatusToConsole() {
    std::ostringstream os;
    const auto* decl = SKSE::PluginDeclaration::GetSingleton();
    os << "[OStimNet] v" << (decl ? decl->GetVersion().string() : "?")
       << " | Skyrim " << REL::Module::get().version().string() << "\n";

    const bool onavReady       = (ONavBuildSceneDescription != nullptr);
    const bool onavHasRag      = (ONavSearchSceneRAG != nullptr);
    const bool onavHasDance    = (ONavHasDanceScenes != nullptr && ONavGetMatchingDanceTypes != nullptr);
    const bool onavHasVampBite = (ONavHasVampireBiteScenes != nullptr && ONavHasCompatibleVampireBiteScene != nullptr);
    const bool ragReady        = (ONavIsRagReady != nullptr && ONavIsRagReady());
    const int  snVer           = SkyrimNetIntegration::GetSkyrimNetAPIVersion();
    auto& ui                   = UI::UIManager::GetSingleton();
    auto& modals               = UI::ModalManager::GetSingleton();
    auto& cfg                  = Config::GetSingleton();

    const char* onavStatus = "MISSING";
    if (onavReady) {
        if (!onavHasRag) {
            onavStatus = "OUTDATED (< v2.5.0, missing RAG)";
        } else if (!onavHasDance) {
            onavStatus = "OUTDATED (< v2.6.0, missing Dance)";
        } else if (!onavHasVampBite) {
            onavStatus = "OUTDATED (< v2.7.0, missing Vampire Bite)";
        } else {
            onavStatus = ragReady ? "OK (RAG ready)" : "OK (RAG not ready)";
        }
    }

    os << "  APIs: OStim=" << (g_ostimThreadInterface ? "OK" : "MISSING")
       << " | OStimNavigator=" << onavStatus
       << " | SkyrimNet=" << (snVer > 0 ? ("v" + std::to_string(snVer)) : "MISSING")
       << " | Magelight=" << (ui.IsInitialized() ? (ui.IsDomReady() ? "OK" : "init/no-DOM") : "OFF") << "\n";

    const auto reqIssues = RequirementsCheck::GetSingleton().GetIssues();
    if (!reqIssues.empty()) {
        os << "  Requirements WARNING (" << reqIssues.size() << "):\n";
        for (const auto& issue : reqIssues) {
            os << "    - " << issue.dependency << ": " << issue.summary << "\n";
        }
    }

    os << "  State: muted=" << (cfg.IsMuted() ? "true" : "false")
       << " | decisions=" << (cfg.UseDecisions() ? "true" : "false")
       << " | activeModal=" << (modals.HasActiveModal() ? modals.GetActiveModalId() : "none") << "\n";

    auto overview = ThreadDataStore::GetSingleton().GetDebugOverview();
    os << "  Threads: " << overview.threads.size()
       << " tracked (pendingClaims=" << overview.pendingClaimCount << ")";
    if (g_ostimThreadInterface) {
        uint32_t ptid = g_ostimThreadInterface->GetPlayerThreadID();
        if (g_ostimThreadInterface->IsThreadValid(ptid)) {
            const char* sid = g_ostimThreadInterface->GetCurrentSceneID(ptid);
            os << " | PlayerThread=" << ptid << " scene='" << (sid ? sid : "") << "'";
        }
    }
    os << "\n";

    for (const auto& t : overview.threads) {
        os << "    - Thread " << t.threadID
           << ": phase=" << ThreadPhaseToString(t.phase)
           << " ostimnet=" << (t.isOStimNet ? "1" : "0")
           << " sexual=" << (t.sexual.has_value() ? (*t.sexual ? "1" : "0") : "?")
           << " intent=" << IntentToString(t.intent)
           << " scene='" << t.lastSceneID << "'\n";
    }
    os << "  Run 'ostimnet debug' (or 'ostimnetdebug') to export a full debug .zip archive.";

    ConsolePrintMultiline(os.str());
}

void PrintHelpToConsole() {
    ConsolePrintLine("[OStimNet] Console commands:");
    ConsolePrintLine("  ostimnet debug [note]   - Zip logs, configs & live diagnostics and output the .zip path");
    ConsolePrintLine("  ostimnetdebug [note]    - Short alias for 'ostimnet debug'");
    ConsolePrintLine("  ostimnet status         - Print live OStimNet API & active thread status");
    ConsolePrintLine("  ostimnet help           - Show this help message");
}

// =============================================================================
// Console Command Execute Callback
// =============================================================================

std::string ExtractFirstTokenLower(const std::string& cmdLine) {
    std::string trimmed = TrimAscii(cmdLine);
    size_t pos = 0;
    while (pos < trimmed.size() && !std::isspace(static_cast<unsigned char>(trimmed[pos]))) {
        ++pos;
    }
    return ToLowerAscii(trimmed.substr(0, pos));
}

bool ExecuteConsoleCommand(
    const RE::SCRIPT_PARAMETER* a_paramInfo,
    RE::SCRIPT_FUNCTION::ScriptData* a_scriptData,
    RE::TESObjectREFR* a_thisObj,
    RE::TESObjectREFR* a_containingObj,
    RE::Script* a_scriptObj,
    RE::ScriptLocals* a_locals,
    [[maybe_unused]] double& a_result,
    std::uint32_t& a_opcodeOffsetPtr) {

    char rawArg1[1024]{};
    char rawArg2[1024]{};
    if (!RE::Script::ParseParameters(a_paramInfo, a_scriptData, a_opcodeOffsetPtr,
                                     a_thisObj, a_containingObj, a_scriptObj, a_locals,
                                     rawArg1, rawArg2)) {
        ConsolePrintLine("[OStimNet] Failed to parse console command arguments.");
        return true;
    }

    const std::string invokedName = a_scriptObj ? ExtractFirstTokenLower(a_scriptObj->GetCommand()) : "";
    const std::string arg1 = TrimAscii(rawArg1);
    const std::string arg2 = TrimAscii(rawArg2);
    const std::string sub  = ToLowerAscii(arg1);

    // `ostimnetdebug [note]` runs the debug bundle immediately
    if (invokedName == "ostimnetdebug") {
        std::string note = arg1;
        if (!arg2.empty()) {
            if (!note.empty()) note += " ";
            note += arg2;
        }
        std::string err;
        if (!CreateDebugBundle(note, &err).has_value()) {
            ConsolePrintLine("[OStimNet] ERROR creating debug archive: " + err);
        }
        return true;
    }

    if (sub == "debug") {
        std::string err;
        if (!CreateDebugBundle(arg2, &err).has_value()) {
            ConsolePrintLine("[OStimNet] ERROR creating debug archive: " + err);
        }
        return true;
    }

    if (sub == "status") {
        PrintStatusToConsole();
        return true;
    }

    if (sub.empty() || sub == "help" || sub == "?") {
        PrintHelpToConsole();
        return true;
    }

    ConsolePrintLine("[OStimNet] Unknown subcommand '" + arg1 + "'.");
    PrintHelpToConsole();
    return true;
}

}  // namespace

// =============================================================================
// Public API
// =============================================================================

void CaptureLoadInfo(const SKSE::LoadInterface* skse) {
    if (!skse) return;
    std::lock_guard<std::mutex> lock(g_loadInfoMutex);
    g_loadInfo.skseVersion    = skse->SKSEVersion();
    g_loadInfo.runtimeVersion = skse->RuntimeVersion().string();
    g_loadInfo.sksePluginVersions.clear();

    static constexpr const char* kPluginsToQuery[] = {
        "OStim",
        "OStimNavigator",
        "SkyrimNet",
        "Magelight",
        "BodyLanguage",
        "OBody"
    };
    for (const char* pluginName : kPluginsToQuery) {
        if (const auto* info = skse->GetPluginInfo(pluginName)) {
            g_loadInfo.sksePluginVersions.emplace_back(pluginName, FormatPluginVersion(info->version));
        }
    }
}

bool Register() {
    // Prioritized list of Bethesda debug-build-only retail-stripped console slots.
    // Avoids ShowRenderPasses (used by hdtSMP64) and BetaComment (restored by CCExtender).
    static constexpr const char* kCandidateSlots[] = {
        "OutputMemContexts",
        "OutputMemStats",
        "AddWatchAddress",
        "RemoveWatchAddress",
        "OutputAllocations",
        "DumpModelMap",
        "DumpTexturePalette",
        "TestCode"
    };

    RE::SCRIPT_FUNCTION* slot = nullptr;
    const char* hijackedName = nullptr;
    for (const char* candidate : kCandidateSlots) {
        if (auto* found = RE::SCRIPT_FUNCTION::LocateConsoleCommand(candidate)) {
            slot = found;
            hijackedName = candidate;
            break;
        }
    }

    if (!slot) {
        SKSE::log::error("DebugConsoleCommand: failed to locate an unused console command slot.");
        return false;
    }

    static RE::SCRIPT_PARAMETER s_params[2]{};
    s_params[0].paramName = "Subcommand (optional)";
    s_params[0].paramType = RE::SCRIPT_PARAM_TYPE::kChar;
    s_params[0].optional  = true;
    s_params[1].paramName = "Note (optional)";
    s_params[1].paramType = RE::SCRIPT_PARAM_TYPE::kChar;
    s_params[1].optional  = true;

    // Ensure standard default parameter compiler (matches vanilla string-taking console commands)
    if (auto* refCmd = RE::SCRIPT_FUNCTION::LocateConsoleCommand("SaveGame")) {
        slot->compileFunction = refCmd->compileFunction;
    } else if (auto* tgmCmd = RE::SCRIPT_FUNCTION::LocateConsoleCommand("ToggleGodMode")) {
        slot->compileFunction = tgmCmd->compileFunction;
    }

    slot->functionName        = "OStimNet";
    slot->shortName           = "OStimNetDebug";
    slot->helpString          = "OStimNet debug bundle tool. Usage: ostimnet debug [note] | ostimnetdebug [note] | ostimnet status";
    slot->referenceFunction   = false;
    slot->SetParameters(s_params);
    slot->executeFunction     = ExecuteConsoleCommand;
    slot->conditionFunction   = nullptr;
    slot->editorFilter        = false;
    slot->invalidatesCellList = false;

    SKSE::log::info("DebugConsoleCommand: registered 'OStimNet' (alias 'OStimNetDebug') using slot '{}'", hijackedName);
    return true;
}

std::optional<std::filesystem::path> CreateDebugBundle(
    const std::string& note,
    std::string* outError) {

    bool expected = false;
    if (!g_bundleInProgress.compare_exchange_strong(expected, true)) {
        if (outError) *outError = "Debug bundle export is already in progress.";
        return std::nullopt;
    }
    struct ProgressGuard {
        ~ProgressGuard() { g_bundleInProgress.store(false); }
    } progressGuard;

    const auto tStart = std::chrono::steady_clock::now();

    // Flush our own logger before reading OStimNet.log so the very latest lines are captured.
    SKSE::log::info("DebugConsoleCommand: starting debug bundle export (note='{}')", note);
    if (auto logger = spdlog::default_logger()) {
        logger->flush();
    }

    const std::filesystem::path skseLogDir = GetSkseLogDirectory();
    if (skseLogDir.empty()) {
        if (outError) *outError = "SKSE log directory is unavailable.";
        SKSE::log::error("DebugConsoleCommand: SKSE log directory unavailable");
        return std::nullopt;
    }

    const std::filesystem::path myGamesDir = skseLogDir.parent_path();
    const std::filesystem::path outDir = skseLogDir / L"OStimNet_Debug";

    std::error_code ec;
    std::filesystem::create_directories(outDir, ec);
    if (ec) {
        if (outError) *outError = "Failed to create output folder '" + WideToUtf8(outDir.wstring()) + "': " + ec.message();
        SKSE::log::error("DebugConsoleCommand: failed to create output folder: {}", ec.message());
        return std::nullopt;
    }

    const std::tm nowTm = GetLocalTimeNow();
    const std::string zipFilename = "OStimNet_Debug_" + FormatTimestampFilename(nowTm) + ".zip";
    const std::filesystem::path zipPath = outDir / zipFilename;

    ZipWriter zip;
    if (!zip.Open(zipPath, nowTm)) {
        if (outError) *outError = "Failed to open zip file for writing: " + WideToUtf8(zipPath.wstring());
        SKSE::log::error("DebugConsoleCommand: failed to open zip '{}'", WideToUtf8(zipPath.wstring()));
        return std::nullopt;
    }

    struct BundleSpec {
        std::string           archivePath;
        std::filesystem::path sourcePath;
        uint64_t              maxTailBytes;  // 0 = full file
        bool                  coreLog;       // highlighted in console if missing
    };

    constexpr uint64_t MB = 1024ULL * 1024ULL;
    const wchar_t* skseCoreLogName = REL::Module::IsVR() ? L"sksevr.log" : L"skse64.log";
    const std::string skseCoreArchiveName = REL::Module::IsVR() ? "logs/sksevr.log" : "logs/skse64.log";

    // Curated list of logs and safe non-secret configs (NEVER includes OpenRouter.yaml / Auth.yaml / TTS API key configs).
    const std::vector<BundleSpec> specs = {
        // Core SKSE plugin logs
        { "logs/OStimNet.log",                         skseLogDir / L"OStimNet.log",       16 * MB, true  },
        { "logs/OStim.log",                            skseLogDir / L"OStim.log",          16 * MB, true  },
        { "logs/OStimNavigator.log",                   skseLogDir / L"OStimNavigator.log", 16 * MB, true  },
        { "logs/SkyrimNet.log",                        skseLogDir / L"SkyrimNet.log",      12 * MB, true  },
        { "logs/Magelight.log",                        skseLogDir / L"Magelight.log",       8 * MB, false },
        { skseCoreArchiveName,                         skseLogDir / skseCoreLogName,        4 * MB, false },
        { "logs/BodyLanguage.log",                     skseLogDir / L"BodyLanguage.log",    4 * MB, false },

        // Active Papyrus script log (if Papyrus logging is enabled)
        { "logs/Papyrus.0.log",                        myGamesDir / L"Logs" / L"Script" / L"Papyrus.0.log", 8 * MB, false },

        // Active SkyrimNet LLM prompt/response & conversation logs (tail-capped to keep zip compact)
        { "skyrimnet_logs/openrouter_input.log",       "Data/SKSE/Plugins/SkyrimNet/logs/openrouter_input.log",  4 * MB, false },
        { "skyrimnet_logs/openrouter_output.log",      "Data/SKSE/Plugins/SkyrimNet/logs/openrouter_output.log", 4 * MB, false },
        { "skyrimnet_logs/conversation_log.log",       "Data/SKSE/Plugins/SkyrimNet/logs/conversation_log.log",  2 * MB, false },

        // Safe non-secret configs
        { "config/ostimnet_settings.yaml",             "Data/SKSE/Plugins/SkyrimNet/config/plugins/OStimNet/settings.yaml", 2 * MB, false },
        { "config/OStimNavigator.ini",                 "Data/SKSE/Plugins/OStimNavigator.ini",                              1 * MB, false },
        { "config/skyrimnet_content_registry.json",    "Data/SKSE/Plugins/SkyrimNet/content-registry.json",                 2 * MB, false },
        { "config/skyrimnet_events.yaml",              "Data/SKSE/Plugins/SkyrimNet/config/Events.yaml",                    2 * MB, false },
        { "config/ostim_ui_settings.json",             myGamesDir / L"OStim" / L"ui_settings.json",                         1 * MB, false },
    };

    std::ostringstream manifest;
    manifest << "OStimNet Debug Bundle Manifest\n";
    manifest << "Created: " << FormatTimestampHuman(nowTm) << "\n";
    manifest << "Archive: " << WideToUtf8(zipPath.wstring()) << "\n\n";

    size_t includedFiles = 0;
    size_t missingFiles  = 0;
    uint64_t totalRawBytes = 0;
    std::vector<std::string> missingCoreLogs;

    auto addGeneratedText = [&](const std::string& archiveName, const std::string& content) {
        ZipWriter::AddedEntryInfo info{};
        if (zip.AddTextEntry(archiveName, content, &info)) {
            ++includedFiles;
            totalRawBytes += info.uncompressedSize;
            manifest << "[GENERATED] " << archiveName
                     << " (" << FormatBytes(info.uncompressedSize)
                     << " -> " << FormatBytes(info.compressedSize) << ")\n";
        } else {
            manifest << "[ERROR]     " << archiveName << " (failed to write to zip)\n";
        }
    };

    // 1. Add generated live diagnostics first
    addGeneratedText("diagnostics/diagnostics.txt", BuildDiagnosticsText(note, nowTm, skseLogDir));
    addGeneratedText("diagnostics/ostimnet_effective_config.json", BuildEffectiveConfigJson());
    addGeneratedText("diagnostics/load_order.txt", BuildLoadOrderText());

    // 2. Add disk logs & safe configs
    for (const auto& spec : specs) {
        auto readRes = ReadFileShared(spec.sourcePath, spec.maxTailBytes);
        if (!readRes.found) {
            ++missingFiles;
            manifest << "[MISSING]   " << spec.archivePath
                     << " (source: " << WideToUtf8(spec.sourcePath.wstring()) << ")\n";
            if (spec.coreLog) {
                missingCoreLogs.push_back(spec.archivePath);
            }
            continue;
        }
        if (!readRes.ok) {
            ++missingFiles;
            manifest << "[ERROR]     " << spec.archivePath
                     << " (" << readRes.error << "; source: " << WideToUtf8(spec.sourcePath.wstring()) << ")\n";
            if (spec.coreLog) {
                missingCoreLogs.push_back(spec.archivePath + " [" + readRes.error + "]");
            }
            continue;
        }

        ZipWriter::AddedEntryInfo info{};
        if (zip.AddEntry(spec.archivePath, readRes.data.data(), readRes.data.size(), &info)) {
            ++includedFiles;
            totalRawBytes += info.uncompressedSize;
            manifest << (readRes.truncated ? "[TRUNCATED] " : "[INCLUDED]  ")
                     << spec.archivePath
                     << " (" << FormatBytes(info.uncompressedSize);
            if (readRes.truncated) {
                manifest << " tail of " << FormatBytes(readRes.originalSize);
            }
            manifest << " -> " << FormatBytes(info.compressedSize) << ")\n";
        } else {
            manifest << "[ERROR]     " << spec.archivePath << " (failed to write to zip)\n";
        }
    }

    // 3. Add manifest itself
    zip.AddTextEntry("bundle_manifest.txt", manifest.str());

    if (!zip.Finalize()) {
        zip.Close();
        std::filesystem::remove(zipPath, ec);
        if (outError) *outError = "Failed to finalize zip archive.";
        SKSE::log::error("DebugConsoleCommand: failed to finalize zip archive");
        return std::nullopt;
    }

    const auto elapsedMs = std::chrono::duration_cast<std::chrono::milliseconds>(
        std::chrono::steady_clock::now() - tStart).count();

    const std::filesystem::path absPath = std::filesystem::weakly_canonical(zipPath, ec);
    const std::filesystem::path& finalPath = ec ? zipPath : absPath;
    const std::string finalPathUtf8 = WideToUtf8(finalPath.wstring());
    const uint64_t finalZipBytes = zip.BytesWritten();

    const bool copiedToClipboard = CopyTextToClipboard(finalPath.wstring());

    SKSE::log::info("DebugConsoleCommand: created '{}' ({} entries, {} -> {}, {} ms, clipboard={})",
                    finalPathUtf8, zip.EntryCount(), FormatBytes(totalRawBytes),
                    FormatBytes(finalZipBytes), elapsedMs, copiedToClipboard);

    ConsolePrintLine("========================================================================");
    ConsolePrintLine("[OStimNet] Debug bundle created in " + std::to_string(elapsedMs) + " ms (" +
                     std::to_string(zip.EntryCount()) + " files, " +
                     FormatBytes(totalRawBytes) + " -> " + FormatBytes(finalZipBytes) + "):");
    ConsolePrintLine("  " + finalPathUtf8);
    if (copiedToClipboard) {
        ConsolePrintLine("[OStimNet] Path copied to clipboard! Paste into File Explorer or Discord to share.");
    }
    if (!missingCoreLogs.empty()) {
        std::string missed;
        for (size_t i = 0; i < missingCoreLogs.size(); ++i) {
            if (i > 0) missed += ", ";
            missed += missingCoreLogs[i];
        }
        ConsolePrintLine("[OStimNet] Note - core log(s) not found: " + missed);
    }
    ConsolePrintLine("========================================================================");

    return finalPath;
}

}  // namespace OStimNet::DebugConsole
