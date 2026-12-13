<#
.SYNOPSIS
  Windows counterpart of smoke_test.sh: starts LBCore.exe, checks it answers, stops it, checks it saved.

.DESCRIPTION
  Copies the exe into a fresh temporary folder and starts it with a DIFFERENT folder as its working
  directory, which also checks that LBCore moves to its own folder (files must appear next to the exe).
  Mode Stop  : checks GET /v1/join, nethernet_identity.pem, server.properties, worlds\World\level.dat,
               then types "stop" into the console and expects exit code 0 and "[INFO] Server stopped.".
  Mode CtrlC : same, but stops with a real Ctrl+C sent to the server's console (kernel32 calls).
               Experimental: it depends on how the host process owns its console.
  Exit status: 0 = all checks passed, 1 = a check failed.

.PARAMETER Exe
  Path to LBCore.exe. Default: build\windows-x64-release\Release\LBCore.exe
#>
[CmdletBinding()]
param(
    [string]$Exe = 'build\windows-x64-release\Release\LBCore.exe',
    [ValidateSet('Stop', 'CtrlC')][string]$Mode = 'Stop',
    [int]$Port = 19132,
    [int]$StartTimeoutSec = 60,
    [int]$StopTimeoutSec = 20
)

$ErrorActionPreference = 'Stop'
$script:failed = $false
function Pass([string]$m) { Write-Host "ok:   $m" }
function Fail([string]$m) { Write-Host "FAIL: $m" -ForegroundColor Red; $script:failed = $true }

if (-not (Test-Path -LiteralPath $Exe)) { Write-Host "FAIL: $Exe not found" -ForegroundColor Red; exit 1 }

$tmpRoot = if ($env:RUNNER_TEMP) { $env:RUNNER_TEMP } else { $env:TEMP }
$base    = Join-Path $tmpRoot ("lbcore-smoke-" + [guid]::NewGuid().ToString('N').Substring(0, 8))
$exeDir  = Join-Path $base 'app'
$launch  = Join-Path $base 'launch-dir'
New-Item -ItemType Directory -Force -Path $exeDir, $launch | Out-Null
Copy-Item -LiteralPath $Exe -Destination $exeDir
$exeCopy = Join-Path $exeDir 'LBCore.exe'

# Port for this test: write server.properties first so the server does not need 19132 to be free.
if ($Port -ne 19132) {
    Set-Content -LiteralPath (Join-Path $exeDir 'server.properties') -Encoding ASCII -Value @("port=$Port", "webrtc-port=$Port", "webrtc-port-end=$Port")
}

if ($Mode -eq 'CtrlC') {
    Add-Type -TypeDefinition @'
using System;
using System.Runtime.InteropServices;
public static class LbConsoleCtl {
    [DllImport("kernel32.dll", SetLastError = true)] static extern bool AttachConsole(uint pid);
    [DllImport("kernel32.dll", SetLastError = true)] static extern bool FreeConsole();
    [DllImport("kernel32.dll")] static extern bool SetConsoleCtrlHandler(IntPtr handler, bool add);
    [DllImport("kernel32.dll")] static extern bool GenerateConsoleCtrlEvent(uint ctrlEvent, uint group);
    public static bool SendCtrlC(uint pid) {
        FreeConsole();
        if (!AttachConsole(pid)) return false;
        SetConsoleCtrlHandler(IntPtr.Zero, true);          // this process ignores the event it sends
        bool ok = GenerateConsoleCtrlEvent(0, 0);          // CTRL_C_EVENT to every process on that console
        System.Threading.Thread.Sleep(300);
        FreeConsole();
        return ok;
    }
}
'@
}

$psi = New-Object System.Diagnostics.ProcessStartInfo
$psi.FileName = $exeCopy
$psi.WorkingDirectory = $launch
$psi.UseShellExecute = $false
$psi.RedirectStandardInput = $true
$psi.RedirectStandardOutput = $true
$psi.RedirectStandardError = $true
$psi.CreateNoWindow = $true
$psi.StandardOutputEncoding = [Text.Encoding]::UTF8
$p = [System.Diagnostics.Process]::Start($psi)
$outTask = $p.StandardOutput.ReadToEndAsync()
$errTask = $p.StandardError.ReadToEndAsync()
Write-Host ("Started LBCore.exe (pid {0}) from {1}, working directory {2}" -f $p.Id, $exeDir, $launch)

try {
    # 1. wait for the signaling port
    $join = $null
    $deadline = (Get-Date).AddSeconds($StartTimeoutSec)
    while ((Get-Date) -lt $deadline -and -not $p.HasExited) {
        try { $join = Invoke-WebRequest -UseBasicParsing -Uri ("http://127.0.0.1:{0}/v1/join" -f $Port) -TimeoutSec 3; break }
        catch { Start-Sleep -Milliseconds 500 }
    }
    if ($p.HasExited) { Fail ("server exited early with code {0}" -f $p.ExitCode) }
    elseif (-not $join) { Fail "no answer from http://127.0.0.1:$Port/v1/join within $StartTimeoutSec s" }
    else {
        Pass "GET /v1/join answered (HTTP $($join.StatusCode))"
        try {
            $j = $join.Content | ConvertFrom-Json
            if ($null -ne $j.protocol) { Pass ("reply is JSON with protocol = {0}" -f $j.protocol) } else { Fail "reply has no 'protocol' field: $($join.Content)" }
        } catch { Fail "reply is not JSON: $($join.Content)" }
    }

    # 2. files must be next to the exe, not in the launch directory
    foreach ($f in 'nethernet_identity.pem', 'server.properties', 'worlds\World\level.dat', 'lbcore.log.txt') {
        if (Test-Path -LiteralPath (Join-Path $exeDir $f)) { Pass "$f exists next to the exe" } else { Fail "$f missing next to the exe" }
    }
    $stray = @(Get-ChildItem -LiteralPath $launch -Force -ErrorAction SilentlyContinue)
    if ($stray.Count -eq 0) { Pass 'working directory was moved to the exe folder (launch dir is empty)' }
    else { Fail ("files were written to the launch directory instead: " + (($stray | ForEach-Object Name) -join ', ')) }

    # 3. stop
    if (-not $p.HasExited) {
        if ($Mode -eq 'Stop') {
            # Windows PowerShell 5.1 can put a UTF-8 BOM in front of the first text it sends.
            # An empty line first takes the BOM, so "stop" arrives clean.
            $p.StandardInput.WriteLine('')
            $p.StandardInput.WriteLine('stop')
            $p.StandardInput.Flush()
        } else {
            if ([LbConsoleCtl]::SendCtrlC([uint32]$p.Id)) { Pass 'Ctrl+C sent' } else { Fail 'could not send Ctrl+C to the server console' }
        }
        if (-not $p.WaitForExit($StopTimeoutSec * 1000)) { Fail "server did not stop within $StopTimeoutSec s"; $p.Kill() }
        else {
            if ($p.ExitCode -eq 0) { Pass 'exit code 0' } else { Fail ("exit code {0}" -f $p.ExitCode) }
        }
    }
    $p.WaitForExit()
    $out = $outTask.Result
    if ($out -match '\[INFO\] Server stopped\.') { Pass 'console shows "[INFO] Server stopped." (shutdown path ran: players saved)' } else { Fail 'console never showed "[INFO] Server stopped."' }
    $log = Get-Content -LiteralPath (Join-Path $exeDir 'lbcore.log.txt') -Raw -Encoding UTF8
    if ($log -match '\[INFO\] Server stopped\.') { Pass 'lbcore.log.txt shows it too' } else { Fail 'lbcore.log.txt does not show a clean stop' }
}
finally {
    if (-not $p.HasExited) { $p.Kill() }
    if ($script:failed) {
        Write-Host '--- server console output ---'
        if ($outTask.IsCompleted) { Write-Host $outTask.Result }
        if ($errTask.IsCompleted) { Write-Host $errTask.Result }
        $logFile = Join-Path $exeDir 'lbcore.log.txt'
        if (Test-Path -LiteralPath $logFile) {
            Write-Host '--- lbcore.log.txt ---'
            Get-Content -LiteralPath $logFile -Encoding UTF8 -Tail 15 | ForEach-Object { Write-Host $_ }
        }
        Write-Host ("(files left in {0})" -f $base)
    } else {
        Remove-Item -LiteralPath $base -Recurse -Force -ErrorAction SilentlyContinue
    }
}
if ($script:failed) { exit 1 }
Write-Host 'smoke test passed'
exit 0
