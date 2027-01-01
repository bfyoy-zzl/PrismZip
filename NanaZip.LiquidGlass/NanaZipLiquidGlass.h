#pragma once

#include <Windows.h>
#include <cstdint>
#include <functional>
#include <string>
#include <string_view>

#include <lg/lg.h>

namespace NanaZip::LiquidGlass
{
    enum class ThemeMode : DWORD
    {
        System = 0,
        Light = 1,
        Dark = 2
    };

    enum class BackdropMode : DWORD
    {
        MeshGradient = 0,
        Saplings = 1,
        CustomImage = 2,
        Solid = 3
    };

    struct AppearanceSettings
    {
        ThemeMode Theme = ThemeMode::System;
        BackdropMode Backdrop = BackdropMode::MeshGradient;
        bool BackdropMotion = true;
        DWORD BackdropFps = 30;
        std::wstring BackdropImagePath;
        bool ToolbarIconsOnly = false;
    };

    AppearanceSettings LoadAppearanceSettings();
    void SaveAppearanceSettings(const AppearanceSettings& Settings);

    bool IsSystemDarkMode();
    bool ResolveEffectiveDarkMode(ThemeMode Mode);

    void ApplyWindowDarkAttribute(HWND WindowHandle, bool Dark);
    void ApplyAppearance(
        lg::GlassHost& Host,
        lg::Window* Window = nullptr,
        const AppearanceSettings* Override = nullptr);

    void InitializeFonts();
    lg::IconImage LoadAppIconImage();

    bool IsChineseLanguage();
    std::wstring_view Loc(std::wstring_view En, std::wstring_view Zh);

    std::wstring FormatBytes(uint64_t Bytes, bool HumanReadable);
    std::wstring FormatFileTimeLocal(const FILETIME& UtcFileTime);
    std::wstring FormatSpeed(uint64_t BytesPerSec);
    std::wstring FormatDuration(uint64_t Seconds);
    lg::Icon IconForItem(std::wstring_view Name, bool IsDir, bool IsDrive = false);

    // Center a window relative to its owner (or nearest monitor work area).
    void CenterWindow(HWND WindowHandle, HWND OwnerWindowHandle);

    // Ensure LiquidGlass hosted runtime is initialized on the calling UI thread.
    bool EnsureHostedRuntime();

    // Run a modal LiquidGlass dialog window safely over an optional owner HWND.
    void RunModalWindow(lg::Window& DialogWindow, HWND OwnerWindowHandle, bool& OpenFlag);

    // Convenience helper to get a standard GlassHost + WindowFrame inside a dialog window.
    struct ModalChrome
    {
        lg::GlassHost* Host = nullptr;
        lg::WindowFrame* Frame = nullptr;
        lg::Column* Body = nullptr;
    };

    ModalChrome BuildModalChrome(
        lg::Window& Window,
        std::wstring_view Title,
        bool ShowMinimize = false,
        bool ShowMaximize = false);
}
