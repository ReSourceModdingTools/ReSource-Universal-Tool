[CmdletBinding()]
param(
    [string]$OutputDirectory = '',
    # R5 SDK build tree with src/ and lib/ (tier0, tier1, libdetours). Or set RESOURCE_SDK_ROOT.
    [string]$SdkRoot = $env:RESOURCE_SDK_ROOT,
    # Optional; found automatically with vswhere when omitted.
    [string]$MsvcRoot = '',
    [string]$WindowsKitsRoot = '',
    [string]$WindowsKitVersion = ''
)
$ErrorActionPreference = 'Stop'
if (-not $OutputDirectory) { $OutputDirectory = Join-Path $PSScriptRoot 'build' }  # PS 5.1: $PSScriptRoot is empty in param defaults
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
@{schema='resource-runtime-tests-v1'; offline_tests_passed=$false; state='building'} |
    ConvertTo-Json | Set-Content -LiteralPath "$output/test-results.json" -Encoding utf8
$compiler = Join-Path $MsvcRoot 'bin/Hostx64/x64/cl.exe'
$source = Join-Path $SdkRoot 'src'
$oldInclude = $env:INCLUDE
$oldLib = $env:LIB
try {
    $env:INCLUDE = @("$MsvcRoot/include", "$WindowsKitsRoot/Include/$WindowsKitVersion/ucrt", "$WindowsKitsRoot/Include/$WindowsKitVersion/shared", "$WindowsKitsRoot/Include/$WindowsKitVersion/um", "$WindowsKitsRoot/Include/$WindowsKitVersion/winrt") -join ';'
    $env:LIB = @("$MsvcRoot/lib/x64", "$WindowsKitsRoot/Lib/$WindowsKitVersion/ucrt/x64", "$WindowsKitsRoot/Lib/$WindowsKitVersion/um/x64") -join ';'
    python -B "$PSScriptRoot/generate_schema.py" "$PSScriptRoot/schema.json" "$PSScriptRoot/scripts/vscripts/sh_resource_runtime_schema.gnut"
    if ($LASTEXITCODE -ne 0) { throw 'Schema generation failed' }
    $defines = @('/DNDEBUG','/DWIN32','/D_WINDOWS','/DCOMPILER_MSVC','/D_CRT_SECURE_NO_WARNINGS','/DFMT_UNICODE=0','/DSPDLOG_COMPILED_LIB','/DSPDLOG_NO_EXCEPTIONS','/DCURL_STATICLIB','/DBOOST_ALL_NO_LIB','/DRAPIDJSON_SSE2','/DPLATFORM_64BITS','/D_CERT','/D_RETAIL')
    $headers = @($source, "$source/public", "$source/thirdparty", "$source/thirdparty/boost", "$source/thirdparty/imgui", "$source/thirdparty/recast", "$PSScriptRoot/src") | ForEach-Object { "/I$_" }
    $headers += "/I$source/thirdparty/detours/include"
    $nativeLibraries = @("$SdkRoot/lib/tier1/Release/tier1.lib", "$SdkRoot/lib/tier0/Release/tier0.lib", "$SdkRoot/lib/libdetours/Release/libdetours.lib", 'kernel32.lib', 'bcrypt.lib', 'advapi32.lib', 'ws2_32.lib')
    & $compiler /nologo /W4 /std:c++20 /O2 /EHsc /MT /LD @defines @headers "/FI$source/core/stdafx.h" "/Fo$output/" "/Fe$output/ResourceRuntime.dll" "$PSScriptRoot/src/plugin.cpp" "$PSScriptRoot/src/sdk_adapter.cpp" "$PSScriptRoot/src/native_channel.cpp" /link /LTCG @nativeLibraries
    if ($LASTEXITCODE -ne 0) { throw 'DLL build failed' }
    & $compiler /nologo /W4 /std:c++20 /O2 /EHsc /MT "/I$PSScriptRoot/src" "/Fo$output/test_registry.obj" "/Fe$output/test_registry.exe" "$PSScriptRoot/tests/test_registry.cpp"
    if ($LASTEXITCODE -ne 0) { throw 'Registry test build failed' }
    & "$output/test_registry.exe"
    if ($LASTEXITCODE -ne 0) { throw 'Registry tests failed' }
    & $compiler /nologo /W4 /std:c++20 /O2 /EHsc /MT "/I$PSScriptRoot/src" "/Fo$output/test_replication.obj" "/Fe$output/test_replication.exe" "$PSScriptRoot/tests/test_replication.cpp"
    if ($LASTEXITCODE -ne 0) { throw 'Native replication test build failed' }
    & "$output/test_replication.exe"
    if ($LASTEXITCODE -ne 0) { throw 'Native replication tests failed' }
    & $compiler /nologo /W4 /std:c++20 /O2 /EHsc /MT @defines @headers "/FI$source/core/stdafx.h" "/Fo$output/test_sdk.obj" "/Fe$output/test_sdk.exe" "$PSScriptRoot/tests/test_sdk.cpp" "$output/sdk_adapter.obj" "$output/native_channel.obj" /link /LTCG @nativeLibraries
    if ($LASTEXITCODE -ne 0) { throw 'SDK fixture build failed' }
    & "$output/test_sdk.exe"
    if ($LASTEXITCODE -ne 0) { throw 'SDK fixture failed' }
    & $compiler /nologo /W4 /std:c++20 /O2 /EHsc /MT /DRESOURCE_CHANNEL_TEST_FIXTURE @defines @headers "/FI$source/core/stdafx.h" "/Fo$output/" "/Fe$output/test_native_wire.exe" "$PSScriptRoot/tests/test_native_wire.cpp" "$PSScriptRoot/src/native_channel.cpp" /link /LTCG @nativeLibraries
    if ($LASTEXITCODE -ne 0) { throw 'Native wire fixture build failed' }
    & "$output/test_native_wire.exe"
    if ($LASTEXITCODE -ne 0) { throw 'Native wire fixture failed' }
    python -B "$PSScriptRoot/verify_runtime.py" ([IO.Path]::GetDirectoryName([IO.Path]::GetFullPath($SdkRoot))) "$output/runtime-profile.json"
    if ($LASTEXITCODE -ne 0) { throw 'Runtime file-profile verification failed' }
    python -B -m unittest discover -s "$PSScriptRoot/tests" -p 'test_*.py'
    if ($LASTEXITCODE -ne 0) { throw 'Schema generator tests failed' }
    $stamp = [DateTime]::UtcNow.ToString('o')
    $payload = @('mod.vdf','scripts/vscripts/scripts.rson','scripts/vscripts/sh_resource_runtime.gnut','scripts/vscripts/sh_resource_runtime_schema.gnut')
    $files = @(@{path='build/ResourceRuntime.dll'; sha256=(Get-FileHash -LiteralPath "$output/ResourceRuntime.dll" -Algorithm SHA256).Hash})
    foreach ($relative in $payload) {
        $files += @{path=$relative; sha256=(Get-FileHash -LiteralPath (Join-Path $PSScriptRoot $relative) -Algorithm SHA256).Hash}
    }
    $sources = @()
    foreach ($directory in @('src','include','tests')) {
        foreach ($file in Get-ChildItem -LiteralPath (Join-Path $PSScriptRoot $directory) -File -Recurse) {
            if ($file.FullName -match '__pycache__') { continue }
            $sources += @{path=$file.FullName.Substring(([IO.Path]::GetFullPath($PSScriptRoot).TrimEnd([char]92) + [char]92).Length).Replace([char]92,[char]47); sha256=(Get-FileHash -LiteralPath $file.FullName -Algorithm SHA256).Hash}
        }
    }
    foreach ($relative in @('Build.ps1','Install.ps1','generate_schema.py','verify_runtime.py','schema.json')) {
        $sources += @{path=$relative; sha256=(Get-FileHash -LiteralPath (Join-Path $PSScriptRoot $relative) -Algorithm SHA256).Hash}
    }
    @{schema='resource-runtime-delivery-v1'; version='0.2.0'; built_utc=$stamp; files=$files; sources=$sources} |
        ConvertTo-Json -Depth 6 | Set-Content -LiteralPath "$output/delivery.json" -Encoding utf8
    # Installer fixture expects the default delivery layout; never touches a real game.
    if ($output -eq [IO.Path]::GetFullPath((Join-Path $PSScriptRoot 'build'))) {
        & "$PSScriptRoot/tests/test_install.ps1"
        $installerTest = 'passed'
    } else { $installerTest = 'not-run-custom-output' }
    @{schema='resource-runtime-tests-v1'; completed_utc=$stamp; offline_tests_passed=$true; registry_event_tests='passed'; native_replication_tests='passed'; native_sdk_bit_buffer_tests='passed'; sdk_mock_tests='passed'; python_generator_tests='passed'; file_profile_test='passed'; backend='valkyrie-native-channel'; stock_netvar_slots_used=0; installer_fixture=$installerTest; squirrel_vm_compile_tested=$false; multiplayer_replication_tested=$false; runtime_connection_hook_tested=$false; game_launched=$false} |
        ConvertTo-Json | Set-Content -LiteralPath "$output/test-results.json" -Encoding utf8
    Get-FileHash -LiteralPath "$output/ResourceRuntime.dll" -Algorithm SHA256
}
finally { $env:INCLUDE = $oldInclude; $env:LIB = $oldLib }
