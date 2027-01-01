/*
 * PROJECT:    PrismZip
 * FILE:       PrismZipUpdater.cpp
 * PURPOSE:    Native WinHTTP + BCrypt SHA-256 + Cabinet.dll incremental updater
 */

#include "PrismZipUpdater.h"
#include <NanaZipLiquidGlass.h>

#include <Windows.h>
#include <winhttp.h>
#include <bcrypt.h>
#include <fdi.h>
#include <shlobj.h>

#include <algorithm>
#include <array>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <cwctype>
#include <filesystem>
#include <fstream>
#include <map>
#include <memory>
#include <sstream>
#include <variant>

namespace lgx = NanaZip::LiquidGlass;
namespace fs = std::filesystem;

namespace PrismZip::Updater
{
    namespace
    {
        constexpr wchar_t kFmRegPath[] = L"Software\\PrismZip\\FM";
        constexpr wchar_t kAutoCheckVal[] = L"AutoCheckUpdate";
        constexpr wchar_t kLastCheckVal[] = L"LastUpdateCheckUtc";
        constexpr uint64_t kAutoCheckIntervalSec = 6ULL * 3600ULL;

        std::wstring Utf8ToWide(std::string_view Utf8)
        {
            if (Utf8.empty())
            {
                return {};
            }
            const int Len = ::MultiByteToWideChar(
                CP_UTF8, 0, Utf8.data(), static_cast<int>(Utf8.size()), nullptr, 0);
            if (Len <= 0)
            {
                return {};
            }
            std::wstring Out(static_cast<size_t>(Len), L'\0');
            ::MultiByteToWideChar(
                CP_UTF8, 0, Utf8.data(), static_cast<int>(Utf8.size()), Out.data(), Len);
            return Out;
        }

        std::string WideToUtf8(std::wstring_view Wide)
        {
            if (Wide.empty())
            {
                return {};
            }
            const int Len = ::WideCharToMultiByte(
                CP_UTF8, 0, Wide.data(), static_cast<int>(Wide.size()), nullptr, 0, nullptr, nullptr);
            if (Len <= 0)
            {
                return {};
            }
            std::string Out(static_cast<size_t>(Len), '\0');
            ::WideCharToMultiByte(
                CP_UTF8, 0, Wide.data(), static_cast<int>(Wide.size()), Out.data(), Len, nullptr, nullptr);
            return Out;
        }

        std::wstring ToLowerW(std::wstring_view Text)
        {
            std::wstring Out(Text);
            for (auto& Ch : Out)
            {
                Ch = static_cast<wchar_t>(std::towlower(Ch));
            }
            return Out;
        }

        uint64_t CurrentUnixSeconds()
        {
            using namespace std::chrono;
            return static_cast<uint64_t>(
                duration_cast<seconds>(system_clock::now().time_since_epoch()).count());
        }

        // ---------------------------------------------------------------------
        // Lightweight Self-Contained UTF-8 JSON Parser
        // ---------------------------------------------------------------------

        struct JsonValue;
        using JsonArray = std::vector<JsonValue>;
        using JsonObject = std::map<std::string, JsonValue>;

        struct JsonValue
        {
            std::variant<std::nullptr_t, bool, double, std::string, JsonArray, JsonObject> Data = nullptr;

            bool IsObject() const { return std::holds_alternative<JsonObject>(Data); }
            bool IsArray() const { return std::holds_alternative<JsonArray>(Data); }
            bool IsString() const { return std::holds_alternative<std::string>(Data); }
            bool IsNumber() const { return std::holds_alternative<double>(Data); }

            const JsonObject* AsObject() const { return std::get_if<JsonObject>(&Data); }
            const JsonArray* AsArray() const { return std::get_if<JsonArray>(&Data); }

            std::string AsString(const std::string& Default = {}) const
            {
                if (const auto* S = std::get_if<std::string>(&Data)) return *S;
                return Default;
            }

            uint64_t AsUInt64(uint64_t Default = 0) const
            {
                if (const auto* D = std::get_if<double>(&Data))
                {
                    return (*D >= 0.0) ? static_cast<uint64_t>(*D) : Default;
                }
                return Default;
            }

            const JsonValue* Get(const std::string& Key) const
            {
                const auto* Obj = AsObject();
                if (!Obj) return nullptr;
                auto It = Obj->find(Key);
                return (It != Obj->end()) ? &It->second : nullptr;
            }

            std::wstring GetWide(const std::string& Key, const std::wstring& Default = {}) const
            {
                const JsonValue* V = Get(Key);
                if (!V || !V->IsString()) return Default;
                return Utf8ToWide(V->AsString());
            }

            uint64_t GetUInt64(const std::string& Key, uint64_t Default = 0) const
            {
                const JsonValue* V = Get(Key);
                return V ? V->AsUInt64(Default) : Default;
            }
        };

        class JsonParser
        {
        public:
            explicit JsonParser(std::string_view Src) : S_(Src) {}

            bool Parse(JsonValue& Out)
            {
                SkipWs();
                if (!ParseValue(Out, 0)) return false;
                SkipWs();
                return Pos_ == S_.size();
            }

        private:
            std::string_view S_;
            size_t Pos_ = 0;

            void SkipWs()
            {
                while (Pos_ < S_.size() &&
                       (S_[Pos_] == ' ' || S_[Pos_] == '\t' || S_[Pos_] == '\r' || S_[Pos_] == '\n'))
                {
                    ++Pos_;
                }
            }

            bool ParseValue(JsonValue& Out, int Depth)
            {
                if (Depth > 64 || Pos_ >= S_.size()) return false;
                SkipWs();
                if (Pos_ >= S_.size()) return false;

                const char C = S_[Pos_];
                if (C == '{') return ParseObject(Out, Depth + 1);
                if (C == '[') return ParseArray(Out, Depth + 1);
                if (C == '"')
                {
                    std::string Str;
                    if (!ParseString(Str)) return false;
                    Out.Data = std::move(Str);
                    return true;
                }
                if (C == 't' && S_.substr(Pos_, 4) == "true") { Pos_ += 4; Out.Data = true; return true; }
                if (C == 'f' && S_.substr(Pos_, 5) == "false") { Pos_ += 5; Out.Data = false; return true; }
                if (C == 'n' && S_.substr(Pos_, 4) == "null") { Pos_ += 4; Out.Data = nullptr; return true; }
                if (C == '-' || (C >= '0' && C <= '9')) return ParseNumber(Out);
                return false;
            }

            static void AppendUtf8(std::string& Out, uint32_t Cp)
            {
                if (Cp <= 0x7F)
                {
                    Out.push_back(static_cast<char>(Cp));
                }
                else if (Cp <= 0x7FF)
                {
                    Out.push_back(static_cast<char>(0xC0 | (Cp >> 6)));
                    Out.push_back(static_cast<char>(0x80 | (Cp & 0x3F)));
                }
                else if (Cp <= 0xFFFF)
                {
                    Out.push_back(static_cast<char>(0xE0 | (Cp >> 12)));
                    Out.push_back(static_cast<char>(0x80 | ((Cp >> 6) & 0x3F)));
                    Out.push_back(static_cast<char>(0x80 | (Cp & 0x3F)));
                }
                else
                {
                    Out.push_back(static_cast<char>(0xF0 | (Cp >> 18)));
                    Out.push_back(static_cast<char>(0x80 | ((Cp >> 12) & 0x3F)));
                    Out.push_back(static_cast<char>(0x80 | ((Cp >> 6) & 0x3F)));
                    Out.push_back(static_cast<char>(0x80 | (Cp & 0x3F)));
                }
            }

            bool ParseHex4(uint32_t& Out)
            {
                if (Pos_ + 4 > S_.size()) return false;
                uint32_t Val = 0;
                for (int i = 0; i < 4; ++i)
                {
                    const char C = S_[Pos_++];
                    Val <<= 4;
                    if (C >= '0' && C <= '9') Val |= static_cast<uint32_t>(C - '0');
                    else if (C >= 'a' && C <= 'f') Val |= static_cast<uint32_t>(C - 'a' + 10);
                    else if (C >= 'A' && C <= 'F') Val |= static_cast<uint32_t>(C - 'A' + 10);
                    else return false;
                }
                Out = Val;
                return true;
            }

            bool ParseString(std::string& Out)
            {
                if (Pos_ >= S_.size() || S_[Pos_] != '"') return false;
                ++Pos_;
                Out.clear();
                while (Pos_ < S_.size())
                {
                    const char C = S_[Pos_++];
                    if (C == '"') return true;
                    if (C == '\\')
                    {
                        if (Pos_ >= S_.size()) return false;
                        const char E = S_[Pos_++];
                        switch (E)
                        {
                        case '"': Out.push_back('"'); break;
                        case '\\': Out.push_back('\\'); break;
                        case '/': Out.push_back('/'); break;
                        case 'b': Out.push_back('\b'); break;
                        case 'f': Out.push_back('\f'); break;
                        case 'n': Out.push_back('\n'); break;
                        case 'r': Out.push_back('\r'); break;
                        case 't': Out.push_back('\t'); break;
                        case 'u':
                        {
                            uint32_t Cp = 0;
                            if (!ParseHex4(Cp)) return false;
                            if (Cp >= 0xD800 && Cp <= 0xDBFF && Pos_ + 6 <= S_.size() &&
                                S_[Pos_] == '\\' && S_[Pos_ + 1] == 'u')
                            {
                                Pos_ += 2;
                                uint32_t Low = 0;
                                if (!ParseHex4(Low)) return false;
                                if (Low >= 0xDC00 && Low <= 0xDFFF)
                                {
                                    Cp = 0x10000 + (((Cp - 0xD800) << 10) | (Low - 0xDC00));
                                }
                            }
                            AppendUtf8(Out, Cp);
                            break;
                        }
                        default:
                            return false;
                        }
                    }
                    else
                    {
                        Out.push_back(C);
                    }
                }
                return false;
            }

            bool ParseNumber(JsonValue& Out)
            {
                const size_t Start = Pos_;
                if (S_[Pos_] == '-') ++Pos_;
                while (Pos_ < S_.size() && S_[Pos_] >= '0' && S_[Pos_] <= '9') ++Pos_;
                if (Pos_ < S_.size() && S_[Pos_] == '.')
                {
                    ++Pos_;
                    while (Pos_ < S_.size() && S_[Pos_] >= '0' && S_[Pos_] <= '9') ++Pos_;
                }
                if (Pos_ < S_.size() && (S_[Pos_] == 'e' || S_[Pos_] == 'E'))
                {
                    ++Pos_;
                    if (Pos_ < S_.size() && (S_[Pos_] == '+' || S_[Pos_] == '-')) ++Pos_;
                    while (Pos_ < S_.size() && S_[Pos_] >= '0' && S_[Pos_] <= '9') ++Pos_;
                }
                std::string Token(S_.substr(Start, Pos_ - Start));
                char* End = nullptr;
                const double Val = std::strtod(Token.c_str(), &End);
                if (End == Token.c_str()) return false;
                Out.Data = Val;
                return true;
            }

            bool ParseArray(JsonValue& Out, int Depth)
            {
                ++Pos_; // '['
                JsonArray Arr;
                SkipWs();
                if (Pos_ < S_.size() && S_[Pos_] == ']')
                {
                    ++Pos_;
                    Out.Data = std::move(Arr);
                    return true;
                }
                while (Pos_ < S_.size())
                {
                    JsonValue Elem;
                    if (!ParseValue(Elem, Depth)) return false;
                    Arr.push_back(std::move(Elem));
                    SkipWs();
                    if (Pos_ < S_.size() && S_[Pos_] == ',')
                    {
                        ++Pos_;
                        continue;
                    }
                    if (Pos_ < S_.size() && S_[Pos_] == ']')
                    {
                        ++Pos_;
                        Out.Data = std::move(Arr);
                        return true;
                    }
                    return false;
                }
                return false;
            }

            bool ParseObject(JsonValue& Out, int Depth)
            {
                ++Pos_; // '{'
                JsonObject Obj;
                SkipWs();
                if (Pos_ < S_.size() && S_[Pos_] == '}')
                {
                    ++Pos_;
                    Out.Data = std::move(Obj);
                    return true;
                }
                while (Pos_ < S_.size())
                {
                    SkipWs();
                    std::string Key;
                    if (!ParseString(Key)) return false;
                    SkipWs();
                    if (Pos_ >= S_.size() || S_[Pos_] != ':') return false;
                    ++Pos_;
                    JsonValue Val;
                    if (!ParseValue(Val, Depth)) return false;
                    Obj.emplace(std::move(Key), std::move(Val));
                    SkipWs();
                    if (Pos_ < S_.size() && S_[Pos_] == ',')
                    {
                        ++Pos_;
                        continue;
                    }
                    if (Pos_ < S_.size() && S_[Pos_] == '}')
                    {
                        ++Pos_;
                        Out.Data = std::move(Obj);
                        return true;
                    }
                    return false;
                }
                return false;
            }
        };

        // ---------------------------------------------------------------------
        // WinHTTP HTTPS Client Helpers
        // ---------------------------------------------------------------------

        struct WinHttpHandle
        {
            HINTERNET H = nullptr;
            WinHttpHandle() = default;
            explicit WinHttpHandle(HINTERNET Handle) : H(Handle) {}
            ~WinHttpHandle() { if (H) ::WinHttpCloseHandle(H); }
            WinHttpHandle(const WinHttpHandle&) = delete;
            WinHttpHandle& operator=(const WinHttpHandle&) = delete;
            operator HINTERNET() const { return H; }
            explicit operator bool() const { return H != nullptr; }
        };

        bool HttpDownload(
            const std::wstring& Url,
            const wchar_t* AcceptHeader,
            std::atomic<bool>* CancelFlag,
            const std::function<bool(const char* Data, size_t Len, uint64_t TotalReceived, uint64_t ContentLen)>& Sink,
            DWORD& OutStatusCode,
            std::wstring& OutError)
        {
            OutStatusCode = 0;

            URL_COMPONENTS Uc{};
            Uc.dwStructSize = sizeof(Uc);
            wchar_t HostBuf[256]{};
            wchar_t PathBuf[2048]{};
            Uc.lpszHostName = HostBuf;
            Uc.dwHostNameLength = static_cast<DWORD>(std::size(HostBuf));
            Uc.lpszUrlPath = PathBuf;
            Uc.dwUrlPathLength = static_cast<DWORD>(std::size(PathBuf));

            if (!::WinHttpCrackUrl(Url.c_str(), static_cast<DWORD>(Url.size()), 0, &Uc))
            {
                OutError = std::wstring(lgx::Loc(L"Invalid update URL.", L"无效的更新地址。"));
                return false;
            }

            std::wstring UserAgent = std::wstring(L"PrismZip/") + kCurrentVersion;
            WinHttpHandle Session(::WinHttpOpen(
                UserAgent.c_str(),
                WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY,
                WINHTTP_NO_PROXY_NAME,
                WINHTTP_NO_PROXY_BYPASS,
                0));
            if (!Session)
            {
                Session.H = ::WinHttpOpen(
                    UserAgent.c_str(),
                    WINHTTP_ACCESS_TYPE_DEFAULT_PROXY,
                    WINHTTP_NO_PROXY_NAME,
                    WINHTTP_NO_PROXY_BYPASS,
                    0);
            }
            if (!Session)
            {
                OutError = std::wstring(lgx::Loc(L"Failed to initialize WinHTTP.", L"初始化网络组件失败。"));
                return false;
            }

            ::WinHttpSetTimeouts(Session, 10000, 10000, 15000, 30000);
            DWORD RedirectPolicy = WINHTTP_OPTION_REDIRECT_POLICY_ALWAYS;
            ::WinHttpSetOption(Session, WINHTTP_OPTION_REDIRECT_POLICY, &RedirectPolicy, sizeof(RedirectPolicy));
            DWORD Decomp = WINHTTP_DECOMPRESSION_FLAG_ALL;
            ::WinHttpSetOption(Session, WINHTTP_OPTION_DECOMPRESSION, &Decomp, sizeof(Decomp));

            WinHttpHandle Connect(::WinHttpConnect(Session, HostBuf, Uc.nPort, 0));
            if (!Connect)
            {
                OutError = std::wstring(lgx::Loc(L"Cannot connect to server.", L"无法连接到更新服务器。"));
                return false;
            }

            const DWORD Flags = (Uc.nScheme == INTERNET_SCHEME_HTTPS) ? WINHTTP_FLAG_SECURE : 0;
            WinHttpHandle Request(::WinHttpOpenRequest(
                Connect, L"GET", PathBuf, nullptr, WINHTTP_NO_REFERER,
                WINHTTP_DEFAULT_ACCEPT_TYPES, Flags));
            if (!Request)
            {
                OutError = std::wstring(lgx::Loc(L"Failed to open HTTP request.", L"创建网络请求失败。"));
                return false;
            }

            if (AcceptHeader && *AcceptHeader)
            {
                std::wstring Header = std::wstring(L"Accept: ") + AcceptHeader + L"\r\n";
                ::WinHttpAddRequestHeaders(
                    Request, Header.c_str(), static_cast<DWORD>(Header.size()),
                    WINHTTP_ADDREQ_FLAG_ADD | WINHTTP_ADDREQ_FLAG_REPLACE);
            }

            if (!::WinHttpSendRequest(Request, WINHTTP_NO_ADDITIONAL_HEADERS, 0,
                    WINHTTP_NO_REQUEST_DATA, 0, 0, 0) ||
                !::WinHttpReceiveResponse(Request, nullptr))
            {
                OutError = std::wstring(lgx::Loc(
                    L"Unable to reach GitHub. Check your network or proxy settings.",
                    L"无法连接 GitHub，请检查网络或系统代理设置。"));
                return false;
            }

            DWORD StatusSize = sizeof(OutStatusCode);
            ::WinHttpQueryHeaders(
                Request,
                WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
                WINHTTP_HEADER_NAME_BY_INDEX,
                &OutStatusCode,
                &StatusSize,
                WINHTTP_NO_HEADER_INDEX);

            if (OutStatusCode < 200 || OutStatusCode >= 300)
            {
                OutError = std::wstring(lgx::Loc(L"Server returned HTTP ", L"服务器返回 HTTP ")) +
                    std::to_wstring(OutStatusCode);
                return false;
            }

            uint64_t ContentLen = 0;
            wchar_t LenBuf[64]{};
            DWORD LenBufSize = sizeof(LenBuf);
            if (::WinHttpQueryHeaders(
                Request, WINHTTP_QUERY_CONTENT_LENGTH, WINHTTP_HEADER_NAME_BY_INDEX,
                LenBuf, &LenBufSize, WINHTTP_NO_HEADER_INDEX))
            {
                ContentLen = std::wcstoull(LenBuf, nullptr, 10);
            }

            std::vector<char> Buffer(65536);
            uint64_t TotalReceived = 0;
            while (true)
            {
                if (CancelFlag && CancelFlag->load())
                {
                    OutError = std::wstring(lgx::Loc(L"Update canceled.", L"已取消更新。"));
                    return false;
                }

                DWORD Available = 0;
                if (!::WinHttpQueryDataAvailable(Request, &Available))
                {
                    OutError = std::wstring(lgx::Loc(L"Connection interrupted while downloading.", L"下载过程中网络连接中断。"));
                    return false;
                }
                if (Available == 0)
                {
                    break;
                }

                const DWORD ToRead = std::min<DWORD>(Available, static_cast<DWORD>(Buffer.size()));
                DWORD ReadBytes = 0;
                if (!::WinHttpReadData(Request, Buffer.data(), ToRead, &ReadBytes))
                {
                    OutError = std::wstring(lgx::Loc(L"Failed reading download stream.", L"读取下载数据失败。"));
                    return false;
                }
                if (ReadBytes == 0)
                {
                    break;
                }
                TotalReceived += ReadBytes;
                if (!Sink(Buffer.data(), ReadBytes, TotalReceived, ContentLen))
                {
                    OutError = std::wstring(lgx::Loc(L"Failed to write downloaded data.", L"写入下载文件失败。"));
                    return false;
                }
            }
            return true;
        }

        bool HttpGetText(
            const std::wstring& Url,
            const wchar_t* AcceptHeader,
            std::string& OutBody,
            DWORD& OutStatusCode,
            std::wstring& OutError)
        {
            OutBody.clear();
            return HttpDownload(
                Url, AcceptHeader, nullptr,
                [&](const char* Data, size_t Len, uint64_t Total, uint64_t) -> bool
                {
                    if (Total > 4 * 1024 * 1024) return false;
                    OutBody.append(Data, Len);
                    return true;
                },
                OutStatusCode,
                OutError);
        }

        // ---------------------------------------------------------------------
        // Single-File CAB Extractor (for LZX-compressed delta assets)
        // ---------------------------------------------------------------------

        struct CabSingleCtx
        {
            std::wstring TargetFilePath;
            bool Extracted = false;
        };

        struct FdiFileWrap
        {
            HANDLE Handle = INVALID_HANDLE_VALUE;
        };

        FNALLOC(UpdFdiAlloc) { return std::malloc(cb); }
        FNFREE(UpdFdiFree) { std::free(pv); }

        FNOPEN(UpdFdiOpen)
        {
            (void)oflag;
            (void)pmode;
            std::wstring Path = Utf8ToWide(pszFile ? pszFile : "");
            HANDLE H = ::CreateFileW(
                Path.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr,
                OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
            if (H == INVALID_HANDLE_VALUE) return -1;
            return reinterpret_cast<INT_PTR>(new FdiFileWrap{ H });
        }

        FNREAD(UpdFdiRead)
        {
            auto* W = reinterpret_cast<FdiFileWrap*>(hf);
            DWORD ReadBytes = 0;
            if (!W || !::ReadFile(W->Handle, pv, cb, &ReadBytes, nullptr)) return static_cast<UINT>(-1);
            return static_cast<UINT>(ReadBytes);
        }

        FNWRITE(UpdFdiWrite)
        {
            auto* W = reinterpret_cast<FdiFileWrap*>(hf);
            DWORD Written = 0;
            if (!W || !::WriteFile(W->Handle, pv, cb, &Written, nullptr)) return static_cast<UINT>(-1);
            return static_cast<UINT>(Written);
        }

        FNCLOSE(UpdFdiClose)
        {
            auto* W = reinterpret_cast<FdiFileWrap*>(hf);
            if (!W) return -1;
            if (W->Handle != INVALID_HANDLE_VALUE) ::CloseHandle(W->Handle);
            delete W;
            return 0;
        }

        FNSEEK(UpdFdiSeek)
        {
            auto* W = reinterpret_cast<FdiFileWrap*>(hf);
            if (!W) return -1;
            DWORD Method = FILE_BEGIN;
            if (seektype == SEEK_CUR) Method = FILE_CURRENT;
            else if (seektype == SEEK_END) Method = FILE_END;
            LARGE_INTEGER Dist{}, NewPos{};
            Dist.QuadPart = dist;
            if (!::SetFilePointerEx(W->Handle, Dist, &NewPos, Method)) return -1;
            return static_cast<long>(NewPos.QuadPart);
        }

        FNFDINOTIFY(UpdFdiNotify)
        {
            auto* Ctx = static_cast<CabSingleCtx*>(pfdin->pv);
            if (fdint == fdintCOPY_FILE)
            {
                if (Ctx->Extracted) return 0;
                std::error_code Ec;
                fs::create_directories(fs::path(Ctx->TargetFilePath).parent_path(), Ec);
                HANDLE H = ::CreateFileW(
                    Ctx->TargetFilePath.c_str(), GENERIC_WRITE, FILE_SHARE_READ, nullptr,
                    CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
                if (H == INVALID_HANDLE_VALUE) return -1;
                return reinterpret_cast<INT_PTR>(new FdiFileWrap{ H });
            }
            if (fdint == fdintCLOSE_FILE_INFO)
            {
                UpdFdiClose(pfdin->hf);
                Ctx->Extracted = true;
                return TRUE;
            }
            return 0;
        }

        bool ExtractSingleFileCab(const std::wstring& CabFilePath, const std::wstring& TargetFilePath)
        {
            ERF Erf{};
            HFDI Hfdi = ::FDICreate(
                UpdFdiAlloc, UpdFdiFree, UpdFdiOpen, UpdFdiRead, UpdFdiWrite, UpdFdiClose, UpdFdiSeek,
                cpuUNKNOWN, &Erf);
            if (!Hfdi) return false;

            fs::path P(CabFilePath);
            std::string DirUtf8 = WideToUtf8(P.parent_path().wstring() + L"\\");
            std::string NameUtf8 = WideToUtf8(P.filename().wstring());
            CabSingleCtx Ctx{ TargetFilePath, false };

            const BOOL Ok = ::FDICopy(
                Hfdi,
                NameUtf8.data(),
                DirUtf8.data(),
                0,
                UpdFdiNotify,
                nullptr,
                &Ctx);
            ::FDIDestroy(Hfdi);
            return Ok && Ctx.Extracted;
        }

        std::wstring GetLocalAppDataPrismZipDir()
        {
            PWSTR Path = nullptr;
            if (SUCCEEDED(::SHGetKnownFolderPath(FOLDERID_LocalAppData, 0, nullptr, &Path)) && Path)
            {
                std::wstring Out = std::wstring(Path) + L"\\PrismZip";
                ::CoTaskMemFree(Path);
                return Out;
            }
            wchar_t Buf[MAX_PATH]{};
            if (::GetEnvironmentVariableW(L"LOCALAPPDATA", Buf, MAX_PATH) > 0)
            {
                return std::wstring(Buf) + L"\\PrismZip";
            }
            return L"C:\\PrismZip";
        }

        std::wstring EscapePsSingleQuoted(const std::wstring& Text)
        {
            std::wstring Out;
            Out.reserve(Text.size() + 8);
            for (wchar_t Ch : Text)
            {
                if (Ch == L'\'') Out += L"''";
                else Out.push_back(Ch);
            }
            return Out;
        }

        std::array<uint32_t, 3> ParseSemVer(const std::wstring& Raw)
        {
            std::array<uint32_t, 3> Parts{ 0, 0, 0 };
            size_t i = 0;
            while (i < Raw.size() && !std::iswdigit(Raw[i])) ++i;
            for (int p = 0; p < 3 && i < Raw.size(); ++p)
            {
                uint32_t Val = 0;
                while (i < Raw.size() && std::iswdigit(Raw[i]))
                {
                    Val = Val * 10 + static_cast<uint32_t>(Raw[i] - L'0');
                    ++i;
                }
                Parts[p] = Val;
                if (i < Raw.size() && Raw[i] == L'.') ++i;
                else break;
            }
            return Parts;
        }
    }

    // -------------------------------------------------------------------------
    // Public API Implementation
    // -------------------------------------------------------------------------

    bool LoadAutoCheckUpdate()
    {
        DWORD Val = 1;
        DWORD Size = sizeof(Val);
        HKEY Key = nullptr;
        if (ERROR_SUCCESS == ::RegOpenKeyExW(HKEY_CURRENT_USER, kFmRegPath, 0, KEY_READ, &Key))
        {
            DWORD Type = 0;
            if (ERROR_SUCCESS != ::RegQueryValueExW(
                    Key, kAutoCheckVal, nullptr, &Type,
                    reinterpret_cast<LPBYTE>(&Val), &Size) || Type != REG_DWORD)
            {
                Val = 1;
            }
            ::RegCloseKey(Key);
        }
        return Val != 0;
    }

    void SaveAutoCheckUpdate(bool Enabled)
    {
        HKEY Key = nullptr;
        if (ERROR_SUCCESS == ::RegCreateKeyExW(
                HKEY_CURRENT_USER, kFmRegPath, 0, nullptr, REG_OPTION_NON_VOLATILE,
                KEY_WRITE, nullptr, &Key, nullptr))
        {
            const DWORD Val = Enabled ? 1u : 0u;
            ::RegSetValueExW(Key, kAutoCheckVal, 0, REG_DWORD,
                reinterpret_cast<const BYTE*>(&Val), sizeof(Val));
            ::RegCloseKey(Key);
        }
    }

    bool ShouldRunAutoCheckNow()
    {
        if (!LoadAutoCheckUpdate()) return false;

        uint64_t LastSec = 0;
        DWORD Size = sizeof(LastSec);
        HKEY Key = nullptr;
        if (ERROR_SUCCESS == ::RegOpenKeyExW(HKEY_CURRENT_USER, kFmRegPath, 0, KEY_READ, &Key))
        {
            DWORD Type = 0;
            if (ERROR_SUCCESS != ::RegQueryValueExW(
                    Key, kLastCheckVal, nullptr, &Type,
                    reinterpret_cast<LPBYTE>(&LastSec), &Size) || Type != REG_QWORD)
            {
                LastSec = 0;
            }
            ::RegCloseKey(Key);
        }

        const uint64_t Now = CurrentUnixSeconds();
        return (Now < LastSec) || ((Now - LastSec) >= kAutoCheckIntervalSec);
    }

    void MarkAutoCheckCompleted()
    {
        HKEY Key = nullptr;
        if (ERROR_SUCCESS == ::RegCreateKeyExW(
                HKEY_CURRENT_USER, kFmRegPath, 0, nullptr, REG_OPTION_NON_VOLATILE,
                KEY_WRITE, nullptr, &Key, nullptr))
        {
            const uint64_t Now = CurrentUnixSeconds();
            ::RegSetValueExW(Key, kLastCheckVal, 0, REG_QWORD,
                reinterpret_cast<const BYTE*>(&Now), sizeof(Now));
            ::RegCloseKey(Key);
        }
    }

    bool IsNewerVersion(const std::wstring& RemoteVersion, const std::wstring& LocalVersion)
    {
        const auto R = ParseSemVer(RemoteVersion);
        const auto L = ParseSemVer(LocalVersion);
        for (int i = 0; i < 3; ++i)
        {
            if (R[i] != L[i]) return R[i] > L[i];
        }
        return false;
    }

    std::wstring ComputeFileSha256Hex(const std::wstring& FilePath)
    {
        HANDLE File = ::CreateFileW(
            FilePath.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE,
            nullptr, OPEN_EXISTING, FILE_FLAG_SEQUENTIAL_SCAN, nullptr);
        if (File == INVALID_HANDLE_VALUE)
        {
            return {};
        }

        BCRYPT_ALG_HANDLE Alg = nullptr;
        BCRYPT_HASH_HANDLE Hash = nullptr;
        std::wstring Hex;

        if (::BCryptOpenAlgorithmProvider(&Alg, BCRYPT_SHA256_ALGORITHM, nullptr, 0) == 0)
        {
            DWORD HashObjLen = 0, HashLen = 0, ResLen = 0;
            if (::BCryptGetProperty(Alg, BCRYPT_OBJECT_LENGTH, reinterpret_cast<PUCHAR>(&HashObjLen), sizeof(HashObjLen), &ResLen, 0) == 0 &&
                ::BCryptGetProperty(Alg, BCRYPT_HASH_LENGTH, reinterpret_cast<PUCHAR>(&HashLen), sizeof(HashLen), &ResLen, 0) == 0 &&
                HashLen == 32)
            {
                std::vector<UCHAR> HashObj(HashObjLen);
                if (::BCryptCreateHash(Alg, &Hash, HashObj.data(), HashObjLen, nullptr, 0, 0) == 0)
                {
                    std::vector<UCHAR> Buf(65536);
                    DWORD ReadBytes = 0;
                    bool ReadOk = true;
                    while (::ReadFile(File, Buf.data(), static_cast<DWORD>(Buf.size()), &ReadBytes, nullptr) && ReadBytes > 0)
                    {
                        if (::BCryptHashData(Hash, Buf.data(), ReadBytes, 0) != 0)
                        {
                            ReadOk = false;
                            break;
                        }
                    }
                    UCHAR Digest[32]{};
                    if (ReadOk && ::BCryptFinishHash(Hash, Digest, sizeof(Digest), 0) == 0)
                    {
                        static constexpr wchar_t kHex[] = L"0123456789abcdef";
                        Hex.reserve(64);
                        for (UCHAR B : Digest)
                        {
                            Hex.push_back(kHex[B >> 4]);
                            Hex.push_back(kHex[B & 0x0F]);
                        }
                    }
                    ::BCryptDestroyHash(Hash);
                }
            }
            ::BCryptCloseAlgorithmProvider(Alg, 0);
        }

        ::CloseHandle(File);
        return Hex;
    }

    std::wstring GetCurrentAppDirectory()
    {
        wchar_t Buf[MAX_PATH * 4]{};
        const DWORD Len = ::GetModuleFileNameW(nullptr, Buf, static_cast<DWORD>(std::size(Buf)));
        if (Len == 0) return {};
        std::wstring Path(Buf, Len);
        const size_t Slash = Path.find_last_of(L"\\/");
        if (Slash != std::wstring::npos) Path.resize(Slash);
        return Path;
    }

    UpdatePlan CheckForUpdates(const std::wstring& AppDir)
    {
        UpdatePlan Plan;
        Plan.CurrentVersion = kCurrentVersion;

        const std::wstring ApiUrl = std::wstring(L"https://api.github.com/repos/") +
            kGitHubRepo + L"/releases/latest";

        std::string JsonText;
        DWORD StatusCode = 0;
        std::wstring Err;
        if (!HttpGetText(ApiUrl, L"application/vnd.github+json", JsonText, StatusCode, Err))
        {
            if (StatusCode == 404)
            {
                // No GitHub Releases published yet -> treat cleanly as up-to-date.
                Plan.Status = CheckStatus::UpToDate;
                Plan.LatestVersion = kCurrentVersion;
                return Plan;
            }
            Plan.Status = CheckStatus::NetworkError;
            Plan.ErrorMessage = Err;
            return Plan;
        }

        JsonValue Root;
        JsonParser Parser(JsonText);
        if (!Parser.Parse(Root) || !Root.IsObject())
        {
            Plan.Status = CheckStatus::NetworkError;
            Plan.ErrorMessage = std::wstring(lgx::Loc(L"Failed to parse release metadata.", L"解析更新信息失败。"));
            return Plan;
        }

        Plan.TagName = Root.GetWide("tag_name");
        Plan.LatestVersion = Plan.TagName;
        if (!Plan.LatestVersion.empty() && (Plan.LatestVersion[0] == L'v' || Plan.LatestVersion[0] == L'V'))
        {
            Plan.LatestVersion.erase(Plan.LatestVersion.begin());
        }
        Plan.ReleaseNotes = Root.GetWide("body");
        const std::wstring HtmlUrl = Root.GetWide("html_url");
        if (!HtmlUrl.empty()) Plan.HtmlUrl = HtmlUrl;

        if (Plan.LatestVersion.empty() || !IsNewerVersion(Plan.LatestVersion, Plan.CurrentVersion))
        {
            Plan.Status = CheckStatus::UpToDate;
            return Plan;
        }

        Plan.Status = CheckStatus::UpdateAvailable;

        // Inspect GitHub Release assets for update-manifest.json (incremental) and Setup .exe (fallback)
        std::wstring ManifestUrl;
        if (const JsonValue* AssetsVal = Root.Get("assets"))
        {
            if (const auto* Assets = AssetsVal->AsArray())
            {
                for (const auto& Asset : *Assets)
                {
                    const std::wstring Name = ToLowerW(Asset.GetWide("name"));
                    const std::wstring Url = Asset.GetWide("browser_download_url");
                    const uint64_t Size = Asset.GetUInt64("size");
                    if (Name == L"update-manifest.json")
                    {
                        ManifestUrl = Url;
                    }
                    else if (Name.find(L"setup") != std::wstring::npos && Name.ends_with(L".exe"))
                    {
                        Plan.InstallerUrl = Url;
                        Plan.InstallerSize = Size;
                    }
                }
            }
        }

        // Try downloading incremental delta manifest
        if (!ManifestUrl.empty())
        {
            std::string ManifestText;
            DWORD MStatus = 0;
            std::wstring MErr;
            if (HttpGetText(ManifestUrl, L"application/json", ManifestText, MStatus, MErr))
            {
                JsonValue Manifest;
                JsonParser MParser(ManifestText);
                if (MParser.Parse(Manifest) && Manifest.IsObject())
                {
                    const std::wstring MNotes = Manifest.GetWide("notes");
                    if (Plan.ReleaseNotes.empty() && !MNotes.empty()) Plan.ReleaseNotes = MNotes;
                    const std::wstring MInstUrl = Manifest.GetWide("installer_url");
                    if (!MInstUrl.empty()) Plan.InstallerUrl = MInstUrl;
                    Plan.InstallerSha256 = ToLowerW(Manifest.GetWide("installer_sha256"));
                    const uint64_t MInstSize = Manifest.GetUInt64("installer_size");
                    if (MInstSize > 0) Plan.InstallerSize = MInstSize;

                    if (const JsonValue* FilesVal = Manifest.Get("files"))
                    {
                        if (const auto* Files = FilesVal->AsArray(); Files && !Files->empty())
                        {
                            Plan.TotalManifestFiles = static_cast<uint32_t>(Files->size());
                            uint64_t FullSum = 0;
                            uint64_t DeltaSum = 0;
                            std::vector<DeltaFileEntry> Diff;

                            for (const auto& F : *Files)
                            {
                                DeltaFileEntry Entry;
                                Entry.RelativePath = F.GetWide("path");
                                std::replace(Entry.RelativePath.begin(), Entry.RelativePath.end(), L'/', L'\\');
                                Entry.Sha256 = ToLowerW(F.GetWide("sha256"));
                                Entry.DownloadUrl = F.GetWide("url");
                                Entry.Format = ToLowerW(F.GetWide("format", L"raw"));
                                Entry.FileSize = F.GetUInt64("size");
                                Entry.DownloadSize = F.GetUInt64("download_size", Entry.FileSize);

                                if (Entry.RelativePath.empty() || Entry.DownloadUrl.empty() ||
                                    Entry.RelativePath.find(L"..") != std::wstring::npos)
                                {
                                    continue;
                                }

                                FullSum += Entry.DownloadSize;
                                const std::wstring LocalPath = (fs::path(AppDir) / Entry.RelativePath).wstring();
                                const std::wstring LocalHash = ComputeFileSha256Hex(LocalPath);
                                if (LocalHash.empty() || LocalHash != Entry.Sha256)
                                {
                                    DeltaSum += Entry.DownloadSize;
                                    Diff.push_back(std::move(Entry));
                                }
                            }

                            if (!Diff.empty())
                            {
                                Plan.IsIncremental = true;
                                Plan.DeltaFiles = std::move(Diff);
                                Plan.DeltaDownloadBytes = DeltaSum;
                                Plan.FullPackageBytes = (Plan.InstallerSize > 0) ? Plan.InstallerSize : FullSum;
                            }
                        }
                    }
                }
            }
        }

        return Plan;
    }

    bool DownloadAndStageUpdate(
        const UpdatePlan& Plan,
        const std::wstring& AppDir,
        std::atomic<bool>& CancelFlag,
        const std::function<void(float, const std::wstring&)>& OnProgress,
        std::wstring& OutApplyScriptPath,
        std::wstring& OutError)
    {
        const std::wstring StageRoot = GetLocalAppDataPrismZipDir() + L"\\UpdateStage";
        const std::wstring FilesStageDir = StageRoot + L"\\files";
        std::error_code Ec;
        fs::remove_all(fs::path(StageRoot), Ec);
        fs::create_directories(fs::path(FilesStageDir), Ec);

        const DWORD CurrentPid = ::GetCurrentProcessId();
        const std::wstring ScriptPath = StageRoot + L"\\apply_update.ps1";

        if (Plan.IsIncremental && !Plan.DeltaFiles.empty())
        {
            const uint64_t TotalBytes = std::max<uint64_t>(1, Plan.DeltaDownloadBytes);
            uint64_t CompletedBytes = 0;

            for (size_t i = 0; i < Plan.DeltaFiles.size(); ++i)
            {
                const auto& Entry = Plan.DeltaFiles[i];
                if (CancelFlag.load())
                {
                    OutError = std::wstring(lgx::Loc(L"Update canceled.", L"已取消更新。"));
                    return false;
                }

                const std::wstring IndexPrefix = L"[" + std::to_wstring(i + 1) + L"/" +
                    std::to_wstring(Plan.DeltaFiles.size()) + L"] ";
                OnProgress(
                    static_cast<float>(CompletedBytes) / static_cast<float>(TotalBytes) * 0.92f,
                    IndexPrefix + std::wstring(lgx::Loc(L"Downloading ", L"正在增量下载 ")) + Entry.RelativePath);

                const bool IsCab = (Entry.Format == L"cab");
                const fs::path StagedTarget = fs::path(FilesStageDir) / Entry.RelativePath;
                fs::create_directories(StagedTarget.parent_path(), Ec);
                const std::wstring DownloadDest = IsCab
                    ? (StageRoot + L"\\dl_" + std::to_wstring(i) + L".cab")
                    : StagedTarget.wstring();

                std::ofstream OutFile(DownloadDest, std::ios::binary | std::ios::trunc);
                if (!OutFile)
                {
                    OutError = std::wstring(lgx::Loc(L"Cannot create staging file: ", L"无法创建临时文件：")) + Entry.RelativePath;
                    return false;
                }

                DWORD StatusCode = 0;
                const bool Ok = HttpDownload(
                    Entry.DownloadUrl,
                    L"application/octet-stream",
                    &CancelFlag,
                    [&](const char* Data, size_t Len, uint64_t FileReceived, uint64_t) -> bool
                    {
                        OutFile.write(Data, static_cast<std::streamsize>(Len));
                        if (!OutFile.good()) return false;
                        const uint64_t Overall = std::min<uint64_t>(TotalBytes, CompletedBytes + FileReceived);
                        OnProgress(
                            static_cast<float>(Overall) / static_cast<float>(TotalBytes) * 0.92f,
                            IndexPrefix + std::wstring(lgx::Loc(L"Downloading ", L"正在增量下载 ")) + Entry.RelativePath);
                        return true;
                    },
                    StatusCode,
                    OutError);
                OutFile.close();

                if (!Ok)
                {
                    return false;
                }

                if (IsCab)
                {
                    OnProgress(
                        static_cast<float>(CompletedBytes + Entry.DownloadSize) / static_cast<float>(TotalBytes) * 0.92f,
                        IndexPrefix + std::wstring(lgx::Loc(L"Decompressing ", L"正在解压 ")) + Entry.RelativePath);
                    if (!ExtractSingleFileCab(DownloadDest, StagedTarget.wstring()))
                    {
                        OutError = std::wstring(lgx::Loc(L"Failed to decompress delta file: ", L"增量文件解压失败：")) + Entry.RelativePath;
                        return false;
                    }
                    fs::remove(fs::path(DownloadDest), Ec);
                }

                if (!Entry.Sha256.empty())
                {
                    const std::wstring ActualHash = ComputeFileSha256Hex(StagedTarget.wstring());
                    if (ActualHash != Entry.Sha256)
                    {
                        OutError = std::wstring(lgx::Loc(L"SHA-256 verification failed: ", L"SHA-256 校验失败：")) + Entry.RelativePath;
                        return false;
                    }
                }

                CompletedBytes += Entry.DownloadSize;
            }

            OnProgress(0.97f, std::wstring(lgx::Loc(L"Preparing atomic file swap...", L"校验通过，准备应用增量更新...")));

            // Write atomic PowerShell swap script (handles locked DLLs via in-place rename + rollback on failure)
            std::wstring Ps;
            Ps += L"$ErrorActionPreference = 'Stop'\r\n";
            Ps += L"$parentPid = " + std::to_wstring(CurrentPid) + L"\r\n";
            Ps += L"$appDir = '" + EscapePsSingleQuoted(AppDir) + L"'\r\n";
            Ps += L"$stageFiles = '" + EscapePsSingleQuoted(FilesStageDir) + L"'\r\n";
            Ps += L"$stageRoot = '" + EscapePsSingleQuoted(StageRoot) + L"'\r\n";
            Ps += L"for ($i = 0; $i -lt 60; $i++) {\r\n";
            Ps += L"    if (-not (Get-Process -Id $parentPid -ErrorAction SilentlyContinue)) { break }\r\n";
            Ps += L"    Start-Sleep -Milliseconds 250\r\n";
            Ps += L"}\r\n";
            Ps += L"$backups = @()\r\n";
            Ps += L"try {\r\n";
            Ps += L"    Get-ChildItem -Path $stageFiles -Recurse -File | ForEach-Object {\r\n";
            Ps += L"        $rel = $_.FullName.Substring($stageFiles.Length).TrimStart('\\')\r\n";
            Ps += L"        $dst = Join-Path $appDir $rel\r\n";
            Ps += L"        $dstDir = Split-Path -Parent $dst\r\n";
            Ps += L"        if (-not (Test-Path $dstDir)) { New-Item -ItemType Directory -Path $dstDir -Force | Out-Null }\r\n";
            Ps += L"        if (Test-Path $dst) {\r\n";
            Ps += L"            $bak = $dst + '.upd_bak'\r\n";
            Ps += L"            Remove-Item -LiteralPath $bak -Force -ErrorAction SilentlyContinue\r\n";
            Ps += L"            Move-Item -LiteralPath $dst -Destination $bak -Force\r\n";
            Ps += L"            $backups += ,@($dst, $bak)\r\n";
            Ps += L"        }\r\n";
            Ps += L"        Copy-Item -LiteralPath $_.FullName -Destination $dst -Force\r\n";
            Ps += L"    }\r\n";
            Ps += L"    foreach ($pair in $backups) { Remove-Item -LiteralPath $pair[1] -Force -ErrorAction SilentlyContinue }\r\n";
            Ps += L"} catch {\r\n";
            Ps += L"    foreach ($pair in $backups) {\r\n";
            Ps += L"        if (Test-Path $pair[1]) {\r\n";
            Ps += L"            Remove-Item -LiteralPath $pair[0] -Force -ErrorAction SilentlyContinue\r\n";
            Ps += L"            Move-Item -LiteralPath $pair[1] -Destination $pair[0] -Force -ErrorAction SilentlyContinue\r\n";
            Ps += L"        }\r\n";
            Ps += L"    }\r\n";
            Ps += L"}\r\n";
            Ps += L"$exe = Join-Path $appDir 'PrismZip.exe'\r\n";
            Ps += L"if (Test-Path $exe) { Start-Process -FilePath $exe -WorkingDirectory $appDir }\r\n";
            Ps += L"Remove-Item -Path $stageRoot -Recurse -Force -ErrorAction SilentlyContinue\r\n";

            std::ofstream ScriptFile(ScriptPath, std::ios::binary | std::ios::trunc);
            if (!ScriptFile)
            {
                OutError = std::wstring(lgx::Loc(L"Failed to create update script.", L"无法生成更新应用脚本。"));
                return false;
            }
            const unsigned char Bom[3] = { 0xEF, 0xBB, 0xBF };
            ScriptFile.write(reinterpret_cast<const char*>(Bom), 3);
            const std::string PsUtf8 = WideToUtf8(Ps);
            ScriptFile.write(PsUtf8.data(), static_cast<std::streamsize>(PsUtf8.size()));
            ScriptFile.close();

            OnProgress(1.0f, std::wstring(lgx::Loc(L"Ready to restart and apply update.", L"增量更新下载完成，即将重启生效。")));
            OutApplyScriptPath = ScriptPath;
            return true;
        }

        // Fallback: Full Setup Installer download
        if (Plan.InstallerUrl.empty())
        {
            OutError = std::wstring(lgx::Loc(
                L"No downloadable package found in this release. Please visit GitHub Releases.",
                L"该版本未附带可自动下载的安装包，请前往 GitHub 发布页手动下载。"));
            return false;
        }

        const std::wstring InstallerPath = StageRoot + L"\\PrismZip-Setup-Update.exe";
        std::ofstream InstFile(InstallerPath, std::ios::binary | std::ios::trunc);
        if (!InstFile)
        {
            OutError = std::wstring(lgx::Loc(L"Cannot create installer temp file.", L"无法创建安装包临时文件。"));
            return false;
        }

        DWORD StatusCode = 0;
        const bool Ok = HttpDownload(
            Plan.InstallerUrl,
            L"application/octet-stream",
            &CancelFlag,
            [&](const char* Data, size_t Len, uint64_t Received, uint64_t ContentLen) -> bool
            {
                InstFile.write(Data, static_cast<std::streamsize>(Len));
                if (!InstFile.good()) return false;
                const uint64_t Denom = (ContentLen > 0) ? ContentLen : std::max<uint64_t>(1, Plan.InstallerSize);
                const float P = std::min(0.95f, static_cast<float>(Received) / static_cast<float>(Denom) * 0.95f);
                OnProgress(P, std::wstring(lgx::Loc(L"Downloading installer... ", L"正在下载安装包... ")) +
                    lgx::FormatBytes(Received, true));
                return true;
            },
            StatusCode,
            OutError);
        InstFile.close();

        if (!Ok) return false;

        if (!Plan.InstallerSha256.empty())
        {
            const std::wstring Actual = ComputeFileSha256Hex(InstallerPath);
            if (Actual != Plan.InstallerSha256)
            {
                OutError = std::wstring(lgx::Loc(L"Installer SHA-256 verification failed.", L"安装包 SHA-256 校验失败。"));
                return false;
            }
        }

        std::wstring Ps;
        Ps += L"$parentPid = " + std::to_wstring(CurrentPid) + L"\r\n";
        Ps += L"$appDir = '" + EscapePsSingleQuoted(AppDir) + L"'\r\n";
        Ps += L"$setup = '" + EscapePsSingleQuoted(InstallerPath) + L"'\r\n";
        Ps += L"$stageRoot = '" + EscapePsSingleQuoted(StageRoot) + L"'\r\n";
        Ps += L"for ($i = 0; $i -lt 60; $i++) {\r\n";
        Ps += L"    if (-not (Get-Process -Id $parentPid -ErrorAction SilentlyContinue)) { break }\r\n";
        Ps += L"    Start-Sleep -Milliseconds 250\r\n";
        Ps += L"}\r\n";
        Ps += L"Start-Process -FilePath $setup -ArgumentList '--silent', '--no-desktop', '--no-assoc', \"--dir=$appDir\" -Wait\r\n";
        Ps += L"$exe = Join-Path $appDir 'PrismZip.exe'\r\n";
        Ps += L"if (Test-Path $exe) { Start-Process -FilePath $exe -WorkingDirectory $appDir }\r\n";
        Ps += L"Remove-Item -Path $stageRoot -Recurse -Force -ErrorAction SilentlyContinue\r\n";

        std::ofstream ScriptFile(ScriptPath, std::ios::binary | std::ios::trunc);
        if (!ScriptFile)
        {
            OutError = std::wstring(lgx::Loc(L"Failed to create update script.", L"无法生成更新脚本。"));
            return false;
        }
        const unsigned char Bom[3] = { 0xEF, 0xBB, 0xBF };
        ScriptFile.write(reinterpret_cast<const char*>(Bom), 3);
        const std::string PsUtf8 = WideToUtf8(Ps);
        ScriptFile.write(PsUtf8.data(), static_cast<std::streamsize>(PsUtf8.size()));
        ScriptFile.close();

        OnProgress(1.0f, std::wstring(lgx::Loc(L"Ready to install update.", L"安装包下载完成，即将重启更新。")));
        OutApplyScriptPath = ScriptPath;
        return true;
    }

    bool LaunchStagedUpdater(const std::wstring& ApplyScriptPath)
    {
        if (ApplyScriptPath.empty()) return false;
        std::wstring Cmd = L"powershell.exe -NoProfile -ExecutionPolicy Bypass -WindowStyle Hidden -File \"" +
            ApplyScriptPath + L"\"";
        STARTUPINFOW Si{ sizeof(Si) };
        Si.dwFlags = STARTF_USESHOWWINDOW;
        Si.wShowWindow = SW_HIDE;
        PROCESS_INFORMATION Pi{};
        if (!::CreateProcessW(
                nullptr, Cmd.data(), nullptr, nullptr, FALSE,
                CREATE_NO_WINDOW, nullptr, nullptr, &Si, &Pi))
        {
            return false;
        }
        ::CloseHandle(Pi.hThread);
        ::CloseHandle(Pi.hProcess);
        return true;
    }
}
