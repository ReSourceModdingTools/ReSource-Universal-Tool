# Compile the atlas-port helper using installed reference assemblies and Roslyn.
# This deliberately uses no NuGet restore or network access.
$ErrorActionPreference = 'Stop'
$dotnetRoot = Join-Path $env:ProgramFiles 'dotnet'
$sdk = Get-ChildItem (Join-Path $dotnetRoot 'sdk') -Directory |
    Where-Object { $_.Name -match '^10\.\d+\.\d+$' } |
    Sort-Object { [version]$_.Name } -Descending | Select-Object -First 1
$reference = Get-ChildItem (Join-Path $dotnetRoot 'packs/Microsoft.NETCore.App.Ref') -Directory |
    Where-Object { $_.Name -match '^10\.\d+\.\d+$' } |
    Sort-Object { [version]$_.Name } -Descending | Select-Object -First 1
if (!$sdk -or !$reference) { throw 'Installed .NET 10 SDK and reference assemblies are required.' }
$source = Join-Path $PSScriptRoot 'source'
$output = Join-Path $PSScriptRoot 'bin'
$build = Join-Path $PSScriptRoot 'obj-local-port'
New-Item -ItemType Directory -Path $build -Force | Out-Null
$usings = 'System','System.Collections.Generic','System.IO','System.Linq','System.Net.Http','System.Threading','System.Threading.Tasks'
$usings | ForEach-Object { "global using global::$_;" } | Set-Content (Join-Path $build 'GlobalUsings.cs')
$arguments = @('/deterministic+','/debug-',('/pathmap:"' + $PSScriptRoot + '=/_/RePackage,' + [IO.Path]::GetFullPath((Join-Path $PSScriptRoot '../../../foundation')) + '=/_/foundation"'),'/nostdlib+','/target:exe','/optimize+','/unsafe+','/nullable:enable','/langversion:preview',
    ('/out:"' + (Join-Path $output 'RePackage.Port.dll') + '"'))
$arguments += Get-ChildItem (Join-Path $reference.FullName 'ref/net10.0') -Filter '*.dll' |
    ForEach-Object { '/reference:"' + $_.FullName + '"' }
$arguments += Get-ChildItem $source -Filter '*.cs' | ForEach-Object { '"' + $_.FullName + '"' }
$foundation = [IO.Path]::GetFullPath((Join-Path $PSScriptRoot '../../../foundation'))
$arguments += '"' + (Join-Path $foundation 'SharedCores.cs') + '"'
$arguments += '"' + (Join-Path $build 'GlobalUsings.cs') + '"'
$response = Join-Path $build 'compile.rsp'
$arguments | Set-Content $response
& (Join-Path $dotnetRoot 'dotnet.exe') (Join-Path $sdk.FullName 'Roslyn/bincore/csc.dll') "@$response"
if ($LASTEXITCODE -ne 0) { throw 'Atlas-port helper compilation failed.' }
'{"runtimeOptions":{"tfm":"net10.0","framework":{"name":"Microsoft.NETCore.App","version":"10.0.0"}}}' |
    Set-Content (Join-Path $output 'RePackage.Port.runtimeconfig.json')
