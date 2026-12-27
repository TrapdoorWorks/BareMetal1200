# SPDX-License-Identifier: GPL-2.0-only
# Does Windows accept and merge what h6/diffvhd_h6.c writes? Windows makes a fixed VHD, the layer (built in WSL) makes a
# checkpoint over it and writes to it, and virtdisk.dll is asked to open the pair and then to merge it. Nothing is
# attached or mounted and no administrator is needed. Everything happens in a new folder under TEMP, removed at the end.
#   usage: pwsh difftest\windows.ps1 [-Keep]
param([switch]$Keep)
$ErrorActionPreference = 'Stop'
. "$PSScriptRoot\vdisk.ps1"

$work = Join-Path ([IO.Path]::GetTempPath()) ("difftest-" + [guid]::NewGuid().ToString('N').Substring(0, 8))
New-Item -ItemType Directory $work | Out-Null
$failed = 0
function Test-Result($ok, $what) {
    if ($ok) { "  ok      $what" } else { "  FAILED  $what"; $script:failed++ }
}
function ConvertTo-Wsl($p) { '/mnt/' + $p.Substring(0, 1).ToLower() + ($p.Substring(2) -replace '\\', '/') }

try {
    $src = ConvertTo-Wsl (Split-Path $PSScriptRoot)
    $w = ConvertTo-Wsl $work
    wsl -e sh -c "gcc -O1 -Wall -I'$src/h6' -o '$w/test' '$src/difftest/test.c' '$src/h6/diffvhd_h6.c'"
    if ($LASTEXITCODE) { throw "could not build the test" }

    $cases = @(
        @{ Name = 'drive'; Size = 16MB; By = 'Windows' },
        @{ Name = 'drive'; Size = 37MB; By = 'Windows' },                                   # ends in part of a block
        @{ Name = "My drive $([char]0xE9)$([char]0x20AC)"; Size = 33MB; By = 'the machine' }
    )
    $n = 0
    foreach ($case in $cases) {
        "$($case.Name).vhd, $($case.Size / 1MB) MB, made by $($case.By)"
        $dir = "$work\$((++$n))"; New-Item -ItemType Directory $dir | Out-Null
        $parent = "$dir\$($case.Name).vhd"; $side = "$dir\$($case.Name).avhd"; $want = "$dir\want.raw"
        if ($case.By -eq 'Windows') {
            $e = [VDisk]::Create($parent, $case.Size, $null)
            if ($e) { throw "Windows could not make the parent: error $e" }
        } else {
            wsl -e "$w/test" fixed (ConvertTo-Wsl $parent) ([string]($case.Size / 512))
            if ($LASTEXITCODE) { throw "could not make the parent" }
        }
        wsl -e "$w/test" make (ConvertTo-Wsl $parent) (ConvertTo-Wsl $side) (ConvertTo-Wsl $want)
        if ($LASTEXITCODE) { throw "could not make the files" }

        $err = 0
        $b = [VDisk]::Info($side, 7, [ref]$err)
        Test-Result ($b -and [BitConverter]::ToUInt32($b, 8) -eq 4) "opens as a differencing disk (error $err)"
        $b = [VDisk]::Info($side, 1, [ref]$err)
        Test-Result ($b -and [BitConverter]::ToUInt64($b, 8) -eq $case.Size -and [BitConverter]::ToUInt32($b, 24) -eq 2MB) `
            "virtual size and block size (error $err)"
        $b = [VDisk]::Info($side, 3, [ref]$err)
        if ($b) {
            $found = [Text.Encoding]::Unicode.GetString($b, 12, 1000).Split([char]0)[0]
            Test-Result ([BitConverter]::ToInt32($b, 8) -ne 0) "finds the parent: $found"
        } else { Test-Result $false "parent location (error $err)" }
        $b = [VDisk]::Info($side, 4, [ref]$err)
        $foot = [IO.File]::ReadAllBytes($parent)
        $id = [byte[]]$foot[($foot.Length - 512 + 68)..($foot.Length - 512 + 83)]
        Test-Result ($b -and ([guid][byte[]]$b[8..23]) -eq ([guid]$id)) "parent identifier (error $err)"

        $e = [VDisk]::Merge($side)
        Test-Result ($e -eq 0) "merges (error $e)"
        if (!$e) {
            $got = [IO.File]::ReadAllBytes($parent)
            $exp = [IO.File]::ReadAllBytes($want)
            $same = $got.Length -eq $exp.Length + 512
            if ($same) {
                $sha = [Security.Cryptography.SHA256]::Create()
                $same = [Convert]::ToHexString($sha.ComputeHash($got, 0, $exp.Length)) -eq
                        [Convert]::ToHexString($sha.ComputeHash($exp))
            }
            Test-Result $same "the merged parent is, sector for sector, what the layer read"
        }
    }
} finally {
    if ($Keep) { "kept: $work" } else { Remove-Item -Recurse -Force $work }
}
if ($failed) { "$failed FAILED"; exit 1 }
"ALL PASSED"
