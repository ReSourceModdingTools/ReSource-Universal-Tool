# Builds the plugin described by build-profile.json next to this script. The toolchain is discovered, never pinned.
# With -Tests it builds the tests of the profile instead. They use only the engine-free sources and need no SDK.
param(
    [string] $OutputDirectory = (Join-Path $PSScriptRoot 'bin'),
    [string] $SdkRoot = $env:RUT_SDK_ROOT,
    [string] $MsvcRoot = '',
    [string] $WindowsKitsRoot = '',
    [string] $WindowsKitVersion = '',
    # More include folders, searched after the ones of the profile. Used when the plugin is built outside the repo.
    [string[]] $Include = @(),
    # How many compiler processes run at once. 0 leaves it to the compiler, which uses every core.
    [int] $Jobs = 0,
    [switch] $Tests,
    # Compiles every source and stops there: object files only, nothing is linked.
    [switch] $CompileOnly
)
$ErrorActionPreference = 'Stop'
$buildProfile = Get-Content -LiteralPath (Join-Path $PSScriptRoot 'build-profile.json') -Raw -Encoding UTF8 | ConvertFrom-Json

if ($buildProfile.sdk -and -not $Tests) {
    if (-not $SdkRoot) { throw 'This plugin needs the SDK source. Pass -SdkRoot or set RUT_SDK_ROOT.' }
    $marker = Join-Path $SdkRoot $buildProfile.sdkMarker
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

$output = [IO.Path]::GetFullPath($OutputDirectory)
$objects = Join-Path $output $(if ($Tests) { 'obj-tests' } else { 'obj' })
New-Item -ItemType Directory -Path $objects -Force | Out-Null

$arguments = @('/nologo', $(if ($Jobs -gt 0) { "/MP$Jobs" } else { '/MP' }), '/W4', '/O2', '/EHsc', '/MT', "/std:$($buildProfile.standard)")
$arguments += @($buildProfile.defines) | Where-Object { $_ } | ForEach-Object { "/D$_" }
# Folders of this repository, relative to this script.
$arguments += @($buildProfile.includes) | Where-Object { $_ } | ForEach-Object { "/I$(Join-Path $PSScriptRoot $_)" }
$arguments += @($Include) | Where-Object { $_ } | ForEach-Object { "/I$_" }
if ($Tests) {
    $result = Join-Path $objects "$($buildProfile.tests.name).exe"
    $arguments += @("/Fo$objects/", "/Fe$result")
    $arguments += @($buildProfile.tests.sources) | ForEach-Object { Join-Path $PSScriptRoot $_ }
}
else {
    # Libraries the profile takes from the SDK's own plugin target, so they always fit the checkout in use.
    $libraries = @($buildProfile.libraries | Where-Object { $_ })
    foreach ($list in @($buildProfile.libraryLists | Where-Object { $_ })) {
        $text = Get-Content -LiteralPath (Join-Path $SdkRoot $list.file) -Raw
        $text = $text -replace '(?m)#.*$', ''
        $block = [regex]::Match($text, 'target_link_libraries\s*\(\s*\S+\s+(?:PRIVATE|PUBLIC)?([^)]*)\)').Groups[1].Value
        $names = @([regex]::Matches($block, '"([^"]+)"') | ForEach-Object { $_.Groups[1].Value })
        if (-not $names) { throw "$($list.file) does not say which libraries a plugin links." }
        $libraries += $names | ForEach-Object {
            if ($_ -like '*.lib') { $_ } else { Join-Path $SdkRoot ($list.path -replace '\{name\}', $_) }
        }
    }
    $libraries += @($buildProfile.sdkLibraries | Where-Object { $_ }) | ForEach-Object { Join-Path $SdkRoot $_ }
    $libraries = $libraries | Select-Object -Unique
    $missing = @($libraries | Where-Object { [IO.Path]::IsPathRooted($_) -and -not (Test-Path -LiteralPath $_) })
    if ($missing) { throw "Build the SDK first, these libraries are missing: $($missing -join ', ')" }

    $result = Join-Path $output "$($buildProfile.name).dll"
    $arguments += '/LD'
    $arguments += @($buildProfile.sdkIncludes) | Where-Object { $_ } | ForEach-Object { "/I$(Join-Path $SdkRoot $_)" }
    # The plugin's own headers come first, so they can declare what the SDK headers leave out.
    $arguments += @($buildProfile.forceIncludes) | Where-Object { $_ } | ForEach-Object { "/FI$(Join-Path $PSScriptRoot $_)" }
    $arguments += @($buildProfile.sdkForceIncludes) | Where-Object { $_ } | ForEach-Object { "/FI$(Join-Path $SdkRoot $_)" }
    $arguments += @("/Fo$objects/", "/Fe$result")
    $arguments += @($buildProfile.sources) | ForEach-Object { Join-Path $PSScriptRoot $_ }
    $arguments += @('/link', "/IMPLIB:$objects\$($buildProfile.name).lib")
    $arguments += @($buildProfile.linkOptions | Where-Object { $_ }) + $libraries
}

if ($CompileOnly) {
    $link = [Array]::IndexOf($arguments, '/link')
    if ($link -ge 0) { $arguments = $arguments[0..($link - 1)] }
    $arguments = @('/c') + @($arguments | Where-Object { $_ -notlike '/Fe*' -and $_ -ne '/LD' })
}

$oldInclude = $env:INCLUDE
$oldLib = $env:LIB
try {
    $include = Join-Path $WindowsKitsRoot "Include\$WindowsKitVersion"
    $lib = Join-Path $WindowsKitsRoot "Lib\$WindowsKitVersion"
    $env:INCLUDE = "$MsvcRoot\include;$include\ucrt;$include\shared;$include\um;$include\winrt"
    $env:LIB = "$MsvcRoot\lib\x64;$lib\ucrt\x64;$lib\um\x64"
    & (Join-Path $MsvcRoot 'bin\Hostx64\x64\cl.exe') @arguments
    if ($LASTEXITCODE -ne 0) { throw "The compiler stopped with code $LASTEXITCODE." }
}
finally {
    $env:INCLUDE = $oldInclude
    $env:LIB = $oldLib
}
Write-Output $result
