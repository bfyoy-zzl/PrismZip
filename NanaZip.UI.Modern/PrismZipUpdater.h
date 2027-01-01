/*
 * PROJECT:    PrismZip
 * FILE:       PrismZipUpdater.h
 * PURPOSE:    Online incremental (delta) updater powered by GitHub Releases
 *             and HTTP Range partial downloads directly from the portable ZIP.
 */

#pragma once

#include <atomic>
#include <cstdint>
#include <functional>
#include <string>
#include <vector>

namespace PrismZip::Updater
{
    inline constexpr wchar_t kCurrentVersion[] = L"1.0.0";
    inline constexpr wchar_t kGitHubRepo[] = L"bfyoy-zzl/PrismZip";
    inline constexpr wchar_t kReleasesPageUrl[] = L"https://github.com/bfyoy-zzl/PrismZip/releases";

    struct DeltaFileEntry
    {
        std::wstring RelativePath;
        uint16_t CompressionMethod = 0; // 0 = Store, 8 = Deflate
        uint32_t Crc32 = 0;
        uint32_t CompressedSize = 0;
        uint32_t UncompressedSize = 0;
        uint32_t LocalHeaderOffset = 0;
        uint16_t NameLength = 0;
        uint64_t DownloadSize = 0;
    };

    enum class CheckStatus
    {
        UpToDate,
        UpdateAvailable,
        NetworkError
    };

    struct UpdatePlan
    {
        CheckStatus Status = CheckStatus::UpToDate;
        std::wstring CurrentVersion = kCurrentVersion;
        std::wstring LatestVersion;
        std::wstring TagName;
        std::wstring ReleaseNotes;
        std::wstring HtmlUrl = kReleasesPageUrl;
        std::wstring ErrorMessage;

        // HTTP Range incremental delta plan directly against Portable ZIP
        bool IsIncremental = false;
        std::wstring PortableZipUrl;
        uint64_t PortableZipSize = 0;
        uint32_t TotalManifestFiles = 0;
        std::vector<DeltaFileEntry> DeltaFiles;
        uint64_t DeltaDownloadBytes = 0;
        uint64_t FullPackageBytes = 0;

        // Fallback full installer (used if HTTP Range or portable ZIP is unavailable)
        std::wstring InstallerUrl;
        uint64_t InstallerSize = 0;
    };

    bool LoadAutoCheckUpdate();
    void SaveAutoCheckUpdate(bool Enabled);
    bool ShouldRunAutoCheckNow();
    void MarkAutoCheckCompleted();

    bool IsNewerVersion(const std::wstring& RemoteVersion, const std::wstring& LocalVersion);
    bool ComputeFileCrc32AndSize(const std::wstring& FilePath, uint32_t& OutCrc32, uint64_t& OutSize);
    std::wstring GetCurrentAppDirectory();

    // Queries GitHub Releases latest and computes exact file-level delta diff via HTTP Range on the portable ZIP.
    UpdatePlan CheckForUpdates(const std::wstring& AppDir);

    // Downloads & verifies only changed ZIP entries via HTTP Range (or fallback installer) into a staging folder.
    bool DownloadAndStageUpdate(
        const UpdatePlan& Plan,
        const std::wstring& AppDir,
        std::atomic<bool>& CancelFlag,
        const std::function<void(float, const std::wstring&)>& OnProgress,
        std::wstring& OutApplyScriptPath,
        std::wstring& OutError);

    // Launches the staged atomic updater script (waits for current PID to exit, swaps files, relaunches PrismZip).
    bool LaunchStagedUpdater(const std::wstring& ApplyScriptPath);
}
