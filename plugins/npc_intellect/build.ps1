# Builds this plugin, or with -Tests its tests, through the one build script of all plugins (plugins/build_plugin.ps1).
param(
    [string] $OutputDirectory = (Join-Path $PSScriptRoot 'bin'),
    [string] $SdkRoot = $env:RUT_SDK_ROOT,
    [switch] $Tests
)
$build = @{ Plugin = Split-Path $PSScriptRoot -Leaf; SdkRoot = $SdkRoot }
if ($Tests) { $build.Tests = $true } else { $build.OutputDirectory = $OutputDirectory }
& (Join-Path (Split-Path $PSScriptRoot -Parent) 'build_plugin.ps1') @build
