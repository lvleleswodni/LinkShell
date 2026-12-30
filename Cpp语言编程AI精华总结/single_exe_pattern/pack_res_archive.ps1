#Requires -Version 5.1
<#
.SYNOPSIS
    把若干子目录打包为可内嵌进 EXE RCDATA 资源的简单归档文件（RESPACK1 格式）。

.DESCRIPTION
    归档格式：
      8 字节魔数 "RESPACK1"
      uint32  条目数量
      重复条目：
        uint16  路径字节数
        UTF-8   相对路径（统一以 / 分隔，含 IncludeDir 前缀）
        uint32  数据字节数
        原始数据

    打包结果可用 app_resources.rc 中的 RCDATA 资源编入 EXE，运行时由程序释放到
    按进程 ID 隔离的临时目录并在退出时清理，实现单文件绿色软件。

.PARAMETER RootDir
    归档根目录（各 IncludeDir 相对于它定位）。

.PARAMETER IncludeDir
    需要打包的相对子目录，可传多个，例如 "assets","templates"。

.PARAMETER OutFile
    输出归档文件路径（相对路径以当前工作目录为基准）。

.EXAMPLE
    powershell -NoProfile -ExecutionPolicy Bypass -File pack_res_archive.ps1 `
        -RootDir . -IncludeDir assets,templates -OutFile build\payload.pack
#>
param(
    [Parameter(Mandatory = $true)][string]$RootDir,
    [Parameter(Mandatory = $true)][string[]]$IncludeDir,
    [Parameter(Mandatory = $true)][string]$OutFile
)

Set-StrictMode -Version Latest
$ErrorActionPreference = 'Stop'

if (-not (Test-Path -LiteralPath $RootDir -PathType Container)) {
    throw "根目录不存在: $RootDir"
}
$rootFull = (Resolve-Path -LiteralPath $RootDir).Path.TrimEnd('\', '/')
$outFull = [System.IO.Path]::GetFullPath($OutFile)
$outParent = Split-Path -Path $outFull -Parent
if ($outParent -and -not (Test-Path -LiteralPath $outParent)) {
    New-Item -ItemType Directory -Path $outParent -Force | Out-Null
}

$entries = New-Object 'System.Collections.Generic.List[object]'
foreach ($item in $IncludeDir) {
    # 兼容 -IncludeDir "assets,tools" 与 -IncludeDir "assets","tools" 两种传参形式
    foreach ($dir in ($item -split ',')) {
        $relDir = ($dir.Trim() -replace '\\', '/').Trim('/')
        if ([string]::IsNullOrWhiteSpace($relDir)) {
            throw 'IncludeDir 中存在空目录名'
        }
        if ([System.IO.Path]::IsPathRooted($relDir)) {
            throw "IncludeDir 必须是相对 RootDir 的子目录: $relDir"
        }
        $dirFull = Join-Path $rootFull ($relDir -replace '/', '\')
        if (-not (Test-Path -LiteralPath $dirFull -PathType Container)) {
            throw "缺少需要打包的子目录: $dirFull"
        }
        $files = @(Get-ChildItem -LiteralPath $dirFull -Recurse -File -Force)
        foreach ($f in $files) {
            if ([string]::Equals($f.FullName, $outFull, [System.StringComparison]::OrdinalIgnoreCase)) {
                continue
            }
            $rel = $relDir + '/' + ($f.FullName.Substring($dirFull.Length + 1) -replace '\\', '/')
            $entries.Add([pscustomobject]@{ Rel = $rel; Full = $f.FullName })
        }
    }
}

$sorted = @($entries | Sort-Object -Property Rel -Unique)
if ($sorted.Count -eq 0) {
    throw '没有找到可打包的文件，请检查 RootDir 与 IncludeDir 参数'
}

$utf8NoBom = New-Object System.Text.UTF8Encoding($false)
$magic = [System.Text.Encoding]::ASCII.GetBytes('RESPACK1')

$fs = [System.IO.File]::Open($outFull, [System.IO.FileMode]::Create, [System.IO.FileAccess]::Write)
try {
    $bw = New-Object System.IO.BinaryWriter($fs)
    try {
        $bw.Write($magic)
        $bw.Write([uint32]$sorted.Count)
        foreach ($e in $sorted) {
            $data = [System.IO.File]::ReadAllBytes($e.Full)
            $pathBytes = $utf8NoBom.GetBytes($e.Rel)
            if ($pathBytes.Length -gt 65535) {
                throw "相对路径过长: $($e.Rel)"
            }
            $bw.Write([uint16]$pathBytes.Length)
            $bw.Write($pathBytes)
            $bw.Write([uint32]$data.Length)
            $bw.Write($data)
        }
    } finally {
        $bw.Dispose()
    }
} finally {
    if ($fs) { $fs.Dispose() }
}

$outInfo = Get-Item -LiteralPath $outFull
Write-Host ("归档生成完成: {0} 个文件, {1:N2} MB -> {2}" -f $sorted.Count, ($outInfo.Length / 1MB), $outFull)
