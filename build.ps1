# Builds both editions (Release, x64, static CRT) with the Visual Studio C++ tools:
#   bin\WinIsland-dev.exe  everything, including the developer features
#   bin\WinIsland.exe      the standard edition, without them
# Build just one with: .\build.ps1 -Edition dev   or   .\build.ps1 -Edition standard
param([ValidateSet('all', 'dev', 'standard')][string]$Edition = 'all', [switch]$Debug)
$ErrorActionPreference = 'Stop'
$root = $PSScriptRoot
$vswhere = "${env:ProgramFiles(x86)}\Microsoft Visual Studio\Installer\vswhere.exe"
$vs = & $vswhere -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath
if (-not $vs) { throw "Visual Studio C++ tools not found. Install the 'Desktop development with C++' workload." }

# Load the x64 developer environment into this PowerShell session
$vcvars = Join-Path $vs "VC\Auxiliary\Build\vcvars64.bat"
cmd /c "`"$vcvars`" >nul 2>nul && set" | ForEach-Object {
    if ($_ -match '^([^=]+)=(.*)$') { Set-Item -Path "env:$($matches[1])" -Value $matches[2] }
}

$sdkInc = Join-Path $env:WindowsSdkDir "Include\$($env:WindowsSDKVersion.TrimEnd('\'))"
$out = Join-Path $root "bin"
if (-not (Test-Path "$root\res\island.ico")) { & "$root\tools\make-icon.ps1" | Out-Null }
$opt = if ($Debug) { @('/Od', '/Zi', '/MTd') } else { @('/O1', '/Os', '/GL', '/Gy', '/MT', '/DNDEBUG') }
$src = Get-ChildItem "$root\src\*.cpp" | ForEach-Object { $_.FullName }

foreach ($ed in @('dev', 'standard')) {
    if ($Edition -ne 'all' -and $Edition -ne $ed) { continue }
    $exe = if ($ed -eq 'dev') { "$out\WinIsland-dev.exe" } else { "$out\WinIsland.exe" }
    $obj = Join-Path $root "obj\$ed"
    New-Item -ItemType Directory -Force $out, $obj | Out-Null
    $def = @(if ($ed -eq 'dev') { '/DWINISLAND_DEV' })

    rc /nologo @def /fo "$obj\app.res" "$root\res\app.rc"
    if ($LASTEXITCODE) { throw "Resource compile failed" }

    $clArgs = @('/nologo', '/std:c++20', '/EHsc', '/permissive-', '/utf-8', '/W3', '/bigobj', '/DUNICODE', '/D_UNICODE',
        '/DWIN32_LEAN_AND_MEAN_DISABLED', "/I$sdkInc\cppwinrt", "/Fo$obj\\", "/Fe$exe") + $def + $opt + $src +
        @("$obj\app.res", '/link', '/SUBSYSTEM:WINDOWS', '/MANIFEST:NO', '/OPT:REF', '/OPT:ICF')
    if (-not $Debug) { $clArgs += '/LTCG' } else { $clArgs += '/DEBUG' }
    & cl @clArgs
    if ($LASTEXITCODE) { throw "Build failed ($ed). If WinIsland is running, quit it first." }
    "Built $exe ($([math]::Round((Get-Item $exe).Length / 1KB)) KB)"
}
