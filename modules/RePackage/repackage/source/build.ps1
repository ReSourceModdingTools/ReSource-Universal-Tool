[CmdletBinding()]
param([string]$Output = (Join-Path $PSScriptRoot 'publish'))

$ErrorActionPreference = 'Stop'
$outputPath = $ExecutionContext.SessionState.Path.GetUnresolvedProviderPathFromPSPath($Output)
$project = Join-Path $PSScriptRoot 'RePackage.csproj'
$nuget = Join-Path $PSScriptRoot 'NuGet.Config'
& dotnet msbuild $project -restore -t:Publish -p:Configuration=Release -p:RuntimeIdentifier=win-x64 `
    -p:SelfContained=false -p:PublishSelfContained=false -p:PublishSingleFile=true `
    -p:EnableSingleFileAnalyzer=false -p:EnableRuntimePackDownload=false `
    -p:PublishReadyToRun=false -p:PublishTrimmed=false -p:DebugType=None -p:Deterministic=true "-p:PathMap=$PSScriptRoot=/_/RePackage" `
    "-p:RestoreConfigFile=$nuget" "-p:PublishDir=$outputPath"
if ($LASTEXITCODE -ne 0) { throw "RePackage build failed (exit $LASTEXITCODE)." }
