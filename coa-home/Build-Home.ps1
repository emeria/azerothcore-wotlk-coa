# Builds a configured home build (see Configure-HomeBuild.ps1).
# The server PC also runs worldserver. An uncapped build runs a compiler on every core and the
# world drops to ~10 ticks/s (coa-home-server#46). So while worldserver is running, the build
# runs at below-normal priority with capped parallelism.
# An explicit -Jobs caps the compilers whether or not a worldserver runs: with every thread compiling,
# the PC ran out of memory and powered off with live stopped (2026-12-01). Without -Jobs and with the
# server stopped, the build runs at full speed.
# Works with either generator; it reads which one the build folder was configured with.
#
# One build at a time on the PC (coa-home-server#110). Builds are started by the build queue watcher
# (emeria/coa-home-server queue\Watch-Queue.ps1), which holds the lock file and passes its process id
# in COA_BUILD_LOCK_PID. Started any other way this script refuses, unless -Manual is passed; then it
# takes the lock itself. Either way it refuses while another process holds the lock.
param(
    [string]$Build = 'C:\wow-server\coa\build',
    [string]$Config = 'Release',
    # Compiler processes at once. Passed explicitly, it applies always, with or without a worldserver.
    # Left out, it applies only while worldserver runs, at half the logical cores.
    [int]$Jobs = [math]::Max(2, [math]::Floor([Environment]::ProcessorCount / 2)),
    # Normal priority and no default cap even while worldserver runs. An explicit -Jobs still caps.
    [switch]$FullSpeed,
    # Build outside the queue watcher. Only when the owner asked for this build.
    [switch]$Manual,
    # The machine-wide lock file, shared with the queue watcher and the deploy script.
    [string]$Lock = 'C:\wow-server\coa\build.lock',
    # Print the build command and settings, don't build.
    [switch]$DryRun
)
$ErrorActionPreference = 'Stop'

$cache = Join-Path $Build 'CMakeCache.txt'
if (-not (Test-Path $cache)) {
    throw "$Build is not configured; run coa-home\Configure-HomeBuild.ps1 -Build $Build first"
}
$generator = ([regex]::Match((Get-Content $cache -Raw), '(?m)^CMAKE_GENERATOR:INTERNAL=(.*)$')).Groups[1].Value.Trim()
$ninja = $generator -like 'Ninja*'

$serverUp = [bool](Get-Process worldserver -ErrorAction SilentlyContinue)
# $throttle: below-normal priority. $cap: at most $Jobs compilers.
$throttle = $serverUp -and -not $FullSpeed
$cap = $throttle -or $PSBoundParameters.ContainsKey('Jobs')

$cmakeArgs = @('--build', $Build, '--config', $Config)
if ($cap) {
    if ($ninja) {
        # Ninja runs one pool of compile steps: -j is the number of compilers at once.
        $cmakeArgs += @('--parallel', "$Jobs")
    } else {
        # Two projects at a time, each compiling up to Jobs/2 files (cl /MP). /nr:false stops the build
        # from reusing MSBuild nodes left at normal priority by an earlier build.
        $perProject = [math]::Max(1, [math]::Floor($Jobs / 2))
        $cmakeArgs += @('--parallel', '2', '--', '/nr:false', "/p:CL_MPCount=$perProject")
    }
}
if ($throttle) {
    Write-Warning "worldserver is running: building at below-normal priority with at most $Jobs compiler processes. Use -FullSpeed to override, or stop the server for a full-speed build."
} elseif ($serverUp) {
    Write-Warning 'worldserver is running and -FullSpeed is set: the world will lag until the build ends.'
}

$mode = if ($throttle) { 'throttled' } elseif ($cap) { "normal priority, at most $Jobs compilers" } else { 'full speed' }
Write-Host "cmake $($cmakeArgs -join ' ')  ($generator, $mode)"
if ($DryRun) { exit 0 }

# The lock is a JSON file: { pid, started, owner, what, since }. Its holder must still be running, and be the
# process that wrote it (same start time); otherwise the file is left over from a run that ended, and is dropped.
$held = $null
if (Test-Path $Lock) {
    try { $held = Get-Content $Lock -Raw | ConvertFrom-Json } catch { $held = $null }
    $holder = if ($held) { Get-Process -Id $held.pid -ErrorAction SilentlyContinue }
    $alive = $holder -and [math]::Abs(($holder.StartTime.ToUniversalTime() - ([datetime]$held.started).ToUniversalTime()).TotalSeconds) -lt 5
    if (-not $alive) { $held = $null; Remove-Item $Lock -Force -ErrorAction SilentlyContinue }
}
$ownLock = $false
if ($held) {
    if ("$($held.pid)" -ne "$env:COA_BUILD_LOCK_PID") {
        Write-Host "Not building: the build lock is held by $($held.owner) (pid $($held.pid)) since $($held.since): $($held.what). One build at a time (coa-home-server#110)."
        exit 3
    }
} elseif (-not $Manual) {
    Write-Host 'Not building: builds on this PC are started by the build queue (emeria/coa-home-server queue\README.md), not by a chat or by hand. Merge to home and the queue builds it. If the owner asked for this build, pass -Manual.'
    exit 3
} else {
    $me = Get-Process -Id $PID
    $json = [ordered]@{
        pid = $PID; started = $me.StartTime.ToUniversalTime().ToString('o'); owner = 'manual build'
        what = "Build-Home.ps1 -Manual on $Build"; since = (Get-Date -Format 'yyyy-MM-dd HH:mm')
    } | ConvertTo-Json
    try {
        # CreateNew fails if another build made the file between the check above and here.
        $fs = [IO.File]::Open($Lock, [IO.FileMode]::CreateNew, [IO.FileAccess]::Write, [IO.FileShare]::None)
    } catch [IO.IOException] {
        Write-Host "Not building: another build took the lock just now ($Lock)."
        exit 3
    }
    try { $bytes = [Text.Encoding]::UTF8.GetBytes($json); $fs.Write($bytes, 0, $bytes.Length) } finally { $fs.Dispose() }
    $ownLock = $true
}

$code = 1
try {
if ($ninja) {
    . "$PSScriptRoot\VsEnv.ps1"
    Use-VsBuildEnvironment
}

if ($throttle) {
    # Lower this shell before cmake starts. Windows gives children of a below-normal process the
    # same class, so cmake, the build tool and every cl inherit it from the first process on.
    [Diagnostics.Process]::GetCurrentProcess().PriorityClass = [Diagnostics.ProcessPriorityClass]::BelowNormal
}
& cmake @cmakeArgs
$code = $LASTEXITCODE
} finally {
    if ($ownLock) { Remove-Item $Lock -Force -ErrorAction SilentlyContinue }
}
exit $code
