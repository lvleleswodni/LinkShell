# Pack a PECMD script (.wcs/.wci/.wce) into a standalone EXE by embedding it
# as the built-in resource SCRIPT/101/2052 inside a copy of PECMD.EXE.
# PECMD convention: an EXE with a SCRIPT/101 resource auto-executes the script
# on startup and exits when done. Language ID 2052 = zh-CN, always use it.
#
# Usage:
#   powershell -NoProfile -ExecutionPolicy Bypass -File pack-pecmd-exe.ps1 `
#       -PecmdExe <PECMD.EXE> -Script <tool.wcs> [-Output <tool.exe>] [-Icon <icon.ico>]
#
# -Icon (optional): replace the EXE file icon shown in Explorer. The whole
# .ico is parsed and its frames are written as RT_ICON resources plus a new
# RT_GROUP_ICON; every old icon frame/group is purged first so Explorer never
# falls back to the stale PECMD icon. See SKILL.md for the resource layout.

#requires -Version 5
[CmdletBinding()]
param(
    [Parameter(Mandatory = $true)][string]$PecmdExe,
    [Parameter(Mandatory = $true)][string]$Script,
    [string]$Output = '',
    [string]$Icon = ''
)

$ErrorActionPreference = 'Stop'

# Resolve inputs; never overwrite the original PECMD.EXE itself.
$PecmdExe = (Resolve-Path $PecmdExe).Path
$ScriptPath = (Resolve-Path $Script).Path
if (-not $Output) {
    $name = [IO.Path]::GetFileNameWithoutExtension($ScriptPath)
    $Output = Join-Path (Split-Path $ScriptPath -Parent) ($name + '.exe')
}
$Output = [IO.Path]::GetFullPath($Output)
if ($Output -ieq $PecmdExe) { throw "Output must differ from PecmdExe: $Output" }

Copy-Item $PecmdExe $Output -Force

# --- Encoding handling -------------------------------------------------------
# PECMD parses scripts as ANSI by default. A UTF-8-no-BOM script MUST get a
# "#code=65001" first line or all non-ASCII text turns into mojibake.
$bytes = [IO.File]::ReadAllBytes($ScriptPath)
$hasBom = $bytes.Length -ge 3 -and $bytes[0] -eq 0xEF -and $bytes[1] -eq 0xBB -and $bytes[2] -eq 0xBF
$probeLen = [Math]::Min(64, $bytes.Length)
$hasCode = [Text.Encoding]::ASCII.GetString($bytes, 0, $probeLen) -match '#code\s*='

$data = $bytes
$note = ''
if (-not $hasBom -and -not $hasCode) {
    $strict = New-Object Text.UTF8Encoding($false, $true)
    try {
        [void]$strict.GetString($bytes)   # valid UTF-8 without BOM -> prepend header
        $header = [Text.Encoding]::UTF8.GetBytes("#code=65001`r`n")
        $data = $header + $bytes
        $note = ' (added #code=65001 header for UTF-8-no-BOM script)'
    } catch {
        # Not valid UTF-8 -> assume ANSI/GBK; PECMD parses it natively.
    }
}

# --- Resource embedding via kernel32 (what Resource Hacker wraps) ------------
if (-not ('Win32.URes' -as [type])) {
    Add-Type -Name URes -Namespace Win32 -MemberDefinition @'
[DllImport("kernel32.dll", CharSet=CharSet.Unicode, SetLastError=true)]
public static extern IntPtr BeginUpdateResource(string f, bool d);
[DllImport("kernel32.dll", CharSet=CharSet.Unicode, SetLastError=true)]
public static extern bool UpdateResource(IntPtr h, string t, ushort n, ushort l, byte[] d, uint s);
[DllImport("kernel32.dll", SetLastError=true)]
public static extern bool EndUpdateResource(IntPtr h, bool d);
[DllImport("kernel32.dll", CharSet=CharSet.Unicode, SetLastError=true)]
public static extern IntPtr LoadLibraryEx(string f, IntPtr r, uint flags);
[DllImport("kernel32.dll", CharSet=CharSet.Unicode, SetLastError=true)]
public static extern IntPtr FindResource(IntPtr m, string n, string t);
[DllImport("kernel32.dll", SetLastError=true)]
public static extern uint SizeofResource(IntPtr m, IntPtr r);
'@
}

$h = [Win32.URes]::BeginUpdateResource($Output, $false)
if ($h -eq [IntPtr]::Zero) { throw "BeginUpdateResource failed on $Output (file locked? AV blocking?)" }
try {
    $ok = [Win32.URes]::UpdateResource($h, 'SCRIPT', 101, 2052, $data, [uint32]$data.Length)
    if (-not $ok) { throw "UpdateResource failed (error $([Runtime.InteropServices.Marshal]::GetLastWin32Error()))" }
    $ok = [Win32.URes]::EndUpdateResource($h, $false)
    if (-not $ok) { throw "EndUpdateResource failed (error $([Runtime.InteropServices.Marshal]::GetLastWin32Error()))" }
} catch {
    [void][Win32.URes]::EndUpdateResource($h, $true)   # discard partial update
    throw
}

# --- Verify: read back from the packed EXE ----------------------------------
# Integer resource IDs must be queried as '#101'; '101' would search for a
# string-named resource and return null. LOAD_LIBRARY_AS_DATAFILE = 2.
$hMod = [Win32.URes]::LoadLibraryEx($Output, [IntPtr]::Zero, 2)
if ($hMod -eq [IntPtr]::Zero) { throw "LoadLibraryEx failed on $Output" }
$hRes = [Win32.URes]::FindResource($hMod, '#101', 'SCRIPT')
if ($hRes -eq [IntPtr]::Zero) { throw "Verification failed: SCRIPT/#101 not found in $Output" }
$size = [Win32.URes]::SizeofResource($hMod, $hRes)
if ($size -ne $data.Length) { throw "Verification failed: resource size $size != expected $($data.Length)" }

# --- Icon replacement (optional) ---------------------------------------------
# Parses the .ico (ICONDIR + ICONDIRENTRYs), purges every old RT_ICON frame and
# RT_GROUP_ICON entry (all languages), then writes the new frames as RT_ICON
# IDs 10000+i and a rebuilt GRPICONDIR as RT_GROUP_ICON at the smallest old
# group ID (or 1 if the EXE had no icon). Language 2052, same as the script.
if ($Icon) {
    $IconPath = (Resolve-Path $Icon).Path
    $icoBytes = [IO.File]::ReadAllBytes($IconPath)
    if (-not ('Win32.IconPatcher' -as [type])) {
        Add-Type -TypeDefinition @'
using System;
using System.Collections.Generic;
using System.ComponentModel;
using System.Runtime.InteropServices;

namespace Win32 {
    public static class IconPatcher {
        const int RT_ICON = 3;
        const int RT_GROUP_ICON = 14;

        delegate bool EnumResNameProc(IntPtr m, IntPtr t, IntPtr n, IntPtr p);
        delegate bool EnumResLangProc(IntPtr m, IntPtr t, IntPtr n, ushort lang, IntPtr p);

        [DllImport("kernel32.dll", CharSet=CharSet.Unicode, SetLastError=true)]
        static extern IntPtr BeginUpdateResource(string f, bool d);
        [DllImport("kernel32.dll", CharSet=CharSet.Unicode, SetLastError=true)]
        static extern bool UpdateResource(IntPtr h, IntPtr t, IntPtr n, ushort lang, byte[] d, uint s);
        [DllImport("kernel32.dll", CharSet=CharSet.Unicode, SetLastError=true)]
        static extern bool UpdateResource(IntPtr h, IntPtr t, IntPtr n, ushort lang, IntPtr d, uint s);
        [DllImport("kernel32.dll", SetLastError=true)]
        static extern bool EndUpdateResource(IntPtr h, bool d);
        [DllImport("kernel32.dll", CharSet=CharSet.Unicode, SetLastError=true)]
        static extern IntPtr LoadLibraryEx(string f, IntPtr r, uint flags);
        [DllImport("kernel32.dll", SetLastError=true)]
        static extern bool FreeLibrary(IntPtr m);
        [DllImport("kernel32.dll", CharSet=CharSet.Unicode, SetLastError=true)]
        static extern bool EnumResourceNames(IntPtr m, IntPtr t, EnumResNameProc cb, IntPtr p);
        [DllImport("kernel32.dll", CharSet=CharSet.Unicode, SetLastError=true)]
        static extern bool EnumResourceLanguages(IntPtr m, IntPtr t, IntPtr n, EnumResLangProc cb, IntPtr p);

        public static void Replace(string exe, byte[] ico) {
            if (ico.Length < 6 || BitConverter.ToUInt16(ico, 2) != 1)
                throw new InvalidOperationException("Not a valid .ico file (ICONDIR type must be 1).");
            int cnt = BitConverter.ToUInt16(ico, 4);
            if (cnt < 1 || ico.Length < 6 + 16 * cnt)
                throw new InvalidOperationException("Malformed .ico directory.");

            // Snapshot old icon resources from a read-only module load
            // (LOAD_LIBRARY_AS_DATAFILE = 2; data-file modules cannot be updated).
            IntPtr hMod = LoadLibraryEx(exe, IntPtr.Zero, 2);
            if (hMod == IntPtr.Zero)
                throw new Win32Exception(Marshal.GetLastWin32Error(), "LoadLibraryEx failed on " + exe);
            List<int> oldGroups = new List<int>();
            Dictionary<int, List<int>> groupLangs = new Dictionary<int, List<int>>();
            Dictionary<int, List<int>> iconLangs = new Dictionary<int, List<int>>();
            try {
                EnumResourceNames(hMod, (IntPtr)RT_GROUP_ICON, delegate(IntPtr m, IntPtr t, IntPtr n, IntPtr p) {
                    long v = n.ToInt64();
                    if (v < 0x10000L) {
                        int id = (int)v;
                        oldGroups.Add(id);
                        List<int> langs = new List<int>();
                        EnumResourceLanguages(hMod, (IntPtr)RT_GROUP_ICON, n, delegate(IntPtr m2, IntPtr t2, IntPtr n2, ushort lang, IntPtr p2) {
                            langs.Add(lang);
                            return true;
                        }, IntPtr.Zero);
                        groupLangs[id] = langs;
                    }
                    return true;
                }, IntPtr.Zero);
                EnumResourceNames(hMod, (IntPtr)RT_ICON, delegate(IntPtr m, IntPtr t, IntPtr n, IntPtr p) {
                    long v = n.ToInt64();
                    if (v < 0x10000L) {
                        int id = (int)v;
                        List<int> langs = new List<int>();
                        EnumResourceLanguages(hMod, (IntPtr)RT_ICON, n, delegate(IntPtr m2, IntPtr t2, IntPtr n2, ushort lang, IntPtr p2) {
                            langs.Add(lang);
                            return true;
                        }, IntPtr.Zero);
                        iconLangs[id] = langs;
                    }
                    return true;
                }, IntPtr.Zero);
            } finally {
                FreeLibrary(hMod);
            }

            int targetGroup = oldGroups.Count > 0 ? Min(oldGroups) : 1;

            // Rebuild the group directory: 6-byte ICONDIR header + one 14-byte
            // GRPICONDIRENTRY per frame (first 12 bytes of the ICONDIRENTRY plus
            // a 2-byte little-endian resource ID replacing the 4-byte offset).
            byte[] grp = new byte[6 + 14 * cnt];
            Array.Copy(ico, 0, grp, 0, 6);
            for (int i = 0; i < cnt; i++) {
                int e = 6 + i * 16;
                int size = BitConverter.ToInt32(ico, e + 8);
                int off = BitConverter.ToInt32(ico, e + 12);
                if (off < 0 || size < 0 || (long)off + size > ico.Length)
                    throw new InvalidOperationException("Malformed .ico frame " + i + ".");
                Array.Copy(ico, e, grp, 6 + i * 14, 12);
                grp[6 + i * 14 + 12] = (byte)((10000 + i) & 0xFF);
                grp[6 + i * 14 + 13] = (byte)(((10000 + i) >> 8) & 0xFF);
            }

            IntPtr h = BeginUpdateResource(exe, false);
            if (h == IntPtr.Zero)
                throw new Win32Exception(Marshal.GetLastWin32Error(), "BeginUpdateResource failed on " + exe);
            try {
                // Purge every old icon frame and group entry in every language,
                // otherwise Explorer may fall back to the stale icon.
                foreach (KeyValuePair<int, List<int>> kv in iconLangs)
                    foreach (int lang in kv.Value)
                        ThrowIfFalse(UpdateResource(h, (IntPtr)RT_ICON, (IntPtr)kv.Key, (ushort)lang, IntPtr.Zero, 0), "purge old RT_ICON " + kv.Key);
                foreach (KeyValuePair<int, List<int>> kv in groupLangs)
                    foreach (int lang in kv.Value)
                        ThrowIfFalse(UpdateResource(h, (IntPtr)RT_GROUP_ICON, (IntPtr)kv.Key, (ushort)lang, IntPtr.Zero, 0), "purge old RT_GROUP_ICON " + kv.Key);
                // Write the new frames under fresh IDs, then the group pointing at them.
                for (int i = 0; i < cnt; i++) {
                    int e = 6 + i * 16;
                    int size = BitConverter.ToInt32(ico, e + 8);
                    int off = BitConverter.ToInt32(ico, e + 12);
                    byte[] frame = new byte[size];
                    Array.Copy(ico, off, frame, 0, size);
                    ThrowIfFalse(UpdateResource(h, (IntPtr)RT_ICON, (IntPtr)(10000 + i), 2052, frame, (uint)size), "write RT_ICON " + i);
                }
                ThrowIfFalse(UpdateResource(h, (IntPtr)RT_GROUP_ICON, (IntPtr)targetGroup, 2052, grp, (uint)grp.Length), "write RT_GROUP_ICON");
                ThrowIfFalse(EndUpdateResource(h, false), "EndUpdateResource");
            } catch {
                EndUpdateResource(h, true);   // discard partial update
                throw;
            }
        }

        static int Min(List<int> l) {
            int m = l[0];
            foreach (int x in l) { if (x < m) { m = x; } }
            return m;
        }
        static void ThrowIfFalse(bool ok, string what) {
            if (!ok) { throw new Win32Exception(Marshal.GetLastWin32Error(), "IconPatcher: " + what + " failed."); }
        }
    }
}
'@
    }
    [Win32.IconPatcher]::Replace($Output, $icoBytes)
    Write-Host "Icon replaced from: $IconPath"
}

Write-Host "OK -> $Output"
Write-Host "Embedded SCRIPT/101/2052, $size bytes$note"
