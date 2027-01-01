/*
 * PROJECT:    PrismZip
 * FILE:       PrismZipUpdater.h
 * PURPOSE:    Online incremental (delta) updater powered by GitHub Releases,
 *             WinHTTP, BCrypt SHA-256, and Cabinet.dll LZX decompression.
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
        std::wstring Sha256;
        std::wstring DownloadUrl;
        std::wstring Format; // "cab" or "raw"
        uint64_t FileSize = 0;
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

        bool IsIncremental = false;
        uint32_t TotalManifestFiles = 0;
        std::vector<DeltaFileEntry> DeltaFiles;
        uint64_t DeltaDownloadBytes = 0;
        uint64_t FullPackageBytes = 0;

        // Fallback full installer (used when update-manifest.json is unavailable)
        std::wstring InstallerUrl;
        std::wstring InstallerSha256;
        uint64_t InstallerSize = 0;
    };

    bool LoadAutoCheckUpdate();
    void SaveAutoCheckUpdate(bool Enabled);
    bool ShouldRunAutoCheckNow();
    void MarkAutoCheckCompleted();

    bool IsNewerVersion(const std::wstring& RemoteVersion, const std::wstring& LocalVersion);
    std::wstring ComputeFileSha256Hex(const std::wstring& FilePath);
    std::wstring GetCurrentAppDirectory();

    // Queries GitHub Releases latest and computes exact file-level delta diff against AppDir.
    UpdatePlan CheckForUpdates(const std::wstring& AppDir);

    // Downloads & verifies all delta files (or fallback installer) into a staging folder.
    // Returns true and populates OutApplyScriptPath on success.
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
