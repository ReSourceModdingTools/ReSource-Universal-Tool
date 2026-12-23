# Chooses the MSVC toolset build.ps1 compiles with. Every installed x64 toolset (newest first; an explicit
# -CompilerEnvironment or a compiler already on PATH is tried first) compiles app/tools/msvc_codegen_check with the build's
# own options and runs it; the first toolset whose program prints "ok" is used. Toolsets that fail are reported, and if
# none passes the build stops instead of producing a miscompiled executable. Verdicts are cached per compiler binary
# (path + timestamp) and option set, so the check costs nothing on later builds. Nothing is installed.
param([Parameter(Mandatory)][string[]]$Options, [Parameter(Mandatory)][string]$WorkDirectory, [string]$CompilerEnvironment = '')
$ErrorActionPreference = 'Stop'
$checkDirectory = Join-Path $PSScriptRoot 'msvc_codegen_check'
$checkSources = @(Get-ChildItem -LiteralPath $checkDirectory -Filter '*.cpp' | Sort-Object Name | ForEach-Object FullName)
if (-not $checkSources) { throw "Compiler check sources are missing in $checkDirectory" }
New-Item -ItemType Directory -Force -Path $WorkDirectory | Out-Null

$candidates = [Collections.Generic.List[object]]::new()
if ($CompilerEnvironment) {
    if (-not (Test-Path -LiteralPath $CompilerEnvironment)) { throw 'Compiler environment file does not exist.' }
    $candidates.Add([pscustomobject]@{ Environment = $CompilerEnvironment; Arguments = ''; Compiler = ''; Version = $null })
} else {
    $ambient = (Get-Command cl.exe -ErrorAction SilentlyContinue).Source
    if ($ambient) { $candidates.Add([pscustomobject]@{ Environment = ''; Arguments = ''; Compiler = $ambient; Version = $null }) }
    $vswhere = Join-Path ${env:ProgramFiles(x86)} 'Microsoft Visual Studio\Installer\vswhere.exe'
    $installed = @()
    if (Test-Path -LiteralPath $vswhere) {
        foreach ($installation in @(& $vswhere -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -sort -property installationPath 2>$null)) {
            $vcvars = Join-Path $installation 'VC\Auxiliary\Build\vcvars64.bat'
            $tools = Join-Path $installation 'VC\Tools\MSVC'
            if (-not (Test-Path -LiteralPath $vcvars) -or -not (Test-Path -LiteralPath $tools)) { continue }
            foreach ($directory in Get-ChildItem -LiteralPath $tools -Directory) {
                $version = $null
                $compiler = Join-Path $directory.FullName 'bin\Hostx64\x64\cl.exe'
                if (-not [version]::TryParse($directory.Name, [ref]$version) -or -not (Test-Path -LiteralPath $compiler)) { continue }
                $installed += [pscustomobject]@{ Environment = $vcvars; Arguments = '-vcvars_ver=' + $directory.Name; Compiler = $compiler; Version = $version }
            }
        }
    }
    # Newest toolset first; one toolset version installed in several Visual Studio instances is checked once.
    $seen = @{}
    foreach ($candidate in @($installed | Sort-Object -Property Version -Descending)) {
        if ($seen.ContainsKey($candidate.Version.ToString())) { continue }
        $seen[$candidate.Version.ToString()] = $true
        $candidates.Add($candidate)
    }
}
if ($candidates.Count -eq 0) { throw 'No x64 MSVC toolset is installed. Run from an x64 MSVC developer shell or pass -CompilerEnvironment <vcvars64.bat>.' }

$cachePath = Join-Path $WorkDirectory 'verdicts.json'
$cache = @{}
if (Test-Path -LiteralPath $cachePath) {
    try { foreach ($p in ([IO.File]::ReadAllText($cachePath) | ConvertFrom-Json).PSObject.Properties) { $cache[$p.Name] = [string]$p.Value } } catch { $cache = @{} }
}
$checkText = ($Options -join "`n") + "`n" + (($checkSources | ForEach-Object { [IO.File]::ReadAllText($_) }) -join "`n")
$checkHash = [BitConverter]::ToString([Security.Cryptography.SHA256]::Create().ComputeHash([Text.Encoding]::UTF8.GetBytes($checkText))).Replace('-', '')
function Get-VerdictKey([string]$compiler) {
    if (-not $compiler -or -not (Test-Path -LiteralPath $compiler)) { return '' }
    $checkHash + '|' + $compiler.ToLowerInvariant() + '|' + (Get-Item -LiteralPath $compiler).LastWriteTimeUtc.Ticks
}

$rejected = @()
$index = 0
foreach ($candidate in $candidates) {
    ++$index
    $label = if ($candidate.Version) { "MSVC $($candidate.Version)" } elseif ($candidate.Environment) { $candidate.Environment } else { "cl.exe on PATH ($($candidate.Compiler))" }
    $key = Get-VerdictKey $candidate.Compiler
    $verdict = if ($key -and $cache.ContainsKey($key)) { $cache[$key] } else { '' }
    if (-not $verdict) {
        $directory = Join-Path $WorkDirectory ('candidate' + $index)
        New-Item -ItemType Directory -Force -Path $directory | Out-Null
        $exe = Join-Path $directory 'check.exe'
        if (Test-Path -LiteralPath $exe) { Remove-Item -LiteralPath $exe -Force }
        $lines = @('@echo off')
        if ($candidate.Environment) { $lines += ('call "' + $candidate.Environment + '" ' + $candidate.Arguments + ' >nul 2>nul'); $lines += 'if errorlevel 1 exit /b 1' }
        $lines += ('cd /d "' + $directory + '"')
        $lines += 'for /f "delims=" %%c in (''where cl.exe'') do (echo compiler=%%c& goto :found)'
        $lines += ':found'
        $sources = ($checkSources | ForEach-Object { '"' + $_ + '"' }) -join ' '
        $lines += ('cl ' + ($Options -join ' ') + ' ' + $sources + ' /Fe:"' + $exe + '" >build.log 2>&1')
        $lines += ('if not exist "' + $exe + '" (echo verdict=compile-failed& exit /b 0)')
        $lines += ('"' + $exe + '" > run.log 2>&1')
        $lines += 'if errorlevel 1 (echo verdict=miscompiled) else (echo verdict=ok)'
        $script = Join-Path $directory 'check.cmd'
        [IO.File]::WriteAllLines($script, $lines, [Text.UTF8Encoding]::new($false))
        $output = @(& cmd.exe /d /c ('"' + $script + '"'))
        $compilerLine = $output | Where-Object { $_ -like 'compiler=*' } | Select-Object -First 1
        if ($compilerLine -and -not $candidate.Compiler) { $candidate.Compiler = $compilerLine.Substring(9) }
        $verdictLine = $output | Where-Object { $_ -like 'verdict=*' } | Select-Object -First 1
        $verdict = if ($verdictLine) { $verdictLine.Substring(8) } else { 'environment-failed' }
        $key = Get-VerdictKey $candidate.Compiler
        if ($key) { $cache[$key] = $verdict; [IO.File]::WriteAllText($cachePath, ($cache | ConvertTo-Json)) }
    }
    if ($verdict -eq 'ok') {
        if ($rejected) { Write-Host ('Compiler check: skipped ' + ($rejected -join '; ')) }
        Write-Host "Compiler check: using $label ($($candidate.Compiler))"
        return [pscustomobject]@{ Environment = $candidate.Environment; Arguments = $candidate.Arguments; Compiler = $candidate.Compiler }
    }
    $rejected += "$label ($verdict)"
    if ($CompilerEnvironment) { break }
}
throw ('No installed MSVC toolset passes the code-generation check (app/tools/msvc_codegen_check): ' + ($rejected -join '; ') + '. Install an unaffected toolset or pass -CompilerEnvironment.')
