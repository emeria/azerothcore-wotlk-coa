# Configures an out-of-source build of this checkout.
# Flags follow .github/workflows/coa-bots-build.yml. The generator is "Ninja Multi-Config": Ninja
# keeps every core busy where MSBuild built two projects at a time, and multi-config keeps
# `--config Release` and the bin\<Config> output folders the deploy runbook uses.
# -Generator 'Visual Studio 17 2022' gives the old setup. A build folder keeps the generator it
# was first configured with; delete the folder to change it.
# Run Prepare-ExternalModules.ps1 first.
param(
    [string]$Source = (Resolve-Path "$PSScriptRoot\..").Path,
    [string]$Build = 'C:\wow-server\coa\build',
    [string]$Generator = 'Ninja Multi-Config',
    [string]$BoostRoot = 'C:\local\boost_1_87_0',
    [string]$OpenSslRoot = 'C:\Program Files\OpenSSL-Win64',
    [string]$MySqlRoot = 'C:\tools\mysql\current'
)
$ErrorActionPreference = 'Stop'

$modules = (Get-Content "$PSScriptRoot\external-modules.json" -Raw | ConvertFrom-Json).modules.folder
foreach ($m in $modules) {
    if (-not (Test-Path "$Source\modules\$m\src")) { throw "modules\$m\src is missing; run coa-home\Prepare-ExternalModules.ps1 first" }
}

$cache = Join-Path $Build 'CMakeCache.txt'
if (Test-Path $cache) {
    $was = ([regex]::Match((Get-Content $cache -Raw), '(?m)^CMAKE_GENERATOR:INTERNAL=(.*)$')).Groups[1].Value.Trim()
    if ($was -and $was -ne $Generator) {
        throw "$Build was configured with '$was'. Delete the folder to switch to '$Generator' (one full rebuild), or pass -Generator '$was'."
    }
}

$generatorArgs = @('-G', $Generator)
if ($Generator -like 'Visual Studio*') {
    $generatorArgs += @('-A', 'x64')
} else {
    . "$PSScriptRoot\VsEnv.ps1"
    Use-VsBuildEnvironment
    $generatorArgs += @('-DCMAKE_C_COMPILER=cl', '-DCMAKE_CXX_COMPILER=cl')
}

cmake -S $Source -B $Build @generatorArgs `
    -DAPPS_BUILD=all -DTOOLS_BUILD=none `
    -DSCRIPTS=static -DMODULES=static `
    -DUSE_COREPCH=1 -DUSE_SCRIPTPCH=1 `
    "-DBOOST_ROOT=$BoostRoot" `
    "-DMYSQL_INCLUDE_DIR=$MySqlRoot/include" `
    "-DMYSQL_LIBRARY=$MySqlRoot/lib/mysqlclient.lib" `
    "-DOPENSSL_ROOT_DIR=$OpenSslRoot"
exit $LASTEXITCODE
