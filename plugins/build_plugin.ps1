# Builds the plugin whose folder is named, as its build-profile.json says:
#   powershell -File plugins/build_plugin.ps1 -Plugin plugin_loader [-Tests] [-SdkRoot DIR]
# The DLL goes to the "binaries" folder of its plugin.json, or to -OutputDirectory. -Tests builds and runs the tests of
# the profile instead. Visual Studio and the Windows SDK are discovered, the SDK source comes from RUT_SDK_ROOT.
# Paths in the profile are relative to it, "sdk..." ones to the SDK. The same source gives the same DLL, byte for byte.
# A plugin.json with "parts" is a pack: the plugins it names, in that order, in 1 DLL (foundation/plugin_pack.hpp).
# Each keeps its own folder, sources and build-profile.json, and builds on its own as well.
# Every DLL says from which sources it was built, plugins/plugin_sources.py compares that with the sources here.
[CmdletBinding(PositionalBinding = $false)]
param(
    [Parameter(Mandatory)] [string] $Plugin,
    [string] $OutputDirectory = '',
    [string] $SdkRoot = $env:RUT_SDK_ROOT,
    [string] $MsvcRoot = '',
    [string] $WindowsKitsRoot = '',
    [string] $WindowsKitVersion = '',
    [switch] $Tests,
    # With -Tests: only the test of this name.
    [string] $OnlyTest = '',
    # Also leaves the object files there, 1 folder per part. tests/plugin_pack_tests.py looks for clashes between them.
    [string] $ObjectsDirectory = '',
    # Where everything in between goes, in a folder of its own that is deleted at the end.
    [string] $WorkDirectory = [IO.Path]::GetTempPath(),
    [string] $Python = 'python',
    # Compiles a pack without linking it, to find errors or to get the object files.
    [switch] $CompileOnly,
    # What follows goes to the test programs, such as a game program to check patterns against.
    [Parameter(ValueFromRemainingArguments)] [string[]] $TestArguments = @()
)
$ErrorActionPreference = 'Stop'
$root = Split-Path $PSScriptRoot -Parent
$folder = Join-Path $PSScriptRoot $Plugin
$json = { param($path) Get-Content -LiteralPath $path -Raw -Encoding UTF8 | ConvertFrom-Json }
$read = { param($name) & $json (Join-Path $folder $name) }
$info = if (Test-Path -LiteralPath (Join-Path $folder 'plugin.json')) { & $read 'plugin.json' }
$packed = @($info.parts | Where-Object { $_ })
$packRules = & $json (Join-Path $root 'foundation/plugin-pack.json')
$buildProfile = if ($packed) { $packRules } else { & $read 'build-profile.json' }
if ($CompileOnly -and -not $packed) { throw "-CompileOnly is for packs, $Plugin is a single plugin." }
if ($packed -and $Tests) { throw "$Plugin is a pack. Run the tests of its parts, and tests/plugin_pack_tests.py for the pack." }
$under = { param($base, $names) @($names) | Where-Object { $_ } | ForEach-Object { [IO.Path]::GetFullPath((Join-Path $base $_)) } }

if (-not $Tests -and -not $OutputDirectory) {
    $binaries = $info.binaries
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

$work = Join-Path ([IO.Path]::GetFullPath($WorkDirectory)) "rut-plugin-$([guid]::NewGuid().ToString('N'))"
New-Item -ItemType Directory -Path $work | Out-Null
$compiler = Join-Path $MsvcRoot 'bin\Hostx64\x64\cl.exe'
$common = @('/nologo', '/MP', '/W4', '/O2', '/EHsc', '/MT', '/utf-8', '/Brepro')
# Keeps local source paths out of the DLL.
$common += @($root, $SdkRoot) | Where-Object { $_ } | ForEach-Object { "/d1trimfile:$([IO.Path]::GetFullPath($_).TrimEnd('\', '/'))\" }

function Write-Response([string] $objects, [string[]] $lines) {
    # In a file, because PowerShell cannot pass an argument with a space and a \ at its end.
    New-Item -ItemType Directory -Path $objects -Force | Out-Null
    $response = Join-Path $objects 'compile.rsp'
    [IO.File]::WriteAllLines($response, [string[]] @($lines | Where-Object { $_ } |
        ForEach-Object { '"' + ($_ -replace '\\$', '\\') + '"' }), [Text.Encoding]::Unicode)
    $response
}

# Every setting of a profile that the compiler needs, without the sources.
function Get-CompileArguments($from, [string] $base) {
    "/std:$($from.standard)"
    $from.defines | Where-Object { $_ } | ForEach-Object { "/D$_" }
    $from.compileOptions | Where-Object { $_ }
    & $under $base $from.includes | ForEach-Object { "/I$_" }
    & $under $SdkRoot $from.sdkIncludes | ForEach-Object { "/external:I$_" }
    # The plugin's own headers come first, so they can declare what the SDK headers leave out.
    & $under $base $from.forceIncludes | ForEach-Object { "/FI$_" }
    & $under $SdkRoot $from.sdkForceIncludes | ForEach-Object { "/FI$_" }
    '/external:W0'
}

function Get-SdkLibraries($from) {
    $names = @(& $under $SdkRoot $from.sdkLibraries)
    # Lists the profile takes from the SDK's own plugin target, so they always fit the checkout in use.
    foreach ($list in @($from.libraryLists | Where-Object { $_ })) {
        $text = (Get-Content -LiteralPath (Join-Path $SdkRoot $list.file) -Raw) -replace '(?m)#.*$', ''
        $block = [regex]::Match($text, 'target_link_libraries\s*\(\s*\S+\s+(?:PRIVATE|PUBLIC)?([^)]*)\)').Groups[1].Value
        $found = @([regex]::Matches($block, '"([^"]+)"') | ForEach-Object { $_.Groups[1].Value })
        if (-not $found) { throw "$($list.file) does not say which libraries a plugin links." }
        $names += $found | ForEach-Object {
            if ($_ -like '*.lib') { $_ } else { [IO.Path]::GetFullPath((Join-Path $SdkRoot ($list.path -replace '\{name\}', $_))) }
        }
    }
    $missing = @($names | Where-Object { [IO.Path]::IsPathRooted($_) -and -not (Test-Path -LiteralPath $_) })
    if ($missing) { throw "Build the SDK first, these libraries are missing: $($missing -join ', ')" }
    $names
}

# Compiles the sources of 1 part, without linking, and gives the object files in the order of the sources.
function Invoke-PartCompiler([string] $name, [string[]] $arguments, [string[]] $sources) {
    $objects = Join-Path $work $name
    $names = @($sources | ForEach-Object { Join-Path $objects ([IO.Path]::GetFileNameWithoutExtension($_) + '.obj') })
    $twice = @($names | Group-Object | Where-Object Count -gt 1)
    if ($twice) { throw "$name has 2 sources with the same file name: $($twice.Name -join ', ')" }
    $response = Write-Response $objects ($common + @('/c', "/Fo$objects\") + $arguments + $sources)
    & $compiler "@$response" | Out-Host
    if ($LASTEXITCODE -ne 0) { throw "The compiler stopped with code $LASTEXITCODE in $name." }
    $names
}

# The source that holds the mark of the DLL, and the option that keeps the linker from leaving it out.
$markOption = '/INCLUDE:rut_plugin_sources'
function New-MarkSource {
    $mark = & $Python -B (Join-Path $PSScriptRoot 'plugin_sources.py') --mark $Plugin
    if ($LASTEXITCODE -ne 0 -or "$mark" -notmatch '^[0-9a-f]{64}$') { throw "The sources of $Plugin have no mark: $mark" }
    $path = Join-Path $work 'rut_plugin_sources.cpp'
    [IO.File]::WriteAllText($path, "extern `"C`" extern const char rut_plugin_sources[] = `"RUT-PLUGIN-SOURCES:$mark`";`n")
    $path
}

function Build-Pack([string] $result) {
    $inFolder = { param($path, $names) @($names | Where-Object { $path.StartsWith([IO.Path]::GetFullPath((Join-Path $root $_)) + '\') }).Count }
    $perPart = @(& $under $root $packRules.perPart)
    $hostSources = @(& $under $root $packRules.host)
    $hooks = @($packRules.hooks.PSObject.Properties | ForEach-Object { "/D$($_.Name)=$($_.Value)" })
    $objects = @(); $libraries = @(); $options = @(); $rows = @(); $declared = @()
    $shared = [Collections.Generic.List[string]]::new()
    foreach ($part in $packed) {
        $base = Join-Path $PSScriptRoot $part.plugin
        $own = & $json (Join-Path $base 'build-profile.json')
        $id = 'part_' + ($part.plugin -replace '[^A-Za-z0-9]', '_')
        $sources = @()
        foreach ($source in @(& $under $base $own.sources) + @(& $under $SdkRoot $own.sdkSources)) {
            if ($hostSources -contains $source) { continue }
            if ((& $inFolder $source $packRules.shared) -and $perPart -notcontains $source) {
                if (-not $shared.Contains($source)) { $shared.Add($source) }
            }
            else { $sources += $source }
        }
        $renames = @($packRules.renamePerPart | ForEach-Object { "/D$_=$($id)_$_" })
        $arguments = @(Get-CompileArguments $own $base) + $hooks + $renames +
            @("/DRUT_PART=$id", "/DRUT_PART_FILE=L\`"$($own.name).dll\`"")
        $objects += Invoke-PartCompiler $id $arguments $sources
        $libraries += @(Get-SdkLibraries $own) + @($own.libraries)
        $options += @($own.linkOptions)
        $declared += "extern `"C`" bool $($id)_PluginInstance_OnLoad(const char *, const char *);"
        $declared += "extern `"C`" bool $($id)_PluginInstance_OnUnload();"
        $unless = if ($part.unlessHook) { "`"$($part.unlessHook)`"" } else { 'nullptr' }
        $on = if ($part.on -eq $false) { 'false' } else { 'true' }
        $rows += "    {L`"$($own.name).dll`", $on, $unless, $($id)_PluginInstance_OnLoad, $($id)_PluginInstance_OnUnload},"
    }
    $table = Join-Path $work 'pack_table.cpp'
    [IO.File]::WriteAllLines($table, [string[]] (@('#include "foundation/plugin_pack.hpp"') + $declared + @(
        'namespace resource', '{', "const char *const kPackName = `"$($info.packName)`";",
        'const PackPart kPackParts[] = {') + $rows + @('};', "const std::size_t kPackPartCount = $($packed.Count);", '}')))
    $base = @("/std:$($packRules.standard)", "/I$root", '/external:W0') + @($packRules.hostDefines | ForEach-Object { "/D$_" }) +
        @(& $under $SdkRoot $packRules.hostSdkIncludes | ForEach-Object { "/external:I$_" })
    $objects += Invoke-PartCompiler 'pack_host' $base ($hostSources + $table + (New-MarkSource))
    if ($shared.Count) { $objects += Invoke-PartCompiler 'pack_shared' ($base + $hooks) $shared }
    if ($CompileOnly) { return }
    $libraries += @(& $under $SdkRoot $packRules.hostSdkLibraries) + @($packRules.hostLibraries)
    $lines = @('/NOLOGO', '/DLL', '/Brepro', "/OUT:$result", "/IMPLIB:$work\import.lib", $markOption) + $options + $objects + $libraries
    $response = Write-Response (Join-Path $work 'link') @($lines | Where-Object { $_ } | Select-Object -Unique)
    & (Join-Path (Split-Path $compiler) 'link.exe') "@$response" | Out-Host
    if ($LASTEXITCODE -ne 0) { throw "The linker stopped with code $LASTEXITCODE." }
}

function Invoke-Compiler([string] $result, [string[]] $compile, [string[]] $link) {
    $objects = Join-Path $work ([IO.Path]::GetFileNameWithoutExtension($result))
    $response = Write-Response $objects ($common + @("/Fo$objects\", "/Fe$result") + $compile)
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
    if ($Tests) {
        $shared = @("/std:$($buildProfile.standard)") + @($buildProfile.defines | Where-Object { $_ } | ForEach-Object { "/D$_" })
        $shared += @($buildProfile.compileOptions | Where-Object { $_ })
        $shared += & $under $folder $buildProfile.includes | ForEach-Object { "/I$_" }
        # A test needs no SDK, except for what its "sdkIncludes" and "sdkLibraries" name. The program gets its "fixture", a small DLL, or an empty "folder".
        if (-not $buildProfile.tests) { throw "$Plugin has no tests in its build-profile.json." }
        foreach ($test in @($buildProfile.tests | Where-Object { -not $OnlyTest -or $_.name -eq $OnlyTest })) {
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
        $name = if ($packed) { @($info.files)[0] } else { "$($buildProfile.name).dll" }
        $built = Join-Path $work $name
        if ($packed) { Build-Pack $built }
        else {
            $sources = @(& $under $folder $buildProfile.sources) + @(& $under $SdkRoot $buildProfile.sdkSources) + (New-MarkSource)
            Invoke-Compiler $built (@(Get-CompileArguments $buildProfile $folder) + '/LD' + $sources) `
                (@($markOption) + @($buildProfile.linkOptions) + @(Get-SdkLibraries $buildProfile) + @($buildProfile.libraries))
        }
        if ($ObjectsDirectory) {
            New-Item -ItemType Directory -Path $ObjectsDirectory -Force | Out-Null
            Get-ChildItem -LiteralPath $work -Directory | Copy-Item -Destination $ObjectsDirectory -Recurse -Force
        }
        if (-not $CompileOnly) {
            New-Item -ItemType Directory -Path $OutputDirectory -Force | Out-Null
            $result = Join-Path $OutputDirectory $name
            Copy-Item -LiteralPath $built -Destination $result -Force
            Write-Output "$((Get-FileHash -LiteralPath $result -Algorithm SHA256).Hash.ToLower()) $([IO.Path]::GetFullPath($result))"
        }
    }
}
finally {
    $env:INCLUDE = $oldInclude
    $env:LIB = $oldLib
    # Not with Remove-Item: it also lists the parent, which a user may not do in the Windows folder for temporary files.
    if ([IO.Directory]::Exists($work)) { [IO.Directory]::Delete($work, $true) }
}
