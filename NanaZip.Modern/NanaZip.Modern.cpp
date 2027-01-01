/*
 * PROJECT:    NanaZip.Modern
 * FILE:       NanaZip.Modern.cpp
 * PURPOSE:    Native LiquidGlassUI Implementation for NanaZip Modern Experience
 */

#include <Windows.h>
#include <CommCtrl.h>
#include <Shlwapi.h>
#include <shellapi.h>

#include "NanaZip.Modern.h"
#include <NanaZipLiquidGlass.h>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <cwchar>
#include <memory>
#include <mutex>
#include <string>
#include <unordered_map>
#include <vector>

namespace lgx = NanaZip::LiquidGlass;

namespace
{
    std::atomic<bool> g_Initialized{ false };
    std::mutex g_StateMutex;
    std::wstring g_LanguageOverride;

    struct ActiveWindowEntry
    {
        lg::Window* Window = nullptr;
        lg::GlassHost* Host = nullptr;
    };
    std::unordered_map<HWND, ActiveWindowEntry> g_ActiveWindows;

    void RegisterActiveWindow(HWND Hwnd, lg::Window* Win, lg::GlassHost* Host)
    {
        if (!Hwnd)
        {
            return;
        }
        std::lock_guard Lock(g_StateMutex);
        g_ActiveWindows[Hwnd] = { Win, Host };
    }

    void UnregisterActiveWindow(HWND Hwnd)
    {
        if (!Hwnd)
        {
            return;
        }
        std::lock_guard Lock(g_StateMutex);
        g_ActiveWindows.erase(Hwnd);
    }

    void CopyToBuffer(const std::wstring& Value, LPWSTR Buffer, UINT32 Capacity)
    {
        if (!Buffer || Capacity == 0)
        {
            return;
        }
        const size_t Count = std::min<size_t>(Value.size(), Capacity - 1);
        if (Count > 0)
        {
            std::wmemcpy(Buffer, Value.data(), Count);
        }
        Buffer[Count] = L'\0';
    }

    std::wstring QueryFreeSpaceText(const std::wstring& Path)
    {
        std::wstring Probe = Path;
        while (!Probe.empty())
        {
            ULARGE_INTEGER FreeBytes{};
            if (::GetDiskFreeSpaceExW(Probe.c_str(), &FreeBytes, nullptr, nullptr))
            {
                return std::wstring(lgx::Loc(L"Free space: ", L"可用空间：")) +
                       lgx::FormatBytes(FreeBytes.QuadPart, true);
            }
            const size_t Slash = Probe.find_last_of(L"\\/");
            if (Slash == std::wstring::npos || Slash <= 2)
            {
                if (Probe.size() >= 2 && Probe[1] == L':')
                {
                    const std::wstring Root = Probe.substr(0, 2) + L"\\";
                    if (Root != Probe && ::GetDiskFreeSpaceExW(Root.c_str(), &FreeBytes, nullptr, nullptr))
                    {
                        return std::wstring(lgx::Loc(L"Free space: ", L"可用空间：")) +
                               lgx::FormatBytes(FreeBytes.QuadPart, true);
                    }
                }
                break;
            }
            Probe.resize(Slash);
        }
        return {};
    }

    std::wstring StripArchiveExtension(const std::wstring& FileName)
    {
        const size_t Slash = FileName.find_last_of(L"\\/");
        std::wstring Base = (Slash == std::wstring::npos) ? FileName : FileName.substr(Slash + 1);
        const size_t Dot = Base.find_last_of(L'.');
        if (Dot != std::wstring::npos && Dot > 0)
        {
            Base.resize(Dot);
        }
        return Base;
    }

    struct LanguageEntry
    {
        const wchar_t* Tag;
        const wchar_t* Name;
    };

    constexpr LanguageEntry kLanguages[] = {
        { L"en", L"English" },
        { L"zh-Hans", L"中文(简体)" },
        { L"zh-Hant", L"中文(繁體)" },
        { L"ja", L"日本語" },
        { L"ko", L"한국어" },
        { L"de", L"Deutsch" },
        { L"fr", L"Français" },
        { L"es", L"Español" },
        { L"ru", L"Русский" }
    };

    // Progress window runtime state indexed by HWND.
    struct ProgressWindowState
    {
        lg::Window* Window = nullptr;
        lg::GlassHost* Host = nullptr;
        lg::WindowFrame* Frame = nullptr;
        lg::Progress* Bar = nullptr;
        lg::Label* StatusLabel = nullptr;
        lg::Label* FileLabel = nullptr;
        lg::Label* ElapsedLabel = nullptr;
        lg::Label* RemainingLabel = nullptr;
        lg::Label* ProcessedLabel = nullptr;
        lg::Label* SpeedLabel = nullptr;
        lg::Label* RatioLabel = nullptr;
        lg::Button* PauseButton = nullptr;
        lg::Button* CancelButton = nullptr;
        bool ShowCompressionInfo = false;
        bool Paused = false;
        ULONGLONG StartTick = 0;
        SUBCLASSPROC CallerProc = nullptr;
        LPVOID CallerCtx = nullptr;
    };

    std::mutex g_ProgressMutex;
    std::unordered_map<HWND, ProgressWindowState*> g_ProgressWindows;

    LRESULT CALLBACK ProgressProxySubclass(
        _In_ HWND hWnd,
        _In_ UINT uMsg,
        _In_ WPARAM wParam,
        _In_ LPARAM lParam,
        _In_ UINT_PTR uIdSubclass,
        _In_ DWORD_PTR dwRefData)
    {
        auto* State = reinterpret_cast<ProgressWindowState*>(dwRefData);
        // Never let 7-Zip's WM_TIMER handler swallow LiquidGlassUI's own animation timers.
        if (uMsg == WM_TIMER && wParam != 1)
        {
            return ::DefSubclassProc(hWnd, uMsg, wParam, lParam);
        }
        if (State && State->CallerProc)
        {
            return State->CallerProc(
                hWnd,
                uMsg,
                wParam,
                lParam,
                uIdSubclass,
                reinterpret_cast<DWORD_PTR>(State->CallerCtx));
        }
        return ::DefSubclassProc(hWnd, uMsg, wParam, lParam);
    }

    // Copy location path storage indexed by HWND.
    std::mutex g_CopyPathMutex;
    std::unordered_map<HWND, std::wstring> g_CopyLocationPaths;

    struct CopyLocationProxyCtx
    {
        SUBCLASSPROC CallerProc = nullptr;
        LPVOID CallerCtx = nullptr;
    };

    LRESULT CALLBACK CopyLocationProxySubclass(
        _In_ HWND hWnd,
        _In_ UINT uMsg,
        _In_ WPARAM wParam,
        _In_ LPARAM lParam,
        _In_ UINT_PTR uIdSubclass,
        _In_ DWORD_PTR dwRefData)
    {
        auto* Ctx = reinterpret_cast<CopyLocationProxyCtx*>(dwRefData);
        if (uMsg == WM_TIMER)
        {
            return ::DefSubclassProc(hWnd, uMsg, wParam, lParam);
        }
        if (Ctx && Ctx->CallerProc)
        {
            return Ctx->CallerProc(
                hWnd,
                uMsg,
                wParam,
                lParam,
                uIdSubclass,
                reinterpret_cast<DWORD_PTR>(Ctx->CallerCtx));
        }
        return ::DefSubclassProc(hWnd, uMsg, wParam, lParam);
    }
}

// -----------------------------------------------------------------------------
// Legacy string / language exports
// -----------------------------------------------------------------------------

EXTERN_C LPCWSTR WINAPI K7ModernGetLegacyStringResource(
    _In_ UINT32 ResourceId)
{
    // Provide key built-in labels so callers never receive null for critical IDs.
    switch (ResourceId)
    {
    case 2200:
        return lgx::IsChineseLanguage() ? L"跟随系统" : L"System";
    default:
        return nullptr;
    }
}

EXTERN_C LPCWSTR WINAPI K7ModernGetLegacyStringResourceLanguage(
    _In_ UINT32 ResourceId)
{
    UNREFERENCED_PARAMETER(ResourceId);
    return lgx::IsChineseLanguage() ? L"zh-Hans" : L"en";
}

EXTERN_C LPCWSTR WINAPI K7ModernGetLanguageTag(
    _In_ UINT32 Index)
{
    if (Index == 0)
    {
        return L"";
    }
    if (Index > std::size(kLanguages))
    {
        return nullptr;
    }
    return kLanguages[Index - 1].Tag;
}

EXTERN_C LPCWSTR WINAPI K7ModernGetLanguageName(
    _In_ UINT32 Index)
{
    if (Index == 0)
    {
        return lgx::IsChineseLanguage() ? L"跟随系统" : L"System";
    }
    if (Index > std::size(kLanguages))
    {
        return nullptr;
    }
    return kLanguages[Index - 1].Name;
}

EXTERN_C HRESULT WINAPI K7ModernSetLanguageOverride(
    _In_opt_ LPCWSTR LanguageTag)
{
    std::lock_guard Lock(g_StateMutex);
    g_LanguageOverride = LanguageTag ? LanguageTag : L"";
    return S_OK;
}

// -----------------------------------------------------------------------------
// Lifecycle & Theme
// -----------------------------------------------------------------------------

EXTERN_C BOOL WINAPI K7ModernAvailable()
{
    return g_Initialized.load() ? TRUE : FALSE;
}

EXTERN_C HRESULT WINAPI K7ModernInitialize()
{
    if (!g_Initialized.load())
    {
        lgx::EnsureHostedRuntime();
        g_Initialized.store(true);
    }
    return S_OK;
}

EXTERN_C HRESULT WINAPI K7ModernUninitialize()
{
    g_Initialized.store(false);
    return S_OK;
}

EXTERN_C HRESULT WINAPI K7ModernRefreshTheme(
    _In_opt_ HWND WindowHandle)
{
    UNREFERENCED_PARAMETER(WindowHandle);
    std::vector<ActiveWindowEntry> Snapshot;
    {
        std::lock_guard Lock(g_StateMutex);
        for (const auto& [Hwnd, Entry] : g_ActiveWindows)
        {
            if (Entry.Window && Entry.Host)
            {
                Snapshot.push_back(Entry);
            }
        }
    }
    for (const auto& Entry : Snapshot)
    {
        lgx::ApplyAppearance(*Entry.Host, Entry.Window);
    }
    return S_OK;
}

// -----------------------------------------------------------------------------
// About / Sponsor / Information Dialogs
// -----------------------------------------------------------------------------

EXTERN_C INT WINAPI K7ModernShowSponsorDialog(
    _In_opt_ HWND ParentWindowHandle)
{
    lgx::EnsureHostedRuntime();

    lg::WindowSpec Spec;
    Spec.title = std::wstring(lgx::Loc(L"Sponsor PrismZip", L"赞助 PrismZip"));
    Spec.size = { 480.0f, 300.0f };
    Spec.titleBar = false;
    Spec.resizable = false;
    Spec.owner = ParentWindowHandle;
    Spec.cornerRadius = 20.0f;

    lg::Window Win(Spec);
    bool Open = true;
    auto Chrome = lgx::BuildModalChrome(Win, Spec.title);

    auto& Card = Chrome.Body->Add<lg::Card>();
    Card.Grow(1).Padding(18.0f).Spacing(10.0f);
    Card.Add<lg::Label>(lgx::Loc(L"Support PrismZip & Upstream", L"支持 PrismZip 与上游开源项目"), lg::TextRole::Subtitle);
    Card.Add<lg::Label>(
        lgx::Loc(
            L"PrismZip is an open-source LiquidGlass archiver built on NanaZip 7.0, 7-Zip, and LiquidGlassUI (AGPL-3.0).",
            L"PrismZip 是基于 NanaZip 7.0、7-Zip 与 LiquidGlassUI (AGPL-3.0) 构建的开源液态玻璃压缩管理器。"),
        lg::TextRole::Body)
        .Tone(lg::LabelTone::Secondary)
        .Wrap(true);

    auto& Footer = Chrome.Body->Add<lg::Row>();
    Footer.Spacing(10.0f);
    Footer.Add<lg::Spacer>();
    Footer.Add<lg::Button>(lgx::Loc(L"Upstream NanaZip", L"访问上游 NanaZip"), lg::GlassSize::Small)
        .Icon(lg::Icon::Globe02, false)
        .OnClick([]()
        {
            ::ShellExecuteW(nullptr, L"open", L"https://github.com/M2Team/NanaZip", nullptr, nullptr, SW_SHOWNORMAL);
        });
    Footer.Add<lg::Button>(lgx::Loc(L"Close", L"关闭"), lg::GlassSize::Small)
        .Tint(lg::Color::Hex(0x3291FF, 0.85f))
        .OnClick([&]()
        {
            Open = false;
            Win.Close();
        });

    Win.OnClosing([&]() { Open = false; return true; });
    Win.BindShortcut(L"Esc", [&]() { Open = false; Win.Close(); });

    if (Win.Create())
    {
        RegisterActiveWindow(static_cast<HWND>(Win.NativeHandle()), &Win, Chrome.Host);
    }
    lgx::RunModalWindow(Win, ParentWindowHandle, Open);
    UnregisterActiveWindow(static_cast<HWND>(Win.NativeHandle()));
    return 0;
}

EXTERN_C INT WINAPI K7ModernShowAboutDialog(
    _In_opt_ HWND ParentWindowHandle,
    _In_opt_ LPCWSTR ExtendedMessage)
{
    lgx::EnsureHostedRuntime();

    lg::WindowSpec Spec;
    Spec.title = std::wstring(lgx::Loc(L"About PrismZip", L"关于 PrismZip"));
    Spec.size = { 500.0f, 340.0f };
    Spec.titleBar = false;
    Spec.resizable = false;
    Spec.owner = ParentWindowHandle;
    Spec.cornerRadius = 20.0f;

    lg::Window Win(Spec);
    bool Open = true;
    auto Chrome = lgx::BuildModalChrome(Win, Spec.title);

    auto& Card = Chrome.Body->Add<lg::Card>();
    Card.Grow(1).Padding(20.0f).Spacing(10.0f);

    auto& Header = Card.Add<lg::Row>();
    Header.Spacing(14.0f);
    if (auto AppIcon = lgx::LoadAppIconImage(); !AppIcon.Empty())
    {
        Header.Add<lg::ImageView>(std::move(AppIcon))
            .MinSize({ 48.0f, 48.0f })
            .MaxSize({ 48.0f, 48.0f })
            .Stretch(lg::ImageStretch::Uniform)
            .CornerRadius(0.0f);
    }
    else
    {
        Header.Add<lg::IconView>(lg::Icon::Archive).Tile(lg::Color::Hex(0x3291FF));
    }
    auto& TitleCol = Header.Add<lg::Column>();
    TitleCol.Spacing(2.0f);
    auto& TitleRow = TitleCol.Add<lg::Row>();
    TitleRow.Spacing(8.0f);
    TitleRow.Add<lg::Label>(L"PrismZip", lg::TextRole::Title);
    TitleRow.Add<lg::Label>(L"v1.0.0", lg::TextRole::Caption)
        .Tone(lg::LabelTone::Secondary)
        .Margin(lg::Thickness{ 0.0f, 6.0f, 0.0f, 0.0f });
    TitleCol.Add<lg::Label>(
        lgx::Loc(L"LiquidGlass File Archiver · Native Direct2D / DirectComposition",
                 L"液态玻璃文件压缩管理器 · 原生 Direct2D / DirectComposition"),
        lg::TextRole::Caption)
        .Tone(lg::LabelTone::Secondary);

    Card.Add<lg::Divider>();
    Card.Add<lg::Label>(
        lgx::Loc(
            L"Built on NanaZip 7.0 (M2-Team) and 7-Zip (Igor Pavlov), powered by LiquidGlassUI (AGPL-3.0).",
            L"基于 NanaZip 7.0 (M2-Team) 与 7-Zip (Igor Pavlov) 构建，融合 LiquidGlassUI (AGPL-3.0) 物理折射玻璃引擎。"),
        lg::TextRole::Body)
        .Tone(lg::LabelTone::Secondary)
        .Wrap(true);

    if (ExtendedMessage && *ExtendedMessage)
    {
        Card.Add<lg::Label>(ExtendedMessage, lg::TextRole::Caption)
            .Tone(lg::LabelTone::Tertiary)
            .Wrap(true);
    }

    auto& Footer = Chrome.Body->Add<lg::Row>();
    Footer.Spacing(10.0f);
    Footer.Add<lg::Spacer>();
    Footer.Add<lg::Button>(lgx::Loc(L"OK", L"确定"), lg::GlassSize::Small)
        .Tint(lg::Color::Hex(0x3291FF, 0.85f))
        .OnClick([&]()
        {
            Open = false;
            Win.Close();
        });

    Win.OnClosing([&]() { Open = false; return true; });
    Win.BindShortcut(L"Esc", [&]() { Open = false; Win.Close(); });
    Win.BindShortcut(L"Enter", [&]() { Open = false; Win.Close(); });

    if (Win.Create())
    {
        RegisterActiveWindow(static_cast<HWND>(Win.NativeHandle()), &Win, Chrome.Host);
    }
    lgx::RunModalWindow(Win, ParentWindowHandle, Open);
    UnregisterActiveWindow(static_cast<HWND>(Win.NativeHandle()));
    return 0;
}

EXTERN_C INT WINAPI K7ModernShowInformationDialog(
    _In_opt_ HWND ParentWindowHandle,
    _In_opt_ LPCWSTR Title,
    _In_opt_ LPCWSTR Content)
{
    lgx::EnsureHostedRuntime();

    const std::wstring TitleText = (Title && *Title) ? Title : std::wstring(lgx::Loc(L"Information", L"信息"));
    const std::wstring ContentText = (Content && *Content) ? Content : L"";

    lg::WindowSpec Spec;
    Spec.title = TitleText;
    Spec.size = { 580.0f, 500.0f };
    Spec.titleBar = false;
    Spec.resizable = true;
    Spec.owner = ParentWindowHandle;
    Spec.cornerRadius = 20.0f;

    lg::Window Win(Spec);
    bool Open = true;
    auto Chrome = lgx::BuildModalChrome(Win, TitleText, false, true);

    auto& Card = Chrome.Body->Add<lg::Card>();
    Card.Grow(1).Padding(14.0f);

    auto& Scroll = Card.Add<lg::Scroll>();
    Scroll.Grow(1);
    auto& TextLabel = Scroll.Add<lg::Label>(ContentText, lg::TextRole::Mono);
    TextLabel.Wrap(true).Reveal(false);

    auto& Footer = Chrome.Body->Add<lg::Row>();
    Footer.Spacing(10.0f);
    Footer.Add<lg::Button>(lgx::Loc(L"Copy All", L"复制全部"), lg::GlassSize::Small)
        .Icon(lg::Icon::Copy, false)
        .OnClick([ContentText]()
        {
            lg::clipboard::Text(ContentText);
        });
    Footer.Add<lg::Spacer>();
    Footer.Add<lg::Button>(lgx::Loc(L"Close", L"关闭"), lg::GlassSize::Small)
        .Tint(lg::Color::Hex(0x3291FF, 0.85f))
        .OnClick([&]()
        {
            Open = false;
            Win.Close();
        });

    Win.OnClosing([&]() { Open = false; return true; });
    Win.BindShortcut(L"Esc", [&]() { Open = false; Win.Close(); });

    if (Win.Create())
    {
        RegisterActiveWindow(static_cast<HWND>(Win.NativeHandle()), &Win, Chrome.Host);
    }
    lgx::RunModalWindow(Win, ParentWindowHandle, Open);
    UnregisterActiveWindow(static_cast<HWND>(Win.NativeHandle()));
    return 0;
}

// -----------------------------------------------------------------------------
// Progress Window
// -----------------------------------------------------------------------------

EXTERN_C VOID WINAPI K7ModernUpdateProgressWindowStatus(
    _In_ HWND WindowHandle,
    _In_ PK7_PROGRESS_WINDOW_STATUS Status)
{
    if (!WindowHandle || !Status)
    {
        return;
    }

    ProgressWindowState* State = nullptr;
    {
        std::lock_guard Lock(g_ProgressMutex);
        auto It = g_ProgressWindows.find(WindowHandle);
        if (It != g_ProgressWindows.end())
        {
            State = It->second;
        }
    }
    if (!State || !State->Window)
    {
        return;
    }

    const uint64_t Total = Status->BytesProgressMode ? Status->TotalSize : Status->TotalFiles;
    const uint64_t Done = Status->BytesProgressMode ? Status->ProcessedSize : Status->ProcessedFiles;
    const bool KnownTotal = (Total != static_cast<UINT64>(-1) && Total > 0);
    const float Fraction = KnownTotal
        ? std::clamp(static_cast<float>(static_cast<double>(Done) / static_cast<double>(Total)), 0.0f, 1.0f)
        : 0.0f;

    if (Status->Title && *Status->Title)
    {
        std::wstring Title = Status->Title;
        if (KnownTotal)
        {
            const int Pct = static_cast<int>(std::lround(Fraction * 100.0f));
            Title = std::to_wstring(Pct) + L"% · " + Title;
        }
        State->Frame->Title(Title);
        State->Window->Title(Title);
    }

    State->Bar->Indeterminate(!KnownTotal);
    if (KnownTotal)
    {
        State->Bar->Value(Fraction);
    }
    if (Status->HaveError)
    {
        State->Bar->AccentColor(lg::Color::Hex(0xE5484D));
    }

    const std::wstring StatusStr = (Status->Status && *Status->Status)
        ? Status->Status
        : (State->Paused
            ? std::wstring(lgx::Loc(L"Paused", L"已暂停"))
            : std::wstring(Status->CompressionMode
                ? lgx::Loc(L"Compressing...", L"正在压缩...")
                : lgx::Loc(L"Extracting...", L"正在解压...")));
    State->StatusLabel->Text(StatusStr);
    State->FileLabel->Text((Status->FilePath && *Status->FilePath) ? Status->FilePath : L"");

    const ULONGLONG ElapsedMs = ::GetTickCount64() - State->StartTick;
    const uint64_t ElapsedSec = ElapsedMs / 1000;
    State->ElapsedLabel->Text(
        std::wstring(lgx::Loc(L"Elapsed: ", L"已用时间：")) + lgx::FormatDuration(ElapsedSec));

    uint64_t SpeedBps = 0;
    if (ElapsedMs > 250 && Status->ProcessedSize > 0)
    {
        SpeedBps = static_cast<uint64_t>(
            (static_cast<double>(Status->ProcessedSize) * 1000.0) / static_cast<double>(ElapsedMs));
    }
    State->SpeedLabel->Text(
        std::wstring(lgx::Loc(L"Speed: ", L"速度：")) +
        (SpeedBps > 0 ? lgx::FormatSpeed(SpeedBps) : L"—"));

    if (KnownTotal && Status->BytesProgressMode && SpeedBps > 0 && Total >= Done)
    {
        const uint64_t RemSec = (Total - Done) / SpeedBps;
        State->RemainingLabel->Text(
            std::wstring(lgx::Loc(L"Remaining: ", L"剩余时间：")) + lgx::FormatDuration(RemSec));
    }
    else
    {
        State->RemainingLabel->Text(std::wstring(lgx::Loc(L"Remaining: —", L"剩余时间：—")));
    }

    std::wstring ProcessedText = std::wstring(lgx::Loc(L"Processed: ", L"已处理：")) +
        lgx::FormatBytes(Status->ProcessedSize, true);
    if (Status->TotalSize != static_cast<UINT64>(-1) && Status->TotalSize > 0)
    {
        ProcessedText += L" / " + lgx::FormatBytes(Status->TotalSize, true);
    }
    if (Status->TotalFiles != static_cast<UINT64>(-1) && Status->TotalFiles > 0)
    {
        ProcessedText += L"  (" + std::to_wstring(Status->ProcessedFiles) + L" / " +
                         std::to_wstring(Status->TotalFiles) + L")";
    }
    State->ProcessedLabel->Text(ProcessedText);

    if (State->ShowCompressionInfo && State->RatioLabel)
    {
        if (Status->InputSize != static_cast<UINT64>(-1) && Status->InputSize > 0 &&
            Status->OutputSize != static_cast<UINT64>(-1))
        {
            const double Ratio = (static_cast<double>(Status->OutputSize) * 100.0) /
                                 static_cast<double>(Status->InputSize);
            wchar_t Buf[64]{};
            std::swprintf(Buf, std::size(Buf), L"%.1f%%", Ratio);
            State->RatioLabel->Text(
                std::wstring(lgx::Loc(L"Compression ratio: ", L"压缩率：")) + Buf +
                L" (" + lgx::FormatBytes(Status->OutputSize, true) + L")");
        }
        else
        {
            State->RatioLabel->Text(std::wstring(lgx::Loc(L"Compression ratio: —", L"压缩率：—")));
        }
    }

    State->Window->Invalidate();
}

EXTERN_C VOID WINAPI K7ModernSetProgressWindowPausedMode(
    _In_ HWND WindowHandle,
    _In_ BOOL Paused)
{
    ProgressWindowState* State = nullptr;
    {
        std::lock_guard Lock(g_ProgressMutex);
        auto It = g_ProgressWindows.find(WindowHandle);
        if (It != g_ProgressWindows.end())
        {
            State = It->second;
        }
    }
    if (!State)
    {
        return;
    }
    State->Paused = (Paused != FALSE);
    if (State->PauseButton)
    {
        State->PauseButton->Text(State->Paused
            ? lgx::Loc(L"Resume", L"继续")
            : lgx::Loc(L"Pause", L"暂停"));
        State->PauseButton->Icon(State->Paused ? lg::Icon::Play : lg::Icon::Pause, false);
    }
    if (State->Window)
    {
        State->Window->Invalidate();
    }
}

EXTERN_C INT WINAPI K7ModernShowProgressWindow(
    _In_opt_ HWND ParentWindowHandle,
    _In_opt_ LPCWSTR Title,
    _In_ BOOL ShowCompressionInformation,
    _In_ SUBCLASSPROC WindowSubclassHandler,
    _In_ LPVOID WindowSubclassContext)
{
    lgx::EnsureHostedRuntime();

    const std::wstring TitleText = (Title && *Title) ? Title : std::wstring(lgx::Loc(L"Progress", L"进度"));

    lg::WindowSpec Spec;
    Spec.title = TitleText;
    Spec.size = { 620.0f, ShowCompressionInformation ? 350.0f : 320.0f };
    Spec.titleBar = false;
    Spec.resizable = true;
    Spec.owner = ParentWindowHandle;
    Spec.cornerRadius = 20.0f;

    lg::Window Win(Spec);
    bool Open = true;
    auto Chrome = lgx::BuildModalChrome(Win, TitleText, true, false);

    ProgressWindowState State;
    State.Window = &Win;
    State.Host = Chrome.Host;
    State.Frame = Chrome.Frame;
    State.ShowCompressionInfo = (ShowCompressionInformation != FALSE);
    State.StartTick = ::GetTickCount64();
    State.CallerProc = WindowSubclassHandler;
    State.CallerCtx = WindowSubclassContext;

    auto& Card = Chrome.Body->Add<lg::Card>();
    Card.Grow(1).Padding(18.0f).Spacing(10.0f);

    State.StatusLabel = &Card.Add<lg::Label>(lgx::Loc(L"Preparing...", L"正在准备..."), lg::TextRole::Subtitle);
    State.FileLabel = &Card.Add<lg::Label>(L"", lg::TextRole::Caption);
    State.FileLabel->Tone(lg::LabelTone::Secondary);

    State.Bar = &Card.Add<lg::Progress>(0.0f);
    State.Bar->Grow(1).ShowValue(true).CompleteWave(true);

    Card.Add<lg::Divider>();

    auto& StatsRow1 = Card.Add<lg::Row>();
    StatsRow1.Spacing(16.0f);
    State.ElapsedLabel = &StatsRow1.Add<lg::Label>(lgx::Loc(L"Elapsed: 00:00:00", L"已用时间：00:00:00"), lg::TextRole::Caption);
    State.ElapsedLabel->Tone(lg::LabelTone::Secondary).Grow(1);
    State.RemainingLabel = &StatsRow1.Add<lg::Label>(lgx::Loc(L"Remaining: —", L"剩余时间：—"), lg::TextRole::Caption);
    State.RemainingLabel->Tone(lg::LabelTone::Secondary).Grow(1);

    auto& StatsRow2 = Card.Add<lg::Row>();
    StatsRow2.Spacing(16.0f);
    State.ProcessedLabel = &StatsRow2.Add<lg::Label>(lgx::Loc(L"Processed: 0 B", L"已处理：0 B"), lg::TextRole::Caption);
    State.ProcessedLabel->Tone(lg::LabelTone::Secondary).Grow(1);
    State.SpeedLabel = &StatsRow2.Add<lg::Label>(lgx::Loc(L"Speed: —", L"速度：—"), lg::TextRole::Caption);
    State.SpeedLabel->Tone(lg::LabelTone::Secondary).Grow(1);

    if (State.ShowCompressionInfo)
    {
        State.RatioLabel = &Card.Add<lg::Label>(lgx::Loc(L"Compression ratio: —", L"压缩率：—"), lg::TextRole::Caption);
        State.RatioLabel->Tone(lg::LabelTone::Tertiary);
    }

    auto& Footer = Chrome.Body->Add<lg::Row>();
    Footer.Spacing(10.0f);
    Footer.Add<lg::Spacer>();

    State.PauseButton = &Footer.Add<lg::Button>(lgx::Loc(L"Pause", L"暂停"), lg::GlassSize::Small);
    State.PauseButton->Icon(lg::Icon::Pause, false).OnClick([&]()
    {
        if (HWND Hwnd = static_cast<HWND>(Win.NativeHandle()))
        {
            ::SendMessageW(Hwnd, WM_COMMAND, MAKEWPARAM(K7_PROGRESS_WINDOW_COMMAND_PAUSE, BN_CLICKED), 0);
        }
    });

    State.CancelButton = &Footer.Add<lg::Button>(lgx::Loc(L"Cancel", L"取消"), lg::GlassSize::Small);
    State.CancelButton->Icon(lg::Icon::Cancel01, false).OnClick([&]()
    {
        if (HWND Hwnd = static_cast<HWND>(Win.NativeHandle()))
        {
            ::SendMessageW(Hwnd, WM_COMMAND, MAKEWPARAM(IDCANCEL, BN_CLICKED), 0);
        }
    });

    if (!Win.Create())
    {
        return -1;
    }

    HWND Hwnd = static_cast<HWND>(Win.NativeHandle());
    {
        std::lock_guard Lock(g_ProgressMutex);
        g_ProgressWindows[Hwnd] = &State;
    }
    RegisterActiveWindow(Hwnd, &Win, Chrome.Host);

    if (WindowSubclassHandler)
    {
        ::SetWindowSubclass(Hwnd, ProgressProxySubclass, 1, reinterpret_cast<DWORD_PTR>(&State));
    }

    Win.OnClosing([&]()
    {
        Open = false;
        return true;
    });

    lgx::CenterWindow(Hwnd, ParentWindowHandle);
    Win.Show(true);

    // Kick the caller subclass once so CProgressDialog sets _dialogCreatedEvent and timer.
    ::SendMessageW(Hwnd, WM_NULL, 0, 0);

    MSG Msg{};
    bool GotQuit = false;
    WPARAM QuitCode = 0;
    while (Open && ::IsWindow(Hwnd))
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

    if (WindowSubclassHandler && ::IsWindow(Hwnd))
    {
        ::RemoveWindowSubclass(Hwnd, ProgressProxySubclass, 1);
    }
    UnregisterActiveWindow(Hwnd);
    {
        std::lock_guard Lock(g_ProgressMutex);
        g_ProgressWindows.erase(Hwnd);
    }
    if (GotQuit)
    {
        ::PostQuitMessage(static_cast<int>(QuitCode));
    }
    return 0;
}

// -----------------------------------------------------------------------------
// Copy / Extract Location Dialog
// -----------------------------------------------------------------------------

EXTERN_C INT WINAPI K7ModernShowCopyLocationDialog(
    _In_opt_ HWND ParentWindowHandle,
    _In_opt_ LPCWSTR Title,
    _In_opt_ LPCWSTR Subtitle,
    _In_opt_ LPCWSTR AdditionalInformation,
    _In_opt_ LPCWSTR InitialPath,
    _In_ BOOL ShowExtractAll,
    _In_ SUBCLASSPROC WindowSubclassHandler,
    _In_ LPVOID WindowSubclassContext)
{
    lgx::EnsureHostedRuntime();

    const std::wstring TitleText = (Title && *Title) ? Title : std::wstring(lgx::Loc(L"Copy To", L"复制到"));
    std::wstring CurrentPath = (InitialPath && *InitialPath) ? InitialPath : L"";

    lg::WindowSpec Spec;
    Spec.title = TitleText;
    Spec.size = { 580.0f, 320.0f };
    Spec.titleBar = false;
    Spec.resizable = false;
    Spec.owner = ParentWindowHandle;
    Spec.cornerRadius = 20.0f;

    lg::Window Win(Spec);
    bool Open = true;
    int Result = IDCANCEL;
    auto Chrome = lgx::BuildModalChrome(Win, TitleText);

    auto& Card = Chrome.Body->Add<lg::Card>();
    Card.Grow(1).Padding(18.0f).Spacing(10.0f);

    if (Subtitle && *Subtitle)
    {
        Card.Add<lg::Label>(Subtitle, lg::TextRole::BodyStrong).Wrap(true);
    }

    auto& PathRow = Card.Add<lg::Row>();
    PathRow.Spacing(8.0f);
    auto& PathInput = PathRow.Add<lg::Input>(lgx::Loc(L"Destination folder", L"目标路径"), lg::InputSize::Medium);
    PathInput.Text(CurrentPath).Grow(1);

    auto& FreeLabel = Card.Add<lg::Label>(QueryFreeSpaceText(CurrentPath), lg::TextRole::Caption);
    FreeLabel.Tone(lg::LabelTone::Secondary);

    PathInput.OnTextChanged([&](std::wstring_view Text)
    {
        CurrentPath.assign(Text);
        FreeLabel.Text(QueryFreeSpaceText(CurrentPath));
    });

    PathRow.Add<lg::Button>(lgx::Loc(L"Browse", L"浏览"), lg::GlassSize::Medium)
        .Icon(lg::Icon::Folder01, false)
        .OnClick([&]()
        {
            auto Picked = lg::file_dialog::PickFolder(Win.NativeHandle(), CurrentPath, TitleText);
            if (Picked && !Picked->empty())
            {
                CurrentPath = *Picked;
                PathInput.Text(CurrentPath);
                FreeLabel.Text(QueryFreeSpaceText(CurrentPath));
            }
        });

    if (AdditionalInformation && *AdditionalInformation)
    {
        Card.Add<lg::Label>(AdditionalInformation, lg::TextRole::Caption)
            .Tone(lg::LabelTone::Tertiary)
            .Wrap(true);
    }

    auto Finish = [&](int CommandId)
    {
        CurrentPath = PathInput.Text();
        HWND Hwnd = static_cast<HWND>(Win.NativeHandle());
        {
            std::lock_guard Lock(g_CopyPathMutex);
            g_CopyLocationPaths[Hwnd] = CurrentPath;
        }
        Result = CommandId;
        if (WindowSubclassHandler && Hwnd)
        {
            ::SendMessageW(Hwnd, WM_COMMAND, MAKEWPARAM(CommandId, BN_CLICKED), 0);
        }
        Open = false;
        Win.Close();
    };

    PathInput.OnSubmit([&]() { Finish(K7_COPY_LOCATION_DIALOG_RESULT_OK); });

    auto& Footer = Chrome.Body->Add<lg::Row>();
    Footer.Spacing(10.0f);
    if (ShowExtractAll)
    {
        Footer.Add<lg::Button>(lgx::Loc(L"Extract All", L"全部解压"), lg::GlassSize::Small)
            .Icon(lg::Icon::SquareArrowDown02, false)
            .OnClick([&]() { Finish(K7_COPY_LOCATION_DIALOG_RESULT_EXTRACT_ALL); });
    }
    Footer.Add<lg::Spacer>();
    Footer.Add<lg::Button>(lgx::Loc(L"Cancel", L"取消"), lg::GlassSize::Small)
        .OnClick([&]()
        {
            Result = IDCANCEL;
            Open = false;
            Win.Close();
        });
    Footer.Add<lg::Button>(lgx::Loc(L"OK", L"确定"), lg::GlassSize::Small)
        .Tint(lg::Color::Hex(0x3291FF, 0.85f))
        .OnClick([&]() { Finish(K7_COPY_LOCATION_DIALOG_RESULT_OK); });

    Win.OnClosing([&]() { Open = false; return true; });
    Win.BindShortcut(L"Esc", [&]() { Result = IDCANCEL; Open = false; Win.Close(); });

    CopyLocationProxyCtx Proxy{ WindowSubclassHandler, WindowSubclassContext };
    if (Win.Create())
    {
        HWND Hwnd = static_cast<HWND>(Win.NativeHandle());
        {
            std::lock_guard Lock(g_CopyPathMutex);
            g_CopyLocationPaths[Hwnd] = CurrentPath;
        }
        RegisterActiveWindow(Hwnd, &Win, Chrome.Host);
        if (WindowSubclassHandler)
        {
            ::SetWindowSubclass(Hwnd, CopyLocationProxySubclass, 1, reinterpret_cast<DWORD_PTR>(&Proxy));
        }
    }

    lgx::RunModalWindow(Win, ParentWindowHandle, Open);

    HWND Hwnd = static_cast<HWND>(Win.NativeHandle());
    if (WindowSubclassHandler && Hwnd && ::IsWindow(Hwnd))
    {
        ::RemoveWindowSubclass(Hwnd, CopyLocationProxySubclass, 1);
    }
    UnregisterActiveWindow(Hwnd);
    {
        std::lock_guard Lock(g_CopyPathMutex);
        g_CopyLocationPaths.erase(Hwnd);
    }
    return Result;
}

EXTERN_C LPCWSTR WINAPI K7ModernGetCopyLocationDialogPath(
    _In_ HWND WindowHandle)
{
    std::lock_guard Lock(g_CopyPathMutex);
    auto It = g_CopyLocationPaths.find(WindowHandle);
    return (It != g_CopyLocationPaths.end()) ? It->second.c_str() : L"";
}

// -----------------------------------------------------------------------------
// NEW LiquidGlass Standalone Dialogs (Shared by FileManager & NanaZipG)
// -----------------------------------------------------------------------------

EXTERN_C INT WINAPI K7ModernShowPasswordDialog(
    _In_opt_ HWND ParentWindowHandle,
    _Inout_ PK7_PASSWORD_DIALOG_PARAMS Params)
{
    if (!Params || !Params->PasswordBuffer || Params->PasswordCapacity == 0)
    {
        return IDCANCEL;
    }

    lgx::EnsureHostedRuntime();

    const std::wstring TitleText = (Params->Title && *Params->Title)
        ? Params->Title
        : std::wstring(lgx::Loc(L"Enter Password", L"输入密码"));

    lg::WindowSpec Spec;
    Spec.title = TitleText;
    Spec.size = { 460.0f, (Params->SuggestionCount > 0 ? 330.0f : 270.0f) };
    Spec.titleBar = false;
    Spec.resizable = false;
    Spec.owner = ParentWindowHandle;
    Spec.cornerRadius = 20.0f;

    lg::Window Win(Spec);
    bool Open = true;
    int Result = IDCANCEL;
    auto Chrome = lgx::BuildModalChrome(Win, TitleText);

    auto& Card = Chrome.Body->Add<lg::Card>();
    Card.Grow(1).Padding(18.0f).Spacing(10.0f);

    if (Params->ArchiveName && *Params->ArchiveName)
    {
        auto& Head = Card.Add<lg::Row>();
        Head.Spacing(8.0f);
        Head.Add<lg::IconView>(lg::Icon::LockPassword).Bead();
        Head.Add<lg::Label>(Params->ArchiveName, lg::TextRole::BodyStrong).Grow(1);
    }

    if (Params->Prompt && *Params->Prompt)
    {
        Card.Add<lg::Label>(Params->Prompt, lg::TextRole::Caption)
            .Tone(lg::LabelTone::Secondary)
            .Wrap(true);
    }

    auto& PwdInput = Card.Add<lg::Input>(lgx::Loc(L"Password", L"请输入密码"), lg::InputSize::Medium);
    PwdInput.Password(true).Grow(1);
    if (Params->PasswordBuffer[0] != L'\0')
    {
        PwdInput.Text(Params->PasswordBuffer);
    }
    if (Params->ShowPassword)
    {
        PwdInput.Reveal(true);
    }

    if (Params->Suggestions && Params->SuggestionCount > 0)
    {
        auto& VaultSel = Card.Add<lg::Select>(lgx::Loc(L"Stored passwords (Vault)", L"密码保险库"));
        VaultSel.SizeClass(lg::GlassSize::Small).Grow(1);
        VaultSel.Placeholder(lgx::Loc(L"Choose from Vault...", L"从保险库选择..."));
        for (UINT32 i = 0; i < Params->SuggestionCount; ++i)
        {
            const wchar_t* Id = Params->Suggestions[i].Id ? Params->Suggestions[i].Id : L"";
            const wchar_t* Label = Params->Suggestions[i].Label ? Params->Suggestions[i].Label : Id;
            VaultSel.Option(Id, Label);
        }
        VaultSel.OnValueChange([&](const std::wstring& EntryId)
        {
            if (Params->RevealCallback && !EntryId.empty())
            {
                std::vector<wchar_t> Tmp(Params->PasswordCapacity, L'\0');
                if (Params->RevealCallback(
                        EntryId.c_str(),
                        static_cast<HWND>(Win.NativeHandle()),
                        Tmp.data(),
                        Params->PasswordCapacity,
                        Params->RevealContext))
                {
                    PwdInput.Text(Tmp.data());
                }
            }
        });
    }

    lg::Checkbox* SaveBox = nullptr;
    if (Params->ShowSaveToVault)
    {
        SaveBox = &Card.Add<lg::Checkbox>(
            lgx::Loc(L"Save password to Vault", L"保存密码到密码保险库"),
            Params->SaveToVault != FALSE);
    }

    auto Confirm = [&]()
    {
        CopyToBuffer(PwdInput.Text(), Params->PasswordBuffer, Params->PasswordCapacity);
        Params->ShowPassword = PwdInput.Revealed() ? TRUE : FALSE;
        if (SaveBox)
        {
            Params->SaveToVault = SaveBox->Checked() ? TRUE : FALSE;
        }
        Result = IDOK;
        Open = false;
        Win.Close();
    };

    PwdInput.OnSubmit([&]() { Confirm(); });

    auto& Footer = Chrome.Body->Add<lg::Row>();
    Footer.Spacing(10.0f);
    Footer.Add<lg::Spacer>();
    Footer.Add<lg::Button>(lgx::Loc(L"Cancel", L"取消"), lg::GlassSize::Small)
        .OnClick([&]() { Result = IDCANCEL; Open = false; Win.Close(); });
    Footer.Add<lg::Button>(lgx::Loc(L"OK", L"确定"), lg::GlassSize::Small)
        .Tint(lg::Color::Hex(0x3291FF, 0.85f))
        .OnClick(Confirm);

    Win.OnClosing([&]() { Open = false; return true; });
    Win.BindShortcut(L"Esc", [&]() { Result = IDCANCEL; Open = false; Win.Close(); });
    Win.OnShown([&]() { PwdInput.Focus(); });

    if (Win.Create())
    {
        RegisterActiveWindow(static_cast<HWND>(Win.NativeHandle()), &Win, Chrome.Host);
    }
    lgx::RunModalWindow(Win, ParentWindowHandle, Open);
    UnregisterActiveWindow(static_cast<HWND>(Win.NativeHandle()));
    return Result;
}

EXTERN_C INT WINAPI K7ModernShowOverwriteDialog(
    _In_opt_ HWND ParentWindowHandle,
    _In_ const K7_OVERWRITE_DIALOG_PARAMS* Params)
{
    if (!Params)
    {
        return IDCANCEL;
    }

    lgx::EnsureHostedRuntime();

    const std::wstring TitleText = (Params->Title && *Params->Title)
        ? Params->Title
        : std::wstring(lgx::Loc(L"Confirm File Replace", L"确认替换文件"));

    lg::WindowSpec Spec;
    Spec.title = TitleText;
    Spec.size = { 560.0f, 360.0f };
    Spec.titleBar = false;
    Spec.resizable = false;
    Spec.owner = ParentWindowHandle;
    Spec.cornerRadius = 20.0f;

    lg::Window Win(Spec);
    bool Open = true;
    int Result = K7_OVERWRITE_RESULT_CANCEL;
    auto Chrome = lgx::BuildModalChrome(Win, TitleText);

    auto& Card = Chrome.Body->Add<lg::Card>();
    Card.Grow(1).Padding(18.0f).Spacing(10.0f);

    Card.Add<lg::Label>(
        lgx::Loc(L"Destination already contains a file with the same name:", L"目标文件夹已包含同名文件："),
        lg::TextRole::BodyStrong);

    if (Params->FilePath && *Params->FilePath)
    {
        Card.Add<lg::Label>(Params->FilePath, lg::TextRole::Mono)
            .Tone(lg::LabelTone::Accent)
            .Wrap(true);
    }

    Card.Add<lg::Divider>();

    auto& Compare = Card.Add<lg::Row>();
    Compare.Spacing(14.0f);

    auto& ExistingCol = Compare.Add<lg::Column>();
    ExistingCol.Grow(1).Spacing(4.0f);
    ExistingCol.Add<lg::Label>(lgx::Loc(L"Existing file", L"现有文件"), lg::TextRole::CaptionStrong);
    ExistingCol.Add<lg::Label>(
        (Params->ExistingInfo && *Params->ExistingInfo) ? Params->ExistingInfo : L"—",
        lg::TextRole::Caption)
        .Tone(lg::LabelTone::Secondary)
        .Wrap(true);

    auto& NewCol = Compare.Add<lg::Column>();
    NewCol.Grow(1).Spacing(4.0f);
    NewCol.Add<lg::Label>(lgx::Loc(L"New file", L"新文件"), lg::TextRole::CaptionStrong);
    NewCol.Add<lg::Label>(
        (Params->NewInfo && *Params->NewInfo) ? Params->NewInfo : L"—",
        lg::TextRole::Caption)
        .Tone(lg::LabelTone::Secondary)
        .Wrap(true);

    auto Pick = [&](int Code)
    {
        Result = Code;
        Open = false;
        Win.Close();
    };

    auto& Row1 = Chrome.Body->Add<lg::Row>();
    Row1.Spacing(8.0f);
    Row1.Add<lg::Button>(lgx::Loc(L"Yes", L"是"), lg::GlassSize::Small)
        .Tint(lg::Color::Hex(0x3291FF, 0.85f))
        .OnClick([&]() { Pick(K7_OVERWRITE_RESULT_YES); });
    Row1.Add<lg::Button>(lgx::Loc(L"Yes to All", L"全部替换"), lg::GlassSize::Small)
        .OnClick([&]() { Pick(K7_OVERWRITE_RESULT_YES_TO_ALL); });
    Row1.Add<lg::Button>(lgx::Loc(L"No", L"跳过"), lg::GlassSize::Small)
        .OnClick([&]() { Pick(K7_OVERWRITE_RESULT_NO); });
    Row1.Add<lg::Button>(lgx::Loc(L"No to All", L"全部跳过"), lg::GlassSize::Small)
        .OnClick([&]() { Pick(K7_OVERWRITE_RESULT_NO_TO_ALL); });
    Row1.Add<lg::Button>(lgx::Loc(L"Auto Rename", L"自动重命名"), lg::GlassSize::Small)
        .OnClick([&]() { Pick(K7_OVERWRITE_RESULT_AUTO_RENAME); });
    Row1.Add<lg::Spacer>();
    Row1.Add<lg::Button>(lgx::Loc(L"Cancel", L"取消"), lg::GlassSize::Small)
        .OnClick([&]() { Pick(K7_OVERWRITE_RESULT_CANCEL); });

    Win.OnClosing([&]() { Open = false; return true; });
    Win.BindShortcut(L"Esc", [&]() { Pick(K7_OVERWRITE_RESULT_CANCEL); });

    if (Win.Create())
    {
        RegisterActiveWindow(static_cast<HWND>(Win.NativeHandle()), &Win, Chrome.Host);
    }
    lgx::RunModalWindow(Win, ParentWindowHandle, Open);
    UnregisterActiveWindow(static_cast<HWND>(Win.NativeHandle()));
    return Result;
}

EXTERN_C INT WINAPI K7ModernShowExtractDialog(
    _In_opt_ HWND ParentWindowHandle,
    _Inout_ PK7_EXTRACT_DIALOG_PARAMS Params)
{
    if (!Params || !Params->DestinationBuffer || Params->DestinationCapacity == 0)
    {
        return IDCANCEL;
    }

    lgx::EnsureHostedRuntime();

    const std::wstring TitleText = (Params->Title && *Params->Title)
        ? Params->Title
        : std::wstring(lgx::Loc(L"Extract", L"解压文件"));

    lg::WindowSpec Spec;
    Spec.title = TitleText;
    Spec.size = { 620.0f, 540.0f };
    Spec.titleBar = false;
    Spec.resizable = true;
    Spec.owner = ParentWindowHandle;
    Spec.cornerRadius = 20.0f;

    lg::Window Win(Spec);
    bool Open = true;
    int Result = IDCANCEL;
    auto Chrome = lgx::BuildModalChrome(Win, TitleText);
    Chrome.Body->Padding(0.0f).Spacing(0.0f);

    auto& Scroll = Chrome.Body->Add<lg::Scroll>();
    Scroll.Grow(1);
    auto& Content = Scroll.Add<lg::Column>();
    Content.Padding(24.0f, 14.0f, 24.0f, 36.0f).Spacing(14.0f);

    // Destination Card
    auto& DestCard = Content.Add<lg::Card>();
    DestCard.Padding(16.0f).Spacing(8.0f);
    DestCard.Add<lg::Label>(lgx::Loc(L"Extract to", L"解压到"), lg::TextRole::BodyStrong);

    std::wstring DestPath = Params->DestinationBuffer;
    auto& DestRow = DestCard.Add<lg::Row>();
    DestRow.Spacing(8.0f);
    auto& DestInput = DestRow.Add<lg::Input>(lgx::Loc(L"Destination folder", L"目标文件夹"), lg::InputSize::Medium);
    DestInput.Text(DestPath).Grow(1);

    auto& FreeSpaceLabel = DestCard.Add<lg::Label>(QueryFreeSpaceText(DestPath), lg::TextRole::Caption);
    FreeSpaceLabel.Tone(lg::LabelTone::Secondary);

    DestInput.OnTextChanged([&](std::wstring_view Text)
    {
        DestPath.assign(Text);
        FreeSpaceLabel.Text(QueryFreeSpaceText(DestPath));
    });

    DestRow.Add<lg::Button>(lgx::Loc(L"Browse", L"浏览"), lg::GlassSize::Medium)
        .Icon(lg::Icon::Folder01, false)
        .OnClick([&]()
        {
            auto Picked = lg::file_dialog::PickFolder(Win.NativeHandle(), DestPath, TitleText);
            if (Picked && !Picked->empty())
            {
                DestPath = *Picked;
                DestInput.Text(DestPath);
                FreeSpaceLabel.Text(QueryFreeSpaceText(DestPath));
            }
        });

    auto& DestQuickRow = DestCard.Add<lg::Row>();
    DestQuickRow.Spacing(8.0f);
    if (Params->ArchiveName && *Params->ArchiveName)
    {
        DestQuickRow.Add<lg::Button>(lgx::Loc(L"+ Folder Name", L"+ 压缩包同名文件夹"), lg::GlassSize::Small)
            .Icon(lg::Icon::AddCircle, false)
            .OnClick([&]()
            {
                std::wstring Base = StripArchiveExtension(Params->ArchiveName);
                if (!Base.empty())
                {
                    if (!DestPath.empty() && DestPath.back() != L'\\' && DestPath.back() != L'/')
                    {
                        DestPath.push_back(L'\\');
                    }
                    DestPath += Base;
                    DestInput.Text(DestPath);
                    FreeSpaceLabel.Text(QueryFreeSpaceText(DestPath));
                }
            });
    }
    DestQuickRow.Add<lg::Button>(lgx::Loc(L"Open", L"打开目录"), lg::GlassSize::Small)
        .Icon(lg::Icon::FolderInput, false)
        .OnClick([&]()
        {
            if (!DestPath.empty())
            {
                ::ShellExecuteW(nullptr, L"open", DestPath.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
            }
        });

    // Modes Card
    auto& ModeCard = Content.Add<lg::Card>();
    ModeCard.Padding(16.0f).Spacing(10.0f);
    auto& ModeRow = ModeCard.Add<lg::Row>();
    ModeRow.Spacing(12.0f);

    auto& PathModeSel = ModeRow.Add<lg::Select>(lgx::Loc(L"Path mode", L"路径模式"));
    PathModeSel.SizeClass(lg::GlassSize::Small)
        .Option(L"0", lgx::Loc(L"Full pathnames", L"完整路径名"))
        .Option(L"1", lgx::Loc(L"No pathnames", L"无路径名"))
        .Option(L"2", lgx::Loc(L"Absolute pathnames", L"绝对路径名"))
        .Value(std::to_wstring(Params->PathMode))
        .Grow(1);

    auto& OverwriteSel = ModeRow.Add<lg::Select>(lgx::Loc(L"Overwrite mode", L"覆盖模式"));
    OverwriteSel.SizeClass(lg::GlassSize::Small)
        .Option(L"0", lgx::Loc(L"Ask before overwrite", L"覆盖前询问"))
        .Option(L"1", lgx::Loc(L"Overwrite without prompt", L"直接覆盖"))
        .Option(L"2", lgx::Loc(L"Skip existing files", L"跳过现有文件"))
        .Option(L"3", lgx::Loc(L"Auto rename extracted", L"自动重命名新文件"))
        .Option(L"4", lgx::Loc(L"Auto rename existing", L"自动重命名旧文件"))
        .Value(std::to_wstring(Params->OverwriteMode))
        .Grow(1);

    // Password Card
    lg::Input* PwdInput = nullptr;
    if (Params->PasswordBuffer && Params->PasswordCapacity > 0)
    {
        auto& PwdCard = Content.Add<lg::Card>();
        PwdCard.Padding(16.0f).Spacing(8.0f);
        PwdCard.Add<lg::Label>(lgx::Loc(L"Password (optional)", L"密码（可选）"), lg::TextRole::BodyStrong);
        PwdInput = &PwdCard.Add<lg::Input>(lgx::Loc(L"Enter password if encrypted", L"如压缩包已加密请输入密码"), lg::InputSize::Small);
        PwdInput->Password(true).Grow(1);
        if (Params->PasswordBuffer[0] != L'\0')
        {
            PwdInput->Text(Params->PasswordBuffer);
        }
        if (Params->ShowPassword)
        {
            PwdInput->Reveal(true);
        }

        if (Params->Suggestions && Params->SuggestionCount > 0)
        {
            auto& VaultSel = PwdCard.Add<lg::Select>(lgx::Loc(L"Vault", L"从密码保险库选择"));
            VaultSel.SizeClass(lg::GlassSize::Small).Grow(1);
            for (UINT32 i = 0; i < Params->SuggestionCount; ++i)
            {
                VaultSel.Option(
                    Params->Suggestions[i].Id ? Params->Suggestions[i].Id : L"",
                    Params->Suggestions[i].Label ? Params->Suggestions[i].Label : L"");
            }
            VaultSel.OnValueChange([&](const std::wstring& Id)
            {
                if (Params->RevealCallback && PwdInput && !Id.empty())
                {
                    std::vector<wchar_t> Tmp(Params->PasswordCapacity, L'\0');
                    if (Params->RevealCallback(
                            Id.c_str(),
                            static_cast<HWND>(Win.NativeHandle()),
                            Tmp.data(),
                            Params->PasswordCapacity,
                            Params->RevealContext))
                    {
                        PwdInput->Text(Tmp.data());
                    }
                }
            });
        }
    }

    // Options Card
    auto& OptCard = Content.Add<lg::Card>();
    OptCard.Padding(16.0f).Spacing(8.0f);
    OptCard.Add<lg::Label>(lgx::Loc(L"Options & After Extraction", L"选项与解压完成后操作"), lg::TextRole::BodyStrong);

    auto& ElimDupBox = OptCard.Add<lg::Checkbox>(
        lgx::Loc(L"Eliminate duplication of root folder", L"消除重复的根目录"),
        Params->ElimDup != FALSE);
    auto& OpenFolderBox = OptCard.Add<lg::Checkbox>(
        lgx::Loc(L"Open output folder", L"打开输出文件夹"),
        Params->OpenFolder != FALSE);
    auto& DeleteSourceBox = OptCard.Add<lg::Checkbox>(
        lgx::Loc(L"Move source archive to Recycle Bin", L"将源压缩包移至回收站"),
        Params->DeleteSource != FALSE);
    lg::Checkbox* CloseFmBox = nullptr;
    if (Params->AllowCloseFileManager)
    {
        CloseFmBox = &OptCard.Add<lg::Checkbox>(
            lgx::Loc(L"Close File Manager after extraction", L"解压完成后关闭文件管理器"),
            Params->CloseFileManager != FALSE);
    }

    auto Confirm = [&]()
    {
        CopyToBuffer(DestInput.Text(), Params->DestinationBuffer, Params->DestinationCapacity);
        if (PwdInput && Params->PasswordBuffer)
        {
            CopyToBuffer(PwdInput->Text(), Params->PasswordBuffer, Params->PasswordCapacity);
            Params->ShowPassword = PwdInput->Revealed() ? TRUE : FALSE;
        }
        Params->PathMode = static_cast<UINT32>(std::wcstoul(PathModeSel.Value().c_str(), nullptr, 10));
        Params->OverwriteMode = static_cast<UINT32>(std::wcstoul(OverwriteSel.Value().c_str(), nullptr, 10));
        Params->ElimDup = ElimDupBox.Checked() ? TRUE : FALSE;
        Params->OpenFolder = OpenFolderBox.Checked() ? TRUE : FALSE;
        Params->DeleteSource = DeleteSourceBox.Checked() ? TRUE : FALSE;
        if (CloseFmBox)
        {
            Params->CloseFileManager = CloseFmBox->Checked() ? TRUE : FALSE;
        }
        Result = IDOK;
        Open = false;
        Win.Close();
    };

    auto& Footer = Chrome.Body->Add<lg::Row>();
    Footer.Padding(24.0f, 10.0f, 24.0f, 18.0f).Spacing(10.0f);
    Footer.Add<lg::Spacer>();
    Footer.Add<lg::Button>(lgx::Loc(L"Cancel", L"取消"), lg::GlassSize::Small)
        .OnClick([&]() { Result = IDCANCEL; Open = false; Win.Close(); });
    Footer.Add<lg::Button>(lgx::Loc(L"Extract", L"开始解压"), lg::GlassSize::Small)
        .Icon(lg::Icon::SquareArrowDown02, false)
        .Tint(lg::Color::Hex(0x3291FF, 0.85f))
        .OnClick(Confirm);

    Win.OnClosing([&]() { Open = false; return true; });
    Win.BindShortcut(L"Esc", [&]() { Result = IDCANCEL; Open = false; Win.Close(); });

    if (Win.Create())
    {
        RegisterActiveWindow(static_cast<HWND>(Win.NativeHandle()), &Win, Chrome.Host);
    }
    lgx::RunModalWindow(Win, ParentWindowHandle, Open);
    UnregisterActiveWindow(static_cast<HWND>(Win.NativeHandle()));
    return Result;
}

EXTERN_C INT WINAPI K7ModernShowCompressDialog(
    _In_opt_ HWND ParentWindowHandle,
    _Inout_ PK7_COMPRESS_DIALOG_PARAMS Params)
{
    if (!Params || !Params->ArchivePathBuffer || Params->ArchivePathCapacity == 0)
    {
        return IDCANCEL;
    }

    lgx::EnsureHostedRuntime();

    const std::wstring TitleText = (Params->Title && *Params->Title)
        ? Params->Title
        : std::wstring(lgx::Loc(L"Add to Archive", L"添加到压缩包"));

    lg::WindowSpec Spec;
    Spec.title = TitleText;
    Spec.size = { 660.0f, 620.0f };
    Spec.titleBar = false;
    Spec.resizable = true;
    Spec.owner = ParentWindowHandle;
    Spec.cornerRadius = 20.0f;

    lg::Window Win(Spec);
    bool Open = true;
    int Result = IDCANCEL;
    auto Chrome = lgx::BuildModalChrome(Win, TitleText);
    Chrome.Body->Padding(0.0f).Spacing(0.0f);

    auto& Scroll = Chrome.Body->Add<lg::Scroll>();
    Scroll.Grow(1);
    auto& Content = Scroll.Add<lg::Column>();
    Content.Padding(24.0f, 14.0f, 24.0f, 36.0f).Spacing(14.0f);

    // Archive Destination Card
    auto& PathCard = Content.Add<lg::Card>();
    PathCard.Padding(16.0f).Spacing(8.0f);
    PathCard.Add<lg::Label>(lgx::Loc(L"Archive", L"压缩包路径"), lg::TextRole::BodyStrong);

    auto& PathRow = PathCard.Add<lg::Row>();
    PathRow.Spacing(8.0f);
    auto& PathInput = PathRow.Add<lg::Input>(lgx::Loc(L"Archive path", L"压缩包文件名或完整路径"), lg::InputSize::Medium);
    PathInput.Text(Params->ArchivePathBuffer).Grow(1);
    PathRow.Add<lg::Button>(lgx::Loc(L"Browse", L"浏览"), lg::GlassSize::Medium)
        .Icon(lg::Icon::Folder01, false)
        .OnClick([&]()
        {
            auto Picked = lg::file_dialog::SaveFile(
                Win.NativeHandle(),
                PathInput.Text(),
                L"7-Zip|*.7z|ZIP|*.zip|TAR|*.tar|All Files|*.*",
                TitleText);
            if (Picked && !Picked->empty())
            {
                PathInput.Text(*Picked);
            }
        });

    // Format / Level / Method / Threads Card
    auto& CompCard = Content.Add<lg::Card>();
    CompCard.Padding(16.0f).Spacing(10.0f);
    CompCard.Add<lg::Label>(lgx::Loc(L"Compression", L"压缩参数"), lg::TextRole::BodyStrong);

    auto& RowA = CompCard.Add<lg::Row>();
    RowA.Spacing(12.0f);

    auto& FormatSel = RowA.Add<lg::Select>(lgx::Loc(L"Archive format", L"压缩格式"));
    FormatSel.SizeClass(lg::GlassSize::Small).Grow(1);
    if (Params->Formats && Params->FormatCount > 0)
    {
        for (UINT32 i = 0; i < Params->FormatCount; ++i)
        {
            FormatSel.Option(std::to_wstring(i), Params->Formats[i] ? Params->Formats[i] : L"7z");
        }
        FormatSel.Value(std::to_wstring(std::min(Params->SelectedFormat, Params->FormatCount - 1)));
    }
    else
    {
        FormatSel.Option(L"0", L"7z").Option(L"1", L"zip").Option(L"2", L"tar").Value(L"0");
    }

    auto& LevelSel = RowA.Add<lg::Select>(lgx::Loc(L"Compression level", L"压缩等级"));
    LevelSel.SizeClass(lg::GlassSize::Small)
        .Option(L"0", lgx::Loc(L"0 - Store", L"0 - 仅存储"))
        .Option(L"1", lgx::Loc(L"1 - Fastest", L"1 - 最快"))
        .Option(L"3", lgx::Loc(L"3 - Fast", L"3 - 快速"))
        .Option(L"5", lgx::Loc(L"5 - Normal", L"5 - 标准"))
        .Option(L"7", lgx::Loc(L"7 - Maximum", L"7 - 最大"))
        .Option(L"9", lgx::Loc(L"9 - Ultra", L"9 - 极限"))
        .Value(std::to_wstring(Params->Level))
        .Grow(1);

    auto& RowB = CompCard.Add<lg::Row>();
    RowB.Spacing(12.0f);

    auto& MethodSel = RowB.Add<lg::Select>(lgx::Loc(L"Compression method", L"压缩算法"));
    MethodSel.SizeClass(lg::GlassSize::Small)
        .Option(L"__default__", lgx::Loc(L"Default", L"默认"))
        .Option(L"LZMA2", L"LZMA2")
        .Option(L"LZMA", L"LZMA")
        .Option(L"Deflate", L"Deflate")
        .Option(L"Deflate64", L"Deflate64")
        .Option(L"BZip2", L"BZip2")
        .Option(L"PPMd", L"PPMd")
        .Option(L"ZSTD", L"Zstandard (ZSTD)")
        .Option(L"Brotli", L"Brotli")
        .Option(L"LZ4", L"LZ4")
        .Value((Params->MethodBuffer && *Params->MethodBuffer) ? Params->MethodBuffer : L"__default__")
        .Grow(1);

    const UINT32 MaxT = std::max<UINT32>(1, Params->MaxThreads ? Params->MaxThreads : 8);
    auto& ThreadsSel = RowB.Add<lg::Select>(lgx::Loc(L"CPU threads", L"CPU 线程数"));
    ThreadsSel.SizeClass(lg::GlassSize::Small).Grow(1);
    for (UINT32 t = 1; t <= MaxT; ++t)
    {
        if (t <= 8 || t == 12 || t == 16 || t == 24 || t == 32 || t == MaxT)
        {
            ThreadsSel.Option(std::to_wstring(t), std::to_wstring(t));
        }
    }
    ThreadsSel.Value(std::to_wstring(std::clamp(Params->NumThreads ? Params->NumThreads : MaxT, 1u, MaxT)));

    auto& RowC = CompCard.Add<lg::Row>();
    RowC.Spacing(12.0f);
    auto& UpdateSel = RowC.Add<lg::Select>(lgx::Loc(L"Update mode", L"更新模式"));
    UpdateSel.SizeClass(lg::GlassSize::Small)
        .Option(L"0", lgx::Loc(L"Add and replace", L"添加并替换文件"))
        .Option(L"1", lgx::Loc(L"Update and add", L"更新并添加文件"))
        .Option(L"2", lgx::Loc(L"Freshen existing", L"刷新现有文件"))
        .Option(L"3", lgx::Loc(L"Synchronize", L"同步文件"))
        .Value(std::to_wstring(Params->UpdateMode))
        .Grow(1);

    auto& VolInput = RowC.Add<lg::Input>(lgx::Loc(L"e.g. 100M", L"例如 100M"), lg::InputSize::Small);
    VolInput.Label(lgx::Loc(L"Split to volumes", L"分卷大小")).Grow(1);
    if (Params->VolumeSizeBuffer && *Params->VolumeSizeBuffer)
    {
        VolInput.Text(Params->VolumeSizeBuffer);
    }

    // Encryption Card
    auto& EncCard = Content.Add<lg::Card>();
    EncCard.Padding(16.0f).Spacing(8.0f);
    EncCard.Add<lg::Label>(lgx::Loc(L"Encryption", L"加密设置"), lg::TextRole::BodyStrong);

    auto& EncRow = EncCard.Add<lg::Row>();
    EncRow.Spacing(12.0f);
    auto& PwdInput = EncRow.Add<lg::Input>(lgx::Loc(L"Password (optional)", L"设置密码（留空则不加密）"), lg::InputSize::Small);
    PwdInput.Password(true).Grow(1);
    if (Params->PasswordBuffer && *Params->PasswordBuffer)
    {
        PwdInput.Text(Params->PasswordBuffer);
    }
    auto& EncHeadersBox = EncCard.Add<lg::Checkbox>(
        lgx::Loc(L"Encrypt file names", L"加密文件名（仅 7z 格式支持）"),
        Params->EncryptHeaders != FALSE);
    EncHeadersBox.Enabled(Params->AllowEncryptHeaders != FALSE);

    // Extra Options Card
    auto& OptCard = Content.Add<lg::Card>();
    OptCard.Padding(16.0f).Spacing(8.0f);
    OptCard.Add<lg::Label>(lgx::Loc(L"Options", L"附加选项"), lg::TextRole::BodyStrong);

    auto& SkipCompBox = OptCard.Add<lg::Checkbox>(
        lgx::Loc(L"Skip already-compressed files", L"跳过已压缩文件（直接存储多媒体/压缩流）"),
        Params->SkipCompressed != FALSE);
    auto& DelAfterBox = OptCard.Add<lg::Checkbox>(
        lgx::Loc(L"Delete files after compression", L"压缩完成后删除源文件"),
        Params->DeleteAfterCompression != FALSE);
    auto& SharedWriteBox = OptCard.Add<lg::Checkbox>(
        lgx::Loc(L"Compress files open for writing", L"压缩正在被其他程序写入的文件"),
        Params->OpenShareForWrite != FALSE);
    auto& SfxBox = OptCard.Add<lg::Checkbox>(
        lgx::Loc(L"Create SFX archive", L"创建自解压压缩包 (SFX)"),
        Params->SfxMode != FALSE);

    // Update archive extension automatically when format changes.
    FormatSel.OnValueChange([&](const std::wstring& Val)
    {
        const UINT32 Idx = static_cast<UINT32>(std::wcstoul(Val.c_str(), nullptr, 10));
        if (Params->Formats && Idx < Params->FormatCount && Params->Formats[Idx])
        {
            const std::wstring Fmt = Params->Formats[Idx];
            std::wstring Cur = PathInput.Text();
            const size_t Slash = Cur.find_last_of(L"\\/");
            const size_t Dot = Cur.find_last_of(L'.');
            if (Dot != std::wstring::npos && (Slash == std::wstring::npos || Dot > Slash))
            {
                Cur.resize(Dot + 1);
                Cur += Fmt;
                PathInput.Text(Cur);
            }
            EncHeadersBox.Enabled(Fmt == L"7z" || Fmt == L"7Z");
        }
    });

    auto Confirm = [&]()
    {
        CopyToBuffer(PathInput.Text(), Params->ArchivePathBuffer, Params->ArchivePathCapacity);
        Params->SelectedFormat = static_cast<UINT32>(std::wcstoul(FormatSel.Value().c_str(), nullptr, 10));
        Params->Level = static_cast<UINT32>(std::wcstoul(LevelSel.Value().c_str(), nullptr, 10));
        const std::wstring ChosenMethod = MethodSel.Value();
        CopyToBuffer(ChosenMethod == L"__default__" ? L"" : ChosenMethod, Params->MethodBuffer, Params->MethodCapacity);
        Params->NumThreads = static_cast<UINT32>(std::wcstoul(ThreadsSel.Value().c_str(), nullptr, 10));
        CopyToBuffer(VolInput.Text(), Params->VolumeSizeBuffer, Params->VolumeSizeCapacity);
        Params->UpdateMode = static_cast<UINT32>(std::wcstoul(UpdateSel.Value().c_str(), nullptr, 10));
        CopyToBuffer(PwdInput.Text(), Params->PasswordBuffer, Params->PasswordCapacity);
        Params->EncryptHeaders = EncHeadersBox.Checked() ? TRUE : FALSE;
        Params->SkipCompressed = SkipCompBox.Checked() ? TRUE : FALSE;
        Params->DeleteAfterCompression = DelAfterBox.Checked() ? TRUE : FALSE;
        Params->OpenShareForWrite = SharedWriteBox.Checked() ? TRUE : FALSE;
        Params->SfxMode = SfxBox.Checked() ? TRUE : FALSE;
        Result = IDOK;
        Open = false;
        Win.Close();
    };

    auto& Footer = Chrome.Body->Add<lg::Row>();
    Footer.Padding(24.0f, 10.0f, 24.0f, 18.0f).Spacing(10.0f);
    Footer.Add<lg::Spacer>();
    Footer.Add<lg::Button>(lgx::Loc(L"Cancel", L"取消"), lg::GlassSize::Small)
        .OnClick([&]() { Result = IDCANCEL; Open = false; Win.Close(); });
    Footer.Add<lg::Button>(lgx::Loc(L"Compress", L"开始压缩"), lg::GlassSize::Small)
        .Icon(lg::Icon::Archive, false)
        .Tint(lg::Color::Hex(0x3291FF, 0.85f))
        .OnClick(Confirm);

    Win.OnClosing([&]() { Open = false; return true; });
    Win.BindShortcut(L"Esc", [&]() { Result = IDCANCEL; Open = false; Win.Close(); });

    if (Win.Create())
    {
        RegisterActiveWindow(static_cast<HWND>(Win.NativeHandle()), &Win, Chrome.Host);
    }
    lgx::RunModalWindow(Win, ParentWindowHandle, Open);
    UnregisterActiveWindow(static_cast<HWND>(Win.NativeHandle()));
    return Result;
}

// -----------------------------------------------------------------------------
// Legacy XAML Island MainWindow stubs (replaced by full LiquidGlass FileManager)
// -----------------------------------------------------------------------------

EXTERN_C LPVOID WINAPI K7ModernCreateMainWindowToolBarPage(
    _In_ HWND ParentWindowHandle,
    _In_ HMENU MoreMenuHandle)
{
    UNREFERENCED_PARAMETER(ParentWindowHandle);
    UNREFERENCED_PARAMETER(MoreMenuHandle);
    return nullptr;
}

EXTERN_C HRESULT WINAPI K7ModernSetMainWindowToolBarVaultButtonVisibility(
    _In_opt_ HWND WindowHandle,
    _In_ BOOL Visible)
{
    UNREFERENCED_PARAMETER(WindowHandle);
    UNREFERENCED_PARAMETER(Visible);
    return S_OK;
}

EXTERN_C HRESULT WINAPI K7ModernRefreshMainWindowToolBarPageLanguage(
    _In_opt_ HWND WindowHandle,
    _In_ HMENU MoreMenuHandle)
{
    UNREFERENCED_PARAMETER(WindowHandle);
    UNREFERENCED_PARAMETER(MoreMenuHandle);
    return S_OK;
}

EXTERN_C LPVOID WINAPI K7ModernCreateMainWindowStatusBarPage(
    _In_ HWND ParentWindowHandle)
{
    UNREFERENCED_PARAMETER(ParentWindowHandle);
    return nullptr;
}

EXTERN_C VOID WINAPI K7ModernUpdateMainWindowStatusBarStatus(
    _In_ HWND WindowHandle,
    _In_opt_ LPCWSTR StatusText1,
    _In_opt_ LPCWSTR StatusText2,
    _In_opt_ LPCWSTR StatusText4)
{
    UNREFERENCED_PARAMETER(WindowHandle);
    UNREFERENCED_PARAMETER(StatusText1);
    UNREFERENCED_PARAMETER(StatusText2);
    UNREFERENCED_PARAMETER(StatusText4);
}
