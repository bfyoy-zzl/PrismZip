/*
 * PROJECT:    PrismZip (LiquidGlass Modern File Manager)
 * FILE:       LiquidGlassFM.cpp
 * PURPOSE:    Full Native LiquidGlassUI File Manager replacing Win32/XAML FM
 */

#include <NanaZipLiquidGlass.h>
#include <NanaZip.Modern.h>
#include <K7Base.h>
#include <K7User.h>

#include <ArchiveKey.h>
#include <Settings.h>
#include <VaultCore.h>
#include <VaultHooks.h>
#include <VaultStore.h>

#include <shellapi.h>
#include <ShlObj.h>
#include <Shlwapi.h>
#include <CommCtrl.h>

#include "SevenZip/CPP/Common/Common.h"
#include "SevenZip/CPP/Common/MyWindows.h"
#include "SevenZip/CPP/Common/MyCom.h"
#include "SevenZip/CPP/Common/MyString.h"
#include "SevenZip/CPP/Common/StringConvert.h"
#include "SevenZip/CPP/Windows/COM.h"
#include "SevenZip/CPP/Windows/DLL.h"
#include "SevenZip/CPP/Windows/FileDir.h"
#include "SevenZip/CPP/Windows/FileFind.h"
#include "SevenZip/CPP/Windows/FileName.h"
#include "SevenZip/CPP/Windows/MemoryGlobal.h"
#include "SevenZip/CPP/Windows/PropVariant.h"
#include "SevenZip/CPP/Windows/PropVariantConv.h"
#include "SevenZip/CPP/Windows/Shell.h"
#include "SevenZip/CPP/7zip/PropID.h"
#include "SevenZip/CPP/7zip/UI/Agent/Agent.h"
#include "SevenZip/CPP/7zip/UI/Common/CompressCall.h"
#include "SevenZip/CPP/7zip/UI/Common/ExtractingFilePath.h"
#include "SevenZip/CPP/7zip/UI/Common/PropIDUtils.h"
#include "SevenZip/CPP/7zip/UI/Common/ZipRegistry.h"
#include "SevenZip/CPP/7zip/UI/Explorer/ContextMenuFlags.h"
#include "PrismZipUpdater.h"
#include "SevenZip/CPP/7zip/UI/FileManager/CopyDialog.h"
#include "SevenZip/CPP/7zip/UI/FileManager/ExtractCallback.h"
#include "SevenZip/CPP/7zip/UI/FileManager/FileFolderPluginOpen.h"
#include "SevenZip/CPP/7zip/UI/FileManager/FormatUtils.h"
#include "SevenZip/CPP/7zip/UI/FileManager/FSDrives.h"
#include "SevenZip/CPP/7zip/UI/FileManager/FSFolder.h"
#include "SevenZip/CPP/7zip/UI/FileManager/IFolder.h"
#include "SevenZip/CPP/7zip/UI/FileManager/LangUtils.h"
#include "SevenZip/CPP/7zip/UI/FileManager/PasswordDialog.h"
#include "SevenZip/CPP/7zip/UI/FileManager/ProgressDialog2.h"
#include "SevenZip/CPP/7zip/UI/FileManager/PropertyName.h"
#include "SevenZip/CPP/7zip/UI/FileManager/RegistryUtils.h"
#include "SevenZip/CPP/7zip/UI/FileManager/RootFolder.h"
#include "SevenZip/CPP/7zip/UI/FileManager/UpdateCallback100.h"
#include "SevenZip/CPP/7zip/UI/FileManager/ViewSettings.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <cwctype>
#include <filesystem>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

// Globals required by linked 7-Zip backend translation units.
HINSTANCE g_hInstance = nullptr;
HWND g_HWND = nullptr;
DWORD g_ComCtl32Version = MAKELONG(0, 6);
bool g_IsSmallScreen = false;
bool g_LVN_ITEMACTIVATE_Support = true;
bool g_RAM_Size_Defined = false;
UInt64 g_RAM_Size = 0;
bool g_IsNT = true;

int CompareFileNames_ForFolderList(const wchar_t* s1, const wchar_t* s2)
{
    return ::StrCmpLogicalW(s1, s2);
}

namespace lgx = NanaZip::LiquidGlass;

namespace
{
    std::wstring ToLower(std::wstring_view Text)
    {
        std::wstring Out(Text);
        for (auto& Ch : Out)
        {
            Ch = static_cast<wchar_t>(std::towlower(Ch));
        }
        return Out;
    }

    bool IsKnownArchiveExt(std::wstring_view Name)
    {
        const size_t Dot = Name.find_last_of(L'.');
        if (Dot == std::wstring_view::npos || Dot + 1 >= Name.size())
        {
            return false;
        }
        const std::wstring Ext = ToLower(Name.substr(Dot + 1));
        static constexpr std::wstring_view kExts[] = {
            L"7z", L"zip", L"rar", L"tar", L"gz", L"tgz", L"bz2", L"tbz2",
            L"xz", L"txz", L"zst", L"tzst", L"lz4", L"lz5", L"br", L"lizard",
            L"cab", L"wim", L"swm", L"esd", L"iso", L"udf", L"img", L"dmg",
            L"vhd", L"vhdx", L"vmdk", L"vdi", L"qcow2", L"rpm", L"deb", L"cpio",
            L"arj", L"lzh", L"chm", L"xar", L"asar", L"jar", L"apk", L"msix",
            L"appx", L"epub", L"z"
        };
        for (auto E : kExts)
        {
            if (Ext == E)
            {
                return true;
            }
        }
        return false;
    }

    bool IsSingleStreamArchiveExt(std::wstring_view Name)
    {
        const size_t Dot = Name.find_last_of(L'.');
        if (Dot == std::wstring_view::npos || Dot + 1 >= Name.size())
        {
            return false;
        }
        const std::wstring Ext = ToLower(Name.substr(Dot + 1));
        return Ext == L"gz" || Ext == L"bz2" || Ext == L"xz" || Ext == L"zst" ||
               Ext == L"lz4" || Ext == L"lz5" || Ext == L"br" || Ext == L"z";
    }

    std::wstring JoinPath(const std::wstring& Dir, const std::wstring& Name)
    {
        if (Dir.empty())
        {
            return Name;
        }
        if (Dir.back() == L'\\' || Dir.back() == L'/')
        {
            return Dir + Name;
        }
        return Dir + L"\\" + Name;
    }

    std::wstring TrimTrailingSlash(std::wstring Path)
    {
        while (Path.size() > 3 && (Path.back() == L'\\' || Path.back() == L'/'))
        {
            Path.pop_back();
        }
        return Path;
    }

    std::wstring GetParentFsPath(const std::wstring& Path)
    {
        std::wstring Clean = TrimTrailingSlash(Path);
        if (Clean.size() <= 3 && Clean.size() >= 2 && Clean[1] == L':')
        {
            return L""; // Go to Computer / Drives
        }
        const size_t Slash = Clean.find_last_of(L"\\/");
        if (Slash == std::wstring::npos)
        {
            return L"";
        }
        if (Slash == 2 && Clean[1] == L':')
        {
            return Clean.substr(0, 3);
        }
        return Clean.substr(0, Slash);
    }

    std::wstring QueryPropString(IFolderFolder* Folder, UInt32 Index, PROPID PropId)
    {
        NWindows::NCOM::CPropVariant Prop;
        if (SUCCEEDED(Folder->GetProperty(Index, PropId, &Prop)))
        {
            if (Prop.vt == VT_BSTR && Prop.bstrVal)
            {
                return std::wstring(Prop.bstrVal, ::SysStringLen(Prop.bstrVal));
            }
        }
        return {};
    }

    bool QueryPropBool(IFolderFolder* Folder, UInt32 Index, PROPID PropId, bool DefaultVal = false)
    {
        NWindows::NCOM::CPropVariant Prop;
        if (SUCCEEDED(Folder->GetProperty(Index, PropId, &Prop)))
        {
            if (Prop.vt == VT_BOOL)
            {
                return Prop.boolVal != VARIANT_FALSE;
            }
        }
        return DefaultVal;
    }

    bool QueryPropUInt64(IFolderFolder* Folder, UInt32 Index, PROPID PropId, uint64_t& Out)
    {
        NWindows::NCOM::CPropVariant Prop;
        if (SUCCEEDED(Folder->GetProperty(Index, PropId, &Prop)))
        {
            UInt64 Val = 0;
            if (ConvertPropVariantToUInt64(Prop, Val))
            {
                Out = Val;
                return true;
            }
        }
        return false;
    }

    bool QueryPropFileTime(IFolderFolder* Folder, UInt32 Index, PROPID PropId, FILETIME& Out)
    {
        NWindows::NCOM::CPropVariant Prop;
        if (SUCCEEDED(Folder->GetProperty(Index, PropId, &Prop)))
        {
            if (Prop.vt == VT_FILETIME)
            {
                Out = Prop.filetime;
                return true;
            }
        }
        return false;
    }

    std::wstring QueryArchiveFormat(IFolderFolder* Folder)
    {
        CMyComPtr<IGetFolderArcProps> GetArcProps;
        if (SUCCEEDED(Folder->QueryInterface(IID_IGetFolderArcProps, reinterpret_cast<void**>(&GetArcProps))) &&
            GetArcProps)
        {
            CMyComPtr<IFolderArcProps> ArcProps;
            if (SUCCEEDED(GetArcProps->GetFolderArcProps(&ArcProps)) && ArcProps)
            {
                UInt32 Levels = 0;
                if (SUCCEEDED(ArcProps->GetArcNumLevels(&Levels)) && Levels > 0)
                {
                    NWindows::NCOM::CPropVariant Prop;
                    if (SUCCEEDED(ArcProps->GetArcProp(Levels - 1, kpidType, &Prop)) &&
                        Prop.vt == VT_BSTR && Prop.bstrVal)
                    {
                        return std::wstring(Prop.bstrVal, ::SysStringLen(Prop.bstrVal));
                    }
                }
            }
        }
        return {};
    }

    std::wstring BuildArchiveInfoSummary(IFolderFolder* Folder, const std::wstring& Path)
    {
        std::wstring Out = std::wstring(lgx::Loc(L"Path: ", L"路径：")) + Path + L"\n\n";
        CMyComPtr<IGetFolderArcProps> GetArcProps;
        if (Folder &&
            SUCCEEDED(Folder->QueryInterface(IID_IGetFolderArcProps, reinterpret_cast<void**>(&GetArcProps))) &&
            GetArcProps)
        {
            CMyComPtr<IFolderArcProps> ArcProps;
            if (SUCCEEDED(GetArcProps->GetFolderArcProps(&ArcProps)) && ArcProps)
            {
                UInt32 Levels = 0;
                if (SUCCEEDED(ArcProps->GetArcNumLevels(&Levels)))
                {
                    for (UInt32 Lvl = 0; Lvl < Levels; ++Lvl)
                    {
                        Out += L"=== Level " + std::to_wstring(Lvl + 1) + L" ===\n";
                        UInt32 NumProps = 0;
                        if (SUCCEEDED(ArcProps->GetArcNumProps(Lvl, &NumProps)))
                        {
                            for (UInt32 i = 0; i < NumProps; ++i)
                            {
                                CMyComBSTR Name;
                                PROPID PropId = 0;
                                VARTYPE Vt = VT_EMPTY;
                                if (SUCCEEDED(ArcProps->GetArcPropInfo(Lvl, i, &Name, &PropId, &Vt)))
                                {
                                    NWindows::NCOM::CPropVariant Val;
                                    if (SUCCEEDED(ArcProps->GetArcProp(Lvl, PropId, &Val)) && Val.vt != VT_EMPTY)
                                    {
                                        UString StrVal;
                                        ConvertPropertyToString2(StrVal, Val, PropId, 0);
                                        if (!StrVal.IsEmpty())
                                        {
                                            const UString PropLabel = GetNameOfProperty(PropId, Name);
                                            Out += std::wstring(PropLabel.Ptr()) + L": " + StrVal.Ptr() + L"\n";
                                        }
                                    }
                                }
                            }
                        }
                        Out += L"\n";
                    }
                }
            }
        }
        return Out;
    }

    class ClipRow : public lg::Row
    {
    protected:
        bool ClipChildren() const noexcept override { return true; }
    };

    // 全窗口兜底文件拖放宿主（覆盖标题栏、工具栏、地址栏、状态栏及所有空白处）
    class DropGlassHost : public lg::GlassHost
    {
    public:
        std::function<void(std::vector<std::wstring>)> OnWindowDrop;

    protected:
        bool AcceptsFileDrop() const noexcept override { return true; }
        std::vector<std::wstring> FilterFileDrop(std::vector<std::wstring> Paths) const override { return Paths; }
        void OnFileDrop(std::vector<std::wstring> Paths) override
        {
            if (OnWindowDrop && !Paths.empty())
            {
                OnWindowDrop(std::move(Paths));
            }
        }
    };

    // 仅针对文件列表区域的拖放卡片容器（不裁剪子控件阴影）
    class FileDropCard : public lg::Card
    {
    public:
        std::function<void(std::vector<std::wstring>)> OnDrop;
        std::function<void(bool)> OnDragState;

    protected:
        bool AcceptsFileDrop() const noexcept override { return true; }
        std::vector<std::wstring> FilterFileDrop(std::vector<std::wstring> Paths) const override { return Paths; }
        void OnFileDrag(bool Over) override
        {
            if (OnDragState)
            {
                OnDragState(Over);
            }
        }
        void OnFileDrop(std::vector<std::wstring> Paths) override
        {
            if (OnDrop && !Paths.empty())
            {
                OnDrop(std::move(Paths));
            }
        }
    };

    struct FileEntry
    {
        UInt32 RealIndex = static_cast<UInt32>(-1);
        std::wstring Name;
        bool IsParentDots = false;
        bool IsDir = false;
        bool IsDrive = false;
        bool HasSize = false;
        uint64_t Size = 0;
        bool HasPacked = false;
        uint64_t PackedSize = 0;
        bool HasMTime = false;
        FILETIME MTime{};
        std::wstring TypeLabel;
        lg::Icon Icon = lg::Icon::File02;
    };

    // -------------------------------------------------------------------------
    // Safe threaded 7-Zip archive update / extract helpers + OLE Drag-Out / Clipboard
    // -------------------------------------------------------------------------

    std::atomic<uint64_t> g_TempStageSeq{ 1 };

    std::wstring CreateTempStagingDir(const wchar_t* Prefix)
    {
        wchar_t TempRoot[MAX_PATH]{};
        if (::GetTempPathW(MAX_PATH, TempRoot) == 0)
        {
            return {};
        }
        const uint64_t Seq = g_TempStageSeq.fetch_add(1);
        std::wstring Dir = std::wstring(TempRoot) + Prefix + L"_" +
            std::to_wstring(::GetCurrentProcessId()) + L"_" +
            std::to_wstring(::GetTickCount64()) + L"_" +
            std::to_wstring(Seq);
        if (!::CreateDirectoryW(Dir.c_str(), nullptr) && ::GetLastError() != ERROR_ALREADY_EXISTS)
        {
            return {};
        }
        return Dir;
    }

    void RemoveDirectoryTreeQuiet(const std::wstring& Dir)
    {
        if (Dir.empty())
        {
            return;
        }
        std::error_code Ec;
        std::filesystem::remove_all(std::filesystem::path(Dir), Ec);
    }

    enum class FolderUpdateKind
    {
        Delete,
        Rename,
        CreateFolder,
        CopyFrom
    };

    class CThreadFolderUpdateOp : public CProgressThreadVirt
    {
    public:
        FolderUpdateKind Kind = FolderUpdateKind::Delete;
        CMyComPtr<IFolderOperations> FolderOperations;
        CUpdateCallback100Imp* UpdateCallbackSpec = nullptr;
        CMyComPtr<IProgress> UpdateCallback;

        std::vector<UInt32> Indices;
        UInt32 SingleIndex = 0;
        UString Name;
        Int32 MoveMode = 0;
        UString FromFolderPrefix;
        std::vector<UString> FileNames;
        std::vector<const wchar_t*> FileNamePtrs;

    protected:
        HRESULT ProcessVirt() override
        {
            NWindows::NCOM::CComInitializer ComInit;
            switch (Kind)
            {
            case FolderUpdateKind::Delete:
                return FolderOperations->Delete(
                    Indices.data(),
                    static_cast<UInt32>(Indices.size()),
                    UpdateCallback);
            case FolderUpdateKind::Rename:
                return FolderOperations->Rename(SingleIndex, Name, UpdateCallback);
            case FolderUpdateKind::CreateFolder:
                return FolderOperations->CreateFolder(Name, UpdateCallback);
            case FolderUpdateKind::CopyFrom:
                return FolderOperations->CopyFrom(
                    MoveMode,
                    FromFolderPrefix,
                    FileNamePtrs.data(),
                    static_cast<UInt32>(FileNamePtrs.size()),
                    UpdateCallback);
            default:
                return E_FAIL;
            }
        }
    };

    HRESULT RunFolderUpdateOp(
        IFolderFolder* Folder,
        FolderUpdateKind Kind,
        std::wstring_view ProgressTitle,
        std::wstring_view ErrorTitle,
        bool HasPassword,
        const UString& Password,
        const std::vector<UInt32>& Indices = {},
        UInt32 SingleIndex = 0,
        const std::wstring& Name = L"",
        const std::vector<std::wstring>& CopyFromPaths = {},
        bool MoveMode = false,
        std::wstring* OutErrorMsg = nullptr)
    {
        if (!Folder)
        {
            return E_POINTER;
        }
        CMyComPtr<IFolderOperations> Ops;
        if (FAILED(Folder->QueryInterface(IID_IFolderOperations, reinterpret_cast<void**>(&Ops))) || !Ops)
        {
            return E_NOINTERFACE;
        }

        CThreadFolderUpdateOp Op;
        Op.Kind = Kind;
        Op.FolderOperations = Ops;
        Op.Indices = Indices;
        Op.SingleIndex = SingleIndex;
        Op.Name = UString(Name.c_str());
        Op.MoveMode = MoveMode ? 1 : 0;
        Op.FromFolderPrefix = L"";
        if (!CopyFromPaths.empty())
        {
            Op.FileNames.reserve(CopyFromPaths.size());
            Op.FileNamePtrs.reserve(CopyFromPaths.size());
            for (const auto& P : CopyFromPaths)
            {
                Op.FileNames.emplace_back(P.c_str());
            }
            for (const auto& S : Op.FileNames)
            {
                Op.FileNamePtrs.push_back(S.Ptr());
            }
        }

        Op.UpdateCallbackSpec = new CUpdateCallback100Imp();
        Op.UpdateCallback = Op.UpdateCallbackSpec;
        Op.UpdateCallbackSpec->ProgressDialog = &Op;
        Op.UpdateCallbackSpec->Init();
        if (HasPassword)
        {
            Op.UpdateCallbackSpec->PasswordIsDefined = true;
            Op.UpdateCallbackSpec->Password = Password;
        }

        const std::wstring TitleStr(ProgressTitle);
        const std::wstring ErrStr(ErrorTitle);
        Op.WaitMode = true;
        Op.Sync.FinalMessage.ErrorMessage.Title = UString(ErrStr.c_str());
        Op.MainWindow = g_HWND;
        Op.MainTitle = L"PrismZip";
        Op.MainAddTitle = UString(TitleStr.c_str()) + L' ';

        const HRESULT CreateHr = Op.Create(UString(TitleStr.c_str()), g_HWND);
        if (FAILED(CreateHr))
        {
            return CreateHr;
        }
        if (OutErrorMsg && !Op.Sync.Messages.IsEmpty())
        {
            *OutErrorMsg = Op.Sync.Messages[0].Ptr();
        }
        return Op.Result;
    }

    class CThreadFolderExtractOp : public CProgressThreadVirt
    {
    public:
        CMyComPtr<IFolderOperations> FolderOperations;
        std::vector<UInt32> Indices;
        UString DestFolder;
        bool MoveMode = false;
        CExtractCallbackImp* ExtractCallbackSpec = nullptr;
        CMyComPtr<IFolderOperationsExtractCallback> ExtractCallback;

    protected:
        HRESULT ProcessVirt() override
        {
            NWindows::NCOM::CComInitializer ComInit;
            return FolderOperations->CopyTo(
                MoveMode ? 1 : 0,
                Indices.data(),
                static_cast<UInt32>(Indices.size()),
                0,
                0,
                DestFolder,
                ExtractCallback);
        }
    };

    HRESULT RunFolderExtractOp(
        IFolderFolder* Folder,
        const std::vector<UInt32>& Indices,
        const std::wstring& DestDirWithSlash,
        bool MoveMode,
        NExtract::NOverwriteMode::EEnum OverwriteMode,
        bool HasPassword,
        const UString& Password,
        std::wstring_view ProgressTitle,
        std::wstring* OutErrorMsg = nullptr)
    {
        if (!Folder || Indices.empty())
        {
            return E_INVALIDARG;
        }
        CMyComPtr<IFolderOperations> Ops;
        if (FAILED(Folder->QueryInterface(IID_IFolderOperations, reinterpret_cast<void**>(&Ops))) || !Ops)
        {
            return E_NOINTERFACE;
        }

        CThreadFolderExtractOp Op;
        Op.FolderOperations = Ops;
        Op.Indices = Indices;
        Op.DestFolder = UString(DestDirWithSlash.c_str());
        Op.MoveMode = MoveMode;

        Op.ExtractCallbackSpec = new CExtractCallbackImp();
        Op.ExtractCallback = Op.ExtractCallbackSpec;
        Op.ExtractCallbackSpec->ProgressDialog = &Op;
        Op.ExtractCallbackSpec->OverwriteMode = OverwriteMode;
        if (HasPassword)
        {
            Op.ExtractCallbackSpec->PasswordIsDefined = true;
            Op.ExtractCallbackSpec->Password = Password;
        }
        Op.ExtractCallbackSpec->Init();

        const std::wstring TitleStr(ProgressTitle);
        Op.WaitMode = true;
        Op.MainWindow = g_HWND;
        Op.MainTitle = L"PrismZip";
        Op.MainAddTitle = UString(TitleStr.c_str()) + L' ';

        const HRESULT CreateHr = Op.Create(UString(TitleStr.c_str()), g_HWND);
        if (FAILED(CreateHr))
        {
            return CreateHr;
        }
        if (OutErrorMsg && !Op.Sync.Messages.IsEmpty())
        {
            *OutErrorMsg = Op.Sync.Messages[0].Ptr();
        }
        return Op.Result;
    }

    HGLOBAL BuildHDropHGlobal(const std::vector<std::wstring>& Paths)
    {
        size_t TotalChars = 1; // final null terminator
        for (const auto& P : Paths)
        {
            TotalChars += P.size() + 1;
        }
        const size_t Bytes = sizeof(DROPFILES) + TotalChars * sizeof(wchar_t);
        HGLOBAL HMem = ::GlobalAlloc(GHND | GMEM_SHARE, Bytes);
        if (!HMem)
        {
            return nullptr;
        }
        void* Ptr = ::GlobalLock(HMem);
        if (!Ptr)
        {
            ::GlobalFree(HMem);
            return nullptr;
        }
        auto* Df = static_cast<DROPFILES*>(Ptr);
        Df->pFiles = sizeof(DROPFILES);
        Df->pt.x = 0;
        Df->pt.y = 0;
        Df->fNC = FALSE;
        Df->fWide = TRUE;
        wchar_t* Out = reinterpret_cast<wchar_t*>(static_cast<BYTE*>(Ptr) + sizeof(DROPFILES));
        for (const auto& P : Paths)
        {
            std::copy(P.begin(), P.end(), Out);
            Out += P.size();
            *Out++ = L'\0';
        }
        *Out = L'\0';
        ::GlobalUnlock(HMem);
        return HMem;
    }

    HGLOBAL CloneHGlobal(HGLOBAL Src)
    {
        if (!Src)
        {
            return nullptr;
        }
        const SIZE_T Size = ::GlobalSize(Src);
        if (Size == 0)
        {
            return nullptr;
        }
        void* SrcPtr = ::GlobalLock(Src);
        if (!SrcPtr)
        {
            return nullptr;
        }
        HGLOBAL Dst = ::GlobalAlloc(GHND | GMEM_SHARE, Size);
        if (Dst)
        {
            void* DstPtr = ::GlobalLock(Dst);
            if (DstPtr)
            {
                std::memcpy(DstPtr, SrcPtr, Size);
                ::GlobalUnlock(Dst);
            }
            else
            {
                ::GlobalFree(Dst);
                Dst = nullptr;
            }
        }
        ::GlobalUnlock(Src);
        return Dst;
    }

    UINT GetPreferredDropEffectFormat()
    {
        static const UINT Format = ::RegisterClipboardFormatW(CFSTR_PREFERREDDROPEFFECT);
        return Format;
    }

    bool SetClipboardFiles(HWND Owner, const std::vector<std::wstring>& Paths, DWORD DropEffect)
    {
        if (Paths.empty())
        {
            return false;
        }
        HGLOBAL HDrop = BuildHDropHGlobal(Paths);
        if (!HDrop)
        {
            return false;
        }
        HGLOBAL HEffect = ::GlobalAlloc(GHND | GMEM_SHARE, sizeof(DWORD));
        if (HEffect)
        {
            if (auto* P = static_cast<DWORD*>(::GlobalLock(HEffect)))
            {
                *P = DropEffect;
                ::GlobalUnlock(HEffect);
            }
        }
        if (!::OpenClipboard(Owner))
        {
            ::GlobalFree(HDrop);
            if (HEffect) ::GlobalFree(HEffect);
            return false;
        }
        ::EmptyClipboard();
        bool Ok = (::SetClipboardData(CF_HDROP, HDrop) != nullptr);
        if (!Ok)
        {
            ::GlobalFree(HDrop);
        }
        if (HEffect)
        {
            if (!::SetClipboardData(GetPreferredDropEffectFormat(), HEffect))
            {
                ::GlobalFree(HEffect);
            }
        }
        ::CloseClipboard();
        return Ok;
    }

    bool GetClipboardFiles(HWND Owner, std::vector<std::wstring>& OutPaths, DWORD& OutDropEffect)
    {
        OutPaths.clear();
        OutDropEffect = DROPEFFECT_COPY;
        if (!::IsClipboardFormatAvailable(CF_HDROP))
        {
            return false;
        }
        if (!::OpenClipboard(Owner))
        {
            return false;
        }
        if (HANDLE HData = ::GetClipboardData(CF_HDROP))
        {
            HDROP Drop = static_cast<HDROP>(HData);
            const UINT Count = ::DragQueryFileW(Drop, 0xFFFFFFFF, nullptr, 0);
            OutPaths.reserve(Count);
            for (UINT i = 0; i < Count; ++i)
            {
                const UINT Len = ::DragQueryFileW(Drop, i, nullptr, 0);
                if (Len > 0)
                {
                    std::wstring Path(Len, L'\0');
                    ::DragQueryFileW(Drop, i, Path.data(), Len + 1);
                    OutPaths.push_back(std::move(Path));
                }
            }
        }
        if (HANDLE HEffect = ::GetClipboardData(GetPreferredDropEffectFormat()))
        {
            if (const auto* P = static_cast<const DWORD*>(::GlobalLock(HEffect)))
            {
                OutDropEffect = *P;
                ::GlobalUnlock(HEffect);
            }
        }
        ::CloseClipboard();
        return !OutPaths.empty();
    }

    class CSingleFormatEtcEnum : public IEnumFORMATETC
    {
    public:
        CSingleFormatEtcEnum(const FORMATETC& Fmt, ULONG Pos = 0) : Format_(Fmt), Index_(Pos) {}

        STDMETHODIMP QueryInterface(REFIID riid, void** ppv) override
        {
            if (!ppv) return E_POINTER;
            if (riid == IID_IUnknown || riid == IID_IEnumFORMATETC)
            {
                *ppv = static_cast<IEnumFORMATETC*>(this);
                AddRef();
                return S_OK;
            }
            *ppv = nullptr;
            return E_NOINTERFACE;
        }
        STDMETHODIMP_(ULONG) AddRef() override { return static_cast<ULONG>(::InterlockedIncrement(&RefCount_)); }
        STDMETHODIMP_(ULONG) Release() override
        {
            const ULONG C = static_cast<ULONG>(::InterlockedDecrement(&RefCount_));
            if (C == 0) delete this;
            return C;
        }
        STDMETHODIMP Next(ULONG celt, FORMATETC* rgelt, ULONG* pceltFetched) override
        {
            if (pceltFetched) *pceltFetched = 0;
            if (!rgelt) return E_POINTER;
            if (celt == 0) return S_OK;
            if (Index_ == 0)
            {
                rgelt[0] = Format_;
                Index_ = 1;
                if (pceltFetched) *pceltFetched = 1;
                return (celt == 1) ? S_OK : S_FALSE;
            }
            return S_FALSE;
        }
        STDMETHODIMP Skip(ULONG celt) override
        {
            if (Index_ + celt <= 1)
            {
                Index_ += celt;
                return S_OK;
            }
            Index_ = 1;
            return S_FALSE;
        }
        STDMETHODIMP Reset() override
        {
            Index_ = 0;
            return S_OK;
        }
        STDMETHODIMP Clone(IEnumFORMATETC** ppenum) override
        {
            if (!ppenum) return E_POINTER;
            *ppenum = new CSingleFormatEtcEnum(Format_, Index_);
            return S_OK;
        }

    private:
        LONG RefCount_ = 1;
        FORMATETC Format_{};
        ULONG Index_ = 0;
    };

    class CDragDataObject : public IDataObject
    {
    public:
        explicit CDragDataObject(HGLOBAL HDrop) : HDrop_(HDrop)
        {
            Format_.cfFormat = CF_HDROP;
            Format_.ptd = nullptr;
            Format_.dwAspect = DVASPECT_CONTENT;
            Format_.lindex = -1;
            Format_.tymed = TYMED_HGLOBAL;
        }
        ~CDragDataObject()
        {
            if (HDrop_)
            {
                ::GlobalFree(HDrop_);
                HDrop_ = nullptr;
            }
        }

        STDMETHODIMP QueryInterface(REFIID riid, void** ppv) override
        {
            if (!ppv) return E_POINTER;
            if (riid == IID_IUnknown || riid == IID_IDataObject)
            {
                *ppv = static_cast<IDataObject*>(this);
                AddRef();
                return S_OK;
            }
            *ppv = nullptr;
            return E_NOINTERFACE;
        }
        STDMETHODIMP_(ULONG) AddRef() override { return static_cast<ULONG>(::InterlockedIncrement(&RefCount_)); }
        STDMETHODIMP_(ULONG) Release() override
        {
            const ULONG C = static_cast<ULONG>(::InterlockedDecrement(&RefCount_));
            if (C == 0) delete this;
            return C;
        }

        STDMETHODIMP GetData(FORMATETC* pformatetcIn, STGMEDIUM* pmedium) override
        {
            if (!pformatetcIn || !pmedium) return E_POINTER;
            std::memset(pmedium, 0, sizeof(*pmedium));
            if (QueryGetData(pformatetcIn) != S_OK)
            {
                return DV_E_FORMATETC;
            }
            HGLOBAL Copy = CloneHGlobal(HDrop_);
            if (!Copy)
            {
                return E_OUTOFMEMORY;
            }
            pmedium->tymed = TYMED_HGLOBAL;
            pmedium->hGlobal = Copy;
            pmedium->pUnkForRelease = nullptr;
            return S_OK;
        }
        STDMETHODIMP GetDataHere(FORMATETC*, STGMEDIUM*) override { return DATA_E_FORMATETC; }
        STDMETHODIMP QueryGetData(FORMATETC* pformatetc) override
        {
            if (!pformatetc) return E_POINTER;
            if (pformatetc->cfFormat == CF_HDROP &&
                (pformatetc->tymed & TYMED_HGLOBAL) != 0 &&
                pformatetc->dwAspect == DVASPECT_CONTENT)
            {
                return S_OK;
            }
            return DV_E_FORMATETC;
        }
        STDMETHODIMP GetCanonicalFormatEtc(FORMATETC*, FORMATETC* pformatetcOut) override
        {
            if (pformatetcOut) pformatetcOut->ptd = nullptr;
            return DATA_S_SAMEFORMATETC;
        }
        STDMETHODIMP SetData(FORMATETC*, STGMEDIUM*, BOOL) override { return E_NOTIMPL; }
        STDMETHODIMP EnumFormatEtc(DWORD dwDirection, IEnumFORMATETC** ppenumFormatEtc) override
        {
            if (!ppenumFormatEtc) return E_POINTER;
            *ppenumFormatEtc = nullptr;
            if (dwDirection == DATADIR_GET)
            {
                *ppenumFormatEtc = new CSingleFormatEtcEnum(Format_);
                return S_OK;
            }
            return E_NOTIMPL;
        }
        STDMETHODIMP DAdvise(FORMATETC*, DWORD, IAdviseSink*, DWORD*) override { return OLE_E_ADVISENOTSUPPORTED; }
        STDMETHODIMP DUnadvise(DWORD) override { return OLE_E_ADVISENOTSUPPORTED; }
        STDMETHODIMP EnumDAdvise(IEnumSTATDATA**) override { return OLE_E_ADVISENOTSUPPORTED; }

    private:
        LONG RefCount_ = 1;
        HGLOBAL HDrop_ = nullptr;
        FORMATETC Format_{};
    };

    class CDragDropSource : public IDropSource
    {
    public:
        bool NeedExtract = false;
        bool Extracted = false;
        HRESULT ExtractResult = S_OK;
        DWORD LastEffect = DROPEFFECT_NONE;

        CMyComPtr<IFolderFolder> Folder;
        std::vector<UInt32> Indices;
        std::wstring TempDirWithSlash;
        bool HasPassword = false;
        UString Password;

        STDMETHODIMP QueryInterface(REFIID riid, void** ppv) override
        {
            if (!ppv) return E_POINTER;
            if (riid == IID_IUnknown || riid == IID_IDropSource)
            {
                *ppv = static_cast<IDropSource*>(this);
                AddRef();
                return S_OK;
            }
            *ppv = nullptr;
            return E_NOINTERFACE;
        }
        STDMETHODIMP_(ULONG) AddRef() override { return static_cast<ULONG>(::InterlockedIncrement(&RefCount_)); }
        STDMETHODIMP_(ULONG) Release() override
        {
            const ULONG C = static_cast<ULONG>(::InterlockedDecrement(&RefCount_));
            if (C == 0) delete this;
            return C;
        }

        STDMETHODIMP QueryContinueDrag(BOOL fEscapePressed, DWORD grfKeyState) override
        {
            if (fEscapePressed)
            {
                return DRAGDROP_S_CANCEL;
            }
            if ((grfKeyState & MK_LBUTTON) == 0)
            {
                if (LastEffect == DROPEFFECT_NONE)
                {
                    return DRAGDROP_S_CANCEL;
                }
                if (NeedExtract && !Extracted)
                {
                    Extracted = true;
                    ::ReleaseCapture();
                    ExtractResult = RunFolderExtractOp(
                        Folder,
                        Indices,
                        TempDirWithSlash,
                        false,
                        NExtract::NOverwriteMode::kOverwrite,
                        HasPassword,
                        Password,
                        lgx::Loc(L"Extracting...", L"正在解压..."));
                    if (FAILED(ExtractResult))
                    {
                        return DRAGDROP_S_CANCEL;
                    }
                }
                return DRAGDROP_S_DROP;
            }
            return S_OK;
        }

        STDMETHODIMP GiveFeedback(DWORD dwEffect) override
        {
            LastEffect = dwEffect;
            return DRAGDROP_S_USEDEFAULTCURSORS;
        }

    private:
        LONG RefCount_ = 1;
    };

    struct ArchiveClipboardInfo
    {
        DWORD ClipSeq = 0;
        bool IsCut = false;
        std::wstring ArchiveFilePath;
        std::wstring ArchiveInnerPath;
        std::vector<std::wstring> ItemNames;
        bool HasPassword = false;
        UString Password;
    };

    struct ArchiveStackFrame
    {
        CMyComPtr<IFolderFolder> ParentFolder;
        NWindows::NDLL::CLibrary Library;
        std::wstring ParentPath;
        std::wstring ArchiveFilePath;
        std::wstring ArchiveFormat;
        bool ParentHasPassword = false;
        UString ParentPassword;
        bool ParentWasArchive = false;
        bool ParentWasDrives = false;
        bool AutoOpenedTar = false;
        std::wstring TempExtractedFile;
    };

    class LiquidGlassFileManager;

    class FilePane
    {
    public:
        LiquidGlassFileManager* App = nullptr;
        int PaneIndex = 0;

        lg::Column* Root = nullptr;
        lg::Row* NavRow = nullptr;
        lg::Button* BackBtn = nullptr;
        lg::Button* FwdBtn = nullptr;
        lg::Button* UpBtn = nullptr;
        lg::Button* RefreshBtn = nullptr;
        lg::Row* CrumbSlot = nullptr;
        lg::Breadcrumb* Crumb = nullptr;
        lg::Input* PathInput = nullptr;
        lg::Button* PathEditBtn = nullptr;
        lg::ContextArea* GridArea = nullptr;
        lg::DataGrid* Grid = nullptr;
        lg::Label* DragHint = nullptr;

        bool EditingPath = false;
        ULONGLONG EditBlurTick = 0;
        CMyComPtr<IFolderFolder> Folder;
        NWindows::NDLL::CLibrary CurrentArcLib;
        std::vector<ArchiveStackFrame> ArchiveStack;
        std::wstring CurrentPath;      // Display / FS path
        std::wstring ArchiveInnerPath; // Path inside current archive
        std::wstring ArchiveFormat;
        bool ArchiveHasPassword = false;
        UString ArchivePassword;
        bool IsDrives = false;
        bool IsArchive = false;
        UINT ArchiveCodePage = 0; // 0 = auto

        std::vector<std::wstring> History;
        int HistoryIndex = -1;

        std::vector<FileEntry> AllItems;
        std::vector<int> FilteredIndices;
        // 方案 5：固定 64 槽位虚拟化循环复用 TextRun，万级目录/压缩包内存开销保持恒定
        struct NameRunSlot
        {
            int Row = -1;
            int Weight = 0;
            std::wstring Text;
            lg::TextRun Run;
        };
        std::array<NameRunSlot, 64> NameRunSlots{};
        std::set<int> SelectedFilteredRows;
        int AnchorRow = -1;
        int SortColumn = 0;
        bool SortAscending = true;
        std::wstring FilterQuery;

        void Build(lg::Panel& Parent, LiquidGlassFileManager* Owner, int Index);
        void NavigateToPath(const std::wstring& Path, bool RecordHistory = true);
        void OpenDrives(bool RecordHistory = true);
        void Reload();
        void RefreshTable();
        void RebuildBreadcrumb();
        void SetPathEditMode(bool Edit);
        void ActivateRow(int FilteredRow, bool ForceAsArchive = false);
        void GoUp();
        void GoBack();
        void GoForward();
        void SelectAll();
        void ClearSelection();
        void ReleaseContents();
        void HandleRowClick(int FilteredRow);
        void ChangeCodePage(UINT Cp);

        std::vector<const FileEntry*> GetSelectedEntries() const;
        std::vector<UInt32> GetSelectedRealIndices() const;
        std::wstring GetDisplayPath() const;
        void OpenArchiveFile(const std::wstring& FullPath, const std::wstring& ArcFormat = L"", bool AutoTar = false);
        void TryAutoOpenInnerTar();
        void ExtractAndLaunchTemp(const FileEntry& Entry);
        void StartDragOut(int FilteredRow);
        void HandleDroppedFiles(const std::vector<std::wstring>& Paths);
        void PopulateContextMenu();
    };

    class LiquidGlassFileManager
    {
    public:
        lg::Window* Win = nullptr;
        lg::GlassHost* Host = nullptr;
        lg::WindowFrame* Frame = nullptr;
        lg::Input* FilterInput = nullptr;
        lg::Button* ThemeToggleBtn = nullptr;
        lg::Row* ToolbarSlot = nullptr;
        lg::Toolbar* ToolBar = nullptr;
        lg::Select* CodePageSel = nullptr;
        lg::Splitter* Split = nullptr;
        lg::StatusBar* Status = nullptr;
        lg::Toaster* Toast = nullptr;
        lg::Drawer* SettingsDrawer = nullptr;
        lg::SettingsCard* SettingsMotionCard = nullptr;
        lg::SettingsCard* SettingsFpsCard = nullptr;
        lg::SettingsCard* SettingsImgCard = nullptr;
        lg::Drawer* ContextMenuDrawer = nullptr;
        lg::Drawer* VaultDrawer = nullptr;
        lg::Column* VaultListCol = nullptr;
        lg::SettingsCard* SettingsUpdateCard = nullptr;
        lg::Button* SettingsCheckUpdateBtn = nullptr;

        // About Dialog (with integrated Check for Updates / Update Now button)
        lg::ContentDialog* AboutDialog = nullptr;
        lg::Label* AboutUpdateStatusLabel = nullptr;
        lg::Button* AboutCheckUpdateBtn = nullptr;
        lg::Button* AboutOkBtn = nullptr;

        // Online Update Dialog & Worker
        lg::ContentDialog* UpdateDialog = nullptr;
        lg::Label* UpdateBadgeLabel = nullptr;
        lg::Label* UpdateNotesLabel = nullptr;
        lg::Progress* UpdateProgressBar = nullptr;
        lg::Label* UpdateStatusLabel = nullptr;
        lg::Button* UpdateStartBtn = nullptr;
        lg::Button* UpdateCancelBtn = nullptr;
        lg::Button* UpdateReleaseBtn = nullptr;
        PrismZip::Updater::UpdatePlan PendingUpdatePlan;
        bool HasAvailableUpdate = false;
        std::atomic<bool> UpdateChecking{ false };
        std::atomic<bool> UpdateDownloading{ false };
        std::atomic<bool> UpdateCancelFlag{ false };
        std::thread UpdateWorkerThread;
        lg::ContentDialog* PromptDialog = nullptr;
        lg::Label* PromptDesc = nullptr;
        lg::Input* PromptInput = nullptr;
        std::function<void(const std::wstring&)> PromptConfirmFn;

        lg::ContentDialog* ConfirmDialog = nullptr;
        lg::Label* ConfirmText = nullptr;
        std::function<void()> ConfirmFn;

        int StatusItemsIdx = -1;
        int StatusFormatIdx = -1;
        int StatusThemeIdx = -1;
        int ToolbarDualPaneIdx = -1;

        FilePane Panes[2];
        bool Pane1Built = false;
        int ActivePane = 0;
        bool DualPane = false;
        int InternalDragSourcePane = -1;
        std::vector<std::wstring> TempStagingDirs;
        ArchiveClipboardInfo ArchiveClipInfo;

        // Settings
        lgx::AppearanceSettings Appearance;
        CFmSettings FmSettings;
        bool AutoOpenInnerTar = false;
        bool WrapSingleStreamTar = false;
        bool BufferTarInMemory = false;
        bool AutoCheckUpdate = true;

        void Run(const std::wstring& InitialPath);
        FilePane& CurrentPane() { return Panes[ActivePane]; }
        FilePane& OppositePane() { return Panes[1 - ActivePane]; }
        bool IsTextInputFocused() const;
        void RegisterTempStagingDir(const std::wstring& Dir);
        void CleanupTempStagingDirs();
        void SetActivePane(int Index);
        void EnsureSecondPaneBuilt();
        void SetDualPane(bool Enabled);
        void UpdateBackdropSettingsVisibility();
        void ApplyCurrentAppearance();
        void RebuildToolbar();
        void UpdateChrome();
        void ShowPrompt(
            std::wstring_view Title,
            std::wstring_view Description,
            std::wstring_view InitialValue,
            std::function<void(const std::wstring&)> OnConfirm);
        void ShowConfirm(
            std::wstring_view Title,
            std::wstring_view Message,
            std::function<void()> OnConfirm);

        // Actions
        void HandleWindowDroppedFiles(const std::vector<std::wstring>& Paths);
        void CmdAdd();
        void CmdExtract(bool ShowDialog = true);
        void CmdTest();
        void CmdCopyOrMove(bool Move);
        void CmdEditCopy(bool Cut);
        void CmdEditPaste();
        void DeleteArchiveCutSource();
        void CmdDelete(bool Permanent);
        void CmdNewFolder();
        void CmdRename();
        void CmdInfo();
        void CmdCalcHash(const std::wstring& Algo);
        void CmdOpenSettings();
        void CmdOpenContextMenuSettings();
        void CmdOpenVault();
        void CmdOpenAbout();
        void BuildAboutDialog();
        void SyncUpdateButtonsUI();
        void CmdCheckForUpdates(bool SilentAuto, bool FromAbout = false);
        void BuildUpdateDialog();
        void ShowUpdateDialog(const PrismZip::Updater::UpdatePlan& Plan);
        void StartUpdateDownload();
        void RebuildVaultDrawerList();
        void BuildSettingsDrawer();
        void BuildContextMenuDrawer();
        void BuildVaultDrawer();
        void BuildPromptDialogs();
    };

    // -------------------------------------------------------------------------
    // FilePane implementation
    // -------------------------------------------------------------------------

    void FilePane::Build(lg::Panel& Parent, LiquidGlassFileManager* Owner, int Index)
    {
        App = Owner;
        PaneIndex = Index;

        Root = &Parent.Add<lg::Column>();
        Root->Grow(1).Spacing(8.0f);

        // Navigation row
        NavRow = &Root->Add<lg::Row>();
        NavRow->Spacing(4.0f);

        BackBtn = &NavRow->Add<lg::Button>(L"", lg::GlassSize::Small);
        BackBtn->Icon(lg::Icon::ArrowLeft02, false).Quiet(true)
            .ToolTip(lgx::Loc(L"Back (Alt+Left)", L"后退 (Alt+Left)"))
            .OnClick([this]() { App->SetActivePane(PaneIndex); GoBack(); });

        FwdBtn = &NavRow->Add<lg::Button>(L"", lg::GlassSize::Small);
        FwdBtn->Icon(lg::Icon::ArrowRight02, false).Quiet(true)
            .ToolTip(lgx::Loc(L"Forward (Alt+Right)", L"前进 (Alt+Right)"))
            .OnClick([this]() { App->SetActivePane(PaneIndex); GoForward(); });

        UpBtn = &NavRow->Add<lg::Button>(L"", lg::GlassSize::Small);
        UpBtn->Icon(lg::Icon::ArrowUp02, false).Quiet(true)
            .ToolTip(lgx::Loc(L"Up (Backspace)", L"上一级 (Backspace)"))
            .OnClick([this]() { App->SetActivePane(PaneIndex); GoUp(); });

        RefreshBtn = &NavRow->Add<lg::Button>(L"", lg::GlassSize::Small);
        RefreshBtn->Icon(lg::Icon::ArrowReloadHorizontal, false).Quiet(true)
            .ToolTip(lgx::Loc(L"Refresh (F5)", L"刷新 (F5)"))
            .OnClick([this]() { App->SetActivePane(PaneIndex); Reload(); });

        CrumbSlot = &NavRow->Add<ClipRow>();
        CrumbSlot->Grow(1);
        Crumb = &CrumbSlot->Add<lg::Breadcrumb>();
        Crumb->Icon(lg::Icon::Laptop).MaxItems(6).Grow(1);

        PathInput = &NavRow->Add<lg::Input>(lgx::Loc(L"Enter folder or archive path...", L"输入文件夹或压缩包路径..."), lg::InputSize::Small);
        PathInput->Width(120.0f).Grow(1).Visible(false);
        PathInput->OnSubmit([this]()
        {
            const std::wstring Target = PathInput->Text();
            SetPathEditMode(false);
            if (!Target.empty())
            {
                NavigateToPath(Target, true);
            }
        });
        PathInput->OnFocused([this](bool Focused)
        {
            if (!Focused && EditingPath)
            {
                EditBlurTick = ::GetTickCount64();
                SetPathEditMode(false);
            }
        });

        PathEditBtn = &NavRow->Add<lg::Button>(L"", lg::GlassSize::Small);
        PathEditBtn->Icon(lg::Icon::Pencil, false).Quiet(true)
            .ToolTip(lgx::Loc(L"Edit path (Ctrl+L)", L"编辑路径 (Ctrl+L)"))
            .OnClick([this]()
            {
                App->SetActivePane(PaneIndex);
                if (!EditingPath && (::GetTickCount64() - EditBlurTick < 260))
                {
                    return;
                }
                SetPathEditMode(!EditingPath);
            });

        // Drag hint banner (hidden unless dragging files over)
        DragHint = &Root->Add<lg::Label>(
            lgx::Loc(L"Drop files here to open archive, copy, or add to current archive",
                     L"拖放到此处以打开压缩包、复制文件或添加到当前压缩包"),
            lg::TextRole::CaptionStrong);
        DragHint->Tone(lg::LabelTone::Accent).Visible(false);

        // File table inside frosted DropCard + ContextArea (concentric with DataGrid's 18 DIP + 0.5 stroke radius at 6 DIP padding)
        auto& GridCard = Root->Add<FileDropCard>();
        GridCard.Radius(24.5f).Grow(1).Padding(6.0f);
        GridCard.OnDrop = [this](std::vector<std::wstring> Paths) { HandleDroppedFiles(Paths); };
        GridCard.OnDragState = [this](bool Over)
        {
            if (DragHint)
            {
                if (Over)
                {
                    if (IsArchive)
                    {
                        DragHint->Text(lgx::Loc(L"Drop files here to add into current archive", L"松手以将文件添加到当前压缩包内"));
                    }
                    else if (!IsDrives)
                    {
                        DragHint->Text(lgx::Loc(L"Drop files here to copy into current directory", L"松手以将文件添加到当前列表目录"));
                    }
                    else
                    {
                        DragHint->Text(lgx::Loc(L"Drop an archive here to open it", L"松手以打开压缩包或进入目录"));
                    }
                }
                DragHint->Visible(Over);
            }
        };

        GridArea = &GridCard.Add<lg::ContextArea>();
        GridArea->Grow(1);
        PopulateContextMenu();
        GridArea->OnOpening([this](lg::Point)
        {
            App->SetActivePane(PaneIndex);
            return true;
        });

        Grid = &GridArea->Add<lg::DataGrid>();
        Grid->Grow(1).RowHeight(34.0f);

        std::vector<lg::GridColumn> Cols;
        {
            lg::GridColumn C;
            C.title = std::wstring(lgx::Loc(L"Name", L"名称"));
            C.width = 320.0f;
            C.grow = 2.0f;
            C.kind = lg::GridKind::Custom;
            C.sortable = true;
            Cols.push_back(std::move(C));
        }
        {
            lg::GridColumn C;
            C.title = std::wstring(lgx::Loc(L"Size", L"大小"));
            C.width = 112.0f;
            C.align = lg::Align::Trailing;
            C.sortable = true;
            Cols.push_back(std::move(C));
        }
        {
            lg::GridColumn C;
            C.title = std::wstring(lgx::Loc(L"Packed", L"压缩后"));
            C.width = 112.0f;
            C.align = lg::Align::Trailing;
            C.sortable = true;
            Cols.push_back(std::move(C));
        }
        {
            lg::GridColumn C;
            C.title = std::wstring(lgx::Loc(L"Modified", L"修改时间"));
            C.width = 150.0f;
            C.sortable = true;
            Cols.push_back(std::move(C));
        }
        {
            lg::GridColumn C;
            C.title = std::wstring(lgx::Loc(L"Type", L"类型"));
            C.width = 92.0f;
            C.sortable = true;
            Cols.push_back(std::move(C));
        }
        Grid->Columns(std::move(Cols));

        Grid->OnPaintCell([this](lg::Painter& Painter, const lg::Theme& Theme, lg::Rect Rect, int Row, int Col, bool Prepare)
        {
            if (Col != 0 || Row < 0 || Row >= static_cast<int>(FilteredIndices.size()))
            {
                return;
            }
            const FileEntry& Entry = AllItems[static_cast<size_t>(FilteredIndices[static_cast<size_t>(Row)])];

            const bool Dark = lgx::ResolveEffectiveDarkMode(App->Appearance.Theme);
            const bool MultiSel = SelectedFilteredRows.count(Row) > 0;
            lg::Color IconCol = Dark ? lg::Color{ 0.90f, 0.94f, 1.0f, 0.90f } : lg::Color{ 0.14f, 0.18f, 0.26f, 0.88f };
            if (Entry.IsDir || Entry.IsParentDots)
            {
                IconCol = lg::Color::Hex(0xF5A524);
            }
            else if (Entry.IsDrive)
            {
                IconCol = lg::Color::Hex(0x3291FF);
            }
            else if (Entry.Icon == lg::Icon::FileZip)
            {
                IconCol = lg::Color::Hex(0x5B8CFF);
            }

            const float IconSize = 16.0f;
            const lg::Rect IconRect{ Rect.x + 8.0f, Rect.y + (Rect.h - IconSize) * 0.5f, IconSize, IconSize };
            const lg::Color TextCol = MultiSel
                ? lg::Color::Hex(0x3291FF)
                : (Dark ? lg::Color{ 0.96f, 0.97f, 1.0f, 0.96f } : lg::Color{ 0.08f, 0.10f, 0.14f, 0.96f });

            const int Weight = (Entry.IsDir || Entry.IsDrive || MultiSel) ? 500 : 400;
            auto& Slot = NameRunSlots[static_cast<size_t>(Row) % NameRunSlots.size()];
            if (Slot.Row != Row || Slot.Weight != Weight || Slot.Text != Entry.Name)
            {
                Slot.Row = Row;
                Slot.Weight = Weight;
                Slot.Text = Entry.Name;
                Slot.Run.Set(Slot.Text, 13.5f, Weight);
            }
            const lg::Size Sz = Slot.Run.Size();
            const lg::Point TextOrigin{ IconRect.Right() + 8.0f, Rect.y + (Rect.h - Sz.h) * 0.5f };

            if (Prepare)
            {
                Slot.Run.Prepare(Painter, TextOrigin, TextCol);
                return;
            }

            lg::DrawIcon(Painter, Entry.Icon, IconRect, IconCol);
            Slot.Run.Draw(Painter, TextOrigin, TextCol);
            (void)Theme;
        });

        Grid->OnCellClick([this](int Row, int)
        {
            App->SetActivePane(PaneIndex);
            HandleRowClick(Row);
        });

        Grid->OnSelect([this](int Row, int)
        {
            App->SetActivePane(PaneIndex);
            const bool MouseDown = (::GetKeyState(VK_LBUTTON) & 0x8000) != 0;
            if (!MouseDown && Row >= 0 && Row < static_cast<int>(FilteredIndices.size()))
            {
                const bool Shift = (::GetKeyState(VK_SHIFT) & 0x8000) != 0;
                if (Shift && AnchorRow >= 0)
                {
                    for (int Old : SelectedFilteredRows)
                    {
                        Grid->Highlight(Old, false);
                    }
                    SelectedFilteredRows.clear();
                    const int Lo = std::min(AnchorRow, Row);
                    const int Hi = std::max(AnchorRow, Row);
                    for (int r = Lo; r <= Hi; ++r)
                    {
                        SelectedFilteredRows.insert(r);
                        Grid->Highlight(r, true);
                    }
                }
                else
                {
                    for (int Old : SelectedFilteredRows)
                    {
                        Grid->Highlight(Old, false);
                    }
                    SelectedFilteredRows.clear();
                    SelectedFilteredRows.insert(Row);
                    AnchorRow = Row;
                }
            }
            else if (SelectedFilteredRows.empty() && Row >= 0)
            {
                SelectedFilteredRows.insert(Row);
                AnchorRow = Row;
            }
            App->UpdateChrome();
        });

        Grid->OnActivate([this](int Row, int)
        {
            App->SetActivePane(PaneIndex);
            ActivateRow(Row, false);
        });

        Grid->OnRowDrag([this](int Row, int)
        {
            App->SetActivePane(PaneIndex);
            StartDragOut(Row);
        });
    }

    void FilePane::SetPathEditMode(bool Edit)
    {
        EditingPath = Edit;
        if (CrumbSlot)
        {
            CrumbSlot->Visible(!Edit);
        }
        if (Crumb)
        {
            Crumb->Visible(!Edit);
        }
        if (PathInput)
        {
            PathInput->Visible(Edit);
        }
        if (Edit && PathInput)
        {
            PathInput->Text(GetDisplayPath());
            PathInput->Focus();
            PathInput->SelectAll();
        }
        else if (Grid)
        {
            Grid->Focus();
        }
    }

    std::wstring FilePane::GetDisplayPath() const
    {
        if (IsDrives)
        {
            return std::wstring(lgx::Loc(L"Computer", L"此电脑"));
        }
        if (IsArchive && !ArchiveInnerPath.empty())
        {
            return JoinPath(CurrentPath, ArchiveInnerPath);
        }
        return CurrentPath;
    }

    void FilePane::OpenDrives(bool RecordHistory)
    {
        ArchiveStack.clear();
        Folder.Release();
        CurrentArcLib.Free();

        auto* Drives = new CFSDrives();
        Drives->Init(false, false);
        Folder = Drives;
        IsDrives = true;
        IsArchive = false;
        CurrentPath.clear();
        ArchiveInnerPath.clear();
        ArchiveFormat.clear();
        ArchiveHasPassword = false;
        ArchivePassword.Empty();

        if (RecordHistory)
        {
            if (HistoryIndex + 1 < static_cast<int>(History.size()))
            {
                History.resize(static_cast<size_t>(HistoryIndex + 1));
            }
            History.push_back(L"");
            HistoryIndex = static_cast<int>(History.size()) - 1;
        }
        Reload();
    }

    void FilePane::NavigateToPath(const std::wstring& RawPath, bool RecordHistory)
    {
        if (RawPath.empty() || RawPath == L"Computer" || RawPath == L"此电脑")
        {
            OpenDrives(RecordHistory);
            return;
        }

        const DWORD Attrs = ::GetFileAttributesW(RawPath.c_str());
        if (Attrs != INVALID_FILE_ATTRIBUTES && !(Attrs & FILE_ATTRIBUTE_DIRECTORY))
        {
            // Target is a file — try opening it as an archive!
            const std::wstring ParentDir = GetParentFsPath(RawPath);
            if (!ParentDir.empty())
            {
                NavigateToPath(ParentDir, false);
            }
            OpenArchiveFile(RawPath);
            return;
        }

        std::wstring Target = RawPath;
        if (Target.size() == 2 && Target[1] == L':')
        {
            Target.push_back(L'\\');
        }
        if (!Target.empty() && Target.back() != L'\\' && Target.back() != L'/')
        {
            Target.push_back(L'\\');
        }

        auto* Fs = new NFsFolder::CFSFolder();
        CMyComPtr<IFolderFolder> NewFolder = Fs;
        if (FAILED(Fs->Init(us2fs(UString(Target.c_str())))))
        {
            if (App && App->Toast)
            {
                App->Toast->Error(lgx::Loc(L"Cannot open folder", L"无法打开目录"), RawPath);
            }
            return;
        }

        ArchiveStack.clear();
        CurrentArcLib.Free();
        Folder = NewFolder;
        IsDrives = false;
        IsArchive = false;
        CurrentPath = TrimTrailingSlash(Target);
        ArchiveInnerPath.clear();
        ArchiveFormat.clear();
        ArchiveHasPassword = false;
        ArchivePassword.Empty();

        if (RecordHistory)
        {
            if (HistoryIndex + 1 < static_cast<int>(History.size()))
            {
                History.resize(static_cast<size_t>(HistoryIndex + 1));
            }
            if (History.empty() || History.back() != CurrentPath)
            {
                History.push_back(CurrentPath);
                HistoryIndex = static_cast<int>(History.size()) - 1;
            }
        }
        Reload();
    }

    void FilePane::OpenArchiveFile(const std::wstring& FullPath, const std::wstring& ArcFormat, bool AutoTar)
    {
        CAgent::g_DefaultCodePage = ArchiveCodePage;

        CFfpOpen Opener;
        HRESULT Hr = Opener.OpenFileFolderPlugin(
            nullptr,
            us2fs(UString(FullPath.c_str())),
            UString(ArcFormat.c_str()),
            g_HWND);

        if (Hr == E_ABORT)
        {
            return;
        }
        if (FAILED(Hr) || !Opener.Folder)
        {
            if (!AutoTar && App && App->Toast)
            {
                std::wstring Msg = Opener.ErrorMessage.IsEmpty()
                    ? std::wstring(lgx::Loc(L"Cannot open file as archive", L"无法作为压缩包打开该文件"))
                    : std::wstring(Opener.ErrorMessage.Ptr());
                App->Toast->Error(lgx::Loc(L"Open Archive Failed", L"打开压缩包失败"), Msg);
            }
            return;
        }

        ArchiveStackFrame Frame;
        Frame.ParentFolder = Folder;
        Frame.Library.Attach(CurrentArcLib.Detach());
        Frame.ParentPath = CurrentPath;
        Frame.ArchiveFilePath = FullPath;
        Frame.ArchiveFormat = ArchiveFormat;
        Frame.ParentHasPassword = ArchiveHasPassword;
        Frame.ParentPassword = ArchivePassword;
        Frame.ParentWasArchive = IsArchive;
        Frame.ParentWasDrives = IsDrives;
        Frame.AutoOpenedTar = AutoTar;
        ArchiveStack.push_back(std::move(Frame));

        Folder = Opener.Folder;
        CurrentArcLib.Attach(Opener.Library.Detach());
        IsDrives = false;
        IsArchive = true;
        CurrentPath = FullPath;
        ArchiveInnerPath.clear();
        ArchiveFormat = QueryArchiveFormat(Folder);
        ArchiveHasPassword = Opener.Encrypted;
        ArchivePassword = Opener.Password;

        Reload();

        if (!AutoTar && App && App->AutoOpenInnerTar)
        {
            TryAutoOpenInnerTar();
        }
    }

    void FilePane::TryAutoOpenInnerTar()
    {
        if (!IsArchive || !IsSingleStreamArchiveExt(CurrentPath))
        {
            return;
        }
        UInt32 Count = 0;
        if (!Folder || FAILED(Folder->GetNumberOfItems(&Count)) || Count != 1)
        {
            return;
        }
        const std::wstring InnerName = QueryPropString(Folder, 0, kpidName);
        if (InnerName.empty() || QueryPropBool(Folder, 0, kpidIsDir))
        {
            return;
        }
        const std::wstring Lower = ToLower(InnerName);
        if (!Lower.ends_with(L".tar"))
        {
            return;
        }

        // Extract single inner tar to temp and open transparently.
        std::wstring SubDir = CreateTempStagingDir(L"NanaZipTar");
        if (SubDir.empty())
        {
            return;
        }
        if (App)
        {
            App->RegisterTempStagingDir(SubDir);
        }

        const std::vector<UInt32> Indices{ 0 };
        const std::wstring TargetDir = SubDir + L"\\";
        if (SUCCEEDED(RunFolderExtractOp(
                Folder,
                Indices,
                TargetDir,
                false,
                NExtract::NOverwriteMode::kOverwrite,
                ArchiveHasPassword,
                ArchivePassword,
                lgx::Loc(L"Opening inner TAR...", L"正在打开内层 TAR..."))))
        {
            const std::wstring TarFile = JoinPath(SubDir, InnerName);
            if (::GetFileAttributesW(TarFile.c_str()) != INVALID_FILE_ATTRIBUTES)
            {
                OpenArchiveFile(TarFile, L"tar", true);
                if (!ArchiveStack.empty())
                {
                    ArchiveStack.back().TempExtractedFile = TarFile;
                }
            }
        }
    }

    void FilePane::ChangeCodePage(UINT Cp)
    {
        ArchiveCodePage = Cp;
        CAgent::g_DefaultCodePage = Cp;
        if (!IsArchive || ArchiveStack.empty())
        {
            return;
        }
        const std::wstring ArcPath = CurrentPath;
        // Close current archive level and reopen with new code page.
        ArchiveStackFrame Top = std::move(ArchiveStack.back());
        ArchiveStack.pop_back();
        Folder = Top.ParentFolder;
        CurrentArcLib.Attach(Top.Library.Detach());
        CurrentPath = Top.ParentPath;
        ArchiveFormat = Top.ArchiveFormat;
        ArchiveHasPassword = Top.ParentHasPassword;
        ArchivePassword = Top.ParentPassword;
        IsArchive = Top.ParentWasArchive;
        IsDrives = Top.ParentWasDrives;
        OpenArchiveFile(ArcPath);
    }

    void FilePane::Reload()
    {
        AllItems.clear();
        SelectedFilteredRows.clear();
        AnchorRow = -1;

        if (!Folder)
        {
            RefreshTable();
            RebuildBreadcrumb();
            App->UpdateChrome();
            return;
        }

        Folder->LoadItems();

        if (!IsDrives && App && App->FmSettings.ShowDots)
        {
            FileEntry Dots;
            Dots.IsParentDots = true;
            Dots.IsDir = true;
            Dots.Name = L"..";
            Dots.Icon = lg::Icon::ArrowUp02;
            Dots.TypeLabel = std::wstring(lgx::Loc(L"Parent", L"上级"));
            AllItems.push_back(std::move(Dots));
        }

        UInt32 Count = 0;
        if (SUCCEEDED(Folder->GetNumberOfItems(&Count)))
        {
            AllItems.reserve(AllItems.size() + Count);
            for (UInt32 i = 0; i < Count; ++i)
            {
                FileEntry E;
                E.RealIndex = i;
                E.Name = QueryPropString(Folder, i, kpidName);
                if (E.Name.empty())
                {
                    continue;
                }
                E.IsDrive = IsDrives;
                E.IsDir = IsDrives || QueryPropBool(Folder, i, kpidIsDir);
                if (IsDrives)
                {
                    const std::wstring Vol = QueryPropString(Folder, i, kpidVolumeName);
                    if (!Vol.empty())
                    {
                        E.TypeLabel = Vol;
                    }
                    else
                    {
                        E.TypeLabel = std::wstring(lgx::Loc(L"Drive", L"驱动器"));
                    }
                    E.HasSize = QueryPropUInt64(Folder, i, kpidTotalSize, E.Size);
                    E.HasPacked = QueryPropUInt64(Folder, i, kpidFreeSpace, E.PackedSize);
                }
                else
                {
                    E.HasSize = !E.IsDir && QueryPropUInt64(Folder, i, kpidSize, E.Size);
                    E.HasPacked = IsArchive && !E.IsDir && QueryPropUInt64(Folder, i, kpidPackSize, E.PackedSize);
                    E.HasMTime = QueryPropFileTime(Folder, i, kpidMTime, E.MTime);
                    if (E.IsDir)
                    {
                        E.TypeLabel = std::wstring(lgx::Loc(L"Folder", L"文件夹"));
                    }
                    else
                    {
                        const size_t Dot = E.Name.find_last_of(L'.');
                        if (Dot != std::wstring::npos && Dot + 1 < E.Name.size())
                        {
                            E.TypeLabel = E.Name.substr(Dot + 1);
                            for (auto& Ch : E.TypeLabel)
                            {
                                Ch = static_cast<wchar_t>(std::towupper(Ch));
                            }
                        }
                        else
                        {
                            E.TypeLabel = std::wstring(lgx::Loc(L"File", L"文件"));
                        }
                    }
                }
                E.Icon = lgx::IconForItem(E.Name, E.IsDir, E.IsDrive);
                AllItems.push_back(std::move(E));
            }
        }

        RefreshTable();
        RebuildBreadcrumb();
        App->UpdateChrome();
    }

    void FilePane::RefreshTable()
    {
        FilteredIndices.clear();
        const std::wstring QueryLower = ToLower(FilterQuery);

        for (int i = 0; i < static_cast<int>(AllItems.size()); ++i)
        {
            const FileEntry& E = AllItems[static_cast<size_t>(i)];
            if (!QueryLower.empty() && !E.IsParentDots)
            {
                if (ToLower(E.Name).find(QueryLower) == std::wstring::npos)
                {
                    continue;
                }
            }
            FilteredIndices.push_back(i);
        }

        std::stable_sort(FilteredIndices.begin(), FilteredIndices.end(), [&](int a, int b)
        {
            const FileEntry& A = AllItems[static_cast<size_t>(a)];
            const FileEntry& B = AllItems[static_cast<size_t>(b)];
            if (A.IsParentDots != B.IsParentDots)
            {
                return A.IsParentDots;
            }
            if (A.IsDir != B.IsDir)
            {
                return A.IsDir;
            }
            int Cmp = 0;
            switch (SortColumn)
            {
            case 1:
                Cmp = (A.Size < B.Size) ? -1 : (A.Size > B.Size ? 1 : 0);
                break;
            case 2:
                Cmp = (A.PackedSize < B.PackedSize) ? -1 : (A.PackedSize > B.PackedSize ? 1 : 0);
                break;
            case 3:
                Cmp = ::CompareFileTime(&A.MTime, &B.MTime);
                break;
            case 4:
                Cmp = _wcsicmp(A.TypeLabel.c_str(), B.TypeLabel.c_str());
                break;
            default:
                Cmp = _wcsicmp(A.Name.c_str(), B.Name.c_str());
                break;
            }
            if (Cmp == 0)
            {
                Cmp = _wcsicmp(A.Name.c_str(), B.Name.c_str());
            }
            return SortAscending ? (Cmp < 0) : (Cmp > 0);
        });

        const bool HumanSizes = App && App->FmSettings.ShowFileSizeUnits;
        std::vector<lg::GridRow> Rows;
        Rows.reserve(FilteredIndices.size());
        for (int Idx : FilteredIndices)
        {
            const FileEntry& E = AllItems[static_cast<size_t>(Idx)];
            lg::GridRow R(5);
            R[0] = E.Name;
            R[1] = E.HasSize ? lgx::FormatBytes(E.Size, HumanSizes) : L"";
            R[2] = E.HasPacked ? lgx::FormatBytes(E.PackedSize, HumanSizes) : (IsDrives && E.HasPacked ? lgx::FormatBytes(E.PackedSize, true) : L"");
            R[3] = E.HasMTime ? lgx::FormatFileTimeLocal(E.MTime) : L"";
            R[4] = E.TypeLabel;
            Rows.push_back(std::move(R));
        }

        SelectedFilteredRows.clear();
        AnchorRow = -1;
        for (auto& S : NameRunSlots)
        {
            S.Row = -1;
        }
        Grid->Rows(std::move(Rows));
    }

    void FilePane::RebuildBreadcrumb()
    {
        if (!NavRow || !CrumbSlot)
        {
            return;
        }
        CrumbSlot->Clear();
        Crumb = &CrumbSlot->Add<lg::Breadcrumb>();
        Crumb->Icon(lg::Icon::Laptop).MaxItems(6).Grow(1);
        Crumb->Visible(!EditingPath);
        CrumbSlot->Visible(!EditingPath);

        Crumb->Item(lgx::Loc(L"Computer", L"此电脑"), [this]()
        {
            App->SetActivePane(PaneIndex);
            OpenDrives(true);
        });

        if (!IsDrives && !CurrentPath.empty())
        {
            std::wstring Full = CurrentPath;
            std::wstring Accum;
            size_t Pos = 0;
            while (Pos < Full.size())
            {
                const size_t Next = Full.find_first_of(L"\\/", Pos);
                const std::wstring Part = (Next == std::wstring::npos) ? Full.substr(Pos) : Full.substr(Pos, Next - Pos);
                if (!Part.empty())
                {
                    if (Accum.empty())
                    {
                        Accum = Part;
                        if (Accum.size() == 2 && Accum[1] == L':')
                        {
                            Accum.push_back(L'\\');
                        }
                    }
                    else
                    {
                        Accum = JoinPath(Accum, Part);
                    }
                    const std::wstring Target = Accum;
                    Crumb->Item(Part, [this, Target]()
                    {
                        App->SetActivePane(PaneIndex);
                        NavigateToPath(Target, true);
                    });
                }
                if (Next == std::wstring::npos)
                {
                    break;
                }
                Pos = Next + 1;
            }
        }

        if (IsArchive && !ArchiveInnerPath.empty())
        {
            std::wstring Inner = ArchiveInnerPath;
            size_t Pos = 0;
            while (Pos < Inner.size())
            {
                const size_t Next = Inner.find_first_of(L"\\/", Pos);
                const std::wstring Part = (Next == std::wstring::npos) ? Inner.substr(Pos) : Inner.substr(Pos, Next - Pos);
                if (!Part.empty())
                {
                    Crumb->Item(Part, []() {});
                }
                if (Next == std::wstring::npos)
                {
                    break;
                }
                Pos = Next + 1;
            }
        }
    }

    void FilePane::HandleRowClick(int FilteredRow)
    {
        if (FilteredRow < 0 || FilteredRow >= static_cast<int>(FilteredIndices.size()))
        {
            return;
        }
        const bool Ctrl = (::GetKeyState(VK_CONTROL) & 0x8000) != 0;
        const bool Shift = (::GetKeyState(VK_SHIFT) & 0x8000) != 0;

        if (Shift && AnchorRow >= 0)
        {
            if (!Ctrl)
            {
                for (int Old : SelectedFilteredRows)
                {
                    Grid->Highlight(Old, false);
                }
                SelectedFilteredRows.clear();
            }
            const int Lo = std::min(AnchorRow, FilteredRow);
            const int Hi = std::max(AnchorRow, FilteredRow);
            for (int r = Lo; r <= Hi; ++r)
            {
                SelectedFilteredRows.insert(r);
                Grid->Highlight(r, true);
            }
        }
        else if (Ctrl)
        {
            if (SelectedFilteredRows.count(FilteredRow))
            {
                SelectedFilteredRows.erase(FilteredRow);
                Grid->Highlight(FilteredRow, false);
            }
            else
            {
                SelectedFilteredRows.insert(FilteredRow);
                Grid->Highlight(FilteredRow, true);
            }
            AnchorRow = FilteredRow;
        }
        else
        {
            for (int Old : SelectedFilteredRows)
            {
                Grid->Highlight(Old, false);
            }
            SelectedFilteredRows.clear();
            SelectedFilteredRows.insert(FilteredRow);
            AnchorRow = FilteredRow;
        }
        App->UpdateChrome();
    }

    void FilePane::SelectAll()
    {
        SelectedFilteredRows.clear();
        for (int r = 0; r < static_cast<int>(FilteredIndices.size()); ++r)
        {
            const FileEntry& E = AllItems[static_cast<size_t>(FilteredIndices[static_cast<size_t>(r)])];
            if (!E.IsParentDots)
            {
                SelectedFilteredRows.insert(r);
                Grid->Highlight(r, true);
            }
        }
        App->UpdateChrome();
    }

    void FilePane::ClearSelection()
    {
        for (int Old : SelectedFilteredRows)
        {
            Grid->Highlight(Old, false);
        }
        SelectedFilteredRows.clear();
        App->UpdateChrome();
    }

    void FilePane::ReleaseContents()
    {
        ArchiveStack.clear();
        Folder.Release();
        CurrentArcLib.Free();
        AllItems.clear();
        AllItems.shrink_to_fit();
        FilteredIndices.clear();
        FilteredIndices.shrink_to_fit();
        SelectedFilteredRows.clear();
        AnchorRow = -1;
        for (auto& S : NameRunSlots)
        {
            S.Row = -1;
            S.Text.clear();
            S.Text.shrink_to_fit();
            S.Run = lg::TextRun{};
        }
        if (Grid)
        {
            Grid->Rows({});
        }
    }

    std::vector<const FileEntry*> FilePane::GetSelectedEntries() const
    {
        std::vector<const FileEntry*> Out;
        for (int r : SelectedFilteredRows)
        {
            if (r >= 0 && r < static_cast<int>(FilteredIndices.size()))
            {
                const FileEntry& E = AllItems[static_cast<size_t>(FilteredIndices[static_cast<size_t>(r)])];
                if (!E.IsParentDots)
                {
                    Out.push_back(&E);
                }
            }
        }
        if (Out.empty() && Grid)
        {
            const int Cur = Grid->Selected();
            if (Cur >= 0 && Cur < static_cast<int>(FilteredIndices.size()))
            {
                const FileEntry& E = AllItems[static_cast<size_t>(FilteredIndices[static_cast<size_t>(Cur)])];
                if (!E.IsParentDots)
                {
                    Out.push_back(&E);
                }
            }
        }
        return Out;
    }

    std::vector<UInt32> FilePane::GetSelectedRealIndices() const
    {
        std::vector<UInt32> Indices;
        for (const FileEntry* E : GetSelectedEntries())
        {
            if (E->RealIndex != static_cast<UInt32>(-1))
            {
                Indices.push_back(E->RealIndex);
            }
        }
        return Indices;
    }

    void FilePane::ActivateRow(int FilteredRow, bool ForceAsArchive)
    {
        if (FilteredRow < 0 || FilteredRow >= static_cast<int>(FilteredIndices.size()))
        {
            return;
        }
        const FileEntry Entry = AllItems[static_cast<size_t>(FilteredIndices[static_cast<size_t>(FilteredRow)])];
        if (Entry.IsParentDots)
        {
            GoUp();
            return;
        }

        if (Entry.IsDrive)
        {
            NavigateToPath(Entry.Name, true);
            return;
        }

        if (Entry.IsDir)
        {
            if (!IsArchive)
            {
                NavigateToPath(JoinPath(CurrentPath, Entry.Name), true);
            }
            else if (Folder)
            {
                CMyComPtr<IFolderFolder> Sub;
                if (SUCCEEDED(Folder->BindToFolder(Entry.RealIndex, &Sub)) && Sub)
                {
                    Folder = Sub;
                    ArchiveInnerPath = ArchiveInnerPath.empty()
                        ? Entry.Name
                        : JoinPath(ArchiveInnerPath, Entry.Name);
                    Reload();
                }
            }
            return;
        }

        // File item
        if (!IsArchive)
        {
            const std::wstring FullPath = JoinPath(CurrentPath, Entry.Name);
            if (ForceAsArchive || IsKnownArchiveExt(Entry.Name))
            {
                OpenArchiveFile(FullPath);
            }
            else
            {
                ::ShellExecuteW(g_HWND, L"open", FullPath.c_str(), nullptr, CurrentPath.c_str(), SW_SHOWNORMAL);
            }
        }
        else
        {
            ExtractAndLaunchTemp(Entry);
        }
    }

    void FilePane::ExtractAndLaunchTemp(const FileEntry& Entry)
    {
        if (!Folder || Entry.RealIndex == static_cast<UInt32>(-1))
        {
            return;
        }
        std::wstring SubDir = CreateTempStagingDir(L"NanaZipOpen");
        if (SubDir.empty())
        {
            return;
        }
        if (App)
        {
            App->RegisterTempStagingDir(SubDir);
        }

        const std::vector<UInt32> Indices{ Entry.RealIndex };
        const std::wstring OutDir = SubDir + L"\\";
        if (SUCCEEDED(RunFolderExtractOp(
                Folder,
                Indices,
                OutDir,
                false,
                NExtract::NOverwriteMode::kOverwrite,
                ArchiveHasPassword,
                ArchivePassword,
                lgx::Loc(L"Extracting...", L"正在解压..."))))
        {
            const std::wstring Extracted = JoinPath(SubDir, Get_Correct_FsFile_Name(UString(Entry.Name.c_str())).Ptr());
            if (IsKnownArchiveExt(Entry.Name))
            {
                OpenArchiveFile(Extracted);
            }
            else
            {
                ::ShellExecuteW(g_HWND, L"open", Extracted.c_str(), nullptr, SubDir.c_str(), SW_SHOWNORMAL);
            }
        }
    }

    void FilePane::StartDragOut(int FilteredRow)
    {
        if (!Folder || IsDrives || FilteredRow < 0 || FilteredRow >= static_cast<int>(FilteredIndices.size()))
        {
            return;
        }
        const FileEntry& Hit = AllItems[static_cast<size_t>(FilteredIndices[static_cast<size_t>(FilteredRow)])];
        if (Hit.IsParentDots || Hit.IsDrive)
        {
            return;
        }

        if (SelectedFilteredRows.count(FilteredRow) == 0)
        {
            for (int Old : SelectedFilteredRows)
            {
                Grid->Highlight(Old, false);
            }
            SelectedFilteredRows.clear();
            SelectedFilteredRows.insert(FilteredRow);
            Grid->Highlight(FilteredRow, true);
            AnchorRow = FilteredRow;
            App->UpdateChrome();
        }

        const auto Selected = GetSelectedEntries();
        const auto Indices = GetSelectedRealIndices();
        if (Selected.empty())
        {
            return;
        }

        std::wstring TempDir;
        std::wstring DirPrefix;
        if (IsArchive)
        {
            if (Indices.empty())
            {
                return;
            }
            TempDir = CreateTempStagingDir(L"NanaZipDrag");
            if (TempDir.empty())
            {
                return;
            }
            DirPrefix = TempDir + L"\\";
        }
        else
        {
            DirPrefix = CurrentPath;
            if (!DirPrefix.empty() && DirPrefix.back() != L'\\' && DirPrefix.back() != L'/')
            {
                DirPrefix.push_back(L'\\');
            }
        }

        std::vector<std::wstring> DropPaths;
        DropPaths.reserve(Selected.size());
        for (const FileEntry* E : Selected)
        {
            if (IsArchive)
            {
                const UString SafeName = Get_Correct_FsFile_Name(UString(E->Name.c_str()));
                DropPaths.push_back(DirPrefix + SafeName.Ptr());
            }
            else
            {
                DropPaths.push_back(JoinPath(CurrentPath, E->Name));
            }
        }

        HGLOBAL HDrop = BuildHDropHGlobal(DropPaths);
        if (!HDrop)
        {
            if (!TempDir.empty()) RemoveDirectoryTreeQuiet(TempDir);
            return;
        }

        auto* DataObjSpec = new CDragDataObject(HDrop);
        CMyComPtr<IDataObject> DataObj;
        DataObj.Attach(DataObjSpec);

        auto* DropSrcSpec = new CDragDropSource();
        CMyComPtr<IDropSource> DropSrc;
        DropSrc.Attach(DropSrcSpec);
        DropSrcSpec->NeedExtract = IsArchive;
        DropSrcSpec->Folder = Folder;
        DropSrcSpec->Indices = Indices;
        DropSrcSpec->TempDirWithSlash = DirPrefix;
        DropSrcSpec->HasPassword = ArchiveHasPassword;
        DropSrcSpec->Password = ArchivePassword;

        // Release LiquidGlassUI / Win32 mouse capture before entering OLE modal drag loop.
        ::ReleaseCapture();

        const DWORD AllowedEffects = IsArchive
            ? DROPEFFECT_COPY
            : (DROPEFFECT_COPY | DROPEFFECT_MOVE);
        DWORD Effect = DROPEFFECT_NONE;

        App->InternalDragSourcePane = PaneIndex;
        const HRESULT Hr = ::DoDragDrop(DataObj, DropSrc, AllowedEffects, &Effect);
        App->InternalDragSourcePane = -1;

        if (IsArchive)
        {
            if (Hr == DRAGDROP_S_DROP && DropSrcSpec->Extracted && SUCCEEDED(DropSrcSpec->ExtractResult))
            {
                App->RegisterTempStagingDir(TempDir);
            }
            else
            {
                RemoveDirectoryTreeQuiet(TempDir);
            }
        }
        else if (Hr == DRAGDROP_S_DROP && Effect == DROPEFFECT_MOVE)
        {
            Reload();
        }
    }

    void FilePane::GoUp()
    {
        if (IsDrives)
        {
            return;
        }

        if (IsArchive)
        {
            if (!ArchiveInnerPath.empty() && Folder)
            {
                CMyComPtr<IFolderFolder> Parent;
                if (SUCCEEDED(Folder->BindToParentFolder(&Parent)) && Parent)
                {
                    Folder = Parent;
                    const size_t Slash = ArchiveInnerPath.find_last_of(L"\\/");
                    if (Slash == std::wstring::npos)
                    {
                        ArchiveInnerPath.clear();
                    }
                    else
                    {
                        ArchiveInnerPath.resize(Slash);
                    }
                    Reload();
                    return;
                }
            }

            // Pop archive level (and skip auto-opened inner tar level too)
            while (!ArchiveStack.empty())
            {
                ArchiveStackFrame Top = std::move(ArchiveStack.back());
                ArchiveStack.pop_back();
                if (!Top.TempExtractedFile.empty())
                {
                    ::DeleteFileW(Top.TempExtractedFile.c_str());
                }
                Folder = Top.ParentFolder;
                CurrentArcLib.Attach(Top.Library.Detach());
                CurrentPath = Top.ParentPath;
                ArchiveFormat = Top.ArchiveFormat;
                ArchiveHasPassword = Top.ParentHasPassword;
                ArchivePassword = Top.ParentPassword;
                IsArchive = Top.ParentWasArchive;
                IsDrives = Top.ParentWasDrives;
                ArchiveInnerPath.clear();
                if (!Top.AutoOpenedTar)
                {
                    break;
                }
            }
            Reload();
            return;
        }

        const std::wstring ParentPath = GetParentFsPath(CurrentPath);
        if (ParentPath.empty())
        {
            OpenDrives(true);
        }
        else
        {
            NavigateToPath(ParentPath, true);
        }
    }

    void FilePane::GoBack()
    {
        if (HistoryIndex > 0)
        {
            --HistoryIndex;
            NavigateToPath(History[static_cast<size_t>(HistoryIndex)], false);
        }
    }

    void FilePane::GoForward()
    {
        if (HistoryIndex + 1 < static_cast<int>(History.size()))
        {
            ++HistoryIndex;
            NavigateToPath(History[static_cast<size_t>(HistoryIndex)], false);
        }
    }

    void FilePane::HandleDroppedFiles(const std::vector<std::wstring>& Paths)
    {
        if (Paths.empty())
        {
            return;
        }
        // Ignore dropping back onto the exact same pane that started the drag.
        if (App && App->InternalDragSourcePane == PaneIndex)
        {
            return;
        }
        App->SetActivePane(PaneIndex);

        // 文件列表区域处于压缩包内：直接将拖入的文件添加到当前压缩包内
        if (IsArchive && Folder)
        {
            std::wstring ErrMsg;
            const HRESULT Hr = RunFolderUpdateOp(
                Folder,
                FolderUpdateKind::CopyFrom,
                lgx::Loc(L"Adding to archive...", L"正在添加到压缩包..."),
                lgx::Loc(L"Add to Archive Error", L"添加到压缩包失败"),
                ArchiveHasPassword,
                ArchivePassword,
                {},
                0,
                L"",
                Paths,
                false,
                &ErrMsg);
            if (SUCCEEDED(Hr))
            {
                Reload();
                if (App->Toast)
                {
                    App->Toast->Success(
                        lgx::Loc(L"Added to archive", L"已添加到压缩包"),
                        std::to_wstring(Paths.size()) + std::wstring(lgx::Loc(L" item(s)", L" 个项目")));
                }
            }
            else if (Hr != E_ABORT && App->Toast)
            {
                App->Toast->Error(
                    lgx::Loc(L"Cannot add to this archive", L"无法添加到此压缩包"),
                    ErrMsg);
            }
            return;
        }

        // 文件列表区域处于本地目录（非“此电脑”）：将拖入的文件直接添加到（复制到）当前列表目录位置
        if (!IsDrives && !CurrentPath.empty())
        {
            const std::wstring DestClean = TrimTrailingSlash(CurrentPath);
            std::vector<std::wstring> FilteredPaths;
            FilteredPaths.reserve(Paths.size());
            for (const auto& P : Paths)
            {
                // 避免把当前目录自身的文件原样复制覆盖自身；不同目录则全部复制进来
                if (_wcsicmp(TrimTrailingSlash(GetParentFsPath(P)).c_str(), DestClean.c_str()) != 0)
                {
                    FilteredPaths.push_back(P);
                }
            }
            if (FilteredPaths.empty())
            {
                return;
            }

            std::wstring DoubleNullFrom;
            for (const auto& P : FilteredPaths)
            {
                DoubleNullFrom += P;
                DoubleNullFrom.push_back(L'\0');
            }
            DoubleNullFrom.push_back(L'\0');

            std::wstring DoubleNullTo = CurrentPath;
            DoubleNullTo.push_back(L'\0');
            DoubleNullTo.push_back(L'\0');

            SHFILEOPSTRUCTW Op{};
            Op.hwnd = g_HWND;
            Op.wFunc = FO_COPY;
            Op.pFrom = DoubleNullFrom.c_str();
            Op.pTo = DoubleNullTo.c_str();
            Op.fFlags = FOF_ALLOWUNDO;
            if (::SHFileOperationW(&Op) == 0 && !Op.fAnyOperationsAborted)
            {
                Reload();
                if (App->Toast)
                {
                    App->Toast->Success(
                        lgx::Loc(L"Added to folder", L"已添加到当前目录"),
                        std::to_wstring(FilteredPaths.size()) + std::wstring(lgx::Loc(L" item(s)", L" 个项目")));
                }
            }
            return;
        }

        // “此电脑”视图无法直接复制文件：拖入单个压缩包或目录则直接打开
        if (App)
        {
            App->HandleWindowDroppedFiles(Paths);
        }
    }

    void FilePane::PopulateContextMenu()
    {
        auto& Menu = GridArea->Menu();

        Menu.Item(lgx::Loc(L"Open", L"打开"), lg::Icon::FolderInput, [this]()
        {
            if (Grid->Selected() >= 0) ActivateRow(Grid->Selected(), false);
        }, false, L"Enter");

        Menu.Item(lgx::Loc(L"Open Inside (As Archive)", L"作为压缩包打开"), lg::Icon::Archive, [this]()
        {
            if (Grid->Selected() >= 0) ActivateRow(Grid->Selected(), true);
        });

        Menu.Separator();

        Menu.Item(lgx::Loc(L"Extract To...", L"解压到..."), lg::Icon::SquareArrowDown02, [this]()
        {
            App->CmdExtract(true);
        });
        Menu.Item(lgx::Loc(L"Extract Here", L"解压到当前文件夹"), lg::Icon::Download01, [this]()
        {
            App->CmdExtract(false);
        });
        Menu.Item(lgx::Loc(L"Add to Archive...", L"添加到压缩包..."), lg::Icon::FileAdd, [this]()
        {
            App->CmdAdd();
        });
        Menu.Item(lgx::Loc(L"Test Archive", L"测试压缩包"), lg::Icon::CheckmarkSquare02, [this]()
        {
            App->CmdTest();
        });

        Menu.Separator();

        Menu.Item(lgx::Loc(L"Copy", L"复制"), lg::Icon::Copy, [this]()
        {
            App->CmdEditCopy(false);
        }, false, L"Ctrl+C");
        Menu.Item(lgx::Loc(L"Cut", L"剪切"), lg::Icon::Scissor01, [this]()
        {
            App->CmdEditCopy(true);
        }, false, L"Ctrl+X");
        Menu.Item(lgx::Loc(L"Paste", L"粘贴"), lg::Icon::ClipboardPaste, [this]()
        {
            App->CmdEditPaste();
        }, false, L"Ctrl+V");

        Menu.Separator();

        Menu.Item(lgx::Loc(L"Copy To...", L"复制到..."), lg::Icon::FolderInput, [this]()
        {
            App->CmdCopyOrMove(false);
        });
        Menu.Item(lgx::Loc(L"Move To...", L"移动到..."), lg::Icon::FileExport, [this]()
        {
            App->CmdCopyOrMove(true);
        });
        Menu.Item(lgx::Loc(L"Rename", L"重命名"), lg::Icon::CursorText, [this]()
        {
            App->CmdRename();
        }, false, L"F2");
        Menu.Item(lgx::Loc(L"Delete", L"删除"), lg::Icon::Delete02, [this]()
        {
            App->CmdDelete(false);
        }, true, L"Del");

        Menu.Separator();

        Menu.Item(lgx::Loc(L"New Folder", L"新建文件夹"), lg::Icon::AddCircle, [this]()
        {
            App->CmdNewFolder();
        }, false, L"F7");
        Menu.Item(lgx::Loc(L"Calculate SHA-256", L"计算 SHA-256 校验值"), lg::Icon::SecurityCheck, [this]()
        {
            App->CmdCalcHash(L"SHA256");
        });
        Menu.Item(lgx::Loc(L"Properties / Info", L"属性与信息"), lg::Icon::InformationCircle, [this]()
        {
            App->CmdInfo();
        });
        Menu.Item(lgx::Loc(L"Refresh", L"刷新"), lg::Icon::ArrowReloadHorizontal, [this]()
        {
            Reload();
        }, false, L"F5");
    }

    // -------------------------------------------------------------------------
    // LiquidGlassFileManager implementation
    // -------------------------------------------------------------------------

    bool LiquidGlassFileManager::IsTextInputFocused() const
    {
        if (FilterInput && FilterInput->HasFocus())
        {
            return true;
        }
        if (PromptInput && PromptInput->HasFocus())
        {
            return true;
        }
        for (int i = 0; i < 2; ++i)
        {
            if (Panes[i].PathInput && Panes[i].PathInput->HasFocus())
            {
                return true;
            }
            if (Panes[i].Grid && Panes[i].Grid->Editing())
            {
                return true;
            }
        }
        return false;
    }

    void LiquidGlassFileManager::RegisterTempStagingDir(const std::wstring& Dir)
    {
        if (!Dir.empty())
        {
            TempStagingDirs.push_back(Dir);
        }
    }

    void LiquidGlassFileManager::CleanupTempStagingDirs()
    {
        for (const auto& Dir : TempStagingDirs)
        {
            RemoveDirectoryTreeQuiet(Dir);
        }
        TempStagingDirs.clear();
    }

    void LiquidGlassFileManager::SetActivePane(int Index)
    {
        ActivePane = (Index == 1 && DualPane) ? 1 : 0;
        UpdateChrome();
    }

    void LiquidGlassFileManager::EnsureSecondPaneBuilt()
    {
        if (Pane1Built || !Split)
        {
            return;
        }
        Panes[1].Build(*Split, this, 1);
        Pane1Built = true;
    }

    void LiquidGlassFileManager::SetDualPane(bool Enabled)
    {
        DualPane = Enabled;
        if (DualPane)
        {
            EnsureSecondPaneBuilt();
            if (!Panes[1].Folder)
            {
                Panes[1].OpenDrives(true);
            }
        }
        if (ToolBar && ToolbarDualPaneIdx >= 0)
        {
            ToolBar->SetToggle(ToolbarDualPaneIdx, DualPane);
        }
        if (Panes[0].Root)
        {
            Panes[0].Root->Margin({ 0.0f, 0.0f, DualPane ? 8.0f : 0.0f, 0.0f });
        }
        if (Panes[1].Root)
        {
            Panes[1].Root->Margin({ DualPane ? 8.0f : 0.0f, 0.0f, 0.0f, 0.0f });
            Panes[1].Root->Visible(DualPane);
        }
        if (Split)
        {
            Split->Locked(!DualPane);
            Split->MinSizes(DualPane ? 240.0f : 0.0f, DualPane ? 240.0f : 0.0f);
            Split->Ratio(DualPane ? 0.5f : 1.0f);
        }
        if (!DualPane)
        {
            ActivePane = 0;
            if (Pane1Built)
            {
                // 关闭双栏时释放第二栏目录缓存与 COM 对象，回收内存
                Panes[1].ReleaseContents();
            }
        }
        UpdateChrome();
    }

    void LiquidGlassFileManager::ApplyCurrentAppearance()
    {
        if (!Host)
        {
            return;
        }
        lgx::ApplyAppearance(*Host, Win, &Appearance);
        const bool Dark = lgx::ResolveEffectiveDarkMode(Appearance.Theme);
        if (ThemeToggleBtn)
        {
            ThemeToggleBtn->Icon(Dark ? lg::Icon::Sun03 : lg::Icon::Moon, false);
        }
        UpdateChrome();
    }

    void LiquidGlassFileManager::RebuildToolbar()
    {
        if (!ToolbarSlot)
        {
            return;
        }
        ToolbarSlot->Clear();
        ToolBar = &ToolbarSlot->Add<lg::Toolbar>();
        const bool IconsOnly = Appearance.ToolbarIconsOnly;
        auto Lbl = [IconsOnly](std::wstring_view En, std::wstring_view Zh) -> std::wstring_view
        {
            return IconsOnly ? std::wstring_view{} : lgx::Loc(En, Zh);
        };

        ToolBar->Button(lg::Icon::FileAdd, Lbl(L"Add", L"添加"), [this]() { CmdAdd(); }, lgx::Loc(L"Add to Archive", L"添加到压缩包"));
        ToolBar->Button(lg::Icon::SquareArrowDown02, Lbl(L"Extract", L"解压"), [this]() { CmdExtract(true); }, lgx::Loc(L"Extract Archive", L"解压文件"));
        ToolBar->Button(lg::Icon::CheckmarkSquare02, Lbl(L"Test", L"测试"), [this]() { CmdTest(); }, lgx::Loc(L"Test Archive Integrity", L"测试压缩包完整性"));
        ToolBar->Separator();
        ToolBar->Button(lg::Icon::Copy, Lbl(L"Copy", L"复制"), [this]() { CmdCopyOrMove(false); }, lgx::Loc(L"Copy To...", L"复制到..."));
        ToolBar->Button(lg::Icon::Scissor01, Lbl(L"Move", L"移动"), [this]() { CmdCopyOrMove(true); }, lgx::Loc(L"Move To...", L"移动到..."));
        ToolBar->Button(lg::Icon::Delete02, Lbl(L"Delete", L"删除"), [this]() { CmdDelete(false); }, lgx::Loc(L"Delete", L"删除"));
        ToolBar->Button(lg::Icon::AddCircle, Lbl(L"New Folder", L"新建"), [this]() { CmdNewFolder(); }, lgx::Loc(L"New Folder", L"新建文件夹"));
        ToolBar->Button(lg::Icon::InformationCircle, Lbl(L"Info", L"属性"), [this]() { CmdInfo(); }, lgx::Loc(L"Properties / Info", L"属性与信息"));
        ToolBar->Separator();
        ToolbarDualPaneIdx = ToolBar->Toggle(lg::Icon::Layout2Column, Lbl(L"Dual Pane", L"双栏"), DualPane, [this](bool On)
        {
            SetDualPane(On);
        }, lgx::Loc(L"Toggle Dual-Pane Mode (F9)", L"切换双栏视图 (F9)"));
        ToolBar->Button(lg::Icon::LockPassword, Lbl(L"Vault", L"密码库"), [this]() { CmdOpenVault(); }, lgx::Loc(L"Password Vault", L"密码保险库"));
        ToolBar->Button(lg::Icon::Settings02, Lbl(L"Settings", L"设置"), [this]() { CmdOpenSettings(); }, lgx::Loc(L"Settings", L"设置"));
        ToolBar->Button(lg::Icon::HelpCircle, Lbl(L"About", L"关于"), [this]() { CmdOpenAbout(); }, lgx::Loc(L"About", L"关于"));
    }

    void LiquidGlassFileManager::UpdateChrome()
    {
        auto& P = CurrentPane();
        const std::wstring Path = P.GetDisplayPath();
        const std::wstring Title = Path.empty()
            ? L"PrismZip"
            : (L"PrismZip — " + Path);
        if (Frame)
        {
            Frame->Title(Title);
        }
        if (Win)
        {
            Win->Title(Title);
        }

        if (CodePageSel)
        {
            CodePageSel->Visible(P.IsArchive);
            if (P.IsArchive)
            {
                const std::wstring CpVal = std::to_wstring(P.ArchiveCodePage);
                if (CodePageSel->Value() != CpVal)
                {
                    CodePageSel->Value(CpVal);
                }
            }
        }

        if (Status && StatusItemsIdx >= 0)
        {
            size_t RealItemCount = 0;
            for (int Idx : P.FilteredIndices)
            {
                if (!P.AllItems[static_cast<size_t>(Idx)].IsParentDots)
                {
                    ++RealItemCount;
                }
            }
            const auto Selected = P.GetSelectedEntries();
            uint64_t TotalBytes = 0;
            for (const FileEntry* E : Selected)
            {
                TotalBytes += E->Size;
            }
            std::wstring Summary = std::to_wstring(RealItemCount) +
                                   std::wstring(lgx::Loc(L" items", L" 个项目"));
            if (!Selected.empty())
            {
                Summary += L"  ·  " + std::to_wstring(Selected.size()) +
                           std::wstring(lgx::Loc(L" selected", L" 项已选")) +
                           L" (" + lgx::FormatBytes(TotalBytes, FmSettings.ShowFileSizeUnits) + L")";
            }
            Status->Text(StatusItemsIdx, Summary);
        }

        if (Status && StatusFormatIdx >= 0)
        {
            if (P.IsArchive)
            {
                Status->Text(StatusFormatIdx, P.ArchiveFormat.empty() ? L"Archive" : P.ArchiveFormat);
            }
            else
            {
                Status->Text(StatusFormatIdx, lgx::Loc(L"File System", L"本地文件系统"));
            }
        }

        if (Status && StatusThemeIdx >= 0)
        {
            const wchar_t* BgName = L"MeshGradient";
            switch (Appearance.Backdrop)
            {
            case lgx::BackdropMode::Saplings: BgName = L"Saplings"; break;
            case lgx::BackdropMode::CustomImage: BgName = L"Image"; break;
            case lgx::BackdropMode::Solid: BgName = L"Solid"; break;
            default: BgName = L"MeshGradient"; break;
            }
            Status->Text(StatusThemeIdx, BgName);
        }
    }

    void LiquidGlassFileManager::ShowPrompt(
        std::wstring_view Title,
        std::wstring_view Description,
        std::wstring_view InitialValue,
        std::function<void(const std::wstring&)> OnConfirm)
    {
        if (!PromptDialog || !PromptInput || !PromptDesc)
        {
            return;
        }
        PromptConfirmFn = std::move(OnConfirm);
        PromptDialog->Title(Title);
        PromptDesc->Text(Description);
        PromptInput->Text(InitialValue);
        PromptDialog->InitialFocus(*PromptInput);
        PromptDialog->Open();
    }

    void LiquidGlassFileManager::ShowConfirm(
        std::wstring_view Title,
        std::wstring_view Message,
        std::function<void()> OnConfirm)
    {
        if (!ConfirmDialog || !ConfirmText)
        {
            return;
        }
        ConfirmFn = std::move(OnConfirm);
        ConfirmDialog->Title(Title);
        ConfirmText->Text(Message);
        ConfirmDialog->Open();
    }

    void LiquidGlassFileManager::HandleWindowDroppedFiles(const std::vector<std::wstring>& Paths)
    {
        if (Paths.empty() || InternalDragSourcePane >= 0)
        {
            return;
        }
        auto& P = CurrentPane();
        if (Paths.size() == 1)
        {
            const DWORD Attrs = ::GetFileAttributesW(Paths[0].c_str());
            if (Attrs != INVALID_FILE_ATTRIBUTES && (Attrs & FILE_ATTRIBUTE_DIRECTORY))
            {
                P.NavigateToPath(Paths[0], true);
                return;
            }
            if (IsKnownArchiveExt(Paths[0]))
            {
                P.OpenArchiveFile(Paths[0]);
                return;
            }
        }

        // 拖入到文件列表以外区域（标题栏/工具栏/状态栏等）：非单一压缩包/目录时打开“添加到压缩包”窗口
        UStringVector Names;
        for (const auto& Item : Paths)
        {
            Names.Add(UString(Item.c_str()));
        }
        std::wstring TargetDir = (!P.IsArchive && !P.IsDrives && !P.CurrentPath.empty())
            ? P.CurrentPath
            : GetParentFsPath(Paths[0]);
        if (!TargetDir.empty() && TargetDir.back() != L'\\' && TargetDir.back() != L'/')
        {
            TargetDir.push_back(L'\\');
        }
        const size_t Slash = Paths[0].find_last_of(L"\\/");
        const std::wstring BaseName = (Slash == std::wstring::npos) ? L"Archive" : Paths[0].substr(Slash + 1);
        CompressFiles(UString(TargetDir.c_str()), UString(BaseName.c_str()), UString(), true, Names, false, true, false);
    }

    void LiquidGlassFileManager::CmdAdd()
    {
        auto& P = CurrentPane();
        if (P.IsDrives)
        {
            return;
        }
        const auto Selected = P.GetSelectedEntries();
        if (Selected.empty())
        {
            Toast->Info(lgx::Loc(L"Nothing selected", L"未选择文件"),
                        lgx::Loc(L"Select one or more files to compress.", L"请先选择要压缩的文件或文件夹。"));
            return;
        }

        UStringVector Names;
        for (const FileEntry* E : Selected)
        {
            Names.Add(UString(JoinPath(P.CurrentPath, E->Name).c_str()));
        }

        std::wstring Dir = P.CurrentPath;
        if (!Dir.empty() && Dir.back() != L'\\')
        {
            Dir.push_back(L'\\');
        }
        std::wstring DefaultArcName = (Selected.size() == 1)
            ? Selected[0]->Name
            : std::filesystem::path(P.CurrentPath).filename().wstring();
        if (DefaultArcName.empty())
        {
            DefaultArcName = L"Archive";
        }

        CompressFiles(
            UString(Dir.c_str()),
            UString(DefaultArcName.c_str()),
            UString(),
            true,
            Names,
            false,
            true,
            false);
    }

    void LiquidGlassFileManager::CmdExtract(bool ShowDialog)
    {
        auto& P = CurrentPane();
        if (!P.IsArchive)
        {
            const auto Selected = P.GetSelectedEntries();
            if (Selected.empty())
            {
                Toast->Info(lgx::Loc(L"Select an archive", L"请选择压缩包"),
                            lgx::Loc(L"Select one or more archives to extract.", L"请先选择一个或多个压缩包文件。"));
                return;
            }
            UStringVector ArcPaths;
            for (const FileEntry* E : Selected)
            {
                ArcPaths.Add(UString(JoinPath(P.CurrentPath, E->Name).c_str()));
            }
            std::wstring OutDir = DualPane && !OppositePane().IsArchive && !OppositePane().IsDrives
                ? OppositePane().CurrentPath
                : P.CurrentPath;
            if (!OutDir.empty() && OutDir.back() != L'\\')
            {
                OutDir.push_back(L'\\');
            }
            ExtractArchives(ArcPaths, UString(OutDir.c_str()), ShowDialog, true, 0);
            return;
        }

        // Inside an open archive: extract selected (or all) items via IFolderOperations::CopyTo.
        CmdCopyOrMove(false);
    }

    void LiquidGlassFileManager::CmdTest()
    {
        auto& P = CurrentPane();
        UStringVector ArcPaths;
        if (P.IsArchive)
        {
            ArcPaths.Add(UString(P.CurrentPath.c_str()));
        }
        else
        {
            for (const FileEntry* E : P.GetSelectedEntries())
            {
                ArcPaths.Add(UString(JoinPath(P.CurrentPath, E->Name).c_str()));
            }
        }
        if (ArcPaths.IsEmpty())
        {
            Toast->Info(lgx::Loc(L"Nothing to test", L"无可测试项"),
                        lgx::Loc(L"Select an archive first.", L"请先选择一个压缩包。"));
            return;
        }
        TestArchives(ArcPaths, false);
    }

    void LiquidGlassFileManager::CmdCopyOrMove(bool Move)
    {
        auto& P = CurrentPane();
        if (!P.Folder || P.IsDrives)
        {
            return;
        }
        auto Indices = P.GetSelectedRealIndices();
        if (Indices.empty() && P.IsArchive)
        {
            // When inside an archive with nothing selected, extract all entries.
            for (const auto& E : P.AllItems)
            {
                if (!E.IsParentDots && E.RealIndex != static_cast<UInt32>(-1))
                {
                    Indices.push_back(E.RealIndex);
                }
            }
        }
        if (Indices.empty())
        {
            return;
        }

        std::wstring InitialDest = DualPane && !OppositePane().IsArchive && !OppositePane().IsDrives
            ? OppositePane().CurrentPath
            : GetParentFsPath(P.CurrentPath);

        CCopyDialog Dlg;
        Dlg.Title = Move
            ? UString(lgx::Loc(L"Move To", L"移动到").data())
            : UString(P.IsArchive ? lgx::Loc(L"Extract To", L"解压到").data() : lgx::Loc(L"Copy To", L"复制到").data());
        Dlg.Static = UString((std::to_wstring(Indices.size()) + std::wstring(lgx::Loc(L" item(s)", L" 个项目"))).c_str());
        Dlg.Value = UString(InitialDest.c_str());
        if (Dlg.Create(g_HWND) != IDOK || Dlg.Value.IsEmpty())
        {
            return;
        }

        std::wstring Dest = Dlg.Value.Ptr();
        if (!Dest.empty() && Dest.back() != L'\\' && Dest.back() != L'/')
        {
            Dest.push_back(L'\\');
        }
        NWindows::NFile::NDir::CreateComplexDir(us2fs(UString(Dest.c_str())));

        std::wstring ErrMsg;
        const HRESULT Hr = RunFolderExtractOp(
            P.Folder,
            Indices,
            Dest,
            Move,
            NExtract::NOverwriteMode::kAsk,
            P.ArchiveHasPassword,
            P.ArchivePassword,
            Move ? lgx::Loc(L"Moving...", L"正在移动...")
                 : (P.IsArchive ? lgx::Loc(L"Extracting...", L"正在解压...")
                                : lgx::Loc(L"Copying...", L"正在复制...")),
            &ErrMsg);
        if (SUCCEEDED(Hr))
        {
            Toast->Success(
                Move ? lgx::Loc(L"Move complete", L"移动完成") : lgx::Loc(L"Copy / Extract complete", L"复制 / 解压完成"),
                Dest);
            P.Reload();
            if (DualPane)
            {
                OppositePane().Reload();
            }
        }
        else if (Hr != E_ABORT)
        {
            Toast->Error(
                lgx::Loc(L"Operation failed", L"操作失败"),
                ErrMsg.empty() ? (L"HRESULT " + std::to_wstring(Hr)) : ErrMsg);
        }
    }

    void LiquidGlassFileManager::CmdEditCopy(bool Cut)
    {
        auto& P = CurrentPane();
        if (!P.Folder || P.IsDrives)
        {
            return;
        }
        const auto Selected = P.GetSelectedEntries();
        if (Selected.empty())
        {
            return;
        }

        if (!P.IsArchive)
        {
            std::vector<std::wstring> Paths;
            Paths.reserve(Selected.size());
            for (const FileEntry* E : Selected)
            {
                Paths.push_back(JoinPath(P.CurrentPath, E->Name));
            }
            const DWORD Effect = Cut ? DROPEFFECT_MOVE : DROPEFFECT_COPY;
            if (SetClipboardFiles(g_HWND, Paths, Effect))
            {
                ArchiveClipInfo = {};
                if (Toast)
                {
                    Toast->Info(
                        Cut ? lgx::Loc(L"Cut to clipboard", L"已剪切到剪贴板")
                            : lgx::Loc(L"Copied to clipboard", L"已复制到剪贴板"),
                        std::to_wstring(Paths.size()) + std::wstring(lgx::Loc(L" item(s)", L" 个项目")));
                }
            }
            return;
        }

        // Inside archive: extract selected entries to a temp staging folder and publish CF_HDROP to Windows clipboard.
        // This enables Ctrl+V both inside NanaZip (same/other archive or local folder) AND outside in Windows Explorer!
        const auto Indices = P.GetSelectedRealIndices();
        if (Indices.empty())
        {
            return;
        }
        const std::wstring StageDir = CreateTempStagingDir(L"NanaZipClip");
        if (StageDir.empty())
        {
            Toast->Error(lgx::Loc(L"Cannot create temp folder", L"无法创建临时目录"), L"");
            return;
        }

        std::wstring ErrMsg;
        const HRESULT Hr = RunFolderExtractOp(
            P.Folder,
            Indices,
            StageDir + L"\\",
            false,
            NExtract::NOverwriteMode::kOverwrite,
            P.ArchiveHasPassword,
            P.ArchivePassword,
            Cut ? lgx::Loc(L"Preparing cut from archive...", L"正在从压缩包准备剪切...")
                : lgx::Loc(L"Copying from archive...", L"正在从压缩包复制..."),
            &ErrMsg);
        if (FAILED(Hr))
        {
            RemoveDirectoryTreeQuiet(StageDir);
            if (Hr != E_ABORT && Toast)
            {
                Toast->Error(lgx::Loc(L"Copy from archive failed", L"从压缩包复制失败"), ErrMsg);
            }
            return;
        }

        std::vector<std::wstring> StagedPaths;
        std::vector<std::wstring> ItemNames;
        StagedPaths.reserve(Selected.size());
        ItemNames.reserve(Selected.size());
        for (const FileEntry* E : Selected)
        {
            const UString SafeName = Get_Correct_FsFile_Name(UString(E->Name.c_str()));
            const std::wstring Full = JoinPath(StageDir, SafeName.Ptr());
            if (::GetFileAttributesW(Full.c_str()) != INVALID_FILE_ATTRIBUTES)
            {
                StagedPaths.push_back(Full);
                ItemNames.push_back(E->Name);
            }
        }
        if (StagedPaths.empty())
        {
            RemoveDirectoryTreeQuiet(StageDir);
            return;
        }

        // Always put DROPEFFECT_COPY on the system clipboard so external Explorer copies safely from our temp dir.
        if (SetClipboardFiles(g_HWND, StagedPaths, DROPEFFECT_COPY))
        {
            RegisterTempStagingDir(StageDir);
            ArchiveClipInfo = {};
            ArchiveClipInfo.ClipSeq = ::GetClipboardSequenceNumber();
            ArchiveClipInfo.IsCut = Cut;
            ArchiveClipInfo.ArchiveFilePath = P.CurrentPath;
            ArchiveClipInfo.ArchiveInnerPath = P.ArchiveInnerPath;
            ArchiveClipInfo.ItemNames = std::move(ItemNames);
            ArchiveClipInfo.HasPassword = P.ArchiveHasPassword;
            ArchiveClipInfo.Password = P.ArchivePassword;

            if (Toast)
            {
                Toast->Success(
                    Cut ? lgx::Loc(L"Cut from archive", L"已从压缩包剪切")
                        : lgx::Loc(L"Copied from archive", L"已从压缩包复制"),
                    std::to_wstring(StagedPaths.size()) + std::wstring(lgx::Loc(L" item(s) — ready to paste anywhere", L" 个项目，可粘贴到包内或任意目录")));
            }
        }
        else
        {
            RemoveDirectoryTreeQuiet(StageDir);
        }
    }

    void LiquidGlassFileManager::DeleteArchiveCutSource()
    {
        if (!ArchiveClipInfo.IsCut || ArchiveClipInfo.ArchiveFilePath.empty() || ArchiveClipInfo.ItemNames.empty())
        {
            return;
        }

        auto SplitInnerParts = [](const std::wstring& Inner)
        {
            std::vector<std::wstring> Parts;
            size_t Pos = 0;
            while (Pos < Inner.size())
            {
                const size_t Next = Inner.find_first_of(L"\\/", Pos);
                const std::wstring Part = (Next == std::wstring::npos) ? Inner.substr(Pos) : Inner.substr(Pos, Next - Pos);
                if (!Part.empty()) Parts.push_back(Part);
                if (Next == std::wstring::npos) break;
                Pos = Next + 1;
            }
            return Parts;
        };

        auto BindToInnerPath = [&](CMyComPtr<IFolderFolder> RootFolder, const std::wstring& InnerPath) -> CMyComPtr<IFolderFolder>
        {
            CMyComPtr<IFolderFolder> Cur = RootFolder;
            for (const auto& Part : SplitInnerParts(InnerPath))
            {
                if (!Cur) return nullptr;
                Cur->LoadItems();
                CMyComPtr<IFolderFolder> Next;
                UInt32 Count = 0;
                if (SUCCEEDED(Cur->GetNumberOfItems(&Count)))
                {
                    for (UInt32 i = 0; i < Count; ++i)
                    {
                        if (QueryPropBool(Cur, i, kpidIsDir) &&
                            _wcsicmp(QueryPropString(Cur, i, kpidName).c_str(), Part.c_str()) == 0)
                        {
                            Cur->BindToFolder(i, &Next);
                            break;
                        }
                    }
                }
                if (!Next) return nullptr;
                Cur = Next;
            }
            return Cur;
        };

        auto WalkToArchiveRoot = [](CMyComPtr<IFolderFolder> Cur) -> CMyComPtr<IFolderFolder>
        {
            while (Cur)
            {
                CMyComPtr<IFolderFolder> Parent;
                if (FAILED(Cur->BindToParentFolder(&Parent)) || !Parent)
                {
                    break;
                }
                Cur = Parent;
            }
            return Cur;
        };

        auto FindMatchingIndices = [&](IFolderFolder* TargetFolder) -> std::vector<UInt32>
        {
            std::vector<UInt32> Found;
            if (!TargetFolder) return Found;
            TargetFolder->LoadItems();
            UInt32 Count = 0;
            if (SUCCEEDED(TargetFolder->GetNumberOfItems(&Count)))
            {
                for (UInt32 i = 0; i < Count; ++i)
                {
                    const std::wstring Name = QueryPropString(TargetFolder, i, kpidName);
                    for (const auto& Wanted : ArchiveClipInfo.ItemNames)
                    {
                        if (_wcsicmp(Name.c_str(), Wanted.c_str()) == 0)
                        {
                            Found.push_back(i);
                            break;
                        }
                    }
                }
            }
            return Found;
        };

        // Check if either pane currently has the source archive open.
        for (int i = 0; i < 2; ++i)
        {
            if (Panes[i].IsArchive && Panes[i].Folder &&
                _wcsicmp(Panes[i].CurrentPath.c_str(), ArchiveClipInfo.ArchiveFilePath.c_str()) == 0)
            {
                const std::wstring SavedInner = Panes[i].ArchiveInnerPath;
                CMyComPtr<IFolderFolder> Root = WalkToArchiveRoot(Panes[i].Folder);
                CMyComPtr<IFolderFolder> SrcFolder = BindToInnerPath(Root, ArchiveClipInfo.ArchiveInnerPath);
                const auto DelIndices = FindMatchingIndices(SrcFolder);
                if (!DelIndices.empty())
                {
                    const HRESULT Hr = RunFolderUpdateOp(
                        SrcFolder,
                        FolderUpdateKind::Delete,
                        lgx::Loc(L"Completing move...", L"正在完成移动..."),
                        lgx::Loc(L"Move Error", L"移动失败"),
                        ArchiveClipInfo.HasPassword,
                        ArchiveClipInfo.Password,
                        DelIndices);
                    if (SUCCEEDED(Hr))
                    {
                        // Re-bind pane back to its current inner folder after archive reopen.
                        CMyComPtr<IFolderFolder> NewRoot = WalkToArchiveRoot(SrcFolder);
                        if (CMyComPtr<IFolderFolder> Restored = BindToInnerPath(NewRoot, SavedInner))
                        {
                            Panes[i].Folder = Restored;
                        }
                        else
                        {
                            Panes[i].Folder = NewRoot;
                            Panes[i].ArchiveInnerPath.clear();
                        }
                        Panes[i].Reload();
                    }
                }
                ArchiveClipInfo.IsCut = false;
                return;
            }
        }

        // Source archive is no longer open in either pane; reopen quietly and delete moved entries.
        CFfpOpen Opener;
        if (SUCCEEDED(Opener.OpenFileFolderPlugin(
                nullptr,
                us2fs(UString(ArchiveClipInfo.ArchiveFilePath.c_str())),
                UString(),
                g_HWND)) && Opener.Folder)
        {
            CMyComPtr<IFolderFolder> SrcFolder = BindToInnerPath(Opener.Folder, ArchiveClipInfo.ArchiveInnerPath);
            const auto DelIndices = FindMatchingIndices(SrcFolder);
            if (!DelIndices.empty())
            {
                RunFolderUpdateOp(
                    SrcFolder,
                    FolderUpdateKind::Delete,
                    lgx::Loc(L"Completing move...", L"正在完成移动..."),
                    lgx::Loc(L"Move Error", L"移动失败"),
                    ArchiveClipInfo.HasPassword,
                    ArchiveClipInfo.Password,
                    DelIndices);
            }
        }
        ArchiveClipInfo.IsCut = false;
    }

    void LiquidGlassFileManager::CmdEditPaste()
    {
        auto& P = CurrentPane();
        if (!P.Folder || P.IsDrives)
        {
            return;
        }

        std::vector<std::wstring> Paths;
        DWORD DropEffect = DROPEFFECT_COPY;
        if (!GetClipboardFiles(g_HWND, Paths, DropEffect) || Paths.empty())
        {
            return;
        }

        const DWORD CurClipSeq = ::GetClipboardSequenceNumber();
        const bool FromOurArchiveClip = (ArchiveClipInfo.ClipSeq != 0 && ArchiveClipInfo.ClipSeq == CurClipSeq);

        if (!P.IsArchive)
        {
            const bool DoMove = !FromOurArchiveClip && ((DropEffect & DROPEFFECT_MOVE) != 0);
            bool SameParent = false;
            const std::wstring DestClean = TrimTrailingSlash(P.CurrentPath);
            for (const auto& Src : Paths)
            {
                if (_wcsicmp(TrimTrailingSlash(GetParentFsPath(Src)).c_str(), DestClean.c_str()) == 0)
                {
                    SameParent = true;
                    break;
                }
            }
            if (DoMove && SameParent)
            {
                return; // Moving onto the same folder is a no-op.
            }

            std::wstring DoubleNullFrom;
            for (const auto& Src : Paths)
            {
                DoubleNullFrom += Src;
                DoubleNullFrom.push_back(L'\0');
            }
            DoubleNullFrom.push_back(L'\0');

            std::wstring DoubleNullTo = P.CurrentPath;
            DoubleNullTo.push_back(L'\0');
            DoubleNullTo.push_back(L'\0');

            SHFILEOPSTRUCTW Op{};
            Op.hwnd = g_HWND;
            Op.wFunc = DoMove ? FO_MOVE : FO_COPY;
            Op.pFrom = DoubleNullFrom.c_str();
            Op.pTo = DoubleNullTo.c_str();
            Op.fFlags = FOF_ALLOWUNDO | (!DoMove && SameParent ? FOF_RENAMEONCOLLISION : 0);

            if (::SHFileOperationW(&Op) == 0 && !Op.fAnyOperationsAborted)
            {
                if (FromOurArchiveClip && ArchiveClipInfo.IsCut)
                {
                    DeleteArchiveCutSource();
                }
                P.Reload();
                if (DualPane)
                {
                    OppositePane().Reload();
                }
                if (Toast)
                {
                    Toast->Success(
                        DoMove ? lgx::Loc(L"Moved", L"已移动") : lgx::Loc(L"Pasted", L"已粘贴"),
                        std::to_wstring(Paths.size()) + std::wstring(lgx::Loc(L" item(s)", L" 个项目")));
                }
            }
            return;
        }

        // Pasting into an open archive!
        const bool SameArchiveSameDir =
            FromOurArchiveClip &&
            _wcsicmp(ArchiveClipInfo.ArchiveFilePath.c_str(), P.CurrentPath.c_str()) == 0 &&
            _wcsicmp(ArchiveClipInfo.ArchiveInnerPath.c_str(), P.ArchiveInnerPath.c_str()) == 0;

        if (SameArchiveSameDir && ArchiveClipInfo.IsCut)
        {
            ArchiveClipInfo.IsCut = false;
            return; // Cut + Paste into the exact same archive folder is a no-op.
        }

        // If copying & pasting into the exact same folder inside the archive, auto-rename staged copies
        // ("name - Copy.ext") just like Windows Explorer so it duplicates instead of overwriting itself.
        std::vector<std::wstring> EffectivePaths = Paths;
        std::wstring DupStageDir;
        if (SameArchiveSameDir && !ArchiveClipInfo.IsCut)
        {
            DupStageDir = CreateTempStagingDir(L"NanaZipDup");
            if (!DupStageDir.empty())
            {
                auto NameExists = [&](const std::wstring& Candidate)
                {
                    for (const auto& E : P.AllItems)
                    {
                        if (!E.IsParentDots && _wcsicmp(E.Name.c_str(), Candidate.c_str()) == 0)
                        {
                            return true;
                        }
                    }
                    return false;
                };

                EffectivePaths.clear();
                for (const auto& Src : Paths)
                {
                    const std::filesystem::path SrcPath(Src);
                    const bool IsDir = std::filesystem::is_directory(SrcPath);
                    const std::wstring Stem = IsDir ? SrcPath.filename().wstring() : SrcPath.stem().wstring();
                    const std::wstring Ext = IsDir ? L"" : SrcPath.extension().wstring();
                    std::wstring NewName = Stem + L" - Copy" + Ext;
                    for (int n = 2; NameExists(NewName); ++n)
                    {
                        NewName = Stem + L" - Copy (" + std::to_wstring(n) + L")" + Ext;
                    }
                    const std::filesystem::path DstPath = std::filesystem::path(DupStageDir) / NewName;
                    std::error_code Ec;
                    std::filesystem::copy(
                        SrcPath,
                        DstPath,
                        std::filesystem::copy_options::recursive | std::filesystem::copy_options::overwrite_existing,
                        Ec);
                    if (!Ec)
                    {
                        EffectivePaths.push_back(DstPath.wstring());
                    }
                }
            }
        }

        if (EffectivePaths.empty())
        {
            RemoveDirectoryTreeQuiet(DupStageDir);
            return;
        }

        const bool FsMoveIntoArchive = !FromOurArchiveClip && ((DropEffect & DROPEFFECT_MOVE) != 0);
        std::wstring ErrMsg;
        const HRESULT Hr = RunFolderUpdateOp(
            P.Folder,
            FolderUpdateKind::CopyFrom,
            lgx::Loc(L"Pasting into archive...", L"正在粘贴到压缩包..."),
            lgx::Loc(L"Paste into Archive Error", L"粘贴到压缩包失败"),
            P.ArchiveHasPassword,
            P.ArchivePassword,
            {},
            0,
            L"",
            EffectivePaths,
            FsMoveIntoArchive,
            &ErrMsg);

        if (!DupStageDir.empty())
        {
            RemoveDirectoryTreeQuiet(DupStageDir);
        }

        if (SUCCEEDED(Hr))
        {
            if (FromOurArchiveClip && ArchiveClipInfo.IsCut)
            {
                DeleteArchiveCutSource();
            }
            P.Reload();
            if (DualPane)
            {
                OppositePane().Reload();
            }
            if (Toast)
            {
                Toast->Success(
                    lgx::Loc(L"Pasted into archive", L"已粘贴到压缩包"),
                    std::to_wstring(EffectivePaths.size()) + std::wstring(lgx::Loc(L" item(s)", L" 个项目")));
            }
        }
        else if (Hr != E_ABORT && Toast)
        {
            Toast->Error(
                lgx::Loc(L"Cannot paste into this archive", L"无法粘贴到此压缩包"),
                ErrMsg);
        }
    }

    void LiquidGlassFileManager::CmdDelete(bool Permanent)
    {
        auto& P = CurrentPane();
        if (!P.Folder || P.IsDrives)
        {
            return;
        }
        const auto Selected = P.GetSelectedEntries();
        if (Selected.empty())
        {
            return;
        }

        const std::wstring Msg = std::wstring(lgx::Loc(L"Delete ", L"确定要删除 ")) +
            std::to_wstring(Selected.size()) +
            std::wstring(lgx::Loc(L" selected item(s)?", L" 个已选项目吗？"));

        ShowConfirm(lgx::Loc(L"Confirm Delete", L"确认删除"), Msg, [this, Permanent]()
        {
            auto& Cur = CurrentPane();
            const auto Entries = Cur.GetSelectedEntries();
            if (Entries.empty())
            {
                return;
            }
            if (!Cur.IsArchive)
            {
                std::wstring DoubleNull;
                for (const FileEntry* E : Entries)
                {
                    DoubleNull += JoinPath(Cur.CurrentPath, E->Name);
                    DoubleNull.push_back(L'\0');
                }
                DoubleNull.push_back(L'\0');

                SHFILEOPSTRUCTW Op{};
                Op.hwnd = g_HWND;
                Op.wFunc = FO_DELETE;
                Op.pFrom = DoubleNull.c_str();
                Op.fFlags = FOF_NOCONFIRMATION | (Permanent ? 0 : FOF_ALLOWUNDO);
                if (::SHFileOperationW(&Op) == 0 && !Op.fAnyOperationsAborted)
                {
                    Cur.Reload();
                    Toast->Success(lgx::Loc(L"Deleted", L"已删除"),
                                   std::to_wstring(Entries.size()) + std::wstring(lgx::Loc(L" item(s)", L" 个项目")));
                }
            }
            else if (Cur.Folder)
            {
                auto Indices = Cur.GetSelectedRealIndices();
                if (Indices.empty())
                {
                    return;
                }
                std::wstring ErrMsg;
                const HRESULT Hr = RunFolderUpdateOp(
                    Cur.Folder,
                    FolderUpdateKind::Delete,
                    lgx::Loc(L"Deleting from archive...", L"正在从压缩包删除..."),
                    lgx::Loc(L"Delete Error", L"删除失败"),
                    Cur.ArchiveHasPassword,
                    Cur.ArchivePassword,
                    Indices,
                    0,
                    L"",
                    {},
                    false,
                    &ErrMsg);
                if (SUCCEEDED(Hr))
                {
                    Cur.Reload();
                    Toast->Success(
                        lgx::Loc(L"Deleted from archive", L"已从压缩包删除"),
                        std::to_wstring(Indices.size()) + std::wstring(lgx::Loc(L" item(s)", L" 个项目")));
                }
                else if (Hr != E_ABORT)
                {
                    Toast->Error(
                        lgx::Loc(L"Cannot delete from this archive", L"此压缩包不支持删除操作"),
                        ErrMsg);
                }
            }
        });
    }

    void LiquidGlassFileManager::CmdNewFolder()
    {
        auto& P = CurrentPane();
        if (!P.Folder || P.IsDrives)
        {
            return;
        }
        ShowPrompt(
            lgx::Loc(L"New Folder", L"新建文件夹"),
            lgx::Loc(L"Enter folder name:", L"请输入新文件夹名称："),
            lgx::Loc(L"New Folder", L"新建文件夹"),
            [this](const std::wstring& Name)
            {
                if (Name.empty())
                {
                    return;
                }
                auto& Cur = CurrentPane();
                std::wstring ErrMsg;
                const HRESULT Hr = RunFolderUpdateOp(
                    Cur.Folder,
                    FolderUpdateKind::CreateFolder,
                    lgx::Loc(L"Creating folder...", L"正在创建文件夹..."),
                    lgx::Loc(L"Create Folder Error", L"创建文件夹失败"),
                    Cur.ArchiveHasPassword,
                    Cur.ArchivePassword,
                    {},
                    0,
                    Name,
                    {},
                    false,
                    &ErrMsg);
                if (SUCCEEDED(Hr))
                {
                    Cur.Reload();
                    Toast->Success(lgx::Loc(L"Folder created", L"已创建文件夹"), Name);
                }
                else if (Hr != E_ABORT)
                {
                    Toast->Error(lgx::Loc(L"Failed to create folder", L"创建文件夹失败"), ErrMsg.empty() ? Name : ErrMsg);
                }
            });
    }

    void LiquidGlassFileManager::CmdRename()
    {
        auto& P = CurrentPane();
        const auto Selected = P.GetSelectedEntries();
        if (!P.Folder || P.IsDrives || Selected.size() != 1)
        {
            return;
        }
        const UInt32 RealIdx = Selected[0]->RealIndex;
        const std::wstring OldName = Selected[0]->Name;

        ShowPrompt(
            lgx::Loc(L"Rename", L"重命名"),
            lgx::Loc(L"Enter new name:", L"请输入新名称："),
            OldName,
            [this, RealIdx](const std::wstring& NewName)
            {
                if (NewName.empty())
                {
                    return;
                }
                auto& Cur = CurrentPane();
                std::wstring ErrMsg;
                const HRESULT Hr = RunFolderUpdateOp(
                    Cur.Folder,
                    FolderUpdateKind::Rename,
                    lgx::Loc(L"Renaming...", L"正在重命名..."),
                    lgx::Loc(L"Rename Error", L"重命名失败"),
                    Cur.ArchiveHasPassword,
                    Cur.ArchivePassword,
                    {},
                    RealIdx,
                    NewName,
                    {},
                    false,
                    &ErrMsg);
                if (SUCCEEDED(Hr))
                {
                    Cur.Reload();
                    Toast->Success(lgx::Loc(L"Renamed", L"已重命名"), NewName);
                }
                else if (Hr != E_ABORT)
                {
                    Toast->Error(lgx::Loc(L"Rename failed", L"重命名失败"), ErrMsg.empty() ? NewName : ErrMsg);
                }
            });
    }

    void LiquidGlassFileManager::CmdInfo()
    {
        auto& P = CurrentPane();
        if (P.IsArchive && P.Folder)
        {
            const std::wstring Info = BuildArchiveInfoSummary(P.Folder, P.CurrentPath);
            ::K7ModernShowInformationDialog(
                g_HWND,
                lgx::Loc(L"Archive Properties", L"压缩包属性").data(),
                Info.c_str());
            return;
        }

        const auto Selected = P.GetSelectedEntries();
        std::wstring Summary = std::wstring(lgx::Loc(L"Location: ", L"位置：")) + P.GetDisplayPath() + L"\n";
        Summary += std::wstring(lgx::Loc(L"Selected items: ", L"已选项目：")) + std::to_wstring(Selected.size()) + L"\n";
        uint64_t Total = 0;
        for (const FileEntry* E : Selected)
        {
            Total += E->Size;
            Summary += L"  - " + E->Name + L"  (" + lgx::FormatBytes(E->Size, true) + L")\n";
        }
        Summary += std::wstring(lgx::Loc(L"\nTotal size: ", L"\n总大小：")) +
            lgx::FormatBytes(Total, true) + L" (" + lgx::FormatBytes(Total, false) + L" bytes)";

        ::K7ModernShowInformationDialog(
            g_HWND,
            lgx::Loc(L"Properties", L"属性信息").data(),
            Summary.c_str());
    }

    void LiquidGlassFileManager::CmdCalcHash(const std::wstring& Algo)
    {
        auto& P = CurrentPane();
        if (P.IsArchive || P.IsDrives)
        {
            return;
        }
        const auto Selected = P.GetSelectedEntries();
        if (Selected.empty())
        {
            return;
        }
        UStringVector Paths;
        for (const FileEntry* E : Selected)
        {
            Paths.Add(UString(JoinPath(P.CurrentPath, E->Name).c_str()));
        }
        CalcChecksum(Paths, UString(Algo.c_str()), UString(), UString());
    }

    void LiquidGlassFileManager::BuildPromptDialogs()
    {
        PromptDialog = &Host->Add<lg::ContentDialog>();
        PromptDialog->Width(420.0f)
            .Actions(lgx::Loc(L"Cancel", L"取消"), lgx::Loc(L"OK", L"确定"));
        PromptDesc = &PromptDialog->Content().Add<lg::Label>(L"", lg::TextRole::Caption);
        PromptDesc->Tone(lg::LabelTone::Secondary);
        PromptInput = &PromptDialog->Content().Add<lg::Input>(L"", lg::InputSize::Medium);
        PromptInput->Grow(1);
        PromptInput->OnSubmit([this]() { PromptDialog->Confirm(); });
        PromptDialog->OnClosed([this](bool Confirmed)
        {
            if (Confirmed && PromptConfirmFn)
            {
                auto Fn = std::move(PromptConfirmFn);
                Fn(PromptInput->Text());
            }
        });

        ConfirmDialog = &Host->Add<lg::ContentDialog>();
        ConfirmDialog->Width(400.0f)
            .Actions(lgx::Loc(L"Cancel", L"取消"), lgx::Loc(L"Confirm", L"确定"));
        ConfirmText = &ConfirmDialog->Content().Add<lg::Label>(L"", lg::TextRole::Body);
        ConfirmText->Wrap(true);
        ConfirmDialog->OnClosed([this](bool Confirmed)
        {
            if (Confirmed && ConfirmFn)
            {
                auto Fn = std::move(ConfirmFn);
                Fn();
            }
        });
    }

    void LiquidGlassFileManager::UpdateBackdropSettingsVisibility()
    {
        const bool IsAnimatedShader =
            (Appearance.Backdrop == lgx::BackdropMode::MeshGradient ||
             Appearance.Backdrop == lgx::BackdropMode::Saplings);
        const bool IsImage = (Appearance.Backdrop == lgx::BackdropMode::CustomImage);
        if (SettingsMotionCard)
        {
            SettingsMotionCard->Visible(IsAnimatedShader);
        }
        if (SettingsFpsCard)
        {
            SettingsFpsCard->Visible(IsAnimatedShader && Appearance.BackdropMotion);
        }
        if (SettingsImgCard)
        {
            SettingsImgCard->Visible(IsImage);
        }
    }

    void LiquidGlassFileManager::BuildSettingsDrawer()
    {
        if (SettingsDrawer)
        {
            return;
        }
        SettingsDrawer = &Host->Add<lg::Drawer>();
        SettingsDrawer->Title(lgx::Loc(L"Settings", L"设置"))
            .Side(lg::DrawerSide::Right)
            .Width(420.0f)
            .DismissOnOutside(true);

        auto& Col = SettingsDrawer->Content();
        Col.Spacing(10.0f);

        // Theme card
        auto& ThemeCard = Col.Add<lg::SettingsCard>(
            lgx::Loc(L"Color Theme", L"界面主题"),
            lg::Icon::Sun03);
        ThemeCard.Description(lgx::Loc(L"Follow system, Always Light, or Always Dark", L"跟随系统、浅色或深色模式"));
        auto& ThemeSeg = ThemeCard.Actions().Add<lg::Segmented>(
            std::initializer_list<std::wstring_view>{
                lgx::Loc(L"Auto", L"自动"),
                lgx::Loc(L"Light", L"浅色"),
                lgx::Loc(L"Dark", L"深色")
            },
            static_cast<int>(Appearance.Theme));
        ThemeSeg.SizeClass(lg::GlassSize::Small).OnChange([this](int Idx)
        {
            Appearance.Theme = static_cast<lgx::ThemeMode>(Idx);
            lgx::SaveAppearanceSettings(Appearance);
            ApplyCurrentAppearance();
            ::K7ModernRefreshTheme(g_HWND);
        });

        // Backdrop mode card
        auto& BgCard = Col.Add<lg::SettingsCard>(
            lgx::Loc(L"LiquidGlass Backdrop", L"液态玻璃背景"),
            lg::Icon::PaintBoard);
        BgCard.Description(lgx::Loc(L"Aurora MeshGradient, Saplings, Image, or Solid", L"极光渐变、风中树苗、自定义图片或纯色"));
        auto& BgSel = BgCard.Actions().Add<lg::Select>();
        BgSel.SizeClass(lg::GlassSize::Small).Width(136.0f)
            .Option(L"0", lgx::Loc(L"MeshGradient", L"动态极光"))
            .Option(L"1", lgx::Loc(L"Saplings", L"风中树苗"))
            .Option(L"2", lgx::Loc(L"Custom Image", L"自定义图片"))
            .Option(L"3", lgx::Loc(L"Solid", L"柔和纯色"))
            .Value(std::to_wstring(static_cast<DWORD>(Appearance.Backdrop)))
            .OnValueChange([this](const std::wstring& Val)
            {
                Appearance.Backdrop = static_cast<lgx::BackdropMode>(std::wcstoul(Val.c_str(), nullptr, 10));
                lgx::SaveAppearanceSettings(Appearance);
                UpdateBackdropSettingsVisibility();
                ApplyCurrentAppearance();
            });

        // Dynamic motion card (选择动态极光或风中树苗时显示)
        auto& MotionCard = Col.Add<lg::SettingsCard>(
            lgx::Loc(L"Dynamic Backdrop Flow", L"动态背景流动"),
            lg::Icon::Droplet);
        SettingsMotionCard = &MotionCard;
        MotionCard.Description(lgx::Loc(L"Continuously animate shader backdrop (pauses when inactive)", L"让动态背景持续柔和流动（失焦自动暂停）"));
        MotionCard.Actions().Add<lg::Switch>(Appearance.BackdropMotion)
            .SizeClass(lg::SwitchSize::Small)
            .OnToggle([this](bool On)
            {
                Appearance.BackdropMotion = On;
                lgx::SaveAppearanceSettings(Appearance);
                UpdateBackdropSettingsVisibility();
                ApplyCurrentAppearance();
            });

        // Dynamic motion FPS card (仅选择动态极光且开启动态流动时显示)
        auto& FpsCard = Col.Add<lg::SettingsCard>(
            lgx::Loc(L"Animation Frame Rate", L"动态背景帧率"),
            lg::Icon::Clock01);
        SettingsFpsCard = &FpsCard;
        FpsCard.Description(lgx::Loc(L"Lower frame rate saves GPU power and battery", L"30 FPS 更省电省资源，60 FPS 更流畅"));
        auto& FpsSeg = FpsCard.Actions().Add<lg::Segmented>(
            std::initializer_list<std::wstring_view>{ L"30 FPS", L"60 FPS" },
            Appearance.BackdropFps >= 50 ? 1 : 0);
        FpsSeg.SizeClass(lg::GlassSize::Small).OnChange([this](int Idx)
        {
            Appearance.BackdropFps = (Idx == 1) ? 60u : 30u;
            lgx::SaveAppearanceSettings(Appearance);
            ApplyCurrentAppearance();
        });

        // Custom wallpaper picker card (仅选择自定义图片时显示)
        auto& ImgCard = Col.Add<lg::SettingsCard>(
            lgx::Loc(L"Custom Background Image", L"自定义背景图片"),
            lg::Icon::Image01);
        SettingsImgCard = &ImgCard;
        ImgCard.Description(Appearance.BackdropImagePath.empty()
            ? lgx::Loc(L"Choose a PNG/JPG image for glass refraction", L"选择 PNG/JPG 图片作为玻璃折射背景")
            : Appearance.BackdropImagePath);
        ImgCard.Actions().Add<lg::Button>(lgx::Loc(L"Choose", L"选择图片"), lg::GlassSize::Small)
            .OnClick([this, &ImgCard, &BgSel]()
            {
                auto Picked = lg::file_dialog::PickFile(
                    Win->NativeHandle(),
                    L"Images|*.png;*.jpg;*.jpeg;*.webp;*.bmp|All Files|*.*",
                    lgx::Loc(L"Choose Background Image", L"选择背景图片"));
                if (Picked && !Picked->empty())
                {
                    Appearance.BackdropImagePath = *Picked;
                    Appearance.Backdrop = lgx::BackdropMode::CustomImage;
                    lgx::SaveAppearanceSettings(Appearance);
                    ImgCard.Description(Appearance.BackdropImagePath);
                    BgSel.Value(L"2");
                    UpdateBackdropSettingsVisibility();
                    ApplyCurrentAppearance();
                }
            });

        UpdateBackdropSettingsVisibility();

        // Toolbar style card (Icons & Text / Icons Only)
        auto& ToolbarCard = Col.Add<lg::SettingsCard>(
            lgx::Loc(L"Toolbar Style", L"工具栏样式"),
            lg::Icon::LayoutGrid);
        ToolbarCard.Description(lgx::Loc(L"Choose how toolbar buttons are displayed", L"切换工具栏按钮的显示方式"));
        auto& ToolbarSeg = ToolbarCard.Actions().Add<lg::Segmented>(
            std::initializer_list<std::wstring_view>{
                lgx::Loc(L"Icons & Text", L"图标 + 文字"),
                lgx::Loc(L"Icons Only", L"仅图标")
            },
            Appearance.ToolbarIconsOnly ? 1 : 0);
        ToolbarSeg.SizeClass(lg::GlassSize::Small).OnChange([this](int Idx)
        {
            Appearance.ToolbarIconsOnly = (Idx == 1);
            lgx::SaveAppearanceSettings(Appearance);
            RebuildToolbar();
        });

        Col.Add<lg::Divider>();

        // Human-readable sizes
        auto& SizeCard = Col.Add<lg::SettingsCard>(
            lgx::Loc(L"Human-Readable File Sizes", L"人性化文件大小 (IEC)"),
            lg::Icon::SlidersHorizontal);
        SizeCard.Description(lgx::Loc(L"Display KiB / MiB / GiB instead of raw bytes", L"以 KiB / MiB / GiB 显示文件大小"));
        SizeCard.Actions().Add<lg::Switch>(FmSettings.ShowFileSizeUnits)
            .SizeClass(lg::SwitchSize::Small)
            .OnToggle([this](bool On)
            {
                FmSettings.ShowFileSizeUnits = On;
                FmSettings.Save();
                Panes[0].RefreshTable();
                if (DualPane) Panes[1].RefreshTable();
                UpdateChrome();
            });

        // Show parent ..
        auto& DotsCard = Col.Add<lg::SettingsCard>(
            lgx::Loc(L"Show \"..\" Parent Entry", L"显示 \"..\" 返回上级项"),
            lg::Icon::Folder01);
        DotsCard.Actions().Add<lg::Switch>(FmSettings.ShowDots)
            .SizeClass(lg::SwitchSize::Small)
            .OnToggle([this](bool On)
            {
                FmSettings.ShowDots = On;
                FmSettings.Save();
                Panes[0].Reload();
                if (DualPane) Panes[1].Reload();
            });

        // Auto-open inner tar
        auto& TarCard = Col.Add<lg::SettingsCard>(
            lgx::Loc(L"Auto-Open Inner TAR", L"自动穿透单流 TAR 压缩包"),
            lg::Icon::Archive);
        TarCard.Description(lgx::Loc(L"Open .tar directly inside .tar.gz / .tar.xz / .tar.zst", L"打开 .tar.gz / .tar.xz 等时自动进入内层 tar"));
        TarCard.Actions().Add<lg::Switch>(AutoOpenInnerTar)
            .SizeClass(lg::SwitchSize::Small)
            .OnToggle([this](bool On)
            {
                AutoOpenInnerTar = On;
                SaveRegTarAutoOpen(On);
            });

        // Password Vault toggle
        auto VaultCfg = NanaZip::Vault::VaultSettings::Load();
        auto& VaultCard = Col.Add<lg::SettingsCard>(
            lgx::Loc(L"Password Vault (Windows Hello)", L"密码保险库 (Windows Hello)"),
            lg::Icon::LockPassword);
        VaultCard.Description(lgx::Loc(L"Remember archive passwords by content fingerprint", L"按压缩包指纹记忆加密密码并通过 Windows Hello 解锁"));
        VaultCard.Actions().Add<lg::Switch>(VaultCfg.Enabled)
            .SizeClass(lg::SwitchSize::Small)
            .OnToggle([this](bool On)
            {
                auto Cfg = NanaZip::Vault::VaultSettings::Load();
                Cfg.Enabled = On;
                Cfg.Save();
                Toast->Info(
                    lgx::Loc(L"Password Vault", L"密码保险库"),
                    On ? lgx::Loc(L"Enabled", L"已启用") : lgx::Loc(L"Disabled", L"已关闭"));
            });

        Col.Add<lg::Divider>();

        // Explorer Context Menu (register COM ExplorerCommandHandler + customize 13 menu items)
        auto IsShellExtRegistered = []() -> bool
        {
            HKEY Key = nullptr;
            if (ERROR_SUCCESS == ::RegOpenKeyExW(
                HKEY_CURRENT_USER,
                L"Software\\Classes\\*\\shell\\PrismZip",
                0, KEY_READ, &Key))
            {
                ::RegCloseKey(Key);
                DWORD Enabled = 1;
                DWORD Size = sizeof(Enabled);
                HKEY OptKey = nullptr;
                if (ERROR_SUCCESS == ::RegOpenKeyExW(
                    HKEY_CURRENT_USER, L"Software\\PrismZip\\Options", 0, KEY_READ, &OptKey))
                {
                    DWORD Type = 0;
                    if (ERROR_SUCCESS != ::RegQueryValueExW(
                        OptKey, L"ContextMenuEnabled", nullptr, &Type,
                        reinterpret_cast<LPBYTE>(&Enabled), &Size) || Type != REG_DWORD)
                    {
                        Enabled = 1;
                    }
                    ::RegCloseKey(OptKey);
                }
                return Enabled != 0;
            }
            return false;
        };

        auto SetShellExtEnabled = [](bool Enable) -> bool
        {
            constexpr wchar_t kClsid[] = L"{D8C5A2E1-7B4F-4E93-9A12-5C3F8B6D2E41}";
            auto WriteSz = [](HKEY Root, const std::wstring& SubKey, LPCWSTR Name, const std::wstring& Val)
            {
                HKEY Key = nullptr;
                if (ERROR_SUCCESS == ::RegCreateKeyExW(
                    Root, SubKey.c_str(), 0, nullptr, REG_OPTION_NON_VOLATILE,
                    KEY_WRITE, nullptr, &Key, nullptr))
                {
                    ::RegSetValueExW(
                        Key, Name, 0, REG_SZ,
                        reinterpret_cast<const BYTE*>(Val.c_str()),
                        static_cast<DWORD>((Val.size() + 1) * sizeof(wchar_t)));
                    ::RegCloseKey(Key);
                }
            };
            auto WriteDword = [](HKEY Root, const std::wstring& SubKey, LPCWSTR Name, DWORD Val)
            {
                HKEY Key = nullptr;
                if (ERROR_SUCCESS == ::RegCreateKeyExW(
                    Root, SubKey.c_str(), 0, nullptr, REG_OPTION_NON_VOLATILE,
                    KEY_WRITE, nullptr, &Key, nullptr))
                {
                    ::RegSetValueExW(Key, Name, 0, REG_DWORD, reinterpret_cast<const BYTE*>(&Val), sizeof(Val));
                    ::RegCloseKey(Key);
                }
            };

            if (Enable)
            {
                wchar_t ExeBuf[MAX_PATH * 4]{};
                const DWORD Len = ::GetModuleFileNameW(nullptr, ExeBuf, static_cast<DWORD>(std::size(ExeBuf)));
                if (Len == 0) return false;
                std::wstring Dir(ExeBuf, Len);
                const size_t Slash = Dir.find_last_of(L"\\/");
                if (Slash != std::wstring::npos) Dir.resize(Slash);
                const std::wstring DllPath = Dir + L"\\NanaZip.ShellExtension.dll";
                if (::GetFileAttributesW(DllPath.c_str()) == INVALID_FILE_ATTRIBUTES)
                {
                    return false;
                }

                const std::wstring ClsidKey = std::wstring(L"Software\\Classes\\CLSID\\") + kClsid;
                WriteSz(HKEY_CURRENT_USER, ClsidKey, nullptr, L"PrismZip Shell Extension");
                WriteSz(HKEY_CURRENT_USER, ClsidKey + L"\\InprocServer32", nullptr, DllPath);
                WriteSz(HKEY_CURRENT_USER, ClsidKey + L"\\InprocServer32", L"ThreadingModel", L"Apartment");

                const std::wstring IcoPath = Dir + L"\\Assets\\PrismZip.ico";
                const std::wstring IconVal =
                    (::GetFileAttributesW(IcoPath.c_str()) != INVALID_FILE_ATTRIBUTES) ? IcoPath : (Dir + L"\\PrismZip.exe,0");
                for (const wchar_t* VerbKey : {
                    L"Software\\Classes\\*\\shell\\PrismZip",
                    L"Software\\Classes\\Directory\\shell\\PrismZip" })
                {
                    WriteSz(HKEY_CURRENT_USER, VerbKey, L"MUIVerb", L"PrismZip");
                    WriteSz(HKEY_CURRENT_USER, VerbKey, L"Icon", IconVal);
                    WriteSz(HKEY_CURRENT_USER, VerbKey, L"ExplorerCommandHandler", kClsid);
                }
                WriteDword(HKEY_CURRENT_USER, L"Software\\PrismZip\\Options", L"ContextMenuEnabled", 1);
            }
            else
            {
                WriteDword(HKEY_CURRENT_USER, L"Software\\PrismZip\\Options", L"ContextMenuEnabled", 0);
                ::RegDeleteTreeW(HKEY_CURRENT_USER, L"Software\\Classes\\*\\shell\\PrismZip");
                ::RegDeleteTreeW(HKEY_CURRENT_USER, L"Software\\Classes\\Directory\\shell\\PrismZip");
                ::RegDeleteTreeW(HKEY_CURRENT_USER, (std::wstring(L"Software\\Classes\\CLSID\\") + kClsid).c_str());
            }

            ::SHChangeNotify(SHCNE_ASSOCCHANGED, SHCNF_IDLIST, nullptr, nullptr);
            return true;
        };

        auto& CtxMenuCard = Col.Add<lg::SettingsCard>(
            lgx::Loc(L"Explorer Context Menu", L"资源管理器右键菜单"),
            lg::Icon::LayoutGrid);
        CtxMenuCard.Description(lgx::Loc(
            L"Show PrismZip cascading menu in File Explorer right-click menu",
            L"在资源管理器右键菜单中启用 PrismZip 菜单并自定义显示项目"));
        CtxMenuCard.Actions().Add<lg::Button>(
            lgx::Loc(L"Items", L"菜单项"),
            lg::GlassSize::Small)
            .OnClick([this]() { CmdOpenContextMenuSettings(); });
        CtxMenuCard.Actions().Add<lg::Switch>(IsShellExtRegistered())
            .SizeClass(lg::SwitchSize::Small)
            .OnToggle([this, SetShellExtEnabled](bool On)
            {
                const bool Ok = SetShellExtEnabled(On);
                if (!Ok)
                {
                    Toast->Error(
                        lgx::Loc(L"Context Menu", L"右键菜单"),
                        lgx::Loc(L"NanaZip.ShellExtension.dll not found.", L"未找到 NanaZip.ShellExtension.dll。"));
                }
                else
                {
                    Toast->Info(
                        lgx::Loc(L"Context Menu", L"右键菜单"),
                        On ? lgx::Loc(L"Enabled in File Explorer", L"已启用资源管理器右键菜单")
                           : lgx::Loc(L"Disabled", L"已关闭资源管理器右键菜单"));
                }
            });

        // System file associations
        auto& AssocCard = Col.Add<lg::SettingsCard>(
            lgx::Loc(L"System File Associations", L"系统文件关联"),
            lg::Icon::Link02);
        AssocCard.Description(lgx::Loc(
            L"Configure default archive formats in Windows Settings",
            L"在 Windows 系统默认应用中设置压缩格式关联"));
        AssocCard.Actions().Add<lg::Button>(
            lgx::Loc(L"Default Apps", L"打开系统设置"),
            lg::GlassSize::Small)
            .Icon(lg::Icon::ArrowUpRight01, true)
            .OnClick([this]()
            {
                auto WriteSz = [](HKEY Root, const std::wstring& SubKey, LPCWSTR Name, const std::wstring& Val)
                {
                    HKEY Key = nullptr;
                    if (ERROR_SUCCESS == ::RegCreateKeyExW(
                        Root, SubKey.c_str(), 0, nullptr, REG_OPTION_NON_VOLATILE,
                        KEY_WRITE, nullptr, &Key, nullptr))
                    {
                        ::RegSetValueExW(
                            Key, Name, 0, REG_SZ,
                            reinterpret_cast<const BYTE*>(Val.c_str()),
                            static_cast<DWORD>((Val.size() + 1) * sizeof(wchar_t)));
                        ::RegCloseKey(Key);
                    }
                };

                wchar_t ExeBuf[MAX_PATH * 4]{};
                const DWORD Len = ::GetModuleFileNameW(nullptr, ExeBuf, static_cast<DWORD>(std::size(ExeBuf)));
                if (Len > 0)
                {
                    const std::wstring ExePath(ExeBuf, Len);
                    std::wstring ExeDir = ExePath;
                    const size_t Slash = ExeDir.find_last_of(L"\\/");
                    if (Slash != std::wstring::npos)
                    {
                        ExeDir.resize(Slash);
                    }
                    const std::wstring IconDir = ExeDir + L"\\Assets\\FileIcons\\";
                    const std::wstring FallbackArchiveIcon = IconDir + L"archive.ico";
                    const bool HasFallbackArchive =
                        (::GetFileAttributesW(FallbackArchiveIcon.c_str()) != INVALID_FILE_ATTRIBUTES);

                    struct ExtIconEntry
                    {
                        const wchar_t* Ext;
                        const wchar_t* Icon;
                        const wchar_t* Label;
                    };
                    static constexpr ExtIconEntry kExts[] = {
                        { L".zip", L"zip", L"ZIP" }, { L".7z",  L"7z",  L"7Z"  },
                        { L".rar", L"rar", L"RAR" }, { L".tar", L"tar", L"TAR" },
                        { L".gz",  L"gz",  L"GZ"  }, { L".tgz", L"tar", L"TGZ" },
                        { L".xz",  L"xz",  L"XZ"  }, { L".txz", L"tar", L"TXZ" },
                        { L".zst", L"zst", L"ZST" }, { L".bz2", L"bz2", L"BZ2" },
                        { L".iso", L"iso", L"ISO" }, { L".cab", L"cab", L"CAB" },
                        { L".wim", L"wim", L"WIM" }, { L".dmg", L"dmg", L"DMG" },
                        { L".lz4", L"lz4", L"LZ4" }, { L".001", L"001", L"001" }
                    };

                    const std::wstring OpenCmd = L"\"" + ExePath + L"\" \"%1\"";
                    WriteSz(HKEY_CURRENT_USER, L"Software\\PrismZip\\Capabilities", L"ApplicationName", L"PrismZip");
                    WriteSz(HKEY_CURRENT_USER, L"Software\\PrismZip\\Capabilities", L"ApplicationDescription",
                        L"PrismZip LiquidGlass Archive Manager");
                    WriteSz(HKEY_CURRENT_USER, L"Software\\RegisteredApplications", L"PrismZip",
                        L"Software\\PrismZip\\Capabilities");

                    for (const auto& Entry : kExts)
                    {
                        const std::wstring ProgId = std::wstring(L"PrismZip") + Entry.Ext;
                        const std::wstring ClassKey = std::wstring(L"Software\\Classes\\") + ProgId;
                        std::wstring IconPath = IconDir + Entry.Icon + L".ico";
                        if (::GetFileAttributesW(IconPath.c_str()) == INVALID_FILE_ATTRIBUTES)
                        {
                            IconPath = HasFallbackArchive ? FallbackArchiveIcon : (ExePath + L",0");
                        }

                        WriteSz(HKEY_CURRENT_USER, ClassKey, nullptr,
                            std::wstring(L"PrismZip ") + Entry.Label + L" Archive");
                        WriteSz(HKEY_CURRENT_USER, ClassKey + L"\\DefaultIcon", nullptr, IconPath);
                        WriteSz(HKEY_CURRENT_USER, ClassKey + L"\\shell\\open\\command", nullptr, OpenCmd);
                        WriteSz(HKEY_CURRENT_USER, L"Software\\PrismZip\\Capabilities\\FileAssociations",
                            Entry.Ext, ProgId);

                        HKEY OpenWithKey = nullptr;
                        const std::wstring OpenWithPath =
                            std::wstring(L"Software\\Classes\\") + Entry.Ext + L"\\OpenWithProgids";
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

                HINSTANCE Res = ::ShellExecuteW(
                    g_HWND,
                    L"open",
                    L"ms-settings:defaultapps?registeredAppUser=PrismZip",
                    nullptr,
                    nullptr,
                    SW_SHOWNORMAL);
                if (reinterpret_cast<INT_PTR>(Res) <= 32)
                {
                    ::ShellExecuteW(
                        g_HWND,
                        L"open",
                        L"ms-settings:defaultapps",
                        nullptr,
                        nullptr,
                        SW_SHOWNORMAL);
                }
            });

        Col.Add<lg::Divider>();

        // Online Update section (Auto-check toggle + Check Now button with incremental delta support)
        AutoCheckUpdate = PrismZip::Updater::LoadAutoCheckUpdate();
        auto& AutoUpdCard = Col.Add<lg::SettingsCard>(
            lgx::Loc(L"Automatic Update Check", L"自动检查更新"),
            lg::Icon::ArrowReloadHorizontal);
        AutoUpdCard.Description(lgx::Loc(
            L"Check GitHub Releases on startup (supports incremental delta updates)",
            L"启动时自动检查 GitHub 新版本（支持文件级增量更新）"));
        AutoUpdCard.Actions().Add<lg::Switch>(AutoCheckUpdate)
            .SizeClass(lg::SwitchSize::Small)
            .OnToggle([this](bool On)
            {
                AutoCheckUpdate = On;
                PrismZip::Updater::SaveAutoCheckUpdate(On);
                Toast->Info(
                    lgx::Loc(L"Online Update", L"在线更新"),
                    On ? lgx::Loc(L"Automatic update check enabled", L"已开启自动检查更新")
                       : lgx::Loc(L"Automatic update check disabled", L"已关闭自动检查更新"));
            });

        auto& CheckUpdCard = Col.Add<lg::SettingsCard>(
            lgx::Loc(L"Online Update", L"在线更新"),
            lg::Icon::Download01);
        SettingsUpdateCard = &CheckUpdCard;
        CheckUpdCard.Description(
            std::wstring(lgx::Loc(L"Current v", L"当前版本 v")) +
            PrismZip::Updater::kCurrentVersion +
            std::wstring(lgx::Loc(L" · File-level incremental updates", L" · 支持增量更新仅下载变更文件")));
        SettingsCheckUpdateBtn = &CheckUpdCard.Actions().Add<lg::Button>(
            lgx::Loc(L"Check Now", L"立即检查更新"),
            lg::GlassSize::Small);
        SettingsCheckUpdateBtn->Icon(lg::Icon::ArrowReloadHorizontal, false)
            .OnClick([this]()
            {
                if (HasAvailableUpdate)
                {
                    ShowUpdateDialog(PendingUpdatePlan);
                    StartUpdateDownload();
                }
                else
                {
                    CmdCheckForUpdates(false, false);
                }
            });
        SyncUpdateButtonsUI();
    }

    void LiquidGlassFileManager::BuildAboutDialog()
    {
        if (AboutDialog)
        {
            return;
        }
        AboutDialog = &Host->Add<lg::ContentDialog>();
        AboutDialog->Title(lgx::Loc(L"About PrismZip", L"关于 PrismZip"))
            .Width(480.0f)
            .ShowActions(false)
            .DismissOnOutside(true);

        auto& Col = AboutDialog->Content();
        Col.Spacing(12.0f);

        auto& Card = Col.Add<lg::Card>();
        Card.Radius(18.0f).Padding(18.0f).Spacing(10.0f);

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
            Header.Add<lg::IconView>(lg::Icon::Archive).Tile(lg::Color::Hex(0x1B85F5));
        }

        auto& TitleCol = Header.Add<lg::Column>();
        TitleCol.Spacing(3.0f);
        auto& TitleRow = TitleCol.Add<lg::Row>();
        TitleRow.Spacing(8.0f);
        TitleRow.Add<lg::Label>(L"PrismZip", lg::TextRole::Title);
        TitleRow.Add<lg::Label>(
            std::wstring(L"v") + PrismZip::Updater::kCurrentVersion,
            lg::TextRole::Caption)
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

        AboutUpdateStatusLabel = &Card.Add<lg::Label>(L"", lg::TextRole::Caption);
        AboutUpdateStatusLabel->Tone(lg::LabelTone::Secondary)
            .Wrap(false)
            .MinSize({ 0.0f, 18.0f })
            .MaxSize({ 0.0f, 18.0f });

        AboutDialog->OnClosed([this](bool)
        {
            if (AboutUpdateStatusLabel)
            {
                AboutUpdateStatusLabel->Text(L"");
            }
        });

        auto& Footer = Col.Add<lg::Row>();
        Footer.Spacing(10.0f);

        AboutCheckUpdateBtn = &Footer.Add<lg::Button>(
            lgx::Loc(L"Check for Updates", L"检查更新"),
            lg::GlassSize::Small);
        AboutCheckUpdateBtn->Icon(lg::Icon::ArrowReloadHorizontal, false)
            .OnClick([this]()
            {
                if (HasAvailableUpdate)
                {
                    if (AboutDialog) AboutDialog->Close();
                    ShowUpdateDialog(PendingUpdatePlan);
                    StartUpdateDownload();
                }
                else
                {
                    CmdCheckForUpdates(false, true);
                }
            });

        Footer.Add<lg::Spacer>();

        AboutOkBtn = &Footer.Add<lg::Button>(lgx::Loc(L"OK", L"确定"), lg::GlassSize::Small);
        AboutOkBtn->OnClick([this]()
        {
            if (AboutDialog) AboutDialog->Close();
        });
    }

    void LiquidGlassFileManager::CmdOpenAbout()
    {
        BuildAboutDialog();
        if (AboutUpdateStatusLabel)
        {
            AboutUpdateStatusLabel->Text(L"");
        }
        SyncUpdateButtonsUI();
        if (AboutDialog)
        {
            AboutDialog->Open();
        }
    }

    void LiquidGlassFileManager::SyncUpdateButtonsUI()
    {
        const bool Checking = UpdateChecking.load();
        const lg::Color Accent = lg::Color::Hex(0x1B85F5);

        std::wstring AvailSummary;
        if (HasAvailableUpdate)
        {
            AvailSummary = std::wstring(lgx::Loc(L"Update available: v", L"发现新版本 v")) +
                PendingUpdatePlan.LatestVersion;
            if (PendingUpdatePlan.IsIncremental && !PendingUpdatePlan.DeltaFiles.empty())
            {
                AvailSummary += std::wstring(lgx::Loc(L" (delta ", L"（增量仅需 ")) +
                    lgx::FormatBytes(PendingUpdatePlan.DeltaDownloadBytes, true) +
                    std::wstring(lgx::Loc(L")", L"）"));
            }
        }

        if (SettingsCheckUpdateBtn)
        {
            SettingsCheckUpdateBtn->Enabled(!Checking);
            if (Checking)
            {
                SettingsCheckUpdateBtn->Text(lgx::Loc(L"Checking...", L"检查中..."))
                    .Icon(lg::Icon::ArrowReloadHorizontal, false)
                    .Selected(false);
            }
            else if (HasAvailableUpdate)
            {
                SettingsCheckUpdateBtn->Text(lgx::Loc(L"Update Now", L"立即更新"))
                    .Icon(lg::Icon::Download01, false)
                    .Selected(true, Accent);
            }
            else
            {
                SettingsCheckUpdateBtn->Text(lgx::Loc(L"Check Now", L"立即检查更新"))
                    .Icon(lg::Icon::ArrowReloadHorizontal, false)
                    .Selected(false);
            }
        }
        if (SettingsUpdateCard)
        {
            if (HasAvailableUpdate)
            {
                SettingsUpdateCard->Description(AvailSummary);
            }
            else
            {
                SettingsUpdateCard->Description(
                    std::wstring(lgx::Loc(L"Current v", L"当前版本 v")) +
                    PrismZip::Updater::kCurrentVersion +
                    std::wstring(lgx::Loc(L" · File-level incremental updates", L" · 支持增量更新仅下载变更文件")));
            }
        }

        if (AboutCheckUpdateBtn)
        {
            AboutCheckUpdateBtn->Enabled(!Checking);
            if (Checking)
            {
                AboutCheckUpdateBtn->Text(lgx::Loc(L"Checking...", L"检查中..."))
                    .Icon(lg::Icon::ArrowReloadHorizontal, false)
                    .Selected(false);
            }
            else if (HasAvailableUpdate)
            {
                AboutCheckUpdateBtn->Text(lgx::Loc(L"Update Now", L"立即更新"))
                    .Icon(lg::Icon::Download01, false)
                    .Selected(true, Accent);
            }
            else
            {
                AboutCheckUpdateBtn->Text(lgx::Loc(L"Check for Updates", L"检查更新"))
                    .Icon(lg::Icon::ArrowReloadHorizontal, false)
                    .Selected(false);
            }
        }
        if (AboutOkBtn)
        {
            AboutOkBtn->Selected(!HasAvailableUpdate, Accent);
        }
    }

    void LiquidGlassFileManager::BuildUpdateDialog()
    {
        if (UpdateDialog)
        {
            return;
        }
        UpdateDialog = &Host->Add<lg::ContentDialog>();
        UpdateDialog->Width(460.0f)
            .ShowActions(false)
            .DismissOnOutside(false);

        auto& Col = UpdateDialog->Content();
        Col.Spacing(12.0f);

        auto& BadgeCard = Col.Add<lg::Card>();
        BadgeCard.Radius(16.0f).Padding(14.0f).Spacing(6.0f);
        UpdateBadgeLabel = &BadgeCard.Add<lg::Label>(L"", lg::TextRole::BodyStrong);
        UpdateBadgeLabel->Wrap(true);
        UpdateNotesLabel = &BadgeCard.Add<lg::Label>(L"", lg::TextRole::Caption);
        UpdateNotesLabel->Tone(lg::LabelTone::Secondary).Wrap(true).MaxLines(8);

        UpdateProgressBar = &Col.Add<lg::Progress>(0.0f);
        UpdateProgressBar->Grow(1).ShowValue(true)
            .AccentColor(lg::Color::Hex(0x1B85F5))
            .CompleteWave(true)
            .Visible(false);

        UpdateStatusLabel = &Col.Add<lg::Label>(L"", lg::TextRole::Caption);
        UpdateStatusLabel->Tone(lg::LabelTone::Secondary).Visible(false);

        auto& BtnRow = Col.Add<lg::Row>();
        BtnRow.Spacing(8.0f);

        UpdateReleaseBtn = &BtnRow.Add<lg::Button>(
            lgx::Loc(L"Release Page", L"发布页"),
            lg::GlassSize::Small);
        UpdateReleaseBtn->Quiet(true)
            .Icon(lg::Icon::ArrowUpRight01, true)
            .OnClick([this]()
            {
                const std::wstring Url = PendingUpdatePlan.HtmlUrl.empty()
                    ? std::wstring(PrismZip::Updater::kReleasesPageUrl)
                    : PendingUpdatePlan.HtmlUrl;
                ::ShellExecuteW(g_HWND, L"open", Url.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
            });

        BtnRow.Add<lg::Spacer>();

        UpdateCancelBtn = &BtnRow.Add<lg::Button>(
            lgx::Loc(L"Later", L"稍后再说"),
            lg::GlassSize::Small);
        UpdateCancelBtn->OnClick([this]()
        {
            if (UpdateDownloading.load())
            {
                UpdateCancelFlag.store(true);
                if (UpdateStatusLabel)
                {
                    UpdateStatusLabel->Text(lgx::Loc(L"Canceling...", L"正在取消..."));
                }
            }
            else if (UpdateDialog)
            {
                UpdateDialog->Close();
            }
        });

        UpdateStartBtn = &BtnRow.Add<lg::Button>(
            lgx::Loc(L"Update Now", L"立即更新"),
            lg::GlassSize::Small);
        UpdateStartBtn->Selected(true, lg::Color::Hex(0x1B85F5))
            .Icon(lg::Icon::Download01, false)
            .OnClick([this]() { StartUpdateDownload(); });
    }

    void LiquidGlassFileManager::ShowUpdateDialog(const PrismZip::Updater::UpdatePlan& Plan)
    {
        BuildUpdateDialog();
        if (!UpdateDialog) return;

        PendingUpdatePlan = Plan;
        UpdateDialog->Title(
            std::wstring(lgx::Loc(L"Update Available: v", L"发现新版本 v")) + Plan.LatestVersion);
        UpdateDialog->Description(
            std::wstring(lgx::Loc(L"Current version v", L"当前版本 v")) + Plan.CurrentVersion +
            L"  →  v" + Plan.LatestVersion);

        if (Plan.IsIncremental && !Plan.DeltaFiles.empty())
        {
            std::wstring Summary = std::wstring(lgx::Loc(L"Incremental Delta Update: ", L"增量更新：仅需下载 ")) +
                std::to_wstring(Plan.DeltaFiles.size()) + L"/" +
                std::to_wstring(Plan.TotalManifestFiles) +
                std::wstring(lgx::Loc(L" changed files (", L" 个变更文件（")) +
                lgx::FormatBytes(Plan.DeltaDownloadBytes, true) +
                std::wstring(lgx::Loc(L")", L"）"));
            if (Plan.FullPackageBytes > Plan.DeltaDownloadBytes && Plan.FullPackageBytes > 0)
            {
                const int SavedPct = static_cast<int>(
                    ((Plan.FullPackageBytes - Plan.DeltaDownloadBytes) * 100ULL) / Plan.FullPackageBytes);
                if (SavedPct > 0)
                {
                    Summary += std::wstring(lgx::Loc(L" · saves ", L" · 节省 ")) +
                        std::to_wstring(SavedPct) +
                        std::wstring(lgx::Loc(L"% traffic", L"% 流量"));
                }
            }
            UpdateBadgeLabel->Text(Summary);
            UpdateStartBtn->Text(lgx::Loc(L"Delta Update", L"立即增量更新"));
        }
        else if (!Plan.InstallerUrl.empty())
        {
            std::wstring Summary = std::wstring(lgx::Loc(L"Full Installer Update (", L"标准安装包更新（")) +
                (Plan.InstallerSize > 0 ? lgx::FormatBytes(Plan.InstallerSize, true) : std::wstring(L"x64")) +
                std::wstring(lgx::Loc(L")", L"）"));
            UpdateBadgeLabel->Text(Summary);
            UpdateStartBtn->Text(lgx::Loc(L"Download & Update", L"下载并更新"));
        }
        else
        {
            UpdateBadgeLabel->Text(lgx::Loc(
                L"New release is available on GitHub Releases.",
                L"GitHub 发布页已提供新版本下载。"));
            UpdateStartBtn->Text(lgx::Loc(L"Open Release Page", L"前往发布页"));
        }

        std::wstring Notes = Plan.ReleaseNotes;
        if (Notes.empty())
        {
            Notes = std::wstring(lgx::Loc(L"No release notes provided.", L"此版本未提供更新说明。"));
        }
        else if (Notes.size() > 600)
        {
            Notes.resize(600);
            Notes += L"...";
        }
        UpdateNotesLabel->Text(Notes);

        UpdateProgressBar->Visible(false);
        UpdateProgressBar->Value(0.0f);
        UpdateStatusLabel->Visible(false);
        UpdateStartBtn->Enabled(true);
        UpdateCancelBtn->Text(lgx::Loc(L"Later", L"稍后再说"));

        if (SettingsDrawer) SettingsDrawer->Close();
        UpdateDialog->Open();
    }

    void LiquidGlassFileManager::StartUpdateDownload()
    {
        if (UpdateDownloading.load()) return;

        if (!PendingUpdatePlan.IsIncremental && PendingUpdatePlan.InstallerUrl.empty())
        {
            const std::wstring Url = PendingUpdatePlan.HtmlUrl.empty()
                ? std::wstring(PrismZip::Updater::kReleasesPageUrl)
                : PendingUpdatePlan.HtmlUrl;
            ::ShellExecuteW(g_HWND, L"open", Url.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
            if (UpdateDialog) UpdateDialog->Close();
            return;
        }

        if (UpdateWorkerThread.joinable())
        {
            UpdateWorkerThread.join();
        }

        UpdateDownloading.store(true);
        UpdateCancelFlag.store(false);
        UpdateStartBtn->Enabled(false);
        UpdateCancelBtn->Text(lgx::Loc(L"Cancel", L"取消"));
        UpdateProgressBar->Value(0.02f);
        UpdateProgressBar->Visible(true);
        UpdateStatusLabel->Text(lgx::Loc(L"Connecting to GitHub...", L"正在连接下载服务器..."));
        UpdateStatusLabel->Visible(true);

        const auto Plan = PendingUpdatePlan;
        const std::wstring AppDir = PrismZip::Updater::GetCurrentAppDirectory();
        auto Disp = Win->Dispatcher();

        UpdateWorkerThread = std::thread([this, Plan, AppDir, Disp]()
        {
            std::wstring ApplyScript;
            std::wstring Err;
            const bool Ok = PrismZip::Updater::DownloadAndStageUpdate(
                Plan,
                AppDir,
                UpdateCancelFlag,
                [Disp, this](float Ratio, const std::wstring& Detail)
                {
                    Disp.Post([this, Ratio, Detail]()
                    {
                        if (UpdateProgressBar) UpdateProgressBar->Value(Ratio);
                        if (UpdateStatusLabel) UpdateStatusLabel->Text(Detail);
                    });
                },
                ApplyScript,
                Err);

            Disp.Post([this, Ok, ApplyScript, Err]()
            {
                UpdateDownloading.store(false);
                if (Ok)
                {
                    if (PrismZip::Updater::LaunchStagedUpdater(ApplyScript))
                    {
                        if (UpdateDialog) UpdateDialog->Close();
                        if (Win) Win->Close();
                        return;
                    }
                    if (UpdateStatusLabel)
                    {
                        UpdateStatusLabel->Text(lgx::Loc(
                            L"Failed to launch update applier.",
                            L"启动更新应用进程失败。"));
                    }
                }
                else
                {
                    if (UpdateStatusLabel) UpdateStatusLabel->Text(Err);
                }
                if (UpdateStartBtn) UpdateStartBtn->Enabled(true);
                if (UpdateCancelBtn) UpdateCancelBtn->Text(lgx::Loc(L"Close", L"关闭"));
            });
        });
    }

    void LiquidGlassFileManager::CmdCheckForUpdates(bool SilentAuto, bool FromAbout)
    {
        if (UpdateChecking.load() || UpdateDownloading.load())
        {
            if (!SilentAuto && Toast)
            {
                Toast->Info(
                    lgx::Loc(L"Online Update", L"在线更新"),
                    lgx::Loc(L"Update check already in progress...", L"正在检查更新，请稍候..."));
            }
            return;
        }

        if (UpdateWorkerThread.joinable())
        {
            UpdateWorkerThread.join();
        }

        UpdateChecking.store(true);
        SyncUpdateButtonsUI();
        if (FromAbout && AboutUpdateStatusLabel)
        {
            AboutUpdateStatusLabel->Tone(lg::LabelTone::Secondary)
                .Text(lgx::Loc(L"Checking GitHub for updates...", L"正在检查 GitHub 最新版本..."))
                .Visible(true);
        }
        if (!SilentAuto && !FromAbout && Toast)
        {
            Toast->Info(
                lgx::Loc(L"Online Update", L"在线更新"),
                lgx::Loc(L"Checking GitHub for updates...", L"正在检查 GitHub 最新版本..."));
        }

        const std::wstring AppDir = PrismZip::Updater::GetCurrentAppDirectory();
        auto Disp = Win->Dispatcher();

        UpdateWorkerThread = std::thread([this, AppDir, SilentAuto, FromAbout, Disp]()
        {
            auto Plan = PrismZip::Updater::CheckForUpdates(AppDir);
            if (Plan.Status != PrismZip::Updater::CheckStatus::NetworkError)
            {
                PrismZip::Updater::MarkAutoCheckCompleted();
            }

            Disp.Post([this, Plan = std::move(Plan), SilentAuto, FromAbout]()
            {
                UpdateChecking.store(false);

                if (Plan.Status == PrismZip::Updater::CheckStatus::UpdateAvailable)
                {
                    PendingUpdatePlan = Plan;
                    HasAvailableUpdate = true;
                    SyncUpdateButtonsUI();
                    if (FromAbout && AboutUpdateStatusLabel)
                    {
                        std::wstring AvailSummary =
                            std::wstring(lgx::Loc(L"Update available: v", L"发现新版本 v")) +
                            Plan.LatestVersion;
                        if (Plan.IsIncremental && !Plan.DeltaFiles.empty())
                        {
                            AvailSummary += std::wstring(lgx::Loc(L" (delta ", L"（增量仅需 ")) +
                                lgx::FormatBytes(Plan.DeltaDownloadBytes, true) +
                                std::wstring(lgx::Loc(L")", L"）"));
                        }
                        AboutUpdateStatusLabel->Tone(lg::LabelTone::Accent).Text(AvailSummary);
                    }
                    else if (!FromAbout)
                    {
                        ShowUpdateDialog(Plan);
                    }
                }
                else if (Plan.Status == PrismZip::Updater::CheckStatus::UpToDate)
                {
                    HasAvailableUpdate = false;
                    SyncUpdateButtonsUI();
                    const std::wstring Msg =
                        std::wstring(lgx::Loc(L"PrismZip v", L"当前版本 PrismZip v")) +
                        PrismZip::Updater::kCurrentVersion +
                        std::wstring(lgx::Loc(L" is up to date.", L" 已是最新。"));
                    if (FromAbout && AboutUpdateStatusLabel)
                    {
                        AboutUpdateStatusLabel->Tone(lg::LabelTone::Success).Text(Msg);
                    }
                    else if (!SilentAuto && Toast)
                    {
                        Toast->Success(lgx::Loc(L"Up to Date", L"已是最新版本"), Msg);
                    }
                }
                else
                {
                    SyncUpdateButtonsUI();
                    if (FromAbout && AboutUpdateStatusLabel)
                    {
                        AboutUpdateStatusLabel->Tone(lg::LabelTone::Danger).Text(Plan.ErrorMessage);
                    }
                    else if (!SilentAuto && Toast)
                    {
                        Toast->Error(
                            lgx::Loc(L"Update Check Failed", L"检查更新失败"),
                            Plan.ErrorMessage);
                    }
                }
            });
        });
    }

    void LiquidGlassFileManager::BuildContextMenuDrawer()
    {
        if (ContextMenuDrawer)
        {
            return;
        }
        ContextMenuDrawer = &Host->Add<lg::Drawer>();
        ContextMenuDrawer->Title(lgx::Loc(L"Context Menu Items", L"右键菜单项设置"))
            .Side(lg::DrawerSide::Right)
            .Width(420.0f)
            .DismissOnOutside(true);

        auto& Col = ContextMenuDrawer->Content();
        Col.Spacing(10.0f);

        Col.Add<lg::Label>(
            lgx::Loc(L"Select items to display in the Explorer context menu:", L"选择在右键菜单中显示的项目："),
            lg::TextRole::Body)
            .Tone(lg::LabelTone::Secondary);

        struct CtxItemDef
        {
            UInt32 Flag;
            const wchar_t* En;
            const wchar_t* Zh;
        };
        static constexpr CtxItemDef kItems[] = {
            { NContextMenuFlags::kOpen,               L"Open archive",                    L"打开压缩包" },
            { NContextMenuFlags::kTest,               L"Test archive",                    L"测试压缩包" },
            { NContextMenuFlags::kExtract,            L"Extract files...",                L"提取文件..." },
            { NContextMenuFlags::kExtractHere,        L"Extract Here",                    L"提取到当前位置" },
            { NContextMenuFlags::kExtractHereSmart,   L"Extract Here (Smart)",            L"提取到当前位置(智能)" },
            { NContextMenuFlags::kExtractTo,          L"Extract to <Folder>",             L"提取到 <文件夹>" },
            { NContextMenuFlags::kCompress,           L"Add to archive...",               L"添加到压缩包..." },
            { NContextMenuFlags::kCompressTo7z,       L"Add to <Archive>.7z",             L"添加到 <档案>.7z" },
            { NContextMenuFlags::kCompressToZip,      L"Add to <Archive>.zip",            L"添加到 <档案>.zip" },
            { NContextMenuFlags::kCompressEmail,      L"Compress and email...",           L"压缩并邮寄..." },
            { NContextMenuFlags::kCompressTo7zEmail,  L"Compress <Archive>.7z and email", L"压缩 <档案>.7z 并邮寄" },
            { NContextMenuFlags::kCompressToZipEmail, L"Compress <Archive>.zip and email",L"压缩 <档案>.zip 并邮寄" },
            { NContextMenuFlags::kCRC,                L"HASH (CRC / SHA)",                L"HASH" }
        };

        auto LoadFlags = []() -> UInt32
        {
            CContextMenuInfo Info;
            Info.Load();
            return Info.Flags;
        };
        auto SaveFlags = [](UInt32 Flags)
        {
            CContextMenuInfo Info;
            Info.Load();
            Info.Flags = Flags;
            Info.Flags_Def = true;
            Info.Save();
        };

        auto FlagsState = std::make_shared<UInt32>(LoadFlags());
        auto Checkboxes = std::make_shared<std::vector<std::pair<UInt32, lg::Checkbox*>>>();

        auto& ListCard = Col.Add<lg::Card>();
        ListCard.Radius(18.0f).Padding(14.0f).Spacing(8.0f);

        for (const auto& Item : kItems)
        {
            const bool Checked = ((*FlagsState) & Item.Flag) != 0;
            auto& Cb = ListCard.Add<lg::Checkbox>(lgx::Loc(Item.En, Item.Zh), Checked);
            Cb.SizeClass(lg::CheckboxSize::Small)
              .OnChange([FlagsState, SaveFlags, Flag = Item.Flag](bool On)
              {
                  if (On)
                  {
                      *FlagsState |= Flag;
                  }
                  else
                  {
                      *FlagsState &= ~Flag;
                  }
                  SaveFlags(*FlagsState);
              });
            Checkboxes->emplace_back(Item.Flag, &Cb);
        }

        auto& Actions = ContextMenuDrawer->Actions();
        Actions.Spacing(8.0f);
        Actions.Add<lg::Button>(lgx::Loc(L"Select All", L"全选"), lg::GlassSize::Small)
            .OnClick([FlagsState, Checkboxes, SaveFlags]()
            {
                UInt32 All = 0;
                for (const auto& Pair : *Checkboxes)
                {
                    All |= Pair.first;
                    Pair.second->Checked(true);
                }
                *FlagsState = All;
                SaveFlags(All);
            });
        Actions.Add<lg::Button>(lgx::Loc(L"Essential", L"常用精简"), lg::GlassSize::Small)
            .OnClick([FlagsState, Checkboxes, SaveFlags]()
            {
                const UInt32 Essential =
                    NContextMenuFlags::kOpen |
                    NContextMenuFlags::kExtract |
                    NContextMenuFlags::kExtractHereSmart |
                    NContextMenuFlags::kExtractTo |
                    NContextMenuFlags::kCompress |
                    NContextMenuFlags::kCompressTo7z |
                    NContextMenuFlags::kCompressToZip |
                    NContextMenuFlags::kCRC;
                *FlagsState = Essential;
                for (const auto& Pair : *Checkboxes)
                {
                    Pair.second->Checked((Essential & Pair.first) != 0);
                }
                SaveFlags(Essential);
            });
        Actions.Add<lg::Spacer>();
        Actions.Add<lg::Button>(lgx::Loc(L"Close", L"关闭"), lg::GlassSize::Small)
            .OnClick([this]() { ContextMenuDrawer->Close(); });
    }

    void LiquidGlassFileManager::CmdOpenContextMenuSettings()
    {
        if (!ContextMenuDrawer)
        {
            BuildContextMenuDrawer();
        }
        if (ContextMenuDrawer)
        {
            if (SettingsDrawer)
            {
                SettingsDrawer->Close();
            }
            ContextMenuDrawer->Open();
        }
    }

    void LiquidGlassFileManager::BuildVaultDrawer()
    {
        if (VaultDrawer)
        {
            return;
        }
        VaultDrawer = &Host->Add<lg::Drawer>();
        VaultDrawer->Title(lgx::Loc(L"Password Vault", L"密码保险库"))
            .Side(lg::DrawerSide::Right)
            .Width(420.0f)
            .DismissOnOutside(true);

        VaultListCol = &VaultDrawer->Content();
        VaultListCol->Spacing(10.0f);

        auto& Actions = VaultDrawer->Actions();
        Actions.Spacing(8.0f);
        Actions.Add<lg::Button>(lgx::Loc(L"Lock Vault", L"立即锁定"), lg::GlassSize::Small)
            .Icon(lg::Icon::SquareLock02, false)
            .OnClick([this]()
            {
                NanaZip::Vault::VaultCore::GetSession().Lock();
                Toast->Info(lgx::Loc(L"Vault Locked", L"密码保险库已锁定"), L"");
            });
        Actions.Add<lg::Spacer>();
        Actions.Add<lg::Button>(lgx::Loc(L"Close", L"关闭"), lg::GlassSize::Small)
            .OnClick([this]() { VaultDrawer->Close(); });
    }

    void LiquidGlassFileManager::RebuildVaultDrawerList()
    {
        if (!VaultListCol)
        {
            return;
        }
        VaultListCol->Clear();

        const auto Cfg = NanaZip::Vault::VaultSettings::Load();
        if (!Cfg.Enabled)
        {
            VaultListCol->Add<lg::EmptyState>(
                lg::Icon::LockPassword,
                lgx::Loc(L"Vault is turned off", L"密码保险库未开启"),
                lgx::Loc(L"Enable Password Vault in Settings to manage saved archive passwords.",
                         L"请在设置中启用密码保险库以管理压缩包密码。"));
            return;
        }

        const auto Entries = NanaZip::Vault::VaultCore::QueryAllPasswordSuggestions();
        if (Entries.empty())
        {
            VaultListCol->Add<lg::EmptyState>(
                lg::Icon::SquareUnlock02,
                lgx::Loc(L"No saved passwords", L"暂无已保存密码"),
                lgx::Loc(L"Check \"Save password to Vault\" when opening an encrypted archive.",
                         L"打开加密压缩包时勾选“保存到密码保险库”即可自动记录。"));
            return;
        }

        for (const auto& Entry : Entries)
        {
            auto& Card = VaultListCol->Add<lg::Card>();
            Card.Padding(12.0f).Spacing(6.0f);
            auto& Row = Card.Add<lg::Row>();
            Row.Spacing(8.0f);
            Row.Add<lg::IconView>(lg::Icon::LockPassword).Bead();
            Row.Add<lg::Label>(Entry.Label.empty() ? L"(no label)" : Entry.Label, lg::TextRole::BodyStrong).Grow(1);

            const std::wstring Id = Entry.Id;
            Row.Add<lg::Button>(lgx::Loc(L"Copy", L"复制"), lg::GlassSize::Small)
                .Icon(lg::Icon::Copy, false)
                .OnClick([this, Id, ClearMs = Cfg.ClipboardClearMs]()
                {
                    auto Secret = NanaZip::Vault::VaultCore::RevealSuggestionPassword(Id, g_HWND);
                    if (Secret)
                    {
                        lg::clipboard::Text(*Secret);
                        Toast->Success(
                            lgx::Loc(L"Password copied", L"密码已复制"),
                            lgx::Loc(L"Clipboard will clear automatically.", L"剪贴板将在超时后自动清空。"));
                        if (ClearMs > 0 && Win)
                        {
                            const std::wstring Copied = *Secret;
                            Win->SetTimeout(static_cast<float>(ClearMs) / 1000.0f, [Copied]()
                            {
                                if (lg::clipboard::Text() == Copied)
                                {
                                    lg::clipboard::Text(L"");
                                }
                            });
                        }
                    }
                });
        }
    }

    void LiquidGlassFileManager::CmdOpenSettings()
    {
        if (!SettingsDrawer)
        {
            BuildSettingsDrawer();
        }
        if (SettingsDrawer)
        {
            UpdateBackdropSettingsVisibility();
            SettingsDrawer->Open();
        }
    }

    void LiquidGlassFileManager::CmdOpenVault()
    {
        if (!VaultDrawer)
        {
            BuildVaultDrawer();
        }
        RebuildVaultDrawerList();
        if (VaultDrawer)
        {
            VaultDrawer->Open();
        }
    }

    void LiquidGlassFileManager::Run(const std::wstring& InitialPath)
    {
        Appearance = lgx::LoadAppearanceSettings();
        FmSettings.Load();
        AutoOpenInnerTar = ReadRegTarAutoOpen();

        lg::WindowSpec Spec;
        Spec.title = L"PrismZip";
        Spec.size = { 1180.0f, 760.0f };
        Spec.titleBar = false;
        Spec.resizable = true;
        Spec.cornerRadius = 20.0f;

        lg::Window Window(Spec);
        Win = &Window;
        Window.MinSize({ 760.0f, 480.0f });

        auto& DropHost = Window.Root().Add<DropGlassHost>();
        DropHost.OnWindowDrop = [this](std::vector<std::wstring> Paths)
        {
            HandleWindowDroppedFiles(Paths);
        };
        Host = &DropHost;
        Host->Grow(1);
        lgx::ApplyAppearance(*Host, &Window, &Appearance);

        // Custom glass WindowFrame
        Frame = &Host->Add<lg::WindowFrame>(Window);
        Frame->Title(L"PrismZip").ShowMinimize(true).ShowMaximize(true);
        auto AppIcon = lgx::LoadAppIconImage();
        if (!AppIcon.Empty())
        {
            Frame->Icon(AppIcon);
        }
        else
        {
            Frame->Icon(lg::Icon::Archive);
        }

        auto& FrameContent = Frame->Content();
        FrameContent.Spacing(8.0f);
        FrameContent.Add<lg::Spacer>();

        FilterInput = &FrameContent.Add<lg::Input>(lgx::Loc(L"Filter files...", L"筛选当前列表..."), lg::InputSize::Small);
        FilterInput->StartIcon(lg::Icon::Search01).Width(220.0f);
        FilterInput->OnTextChanged([this](std::wstring_view Text)
        {
            CurrentPane().FilterQuery.assign(Text);
            CurrentPane().RefreshTable();
            UpdateChrome();
        });

        const bool InitialDark = lgx::ResolveEffectiveDarkMode(Appearance.Theme);
        ThemeToggleBtn = &FrameContent.Add<lg::Button>(L"", lg::GlassSize::Small);
        ThemeToggleBtn->Icon(InitialDark ? lg::Icon::Sun03 : lg::Icon::Moon, false)
            .Quiet(true)
            .ToolTip(lgx::Loc(L"Toggle Light / Dark theme", L"切换浅色 / 深色主题"))
            .OnClick([this]()
            {
                const bool CurrentlyDark = lgx::ResolveEffectiveDarkMode(Appearance.Theme);
                Appearance.Theme = CurrentlyDark ? lgx::ThemeMode::Light : lgx::ThemeMode::Dark;
                lgx::SaveAppearanceSettings(Appearance);
                ApplyCurrentAppearance();
                ::K7ModernRefreshTheme(g_HWND);
            });

        // Main workspace column
        auto& MainCol = Host->Add<lg::Column>();
        MainCol.Grow(1).Padding(12.0f).Spacing(10.0f);

        // Top LiquidGlass Toolbar row (Toolbar on left, Archive CodePage selector right-aligned)
        auto& TopBarRow = MainCol.Add<lg::Row>();
        TopBarRow.Spacing(8.0f);

        ToolbarSlot = &TopBarRow.Add<lg::Row>();
        RebuildToolbar();

        TopBarRow.Add<lg::Spacer>();

        CodePageSel = &TopBarRow.Add<lg::Select>();
        CodePageSel->SizeClass(lg::GlassSize::Medium).Width(124.0f)
            .Option(L"0", lgx::Loc(L"CP: Auto", L"编码：自动"))
            .Option(L"65001", L"UTF-8")
            .Option(L"936", L"GBK (936)")
            .Option(L"932", L"Shift-JIS")
            .Option(L"950", L"Big5 (950)")
            .Option(L"949", L"EUC-KR")
            .Option(L"1251", L"Win-1251")
            .Option(L"1252", L"Win-1252")
            .Value(L"0")
            .OnValueChange([this](const std::wstring& Val)
            {
                const UINT Cp = static_cast<UINT>(std::wcstoul(Val.c_str(), nullptr, 10));
                if (CurrentPane().IsArchive && CurrentPane().ArchiveCodePage != Cp)
                {
                    CurrentPane().ChangeCodePage(Cp);
                }
            });
        CodePageSel->Visible(false);

        // Panes container (Splitter for single/dual pane；方案 4：启动时仅建主栏，双栏按需懒加载)
        Split = &MainCol.Add<lg::Splitter>();
        Split->Grow(1).Locked(true).MinSizes(0.0f, 0.0f).Ratio(1.0f);

        Panes[0].Build(*Split, this, 0);

        // Bottom LiquidGlass StatusBar
        Status = &MainCol.Add<lg::StatusBar>();
        StatusItemsIdx = Status->Add(L"0 items", lg::StatusBar::Side::Left, lg::Icon::Files01);
        StatusFormatIdx = Status->Add(lgx::Loc(L"File System", L"本地文件系统"), lg::StatusBar::Side::Right, lg::Icon::Archive, [this]()
        {
            CmdInfo();
        });
        StatusThemeIdx = Status->Add(L"MeshGradient", lg::StatusBar::Side::Right, lg::Icon::PaintBoard, [this]()
        {
            CmdOpenSettings();
        });

        // Overlays: Global Glass Tooltip tracker + Toaster + Dialogs（方案 4：设置与密码库抽屉首次打开时懒加载）
        Host->Add<lg::Tooltip>().Track(Window).Delay(0.32f);
        Toast = &Host->Add<lg::Toaster>();
        Toast->Side(lg::ToastSide::Bottom).Align(lg::ToastAlign::End);
        BuildPromptDialogs();

        // Keyboard shortcuts
        Window.BindShortcut(L"Escape", [&]()
        {
            if (CurrentPane().EditingPath)
            {
                CurrentPane().SetPathEditMode(false);
            }
        });
        Window.BindShortcut(L"Ctrl+W", [&]() { Window.Close(); });
        Window.BindShortcut(L"F5", [&]() { CurrentPane().Reload(); });
        Window.BindShortcut(L"F2", [&]() { if (!IsTextInputFocused()) CmdRename(); });
        Window.BindShortcut(L"F7", [&]() { if (!IsTextInputFocused()) CmdNewFolder(); });
        Window.BindShortcut(L"F9", [&]() { SetDualPane(!DualPane); });
        Window.BindShortcut(L"Ctrl+A", [&]() { if (!IsTextInputFocused()) CurrentPane().SelectAll(); });
        Window.BindShortcut(L"Ctrl+C", [&]() { if (!IsTextInputFocused()) CmdEditCopy(false); });
        Window.BindShortcut(L"Ctrl+X", [&]() { if (!IsTextInputFocused()) CmdEditCopy(true); });
        Window.BindShortcut(L"Ctrl+V", [&]() { if (!IsTextInputFocused()) CmdEditPaste(); });
        Window.BindShortcut(L"Ctrl+L", [&]() { CurrentPane().SetPathEditMode(true); });
        Window.BindShortcut(L"Alt+D", [&]() { CurrentPane().SetPathEditMode(true); });
        Window.BindShortcut(L"Alt+Left", [&]() { CurrentPane().GoBack(); });
        Window.BindShortcut(L"Alt+Right", [&]() { CurrentPane().GoForward(); });
        Window.BindShortcut(L"Backspace", [&]() { if (!IsTextInputFocused()) CurrentPane().GoUp(); });
        Window.BindShortcut(L"Delete", [&]() { if (!IsTextInputFocused()) CmdDelete(false); });
        Window.BindShortcut(L"Shift+Delete", [&]() { if (!IsTextInputFocused()) CmdDelete(true); });

        // Handle mouse back/forward thumb buttons (XBUTTON1 / XBUTTON2), dual-pane click activation, & system theme changes.
        Window.OnNativeMessage([this](uint32_t Msg, std::uintptr_t WParam, std::intptr_t LParam)
        {
            if ((Msg == WM_LBUTTONDOWN || Msg == WM_RBUTTONDOWN) && DualPane && g_HWND)
            {
                const UINT Dpi = ::GetDpiForWindow(g_HWND);
                const float Scale = Dpi > 0 ? static_cast<float>(Dpi) / 96.0f : 1.0f;
                const float X = static_cast<float>(static_cast<short>(LOWORD(static_cast<DWORD>(LParam)))) / Scale;
                const float Y = static_cast<float>(static_cast<short>(HIWORD(static_cast<DWORD>(LParam)))) / Scale;
                if (Panes[1].Root && Panes[1].Root->Visible() && Panes[1].Root->AbsoluteBounds().Contains(X, Y))
                {
                    if (ActivePane != 1) SetActivePane(1);
                }
                else if (Panes[0].Root && Panes[0].Root->Visible() && Panes[0].Root->AbsoluteBounds().Contains(X, Y))
                {
                    if (ActivePane != 0) SetActivePane(0);
                }
            }
            else if (Msg == WM_XBUTTONDOWN)
            {
                const WORD Btn = HIWORD(static_cast<DWORD>(WParam));
                if (Btn == XBUTTON1)
                {
                    CurrentPane().GoBack();
                }
                else if (Btn == XBUTTON2)
                {
                    CurrentPane().GoForward();
                }
            }
            else if (Msg == WM_SIZE && WParam == SIZE_MINIMIZED)
            {
                if (Host) Host->TrimResources();
            }
            else if (Msg == WM_ACTIVATE)
            {
                if (LOWORD(static_cast<DWORD>(WParam)) != WA_INACTIVE && Host)
                {
                    Host->WakeMotion();
                }
            }
            else if (Msg == WM_SETTINGCHANGE && Appearance.Theme == lgx::ThemeMode::System)
            {
                ApplyCurrentAppearance();
            }
        });

        Window.OnClosing([&]()
        {
            CloseActivePasswordDialog();
            return true;
        });

        if (!Window.Create())
        {
            return;
        }
        g_HWND = static_cast<HWND>(Window.NativeHandle());
        lgx::ApplyWindowDarkAttribute(g_HWND, InitialDark);
        lgx::CenterWindow(g_HWND, nullptr);

        // Initial navigation
        if (!InitialPath.empty())
        {
            Panes[0].NavigateToPath(InitialPath, true);
        }
        else
        {
            wchar_t UserProfile[MAX_PATH]{};
            if (::GetEnvironmentVariableW(L"USERPROFILE", UserProfile, MAX_PATH) > 0)
            {
                Panes[0].NavigateToPath(UserProfile, true);
            }
            else
            {
                Panes[0].OpenDrives(true);
            }
        }

        Window.Show(true);

        AutoCheckUpdate = PrismZip::Updater::LoadAutoCheckUpdate();
        if (PrismZip::Updater::ShouldRunAutoCheckNow())
        {
            Window.SetTimeout(3.0f, [this]()
            {
                if (AutoCheckUpdate)
                {
                    CmdCheckForUpdates(true);
                }
            });
        }

        lg::App::Run();
        UpdateCancelFlag.store(true);
        if (UpdateWorkerThread.joinable())
        {
            UpdateWorkerThread.join();
        }
        CleanupTempStagingDirs();
        g_HWND = nullptr;
    }

    void RegisterVaultHooks()
    {
        g_VaultHasMatchHook = [](const std::wstring& ArchivePath, bool& HasMatch)
        {
            if (!NanaZip::Vault::VaultSettings::Load().Enabled)
            {
                HasMatch = false;
                return;
            }
            auto Key = NanaZip::Vault::ArchiveKey::Compute(ArchivePath);
            if (!Key.has_value())
            {
                HasMatch = false;
                return;
            }
            HasMatch = !NanaZip::Vault::VaultCore::QueryPasswordSuggestions(*Key).empty();
        };

        g_VaultAutoFillHook = [](const std::wstring& ArchivePath, std::wstring& Out) -> bool
        {
            if (!NanaZip::Vault::VaultSettings::Load().Enabled)
            {
                return false;
            }
            auto Key = NanaZip::Vault::ArchiveKey::Compute(ArchivePath);
            if (!Key.has_value())
            {
                return false;
            }
            auto Pwd = NanaZip::Vault::VaultCore::TryAutoFill(*Key, ArchivePath);
            if (!Pwd.has_value())
            {
                return false;
            }
            Out = std::move(*Pwd);
            return true;
        };

        g_VaultListHook = []() -> std::vector<std::pair<std::wstring, std::wstring>>
        {
            std::vector<std::pair<std::wstring, std::wstring>> Result;
            if (!NanaZip::Vault::VaultSettings::Load().Enabled)
            {
                return Result;
            }
            for (const auto& Sug : NanaZip::Vault::VaultCore::QueryAllPasswordSuggestions())
            {
                Result.emplace_back(Sug.Id, Sug.Label);
            }
            return Result;
        };

        g_VaultRevealHook = [](const std::wstring& EntryId, HWND Window, std::wstring& Out) -> bool
        {
            if (!NanaZip::Vault::VaultSettings::Load().Enabled)
            {
                return false;
            }
            auto Pwd = NanaZip::Vault::VaultCore::RevealSuggestionPassword(EntryId, Window);
            if (!Pwd.has_value())
            {
                return false;
            }
            Out = std::move(*Pwd);
            return true;
        };

        g_VaultSaveHook = [](const std::wstring& ArchivePath, const std::wstring& Label,
                             const std::wstring& Password, HWND Window) -> bool
        {
            if (!NanaZip::Vault::VaultSettings::Load().Enabled)
            {
                return true;
            }
            auto Key = NanaZip::Vault::ArchiveKey::Compute(ArchivePath);
            if (!Key.has_value())
            {
                return false;
            }
            return NanaZip::Vault::VaultCore::SavePassword(*Key, ArchivePath, Label, Password, Window);
        };
    }

    std::wstring ParseInitialPathFromCommandLine()
    {
        int Argc = 0;
        LPWSTR* Argv = ::CommandLineToArgvW(::GetCommandLineW(), &Argc);
        std::wstring Result;
        if (Argv)
        {
            for (int i = 1; i < Argc; ++i)
            {
                if (Argv[i] && Argv[i][0] != L'-' && Argv[i][0] != L'/')
                {
                    Result = Argv[i];
                    break;
                }
            }
            ::LocalFree(Argv);
        }
        return Result;
    }
}

int WINAPI wWinMain(
    _In_ HINSTANCE hInstance,
    _In_opt_ HINSTANCE hPrevInstance,
    _In_ LPWSTR lpCmdLine,
    _In_ int nCmdShow)
{
    UNREFERENCED_PARAMETER(hPrevInstance);
    UNREFERENCED_PARAMETER(lpCmdLine);
    UNREFERENCED_PARAMETER(nCmdShow);

    g_hInstance = hInstance;

    ::K7BaseInitialize();
    ::K7BaseDisableDynamicCodeGeneration();

    ::SetDefaultDllDirectories(LOAD_LIBRARY_SEARCH_DEFAULT_DIRS);
    ::CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    ::OleInitialize(nullptr);

    INITCOMMONCONTROLSEX Icex{ sizeof(Icex), ICC_STANDARD_CLASSES };
    ::InitCommonControlsEx(&Icex);

    ::K7ModernInitialize();
    lg::App::Init();
    lgx::InitializeFonts();
    LoadLangOneTime();
    RegisterVaultHooks();

    {
        LiquidGlassFileManager Fm;
        Fm.Run(ParseInitialPathFromCommandLine());
    }

    ::K7ModernUninitialize();
    ::OleUninitialize();
    ::CoUninitialize();
    return 0;
}
