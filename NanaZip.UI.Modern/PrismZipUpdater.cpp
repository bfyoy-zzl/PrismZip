/*
 * PROJECT:    PrismZip
 * FILE:       PrismZipUpdater.cpp
 * PURPOSE:    Native WinHTTP HTTP-Range ZIP delta updater with RFC 1951 Inflate
 *             and CRC-32 verification (zero extra release clutter).
 */

#include "PrismZipUpdater.h"
#include <NanaZipLiquidGlass.h>

#include <Windows.h>
#include <winhttp.h>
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
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <variant>
#include <vector>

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
            if (Utf8.empty()) return {};
            const int Len = ::MultiByteToWideChar(
                CP_UTF8, 0, Utf8.data(), static_cast<int>(Utf8.size()), nullptr, 0);
            if (Len <= 0) return {};
            std::wstring Out(static_cast<size_t>(Len), L'\0');
            ::MultiByteToWideChar(
                CP_UTF8, 0, Utf8.data(), static_cast<int>(Utf8.size()), Out.data(), Len);
            return Out;
        }

        std::string WideToUtf8(std::wstring_view Wide)
        {
            if (Wide.empty()) return {};
            const int Len = ::WideCharToMultiByte(
                CP_UTF8, 0, Wide.data(), static_cast<int>(Wide.size()), nullptr, 0, nullptr, nullptr);
            if (Len <= 0) return {};
            std::string Out(static_cast<size_t>(Len), '\0');
            ::WideCharToMultiByte(
                CP_UTF8, 0, Wide.data(), static_cast<int>(Wide.size()), Out.data(), Len, nullptr, nullptr);
            return Out;
        }

        std::wstring ToLowerW(std::wstring_view Text)
        {
            std::wstring Out(Text);
            for (auto& Ch : Out) Ch = static_cast<wchar_t>(std::towlower(Ch));
            return Out;
        }

        uint64_t CurrentUnixSeconds()
        {
            using namespace std::chrono;
            return static_cast<uint64_t>(
                duration_cast<seconds>(system_clock::now().time_since_epoch()).count());
        }

        uint16_t ReadLE16(const uint8_t* P) noexcept
        {
            return static_cast<uint16_t>(P[0]) | (static_cast<uint16_t>(P[1]) << 8);
        }

        uint32_t ReadLE32(const uint8_t* P) noexcept
        {
            return static_cast<uint32_t>(P[0]) |
                   (static_cast<uint32_t>(P[1]) << 8) |
                   (static_cast<uint32_t>(P[2]) << 16) |
                   (static_cast<uint32_t>(P[3]) << 24);
        }

        // ---------------------------------------------------------------------
        // IEEE 802.3 CRC-32 (ZIP standard)
        // ---------------------------------------------------------------------

        const std::array<uint32_t, 256>& GetCrc32Table() noexcept
        {
            static const std::array<uint32_t, 256> Table = []()
            {
                std::array<uint32_t, 256> T{};
                for (uint32_t i = 0; i < 256; ++i)
                {
                    uint32_t C = i;
                    for (int k = 0; k < 8; ++k)
                    {
                        C = (C & 1u) ? (0xEDB88320u ^ (C >> 1)) : (C >> 1);
                    }
                    T[i] = C;
                }
                return T;
            }();
            return Table;
        }

        uint32_t UpdateCrc32(uint32_t Crc, const uint8_t* Data, size_t Len) noexcept
        {
            const auto& T = GetCrc32Table();
            uint32_t C = Crc ^ 0xFFFFFFFFu;
            for (size_t i = 0; i < Len; ++i)
            {
                C = T[(C ^ Data[i]) & 0xFFu] ^ (C >> 8);
            }
            return C ^ 0xFFFFFFFFu;
        }

        // ---------------------------------------------------------------------
        // Self-Contained RFC 1951 Raw DEFLATE Inflater
        // ---------------------------------------------------------------------

        struct BitReader
        {
            const uint8_t* Data = nullptr;
            size_t Size = 0;
            size_t BytePos = 0;
            uint32_t BitBuf = 0;
            int BitCount = 0;

            bool EnsureBits(int Count) noexcept
            {
                while (BitCount < Count)
                {
                    if (BytePos >= Size) return false;
                    BitBuf |= static_cast<uint32_t>(Data[BytePos++]) << BitCount;
                    BitCount += 8;
                }
                return true;
            }

            bool ReadBits(int Count, uint32_t& Out) noexcept
            {
                if (Count == 0) { Out = 0; return true; }
                if (!EnsureBits(Count)) return false;
                Out = BitBuf & ((1u << Count) - 1u);
                BitBuf >>= Count;
                BitCount -= Count;
                return true;
            }

            void AlignByte() noexcept
            {
                const int Drop = BitCount & 7;
                BitBuf >>= Drop;
                BitCount -= Drop;
            }

            bool ReadAlignedBytes(uint8_t* Dst, size_t Len) noexcept
            {
                AlignByte();
                while (BitCount >= 8 && Len > 0)
                {
                    *Dst++ = static_cast<uint8_t>(BitBuf & 0xFFu);
                    BitBuf >>= 8;
                    BitCount -= 8;
                    --Len;
                }
                if (BytePos + Len > Size) return false;
                if (Len > 0)
                {
                    std::memcpy(Dst, Data + BytePos, Len);
                    BytePos += Len;
                }
                return true;
            }
        };

        struct HuffmanTable
        {
            static constexpr int kMaxBits = 15;
            std::array<int, kMaxBits + 1> Count{};
            std::vector<uint16_t> Symbols;

            bool Build(const uint8_t* Lengths, int NumSymbols)
            {
                Count.fill(0);
                for (int i = 0; i < NumSymbols; ++i)
                {
                    if (Lengths[i] > kMaxBits) return false;
                    Count[Lengths[i]]++;
                }
                if (Count[0] == NumSymbols)
                {
                    Symbols.clear();
                    return true;
                }

                int Left = 1;
                for (int Len = 1; Len <= kMaxBits; ++Len)
                {
                    Left <<= 1;
                    Left -= Count[Len];
                    if (Left < 0) return false;
                }

                std::array<int, kMaxBits + 1> Offsets{};
                Offsets[1] = 0;
                for (int Len = 1; Len < kMaxBits; ++Len)
                {
                    Offsets[Len + 1] = Offsets[Len] + Count[Len];
                }

                Symbols.assign(static_cast<size_t>(NumSymbols), 0);
                for (int Sym = 0; Sym < NumSymbols; ++Sym)
                {
                    const uint8_t L = Lengths[Sym];
                    if (L != 0)
                    {
                        Symbols[static_cast<size_t>(Offsets[L]++)] = static_cast<uint16_t>(Sym);
                    }
                }
                return true;
            }

            bool Decode(BitReader& Br, uint16_t& OutSym) const noexcept
            {
                int Code = 0;
                int First = 0;
                int Index = 0;
                for (int Len = 1; Len <= kMaxBits; ++Len)
                {
                    uint32_t Bit = 0;
                    if (!Br.ReadBits(1, Bit)) return false;
                    Code |= static_cast<int>(Bit);
                    const int Cnt = Count[Len];
                    if (Code - Cnt < First)
                    {
                        OutSym = Symbols[static_cast<size_t>(Index + (Code - First))];
                        return true;
                    }
                    Index += Cnt;
                    First = (First + Cnt) << 1;
                    Code <<= 1;
                }
                return false;
            }
        };

        bool InflateRaw(const uint8_t* Src, size_t SrcLen, std::vector<uint8_t>& Dst, size_t ExpectedSize)
        {
            static constexpr uint16_t kLenBase[29] = {
                3, 4, 5, 6, 7, 8, 9, 10, 11, 13, 15, 17, 19, 23, 27, 31,
                35, 43, 51, 59, 67, 83, 99, 115, 131, 163, 195, 227, 258
            };
            static constexpr uint8_t kLenExtra[29] = {
                0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 2, 2, 2, 2,
                3, 3, 3, 3, 4, 4, 4, 4, 5, 5, 5, 5, 0
            };
            static constexpr uint16_t kDistBase[30] = {
                1, 2, 3, 4, 5, 7, 9, 13, 17, 25, 33, 49, 65, 97, 129, 193,
                257, 385, 513, 769, 1025, 1537, 2049, 3073, 4097, 6145,
                8193, 12289, 16385, 24577
            };
            static constexpr uint8_t kDistExtra[30] = {
                0, 0, 0, 0, 1, 1, 2, 2, 3, 3, 4, 4, 5, 5, 6, 6,
                7, 7, 8, 8, 9, 9, 10, 10, 11, 11, 12, 12, 13, 13
            };
            static constexpr uint8_t kCodeLenOrder[19] = {
                16, 17, 18, 0, 8, 7, 9, 6, 10, 5, 11, 4, 12, 3, 13, 2, 14, 1, 15
            };

            Dst.clear();
            if (ExpectedSize > 0 && ExpectedSize <= 128 * 1024 * 1024)
            {
                Dst.reserve(ExpectedSize);
            }

            BitReader Br{ Src, SrcLen, 0, 0, 0 };
            uint32_t BFinal = 0;

            do
            {
                uint32_t BType = 0;
                if (!Br.ReadBits(1, BFinal) || !Br.ReadBits(2, BType)) return false;

                if (BType == 0)
                {
                    uint8_t Hdr[4]{};
                    if (!Br.ReadAlignedBytes(Hdr, 4)) return false;
                    const uint16_t Len = ReadLE16(Hdr);
                    const uint16_t NLen = ReadLE16(Hdr + 2);
                    if (static_cast<uint16_t>(~Len) != NLen) return false;
                    const size_t OldSize = Dst.size();
                    Dst.resize(OldSize + Len);
                    if (!Br.ReadAlignedBytes(Dst.data() + OldSize, Len)) return false;
                }
                else if (BType == 1 || BType == 2)
                {
                    HuffmanTable LitLenTable, DistTable;
                    if (BType == 1)
                    {
                        uint8_t LitLengths[288]{};
                        for (int i = 0; i <= 143; ++i) LitLengths[i] = 8;
                        for (int i = 144; i <= 255; ++i) LitLengths[i] = 9;
                        for (int i = 256; i <= 279; ++i) LitLengths[i] = 7;
                        for (int i = 280; i <= 287; ++i) LitLengths[i] = 8;
                        uint8_t DistLengths[32]{};
                        std::fill(std::begin(DistLengths), std::end(DistLengths), static_cast<uint8_t>(5));
                        if (!LitLenTable.Build(LitLengths, 288) || !DistTable.Build(DistLengths, 32)) return false;
                    }
                    else
                    {
                        uint32_t HLit = 0, HDist = 0, HCLen = 0;
                        if (!Br.ReadBits(5, HLit) || !Br.ReadBits(5, HDist) || !Br.ReadBits(4, HCLen)) return false;
                        const int NumLit = static_cast<int>(HLit) + 257;
                        const int NumDist = static_cast<int>(HDist) + 1;
                        const int NumCodeLen = static_cast<int>(HCLen) + 4;
                        if (NumLit > 286 || NumDist > 30) return false;

                        uint8_t CodeLenLengths[19]{};
                        for (int i = 0; i < NumCodeLen; ++i)
                        {
                            uint32_t V = 0;
                            if (!Br.ReadBits(3, V)) return false;
                            CodeLenLengths[kCodeLenOrder[i]] = static_cast<uint8_t>(V);
                        }
                        HuffmanTable CodeLenTable;
                        if (!CodeLenTable.Build(CodeLenLengths, 19)) return false;

                        std::vector<uint8_t> AllLengths(static_cast<size_t>(NumLit + NumDist), 0);
                        int Idx = 0;
                        while (Idx < NumLit + NumDist)
                        {
                            uint16_t Sym = 0;
                            if (!CodeLenTable.Decode(Br, Sym)) return false;
                            if (Sym < 16)
                            {
                                AllLengths[static_cast<size_t>(Idx++)] = static_cast<uint8_t>(Sym);
                            }
                            else
                            {
                                uint8_t RepeatVal = 0;
                                uint32_t Extra = 0;
                                int RepeatCnt = 0;
                                if (Sym == 16)
                                {
                                    if (Idx == 0 || !Br.ReadBits(2, Extra)) return false;
                                    RepeatVal = AllLengths[static_cast<size_t>(Idx - 1)];
                                    RepeatCnt = 3 + static_cast<int>(Extra);
                                }
                                else if (Sym == 17)
                                {
                                    if (!Br.ReadBits(3, Extra)) return false;
                                    RepeatVal = 0;
                                    RepeatCnt = 3 + static_cast<int>(Extra);
                                }
                                else if (Sym == 18)
                                {
                                    if (!Br.ReadBits(7, Extra)) return false;
                                    RepeatVal = 0;
                                    RepeatCnt = 11 + static_cast<int>(Extra);
                                }
                                else
                                {
                                    return false;
                                }
                                if (Idx + RepeatCnt > NumLit + NumDist) return false;
                                for (int r = 0; r < RepeatCnt; ++r)
                                {
                                    AllLengths[static_cast<size_t>(Idx++)] = RepeatVal;
                                }
                            }
                        }

                        if (!LitLenTable.Build(AllLengths.data(), NumLit) ||
                            !DistTable.Build(AllLengths.data() + NumLit, NumDist))
                        {
                            return false;
                        }
                    }

                    while (true)
                    {
                        uint16_t Sym = 0;
                        if (!LitLenTable.Decode(Br, Sym)) return false;
                        if (Sym < 256)
                        {
                            Dst.push_back(static_cast<uint8_t>(Sym));
                        }
                        else if (Sym == 256)
                        {
                            break;
                        }
                        else
                        {
                            const int LenIdx = static_cast<int>(Sym) - 257;
                            if (LenIdx < 0 || LenIdx >= 29) return false;
                            uint32_t ExtraLen = 0;
                            if (!Br.ReadBits(kLenExtra[LenIdx], ExtraLen)) return false;
                            const size_t Length = static_cast<size_t>(kLenBase[LenIdx]) + ExtraLen;

                            uint16_t DistSym = 0;
                            if (!DistTable.Decode(Br, DistSym) || DistSym >= 30) return false;
                            uint32_t ExtraDist = 0;
                            if (!Br.ReadBits(kDistExtra[DistSym], ExtraDist)) return false;
                            const size_t Distance = static_cast<size_t>(kDistBase[DistSym]) + ExtraDist;

                            if (Distance == 0 || Distance > Dst.size()) return false;
                            const size_t CopyStart = Dst.size() - Distance;
                            for (size_t k = 0; k < Length; ++k)
                            {
                                Dst.push_back(Dst[CopyStart + k]);
                            }
                        }
                    }
                }
                else
                {
                    return false;
                }
            } while (!BFinal);

            return true;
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
            bool IsString() const { return std::holds_alternative<std::string>(Data); }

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
                if (Cp <= 0x7F) Out.push_back(static_cast<char>(Cp));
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
                ++Pos_;
                JsonArray Arr;
                SkipWs();
                if (Pos_ < S_.size() && S_[Pos_] == ']') { ++Pos_; Out.Data = std::move(Arr); return true; }
                while (Pos_ < S_.size())
                {
                    JsonValue Elem;
                    if (!ParseValue(Elem, Depth)) return false;
                    Arr.push_back(std::move(Elem));
                    SkipWs();
                    if (Pos_ < S_.size() && S_[Pos_] == ',') { ++Pos_; continue; }
                    if (Pos_ < S_.size() && S_[Pos_] == ']') { ++Pos_; Out.Data = std::move(Arr); return true; }
                    return false;
                }
                return false;
            }

            bool ParseObject(JsonValue& Out, int Depth)
            {
                ++Pos_;
                JsonObject Obj;
                SkipWs();
                if (Pos_ < S_.size() && S_[Pos_] == '}') { ++Pos_; Out.Data = std::move(Obj); return true; }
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
                    if (Pos_ < S_.size() && S_[Pos_] == ',') { ++Pos_; continue; }
                    if (Pos_ < S_.size() && S_[Pos_] == '}') { ++Pos_; Out.Data = std::move(Obj); return true; }
                    return false;
                }
                return false;
            }
        };

        // ---------------------------------------------------------------------
        // WinHTTP HTTPS Client (with HTTP Range support)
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
            std::optional<std::pair<uint64_t, uint64_t>> ByteRange,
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

            const std::wstring UserAgent = std::wstring(L"PrismZip/") + kCurrentVersion;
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
            if (!ByteRange.has_value())
            {
                DWORD Decomp = WINHTTP_DECOMPRESSION_FLAG_ALL;
                ::WinHttpSetOption(Session, WINHTTP_OPTION_DECOMPRESSION, &Decomp, sizeof(Decomp));
            }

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
            if (ByteRange.has_value())
            {
                std::wstring RangeHdr = L"Range: bytes=" +
                    std::to_wstring(ByteRange->first) + L"-" +
                    std::to_wstring(ByteRange->second) + L"\r\n";
                ::WinHttpAddRequestHeaders(
                    Request, RangeHdr.c_str(), static_cast<DWORD>(RangeHdr.size()),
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
                if (Available == 0) break;

                const DWORD ToRead = std::min<DWORD>(Available, static_cast<DWORD>(Buffer.size()));
                DWORD ReadBytes = 0;
                if (!::WinHttpReadData(Request, Buffer.data(), ToRead, &ReadBytes))
                {
                    OutError = std::wstring(lgx::Loc(L"Failed reading download stream.", L"读取下载数据失败。"));
                    return false;
                }
                if (ReadBytes == 0) break;

                TotalReceived += ReadBytes;
                if (!Sink(Buffer.data(), ReadBytes, TotalReceived, ContentLen))
                {
                    OutError = std::wstring(lgx::Loc(L"Failed to write downloaded data.", L"写入下载数据失败。"));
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
                Url, AcceptHeader, std::nullopt, nullptr,
                [&](const char* Data, size_t Len, uint64_t Total, uint64_t) -> bool
                {
                    if (Total > 4 * 1024 * 1024) return false;
                    OutBody.append(Data, Len);
                    return true;
                },
                OutStatusCode,
                OutError);
        }

        bool HttpGetRangeBytes(
            const std::wstring& Url,
            uint64_t StartByte,
            uint64_t EndByte,
            std::atomic<bool>* CancelFlag,
            const std::function<void(uint64_t Received)>& OnChunk,
            std::vector<uint8_t>& OutBytes,
            std::wstring& OutError)
        {
            OutBytes.clear();
            if (EndByte < StartByte) return false;
            const uint64_t Expected = EndByte - StartByte + 1;
            if (Expected > 64ULL * 1024 * 1024) return false;
            OutBytes.reserve(static_cast<size_t>(Expected));

            DWORD Status = 0;
            const bool Ok = HttpDownload(
                Url,
                L"application/octet-stream",
                std::make_pair(StartByte, EndByte),
                CancelFlag,
                [&](const char* Data, size_t Len, uint64_t Total, uint64_t) -> bool
                {
                    if (Total > Expected + 4096) return false;
                    OutBytes.insert(OutBytes.end(),
                        reinterpret_cast<const uint8_t*>(Data),
                        reinterpret_cast<const uint8_t*>(Data) + Len);
                    if (OnChunk) OnChunk(Total);
                    return true;
                },
                Status,
                OutError);

            return Ok && (Status == 206 || (Status == 200 && StartByte == 0 && OutBytes.size() == Expected));
        }

        // ---------------------------------------------------------------------
        // Remote ZIP Central Directory Parser (via HTTP Range)
        // ---------------------------------------------------------------------

        bool FetchRemoteZipDirectory(
            const std::wstring& ZipUrl,
            uint64_t ZipTotalSize,
            std::vector<DeltaFileEntry>& OutEntries)
        {
            OutEntries.clear();
            if (ZipTotalSize < 22) return false;

            const uint64_t TailLen = std::min<uint64_t>(65536, ZipTotalSize);
            const uint64_t TailStart = ZipTotalSize - TailLen;
            std::vector<uint8_t> Tail;
            std::wstring Err;
            if (!HttpGetRangeBytes(ZipUrl, TailStart, ZipTotalSize - 1, nullptr, nullptr, Tail, Err))
            {
                return false;
            }
            if (Tail.size() < 22) return false;

            // Locate End of Central Directory (PK\x05\x06)
            size_t EocdPos = static_cast<size_t>(-1);
            for (size_t i = Tail.size() - 22; ; --i)
            {
                if (ReadLE32(Tail.data() + i) == 0x06054B50u)
                {
                    const uint16_t CommentLen = ReadLE16(Tail.data() + i + 20);
                    if (i + 22 + CommentLen == Tail.size())
                    {
                        EocdPos = i;
                        break;
                    }
                }
                if (i == 0) break;
            }
            if (EocdPos == static_cast<size_t>(-1)) return false;

            const uint32_t CdSize = ReadLE32(Tail.data() + EocdPos + 12);
            const uint32_t CdOffset = ReadLE32(Tail.data() + EocdPos + 16);
            if (CdSize == 0 || static_cast<uint64_t>(CdOffset) + CdSize > ZipTotalSize)
            {
                return false;
            }

            std::vector<uint8_t> CdBuf;
            const uint8_t* CdPtr = nullptr;
            if (CdOffset >= TailStart && (static_cast<uint64_t>(CdOffset) - TailStart + CdSize) <= Tail.size())
            {
                CdPtr = Tail.data() + (CdOffset - TailStart);
            }
            else
            {
                if (!HttpGetRangeBytes(ZipUrl, CdOffset, static_cast<uint64_t>(CdOffset) + CdSize - 1,
                        nullptr, nullptr, CdBuf, Err) || CdBuf.size() < CdSize)
                {
                    return false;
                }
                CdPtr = CdBuf.data();
            }

            size_t Pos = 0;
            while (Pos + 46 <= CdSize)
            {
                if (ReadLE32(CdPtr + Pos) != 0x02014B50u) break;
                const uint16_t Method = ReadLE16(CdPtr + Pos + 10);
                const uint32_t Crc = ReadLE32(CdPtr + Pos + 16);
                const uint32_t CompSize = ReadLE32(CdPtr + Pos + 20);
                const uint32_t UncompSize = ReadLE32(CdPtr + Pos + 24);
                const uint16_t NameLen = ReadLE16(CdPtr + Pos + 28);
                const uint16_t ExtraLen = ReadLE16(CdPtr + Pos + 30);
                const uint16_t CommentLen = ReadLE16(CdPtr + Pos + 32);
                const uint32_t LocalOff = ReadLE32(CdPtr + Pos + 42);

                if (Pos + 46 + NameLen + ExtraLen + CommentLen > CdSize) break;
                std::string_view NameUtf8(reinterpret_cast<const char*>(CdPtr + Pos + 46), NameLen);
                Pos += 46 + NameLen + ExtraLen + CommentLen;

                if (NameUtf8.empty() || NameUtf8.back() == '/' || NameUtf8.back() == '\\')
                {
                    continue; // directory entry
                }
                if (Method != 0 && Method != 8)
                {
                    return false; // unsupported method -> fall back to full installer
                }

                std::wstring Rel = Utf8ToWide(NameUtf8);
                std::replace(Rel.begin(), Rel.end(), L'/', L'\\');
                while (!Rel.empty() && Rel.front() == L'\\') Rel.erase(Rel.begin());
                if (Rel.empty() || Rel.find(L"..") != std::wstring::npos) continue;

                DeltaFileEntry E;
                E.RelativePath = std::move(Rel);
                E.CompressionMethod = Method;
                E.Crc32 = Crc;
                E.CompressedSize = CompSize;
                E.UncompressedSize = UncompSize;
                E.LocalHeaderOffset = LocalOff;
                E.NameLength = NameLen;
                E.DownloadSize = CompSize;
                OutEntries.push_back(std::move(E));
            }

            return !OutEntries.empty();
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

    bool ComputeFileCrc32AndSize(const std::wstring& FilePath, uint32_t& OutCrc32, uint64_t& OutSize)
    {
        OutCrc32 = 0;
        OutSize = 0;
        HANDLE File = ::CreateFileW(
            FilePath.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE,
            nullptr, OPEN_EXISTING, FILE_FLAG_SEQUENTIAL_SCAN, nullptr);
        if (File == INVALID_HANDLE_VALUE) return false;

        std::vector<uint8_t> Buf(65536);
        DWORD ReadBytes = 0;
        uint32_t Crc = 0;
        uint64_t Total = 0;
        while (::ReadFile(File, Buf.data(), static_cast<DWORD>(Buf.size()), &ReadBytes, nullptr) && ReadBytes > 0)
        {
            Crc = UpdateCrc32(Crc, Buf.data(), ReadBytes);
            Total += ReadBytes;
        }
        ::CloseHandle(File);
        OutCrc32 = Crc;
        OutSize = Total;
        return true;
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

        // Locate Portable ZIP (for zero-clutter HTTP Range delta updates) & Setup EXE (fallback)
        if (const JsonValue* AssetsVal = Root.Get("assets"))
        {
            if (const auto* Assets = AssetsVal->AsArray())
            {
                for (const auto& Asset : *Assets)
                {
                    const std::wstring Name = ToLowerW(Asset.GetWide("name"));
                    const std::wstring Url = Asset.GetWide("browser_download_url");
                    const uint64_t Size = Asset.GetUInt64("size");
                    if (Name.ends_with(L".zip") && Name.find(L"prismzip") != std::wstring::npos)
                    {
                        Plan.PortableZipUrl = Url;
                        Plan.PortableZipSize = Size;
                    }
                    else if (Name.find(L"setup") != std::wstring::npos && Name.ends_with(L".exe"))
                    {
                        Plan.InstallerUrl = Url;
                        Plan.InstallerSize = Size;
                    }
                }
            }
        }

        // Read remote ZIP Central Directory via HTTP Range (only ~64 KB) and diff against local files
        if (!Plan.PortableZipUrl.empty() && Plan.PortableZipSize >= 22)
        {
            std::vector<DeltaFileEntry> RemoteEntries;
            if (FetchRemoteZipDirectory(Plan.PortableZipUrl, Plan.PortableZipSize, RemoteEntries))
            {
                Plan.TotalManifestFiles = static_cast<uint32_t>(RemoteEntries.size());
                uint64_t DeltaSum = 0;
                std::vector<DeltaFileEntry> Diff;

                for (auto& Entry : RemoteEntries)
                {
                    const std::wstring LocalPath = (fs::path(AppDir) / Entry.RelativePath).wstring();
                    uint32_t LocalCrc = 0;
                    uint64_t LocalSize = 0;
                    const bool Exists = ComputeFileCrc32AndSize(LocalPath, LocalCrc, LocalSize);
                    if (!Exists || LocalSize != Entry.UncompressedSize || LocalCrc != Entry.Crc32)
                    {
                        DeltaSum += Entry.CompressedSize;
                        Diff.push_back(std::move(Entry));
                    }
                }

                if (!Diff.empty())
                {
                    Plan.IsIncremental = true;
                    Plan.DeltaFiles = std::move(Diff);
                    Plan.DeltaDownloadBytes = DeltaSum;
                    Plan.FullPackageBytes = (Plan.InstallerSize > 0) ? Plan.InstallerSize : Plan.PortableZipSize;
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

        if (Plan.IsIncremental && !Plan.DeltaFiles.empty() && !Plan.PortableZipUrl.empty())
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

                // Fetch Local File Header + compressed payload in one HTTP Range request
                const uint64_t Headroom = 30ULL + Entry.NameLength + 256ULL;
                const uint64_t RangeStart = Entry.LocalHeaderOffset;
                const uint64_t RangeEnd = std::min<uint64_t>(
                    Plan.PortableZipSize - 1,
                    RangeStart + Headroom + Entry.CompressedSize - 1);

                std::vector<uint8_t> Chunk;
                if (!HttpGetRangeBytes(
                        Plan.PortableZipUrl,
                        RangeStart,
                        RangeEnd,
                        &CancelFlag,
                        [&](uint64_t Received)
                        {
                            const uint64_t Overall = std::min<uint64_t>(TotalBytes, CompletedBytes + Received);
                            OnProgress(
                                static_cast<float>(Overall) / static_cast<float>(TotalBytes) * 0.92f,
                                IndexPrefix + std::wstring(lgx::Loc(L"Downloading ", L"正在增量下载 ")) + Entry.RelativePath);
                        },
                        Chunk,
                        OutError))
                {
                    return false;
                }

                if (Chunk.size() < 30 || ReadLE32(Chunk.data()) != 0x04034B50u)
                {
                    OutError = std::wstring(lgx::Loc(L"Invalid ZIP entry header: ", L"无效的增量数据头：")) + Entry.RelativePath;
                    return false;
                }

                const uint16_t LocalNameLen = ReadLE16(Chunk.data() + 26);
                const uint16_t LocalExtraLen = ReadLE16(Chunk.data() + 28);
                const size_t DataOffset = 30u + LocalNameLen + LocalExtraLen;
                const size_t NeededSize = DataOffset + Entry.CompressedSize;

                // If local extra field exceeded our 256-byte headroom, fetch the exact remainder
                if (Chunk.size() < NeededSize)
                {
                    const uint64_t RemStart = RangeStart + Chunk.size();
                    const uint64_t RemEnd = RangeStart + NeededSize - 1;
                    std::vector<uint8_t> Rem;
                    if (!HttpGetRangeBytes(Plan.PortableZipUrl, RemStart, RemEnd, &CancelFlag, nullptr, Rem, OutError))
                    {
                        return false;
                    }
                    Chunk.insert(Chunk.end(), Rem.begin(), Rem.end());
                }
                if (Chunk.size() < NeededSize)
                {
                    OutError = std::wstring(lgx::Loc(L"Incomplete ZIP entry data: ", L"增量数据下载不完整：")) + Entry.RelativePath;
                    return false;
                }

                std::vector<uint8_t> Unpacked;
                if (Entry.CompressionMethod == 0)
                {
                    Unpacked.assign(Chunk.begin() + DataOffset, Chunk.begin() + NeededSize);
                }
                else if (Entry.CompressionMethod == 8)
                {
                    if (!InflateRaw(Chunk.data() + DataOffset, Entry.CompressedSize, Unpacked, Entry.UncompressedSize))
                    {
                        OutError = std::wstring(lgx::Loc(L"Failed to decompress: ", L"解压增量文件失败：")) + Entry.RelativePath;
                        return false;
                    }
                }
                else
                {
                    OutError = std::wstring(lgx::Loc(L"Unsupported compression method.", L"不支持的压缩算法。"));
                    return false;
                }

                const uint32_t ActualCrc = UpdateCrc32(0, Unpacked.data(), Unpacked.size());
                if (Unpacked.size() != Entry.UncompressedSize || ActualCrc != Entry.Crc32)
                {
                    OutError = std::wstring(lgx::Loc(L"CRC-32 verification failed: ", L"CRC-32 完整性校验失败：")) + Entry.RelativePath;
                    return false;
                }

                const fs::path StagedTarget = fs::path(FilesStageDir) / Entry.RelativePath;
                fs::create_directories(StagedTarget.parent_path(), Ec);
                std::ofstream OutFile(StagedTarget, std::ios::binary | std::ios::trunc);
                if (!OutFile)
                {
                    OutError = std::wstring(lgx::Loc(L"Cannot write staged file: ", L"无法写入临时文件：")) + Entry.RelativePath;
                    return false;
                }
                if (!Unpacked.empty())
                {
                    OutFile.write(reinterpret_cast<const char*>(Unpacked.data()),
                        static_cast<std::streamsize>(Unpacked.size()));
                }
                OutFile.close();
                if (!OutFile)
                {
                    OutError = std::wstring(lgx::Loc(L"Failed saving staged file: ", L"保存临时文件失败：")) + Entry.RelativePath;
                    return false;
                }

                CompletedBytes += Entry.CompressedSize;
            }

            OnProgress(0.97f, std::wstring(lgx::Loc(L"Preparing atomic file swap...", L"校验通过，准备应用增量更新...")));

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
            Ps += L"            if (Test-Path $bak) { $bak = $dst + '.upd_bak_' + [DateTime]::UtcNow.Ticks }\r\n";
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
            std::nullopt,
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

        std::wstring Ps;
        Ps += L"$parentPid = " + std::to_wstring(CurrentPid) + L"\r\n";
        Ps += L"$appDir = '" + EscapePsSingleQuoted(AppDir) + L"'\r\n";
        Ps += L"$setup = '" + EscapePsSingleQuoted(InstallerPath) + L"'\r\n";
        Ps += L"$stageRoot = '" + EscapePsSingleQuoted(StageRoot) + L"'\r\n";
        Ps += L"for ($i = 0; $i -lt 60; $i++) {\r\n";
        Ps += L"    if (-not (Get-Process -Id $parentPid -ErrorAction SilentlyContinue)) { break }\r\n";
        Ps += L"    Start-Sleep -Milliseconds 250\r\n";
        Ps += L"}\r\n";
        Ps += L"Start-Process -FilePath $setup -ArgumentList '--silent', '--no-desktop', '--no-context-menu', '--no-assoc', \"--dir=$appDir\" -Wait\r\n";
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
