param(
    [string]$Configuration = "Release",
    [string]$Platform = "x64",
    [string]$Version = "1.0.0",
    [switch]$SkipBuild
)

$ErrorActionPreference = "Stop"
$Root = Split-Path -Parent $MyInvocation.MyCommand.Path
$StageDir = Join-Path $Root "Output\Portable\PrismZip-$Platform"
$BinDir = Join-Path $Root "Output\Binaries\$Configuration\$Platform"
$SetupStubExe = Join-Path $BinDir "PrismZip.Setup.exe"
$PortableRoot = Join-Path $Root "Output\Portable"
$FinalInstallerExe = Join-Path $PortableRoot "PrismZip-Setup-$Version-$Platform.exe"

if (-not (Test-Path (Join-Path $StageDir "PrismZip.exe"))) {
    Write-Host "未找到绿色版暂存目录，正在先执行 PackPortable.ps1..."
    & (Join-Path $Root "PackPortable.ps1") -Configuration $Configuration -Platform $Platform -Version $Version
}

if (-not $SkipBuild) {
    Write-Host "1. 编译液态玻璃安装程序主体 (PrismZip.Setup | $Configuration $Platform)..."
    $VcVars = "C:\Program Files\Microsoft Visual Studio\2022\Community\VC\Auxiliary\Build\vcvars64.bat"
    if (-not (Test-Path $VcVars)) {
        throw "未找到 Visual Studio 2022 vcvars64.bat: $VcVars"
    }
    $SetupProj = Join-Path $Root "PrismZip.Setup\PrismZip.Setup.vcxproj"
    $Cmd = "`"$VcVars`" >nul && msbuild `"$SetupProj`" -restore -t:Build -p:Configuration=$Configuration -p:Platform=$Platform -m -v:minimal"
    cmd.exe /c $Cmd
    if ($LASTEXITCODE -ne 0) {
        throw "PrismZip.Setup 编译失败，退出码: $LASTEXITCODE"
    }
}

if (-not (Test-Path $SetupStubExe)) {
    throw "未找到编译后的 PrismZip.Setup.exe: $SetupStubExe"
}

Write-Host "2. 使用 LZX:21 压缩打包安装载荷 (PrismZip.cab)..."
$TempDir = Join-Path $env:TEMP ("PrismZipSetupBuild_" + [Guid]::NewGuid().ToString("N"))
New-Item -ItemType Directory -Path $TempDir -Force | Out-Null

try {
    $DdfPath = Join-Path $TempDir "payload.ddf"
    $CabPath = Join-Path $TempDir "PrismZip.cab"

    $Lines = New-Object System.Collections.Generic.List[string]
    $Lines.Add(".OPTION EXPLICIT")
    $Lines.Add(".Set CabinetNameTemplate=PrismZip.cab")
    $Lines.Add(".Set DiskDirectoryTemplate=$TempDir")
    $Lines.Add(".Set Cabinet=on")
    $Lines.Add(".Set Compress=on")
    $Lines.Add(".Set CompressionType=LZX")
    $Lines.Add(".Set CompressionMemory=21")
    $Lines.Add(".Set MaxDiskSize=0")
    $Lines.Add(".Set UniqueFiles=OFF")
    $Lines.Add(".Set InfFileName=NUL")
    $Lines.Add(".Set RptFileName=NUL")

    # Group files by relative directory so DestinationDir preserves subfolder hierarchy
    $Files = Get-ChildItem -Path $StageDir -Recurse -File | Sort-Object FullName
    $Groups = $Files | Group-Object {
        $rel = $_.DirectoryName.Substring($StageDir.Length).TrimStart('\')
        $rel
    }
    foreach ($grp in $Groups) {
        if ([string]::IsNullOrEmpty($grp.Name)) {
            $Lines.Add(".Set DestinationDir=")
        } else {
            $Lines.Add(".Set DestinationDir=$($grp.Name)")
        }
        foreach ($f in $grp.Group) {
            $Lines.Add("`"$($f.FullName)`" `"$($f.Name)`"")
        }
    }

    [System.IO.File]::WriteAllLines($DdfPath, $Lines, [System.Text.Encoding]::UTF8)

    & makecab.exe /V1 /F $DdfPath | Out-Host
    if ($LASTEXITCODE -ne 0 -or -not (Test-Path $CabPath)) {
        throw "makecab 打包失败 (退出码: $LASTEXITCODE)"
    }

    Write-Host "3. 将压缩载荷嵌入标准单文件安装包 ($FinalInstallerExe)..."
    New-Item -ItemType Directory -Path $PortableRoot -Force | Out-Null
    Copy-Item -Path $SetupStubExe -Destination $FinalInstallerExe -Force

    Add-Type @"
using System;
using System.IO;
using System.Runtime.InteropServices;

public static class PeResourceInjector
{
    [DllImport("kernel32.dll", SetLastError = true, CharSet = CharSet.Unicode)]
    private static extern IntPtr BeginUpdateResource(string pFileName, bool bDeleteExistingResources);

    [DllImport("kernel32.dll", SetLastError = true, CharSet = CharSet.Unicode)]
    private static extern bool UpdateResource(IntPtr hUpdate, IntPtr lpType, IntPtr lpName, ushort wLanguage, byte[] lpData, uint cbData);

    [DllImport("kernel32.dll", SetLastError = true)]
    private static extern bool EndUpdateResource(IntPtr hUpdate, bool fDiscard);

    public static void EmbedRcData(string exePath, int resourceId, string payloadPath)
    {
        byte[] data = File.ReadAllBytes(payloadPath);
        IntPtr hUpdate = BeginUpdateResource(exePath, false);
        if (hUpdate == IntPtr.Zero)
            throw new InvalidOperationException("BeginUpdateResource failed: " + Marshal.GetLastWin32Error());
        bool ok = UpdateResource(hUpdate, (IntPtr)10 /* RT_RCDATA */, (IntPtr)resourceId, 0, data, (uint)data.Length);
        if (!ok)
        {
            EndUpdateResource(hUpdate, true);
            throw new InvalidOperationException("UpdateResource failed: " + Marshal.GetLastWin32Error());
        }
        if (!EndUpdateResource(hUpdate, false))
            throw new InvalidOperationException("EndUpdateResource failed: " + Marshal.GetLastWin32Error());
    }
}
"@

    [PeResourceInjector]::EmbedRcData($FinalInstallerExe, 200, $CabPath)

    $CabSize = (Get-Item $CabPath).Length
    $ExeSize = (Get-Item $FinalInstallerExe).Length
    Write-Host ("CAB 压缩载荷大小: {0:N2} MB" -f ($CabSize / 1MB))
    Write-Host ("PrismZip 标准安装包已生成: {0} ({1:N2} MB)" -f $FinalInstallerExe, ($ExeSize / 1MB))
}
finally {
    if (Test-Path $TempDir) {
        Remove-Item -Path $TempDir -Recurse -Force -ErrorAction SilentlyContinue
    }
}
