$ErrorActionPreference = "Stop"
$Root = Split-Path -Parent $MyInvocation.MyCommand.Path

if (-not (Test-Path (Join-Path $Root "Assets\PrismZip.ico"))) {
    Write-Warning "缺少 Assets\PrismZip.ico，如需重新生成图标请传参运行 BuildIcons.ps1。"
}

Write-Host "`n=== 1. 清理不需要的上游维护工具、旧经典界面与 MSIX 打包项目 ==="
$ToRemove = @(
    "NanaZip.MaintainerTools.slnx",
    "NanaZip.Build.Tasks",
    "NanaZip.MigrateLegacyStringResources",
    "NanaZip.ProjectAssetsGenerator",
    "NanaZip.ExtensionPackage",
    "NanaZip.UI.Classic",
    "NanaZipPackage",
    "NanaZip.slnx",
    ".github",
    "Security.md",
    "Assets\PackageAssets",
    "Assets\PreviewPackageAssets",
    "Assets\NanaZip.ico",
    "Assets\NanaZip.png",
    "Assets\NanaZipPreview.ico",
    "Assets\NanaZipPreview.png",
    "Assets\NanaZipPreviewSfx.ico",
    "Assets\NanaZipPreviewSfx.png",
    "Assets\NanaZipSfx.ico",
    "Assets\NanaZipSfx.png"
)

foreach ($Item in $ToRemove) {
    $FullPath = Join-Path $Root $Item
    if (Test-Path $FullPath) {
        Remove-Item -Path $FullPath -Recurse -Force
        Write-Host "  已删除: $Item"
    }
}

Write-Host "`n=== 2. 清理旧文件名产物 (NanaZip.Modern.FileManager.*) ==="
$BinDir = Join-Path $Root "Output\Binaries\Release\x64"
if (Test-Path $BinDir) {
    Get-ChildItem -Path $BinDir -Filter "NanaZip.Modern.FileManager.*" -ErrorAction SilentlyContinue | Remove-Item -Force
}

Write-Host "`n=== 3. 编译 PrismZip (Release | x64) ==="
$VcVars = "C:\Program Files\Microsoft Visual Studio\2022\Community\VC\Auxiliary\Build\vcvars64.bat"
if (-not (Test-Path $VcVars)) {
    throw "未找到 VS 2022 vcvars64.bat: $VcVars"
}
$Proj = Join-Path $Root "NanaZip.UI.Modern\NanaZip.Modern.FileManager.vcxproj"
$Cmd = "`"$VcVars`" >nul && msbuild `"$Proj`" -t:Build -p:Configuration=Release -p:Platform=x64 -m -v:minimal"
cmd.exe /c $Cmd
if ($LASTEXITCODE -ne 0) {
    throw "编译失败，退出码: $LASTEXITCODE"
}

Write-Host "`n=== 4. 打包纯净绿色版与液态玻璃标准安装包 ==="
& (Join-Path $Root "PackPortable.ps1")
$PackInstaller = Join-Path $Root "PackInstaller.ps1"
if (Test-Path $PackInstaller) {
    & $PackInstaller
}

Write-Host "`n全部完成！绿色版: $Root\Output\Portable\PrismZip-x64\PrismZip.exe | 安装包: $Root\Output\Portable\PrismZip-Setup-1.0-x64.exe"
