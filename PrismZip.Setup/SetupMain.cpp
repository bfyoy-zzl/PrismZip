/*
 * PROJECT:    PrismZip LiquidGlass Setup
 * FILE:       SetupMain.cpp
 * PURPOSE:    Refined, minimalist LiquidGlass-styled standard Windows installer & uninstaller
 */

#include <NanaZipLiquidGlass.h>
#include "resource.h"

#include <Windows.h>
#include <shellapi.h>
#include <shlobj.h>
#include <shlwapi.h>
#include <objbase.h>
#include <fdi.h>
#include <tlhelp32.h>

#include <algorithm>
#include <atomic>
#include <cstdio>
#include <cstring>
#include <cwctype>
#include <filesystem>
#include <mutex>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

namespace lgx = NanaZip::LiquidGlass;
namespace fs = std::filesystem;

namespace
{
    constexpr wchar_t kAppName[] = L"PrismZip";
    constexpr wchar_t kAppVersion[] = L"1.0.0";
    constexpr wchar_t kPublisher[] = L"PrismZip Community";
    constexpr wchar_t kHomepageUrl[] = L"https://github.com/bfyoy-zzl/PrismZip";
    constexpr wchar_t kUninstallRegKey[] = L"Software\\Microsoft\\Windows\\CurrentVersion\\Uninstall\\PrismZip";
    constexpr wchar_t kCapabilitiesRegKey[] = L"Software\\PrismZip\\Capabilities";
    constexpr wchar_t kRegisteredAppsRegKey[] = L"Software\\RegisteredApplications";
    constexpr wchar_t kPrismZipRegRoot[] = L"Software\\PrismZip";
    constexpr wchar_t kShellExtClsid[] = L"{D8C5A2E1-7B4F-4E93-9A12-5C3F8B6D2E41}";

    const lg::Color kAccentBlue = lg::Color::Hex(0x1B85F5);
    const lg::Color kDangerRed = lg::Color::Hex(0xE04646);

    struct ExtIconEntry
    {
        const wchar_t* Ext;
        const wchar_t* Icon;
        const wchar_t* Label;
    };

    constexpr ExtIconEntry kSupportedExts[] = {
        { L".zip", L"zip", L"ZIP" },
        { L".7z",  L"7z",  L"7Z"  },
        { L".rar", L"rar", L"RAR" },
        { L".tar", L"tar", L"TAR" },
        { L".gz",  L"gz",  L"GZ"  },
        { L".tgz", L"tar", L"TGZ" },
        { L".xz",  L"xz",  L"XZ"  },
        { L".txz", L"tar", L"TXZ" },
        { L".zst", L"zst", L"ZST" },
        { L".bz2", L"bz2", L"BZ2" },
        { L".iso", L"iso", L"ISO" },
        { L".cab", L"cab", L"CAB" },
        { L".wim", L"wim", L"WIM" },
        { L".dmg", L"dmg", L"DMG" },
        { L".lz4", L"lz4", L"LZ4" },
        { L".001", L"001", L"001" }
    };

    // -------------------------------------------------------------------------
    // Embedded Resource & Path Helpers
    // -------------------------------------------------------------------------

    std::span<const std::byte> LoadRcData(int ResourceId)
    {
        HMODULE Mod = ::GetModuleHandleW(nullptr);
        HRSRC Res = ::FindResourceW(Mod, MAKEINTRESOURCEW(ResourceId), RT_RCDATA);
        if (!Res)
        {
            return {};
        }
        HGLOBAL Global = ::LoadResource(Mod, Res);
        if (!Global)
        {
            return {};
        }
        const DWORD Size = ::SizeofResource(Mod, Res);
        const void* Ptr = ::LockResource(Global);
        if (!Ptr || Size == 0)
        {
            return {};
        }
        return std::span<const std::byte>(static_cast<const std::byte*>(Ptr), Size);
    }

    void LoadEmbeddedFonts()
    {
        static constexpr int kFontIds[] = {
            IDR_FONT_REGULAR,
            IDR_FONT_MEDIUM,
            IDR_FONT_SEMIBOLD
        };
        for (int Id : kFontIds)
        {
            auto Bytes = LoadRcData(Id);
            if (!Bytes.empty())
            {
                lg::App::AddFont(Bytes);
            }
        }
    }

    std::wstring GetSelfExePath()
    {
        wchar_t Buf[MAX_PATH * 4]{};
        const DWORD Len = ::GetModuleFileNameW(nullptr, Buf, static_cast<DWORD>(std::size(Buf)));
        return Len > 0 ? std::wstring(Buf, Len) : std::wstring{};
    }

    std::wstring GetDefaultInstallDir()
    {
        PWSTR LocalAppData = nullptr;
        if (SUCCEEDED(::SHGetKnownFolderPath(FOLDERID_LocalAppData, 0, nullptr, &LocalAppData)) && LocalAppData)
        {
            std::wstring Dir = std::wstring(LocalAppData) + L"\\PrismZip";
            ::CoTaskMemFree(LocalAppData);
            return Dir;
        }
        wchar_t Buf[MAX_PATH]{};
        if (::GetEnvironmentVariableW(L"LOCALAPPDATA", Buf, MAX_PATH) > 0)
        {
            return std::wstring(Buf) + L"\\PrismZip";
        }
        return L"C:\\PrismZip";
    }

    std::wstring GetKnownFolder(const KNOWNFOLDERID& Id)
    {
        PWSTR Path = nullptr;
        if (SUCCEEDED(::SHGetKnownFolderPath(Id, 0, nullptr, &Path)) && Path)
        {
            std::wstring Out(Path);
            ::CoTaskMemFree(Path);
            return Out;
        }
        return {};
    }

    std::wstring TrimSlashes(std::wstring Path)
    {
        while (Path.size() > 3 && (Path.back() == L'\\' || Path.back() == L'/'))
        {
            Path.pop_back();
        }
        return Path;
    }

    std::wstring Utf8OrAcpToWide(const char* Str)
    {
        if (!Str || !*Str)
        {
            return {};
        }
        int Len = ::MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, Str, -1, nullptr, 0);
        UINT Cp = CP_UTF8;
        if (Len <= 0)
        {
            Cp = CP_ACP;
            Len = ::MultiByteToWideChar(CP_ACP, 0, Str, -1, nullptr, 0);
        }
        if (Len <= 1)
        {
            return {};
        }
        std::wstring Out(static_cast<size_t>(Len - 1), L'\0');
        ::MultiByteToWideChar(Cp, 0, Str, -1, Out.data(), Len);
        return Out;
    }

    // -------------------------------------------------------------------------
    // Registry Helpers
    // -------------------------------------------------------------------------

    void WriteRegSz(HKEY Root, const std::wstring& SubKey, LPCWSTR Name, const std::wstring& Value)
    {
        HKEY Key = nullptr;
        if (ERROR_SUCCESS == ::RegCreateKeyExW(
                Root, SubKey.c_str(), 0, nullptr, REG_OPTION_NON_VOLATILE,
                KEY_WRITE, nullptr, &Key, nullptr))
        {
            ::RegSetValueExW(
                Key, Name, 0, REG_SZ,
                reinterpret_cast<const BYTE*>(Value.c_str()),
                static_cast<DWORD>((Value.size() + 1) * sizeof(wchar_t)));
            ::RegCloseKey(Key);
        }
    }

    void WriteRegDword(HKEY Root, const std::wstring& SubKey, LPCWSTR Name, DWORD Value)
    {
        HKEY Key = nullptr;
        if (ERROR_SUCCESS == ::RegCreateKeyExW(
                Root, SubKey.c_str(), 0, nullptr, REG_OPTION_NON_VOLATILE,
                KEY_WRITE, nullptr, &Key, nullptr))
        {
            ::RegSetValueExW(
                Key, Name, 0, REG_DWORD,
                reinterpret_cast<const BYTE*>(&Value), sizeof(Value));
            ::RegCloseKey(Key);
        }
    }

    std::wstring ReadRegSz(HKEY Root, const std::wstring& SubKey, LPCWSTR Name)
    {
        std::wstring Out;
        HKEY Key = nullptr;
        if (ERROR_SUCCESS == ::RegOpenKeyExW(Root, SubKey.c_str(), 0, KEY_READ, &Key))
        {
            DWORD Type = 0;
            DWORD Bytes = 0;
            if (ERROR_SUCCESS == ::RegQueryValueExW(Key, Name, nullptr, &Type, nullptr, &Bytes) &&
                (Type == REG_SZ || Type == REG_EXPAND_SZ) && Bytes >= sizeof(wchar_t))
            {
                Out.resize(Bytes / sizeof(wchar_t));
                if (ERROR_SUCCESS == ::RegQueryValueExW(
                        Key, Name, nullptr, &Type,
                        reinterpret_cast<LPBYTE>(Out.data()), &Bytes))
                {
                    while (!Out.empty() && Out.back() == L'\0')
                    {
                        Out.pop_back();
                    }
                }
                else
                {
                    Out.clear();
                }
            }
            ::RegCloseKey(Key);
        }
        return Out;
    }

    void DeleteRegValueQuiet(HKEY Root, const std::wstring& SubKey, LPCWSTR Name)
    {
        HKEY Key = nullptr;
        if (ERROR_SUCCESS == ::RegOpenKeyExW(Root, SubKey.c_str(), 0, KEY_SET_VALUE, &Key))
        {
            ::RegDeleteValueW(Key, Name);
            ::RegCloseKey(Key);
        }
    }

    // -------------------------------------------------------------------------
    // Shortcuts, File Associations & Uninstall Registration
    // -------------------------------------------------------------------------

    bool CreateShortcutLink(
        const std::wstring& TargetExe,
        const std::wstring& LinkPath,
        const std::wstring& WorkingDir,
        const std::wstring& IconPath,
        const std::wstring& Description)
    {
        IShellLinkW* ShellLink = nullptr;
        HRESULT Hr = ::CoCreateInstance(
            CLSID_ShellLink, nullptr, CLSCTX_INPROC_SERVER,
            IID_IShellLinkW, reinterpret_cast<void**>(&ShellLink));
        if (FAILED(Hr) || !ShellLink)
        {
            return false;
        }

        ShellLink->SetPath(TargetExe.c_str());
        ShellLink->SetWorkingDirectory(WorkingDir.c_str());
        ShellLink->SetDescription(Description.c_str());
        if (!IconPath.empty())
        {
            ShellLink->SetIconLocation(IconPath.c_str(), 0);
        }

        IPersistFile* PersistFile = nullptr;
        Hr = ShellLink->QueryInterface(IID_IPersistFile, reinterpret_cast<void**>(&PersistFile));
        bool Ok = false;
        if (SUCCEEDED(Hr) && PersistFile)
        {
            std::error_code Ec;
            fs::create_directories(fs::path(LinkPath).parent_path(), Ec);
            Ok = SUCCEEDED(PersistFile->Save(LinkPath.c_str(), TRUE));
            PersistFile->Release();
        }
        ShellLink->Release();
        return Ok;
    }

    void RegisterContextMenu(const std::wstring& InstallDir)
    {
        const std::wstring DllPath = InstallDir + L"\\NanaZip.ShellExtension.dll";
        if (::GetFileAttributesW(DllPath.c_str()) == INVALID_FILE_ATTRIBUTES)
        {
            return;
        }
        const std::wstring ClsidKey = std::wstring(L"Software\\Classes\\CLSID\\") + kShellExtClsid;
        WriteRegSz(HKEY_CURRENT_USER, ClsidKey, nullptr, L"PrismZip Shell Extension");
        WriteRegSz(HKEY_CURRENT_USER, ClsidKey + L"\\InprocServer32", nullptr, DllPath);
        WriteRegSz(HKEY_CURRENT_USER, ClsidKey + L"\\InprocServer32", L"ThreadingModel", L"Apartment");

        const std::wstring IcoPath = InstallDir + L"\\Assets\\PrismZip.ico";
        const std::wstring IconVal =
            (::GetFileAttributesW(IcoPath.c_str()) != INVALID_FILE_ATTRIBUTES) ? IcoPath : (InstallDir + L"\\PrismZip.exe,0");
        for (const wchar_t* VerbKey : {
            L"Software\\Classes\\*\\shell\\PrismZip",
            L"Software\\Classes\\Directory\\shell\\PrismZip" })
        {
            WriteRegSz(HKEY_CURRENT_USER, VerbKey, L"MUIVerb", L"PrismZip");
            WriteRegSz(HKEY_CURRENT_USER, VerbKey, L"Icon", IconVal);
            WriteRegSz(HKEY_CURRENT_USER, VerbKey, L"ExplorerCommandHandler", kShellExtClsid);
        }
        WriteRegDword(HKEY_CURRENT_USER, L"Software\\PrismZip\\Options", L"ContextMenuEnabled", 1);
        ::SHChangeNotify(SHCNE_ASSOCCHANGED, SHCNF_IDLIST, nullptr, nullptr);
    }

    void UnregisterContextMenu()
    {
        WriteRegDword(HKEY_CURRENT_USER, L"Software\\PrismZip\\Options", L"ContextMenuEnabled", 0);
        ::RegDeleteTreeW(HKEY_CURRENT_USER, L"Software\\Classes\\*\\shell\\PrismZip");
        ::RegDeleteTreeW(HKEY_CURRENT_USER, L"Software\\Classes\\Directory\\shell\\PrismZip");
        ::RegDeleteTreeW(HKEY_CURRENT_USER, (std::wstring(L"Software\\Classes\\CLSID\\") + kShellExtClsid).c_str());
        ::SHChangeNotify(SHCNE_ASSOCCHANGED, SHCNF_IDLIST, nullptr, nullptr);
    }

    bool HasLockedUserChoiceConflict()
    {
        for (const auto& Entry : kSupportedExts)
        {
            const std::wstring ProgId = std::wstring(L"PrismZip") + Entry.Ext;
            const std::wstring ChoiceKey =
                std::wstring(L"Software\\Microsoft\\Windows\\CurrentVersion\\Explorer\\FileExts\\") +
                Entry.Ext + L"\\UserChoice";
            const std::wstring Current = ReadRegSz(HKEY_CURRENT_USER, ChoiceKey, L"ProgId");
            if (!Current.empty() && _wcsicmp(Current.c_str(), ProgId.c_str()) != 0)
            {
                return true;
            }
        }
        return false;
    }

    void RegisterFileAssociations(const std::wstring& InstallDir, bool SetAsDefault)
    {
        const std::wstring ExePath = InstallDir + L"\\PrismZip.exe";
        const std::wstring AppIconPath = InstallDir + L"\\Assets\\PrismZip.ico";
        const std::wstring IconDir = InstallDir + L"\\Assets\\FileIcons\\";
        const std::wstring FallbackArchiveIcon = IconDir + L"archive.ico";
        const bool HasFallbackArchive =
            (::GetFileAttributesW(FallbackArchiveIcon.c_str()) != INVALID_FILE_ATTRIBUTES);
        const std::wstring OpenCmd = L"\"" + ExePath + L"\" \"%1\"";

        // Register Applications\PrismZip.exe so Windows Default Apps & Open With always list PrismZip cleanly
        const std::wstring AppKey = L"Software\\Classes\\Applications\\PrismZip.exe";
        WriteRegSz(HKEY_CURRENT_USER, AppKey, L"FriendlyAppName", kAppName);
        WriteRegSz(HKEY_CURRENT_USER, AppKey + L"\\DefaultIcon", nullptr,
            (::GetFileAttributesW(AppIconPath.c_str()) != INVALID_FILE_ATTRIBUTES) ? AppIconPath : (ExePath + L",0"));
        WriteRegSz(HKEY_CURRENT_USER, AppKey + L"\\shell\\open\\command", nullptr, OpenCmd);

        WriteRegSz(HKEY_CURRENT_USER, kCapabilitiesRegKey, L"ApplicationName", kAppName);
        WriteRegSz(HKEY_CURRENT_USER, kCapabilitiesRegKey, L"ApplicationDescription",
            L"PrismZip LiquidGlass Archive Manager");
        WriteRegSz(HKEY_CURRENT_USER, kRegisteredAppsRegKey, kAppName, kCapabilitiesRegKey);

        for (const auto& Entry : kSupportedExts)
        {
            const std::wstring ProgId = std::wstring(L"PrismZip") + Entry.Ext;
            const std::wstring ClassKey = std::wstring(L"Software\\Classes\\") + ProgId;
            std::wstring IconPath = IconDir + Entry.Icon + L".ico";
            if (::GetFileAttributesW(IconPath.c_str()) == INVALID_FILE_ATTRIBUTES)
            {
                IconPath = HasFallbackArchive ? FallbackArchiveIcon : (ExePath + L",0");
            }

            WriteRegSz(HKEY_CURRENT_USER, ClassKey, nullptr,
                std::wstring(L"PrismZip ") + Entry.Label + L" Archive");
            WriteRegSz(HKEY_CURRENT_USER, ClassKey + L"\\DefaultIcon", nullptr, IconPath);
            WriteRegSz(HKEY_CURRENT_USER, ClassKey + L"\\shell\\open\\command", nullptr, OpenCmd);
            WriteRegSz(HKEY_CURRENT_USER, std::wstring(kCapabilitiesRegKey) + L"\\FileAssociations",
                Entry.Ext, ProgId);
            WriteRegSz(HKEY_CURRENT_USER, AppKey + L"\\SupportedTypes", Entry.Ext, L"");

            const std::wstring ExtKey = std::wstring(L"Software\\Classes\\") + Entry.Ext;
            if (SetAsDefault)
            {
                WriteRegSz(HKEY_CURRENT_USER, ExtKey, nullptr, ProgId);
            }

            HKEY OpenWithKey = nullptr;
            const std::wstring OpenWithPath = ExtKey + L"\\OpenWithProgids";
            if (ERROR_SUCCESS == ::RegCreateKeyExW(
                    HKEY_CURRENT_USER, OpenWithPath.c_str(), 0, nullptr,
                    REG_OPTION_NON_VOLATILE, KEY_WRITE, nullptr, &OpenWithKey, nullptr))
            {
                ::RegSetValueExW(OpenWithKey, ProgId.c_str(), 0, REG_NONE, nullptr, 0);
                ::RegCloseKey(OpenWithKey);
            }
        }

        ::SHChangeNotify(SHCNE_ASSOCCHANGED, SHCNF_IDLIST, nullptr, nullptr);
    }

    void UnregisterFileAssociations()
    {
        for (const auto& Entry : kSupportedExts)
        {
            const std::wstring ProgId = std::wstring(L"PrismZip") + Entry.Ext;
            ::RegDeleteTreeW(HKEY_CURRENT_USER, (std::wstring(L"Software\\Classes\\") + ProgId).c_str());

            const std::wstring ExtKey = std::wstring(L"Software\\Classes\\") + Entry.Ext;
            if (ReadRegSz(HKEY_CURRENT_USER, ExtKey, nullptr) == ProgId)
            {
                DeleteRegValueQuiet(HKEY_CURRENT_USER, ExtKey, nullptr);
            }
            DeleteRegValueQuiet(HKEY_CURRENT_USER, ExtKey + L"\\OpenWithProgids", ProgId.c_str());
        }

        ::RegDeleteTreeW(HKEY_CURRENT_USER, L"Software\\Classes\\Applications\\PrismZip.exe");
        ::RegDeleteTreeW(HKEY_CURRENT_USER, kCapabilitiesRegKey);
        DeleteRegValueQuiet(HKEY_CURRENT_USER, kRegisteredAppsRegKey, kAppName);
        ::SHChangeNotify(SHCNE_ASSOCCHANGED, SHCNF_IDLIST, nullptr, nullptr);
    }

    void RegisterUninstallerEntry(const std::wstring& InstallDir, DWORD EstimatedKiB)
    {
        const std::wstring SelfExe = GetSelfExePath();
        const std::wstring UninstExe = InstallDir + L"\\Uninstall.exe";
        if (!SelfExe.empty() && _wcsicmp(SelfExe.c_str(), UninstExe.c_str()) != 0)
        {
            if (::CopyFileW(SelfExe.c_str(), UninstExe.c_str(), FALSE))
            {
                // Strip the embedded CAB payload from Uninstall.exe to keep it lightweight.
                HANDLE UpdateHandle = ::BeginUpdateResourceW(UninstExe.c_str(), FALSE);
                if (UpdateHandle)
                {
                    ::UpdateResourceW(
                        UpdateHandle,
                        RT_RCDATA,
                        MAKEINTRESOURCEW(IDR_PAYLOAD_CAB),
                        MAKELANGID(LANG_NEUTRAL, SUBLANG_NEUTRAL),
                        nullptr,
                        0);
                    ::EndUpdateResourceW(UpdateHandle, FALSE);
                }
            }
        }

        const std::wstring IconPath = InstallDir + L"\\Assets\\PrismZip.ico";
        WriteRegSz(HKEY_CURRENT_USER, kUninstallRegKey, L"DisplayName", kAppName);
        WriteRegSz(HKEY_CURRENT_USER, kUninstallRegKey, L"DisplayVersion", kAppVersion);
        WriteRegSz(HKEY_CURRENT_USER, kUninstallRegKey, L"Publisher", kPublisher);
        WriteRegSz(HKEY_CURRENT_USER, kUninstallRegKey, L"DisplayIcon", IconPath);
        WriteRegSz(HKEY_CURRENT_USER, kUninstallRegKey, L"InstallLocation", InstallDir);
        WriteRegSz(HKEY_CURRENT_USER, kUninstallRegKey, L"UninstallString", L"\"" + UninstExe + L"\" --uninstall");
        WriteRegSz(HKEY_CURRENT_USER, kUninstallRegKey, L"QuietUninstallString",
            L"\"" + UninstExe + L"\" --uninstall --quiet");
        WriteRegSz(HKEY_CURRENT_USER, kUninstallRegKey, L"URLInfoAbout", kHomepageUrl);
        WriteRegDword(HKEY_CURRENT_USER, kUninstallRegKey, L"EstimatedSize", EstimatedKiB);
        WriteRegDword(HKEY_CURRENT_USER, kUninstallRegKey, L"NoModify", 1);
        WriteRegDword(HKEY_CURRENT_USER, kUninstallRegKey, L"NoRepair", 1);
    }

    // -------------------------------------------------------------------------
    // In-Memory CAB Extractor (Cabinet.dll FDI)
    // -------------------------------------------------------------------------

    struct FdiHandle
    {
        bool IsMemory = false;
        size_t MemPos = 0;
        HANDLE File = INVALID_HANDLE_VALUE;
    };

    struct CabExtractContext
    {
        std::wstring InstallDir;
        uint32_t TotalFiles = 1;
        uint32_t ExtractedFiles = 0;
        uint64_t TotalExtractedBytes = 0;
        std::wstring LastError;
        std::function<void(float, const std::wstring&)> OnProgress;
    };

    std::span<const std::byte> g_CabPayload;

    FNALLOC(FdiAlloc)
    {
        return std::malloc(cb);
    }

    FNFREE(FdiFree)
    {
        std::free(pv);
    }

    FNOPEN(FdiOpen)
    {
        (void)oflag;
        (void)pmode;
        if (pszFile && std::strcmp(pszFile, "payload.cab") == 0)
        {
            return reinterpret_cast<INT_PTR>(new FdiHandle{ true, 0, INVALID_HANDLE_VALUE });
        }
        return -1;
    }

    FNREAD(FdiRead)
    {
        auto* H = reinterpret_cast<FdiHandle*>(hf);
        if (!H || !pv)
        {
            return static_cast<UINT>(-1);
        }
        if (H->IsMemory)
        {
            if (H->MemPos >= g_CabPayload.size())
            {
                return 0;
            }
            const size_t Avail = g_CabPayload.size() - H->MemPos;
            const size_t ToRead = std::min<size_t>(Avail, cb);
            std::memcpy(pv, g_CabPayload.data() + H->MemPos, ToRead);
            H->MemPos += ToRead;
            return static_cast<UINT>(ToRead);
        }
        DWORD ReadBytes = 0;
        if (!::ReadFile(H->File, pv, cb, &ReadBytes, nullptr))
        {
            return static_cast<UINT>(-1);
        }
        return static_cast<UINT>(ReadBytes);
    }

    FNWRITE(FdiWrite)
    {
        auto* H = reinterpret_cast<FdiHandle*>(hf);
        if (!H || H->IsMemory || H->File == INVALID_HANDLE_VALUE || !pv)
        {
            return static_cast<UINT>(-1);
        }
        DWORD Written = 0;
        if (!::WriteFile(H->File, pv, cb, &Written, nullptr))
        {
            return static_cast<UINT>(-1);
        }
        return static_cast<UINT>(Written);
    }

    FNCLOSE(FdiClose)
    {
        auto* H = reinterpret_cast<FdiHandle*>(hf);
        if (!H)
        {
            return -1;
        }
        if (!H->IsMemory && H->File != INVALID_HANDLE_VALUE)
        {
            ::CloseHandle(H->File);
        }
        delete H;
        return 0;
    }

    FNSEEK(FdiSeek)
    {
        auto* H = reinterpret_cast<FdiHandle*>(hf);
        if (!H)
        {
            return -1;
        }
        if (H->IsMemory)
        {
            int64_t Base = 0;
            if (seektype == SEEK_SET) Base = 0;
            else if (seektype == SEEK_CUR) Base = static_cast<int64_t>(H->MemPos);
            else if (seektype == SEEK_END) Base = static_cast<int64_t>(g_CabPayload.size());
            else return -1;

            int64_t Next = Base + dist;
            if (Next < 0) Next = 0;
            if (Next > static_cast<int64_t>(g_CabPayload.size()))
            {
                Next = static_cast<int64_t>(g_CabPayload.size());
            }
            H->MemPos = static_cast<size_t>(Next);
            return static_cast<long>(H->MemPos);
        }

        DWORD MoveMethod = FILE_BEGIN;
        if (seektype == SEEK_CUR) MoveMethod = FILE_CURRENT;
        else if (seektype == SEEK_END) MoveMethod = FILE_END;
        LARGE_INTEGER Dist{};
        Dist.QuadPart = dist;
        LARGE_INTEGER NewPos{};
        if (!::SetFilePointerEx(H->File, Dist, &NewPos, MoveMethod))
        {
            return -1;
        }
        return static_cast<long>(NewPos.QuadPart);
    }

    void CloseRunningInstancesInDir(const std::wstring& InstallDir)
    {
        std::wstring DirPrefix = TrimSlashes(InstallDir);
        if (DirPrefix.empty()) return;
        DirPrefix += L"\\";

        HANDLE Snap = ::CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
        if (Snap == INVALID_HANDLE_VALUE) return;

        PROCESSENTRY32W Pe{ sizeof(Pe) };
        if (::Process32FirstW(Snap, &Pe))
        {
            do
            {
                if (_wcsicmp(Pe.szExeFile, L"PrismZip.exe") != 0 &&
                    _wcsicmp(Pe.szExeFile, L"NanaZip.Universal.Windows.exe") != 0)
                {
                    continue;
                }
                HANDLE Proc = ::OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION | PROCESS_TERMINATE | SYNCHRONIZE, FALSE, Pe.th32ProcessID);
                if (!Proc) continue;
                wchar_t PathBuf[MAX_PATH * 4]{};
                DWORD Len = static_cast<DWORD>(std::size(PathBuf));
                if (::QueryFullProcessImageNameW(Proc, 0, PathBuf, &Len) && Len > DirPrefix.size())
                {
                    if (_wcsnicmp(PathBuf, DirPrefix.c_str(), DirPrefix.size()) == 0)
                    {
                        ::TerminateProcess(Proc, 0);
                        ::WaitForSingleObject(Proc, 2000);
                    }
                }
                ::CloseHandle(Proc);
            } while (::Process32NextW(Snap, &Pe));
        }
        ::CloseHandle(Snap);
    }

    void CleanupStaleOldFiles(const std::wstring& InstallDir)
    {
        std::error_code Ec;
        if (!fs::exists(fs::path(InstallDir), Ec)) return;
        for (const auto& Entry : fs::directory_iterator(fs::path(InstallDir), Ec))
        {
            if (!Entry.is_regular_file(Ec)) continue;
            const std::wstring Name = Entry.path().filename().wstring();
            if (Name.find(L".old") != std::wstring::npos)
            {
                fs::remove(Entry.path(), Ec);
            }
        }
    }

    HANDLE OpenTargetFileForOverwrite(const fs::path& Target)
    {
        auto TryOpen = [&]() -> HANDLE
        {
            return ::CreateFileW(
                Target.c_str(),
                GENERIC_WRITE,
                FILE_SHARE_READ,
                nullptr,
                CREATE_ALWAYS,
                FILE_ATTRIBUTE_NORMAL,
                nullptr);
        };

        HANDLE File = TryOpen();
        if (File != INVALID_HANDLE_VALUE)
        {
            return File;
        }

        // If the file is locked by Explorer (e.g. K7Base.dll / NanaZip.ShellExtension.dll),
        // Windows allows renaming a mapped DLL in-place so the new version can be written cleanly.
        const std::wstring BaseOld = Target.wstring() + L".old";
        std::wstring BackupPath = BaseOld;
        if (!::MoveFileExW(Target.c_str(), BackupPath.c_str(), MOVEFILE_REPLACE_EXISTING))
        {
            BackupPath = BaseOld + L"." + std::to_wstring(::GetTickCount64());
            if (!::MoveFileExW(Target.c_str(), BackupPath.c_str(), MOVEFILE_REPLACE_EXISTING))
            {
                return INVALID_HANDLE_VALUE;
            }
        }
        ::MoveFileExW(BackupPath.c_str(), nullptr, MOVEFILE_DELAY_UNTIL_REBOOT);
        return TryOpen();
    }

    FNFDINOTIFY(FdiNotify)
    {
        auto* Ctx = static_cast<CabExtractContext*>(pfdin->pv);
        switch (fdint)
        {
        case fdintCOPY_FILE:
        {
            std::wstring Rel = Utf8OrAcpToWide(pfdin->psz1);
            std::replace(Rel.begin(), Rel.end(), L'/', L'\\');
            while (!Rel.empty() && Rel.front() == L'\\')
            {
                Rel.erase(Rel.begin());
            }
            if (Rel.empty() || Rel.find(L"..") != std::wstring::npos)
            {
                return 0; // Skip unsafe path
            }

            fs::path Target = fs::path(Ctx->InstallDir) / Rel;
            std::error_code Ec;
            fs::create_directories(Target.parent_path(), Ec);

            HANDLE File = OpenTargetFileForOverwrite(Target);
            if (File == INVALID_HANDLE_VALUE)
            {
                Ctx->LastError = std::wstring(lgx::Loc(L"Cannot write file: ", L"无法写入文件：")) + Rel;
                return -1;
            }
            Ctx->TotalExtractedBytes += static_cast<uint64_t>(pfdin->cb);
            return reinterpret_cast<INT_PTR>(new FdiHandle{ false, 0, File });
        }

        case fdintCLOSE_FILE_INFO:
        {
            auto* H = reinterpret_cast<FdiHandle*>(pfdin->hf);
            if (H && !H->IsMemory && H->File != INVALID_HANDLE_VALUE)
            {
                FILETIME LocalFt{}, UtcFt{};
                if (::DosDateTimeToFileTime(pfdin->date, pfdin->time, &LocalFt) &&
                    ::LocalFileTimeToFileTime(&LocalFt, &UtcFt))
                {
                    ::SetFileTime(H->File, nullptr, nullptr, &UtcFt);
                }
            }
            FdiClose(pfdin->hf);

            Ctx->ExtractedFiles++;
            if (Ctx->OnProgress)
            {
                const float Ratio = std::min(1.0f,
                    static_cast<float>(Ctx->ExtractedFiles) /
                    static_cast<float>(std::max<uint32_t>(1, Ctx->TotalFiles)));
                Ctx->OnProgress(Ratio, Utf8OrAcpToWide(pfdin->psz1));
            }
            return TRUE;
        }

        case fdintPARTIAL_FILE:
        case fdintNEXT_CABINET:
        case fdintENUMERATE:
        case fdintCABINET_INFO:
        default:
            return 0;
        }
    }

    bool ExtractEmbeddedPayload(
        const std::wstring& InstallDir,
        std::function<void(float, const std::wstring&)> OnProgress,
        uint64_t& OutTotalBytes,
        std::wstring& OutError)
    {
        g_CabPayload = LoadRcData(IDR_PAYLOAD_CAB);
        if (g_CabPayload.empty())
        {
            OutError = std::wstring(lgx::Loc(
                L"Installer payload is missing. Please run PackInstaller.ps1.",
                L"未找到安装包内嵌资源，请使用 PackInstaller.ps1 打包完整安装程序。"));
            return false;
        }

        ERF Erf{};
        HFDI Hfdi = ::FDICreate(
            FdiAlloc, FdiFree, FdiOpen, FdiRead, FdiWrite, FdiClose, FdiSeek,
            cpuUNKNOWN, &Erf);
        if (!Hfdi)
        {
            OutError = std::wstring(lgx::Loc(
                L"Failed to initialize Cabinet extractor.",
                L"初始化解压引擎失败。"));
            return false;
        }

        CabExtractContext Ctx;
        Ctx.InstallDir = InstallDir;
        Ctx.OnProgress = std::move(OnProgress);

        INT_PTR ProbeHandle = FdiOpen(const_cast<char*>("payload.cab"), 0, 0);
        FDICABINETINFO Info{};
        if (ProbeHandle != -1)
        {
            if (::FDIIsCabinet(Hfdi, ProbeHandle, &Info) && Info.cFiles > 0)
            {
                Ctx.TotalFiles = static_cast<uint32_t>(Info.cFiles);
            }
            FdiClose(ProbeHandle);
        }

        std::error_code Ec;
        fs::create_directories(fs::path(InstallDir), Ec);

        char CabName[] = "payload.cab";
        char CabPath[] = "";
        const BOOL Ok = ::FDICopy(Hfdi, CabName, CabPath, 0, FdiNotify, nullptr, &Ctx);
        ::FDIDestroy(Hfdi);

        OutTotalBytes = Ctx.TotalExtractedBytes;
        if (!Ok)
        {
            OutError = Ctx.LastError.empty()
                ? std::wstring(lgx::Loc(L"Failed to extract installation files.", L"解压安装文件失败，请关闭正在运行的 PrismZip 后重试。"))
                : Ctx.LastError;
            return false;
        }
        return true;
    }

    // -------------------------------------------------------------------------
    // Core Install & Uninstall Operations
    // -------------------------------------------------------------------------

    struct InstallOptions
    {
        std::wstring InstallDir;
        bool CreateDesktopShortcut = true;
        bool AddContextMenu = true;
        bool SetAsDefaultArchiver = true;
    };

    bool RunInstallRoutine(
        const InstallOptions& Opt,
        const std::function<void(float, std::wstring)>& Report,
        std::wstring& OutError)
    {
        const HRESULT ComHr = ::CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
        const bool ComInit = SUCCEEDED(ComHr);

        const std::wstring Dir = TrimSlashes(Opt.InstallDir);
        Report(0.05f, std::wstring(lgx::Loc(L"Preparing installation directory...", L"正在准备安装目录...")));
        CloseRunningInstancesInDir(Dir);
        CleanupStaleOldFiles(Dir);

        uint64_t TotalBytes = 0;
        const bool Extracted = ExtractEmbeddedPayload(
            Dir,
            [&](float Ratio, const std::wstring& FileName)
            {
                const float P = 0.06f + Ratio * 0.76f;
                Report(P, std::wstring(lgx::Loc(L"Extracting ", L"正在解压 ")) + FileName);
            },
            TotalBytes,
            OutError);

        if (!Extracted)
        {
            if (ComInit) ::CoUninitialize();
            return false;
        }

        Report(0.86f, std::wstring(lgx::Loc(L"Registering uninstaller...", L"正在写入卸载信息...")));
        const DWORD EstKiB = static_cast<DWORD>(std::max<uint64_t>(1024, (TotalBytes + 1023) / 1024));
        RegisterUninstallerEntry(Dir, EstKiB);

        Report(0.92f, std::wstring(lgx::Loc(L"Creating shortcuts...", L"正在创建快捷方式...")));
        const std::wstring ExePath = Dir + L"\\PrismZip.exe";
        const std::wstring IconPath = Dir + L"\\Assets\\PrismZip.ico";
        const std::wstring Desc = std::wstring(lgx::Loc(
            L"PrismZip LiquidGlass Archive Manager",
            L"PrismZip 液态玻璃压缩管理器"));

        const std::wstring ProgramsDir = GetKnownFolder(FOLDERID_Programs);
        if (!ProgramsDir.empty())
        {
            CreateShortcutLink(ExePath, ProgramsDir + L"\\PrismZip.lnk", Dir, IconPath, Desc);
        }
        if (Opt.CreateDesktopShortcut)
        {
            const std::wstring DesktopDir = GetKnownFolder(FOLDERID_Desktop);
            if (!DesktopDir.empty())
            {
                CreateShortcutLink(ExePath, DesktopDir + L"\\PrismZip.lnk", Dir, IconPath, Desc);
            }
        }

        if (Opt.AddContextMenu)
        {
            Report(0.95f, std::wstring(lgx::Loc(
                L"Registering Explorer context menu...",
                L"正在注册资源管理器右键菜单...")));
            RegisterContextMenu(Dir);
        }

        Report(0.98f, std::wstring(lgx::Loc(
            Opt.SetAsDefaultArchiver ? L"Registering default file associations..." : L"Registering application capabilities...",
            Opt.SetAsDefaultArchiver ? L"正在注册默认压缩格式与专属图标..." : L"正在注册应用信息...")));
        RegisterFileAssociations(Dir, Opt.SetAsDefaultArchiver);

        Report(1.0f, std::wstring(lgx::Loc(L"Installation complete.", L"安装完成。")));
        if (ComInit) ::CoUninitialize();
        return true;
    }

    bool RunUninstallRoutine(
        const std::wstring& InstallDir,
        bool KeepUserSettings,
        const std::function<void(float, std::wstring)>& Report,
        std::wstring& OutSelfCleanupCmd)
    {
        Report(0.15f, std::wstring(lgx::Loc(L"Removing context menu & file associations...", L"正在移除右键菜单与文件关联...")));
        UnregisterContextMenu();
        UnregisterFileAssociations();

        Report(0.35f, std::wstring(lgx::Loc(L"Removing shortcuts...", L"正在清理快捷方式...")));
        std::error_code Ec;
        const std::wstring ProgramsDir = GetKnownFolder(FOLDERID_Programs);
        if (!ProgramsDir.empty())
        {
            fs::remove(fs::path(ProgramsDir) / L"PrismZip.lnk", Ec);
        }
        const std::wstring DesktopDir = GetKnownFolder(FOLDERID_Desktop);
        if (!DesktopDir.empty())
        {
            fs::remove(fs::path(DesktopDir) / L"PrismZip.lnk", Ec);
        }

        Report(0.60f, std::wstring(lgx::Loc(L"Removing program files...", L"正在删除程序文件...")));
        const std::wstring Dir = TrimSlashes(InstallDir);
        const std::wstring SelfExe = GetSelfExePath();
        bool SelfInsideDir = false;

        if (!Dir.empty() && fs::exists(fs::path(Dir), Ec))
        {
            // Remove known installed subdirectories and files (skipping running Uninstall.exe)
            static constexpr const wchar_t* kKnownFiles[] = {
                L"PrismZip.exe",
                L"NanaZip.Universal.Windows.exe",
                L"NanaZip.Core.dll",
                L"NanaZip.Codecs.dll",
                L"NanaZip.ZS.Codecs.dll",
                L"NanaZip.Modern.dll",
                L"NanaZip.ShellExtension.dll",
                L"K7Base.dll",
                L"K7User.dll",
                L"NanaZip.Core.Windows.sfx",
                L"RegisterFileAssociations.ps1",
                L"ReadMe.md",
                L"License.md"
            };
            for (const wchar_t* Name : kKnownFiles)
            {
                fs::remove(fs::path(Dir) / Name, Ec);
            }
            fs::remove_all(fs::path(Dir) / L"Assets", Ec);
            fs::remove_all(fs::path(Dir) / L"fonts", Ec);

            const fs::path UninstPath = fs::path(Dir) / L"Uninstall.exe";
            if (!SelfExe.empty() && _wcsicmp(SelfExe.c_str(), UninstPath.c_str()) == 0)
            {
                SelfInsideDir = true;
            }
            else
            {
                fs::remove(UninstPath, Ec);
                fs::remove(fs::path(Dir), Ec); // removes only if empty
            }
        }

        Report(0.85f, std::wstring(lgx::Loc(L"Cleaning registry entries...", L"正在清理注册表项...")));
        ::RegDeleteTreeW(HKEY_CURRENT_USER, kUninstallRegKey);
        if (!KeepUserSettings)
        {
            ::RegDeleteTreeW(HKEY_CURRENT_USER, kPrismZipRegRoot);
            const std::wstring LocalAppData = GetKnownFolder(FOLDERID_LocalAppData);
            if (!LocalAppData.empty())
            {
                fs::remove_all(fs::path(LocalAppData) / L"PrismZip\\Vault", Ec);
            }
        }

        if (SelfInsideDir)
        {
            OutSelfCleanupCmd = L"cmd.exe /c \"ping 127.0.0.1 -n 2 >nul & del /f /q \"" +
                SelfExe + L"\" & rmdir \"" + Dir + L"\"\"";
        }

        Report(1.0f, std::wstring(lgx::Loc(L"PrismZip has been uninstalled.", L"PrismZip 已卸载完成。")));
        return true;
    }

    void LaunchSelfCleanup(const std::wstring& CmdLine)
    {
        if (CmdLine.empty())
        {
            return;
        }
        STARTUPINFOW Si{ sizeof(Si) };
        Si.dwFlags = STARTF_USESHOWWINDOW;
        Si.wShowWindow = SW_HIDE;
        PROCESS_INFORMATION Pi{};
        std::wstring MutableCmd = CmdLine;
        if (::CreateProcessW(
                nullptr, MutableCmd.data(), nullptr, nullptr, FALSE,
                CREATE_NO_WINDOW, nullptr, nullptr, &Si, &Pi))
        {
            ::CloseHandle(Pi.hThread);
            ::CloseHandle(Pi.hProcess);
        }
    }

    void OpenWindowsDefaultApps()
    {
        HINSTANCE Res = ::ShellExecuteW(
            nullptr, L"open",
            L"ms-settings:defaultapps?registeredAppUser=PrismZip",
            nullptr, nullptr, SW_SHOWNORMAL);
        if (reinterpret_cast<INT_PTR>(Res) <= 32)
        {
            ::ShellExecuteW(
                nullptr, L"open", L"ms-settings:defaultapps",
                nullptr, nullptr, SW_SHOWNORMAL);
        }
    }

    // -------------------------------------------------------------------------
    // Command Line Parser
    // -------------------------------------------------------------------------

    struct CliArgs
    {
        bool Uninstall = false;
        bool Silent = false;
        bool NoDesktop = false;
        bool NoContextMenu = false;
        bool NoAssoc = false;
        std::wstring CustomDir;
    };

    CliArgs ParseCommandLine()
    {
        CliArgs Args;
        int Argc = 0;
        LPWSTR* Argv = ::CommandLineToArgvW(::GetCommandLineW(), &Argc);
        if (!Argv)
        {
            return Args;
        }
        for (int i = 1; i < Argc; ++i)
        {
            std::wstring_view A(Argv[i]);
            if (A == L"--uninstall" || A == L"/uninstall" || A == L"-u")
            {
                Args.Uninstall = true;
            }
            else if (A == L"--silent" || A == L"--quiet" || A == L"/S" || A == L"/quiet")
            {
                Args.Silent = true;
            }
            else if (A == L"--no-desktop")
            {
                Args.NoDesktop = true;
            }
            else if (A == L"--no-context-menu")
            {
                Args.NoContextMenu = true;
            }
            else if (A == L"--no-assoc")
            {
                Args.NoAssoc = true;
            }
            else if (A.starts_with(L"--dir="))
            {
                Args.CustomDir = std::wstring(A.substr(6));
            }
        }
        ::LocalFree(Argv);
        return Args;
    }

    // -------------------------------------------------------------------------
    // LiquidGlass Installer & Uninstaller Window
    // -------------------------------------------------------------------------

    int RunGuiSetup(const CliArgs& Cli)
    {
        if (!lg::App::Init())
        {
            return 1;
        }
        LoadEmbeddedFonts();

        const bool IsUninstall = Cli.Uninstall;
        const bool Dark = lgx::IsSystemDarkMode();

        lg::WindowSpec Spec;
        Spec.title = std::wstring(IsUninstall
            ? lgx::Loc(L"Uninstall PrismZip", L"卸载 PrismZip")
            : lgx::Loc(L"PrismZip Setup", L"PrismZip 安装程序"));
        Spec.size = { 512.0f, IsUninstall ? 430.0f : 560.0f };
        Spec.titleBar = false;
        Spec.resizable = false;
        Spec.cornerRadius = 20.0f;

        lg::Window Window(Spec);
        Window.Icon(IDI_APP_ICON);

        auto& Host = Window.Root().Add<lg::GlassHost>();
        Host.Grow(1);
        Host.Scheme(Dark ? lg::Scheme::Dark : lg::Scheme::Light);
        Host.Material(lg::MaterialKind::Regular);
        Host.BackdropFps(30);
        Host.BackdropShader(lg::WorkspaceBackdrop(Dark))
            .BackdropMotion(true)
            .BackdropPointer(false);

        auto AppIcon = lg::IconImage::FromIcoResource(IDR_APP_ICON_ICO);

        auto& Frame = Host.Add<lg::WindowFrame>(Window);
        Frame.Title(Spec.title)
            .ShowMinimize(true)
            .ShowMaximize(false);
        if (!AppIcon.Empty())
        {
            Frame.Icon(AppIcon);
        }
        else
        {
            Frame.Icon(lg::Icon::Archive);
        }

        std::atomic<bool> Busy{ false };
        std::wstring SelfCleanupCmd;
        std::thread Worker;

        Frame.OnClose([&]()
        {
            return !Busy.load();
        });
        Window.OnClosing([&]()
        {
            return !Busy.load();
        });

        // Main minimalist container
        auto& Body = Host.Add<lg::Column>();
        Body.Grow(1).Padding(22.0f).Spacing(14.0f);

        // Centered Hero Header
        auto& HeroCol = Body.Add<lg::Column>();
        HeroCol.Spacing(6.0f);
        {
            auto& IconRow = HeroCol.Add<lg::Row>();
            IconRow.Add<lg::Spacer>();
            if (!AppIcon.Empty())
            {
                auto& Img = IconRow.Add<lg::ImageView>(AppIcon);
                Img.CornerRadius(16.0f).MinSize({ 68.0f, 68.0f }).MaxSize({ 68.0f, 68.0f });
            }
            else
            {
                IconRow.Add<lg::IconView>(lg::Icon::Archive).IconSize(48.0f);
            }
            IconRow.Add<lg::Spacer>();

            auto& TitleRow = HeroCol.Add<lg::Row>();
            TitleRow.Add<lg::Spacer>();
            TitleRow.Add<lg::Label>(kAppName, 24.0f, 600);
            TitleRow.Add<lg::Spacer>();

            auto& SubRow = HeroCol.Add<lg::Row>();
            SubRow.Add<lg::Spacer>();
            SubRow.Add<lg::Label>(
                IsUninstall
                    ? lgx::Loc(L"Remove PrismZip from your computer", L"从当前计算机中移除 PrismZip")
                    : lgx::Loc(L"v1.0.0 · Liquid Glass Archive Manager", L"v1.0.0 · 液态玻璃现代压缩管理器"),
                lg::TextRole::Caption)
                .Tone(lg::LabelTone::Secondary);
            SubRow.Add<lg::Spacer>();
        }

        // Pages inside Body (only one visible at a time)
        auto& ReadyPage = Body.Add<lg::Column>();
        ReadyPage.Grow(1).Spacing(14.0f);

        auto& ProgressPage = Body.Add<lg::Column>();
        ProgressPage.Grow(1).Spacing(14.0f).Visible(false);

        auto& DonePage = Body.Add<lg::Column>();
        DonePage.Grow(1).Spacing(14.0f).Visible(false);

        // --- Progress Page (shared between install & uninstall) ---
        auto& ProgCard = ProgressPage.Add<lg::Card>();
        ProgCard.Radius(20.0f).Padding(20.0f).Spacing(14.0f);
        auto& ProgTitle = ProgCard.Add<lg::Label>(
            IsUninstall
                ? lgx::Loc(L"Uninstalling PrismZip...", L"正在卸载 PrismZip...")
                : lgx::Loc(L"Installing PrismZip...", L"正在安装 PrismZip..."),
            lg::TextRole::BodyStrong);
        auto& ProgBar = ProgCard.Add<lg::Progress>(0.0f);
        ProgBar.Grow(1).ShowValue(true).AccentColor(kAccentBlue).CompleteWave(true);
        auto& ProgDetail = ProgCard.Add<lg::Label>(
            lgx::Loc(L"Preparing...", L"准备中..."),
            lg::TextRole::Caption);
        ProgDetail.Tone(lg::LabelTone::Secondary);
        ProgressPage.Add<lg::Spacer>();

        // --- Done Page ---
        auto& DoneCard = DonePage.Add<lg::Card>();
        DoneCard.Radius(20.0f).Padding(20.0f).Spacing(10.0f);
        auto& DoneHeader = DoneCard.Add<lg::Row>();
        DoneHeader.Spacing(10.0f);
        auto& DoneIcon = DoneHeader.Add<lg::IconView>(lg::Icon::Check);
        DoneIcon.Bead().IconSize(20.0f);
        auto& DoneTitle = DoneHeader.Add<lg::Label>(
            IsUninstall
                ? lgx::Loc(L"Uninstall Complete", L"卸载完成")
                : lgx::Loc(L"Installation Complete", L"安装完成"),
            lg::TextRole::Subtitle);
        DoneTitle.Grow(1);

        auto& DoneDesc = DoneCard.Add<lg::Label>(L"", lg::TextRole::Body);
        DoneDesc.Tone(lg::LabelTone::Secondary).Wrap(true);

        lg::Button* DefaultAppsBtn = nullptr;
        if (!IsUninstall)
        {
            auto& AssocHintRow = DoneCard.Add<lg::Row>();
            DefaultAppsBtn = &AssocHintRow.Add<lg::Button>(
                lgx::Loc(L"Open Windows Default Apps Settings", L"打开 Windows 默认应用设置"),
                lg::GlassSize::Small);
            DefaultAppsBtn->Quiet(true)
                .Icon(lg::Icon::ArrowUpRight01, true)
                .OnClick([]() { OpenWindowsDefaultApps(); });
        }

        DonePage.Add<lg::Spacer>();
        auto& DoneActions = DonePage.Add<lg::Row>();
        DoneActions.Spacing(10.0f);

        std::wstring FinalInstallDir;
        bool InstalledOk = false;
        lg::Button* LaunchBtnPtr = nullptr;

        if (!IsUninstall)
        {
            DoneActions.Add<lg::Button>(lgx::Loc(L"Finish", L"完成"), lg::GlassSize::Medium)
                .OnClick([&]() { Window.Close(); });
            auto& LaunchBtn = DoneActions.Add<lg::Button>(
                lgx::Loc(L"Launch PrismZip", L"立即启动 PrismZip"),
                lg::GlassSize::Medium);
            LaunchBtnPtr = &LaunchBtn;
            LaunchBtn.Grow(1)
                .Selected(true, kAccentBlue)
                .Icon(lg::Icon::Play, false)
                .OnClick([&]()
                {
                    if (InstalledOk && !FinalInstallDir.empty())
                    {
                        const std::wstring Exe = FinalInstallDir + L"\\PrismZip.exe";
                        ::ShellExecuteW(nullptr, L"open", Exe.c_str(), nullptr, FinalInstallDir.c_str(), SW_SHOWNORMAL);
                    }
                    Window.Close();
                });
        }
        else
        {
            DoneActions.Add<lg::Spacer>();
            DoneActions.Add<lg::Button>(lgx::Loc(L"Close", L"关闭"), lg::GlassSize::Medium)
                .Selected(true, kAccentBlue)
                .OnClick([&]() { Window.Close(); });
        }

        // --- Ready Page ---
        if (!IsUninstall)
        {
            std::wstring ExistingDir = ReadRegSz(HKEY_CURRENT_USER, kUninstallRegKey, L"InstallLocation");
            std::wstring InitialDir = !Cli.CustomDir.empty()
                ? Cli.CustomDir
                : (!ExistingDir.empty() ? ExistingDir : GetDefaultInstallDir());

            auto& ConfigCard = ReadyPage.Add<lg::Card>();
            ConfigCard.Radius(20.0f).Padding(16.0f).Spacing(12.0f);

            // Install path row
            auto& PathBlock = ConfigCard.Add<lg::Column>();
            PathBlock.Spacing(6.0f);
            PathBlock.Add<lg::Label>(
                lgx::Loc(L"Install Location", L"安装目录"),
                lg::TextRole::CaptionStrong)
                .Tone(lg::LabelTone::Secondary);

            auto& PathRow = PathBlock.Add<lg::Row>();
            PathRow.Spacing(8.0f);
            auto& PathInput = PathRow.Add<lg::Input>(L"", lg::InputSize::Small);
            PathInput.Clearable(false).Grow(1);
            PathInput.Text(InitialDir);

            PathRow.Add<lg::Button>(lgx::Loc(L"Browse", L"更改"), lg::GlassSize::Small)
                .Icon(lg::Icon::Folder01, false)
                .OnClick([&]()
                {
                    auto Picked = lg::file_dialog::PickFolder(
                        Window.NativeHandle(),
                        PathInput.Text(),
                        lgx::Loc(L"Choose Install Folder", L"选择 PrismZip 安装目录"));
                    if (Picked && !Picked->empty())
                    {
                        std::wstring Dir = TrimSlashes(*Picked);
                        // Append \PrismZip when user picks a generic folder like D:\Apps
                        const fs::path P(Dir);
                        std::wstring Leaf = P.filename().wstring();
                        std::wstring LeafLower = Leaf;
                        for (auto& Ch : LeafLower) Ch = static_cast<wchar_t>(std::towlower(Ch));
                        if (LeafLower != L"prismzip")
                        {
                            Dir += L"\\PrismZip";
                        }
                        PathInput.Text(Dir);
                    }
                });

            ConfigCard.Add<lg::Divider>();

            // Option checkboxes
            auto& DesktopCb = ConfigCard.Add<lg::Checkbox>(
                lgx::Loc(L"Create Desktop shortcut", L"创建桌面图标"),
                !Cli.NoDesktop);
            DesktopCb.Description(lgx::Loc(
                L"Add a PrismZip shortcut to your Desktop",
                L"在桌面创建 PrismZip 快捷方式"))
                .AccentColor(kAccentBlue);

            auto& CtxMenuCb = ConfigCard.Add<lg::Checkbox>(
                lgx::Loc(L"Add Explorer right-click menu", L"添加资源管理器右键菜单"),
                !Cli.NoContextMenu);
            CtxMenuCb.Description(lgx::Loc(
                L"Quick extract, compress & HASH menu (customizable in Settings)",
                L"右键快捷解压、压缩与校验（可在软件设置中自定义显示项目）"))
                .AccentColor(kAccentBlue);

            auto& AssocCb = ConfigCard.Add<lg::Checkbox>(
                lgx::Loc(L"Set as default archive software", L"设置为默认压缩软件"),
                !Cli.NoAssoc);
            AssocCb.Description(lgx::Loc(
                L"Register 16 archive formats & icons (opens Win11 Default Apps if needed)",
                L"注册 16 种格式与专属图标（Win11 已锁定格式将自动跳转系统设置确认）"))
                .AccentColor(kAccentBlue);

            ReadyPage.Add<lg::Spacer>();

            auto& ActionsRow = ReadyPage.Add<lg::Row>();
            ActionsRow.Spacing(10.0f);
            ActionsRow.Add<lg::Button>(lgx::Loc(L"Cancel", L"取消"), lg::GlassSize::Medium)
                .OnClick([&]() { Window.Close(); });

            auto& InstallBtn = ActionsRow.Add<lg::Button>(
                lgx::Loc(L"Install Now", L"立即安装"),
                lg::GlassSize::Medium);
            InstallBtn.Grow(1)
                .Selected(true, kAccentBlue)
                .Icon(lg::Icon::Download01, false)
                .OnClick([&]()
                {
                    if (Busy.load())
                    {
                        return;
                    }
                    std::wstring TargetDir = TrimSlashes(PathInput.Text());
                    if (TargetDir.empty())
                    {
                        PathInput.Error(lgx::Loc(L"Please choose an install folder.", L"请选择安装目录"));
                        return;
                    }

                    InstallOptions Opt;
                    Opt.InstallDir = TargetDir;
                    Opt.CreateDesktopShortcut = DesktopCb.Checked();
                    Opt.AddContextMenu = CtxMenuCb.Checked();
                    Opt.SetAsDefaultArchiver = AssocCb.Checked();

                    Busy.store(true);
                    ReadyPage.Visible(false);
                    ProgressPage.Visible(true);
                    ProgBar.Value(0.02f);

                    auto Disp = Window.Dispatcher();
                    Worker = std::thread([&, Opt, Disp]()
                    {
                        std::wstring Err;
                        const bool Ok = RunInstallRoutine(
                            Opt,
                            [&](float Value, std::wstring Detail)
                            {
                                Disp.Post([&, Value, Detail = std::move(Detail)]()
                                {
                                    ProgBar.Value(Value);
                                    ProgDetail.Text(Detail);
                                });
                            },
                            Err);

                        Disp.Post([&, Ok, Err = std::move(Err), Dir = Opt.InstallDir, SetAssoc = Opt.SetAsDefaultArchiver]()
                        {
                            Busy.store(false);
                            InstalledOk = Ok;
                            FinalInstallDir = Dir;
                            ProgressPage.Visible(false);
                            DonePage.Visible(true);

                            if (Ok)
                            {
                                DoneIcon.Glyph(lg::Icon::Check);
                                DoneTitle.Text(lgx::Loc(L"Installation Complete", L"安装完成"));
                                const bool NeedWin11Confirm = SetAssoc && HasLockedUserChoiceConflict();
                                if (NeedWin11Confirm)
                                {
                                    DoneDesc.Text(
                                        std::wstring(lgx::Loc(
                                            L"PrismZip has been installed to:\n",
                                            L"PrismZip 已安装到：\n")) +
                                        Dir +
                                        std::wstring(lgx::Loc(
                                            L"\n\nWindows 11 protects existing file defaults (such as .zip / .7z). Windows Settings has been opened so you can confirm PrismZip in one click.",
                                            L"\n\n由于 Windows 11 系统默认应用保护，已关联到其他软件的格式（如 .zip / .7z）已为您自动打开系统“默认应用”设置页，点击 PrismZip 确认即可生效。")));
                                    OpenWindowsDefaultApps();
                                }
                                else
                                {
                                    DoneDesc.Text(
                                        std::wstring(lgx::Loc(L"PrismZip has been installed to:\n", L"PrismZip 已成功安装到：\n")) +
                                        Dir);
                                }
                                if (DefaultAppsBtn)
                                {
                                    DefaultAppsBtn->Visible(SetAssoc);
                                }
                                if (LaunchBtnPtr)
                                {
                                    LaunchBtnPtr->Visible(true);
                                }
                            }
                            else
                            {
                                DoneIcon.Glyph(lg::Icon::Delete02);
                                DoneTitle.Text(lgx::Loc(L"Installation Failed", L"安装失败"));
                                DoneDesc.Text(Err);
                                if (DefaultAppsBtn)
                                {
                                    DefaultAppsBtn->Visible(false);
                                }
                                if (LaunchBtnPtr)
                                {
                                    LaunchBtnPtr->Visible(false);
                                }
                            }
                        });
                    });
                });
        }
        else
        {
            std::wstring TargetDir = !Cli.CustomDir.empty()
                ? Cli.CustomDir
                : ReadRegSz(HKEY_CURRENT_USER, kUninstallRegKey, L"InstallLocation");
            if (TargetDir.empty())
            {
                TargetDir = fs::path(GetSelfExePath()).parent_path().wstring();
            }

            auto& InfoCard = ReadyPage.Add<lg::Card>();
            InfoCard.Radius(20.0f).Padding(16.0f).Spacing(12.0f);

            InfoCard.Add<lg::Label>(
                std::wstring(lgx::Loc(L"Install Location: ", L"安装目录：")) + TargetDir,
                lg::TextRole::Body)
                .Wrap(true);

            InfoCard.Add<lg::Label>(
                lgx::Loc(
                    L"This will remove PrismZip files, shortcuts, and file type associations.",
                    L"此操作将移除 PrismZip 程序文件、快捷方式及系统文件关联。"),
                lg::TextRole::Caption)
                .Tone(lg::LabelTone::Secondary)
                .Wrap(true);

            InfoCard.Add<lg::Divider>();

            auto& KeepCb = InfoCard.Add<lg::Checkbox>(
                lgx::Loc(L"Keep personal settings and Password Vault", L"保留个人外观设置与密码保险库"),
                true);
            KeepCb.AccentColor(kAccentBlue);

            ReadyPage.Add<lg::Spacer>();

            auto& ActionsRow = ReadyPage.Add<lg::Row>();
            ActionsRow.Spacing(10.0f);
            ActionsRow.Add<lg::Button>(lgx::Loc(L"Cancel", L"取消"), lg::GlassSize::Medium)
                .OnClick([&]() { Window.Close(); });

            auto& UninstBtn = ActionsRow.Add<lg::Button>(
                lgx::Loc(L"Uninstall", L"立即卸载"),
                lg::GlassSize::Medium);
            UninstBtn.Grow(1)
                .Selected(true, kDangerRed)
                .Icon(lg::Icon::Delete02, false)
                .OnClick([&, TargetDir]()
                {
                    if (Busy.load())
                    {
                        return;
                    }
                    const bool Keep = KeepCb.Checked();
                    Busy.store(true);
                    ReadyPage.Visible(false);
                    ProgressPage.Visible(true);

                    auto Disp = Window.Dispatcher();
                    Worker = std::thread([&, TargetDir, Keep, Disp]()
                    {
                        std::wstring Cleanup;
                        RunUninstallRoutine(
                            TargetDir,
                            Keep,
                            [&](float Value, std::wstring Detail)
                            {
                                Disp.Post([&, Value, Detail = std::move(Detail)]()
                                {
                                    ProgBar.Value(Value);
                                    ProgDetail.Text(Detail);
                                });
                            },
                            Cleanup);

                        Disp.Post([&, Cleanup = std::move(Cleanup)]()
                        {
                            Busy.store(false);
                            SelfCleanupCmd = Cleanup;
                            ProgressPage.Visible(false);
                            DonePage.Visible(true);
                            DoneTitle.Text(lgx::Loc(L"Uninstall Complete", L"卸载完成"));
                            DoneDesc.Text(lgx::Loc(
                                L"PrismZip has been cleanly removed from your computer.",
                                L"PrismZip 已从您的计算机中清理完成。"));
                        });
                    });
                });
        }

        // Live theme sync with Windows system theme
        Window.OnNativeMessage([&](uint32_t Msg, std::uintptr_t, std::intptr_t)
        {
            if (Msg == WM_SETTINGCHANGE)
            {
                const bool NowDark = lgx::IsSystemDarkMode();
                Host.Scheme(NowDark ? lg::Scheme::Dark : lg::Scheme::Light);
                Host.BackdropShader(lg::WorkspaceBackdrop(NowDark)).BackdropMotion(true);
                lgx::ApplyWindowDarkAttribute(static_cast<HWND>(Window.NativeHandle()), NowDark);
                Window.Invalidate();
            }
        });

        if (!Window.Create())
        {
            return 1;
        }
        HWND Hwnd = static_cast<HWND>(Window.NativeHandle());
        lgx::ApplyWindowDarkAttribute(Hwnd, Dark);
        lgx::CenterWindow(Hwnd, nullptr);
        Window.Show(true);

        const int Code = lg::App::Run();
        if (Worker.joinable())
        {
            Worker.join();
        }
        if (!SelfCleanupCmd.empty())
        {
            LaunchSelfCleanup(SelfCleanupCmd);
        }
        return Code;
    }
}

int WINAPI wWinMain(HINSTANCE, HINSTANCE, PWSTR, int)
{
    const CliArgs Cli = ParseCommandLine();
    if (Cli.Silent)
    {
        if (Cli.Uninstall)
        {
            std::wstring TargetDir = !Cli.CustomDir.empty()
                ? Cli.CustomDir
                : ReadRegSz(HKEY_CURRENT_USER, kUninstallRegKey, L"InstallLocation");
            std::wstring Cleanup;
            RunUninstallRoutine(TargetDir, true, [](float, std::wstring) {}, Cleanup);
            LaunchSelfCleanup(Cleanup);
            return 0;
        }
        InstallOptions Opt;
        Opt.InstallDir = !Cli.CustomDir.empty() ? Cli.CustomDir : GetDefaultInstallDir();
        Opt.CreateDesktopShortcut = !Cli.NoDesktop;
        Opt.AddContextMenu = !Cli.NoContextMenu;
        Opt.SetAsDefaultArchiver = !Cli.NoAssoc;
        std::wstring Err;
        return RunInstallRoutine(Opt, [](float, std::wstring) {}, Err) ? 0 : 1;
    }

    return RunGuiSetup(Cli);
}
