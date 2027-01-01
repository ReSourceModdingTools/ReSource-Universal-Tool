# Builds the plugin whose folder is named, as its build-profile.json says:
#   powershell -File plugins/build_plugin.ps1 -Plugin plugin_loader [-Tests] [-SdkRoot DIR]
# The DLL goes to the "binaries" folder of its plugin.json, or to -OutputDirectory. -Tests builds and runs the tests of
# the profile instead. Visual Studio and the Windows SDK are discovered, the SDK source comes from RUT_SDK_ROOT.
# Paths in the profile are relative to it, "sdk..." ones to the SDK. The same source gives the same DLL, byte for byte.
[CmdletBinding(PositionalBinding = $false)]
param(
    [Parameter(Mandatory)] [string] $Plugin,
    [string] $OutputDirectory = '',
    [string] $SdkRoot = $env:RUT_SDK_ROOT,
    [string] $MsvcRoot = '',
    [string] $WindowsKitsRoot = '',
    [string] $WindowsKitVersion = '',
    [switch] $Tests,
    # What follows goes to the test programs, such as a game program to check patterns against.
    [Parameter(ValueFromRemainingArguments)] [string[]] $TestArguments = @()
)
$ErrorActionPreference = 'Stop'
$root = Split-Path $PSScriptRoot -Parent
$folder = Join-Path $PSScriptRoot $Plugin
$read = { param($name) Get-Content -LiteralPath (Join-Path $folder $name) -Raw -Encoding UTF8 | ConvertFrom-Json }
$buildProfile = & $read 'build-profile.json'
$under = { param($base, $names) @($names) | Where-Object { $_ } | ForEach-Object { [IO.Path]::GetFullPath((Join-Path $base $_)) } }

if (-not $Tests -and -not $OutputDirectory) {
    $binaries = (& $read 'plugin.json').binaries
    if (-not $binaries) { throw "$Plugin/plugin.json has no `"binaries`". Pass -OutputDirectory." }
    $OutputDirectory = Join-Path $root $binaries
}
if (-not $Tests) {
    if (-not $SdkRoot) { throw 'A plugin needs the SDK source. Pass -SdkRoot or set RUT_SDK_ROOT.' }
    $marker = Join-Path $SdkRoot 'src/pluginsystem/ipluginsystem.h'
    if (-not (Test-Path -LiteralPath $marker)) { throw "Not an SDK source folder, $marker is missing." }
}
if (-not $MsvcRoot) {
    $vswhere = Join-Path ${env:ProgramFiles(x86)} 'Microsoft Visual Studio\Installer\vswhere.exe'
    if (-not (Test-Path -LiteralPath $vswhere)) { throw 'Visual Studio was not found. Pass -MsvcRoot.' }
    $vs = & $vswhere -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 `
        -property installationPath
    if (-not $vs) { throw 'No Visual Studio with x64 C++ tools was found. Pass -MsvcRoot.' }
    $toolsetFile = Join-Path $vs 'VC\Auxiliary\Build\Microsoft.VCToolsVersion.default.txt'
    $MsvcRoot = Join-Path $vs "VC\Tools\MSVC\$((Get-Content -LiteralPath $toolsetFile -Raw).Trim())"
}
if (-not $WindowsKitsRoot) {
    $kits = Get-ItemProperty -LiteralPath 'HKLM:\SOFTWARE\Microsoft\Windows Kits\Installed Roots' -Name KitsRoot10 `
        -ErrorAction SilentlyContinue
    $WindowsKitsRoot = if ($kits) { $kits.KitsRoot10 } else { Join-Path ${env:ProgramFiles(x86)} 'Windows Kits\10' }
}
if (-not $WindowsKitVersion) {
    $WindowsKitVersion = Get-ChildItem -LiteralPath (Join-Path $WindowsKitsRoot 'Include') -Directory |
        Where-Object { Test-Path -LiteralPath (Join-Path $_.FullName 'um') } |
        Sort-Object { try { [version]$_.Name } catch { [version]'0.0' } } -Descending |
        Select-Object -First 1 -ExpandProperty Name
    if (-not $WindowsKitVersion) { throw 'No Windows SDK was found. Pass -WindowsKitVersion.' }
}

$work = Join-Path ([IO.Path]::GetTempPath()) "rut-plugin-$([guid]::NewGuid().ToString('N'))"
New-Item -ItemType Directory -Path $work | Out-Null
$compiler = Join-Path $MsvcRoot 'bin\Hostx64\x64\cl.exe'
$common = @('/nologo', '/MP', '/W4', '/O2', '/EHsc', '/MT', '/utf-8', '/Brepro', "/std:$($buildProfile.standard)")
# Keeps local source paths out of the DLL.
$common += @($root, $SdkRoot) | Where-Object { $_ } | ForEach-Object { "/d1trimfile:$([IO.Path]::GetFullPath($_).TrimEnd('\', '/'))\" }

function Invoke-Compiler([string] $result, [string[]] $compile, [string[]] $link) {
    $objects = Join-Path $work ([IO.Path]::GetFileNameWithoutExtension($result))
    New-Item -ItemType Directory -Path $objects -Force | Out-Null
    # In a file, because PowerShell cannot pass an argument with a space and a \ at its end.
    $response = Join-Path $objects 'compile.rsp'
    $lines = $common + @("/Fo$objects\", "/Fe$result") + $compile | Where-Object { $_ } |
        ForEach-Object { '"' + ($_ -replace '\\$', '\\') + '"' }
    [IO.File]::WriteAllLines($response, [string[]] $lines, [Text.Encoding]::Unicode)
    $linking = @('/Brepro', "/IMPLIB:$objects\import.lib") + @($link | Where-Object { $_ })
    & $compiler "@$response" /link @linking | Out-Host
    if ($LASTEXITCODE -ne 0) { throw "The compiler stopped with code $LASTEXITCODE." }
}

$oldInclude = $env:INCLUDE
$oldLib = $env:LIB
try {
    $include = Join-Path $WindowsKitsRoot "Include\$WindowsKitVersion"
    $lib = Join-Path $WindowsKitsRoot "Lib\$WindowsKitVersion"
    $env:INCLUDE = "$MsvcRoot\include;$include\ucrt;$include\shared;$include\um;$include\winrt"
    $env:LIB = "$MsvcRoot\lib\x64;$lib\ucrt\x64;$lib\um\x64"
    $shared = @($buildProfile.defines | Where-Object { $_ } | ForEach-Object { "/D$_" })
    $shared += @($buildProfile.compileOptions | Where-Object { $_ })
    $shared += & $under $folder $buildProfile.includes | ForEach-Object { "/I$_" }
    if ($Tests) {
        # A test needs no SDK, except for what its "sdkIncludes" and "sdkLibraries" name. The program gets its "fixture", a small DLL, or an empty "folder".
        if (-not $buildProfile.tests) { throw "$Plugin has no tests in its build-profile.json." }
        foreach ($test in $buildProfile.tests) {
            $given = @()
            if ($test.folder) {
                $given = @(Join-Path $work "$($test.name)_folder")
                New-Item -ItemType Directory -Path $given[0] | Out-Null
            }
            if ($test.fixture) {
                $given = @(Join-Path $work "$($test.name)_fixture.dll")
                Invoke-Compiler $given[0] ($shared + '/LD' + @(& $under $folder $test.fixture))
            }
            $program = Join-Path $work "$($test.name).exe"
            $includes = @(& $under $folder $test.includes | ForEach-Object { "/I$_" })
            if ($test.sdkIncludes -and -not $SdkRoot) { throw "$($test.name) needs the SDK source. Pass -SdkRoot or set RUT_SDK_ROOT." }
            $includes += @(& $under $SdkRoot $test.sdkIncludes | ForEach-Object { "/external:I$_" }) + '/external:W0'
            $libraries = @(& $under $SdkRoot $test.sdkLibraries) + @($test.libraries)
            Invoke-Compiler $program ($shared + $includes + @(& $under $folder $test.sources)) $libraries
            & $program @given @TestArguments | Out-Host
            if ($LASTEXITCODE -ne 0) { throw "$($test.name) failed with code $LASTEXITCODE." }
        }
    }
    else {
        $libraries = @(& $under $SdkRoot $buildProfile.sdkLibraries)
        $missing = @($libraries | Where-Object { -not (Test-Path -LiteralPath $_) })
        if ($missing) { throw "Build the SDK first, these libraries are missing: $($missing -join ', ')" }
        $arguments = $shared + '/LD'
        $arguments += & $under $SdkRoot $buildProfile.sdkIncludes | ForEach-Object { "/external:I$_" }
        $arguments += & $under $SdkRoot $buildProfile.sdkForceIncludes | ForEach-Object { "/FI$_" }
        $arguments += '/external:W0'
        $arguments += & $under $folder $buildProfile.sources
        $built = Join-Path $work "$($buildProfile.name).dll"
        Invoke-Compiler $built $arguments (@($buildProfile.linkOptions) + $libraries + @($buildProfile.libraries))
        New-Item -ItemType Directory -Path $OutputDirectory -Force | Out-Null
        $result = Join-Path $OutputDirectory "$($buildProfile.name).dll"
        Copy-Item -LiteralPath $built -Destination $result -Force
        Write-Output "$((Get-FileHash -LiteralPath $result -Algorithm SHA256).Hash.ToLower()) $([IO.Path]::GetFullPath($result))"
    }
}
finally {
    $env:INCLUDE = $oldInclude
    $env:LIB = $oldLib
    Remove-Item -LiteralPath $work -Recurse -Force -ErrorAction SilentlyContinue
}
