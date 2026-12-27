# Build the generic Cascades BAR launcher used as the private Neo-bridge BAR's
# patch-bundle entry point. Packaging happens in build-bcm-private-bridge.py.
param(
    [string]$Ndk = $env:BB10_NDK,
    [string]$OutputDirectory
)
$ErrorActionPreference = 'Stop'
if (-not $Ndk) { throw 'Set BB10_NDK or pass -Ndk with the BB10 10.3.1 NDK.' }
$root = Split-Path $PSScriptRoot -Parent
$launcherSource = Join-Path $root 'src/native/bcm-manager/bar-launcher'
if (-not $OutputDirectory) { $OutputDirectory = Join-Path $root 'dist/bar-launcher' }
$output = [IO.Path]::GetFullPath($OutputDirectory)
New-Item -ItemType Directory -Path $output -Force | Out-Null

$env:QNX_HOST = Join-Path $Ndk 'host_10_3_1_12/win32/x86'
$env:QNX_TARGET = Join-Path $Ndk 'target_10_3_1_995/qnx6'
$qcc = Join-Path $env:QNX_HOST 'usr/bin/qcc.exe'
if (-not (Test-Path -LiteralPath $qcc)) { throw "BB10 compiler not found: $qcc" }

$qt = Join-Path $env:QNX_TARGET 'usr/include/qt4'
$qtLibraries = Join-Path $env:QNX_TARGET 'armle-v7/usr/lib/qt4/lib'
$launcher = Join-Path $output 'patch-bundle'
& $qcc '-V4.8.3,gcc_ntoarmv7le' -lang-c++ '-Wc,-std=gnu++98' -Wall -Wextra '-Wc,-Werror' -O2 `
    -I $qt -I (Join-Path $qt 'QtCore') -I (Join-Path $qt 'QtDeclarative') `
    -L $qtLibraries "-Wl,-rpath-link,$qtLibraries" (Join-Path $launcherSource 'main.cpp') `
    -lbbcascades -lQtDeclarative -lQtCore -o $launcher
if ($LASTEXITCODE -ne 0) { throw 'BAR launcher compilation failed.' }
Write-Output "Launcher: $launcher"
