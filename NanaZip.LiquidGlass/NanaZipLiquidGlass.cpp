#include "NanaZipLiquidGlass.h"

#include <dwmapi.h>
#include <shlwapi.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cwctype>
#include <fstream>
#include <vector>

#ifndef DWMWA_USE_IMMERSIVE_DARK_MODE
#define DWMWA_USE_IMMERSIVE_DARK_MODE 20
#endif

namespace NanaZip::LiquidGlass
{
    namespace
    {
        constexpr wchar_t kFmRegPath[] = L"Software\\PrismZip\\FM";
        constexpr wchar_t kRootRegPath[] = L"Software\\PrismZip";

        DWORD ReadRegDword(HKEY Root, LPCWSTR SubKey, LPCWSTR ValueName, DWORD DefaultValue)
        {
            DWORD Value = DefaultValue;
            DWORD Size = sizeof(Value);
            HKEY Key = nullptr;
            if (ERROR_SUCCESS == ::RegOpenKeyExW(Root, SubKey, 0, KEY_READ, &Key))
            {
                DWORD Type = 0;
                if (ERROR_SUCCESS != ::RegQueryValueExW(
                        Key, ValueName, nullptr, &Type,
                        reinterpret_cast<LPBYTE>(&Value), &Size) ||
                    Type != REG_DWORD)
                {
                    Value = DefaultValue;
                }
                ::RegCloseKey(Key);
            }
            return Value;
        }

        std::wstring ReadRegString(HKEY Root, LPCWSTR SubKey, LPCWSTR ValueName)
        {
            std::wstring Result;
            HKEY Key = nullptr;
            if (ERROR_SUCCESS == ::RegOpenKeyExW(Root, SubKey, 0, KEY_READ, &Key))
            {
                DWORD Type = 0;
                DWORD Bytes = 0;
                if (ERROR_SUCCESS == ::RegQueryValueExW(Key, ValueName, nullptr, &Type, nullptr, &Bytes) &&
                    (Type == REG_SZ || Type == REG_EXPAND_SZ) && Bytes >= sizeof(wchar_t))
                {
                    Result.resize(Bytes / sizeof(wchar_t));
                    if (ERROR_SUCCESS == ::RegQueryValueExW(
                            Key, ValueName, nullptr, &Type,
                            reinterpret_cast<LPBYTE>(Result.data()), &Bytes))
                    {
                        while (!Result.empty() && Result.back() == L'\0')
                        {
                            Result.pop_back();
                        }
                    }
                    else
                    {
                        Result.clear();
                    }
                }
                ::RegCloseKey(Key);
            }
            return Result;
        }

        void WriteRegDword(HKEY Root, LPCWSTR SubKey, LPCWSTR ValueName, DWORD Value)
        {
            HKEY Key = nullptr;
            if (ERROR_SUCCESS == ::RegCreateKeyExW(
                    Root, SubKey, 0, nullptr, REG_OPTION_NON_VOLATILE,
                    KEY_WRITE, nullptr, &Key, nullptr))
            {
                ::RegSetValueExW(
                    Key, ValueName, 0, REG_DWORD,
                    reinterpret_cast<const BYTE*>(&Value), sizeof(Value));
                ::RegCloseKey(Key);
            }
        }

        void WriteRegString(HKEY Root, LPCWSTR SubKey, LPCWSTR ValueName, const std::wstring& Value)
        {
            HKEY Key = nullptr;
            if (ERROR_SUCCESS == ::RegCreateKeyExW(
                    Root, SubKey, 0, nullptr, REG_OPTION_NON_VOLATILE,
                    KEY_WRITE, nullptr, &Key, nullptr))
            {
                ::RegSetValueExW(
                    Key, ValueName, 0, REG_SZ,
                    reinterpret_cast<const BYTE*>(Value.c_str()),
                    static_cast<DWORD>((Value.size() + 1) * sizeof(wchar_t)));
                ::RegCloseKey(Key);
            }
        }

        std::wstring GetModuleDirectory()
        {
            wchar_t Buffer[MAX_PATH * 4]{};
            HMODULE Module = nullptr;
            ::GetModuleHandleExW(
                GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                reinterpret_cast<LPCWSTR>(&GetModuleDirectory),
                &Module);
            DWORD Len = ::GetModuleFileNameW(Module, Buffer, static_cast<DWORD>(std::size(Buffer)));
            if (Len == 0)
            {
                Len = ::GetModuleFileNameW(nullptr, Buffer, static_cast<DWORD>(std::size(Buffer)));
            }
            std::wstring Path(Buffer, Len);
            const size_t Slash = Path.find_last_of(L"\\/");
            if (Slash != std::wstring::npos)
            {
                Path.resize(Slash + 1);
            }
            return Path;
        }

        std::vector<std::byte> ReadFileBytes(const std::wstring& Path)
        {
            std::ifstream File(Path, std::ios::binary | std::ios::ate);
            if (!File)
            {
                return {};
            }
            const auto Size = File.tellg();
            if (Size <= 0 || Size > 16 * 1024 * 1024)
            {
                return {};
            }
            File.seekg(0, std::ios::beg);
            std::vector<std::byte> Data(static_cast<size_t>(Size));
            if (!File.read(reinterpret_cast<char*>(Data.data()), Size))
            {
                return {};
            }
            return Data;
        }
    }

    AppearanceSettings LoadAppearanceSettings()
    {
        AppearanceSettings S;
        DWORD Theme = ReadRegDword(HKEY_CURRENT_USER, kFmRegPath, L"ThemeMode", 0);
        if (Theme > static_cast<DWORD>(ThemeMode::Dark))
        {
            Theme = 0;
        }
        S.Theme = static_cast<ThemeMode>(Theme);

        DWORD Backdrop = ReadRegDword(HKEY_CURRENT_USER, kFmRegPath, L"BackdropMode", 0);
        if (Backdrop > static_cast<DWORD>(BackdropMode::Solid))
        {
            Backdrop = 0;
        }
        S.Backdrop = static_cast<BackdropMode>(Backdrop);

        S.BackdropMotion = ReadRegDword(HKEY_CURRENT_USER, kFmRegPath, L"BackdropMotion", 1) != 0;
        DWORD Fps = ReadRegDword(HKEY_CURRENT_USER, kFmRegPath, L"BackdropFps", 30);
        S.BackdropFps = (Fps >= 50) ? 60u : 30u;
        S.BackdropImagePath = ReadRegString(HKEY_CURRENT_USER, kFmRegPath, L"BackdropImagePath");
        S.ToolbarIconsOnly = ReadRegDword(HKEY_CURRENT_USER, kFmRegPath, L"ToolbarIconsOnly", 0) != 0;
        return S;
    }

    void SaveAppearanceSettings(const AppearanceSettings& Settings)
    {
        WriteRegDword(HKEY_CURRENT_USER, kFmRegPath, L"ThemeMode", static_cast<DWORD>(Settings.Theme));
        WriteRegDword(HKEY_CURRENT_USER, kFmRegPath, L"BackdropMode", static_cast<DWORD>(Settings.Backdrop));
        WriteRegDword(HKEY_CURRENT_USER, kFmRegPath, L"BackdropMotion", Settings.BackdropMotion ? 1u : 0u);
        WriteRegDword(HKEY_CURRENT_USER, kFmRegPath, L"BackdropFps", (Settings.BackdropFps >= 50) ? 60u : 30u);
        WriteRegString(HKEY_CURRENT_USER, kFmRegPath, L"BackdropImagePath", Settings.BackdropImagePath);
        WriteRegDword(HKEY_CURRENT_USER, kFmRegPath, L"ToolbarIconsOnly", Settings.ToolbarIconsOnly ? 1u : 0u);
    }

    bool IsSystemDarkMode()
    {
        const DWORD AppsUseLightTheme = ReadRegDword(
            HKEY_CURRENT_USER,
            L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize",
            L"AppsUseLightTheme",
            1);
        return AppsUseLightTheme == 0;
    }

    bool ResolveEffectiveDarkMode(ThemeMode Mode)
    {
        switch (Mode)
        {
        case ThemeMode::Light:
            return false;
        case ThemeMode::Dark:
            return true;
        default:
            return IsSystemDarkMode();
        }
    }

    void ApplyWindowDarkAttribute(HWND WindowHandle, bool Dark)
    {
        if (!WindowHandle)
        {
            return;
        }
        const BOOL Value = Dark ? TRUE : FALSE;
        ::DwmSetWindowAttribute(WindowHandle, DWMWA_USE_IMMERSIVE_DARK_MODE, &Value, sizeof(Value));
    }

    void ApplyAppearance(
        lg::GlassHost& Host,
        lg::Window* Window,
        const AppearanceSettings* Override)
    {
        const AppearanceSettings Settings = Override ? *Override : LoadAppearanceSettings();
        const bool Dark = ResolveEffectiveDarkMode(Settings.Theme);

        Host.Scheme(Dark ? lg::Scheme::Dark : lg::Scheme::Light);
        Host.Material(lg::MaterialKind::Regular);
        Host.BackdropFps(static_cast<int>(Settings.BackdropFps >= 50 ? 60 : 30));

        switch (Settings.Backdrop)
        {
        case BackdropMode::Saplings:
            Host.BackdropShader(lg::SaplingsBackdrop(Dark))
                .BackdropMotion(Settings.BackdropMotion)
                .BackdropPointer(true);
            break;

        case BackdropMode::CustomImage:
            if (!Settings.BackdropImagePath.empty() &&
                ::GetFileAttributesW(Settings.BackdropImagePath.c_str()) != INVALID_FILE_ATTRIBUTES)
            {
                Host.BackdropImage(Settings.BackdropImagePath)
                    .BackdropVeil(Dark
                        ? lg::Color{0.05f, 0.07f, 0.11f, 0.44f}
                        : lg::Color{0.96f, 0.97f, 1.00f, 0.36f})
                    .BackdropMotion(false)
                    .BackdropPointer(false);
                break;
            }
            [[fallthrough]];

        case BackdropMode::MeshGradient:
            Host.BackdropShader(lg::WorkspaceBackdrop(Dark))
                .BackdropMotion(Settings.BackdropMotion)
                .BackdropPointer(false);
            break;

        case BackdropMode::Solid:
            Host.BackdropColor(Dark ? lg::Color::Hex(0x131722) : lg::Color::Hex(0xE6EBF5))
                .BackdropMotion(false)
                .BackdropPointer(false);
            Host.TrimResources();
            if (Window)
            {
                Window->TrimGpuMemory();
            }
            break;
        }

        if (Window && Window->NativeHandle())
        {
            ApplyWindowDarkAttribute(static_cast<HWND>(Window->NativeHandle()), Dark);
            Window->Invalidate();
        }
    }

    void InitializeFonts()
    {
        static bool Done = false;
        if (Done)
        {
            return;
        }
        Done = true;

        // 方案 6：仅加载界面实际使用的核心字重（Regular / Medium / SemiBold），减少字体映射与字形缓存占用
        const std::wstring Dir = GetModuleDirectory() + L"fonts\\";
        static constexpr const wchar_t* kFonts[] = {
            L"Geist-Regular.ttf",
            L"Geist-Medium.ttf",
            L"Geist-SemiBold.ttf"
        };
        for (const wchar_t* Name : kFonts)
        {
            const std::wstring Path = Dir + Name;
            if (::GetFileAttributesW(Path.c_str()) != INVALID_FILE_ATTRIBUTES)
            {
                lg::AddFont(Path);
            }
        }
    }

    lg::IconImage LoadAppIconImage()
    {
        static lg::IconImage Cached = []() -> lg::IconImage
        {
            const std::wstring Dir = GetModuleDirectory();
            const std::wstring Candidates[] = {
                Dir + L"Assets\\PrismZip.ico",
                Dir + L"Assets\\NanaZip.ico",
                Dir + L"PrismZip.ico",
                Dir + L"..\\..\\..\\..\\Assets\\PrismZip.ico",
                Dir + L"..\\..\\..\\..\\Assets\\NanaZip.ico"
            };
            for (const auto& Path : Candidates)
            {
                auto Bytes = ReadFileBytes(Path);
                if (!Bytes.empty())
                {
                    auto Img = lg::IconImage::FromIco(Bytes);
                    if (!Img.Empty())
                    {
                        return Img;
                    }
                }
            }
            return {};
        }();
        return Cached;
    }

    bool IsChineseLanguage()
    {
        const std::wstring RegLang = ReadRegString(HKEY_CURRENT_USER, kRootRegPath, L"Lang");
        if (!RegLang.empty() && RegLang != L"-")
        {
            std::wstring Lower = RegLang;
            for (auto& Ch : Lower)
            {
                Ch = static_cast<wchar_t>(std::towlower(Ch));
            }
            return Lower.starts_with(L"zh");
        }
        const LANGID LangId = ::GetUserDefaultUILanguage();
        return PRIMARYLANGID(LangId) == LANG_CHINESE;
    }

    std::wstring_view Loc(std::wstring_view En, std::wstring_view Zh)
    {
        return IsChineseLanguage() ? Zh : En;
    }

    std::wstring FormatBytes(uint64_t Bytes, bool HumanReadable)
    {
        if (HumanReadable)
        {
            static constexpr const wchar_t* kUnits[] = { L"B", L"KiB", L"MiB", L"GiB", L"TiB", L"PiB" };
            double Value = static_cast<double>(Bytes);
            size_t Unit = 0;
            while (Value >= 1024.0 && Unit + 1 < std::size(kUnits))
            {
                Value /= 1024.0;
                ++Unit;
            }
            wchar_t Buf[64]{};
            if (Unit == 0)
            {
                std::swprintf(Buf, std::size(Buf), L"%llu B", static_cast<unsigned long long>(Bytes));
            }
            else if (Value >= 100.0)
            {
                std::swprintf(Buf, std::size(Buf), L"%.1f %s", Value, kUnits[Unit]);
            }
            else
            {
                std::swprintf(Buf, std::size(Buf), L"%.2f %s", Value, kUnits[Unit]);
            }
            return Buf;
        }

        std::wstring Raw = std::to_wstring(Bytes);
        std::wstring Out;
        Out.reserve(Raw.size() + Raw.size() / 3);
        const size_t N = Raw.size();
        for (size_t i = 0; i < N; ++i)
        {
            if (i > 0 && (N - i) % 3 == 0)
            {
                Out.push_back(L',');
            }
            Out.push_back(Raw[i]);
        }
        return Out;
    }

    std::wstring FormatFileTimeLocal(const FILETIME& UtcFileTime)
    {
        if (UtcFileTime.dwHighDateTime == 0 && UtcFileTime.dwLowDateTime == 0)
        {
            return {};
        }
        FILETIME LocalFt{};
        SYSTEMTIME St{};
        if (!::FileTimeToLocalFileTime(&UtcFileTime, &LocalFt) ||
            !::FileTimeToSystemTime(&LocalFt, &St))
        {
            return {};
        }
        wchar_t Buf[32]{};
        std::swprintf(
            Buf,
            std::size(Buf),
            L"%04u-%02u-%02u %02u:%02u",
            St.wYear,
            St.wMonth,
            St.wDay,
            St.wHour,
            St.wMinute);
        return Buf;
    }

    std::wstring FormatSpeed(uint64_t BytesPerSec)
    {
        return FormatBytes(BytesPerSec, true) + L"/s";
    }

    std::wstring FormatDuration(uint64_t Seconds)
    {
        const uint64_t H = Seconds / 3600;
        const uint64_t M = (Seconds % 3600) / 60;
        const uint64_t S = Seconds % 60;
        wchar_t Buf[32]{};
        std::swprintf(
            Buf,
            std::size(Buf),
            L"%02llu:%02llu:%02llu",
            static_cast<unsigned long long>(H),
            static_cast<unsigned long long>(M),
            static_cast<unsigned long long>(S));
        return Buf;
    }

    lg::Icon IconForItem(std::wstring_view Name, bool IsDir, bool IsDrive)
    {
        if (IsDrive)
        {
            return lg::Icon::HardDrive;
        }
        if (IsDir)
        {
            return lg::Icon::Folder01;
        }

        const size_t Dot = Name.find_last_of(L'.');
        if (Dot == std::wstring_view::npos || Dot + 1 >= Name.size())
        {
            return lg::Icon::File01;
        }

        std::wstring Ext(Name.substr(Dot + 1));
        for (auto& Ch : Ext)
        {
            Ch = static_cast<wchar_t>(std::towlower(Ch));
        }

        if (Ext == L"7z" || Ext == L"zip" || Ext == L"rar" || Ext == L"tar" ||
            Ext == L"gz" || Ext == L"tgz" || Ext == L"bz2" || Ext == L"xz" ||
            Ext == L"zst" || Ext == L"lz4" || Ext == L"lz5" || Ext == L"br" ||
            Ext == L"cab" || Ext == L"wim" || Ext == L"iso" || Ext == L"dmg" ||
            Ext == L"vhd" || Ext == L"vhdx" || Ext == L"rpm" || Ext == L"deb" ||
            Ext == L"jar" || Ext == L"apk" || Ext == L"msix" || Ext == L"appx")
        {
            return lg::Icon::FileZip;
        }
        if (Ext == L"pdf")
        {
            return lg::Icon::Pdf02;
        }
        if (Ext == L"doc" || Ext == L"docx" || Ext == L"rtf")
        {
            return lg::Icon::Doc02;
        }
        if (Ext == L"xls" || Ext == L"xlsx" || Ext == L"csv")
        {
            return lg::Icon::Xls02;
        }
        if (Ext == L"ppt" || Ext == L"pptx")
        {
            return lg::Icon::Ppt02;
        }
        if (Ext == L"txt" || Ext == L"md" || Ext == L"log" || Ext == L"ini" ||
            Ext == L"json" || Ext == L"xml" || Ext == L"yaml" || Ext == L"yml" ||
            Ext == L"cfg" || Ext == L"conf")
        {
            return lg::Icon::Txt02;
        }
        if (Ext == L"png" || Ext == L"jpg" || Ext == L"jpeg" || Ext == L"webp" ||
            Ext == L"bmp" || Ext == L"gif" || Ext == L"ico" || Ext == L"svg" ||
            Ext == L"avif" || Ext == L"heic")
        {
            return lg::Icon::Image01;
        }
        if (Ext == L"mp4" || Ext == L"mkv" || Ext == L"avi" || Ext == L"mov" ||
            Ext == L"webm" || Ext == L"wmv")
        {
            return lg::Icon::Video01;
        }
        if (Ext == L"mp3" || Ext == L"flac" || Ext == L"wav" || Ext == L"ogg" ||
            Ext == L"m4a" || Ext == L"aac" || Ext == L"opus")
        {
            return lg::Icon::Headphones;
        }
        return lg::Icon::File02;
    }

    void CenterWindow(HWND WindowHandle, HWND OwnerWindowHandle)
    {
        if (!WindowHandle)
        {
            return;
        }
        RECT WinRect{};
        if (!::GetWindowRect(WindowHandle, &WinRect))
        {
            return;
        }
        const int W = WinRect.right - WinRect.left;
        const int H = WinRect.bottom - WinRect.top;

        RECT RefRect{};
        if (OwnerWindowHandle && ::IsWindow(OwnerWindowHandle) && ::IsWindowVisible(OwnerWindowHandle))
        {
            ::GetWindowRect(OwnerWindowHandle, &RefRect);
        }
        else
        {
            HMONITOR Mon = ::MonitorFromWindow(WindowHandle, MONITOR_DEFAULTTONEAREST);
            MONITORINFO Mi{ sizeof(Mi) };
            if (Mon && ::GetMonitorInfoW(Mon, &Mi))
            {
                RefRect = Mi.rcWork;
            }
            else
            {
                RefRect = { 0, 0, ::GetSystemMetrics(SM_CXSCREEN), ::GetSystemMetrics(SM_CYSCREEN) };
            }
        }

        int X = RefRect.left + ((RefRect.right - RefRect.left) - W) / 2;
        int Y = RefRect.top + ((RefRect.bottom - RefRect.top) - H) / 2;

        HMONITOR Mon = ::MonitorFromPoint(POINT{ X + W / 2, Y + H / 2 }, MONITOR_DEFAULTTONEAREST);
        MONITORINFO Mi{ sizeof(Mi) };
        if (Mon && ::GetMonitorInfoW(Mon, &Mi))
        {
            X = std::clamp(X, static_cast<int>(Mi.rcWork.left), std::max(static_cast<int>(Mi.rcWork.left), static_cast<int>(Mi.rcWork.right) - W));
            Y = std::clamp(Y, static_cast<int>(Mi.rcWork.top), std::max(static_cast<int>(Mi.rcWork.top), static_cast<int>(Mi.rcWork.bottom) - H));
        }

        ::SetWindowPos(WindowHandle, nullptr, X, Y, 0, 0, SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
    }

    bool EnsureHostedRuntime()
    {
        if (lg::App::Hosted())
        {
            return true;
        }
        if (lg::App::InitHosted())
        {
            InitializeFonts();
            return true;
        }
        return false;
    }

    void RunModalWindow(lg::Window& DialogWindow, HWND OwnerWindowHandle, bool& OpenFlag)
    {
        OpenFlag = true;
        if (!DialogWindow.Create())
        {
            OpenFlag = false;
            return;
        }

        HWND DlgHwnd = static_cast<HWND>(DialogWindow.NativeHandle());
        CenterWindow(DlgHwnd, OwnerWindowHandle);

        const bool HadOwner = (OwnerWindowHandle && ::IsWindow(OwnerWindowHandle) && ::IsWindowEnabled(OwnerWindowHandle));
        if (HadOwner)
        {
            ::EnableWindow(OwnerWindowHandle, FALSE);
        }

        DialogWindow.Show(true);

        MSG Msg{};
        bool GotQuit = false;
        WPARAM QuitCode = 0;

        while (OpenFlag && DlgHwnd && ::IsWindow(DlgHwnd))
        {
            const BOOL Ret = ::GetMessageW(&Msg, nullptr, 0, 0);
            if (Ret <= 0)
            {
                if (Ret == 0)
                {
                    GotQuit = true;
                    QuitCode = Msg.wParam;
                }
                break;
            }
            ::TranslateMessage(&Msg);
            ::DispatchMessageW(&Msg);
        }

        if (HadOwner && ::IsWindow(OwnerWindowHandle))
        {
            ::EnableWindow(OwnerWindowHandle, TRUE);
            ::SetForegroundWindow(OwnerWindowHandle);
        }

        if (GotQuit)
        {
            ::PostQuitMessage(static_cast<int>(QuitCode));
        }
    }

    ModalChrome BuildModalChrome(
        lg::Window& Window,
        std::wstring_view Title,
        bool ShowMinimize,
        bool ShowMaximize)
    {
        ModalChrome Chrome;
        auto& Host = Window.Root().Add<lg::GlassHost>();
        Host.Grow(1);
        ApplyAppearance(Host, &Window);

        auto& Frame = Host.Add<lg::WindowFrame>(Window);
        Frame.Title(Title)
             .ShowMinimize(ShowMinimize)
             .ShowMaximize(ShowMaximize);
        auto AppIcon = LoadAppIconImage();
        if (!AppIcon.Empty())
        {
            Frame.Icon(AppIcon);
        }
        else
        {
            Frame.Icon(lg::Icon::Archive);
        }

        auto& Body = Host.Add<lg::Column>();
        Body.Grow(1).Padding(18.0f).Spacing(12.0f);

        Chrome.Host = &Host;
        Chrome.Frame = &Frame;
        Chrome.Body = &Body;
        return Chrome;
    }
}
