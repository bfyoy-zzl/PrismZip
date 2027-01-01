<div align="center">

<img src="Assets/PrismZip.png" width="96" height="96" alt="PrismZip Icon" />

# PrismZip

**A modern Windows archive manager built on NanaZip 7.0 & 7-Zip, featuring a native Direct2D / DirectComposition Liquid Glass interface.**

<p>
  <a href="https://github.com/bfyoy-zzl/PrismZip/releases/latest">
    <img src="https://img.shields.io/github/v/release/bfyoy-zzl/PrismZip?style=flat-square&color=1B85F5&label=Release" alt="Latest Release" />
  </a>
  <img src="https://img.shields.io/badge/Platform-Windows%2010%2F11%20x64-0078D4?style=flat-square" alt="Platform" />
  <img src="https://img.shields.io/badge/UI-Direct2D%20%2F%20LiquidGlassUI-6C63FF?style=flat-square" alt="UI Engine" />
  <a href="License.md">
    <img src="https://img.shields.io/badge/License-AGPL--3.0-2EA043?style=flat-square" alt="License" />
  </a>
</p>

<p>
  <strong>English</strong> &nbsp;|&nbsp; <a href="README.zh-CN.md">简体中文</a>
</p>

<p>
  <a href="https://github.com/bfyoy-zzl/PrismZip/releases/latest">Download Latest Release</a>
  &nbsp;&middot;&nbsp;
  <a href="#preview">Preview</a>
  &nbsp;&middot;&nbsp;
  <a href="#features">Features</a>
  &nbsp;&middot;&nbsp;
  <a href="#building-from-source">Build from Source</a>
</p>

</div>

> [!NOTE]
> PrismZip is an independent open-source community fork and is not affiliated with or endorsed by Kenji Mouri or M2-Team. All upstream credits and licenses are preserved in [License.md](License.md).

---

## Preview

### Liquid Glass File Manager — Light & Dark Modes

<table>
  <tr>
    <td align="center" width="50%">
      <img src="Assets/Screenshots/MainLight.png" alt="PrismZip Light Mode" />
      <br /><sub><b>Light Mode</b> · Aurora MeshGradient Glass</sub>
    </td>
    <td align="center" width="50%">
      <img src="Assets/Screenshots/MainDark.png" alt="PrismZip Dark Mode" />
      <br /><sub><b>Dark Mode</b> · Adaptive Optical Refraction</sub>
    </td>
  </tr>
</table>

### Minimalist Liquid Glass Installer & Custom 3D File Icons

<table>
  <tr>
    <td align="center" width="38%">
      <img src="Assets/Screenshots/SetupLight.png" alt="PrismZip LiquidGlass Setup Installer" />
      <br /><sub><b>Native LiquidGlass Setup</b> · Desktop, Context Menu & Associations</sub>
    </td>
    <td align="center" width="62%">
      <img src="Assets/IconPreview.png" alt="PrismZip 3D Glass File Icons" />
      <br /><sub><b>16 Bespoke 3D Capsule File Icons</b> · Crisp at 16–256 px in Light & Dark</sub>
    </td>
  </tr>
</table>

---

## Features

### Native Liquid Glass UI
- **Pure Direct2D / DirectComposition**: Completely replaces UWP XAML Islands (`Mile.Xaml`) across the main File Manager and every dialog (Extract, Compress, Password, Overwrite, Progress, Copy/Move, Properties, About).
- **Refined Visual Customization**: 20px hardware anti-aliased rounded corners, automatic System / Light / Dark themes, and four glass backdrops — **Aurora MeshGradient**, **Saplings**, **Custom Image**, and **Solid**.
- **Power-Aware Motion**: Configurable **30 / 60 FPS** shader backdrop cap that automatically pauses when inactive or minimized, plus **Icons & Text** / **Icons Only** toolbar styles with frosted hover tooltips.

### Complete Archive & File Management
- **NanaZip 7.0 + 7-Zip 26.06 Core**: Full support for `.7z`, `.zip`, `.rar`, `.tar`, `.gz`, `.xz`, `.zst`, `.bz2`, `.lz4`, `.iso`, `.cab`, `.wim`, `.dmg`, and 7-Zip ZS codecs.
- **Dual-Pane & Full Drag-and-Drop**: Toggleable dual-pane view (`F9`) with proportional resizing, OLE drag-out with lazy extraction, drag-in to add/open, and full `Ctrl+C` / `Ctrl+X` / `Ctrl+V` clipboard integration with Windows File Explorer.
- **Smart Archive Ergonomics**: Windows Hello **Password Vault** (content-fingerprint matched), live archive filename code page switching (`UTF-8`, `GBK`, `Shift-JIS`, `Big5`, etc.), automatic `.tar` penetration for `.tar.gz` / `.tar.xz` / `.tar.zst`, and IEC human-readable file sizes.

### Customizable Explorer Context Menu & File Icons
- **13 Toggleable Right-Click Menu Items**: Enable or disable the File Explorer cascading context menu and cherry-pick any combination of the 13 actions right inside **Settings → Explorer Context Menu → Items** (*Open archive*, *Test archive*, *Extract files...*, *Extract Here*, *Extract Here (Smart)*, *Extract to `<Folder>`*, *Add to archive...*, *Add to `.7z` / `.zip`*, *Compress and email*, and cascading *HASH* checksums).
- **16 Custom 3D Glass Capsule Icons**: Multi-resolution (16–256 px) `.ico` set for `.zip`, `.7z`, `.rar`, `.tar`, `.gz`, `.xz`, `.zst`, `.bz2`, `.iso`, `.cab`, `.wim`, `.dmg`, `.lz4`, `.001`, and generic archives, with one-click jump to **Windows Default Apps** inside Settings.

### Native Setup Installer & Online Incremental Updates
- **Standard `.exe` Installer**: Single-file LiquidGlass setup (`PrismZip-Setup-*-x64.exe`) with custom install path, Desktop shortcut, Explorer context menu, default archiver registration, locked-DLL safe overwrite, and a lightweight `Uninstall.exe` registered in Windows Apps & Features.
- **File-Level Delta Updates**: Built-in **Automatic Update Check** toggle and **Check Now** button in both **Settings** and **About**. Compares local SHA-256 hashes against GitHub Release `update-manifest.json` and downloads only changed files as LZX-compressed `.cab` deltas (e.g., ~1 MB instead of ~7.6 MB when only `PrismZip.exe` changes), with SHA-256 verification and automatic rollback on failure.

### Performance & Memory Optimizations
- 64-slot virtualized `TextRun` recycling for large archives and directories.
- Lazy-loaded second pane and settings/vault drawers, 0.5x downsampled blur, zero-blur Solid mode, and automatic `IDXGIDevice3::Trim()` on minimize.

---

## Download & Installation

Grab the latest build from **[GitHub Releases](https://github.com/bfyoy-zzl/PrismZip/releases/latest)**:

| Package | File | Description |
| :--- | :--- | :--- |
| **Standard Installer (Recommended)** | `PrismZip-Setup-1.0.0-x64.exe` | Per-user LiquidGlass installer (no UAC required) with Desktop shortcut, Explorer context menu, file icons & clean uninstaller. |
| **Portable Edition** | `PrismZip-1.0.0-x64.zip` | Extract anywhere and run `PrismZip.exe` directly. Includes `RegisterFileAssociations.ps1` for optional registration. |

> [!TIP]
> - On **Windows 11**, Microsoft protects already-associated extensions (such as `.zip` / `.7z`) via `UserChoice`. When the installer detects an existing default app, it automatically opens **Windows Default Apps → PrismZip** so you can confirm in one click.
> - Because PrismZip is distributed as a standard unpackaged Win32 `.exe`, the Explorer right-click menu appears under **Show more options** (`Shift + F10`) on Windows 11.

---

## Settings & Isolation

PrismZip stores its per-user settings under `HKEY_CURRENT_USER\Software\PrismZip` and its Password Vault under `%LOCALAPPDATA%\PrismZip\Vault`, completely isolated from upstream NanaZip or 7-Zip installations.

---

## Building from Source

### Prerequisites
- Visual Studio 2022 (Desktop development with C++ workload, MSVC v143)
- Windows 10/11 SDK (`10.0.22621.0` or newer, including `fxc.exe` for HLSL shaders)

### Build Commands (Release x64)
Open `PrismZip.slnx` in Visual Studio 2022, or build from command line:

```cmd
RestoreNuGetPackages.cmd
msbuild NanaZip.UI.Modern\NanaZip.Modern.FileManager.vcxproj -t:Build -p:Configuration=Release -p:Platform=x64 -m
```

### Packaging Scripts

```powershell
# 1. Package clean portable directory & zip
powershell -ExecutionPolicy Bypass -File .\PackPortable.ps1

# 2. Build & package the standalone LiquidGlass .exe installer
powershell -ExecutionPolicy Bypass -File .\PackInstaller.ps1

# 3. Generate full GitHub Release bundle (Setup exe + Portable zip + update-manifest.json + LZX delta cabs)
powershell -ExecutionPolicy Bypass -File .\BuildReleaseAssets.ps1 -Version 1.0.0 -Notes "Release notes"
```

---

## Credits & License

- **[NanaZip](https://github.com/M2Team/NanaZip)** by M2-Team (MIT License)
- **[7-Zip](https://www.7-zip.org/)** by Igor Pavlov (GNU LGPL v2.1+ / BSD 3-Clause / unRAR restriction)
- **[NanaZip Rev](https://github.com/kaixinol/NanaZipRev)** community UX enhancements (MIT License)
- **[LiquidGlassUI](LiquidGlassUI-main/LICENSE)** optical glass UI engine (GNU AGPL v3.0)

Because PrismZip links against **LiquidGlassUI (GNU AGPL v3.0)**, the combined distribution of PrismZip is licensed under the **GNU Affero General Public License v3.0 (AGPL-3.0)** while preserving all upstream component licenses. See [License.md](License.md) and [LiquidGlassUI-main/LICENSE](LiquidGlassUI-main/LICENSE) for complete details.
