<#
.SYNOPSIS
  Opens Windows Defender Firewall for LBCore: inbound TCP (HTTP signaling) and inbound UDP (WebRTC).

.DESCRIPTION
  Reads "port", "webrtc-port" and "webrtc-port-end" from server.properties and creates two
  inbound ALLOW rules in the rule group "LBCore":
     TCP <port>                         (players call this first, to join)
     UDP <webrtc-port>[-<webrtc-port-end>]   (the game data itself)
  Rules of the group "LBCore" that already exist are removed first, so running the script
  again after you changed a port replaces the old rules instead of piling up.

  THIS SCRIPT MUST RUN AS ADMINISTRATOR. If it is started without administrator rights it asks
  Windows for them (UAC prompt) and re-runs itself in an elevated window.

  Starting it: PowerShell blocks scripts by default, so use
     powershell -ExecutionPolicy Bypass -File .\firewall.ps1
  (right-click > "Run with PowerShell" may also work on your PC.)

.PARAMETER ConfigPath
  Path to server.properties. Default: the one next to this script, else one folder up.
  If none is found the defaults (TCP 19132, UDP 19132) are used.

.PARAMETER NetworkProfile
  Which network types the rules apply to: Any (default), or a comma list of Private, Domain, Public.
  Windows often labels home Wi-Fi as "Public", which is why the default is Any.

.PARAMETER Remove
  Delete the LBCore rules and create nothing.

.PARAMETER NoElevate
  Do not try to re-launch as administrator; just stop with an error.

.PARAMETER KeepOpen
  Internal: wait for Enter at the end (used for the elevated window, which would otherwise close).
#>
[CmdletBinding()]
param(
    [string]$ConfigPath = '',
    [string]$NetworkProfile = 'Any',
    [switch]$Remove,
    [switch]$NoElevate,
    [switch]$KeepOpen
)

$ErrorActionPreference = 'Stop'

function Test-IsAdmin {
    $id = [Security.Principal.WindowsIdentity]::GetCurrent()
    $principal = New-Object Security.Principal.WindowsPrincipal($id)
    return $principal.IsInRole([Security.Principal.WindowsBuiltInRole]::Administrator)
}

function Finish([int]$code) {
    if ($KeepOpen) { Read-Host 'Press Enter to close this window' | Out-Null }
    exit $code
}

# ---- 1. administrator rights ------------------------------------------------------------------
if (-not (Test-IsAdmin)) {
    if ($NoElevate) {
        Write-Host 'ERROR: this script must run as Administrator (right-click PowerShell > Run as administrator).' -ForegroundColor Red
        exit 1
    }
    Write-Host 'Administrator rights are needed to change the firewall - asking Windows (UAC prompt)...'
    $argList = @('-NoProfile', '-ExecutionPolicy', 'Bypass', '-File', ('"{0}"' -f $PSCommandPath),
                 '-NetworkProfile', ('"{0}"' -f $NetworkProfile), '-KeepOpen')
    if ($ConfigPath) { $argList += @('-ConfigPath', ('"{0}"' -f $ConfigPath)) }
    if ($Remove)     { $argList += '-Remove' }
    try {
        $p = Start-Process -FilePath 'powershell.exe' -ArgumentList $argList -Verb RunAs -Wait -PassThru
        exit $p.ExitCode
    } catch {
        Write-Host 'ERROR: could not start an administrator PowerShell (UAC prompt declined?).' -ForegroundColor Red
        exit 1
    }
}

# ---- 2. find server.properties and read the ports --------------------------------------------
$cfg = $null
if ($ConfigPath) {
    if (-not (Test-Path -LiteralPath $ConfigPath)) {
        Write-Host ("ERROR: {0} does not exist." -f $ConfigPath) -ForegroundColor Red
        Finish 1
    }
    $cfg = (Resolve-Path -LiteralPath $ConfigPath).Path
} else {
    foreach ($candidate in @((Join-Path $PSScriptRoot 'server.properties'),
                             (Join-Path (Split-Path -Parent $PSScriptRoot) 'server.properties'))) {
        if (Test-Path -LiteralPath $candidate) { $cfg = $candidate; break }
    }
}

$props = @{}
if ($cfg) {
    Write-Host ("Reading {0}" -f $cfg)
    foreach ($line in (Get-Content -LiteralPath $cfg -Encoding UTF8)) {
        $l = $line.Trim()
        if ($l.Length -eq 0 -or $l.StartsWith('#')) { continue }
        $i = $l.IndexOf('=')
        if ($i -lt 1) { continue }
        $props[$l.Substring(0, $i).Trim()] = $l.Substring($i + 1).Trim()
    }
} else {
    Write-Host 'server.properties not found - using the default ports (start the server once to create it).' -ForegroundColor Yellow
}

function Get-PortSetting([string]$key, [int]$default) {
    if (-not $props.ContainsKey($key)) { return $default }
    $n = 0
    if ([int]::TryParse($props[$key], [ref]$n) -and $n -ge 1 -and $n -le 65535) { return $n }
    Write-Host ("WARNING: {0}={1} is not a valid port - using {2}" -f $key, $props[$key], $default) -ForegroundColor Yellow
    return $default
}

$tcpPort  = Get-PortSetting 'port' 19132
$udpStart = Get-PortSetting 'webrtc-port' 19132
$udpEnd   = Get-PortSetting 'webrtc-port-end' 19132   # same defaults as Config.h
if ($udpEnd -lt $udpStart) { $udpEnd = $udpStart }      # Config.cpp raises it as well
$udpRange = if ($udpEnd -gt $udpStart) { "$udpStart-$udpEnd" } else { "$udpStart" }

# ---- 3. replace the rules ---------------------------------------------------------------------
$existing = @(Get-NetFirewallRule -Group 'LBCore' -ErrorAction SilentlyContinue)
if ($existing.Count -gt 0) {
    Write-Host ("Removing {0} existing LBCore rule(s)." -f $existing.Count)
    $existing | Remove-NetFirewallRule
}

if ($Remove) {
    Write-Host 'LBCore firewall rules removed.'
    Finish 0
}

New-NetFirewallRule -DisplayName ("LBCore signaling (TCP {0})" -f $tcpPort) -Group 'LBCore' `
    -Description 'LBCore Minecraft Bedrock server: HTTP signaling' `
    -Direction Inbound -Action Allow -Protocol TCP -LocalPort $tcpPort -Profile $NetworkProfile | Out-Null

New-NetFirewallRule -DisplayName ("LBCore WebRTC (UDP {0})" -f $udpRange) -Group 'LBCore' `
    -Description 'LBCore Minecraft Bedrock server: WebRTC game traffic' `
    -Direction Inbound -Action Allow -Protocol UDP -LocalPort $udpRange -Profile $NetworkProfile | Out-Null

Write-Host ''
Write-Host ("Done. Allowed inbound: TCP {0} and UDP {1} (network profile: {2})." -f $tcpPort, $udpRange, $NetworkProfile) -ForegroundColor Green
Write-Host 'This only opens Windows Firewall. For players OUTSIDE your home network you also need port forwarding'
Write-Host 'on your router for the same TCP and UDP ports, plus public-ip= in server.properties.'
Get-NetFirewallRule -Group 'LBCore' | Format-Table DisplayName, Enabled, Direction, Action, Profile -AutoSize
Finish 0
