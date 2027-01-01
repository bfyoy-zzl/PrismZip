param(
    [switch]$Uninstall
)

$ErrorActionPreference = "Stop"
$Root = Split-Path -Parent $MyInvocation.MyCommand.Path
$ExePath = Join-Path $Root "PrismZip.exe"
$IconDir = Join-Path $Root "Assets\FileIcons"

if (-not $Uninstall -and -not (Test-Path $ExePath)) {
    throw "未在当前目录找到 PrismZip.exe ($ExePath)。请将此脚本放在 PrismZip 绿色版目录下运行。"
}

# Extension -> icon basename inside Assets\FileIcons\
$ExtMap = [ordered]@{
    ".zip" = "zip"
    ".7z"  = "7z"
    ".rar" = "rar"
    ".tar" = "tar"
    ".gz"  = "gz"
    ".tgz" = "tar"
    ".xz"  = "xz"
    ".txz" = "tar"
    ".zst" = "zst"
    ".bz2" = "bz2"
    ".iso" = "iso"
    ".cab" = "cab"
    ".wim" = "wim"
    ".dmg" = "dmg"
    ".lz4" = "lz4"
    ".001" = "001"
}

$ClassesRoot = "HKCU:\Software\Classes"

if ($Uninstall) {
    Write-Host "正在移除当前用户的 PrismZip 文件关联..."
    foreach ($ext in $ExtMap.Keys) {
        $progId = "PrismZip" + $ext
        $progKey = Join-Path $ClassesRoot $progId
        if (Test-Path $progKey) { Remove-Item $progKey -Recurse -Force }
        $extKey = Join-Path $ClassesRoot $ext
        if (Test-Path $extKey) {
            $cur = (Get-ItemProperty $extKey -ErrorAction SilentlyContinue).'(default)'
            if ($cur -eq $progId) {
                Remove-ItemProperty -Path $extKey -Name "(default)" -ErrorAction SilentlyContinue
            }
            $openWithKey = Join-Path $extKey "OpenWithProgids"
            if (Test-Path $openWithKey) {
                Remove-ItemProperty -Path $openWithKey -Name $progId -ErrorAction SilentlyContinue
            }
        }
    }
    $capKey = "HKCU:\Software\PrismZip\Capabilities"
    if (Test-Path $capKey) { Remove-Item $capKey -Recurse -Force }
    if (Test-Path "HKCU:\Software\RegisteredApplications") {
        Remove-ItemProperty -Path "HKCU:\Software\RegisteredApplications" -Name "PrismZip" -ErrorAction SilentlyContinue
    }
    if (Test-Path "HKCU:\Software\Classes\Applications\PrismZip.exe") {
        Remove-Item "HKCU:\Software\Classes\Applications\PrismZip.exe" -Recurse -Force
    }
    foreach ($ctxPath in @(
        "HKCU:\Software\Classes\*\shell\PrismZip",
        "HKCU:\Software\Classes\Directory\shell\PrismZip",
        "HKCU:\Software\Classes\CLSID\{D8C5A2E1-7B4F-4E93-9A12-5C3F8B6D2E41}"
    )) {
        if (Test-Path -LiteralPath $ctxPath) { Remove-Item -LiteralPath $ctxPath -Recurse -Force }
    }
    Write-Host "已卸载 PrismZip 文件关联与右键菜单。"
} else {
    Write-Host "正在为当前用户注册 PrismZip 文件关联、专属液态玻璃图标与右键菜单..."
    $clsid = "{D8C5A2E1-7B4F-4E93-9A12-5C3F8B6D2E41}"
    $shellDll = Join-Path $Root "NanaZip.ShellExtension.dll"
    if (Test-Path $shellDll) {
        $clsidKey = "HKCU:\Software\Classes\CLSID\$clsid"
        New-Item -Path "$clsidKey\InprocServer32" -Force | Out-Null
        Set-ItemProperty -Path $clsidKey -Name "(default)" -Value "PrismZip Shell Extension"
        Set-ItemProperty -Path "$clsidKey\InprocServer32" -Name "(default)" -Value $shellDll
        Set-ItemProperty -Path "$clsidKey\InprocServer32" -Name "ThreadingModel" -Value "Apartment"
        $icoPath = Join-Path $Root "Assets\PrismZip.ico"
        $iconVal = if (Test-Path $icoPath) { $icoPath } else { "$ExePath,0" }
        foreach ($verbPath in @("HKCU:\Software\Classes\*\shell\PrismZip", "HKCU:\Software\Classes\Directory\shell\PrismZip")) {
            New-Item -LiteralPath $verbPath -Force | Out-Null
            Set-ItemProperty -LiteralPath $verbPath -Name "MUIVerb" -Value "PrismZip"
            Set-ItemProperty -LiteralPath $verbPath -Name "Icon" -Value $iconVal
            Set-ItemProperty -LiteralPath $verbPath -Name "ExplorerCommandHandler" -Value $clsid
        }
        New-Item -Path "HKCU:\Software\PrismZip\Options" -Force | Out-Null
        Set-ItemProperty -Path "HKCU:\Software\PrismZip\Options" -Name "ContextMenuEnabled" -Value 1 -Type DWord
    }

    $appKey = "HKCU:\Software\Classes\Applications\PrismZip.exe"
    New-Item -Path "$appKey\DefaultIcon" -Force | Out-Null
    New-Item -Path "$appKey\shell\open\command" -Force | Out-Null
    New-Item -Path "$appKey\SupportedTypes" -Force | Out-Null
    Set-ItemProperty -Path $appKey -Name "FriendlyAppName" -Value "PrismZip"
    $appIcon = Join-Path $Root "Assets\PrismZip.ico"
    Set-ItemProperty -Path "$appKey\DefaultIcon" -Name "(default)" -Value $(if (Test-Path $appIcon) { $appIcon } else { "$ExePath,0" })
    Set-ItemProperty -Path "$appKey\shell\open\command" -Name "(default)" -Value "`"$ExePath`" `"%1`""

    $capKey = "HKCU:\Software\PrismZip\Capabilities"
    $capAssocKey = Join-Path $capKey "FileAssociations"
    New-Item -Path $capAssocKey -Force | Out-Null
    Set-ItemProperty -Path $capKey -Name "ApplicationName" -Value "PrismZip"
    Set-ItemProperty -Path $capKey -Name "ApplicationDescription" -Value "PrismZip LiquidGlass Archive Manager"
    New-Item -Path "HKCU:\Software\RegisteredApplications" -Force | Out-Null
    Set-ItemProperty -Path "HKCU:\Software\RegisteredApplications" -Name "PrismZip" -Value "Software\PrismZip\Capabilities"

    foreach ($kv in $ExtMap.GetEnumerator()) {
        $ext = $kv.Key
        $iconName = $kv.Value
        $progId = "PrismZip" + $ext
        $iconPath = Join-Path $IconDir "$iconName.ico"
        if (-not (Test-Path $iconPath)) { $iconPath = Join-Path $IconDir "archive.ico" }
        if (-not (Test-Path $iconPath)) { $iconPath = "$ExePath,0" }

        $progKey = Join-Path $ClassesRoot $progId
        New-Item -Path $progKey -Force | Out-Null
        Set-ItemProperty -Path $progKey -Name "(default)" -Value ("PrismZip " + $ext.TrimStart('.').ToUpper() + " Archive")

        $defIconKey = Join-Path $progKey "DefaultIcon"
        New-Item -Path $defIconKey -Force | Out-Null
        Set-ItemProperty -Path $defIconKey -Name "(default)" -Value $iconPath

        $cmdKey = Join-Path $progKey "shell\open\command"
        New-Item -Path $cmdKey -Force | Out-Null
        Set-ItemProperty -Path $cmdKey -Name "(default)" -Value "`"$ExePath`" `"%1`""

        $extKey = Join-Path $ClassesRoot $ext
        New-Item -Path $extKey -Force | Out-Null
        Set-ItemProperty -Path $extKey -Name "(default)" -Value $progId

        $openWithKey = Join-Path $extKey "OpenWithProgids"
        New-Item -Path $openWithKey -Force | Out-Null
        New-ItemProperty -Path $openWithKey -Name $progId -Value ([byte[]]@()) -PropertyType Binary -Force | Out-Null

        Set-ItemProperty -Path $capAssocKey -Name $ext -Value $progId
    }
    Write-Host "已成功注册 $($ExtMap.Count) 种常见压缩格式图标与双击关联！"
}

# Notify Windows Explorer to refresh file icons immediately
Add-Type @"
using System;
using System.Runtime.InteropServices;
public static class ShellNotify {
    [DllImport("shell32.dll")]
    public static extern void SHChangeNotify(uint wEventId, uint uFlags, IntPtr dwItem1, IntPtr dwItem2);
}
"@
[ShellNotify]::SHChangeNotify(0x08000000, 0x0000, [IntPtr]::Zero, [IntPtr]::Zero)
Write-Host "已通知 Windows 资源管理器刷新图标缓存。"
