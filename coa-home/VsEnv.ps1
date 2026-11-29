# Dot-source this, then call Use-VsBuildEnvironment. The Ninja generator runs cl.exe and link.exe
# directly, so they have to be on the path the way a "x64 Native Tools" prompt sets them up; the
# Visual Studio generator found them on its own. Also puts the Ninja that ships with the Build Tools
# on the path when no other ninja.exe is.
function Use-VsBuildEnvironment {
    if ($env:VSCMD_ARG_TGT_ARCH -eq 'x64' -and (Get-Command cl.exe -ErrorAction SilentlyContinue)) { return }

    $vswhere = "${env:ProgramFiles(x86)}\Microsoft Visual Studio\Installer\vswhere.exe"
    $install = if (Test-Path $vswhere) {
        & $vswhere -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath
    }
    if (-not $install) { throw 'No Visual Studio with the C++ tools found (vswhere)' }

    $vcvars = Join-Path $install 'VC\Auxiliary\Build\vcvars64.bat'
    if (-not (Test-Path $vcvars)) { throw "Missing $vcvars" }

    # Run vcvars64 in cmd and copy the environment it leaves behind into this process.
    foreach ($line in (cmd /c "`"$vcvars`" >nul 2>&1 && set")) {
        $i = $line.IndexOf('=')
        if ($i -gt 0) { [Environment]::SetEnvironmentVariable($line.Substring(0, $i), $line.Substring($i + 1), 'Process') }
    }
    if (-not (Get-Command cl.exe -ErrorAction SilentlyContinue)) { throw "vcvars64 ran but cl.exe is not on the path" }

    if (-not (Get-Command ninja.exe -ErrorAction SilentlyContinue)) {
        $ninja = Join-Path $install 'Common7\IDE\CommonExtensions\Microsoft\CMake\Ninja'
        if (-not (Test-Path (Join-Path $ninja 'ninja.exe'))) {
            throw 'ninja.exe not found; install it (winget install Ninja-build.Ninja) or add the "C++ CMake tools for Windows" component'
        }
        $env:PATH = "$ninja;$env:PATH"
    }
}
