[CmdletBinding()]
param([Parameter(Mandatory)][string]$GameRoot)
$ErrorActionPreference = 'Stop'
$game = [IO.Path]::GetFullPath($GameRoot).TrimEnd([char[]]@([char]92,[char]47))
if (-not ((Test-Path -LiteralPath (Join-Path $game 'r5apex.exe')) -or (Test-Path -LiteralPath (Join-Path $game 'r5apex_ds.exe')))) {
    throw 'GameRoot must be the client/dedicated-server installation directory.'
}
function Assert-OwnedPath([string]$path) {
    $resolved = [IO.Path]::GetFullPath($path)
    if ($resolved -ne $game -and -not $resolved.StartsWith($game + [IO.Path]::DirectorySeparatorChar, [StringComparison]::OrdinalIgnoreCase)) {
        throw "Target outside installation: $resolved"
    }
    $cursor = $resolved
    while ($cursor -and ($cursor -eq $game -or $cursor.StartsWith($game + [IO.Path]::DirectorySeparatorChar, [StringComparison]::OrdinalIgnoreCase))) {
        if ((Test-Path -LiteralPath $cursor) -and ((Get-Item -LiteralPath $cursor -Force).Attributes -band [IO.FileAttributes]::ReparsePoint)) {
            throw "Linked installation target refused: $cursor"
        }
        if ($cursor -eq $game) { break }
        $cursor = [IO.Path]::GetDirectoryName($cursor)
    }
    return $resolved
}
Assert-OwnedPath $game | Out-Null
foreach ($process in @(Get-Process -Name 'r5apex','r5apex_ds' -ErrorAction SilentlyContinue)) {
    try { $executable = $process.Path } catch { throw 'Cannot establish running game/server path; close it before installation.' }
    if (-not $executable -or [IO.Path]::GetDirectoryName($executable) -eq $game) {
        throw 'Close this installation of Apex/server before installing. This script never stops or launches it.'
    }
}
$mod = Assert-OwnedPath (Join-Path $game 'mods/ResourceRuntimeNetwork')
$receiptPath = Assert-OwnedPath (Join-Path $mod 'resource-runtime-install.json')
$receipt = $null
if (Test-Path -LiteralPath $receiptPath) {
    $receipt = Get-Content -LiteralPath $receiptPath -Raw | ConvertFrom-Json
    if ($receipt.schema -ne 'resource-runtime-install-v1' -or $receipt.game_root -ne $game) { throw 'Unrecognized ownership receipt.' }
}
$rows = @(
    @{source='build/ResourceRuntime.dll'; target='bin/x64_retail/plugins/ResourceRuntime.dll'},
    @{source='mod.vdf'; target='mods/ResourceRuntimeNetwork/mod.vdf'},
    @{source='scripts/vscripts/scripts.rson'; target='mods/ResourceRuntimeNetwork/scripts/vscripts/scripts.rson'},
    @{source='scripts/vscripts/sh_resource_runtime.gnut'; target='mods/ResourceRuntimeNetwork/scripts/vscripts/sh_resource_runtime.gnut'},
    @{source='scripts/vscripts/sh_resource_runtime_schema.gnut'; target='mods/ResourceRuntimeNetwork/scripts/vscripts/sh_resource_runtime_schema.gnut'}
)
$manifestFile = Join-Path $PSScriptRoot 'build/delivery.json'
if (-not (Test-Path -LiteralPath $manifestFile)) { throw 'Build/delivery.json is absent; run Build.ps1 first.' }
$manifest = Get-Content -LiteralPath $manifestFile -Raw | ConvertFrom-Json
$planned = @()
foreach ($row in $rows) {
    $source = Join-Path $PSScriptRoot $row.source
    if (-not (Test-Path -LiteralPath $source)) { throw "Missing build input: $source" }
    $hash = (Get-FileHash -LiteralPath $source -Algorithm SHA256).Hash
    $expected = @($manifest.files | Where-Object { $_.path -eq $row.source })
    if ($expected.Count -ne 1 -or $expected[0].sha256 -ne $hash) { throw "Payload changed since build: $source" }
    $target = Assert-OwnedPath (Join-Path $game $row.target)
    if (Test-Path -LiteralPath $target) {
        $currentHash = (Get-FileHash -LiteralPath $target -Algorithm SHA256).Hash
        $old = @($receipt.files | Where-Object { $_.target -eq $row.target })
        if ($currentHash -ne $hash -and ($old.Count -ne 1 -or $old[0].sha256 -ne $currentHash)) {
            throw "Refusing to overwrite an unowned/externally modified file: $target"
        }
    }
    $planned += @{source=$source; target=$target; relative=$row.target; sha256=$hash}
}
foreach ($item in $planned) {
    $parent = [IO.Path]::GetDirectoryName($item.target)
    New-Item -ItemType Directory -Path $parent -Force | Out-Null
    Assert-OwnedPath $item.target | Out-Null
    if ((Test-Path -LiteralPath $item.target) -and (Get-FileHash -LiteralPath $item.target -Algorithm SHA256).Hash -eq $item.sha256) { continue }
    Copy-Item -LiteralPath $item.source -Destination $item.target -Force
}
$result = [ordered]@{
    schema='resource-runtime-install-v1'; game_root=$game; version='0.2.0'; installed_utc=[DateTime]::UtcNow.ToString('o')
    files=@($planned | ForEach-Object { @{target=$_.relative; sha256=$_.sha256} })
    runtime_validated=$false
}
$result | ConvertTo-Json -Depth 6 | Set-Content -LiteralPath $receiptPath -Encoding utf8
Write-Output 'Installed ResourceRuntime DLL and companion mod. No process was launched. Install the same schema on the other endpoint.'
