# Builds WinIsland.exe (Release, x64, static CRT) with the Visual Studio C++ tools.
param([switch]$Debug)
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
$obj = Join-Path $root "obj"
New-Item -ItemType Directory -Force $out, $obj | Out-Null

if (-not (Test-Path "$root\res\island.ico")) { & "$root\tools\make-icon.ps1" | Out-Null }
rc /nologo /fo "$obj\app.res" "$root\res\app.rc"
if ($LASTEXITCODE) { throw "Resource compile failed" }

$opt = if ($Debug) { @('/Od', '/Zi', '/MTd') } else { @('/O1', '/Os', '/GL', '/Gy', '/MT', '/DNDEBUG') }
$src = Get-ChildItem "$root\src\*.cpp" | ForEach-Object { $_.FullName }
$clArgs = @('/nologo', '/std:c++20', '/EHsc', '/permissive-', '/utf-8', '/W3', '/bigobj', '/DUNICODE', '/D_UNICODE',
    '/DWIN32_LEAN_AND_MEAN_DISABLED', "/I$sdkInc\cppwinrt", "/Fo$obj\\", "/Fe$out\WinIsland.exe") + $opt + $src +
    @("$obj\app.res", '/link', '/SUBSYSTEM:WINDOWS', '/MANIFEST:NO', '/OPT:REF', '/OPT:ICF')
if (-not $Debug) { $clArgs += '/LTCG' } else { $clArgs += '/DEBUG' }
& cl @clArgs
if ($LASTEXITCODE) { throw "Build failed" }
$size = [math]::Round((Get-Item "$out\WinIsland.exe").Length / 1KB)
"Built $out\WinIsland.exe ($size KB)"

