param(
    [Parameter(Mandatory = $true)]
    [string]$Version,
    [string]$Platform = "x64",
    [string]$Repo = "bfyoy-zzl/PrismZip",
    [string]$Notes = ""
)

$ErrorActionPreference = "Stop"
$Root = Split-Path -Parent $MyInvocation.MyCommand.Path
$Tag = if ($Version.StartsWith("v")) { $Version } else { "v$Version" }
$CleanVer = $Version.TrimStart("v", "V")

# Ensure portable directory and Setup installer exist for this version
& (Join-Path $Root "PackPortable.ps1") -Version $CleanVer -Platform $Platform
& (Join-Path $Root "PackInstaller.ps1") -Version $CleanVer -Platform $Platform

$StageDir = Join-Path $Root "Output\Portable\PrismZip-$Platform"
$SetupExe = Join-Path $Root "Output\Portable\PrismZip-Setup-$CleanVer-$Platform.exe"
$PortableZip = Join-Path $Root "Output\Portable\PrismZip-$CleanVer-$Platform.zip"

$ReleaseDir = Join-Path $Root "Output\ReleaseAssets\$Tag"
if (Test-Path $ReleaseDir) { Remove-Item -Path $ReleaseDir -Recurse -Force }
New-Item -ItemType Directory -Path $ReleaseDir -Force | Out-Null

Copy-Item -Path $SetupExe -Destination $ReleaseDir -Force
Copy-Item -Path $PortableZip -Destination $ReleaseDir -Force

$BaseDownloadUrl = "https://github.com/$Repo/releases/download/$Tag"
$TempDir = Join-Path $env:TEMP ("PrismZipDeltaBuild_" + [Guid]::NewGuid().ToString("N"))
New-Item -ItemType Directory -Path $TempDir -Force | Out-Null

try {
    $FileEntries = New-Object System.Collections.Generic.List[object]
    $Files = Get-ChildItem -Path $StageDir -Recurse -File | Sort-Object FullName

    Write-Host "正在生成 $($Files.Count) 个文件的 SHA-256 与 LZX 增量压缩包..."
    foreach ($f in $Files) {
        $rel = $f.FullName.Substring($StageDir.Length).TrimStart('\')
        $hash = (Get-FileHash -LiteralPath $f.FullName -Algorithm SHA256).Hash.ToLowerInvariant()
        $safeAssetName = "delta-" + ($rel -replace '[\\/\s]+', '__') + ".cab"
        $cabOut = Join-Path $ReleaseDir $safeAssetName

        $ddfPath = Join-Path $TempDir "single.ddf"
        $ddf = @(
            ".OPTION EXPLICIT",
            ".Set CabinetNameTemplate=$safeAssetName",
            ".Set DiskDirectoryTemplate=$ReleaseDir",
            ".Set Cabinet=on",
            ".Set Compress=on",
            ".Set CompressionType=LZX",
            ".Set CompressionMemory=21",
            ".Set MaxDiskSize=0",
            ".Set InfFileName=NUL",
            ".Set RptFileName=NUL",
            "`"$($f.FullName)`" `"$($f.Name)`""
        )
        [System.IO.File]::WriteAllLines($ddfPath, $ddf, [System.Text.Encoding]::UTF8)
        & makecab.exe /V0 /F $ddfPath | Out-Null
        if ($LASTEXITCODE -ne 0 -or -not (Test-Path $cabOut)) {
            throw "makecab 压缩失败: $rel"
        }

        $cabSize = (Get-Item $cabOut).Length
        $FileEntries.Add([ordered]@{
            path          = $rel
            sha256        = $hash
            size          = [int64]$f.Length
            format        = "cab"
            download_size = [int64]$cabSize
            url           = "$BaseDownloadUrl/$safeAssetName"
        })
    }

    $SetupHash = (Get-FileHash -LiteralPath $SetupExe -Algorithm SHA256).Hash.ToLowerInvariant()
    $SetupSize = (Get-Item $SetupExe).Length

    $Manifest = [ordered]@{
        version          = $CleanVer
        tag              = $Tag
        notes            = $Notes
        installer_url    = "$BaseDownloadUrl/$(Split-Path -Leaf $SetupExe)"
        installer_sha256 = $SetupHash
        installer_size   = [int64]$SetupSize
        files            = $FileEntries
    }

    $ManifestPath = Join-Path $ReleaseDir "update-manifest.json"
    $Json = $Manifest | ConvertTo-Json -Depth 6
    [System.IO.File]::WriteAllText($ManifestPath, $Json, (New-Object System.Text.UTF8Encoding($false)))

    Write-Host "增量更新清单与发布产物已生成至: $ReleaseDir"
    Write-Host "  - update-manifest.json ($($FileEntries.Count) 个文件)"
    Write-Host "  - $(Split-Path -Leaf $SetupExe)"
    Write-Host "  - $(Split-Path -Leaf $PortableZip)"
    Write-Host "发布命令示例:"
    Write-Host "  gh release create $Tag `"$ReleaseDir\*`" --title `"PrismZip $Tag`" --notes `"$Notes`""
}
finally {
    if (Test-Path $TempDir) {
        Remove-Item -Path $TempDir -Recurse -Force -ErrorAction SilentlyContinue
    }
}
