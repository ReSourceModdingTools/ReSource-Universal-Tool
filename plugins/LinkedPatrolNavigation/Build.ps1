[CmdletBinding()]
param(
    [string]$OutputDirectory = '',
    # R5 SDK build tree with src/ and lib/ (tier0, tier1, libdetour, navsharedcommon, libdetours). Or set RESOURCE_SDK_ROOT.
    [string]$SdkRoot = $env:RESOURCE_SDK_ROOT,
    # Optional; found automatically with vswhere when omitted.
    [string]$MsvcRoot = '',
    [string]$WindowsKitsRoot = '',
    [string]$WindowsKitVersion = ''
)
$ErrorActionPreference = 'Stop'
if (-not $OutputDirectory) { $OutputDirectory = Join-Path $PSScriptRoot 'build' }
if (-not $SdkRoot -or -not (Test-Path -LiteralPath (Join-Path $SdkRoot 'src'))) {
    throw 'Pass -SdkRoot <R5 SDK build tree containing src/ and lib/> or set RESOURCE_SDK_ROOT.' }
if (-not $MsvcRoot) {
    $config = Get-Content -Raw -LiteralPath (Join-Path $PSScriptRoot 'build-config.json') | ConvertFrom-Json
    $vswhere = Join-Path ${env:ProgramFiles(x86)} 'Microsoft Visual Studio/Installer/vswhere.exe'
    if (-not (Test-Path -LiteralPath $vswhere)) { throw 'Visual Studio not found; pass -MsvcRoot.' }
    $toolsets = foreach ($vs in (& $vswhere -all -products * -property installationPath)) {
        Get-ChildItem -Directory (Join-Path $vs 'VC/Tools/MSVC') -ErrorAction SilentlyContinue |
            Where-Object { Test-Path -LiteralPath (Join-Path $_.FullName 'bin/Hostx64/x64/cl.exe') } }
    if (-not $toolsets) { throw 'No Visual Studio C++ x64 toolset found; pass -MsvcRoot.' }
    $sorted = $toolsets | Sort-Object { [version]$_.Name }
    $preferred = $sorted | Where-Object { $_.Name -like ($config.MsvcVersionPrefix + '*') } | Select-Object -Last 1
    $MsvcRoot = if ($preferred) { $preferred.FullName } else { ($sorted | Select-Object -Last 1).FullName }
}
Write-Host "MSVC toolset: $MsvcRoot"
if (-not $WindowsKitsRoot) { $WindowsKitsRoot = Join-Path ${env:ProgramFiles(x86)} 'Windows Kits/10' }
if (-not $WindowsKitVersion) {
    $WindowsKitVersion = (Get-ChildItem -Directory (Join-Path $WindowsKitsRoot 'Include') | Where-Object { $_.Name -match '^10\.' } |
        Sort-Object { [version]$_.Name } | Select-Object -Last 1).Name
    if (-not $WindowsKitVersion) { throw 'Windows SDK not found; pass -WindowsKitsRoot and -WindowsKitVersion.' }
}
$output = [IO.Path]::GetFullPath($OutputDirectory)
New-Item -ItemType Directory -Path $output -Force | Out-Null
$compiler = Join-Path $MsvcRoot 'bin/Hostx64/x64/cl.exe'
$source = Join-Path $SdkRoot 'src'
$oldInclude = $env:INCLUDE
$oldLib = $env:LIB
try {
    $env:INCLUDE = @("$MsvcRoot/include", "$WindowsKitsRoot/Include/$WindowsKitVersion/ucrt", "$WindowsKitsRoot/Include/$WindowsKitVersion/shared", "$WindowsKitsRoot/Include/$WindowsKitVersion/um", "$WindowsKitsRoot/Include/$WindowsKitVersion/winrt") -join ';'
    $env:LIB = @("$MsvcRoot/lib/x64", "$WindowsKitsRoot/Lib/$WindowsKitVersion/ucrt/x64", "$WindowsKitsRoot/Lib/$WindowsKitVersion/um/x64") -join ';'
    $defines = @('/DNDEBUG','/DWIN32','/D_WINDOWS','/DCOMPILER_MSVC','/D_CRT_SECURE_NO_WARNINGS','/DFMT_UNICODE=0','/DSPDLOG_COMPILED_LIB','/DSPDLOG_NO_EXCEPTIONS','/DCURL_STATICLIB','/DBOOST_ALL_NO_LIB','/DRAPIDJSON_SSE2','/DPLATFORM_64BITS','/D_CERT','/D_RETAIL','/DSERVER_DLL','/D_DLL_EXT=\".dll\"')
    $headers = @($source, "$source/public", "$source/thirdparty", "$source/thirdparty/boost", "$source/thirdparty/imgui", "$source/thirdparty/recast", "$source/thirdparty/detours/include") | ForEach-Object { "/I$_" }
    $libs = @('tier1','tier0','mathlib','libspdlog','libdetour','navsharedcommon','libdetours') | ForEach-Object { "$SdkRoot/lib/$_/Release/$_.lib" }
    $libs += @('kernel32.lib','user32.lib','advapi32.lib','bcrypt.lib','ws2_32.lib','rpcrt4.lib')
    & $compiler /nologo /W4 /std:c++20 /O2 /EHsc /MT /LD @defines @headers "/FI$source/core/stdafx.h" "/Fo$output/" "/Fe$output/LinkedPatrolNavigation.dll" "$PSScriptRoot/src/plugin.cpp" /link @libs
    if ($LASTEXITCODE -ne 0) { throw 'DLL build failed' }
}
finally { $env:INCLUDE = $oldInclude; $env:LIB = $oldLib }
