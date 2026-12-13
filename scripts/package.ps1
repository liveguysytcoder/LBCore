<#
.SYNOPSIS
  Builds LBCore-windows-x64.zip from a finished Release build.

.DESCRIPTION
  Run it from the project root after
     cmake --preset windows-x64-release
     cmake --build --preset windows-x64-release
  Result: dist\LBCore-windows-x64.zip containing
     LBCore.exe, server.properties, start.bat, firewall.ps1, README.txt, docs\WINDOWS.md,
     licenses\ (third-party notices, the license files vcpkg installed, leveldb's license,
     and this project's own LICENSE file if the repository has one)

.PARAMETER BuildDir
  CMake build folder. Default: build\windows-x64-release

.PARAMETER Config
  Configuration that was built. Default: Release
#>
[CmdletBinding()]
param(
    [string]$BuildDir = 'build\windows-x64-release',
    [string]$Config = 'Release',
    [string]$OutDir = 'dist'
)

$ErrorActionPreference = 'Stop'
$root = Split-Path -Parent $PSScriptRoot
Set-Location $root

$exe = Join-Path $BuildDir (Join-Path $Config 'LBCore.exe')
if (-not (Test-Path -LiteralPath $exe)) { throw "LBCore.exe not found at $exe - build it first (see docs\WINDOWS.md)." }

$name  = 'LBCore-windows-x64'
$stage = Join-Path $OutDir $name
if (Test-Path -LiteralPath $stage) { Remove-Item -LiteralPath $stage -Recurse -Force }
New-Item -ItemType Directory -Force -Path $stage, (Join-Path $stage 'licenses'), (Join-Path $stage 'docs') | Out-Null

Copy-Item -LiteralPath $exe -Destination $stage
Copy-Item -LiteralPath 'packaging\windows\server.properties' -Destination $stage
Copy-Item -LiteralPath 'packaging\windows\README.txt' -Destination $stage
Copy-Item -LiteralPath 'scripts\start.bat' -Destination $stage
Copy-Item -LiteralPath 'scripts\firewall.ps1' -Destination $stage
Copy-Item -LiteralPath 'docs\WINDOWS.md' -Destination (Join-Path $stage 'docs')

# ---- licenses ----------------------------------------------------------------------------------
$lic = Join-Path $stage 'licenses'
Copy-Item -LiteralPath 'packaging\windows\THIRD-PARTY-NOTICES.txt' -Destination $lic

$own = Get-ChildItem -LiteralPath '.' -File | Where-Object { $_.Name -match '^(LICENSE|LICENCE|COPYING)(\.[A-Za-z]+)?$' } | Select-Object -First 1
if ($own) { Copy-Item -LiteralPath $own.FullName -Destination (Join-Path $lic 'LBCore-LICENSE.txt') }
else { Write-Warning 'The repository has no LICENSE file: the package contains no license for LBCore itself. Add one before you publish the zip.' }

$vcpkgShare = Get-ChildItem -Path (Join-Path $BuildDir 'vcpkg_installed') -Directory -Filter 'share' -Recurse -ErrorAction SilentlyContinue | Select-Object -First 1
if ($vcpkgShare) {
    foreach ($port in Get-ChildItem -LiteralPath $vcpkgShare.FullName -Directory) {
        $c = Join-Path $port.FullName 'copyright'
        if (Test-Path -LiteralPath $c) { Copy-Item -LiteralPath $c -Destination (Join-Path $lic ("{0}-copyright.txt" -f $port.Name)) }
    }
} else { Write-Warning "No vcpkg_installed\...\share folder under $BuildDir - vcpkg license files were not collected." }

$ldb = Get-ChildItem -Path (Join-Path $BuildDir '_deps') -Directory -Filter '*leveldb*-src' -ErrorAction SilentlyContinue | Select-Object -First 1
$ldbLic = $null
if ($ldb) { $ldbLic = Get-ChildItem -LiteralPath $ldb.FullName -File | Where-Object { $_.Name -match '^(LICENSE|LICENCE|COPYING)' } | Select-Object -First 1 }
if ($ldbLic) { Copy-Item -LiteralPath $ldbLic.FullName -Destination (Join-Path $lic 'leveldb-mcpe-LICENSE.txt') }
else { Write-Warning 'leveldb-mcpe license file not found under _deps - add it to licenses\ by hand.' }

# ---- which DLLs does the exe need? (informational; needs dumpbin from a VS developer prompt) ----
$dumpbin = Get-Command dumpbin.exe -ErrorAction SilentlyContinue
if ($dumpbin) {
    Write-Host '--- DLLs LBCore.exe imports:'
    & $dumpbin.Source /nologo /dependents $exe | Select-String -Pattern '\.dll' | ForEach-Object { $_.Line.Trim() }
} else { Write-Host '(dumpbin not on PATH - open "x64 Native Tools Command Prompt" to list the DLLs the exe imports.)' }

# ---- zip -----------------------------------------------------------------------------------------
$zip = Join-Path $OutDir ($name + '.zip')
if (Test-Path -LiteralPath $zip) { Remove-Item -LiteralPath $zip -Force }
Compress-Archive -Path $stage -DestinationPath $zip
Write-Host ("Created {0}" -f (Resolve-Path -LiteralPath $zip))
Get-ChildItem -LiteralPath $stage -Recurse -File | ForEach-Object { '  ' + $_.FullName.Substring((Resolve-Path -LiteralPath $stage).Path.Length + 1) }
