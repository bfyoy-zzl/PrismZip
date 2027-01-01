param(
    [string]$Configuration = "Release",
    [string]$Platform = "x64",
    [string]$Version = "1.0.0"
)

$ErrorActionPreference = "Stop"
$Root = Split-Path -Parent $MyInvocation.MyCommand.Path
$BinDir = Join-Path $Root "Output\Binaries\$Configuration\$Platform"
$PortableRoot = Join-Path $Root "Output\Portable"
$StageDir = Join-Path $PortableRoot "PrismZip-$Platform"
$ZipPath = Join-Path $PortableRoot "PrismZip-$Version-$Platform.zip"

if (-not (Test-Path (Join-Path $BinDir "PrismZip.exe"))) {
    throw "未找到 $BinDir\PrismZip.exe，请先完成 Release $Platform 编译。"
}

if (Test-Path $StageDir) { Remove-Item $StageDir -Recurse -Force }
if (Test-Path $ZipPath) { Remove-Item $ZipPath -Force }
New-Item -ItemType Directory -Path $StageDir -Force | Out-Null
New-Item -ItemType Directory -Path (Join-Path $StageDir "Assets") -Force | Out-Null
New-Item -ItemType Directory -Path (Join-Path $StageDir "fonts") -Force | Out-Null

$RuntimeFiles = @(
    "PrismZip.exe",
    "NanaZip.Universal.Windows.exe",
    "NanaZip.Core.dll",
    "NanaZip.Codecs.dll",
    "NanaZip.ZS.Codecs.dll",
    "NanaZip.Modern.dll",
    "NanaZip.ShellExtension.dll",
    "K7Base.dll",
    "K7User.dll",
    "NanaZip.Core.Windows.sfx"
)

foreach ($File in $RuntimeFiles) {
    $Src = Join-Path $BinDir $File
    if (Test-Path $Src) {
        Copy-Item $Src -Destination $StageDir -Force
    } else {
        Write-Warning "缺少文件: $Src"
    }
}

$IconSrc = Join-Path $BinDir "Assets\PrismZip.ico"
if (-not (Test-Path $IconSrc)) { $IconSrc = Join-Path $Root "Assets\PrismZip.ico" }
if (Test-Path $IconSrc) {
    Copy-Item $IconSrc -Destination (Join-Path $StageDir "Assets\PrismZip.ico") -Force
}

$FileIconsSrc = Join-Path $Root "Assets\FileIcons"
if (Test-Path $FileIconsSrc) {
    $FileIconsDst = Join-Path $StageDir "Assets\FileIcons"
    New-Item -ItemType Directory -Path $FileIconsDst -Force | Out-Null
    Get-ChildItem -Path $FileIconsSrc -Filter "*.ico" | Copy-Item -Destination $FileIconsDst -Force
}

$RegAssocSrc = Join-Path $Root "RegisterFileAssociations.ps1"
if (Test-Path $RegAssocSrc) {
    Copy-Item $RegAssocSrc -Destination $StageDir -Force
}

$FontDir = Join-Path $Root "NanaZip.LiquidGlass\Fonts"
Get-ChildItem -Path $FontDir -Filter "*.ttf" | Copy-Item -Destination (Join-Path $StageDir "fonts") -Force

foreach ($Doc in @("ReadMe.md", "License.md")) {
    $DocSrc = Join-Path $Root $Doc
    if (Test-Path $DocSrc) { Copy-Item $DocSrc -Destination $StageDir -Force }
}

Add-Type -AssemblyName System.IO.Compression.FileSystem
[System.IO.Compression.ZipFile]::CreateFromDirectory($StageDir, $ZipPath, [System.IO.Compression.CompressionLevel]::Optimal, $false)

$TotalBytes = (Get-ChildItem $StageDir -Recurse -File | Measure-Object Length -Sum).Sum
$ZipBytes = (Get-Item $ZipPath).Length
Write-Host ("绿色版已打包完成: {0} ({1:N2} MB)" -f $StageDir, ($TotalBytes / 1MB))
Write-Host ("压缩分发包已生成: {0} ({1:N2} MB)" -f $ZipPath, ($ZipBytes / 1MB))
