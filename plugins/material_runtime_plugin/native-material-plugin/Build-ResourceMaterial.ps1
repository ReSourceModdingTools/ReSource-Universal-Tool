[CmdletBinding()]
param(
    [Parameter(Mandatory)]
    [string] $OutputDirectory,
    [string] $SdkRoot = $env:RUT_SDK_ROOT,
    [string] $MsvcRoot = '',
    [string] $WindowsKitsRoot = '',
    [string] $WindowsKitVersion = '',
    [string] $StoreDirectory = (Join-Path $PSScriptRoot '..\script-material-bridge'),
    [switch] $ObserveOrdinaryDraws,
    [switch] $MonitorSolidProbe,
    [switch] $TestHost
)
$ErrorActionPreference = 'Stop'
if (-not $SdkRoot) { throw 'Pass -SdkRoot or set RUT_SDK_ROOT to the SDK checkout.' }
# Discover the installed toolchain instead of pinning version folders.
if (-not $MsvcRoot) {
    $vswhere = Join-Path ${env:ProgramFiles(x86)} 'Microsoft Visual Studio\Installer\vswhere.exe'
    if (-not (Test-Path -LiteralPath $vswhere)) { throw 'vswhere.exe not found; pass -MsvcRoot.' }
    $vs = & $vswhere -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 `
        -property installationPath
    if (-not $vs) { throw 'No Visual Studio with x64 C++ tools found; pass -MsvcRoot.' }
    $toolsetFile = Join-Path $vs 'VC\Auxiliary\Build\Microsoft.VCToolsVersion.default.txt'
    $toolset = (Get-Content -LiteralPath $toolsetFile -Raw).Trim()
    $MsvcRoot = Join-Path $vs "VC\Tools\MSVC\$toolset"
}
if (-not $WindowsKitsRoot) {
    $kitsKey = 'HKLM:\SOFTWARE\Microsoft\Windows Kits\Installed Roots'
    $kits = Get-ItemProperty -LiteralPath $kitsKey -Name KitsRoot10 -ErrorAction SilentlyContinue
    $WindowsKitsRoot = if ($kits) { $kits.KitsRoot10 } else { '' }
    if (-not $WindowsKitsRoot) { $WindowsKitsRoot = Join-Path ${env:ProgramFiles(x86)} 'Windows Kits\10' }
}
if (-not $WindowsKitVersion) {
    $WindowsKitVersion = Get-ChildItem -LiteralPath (Join-Path $WindowsKitsRoot 'Include') -Directory |
        Where-Object { Test-Path -LiteralPath (Join-Path $_.FullName 'um') } |
        Sort-Object { try { [version]$_.Name } catch { [version]'0.0' } } -Descending |
        Select-Object -First 1 -ExpandProperty Name
    if (-not $WindowsKitVersion) { throw 'No Windows SDK found; pass -WindowsKitVersion.' }
}

if ($MonitorSolidProbe -and !$ObserveOrdinaryDraws) {
    throw 'MonitorSolidProbe requires ObserveOrdinaryDraws.'
}
$source = Join-Path $SdkRoot 'src'
$compiler = Join-Path $MsvcRoot 'bin\Hostx64\x64\cl.exe'
$output = [IO.Path]::GetFullPath($OutputDirectory)
New-Item -ItemType Directory -Path $output -Force | Out-Null
$includes = @("$MsvcRoot\include", "$WindowsKitsRoot\Include\$WindowsKitVersion\ucrt",
    "$WindowsKitsRoot\Include\$WindowsKitVersion\shared", "$WindowsKitsRoot\Include\$WindowsKitVersion\um",
    "$WindowsKitsRoot\Include\$WindowsKitVersion\winrt")
$libraries = @("$MsvcRoot\lib\x64", "$WindowsKitsRoot\Lib\$WindowsKitVersion\ucrt\x64",
    "$WindowsKitsRoot\Lib\$WindowsKitVersion\um\x64")
$defines = @('/DNDEBUG','/DWIN32','/D_WINDOWS','/DCOMPILER_MSVC','/D_CRT_SECURE_NO_WARNINGS',
    '/DFMT_UNICODE=0','/DSPDLOG_COMPILED_LIB','/DSPDLOG_NO_EXCEPTIONS','/DCURL_STATICLIB',
    '/DBOOST_ALL_NO_LIB','/DRAPIDJSON_SSE2','/DPLATFORM_64BITS','/D_CERT','/D_RETAIL')
$headers = @($source, "$source\public", "$source\thirdparty", "$source\thirdparty\boost",
    "$source\thirdparty\imgui", "$source\thirdparty\recast", $StoreDirectory) |
    ForEach-Object { "/I$_" }
$files = @("$PSScriptRoot\native_material_plugin.cpp", "$PSScriptRoot\script_material_sdk.cpp",
    "$PSScriptRoot\material_catalog.cpp",
    "$StoreDirectory\script_material_values.cpp")
$linkLibraries = @('kernel32.lib', 'bcrypt.lib')
if ($ObserveOrdinaryDraws) {
    $proof = Join-Path $PSScriptRoot '..\runtime-input-proof'
    $probe = Join-Path $proof 'ordinary-live-proof'
    $binding = Join-Path $proof 'lstar-proof'
    $defines += '/DRESOURCE_ORDINARY_OBSERVER'
    if ($MonitorSolidProbe) {
        $defines += '/DRESOURCE_MONITOR_SOLID_PROBE'
    }
    $headers += @("/I$probe", "/I$binding", "/I$source\thirdparty\detours\include")
    $files += @("$probe\ordinary_native_probe.cpp", "$probe\ordinary_draw_adapter.cpp",
        "$probe\ordinary_queue_ownership.cpp", "$binding\lstar_d3d11_binding.cpp",
        "$StoreDirectory\script_proxy_packet.cpp", "$StoreDirectory\material_contract_packets.cpp",
        "$PSScriptRoot\projected_decal_native.cpp")
    $headers += "/I$PSScriptRoot"
    $linkLibraries += @("/LTCG", "$SdkRoot\lib\libdetours\Release\libdetours.lib", 'advapi32.lib', 'd3d11.lib')
}

$oldInclude = $env:INCLUDE
$oldLib = $env:LIB
try {
    $env:INCLUDE = $includes -join ';'
    $env:LIB = $libraries -join ';'
    # /MP compiles the plugin sources in parallel (output is identical to a serial build).
    & $compiler /nologo /MP /W4 /std:c++20 /O2 /EHsc /MT /LD @defines @headers "/FI$source\core\stdafx.h" `
        "/Fo$output/" "/Fe$output\ResourceMaterial.dll" @files `
        /link "/IMPLIB:$output\ResourceMaterial.lib" @linkLibraries
    if ($LASTEXITCODE -ne 0) {
        throw "ResourceMaterial build failed with exit code $LASTEXITCODE."
    }
    # The plugin (and the test host) load the material catalog from <module>.catalog.json.
    $catalog = Join-Path (Split-Path $PSScriptRoot -Parent) "material-catalog.json"
    Copy-Item -LiteralPath $catalog -Destination "$output\ResourceMaterial.catalog.json" -Force
    Copy-Item -LiteralPath $catalog -Destination "$output\test_native_registration.catalog.json" -Force
    Get-FileHash -LiteralPath "$output\ResourceMaterial.dll" -Algorithm SHA256
    if ($TestHost) {
        & $compiler /nologo /W4 /std:c++20 /O2 /EHsc /MT @defines @headers "/FI$source\core\stdafx.h" `
            "/Fo$output\test_native_registration.obj" "/Fe$output\test_native_registration.exe" `
            "$PSScriptRoot\test_native_registration.cpp" "$output\script_material_sdk.obj" `
            "$output\material_catalog.obj" `
            "$output\script_material_values.obj"
        if ($LASTEXITCODE -ne 0) {
            throw "SDK registration fixture build failed with exit code $LASTEXITCODE."
        }
        & "$output\test_native_registration.exe"
        if ($LASTEXITCODE -ne 0) {
            throw "SDK registration fixture failed with exit code $LASTEXITCODE."
        }
    }
}
finally {
    $env:INCLUDE = $oldInclude
    $env:LIB = $oldLib
}
