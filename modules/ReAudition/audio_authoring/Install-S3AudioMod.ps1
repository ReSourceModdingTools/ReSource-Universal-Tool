[CmdletBinding()]
param(
    [string]$InstallRoot = '',
    [string]$BackupDirectory = (Join-Path $PSScriptRoot 'backup'),
    [switch]$Restore
)

$ErrorActionPreference = 'Stop'
if (Get-Process -Name r5apex -ErrorAction SilentlyContinue) {
    throw 'Close Apex before staging or restoring audio files.'
}

if (-not $InstallRoot) {
    # Discover S3 installs from the launcher library; require a choice when ambiguous.
    $library = Join-Path ([Environment]::GetFolderPath('LocalApplicationData')) 'Programs\R5VLibrary'
    $found = @(Get-ChildItem -LiteralPath $library -Directory -ErrorAction SilentlyContinue |
        Where-Object { (Test-Path -LiteralPath (Join-Path $_.FullName 'r5apex.exe')) -and (Test-Path -LiteralPath (Join-Path $_.FullName 'audio\ship')) })
    if ($found.Count -ne 1) { throw "Pass -InstallRoot: found $($found.Count) S3 installations with r5apex.exe and audio\ship." }
    $InstallRoot = $found[0].FullName
}
$root = (Resolve-Path -LiteralPath $InstallRoot).Path
$recordPath = Join-Path $BackupDirectory 'deployment.json'
$expected = Get-Content -LiteralPath (Join-Path $PSScriptRoot 'audio-mod.json') -Raw | ConvertFrom-Json
$modId = [string]$expected.modId
if ($modId -cnotmatch '^ReSource\.Audio\.[a-z][a-z_.]*$') { throw 'Invalid package mod ID.' }
$modRelative = "mods\$modId"

if ($Restore) {
    $record = Get-Content -LiteralPath $recordPath -Raw | ConvertFrom-Json
    if ($record.install -ne $root -or $record.modDirectory -ne $modRelative) {
        throw 'The backup belongs to a different installation or audio mod.'
    }
    foreach ($entry in $record.files) {
        $target = Join-Path $root $entry.relative
        if (Test-Path -LiteralPath $target -PathType Leaf) {
            $current = (Get-FileHash -LiteralPath $target -Algorithm SHA256).Hash
            if ($current -notin @($entry.stagedHash, $entry.originalHash, $null)) {
                throw "File changed after testing. Review before restoring $target"
            }
        }
    }
    foreach ($entry in $record.files) {
        $target = Join-Path $root $entry.relative
        if ($entry.originalHash) {
            # Replace the file rather than write into it: other hard links to it keep their content.
            if (Test-Path -LiteralPath $target -PathType Leaf) { Remove-Item -LiteralPath $target -Force }
            Copy-Item -LiteralPath (Join-Path $BackupDirectory $entry.relative) -Destination $target -Force
        } elseif (Test-Path -LiteralPath $target -PathType Leaf) {
            Remove-Item -LiteralPath $target
        }
    }
    foreach ($relative in @("$modRelative\scripts\audio", "$modRelative\scripts\vscripts", "$modRelative\scripts", $modRelative)) {
        $folder = Join-Path $root $relative
        if ((Test-Path -LiteralPath $folder -PathType Container) -and
            -not (Get-ChildItem -LiteralPath $folder -Force | Select-Object -First 1)) {
            Remove-Item -LiteralPath $folder
        }
    }
    Write-Output "Restored stock audio in $root"
    return
}

if (Test-Path -LiteralPath $BackupDirectory) { throw 'Choose a new backup directory for this deployment.' }
$shipRelative = 'audio\ship'
$bankList = 'platform\scripts\audio\banks.rson'
$modConfig = 'mods\mods.vdf'
$modConfigPath = Join-Path $root $modConfig
if (Test-Path -LiteralPath (Join-Path $root $modRelative)) {
    throw "The mod directory already exists. Restore its previous deployment first."
}
$relativeFiles = @(Get-ChildItem -LiteralPath (Join-Path $PSScriptRoot $shipRelative) -File | ForEach-Object {
    Join-Path $shipRelative $_.Name
}) + @("$modRelative\mod.vdf", "$modRelative\scripts\audio\banks.rson", $modConfig)
$scriptFolder = Join-Path $PSScriptRoot "$modRelative\scripts\vscripts"
if (Test-Path -LiteralPath $scriptFolder -PathType Container) {
    $relativeFiles += @(Get-ChildItem -LiteralPath $scriptFolder -File | ForEach-Object {
        "$modRelative\scripts\vscripts\$($_.Name)"
    })
}
$projectRelative = Join-Path $shipRelative 'audio.mprj'
$replaceable = @($projectRelative, $modConfig)
$stockProject = (Get-FileHash -LiteralPath (Join-Path $root $projectRelative) -Algorithm SHA256).Hash
if ($stockProject -ne $expected.project) {
    throw 'The installed audio project has changed since this package was made. Make the package again for this installation.'
}
$stockBanks = (Get-FileHash -LiteralPath (Join-Path $root $bankList) -Algorithm SHA256).Hash
if ($stockBanks -ne $expected.bankList) {
    throw 'The installed bank list has changed since this package was prepared.'
}
$sdkHash = (Get-FileHash -LiteralPath (Join-Path $root 'gamesdk.dll') -Algorithm SHA256).Hash
if ($sdkHash -ne $expected.sdk) {
    throw 'The installed SDK differs from the version used to validate the split bank lists.'
}

$encoding = [Text.UTF8Encoding]::new($false, $true)
$config = if (Test-Path -LiteralPath $modConfigPath -PathType Leaf) {
    $encoding.GetString([IO.File]::ReadAllBytes($modConfigPath))
} else {
    "`"ModList`"`r`n{`r`n}`r`n"
}
if ($config -match ('"' + [regex]::Escape($modId) + '"')) {
    throw "The mod list already contains $modId."
}
$closing = [regex]::Match($config, '(?m)^\s*\}\s*\z')
if (-not $closing.Success -or $config -notmatch '^\uFEFF?\s*"ModList"\s*\{') {
    throw 'The SDK mod list layout could not be recognized.'
}
$newline = if ($config.Contains("`r`n")) { "`r`n" } else { "`n" }
$row = "`t`"$modId`"`t`t`"1`"$newline"
$configBytes = $encoding.GetBytes($config.Insert($closing.Index, $row))
$hashAlgorithm = [Security.Cryptography.SHA256]::Create()
try {
    $configHash = [BitConverter]::ToString($hashAlgorithm.ComputeHash($configBytes)).Replace('-', '')
} finally {
    $hashAlgorithm.Dispose()
}

$files = foreach ($relative in $relativeFiles) {
    $target = Join-Path $root $relative
    $originalHash = $null
    if (Test-Path -LiteralPath $target) {
        if ($relative -notin $replaceable) { throw "Test bank would overwrite an existing file $target" }
        $originalHash = (Get-FileHash -LiteralPath $target -Algorithm SHA256).Hash
    }
    $stagedHash = if ($relative -eq $modConfig) { $configHash } else {
        (Get-FileHash -LiteralPath (Join-Path $PSScriptRoot $relative) -Algorithm SHA256).Hash
    }
    [pscustomobject]@{
        relative = $relative
        originalHash = $originalHash
        stagedHash = $stagedHash
    }
}

foreach ($entry in $files | Where-Object originalHash) {
    $backup = Join-Path $BackupDirectory $entry.relative
    New-Item -ItemType Directory -Path (Split-Path -Parent $backup) -Force | Out-Null
    Copy-Item -LiteralPath (Join-Path $root $entry.relative) -Destination $backup
}
[pscustomobject]@{ install = $root; files = $files; modDirectory = $modRelative } | ConvertTo-Json -Depth 4 |
    Set-Content -LiteralPath $recordPath -Encoding utf8

try {
    foreach ($entry in $files) {
        $target = Join-Path $root $entry.relative
        # Replace the file rather than write into it: other hard links to it keep their content.
        if (Test-Path -LiteralPath $target -PathType Leaf) { Remove-Item -LiteralPath $target -Force }
        if ($entry.relative -eq $modConfig) {
            [IO.File]::WriteAllBytes($target, $configBytes)
        } else {
            New-Item -ItemType Directory -Path (Split-Path -Parent $target) -Force | Out-Null
            Copy-Item -LiteralPath (Join-Path $PSScriptRoot $entry.relative) -Destination $target -Force
        }
    }
} catch {
    & $PSCommandPath -InstallRoot $root -BackupDirectory $BackupDirectory -Restore
    throw
}
Write-Output "Staged $modId in $root. Stock files are backed up in $BackupDirectory"
