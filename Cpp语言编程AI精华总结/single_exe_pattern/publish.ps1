#Requires -Version 5.1
<#
.SYNOPSIS
    编译完成后把构建产物复制为最终发布文件名。

.EXAMPLE
    powershell -NoProfile -ExecutionPolicy Bypass -File publish.ps1 `
        -SourceExe build\App.exe -OutputExe dist\MyTool.exe -RemoveSource
#>
param(
    [Parameter(Mandatory = $true)][string]$SourceExe,
    [Parameter(Mandatory = $true)][string]$OutputExe,
    [switch]$RemoveSource
)

Set-StrictMode -Version Latest
$ErrorActionPreference = 'Stop'

$src = [System.IO.Path]::GetFullPath($SourceExe)
$dst = [System.IO.Path]::GetFullPath($OutputExe)

if (-not (Test-Path -LiteralPath $src -PathType Leaf)) {
    throw "未找到构建产物: $src"
}
$dstParent = Split-Path -Path $dst -Parent
if ($dstParent -and -not (Test-Path -LiteralPath $dstParent)) {
    New-Item -ItemType Directory -Path $dstParent -Force | Out-Null
}

if (-not [string]::Equals($src, $dst, [System.StringComparison]::OrdinalIgnoreCase)) {
    Copy-Item -LiteralPath $src -Destination $dst -Force
    if ($RemoveSource) {
        Remove-Item -LiteralPath $src -Force -ErrorAction SilentlyContinue
    }
}
Write-Host "已发布: $dst"
