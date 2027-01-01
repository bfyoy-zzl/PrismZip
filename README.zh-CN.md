<div align="center">

<img src="Assets/PrismZip.png" width="96" height="96" alt="PrismZip 图标" />

# PrismZip

**基于 NanaZip 7.0 与 7-Zip 构建的现代 Windows 液态玻璃压缩管理器，采用纯原生 Direct2D / DirectComposition 物理折射玻璃界面。**

<p>
  <a href="https://github.com/bfyoy-zzl/PrismZip/releases/latest">
    <img src="https://img.shields.io/github/v/release/bfyoy-zzl/PrismZip?style=flat-square&color=1B85F5&label=%E6%9C%80%E6%96%B0%E7%89%88%E6%9C%AC" alt="最新版本" />
  </a>
  <img src="https://img.shields.io/badge/%E7%B3%BB%E7%BB%9F-Windows%2010%2F11%20x64-0078D4?style=flat-square" alt="支持平台" />
  <img src="https://img.shields.io/badge/%E7%95%8C%E9%9D%A2%E5%BC%95%E6%93%8E-Direct2D%20%2F%20LiquidGlassUI-6C63FF?style=flat-square" alt="界面引擎" />
  <a href="License.md">
    <img src="https://img.shields.io/badge/%E5%BC%80%E6%BA%90%E5%8D%8F%E8%AE%AE-AGPL--3.0-2EA043?style=flat-square" alt="开源协议" />
  </a>
</p>

<p>
  <a href="ReadMe.md">English</a> &nbsp;|&nbsp; <strong>简体中文</strong>
</p>

<p>
  <a href="https://github.com/bfyoy-zzl/PrismZip/releases/latest">下载最新版本</a>
  &nbsp;&middot;&nbsp;
  <a href="#界面预览">界面预览</a>
  &nbsp;&middot;&nbsp;
  <a href="#核心特性">核心特性</a>
  &nbsp;&middot;&nbsp;
  <a href="#从源码构建">从源码构建</a>
</p>

</div>

> [!NOTE]
> PrismZip 是一个独立的开源社区分支，与 Kenji Mouri 或 M2-Team 无隶属或背书关系。所有上游致谢与原始许可声明均完整保留在 [License.md](License.md) 中。

---

## 界面预览

### 液态玻璃主界面 — 浅色 / 深色自适应

<table>
  <tr>
    <td align="center" width="50%">
      <img src="Assets/Screenshots/MainLight.png" alt="PrismZip 浅色模式" />
      <br /><sub><b>浅色模式</b> · 极光动态玻璃背景</sub>
    </td>
    <td align="center" width="50%">
      <img src="Assets/Screenshots/MainDark.png" alt="PrismZip 深色模式" />
      <br /><sub><b>深色模式</b> · 自适应光学折射质感</sub>
    </td>
  </tr>
</table>

### 精致简约液态玻璃安装包 & 全套 3D 胶囊文件图标

<table>
  <tr>
    <td align="center" width="38%">
      <img src="Assets/Screenshots/SetupLight.png" alt="PrismZip 液态玻璃安装程序" />
      <br /><sub><b>原生液态玻璃安装程序</b> · 桌面图标 / 右键菜单 / 默认关联</sub>
    </td>
    <td align="center" width="62%">
      <img src="Assets/IconPreview.png" alt="PrismZip 3D 液态玻璃文件图标" />
      <br /><sub><b>16 套 3D 玻璃胶囊文件图标</b> · 16–256 px 浅深色均清晰锐利</sub>
    </td>
  </tr>
</table>

---

## 核心特性

### 纯原生液态玻璃界面
- **Direct2D / DirectComposition 原生渲染**：全面替代 UWP XAML Islands（`Mile.Xaml`），覆盖主文件管理器以及解压、压缩、密码、覆盖确认、进度、复制/移动、属性、关于等全部弹窗。
- **丰富的外观定制**：20px 硬件抗锯齿圆角、自动跟随系统 / 浅色 / 深色切换，支持 **动态极光（MeshGradient）**、**风中树苗（Saplings）**、**自定义图片** 与 **柔和纯色** 四种背景。
- **低功耗动态控制**：支持 **30 / 60 FPS** 帧率限制，窗口失焦或最小化时自动暂停背景动画；支持 **图标 + 文字** 与 **仅图标** 工具栏样式切换。

### 完整高效的压缩包与文件管理
- **NanaZip 7.0 + 7-Zip 26.06 内核**：完整支持 `.7z`、`.zip`、`.rar`、`.tar`、`.gz`、`.xz`、`.zst`、`.bz2`、`.lz4`、`.iso`、`.cab`、`.wim`、`.dmg` 及 7-Zip ZS 编解码器。
- **双栏视图与全链路拖放**：支持 `F9` 一键切换等比缩放双栏模式、压缩包内延迟解压拖出、外部文件拖入添加/打开，以及与 Windows 资源管理器互通的 `Ctrl+C` / `Ctrl+X` / `Ctrl+V` 剪贴板操作。
- **实用增强功能**：Windows Hello **密码保险库**（基于内容指纹自动匹配）、压缩包文件名编码实时切换（`UTF-8` / `GBK` / `Shift-JIS` / `Big5` 等）、单流 `.tar.gz` / `.tar.xz` / `.tar.zst` 自动穿透内层 TAR、IEC 人性化文件大小显示。

### 可自定义资源管理器右键菜单 & 专属玻璃图标
- **13 项右键菜单自由勾选**：在 **设置 → 资源管理器右键菜单 → 菜单项** 中可随时开关右键扩展并单独勾选 13 个菜单项（打开压缩包、测试压缩包、提取文件…、提取到当前位置、提取到当前位置(智能)、提取到 `<文件夹>`、添加到压缩包…、添加到 `.7z` / `.zip`、压缩并邮寄、级联 `HASH` 校验子菜单），提供“全选 / 常用精简”一键预设，修改立即生效。
- **16 种格式专属 3D 胶囊图标**：涵盖 `.zip`、`.7z`、`.rar`、`.tar`、`.gz`、`.xz`、`.zst`、`.bz2`、`.iso`、`.cab`、`.wim`、`.dmg`、`.lz4`、`.001` 等格式，并在设置页内置直达 Windows“默认应用”设置的快捷按钮。

### 原生液态玻璃安装包 & 在线增量更新
- **精致简约标准 `.exe` 安装包**：单文件自解压安装程序（`PrismZip-Setup-*-x64.exe`），默认当前用户目录安装免 UAC 弹窗，支持自定义路径、创建桌面图标、启用右键菜单、注册文件关联、被占用 DLL 原地安全覆盖升级，并自动生成独立精简 `Uninstall.exe` 写入系统“应用和功能”。
- **文件级在线增量更新**：设置与“关于”弹窗均内置在线更新功能，支持 **自动检查更新** 开关与 **立即检查更新** 按钮（发现新版本后自动切换为 **立即更新** 按钮）。通过对比 GitHub Release 中的 `update-manifest.json` 与本地文件 SHA-256，仅下载变更文件的 LZX 差分包（如仅主程序变更时只需下载约 **1 MB**，节省约 **85%** 流量），全程 SHA-256 完整性校验并支持失败自动回滚。

### 性能与内存优化
- 64 槽位虚拟化 `TextRun` 文本对象复用，流畅浏览大目录与大型压缩包。
- 次栏与设置/密码库抽屉懒加载、0.5x 降采样毛玻璃模糊、零模糊纯色模式，最小化自动调用 `IDXGIDevice3::Trim()` 释放显存。

---

## 下载与安装

前往 **[GitHub Releases](https://github.com/bfyoy-zzl/PrismZip/releases/latest)** 下载最新版本：

| 分发版本 | 文件名 | 说明 |
| :--- | :--- | :--- |
| **标准安装包（推荐）** | `PrismZip-Setup-1.0.0-x64.exe` | 液态玻璃安装向导（免管理员弹窗），一键配置桌面图标、资源管理器右键菜单、文件图标与标准卸载项。 |
| **绿色便携版** | `PrismZip-1.0.0-x64.zip` | 解压即用，直接运行 `PrismZip.exe`；附带 `RegisterFileAssociations.ps1` 可按需注册图标与右键菜单。 |

> [!TIP]
> - **Windows 11 默认格式关联**：由于 Windows 11 的 `UserChoice` 保护机制，已被其他压缩软件占用的格式（如 `.zip` / `.7z`）无法由安装程序静默篡改；安装完成后会自动跳转至系统“默认应用 → PrismZip”页面，点选确认即可生效。
> - **Windows 11 右键菜单**：未打包为商店 MSIX 的标准 Win32 程序右键菜单位于右键后的 **“显示更多选项”（或快捷键 `Shift + F10`）** 中。

---

## 配置与数据隔离

PrismZip 将个人配置保存在 `HKEY_CURRENT_USER\Software\PrismZip`，密码保险库数据保存在 `%LOCALAPPDATA%\PrismZip\Vault`，与原版 NanaZip / 7-Zip 完全隔离、互不干扰。

---

## 从源码构建

### 环境要求
- Visual Studio 2022（使用 C++ 的桌面开发工作负载，MSVC v143）
- Windows 10/11 SDK（`10.0.22621.0` 或更高版本，含用于编译 HLSL 着色器的 `fxc.exe`）

### 编译命令（Release x64）
使用 Visual Studio 2022 打开 `PrismZip.slnx`，或在命令行中执行：

```cmd
RestoreNuGetPackages.cmd
msbuild NanaZip.UI.Modern\NanaZip.Modern.FileManager.vcxproj -t:Build -p:Configuration=Release -p:Platform=x64 -m
```

### 打包与增量发布脚本

```powershell
# 1. 打包纯净绿色便携版目录与 zip
powershell -ExecutionPolicy Bypass -File .\PackPortable.ps1

# 2. 编译并打包液态玻璃标准 .exe 安装包
powershell -ExecutionPolicy Bypass -File .\PackInstaller.ps1

# 3. 一键生成 GitHub Release 完整产物（安装包 + 便携包 + update-manifest.json + 增量差分包）
powershell -ExecutionPolicy Bypass -File .\BuildReleaseAssets.ps1 -Version 1.0.0 -Notes "更新说明"
```

---

## 致谢与开源协议

- **[NanaZip](https://github.com/M2Team/NanaZip)** by M2-Team (MIT License)
- **[7-Zip](https://www.7-zip.org/)** by Igor Pavlov (GNU LGPL v2.1+ / BSD 3-Clause / unRAR restriction)
- **[NanaZip Rev](https://github.com/kaixinol/NanaZipRev)** 社区体验增强 (MIT License)
- **[LiquidGlassUI](LiquidGlassUI-main/LICENSE)** 物理折射玻璃界面引擎 (GNU AGPL v3.0)

由于 PrismZip 链接了 **LiquidGlassUI（GNU AGPL v3.0）**，因此 PrismZip 整体分发遵循 **GNU Affero General Public License v3.0（AGPL-3.0）** 协议，同时完整保留所有上游组件的原始协议与版权声明。详情请参阅 [License.md](License.md) 与 [LiquidGlassUI-main/LICENSE](LiquidGlassUI-main/LICENSE)。
