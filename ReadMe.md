# <img src="Assets/PrismZip.png" width="40" align="absmiddle" /> PrismZip

**PrismZip** is an unofficial, open-source modern file archiver for Windows built on **[NanaZip 7.0](https://github.com/M2Team/NanaZip)** and **7-Zip**, featuring a native **Direct2D / DirectComposition Liquid Glass** interface powered by **LiquidGlassUI**.

> [!NOTE]
> PrismZip is an independent community fork and is not affiliated with or endorsed by Kenji Mouri or M2-Team. All upstream credits and licenses are preserved in [License.md](License.md).

---

## Highlights / 主要特性

- **Native Liquid Glass UI（纯原生液态玻璃界面）**
  - Completely replaces UWP XAML Islands (`Mile.Xaml`) with a native Direct2D / DirectComposition optical glass engine across the main File Manager and all dialogs (Extract, Compress, Password, Overwrite, Progress, Copy/Move, Properties, About).
  - 20px hardware per-primitive anti-aliased rounded corners, light/dark theme switching, and customizable backdrops: **Aurora MeshGradient**, **Saplings**, **Custom Image**, and **Solid**.
  - Configurable dynamic backdrop flow with **30 / 60 FPS** cap and automatic pause when inactive or minimized.
  - Configurable toolbar style (**Icons & Text** / **Icons Only**) with glass hover tooltips.
- **Full Archive & File Management（完整压缩包与文件管理体验）**
  - Based on **NanaZip 7.0 (7.0.1935.0)** with 7-Zip 26.06 mainline, 7-Zip ZS codecs, and broad read-only image/format support.
  - Dual-pane mode with proportional auto-scaling on window resize.
  - Full OLE drag-and-drop: drag out of archives with lazy extraction, drop into file list to add to archive/current folder, or drop anywhere on the window to open/compress.
  - System clipboard `Ctrl+C` / `Ctrl+X` / `Ctrl+V` across archives, subfolders, and external Windows File Explorer folders.
  - Includes community UX enhancements: Windows Hello Password Vault (content-fingerprint matched), archive filename code page switching, automatic `.tar` wrapping/penetration for single-stream formats (`.tar.gz`, `.tar.xz`, `.tar.zst`), skip already-compressed files, and human-readable file sizes (IEC).
- **Performance & Memory Optimizations（性能与内存优化）**
  - 64-slot virtualized `TextRun` recycling for large directories/archives.
  - Lazy-loaded second pane and settings/vault drawers, 0.5x downsampled frosted blur, zero-blur Solid mode, corner-only anti-aliased layer masking, and automatic `IDXGIDevice3::Trim()` on minimize.

---

## Settings & Isolation / 配置隔离

PrismZip stores its per-user configuration under `HKEY_CURRENT_USER\Software\PrismZip` and its Password Vault under `%LOCALAPPDATA%\PrismZip\Vault`, completely isolated from upstream NanaZip installations.

---

## Building from Source / 从源码构建

### Prerequisites
- Visual Studio 2022 (Desktop development with C++ workload, MSVC v143)
- Windows 10/11 SDK (`10.0.22621.0` or newer, including `fxc.exe` for HLSL shaders)

### Build Commands (Release x64)
Open `PrismZip.slnx` in Visual Studio 2022, or build from command line:
```cmd
RestoreNuGetPackages.cmd
msbuild NanaZip.UI.Modern\NanaZip.Modern.FileManager.vcxproj -t:Build -p:Configuration=Release -p:Platform=x64 -m
```

To package a clean portable distribution (`PrismZip.exe` + runtime DLLs/fonts only):
```powershell
powershell -ExecutionPolicy Bypass -File .\PackPortable.ps1
```

To build and package the standalone LiquidGlass `.exe` installer (with Desktop shortcut, Default Archiver association, and clean Add/Remove Programs uninstaller):
```powershell
powershell -ExecutionPolicy Bypass -File .\PackInstaller.ps1
```

Outputs are placed under `Output\Portable\PrismZip-x64\`, `Output\Portable\PrismZip-1.0-x64.zip`, and `Output\Portable\PrismZip-Setup-1.0-x64.exe`.

---

## Credits & License / 致谢与开源协议

- **[NanaZip](https://github.com/M2Team/NanaZip)** by M2-Team (MIT License)
- **[7-Zip](https://www.7-zip.org/)** by Igor Pavlov (GNU LGPL v2.1+ / BSD 3-Clause / unRAR restriction)
- **[NanaZip Rev](https://github.com/kaixinol/NanaZipRev)** community UX enhancements (MIT License)
- **[LiquidGlassUI](LiquidGlassUI-main/LICENSE)** optical glass UI engine (GNU AGPL v3.0)

Because PrismZip links against **LiquidGlassUI (GNU AGPL v3.0)**, the combined distribution of PrismZip is licensed under the **GNU Affero General Public License v3.0 (AGPL-3.0)** while preserving all upstream component licenses. See [License.md](License.md) and [LiquidGlassUI-main/LICENSE](LiquidGlassUI-main/LICENSE) for complete details.
