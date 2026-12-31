param([string]$SdkSource=$env:RUT_SDK_ROOT)
$ErrorActionPreference='Stop'
$project=$PSScriptRoot
$headers=Join-Path $SdkSource 'src/thirdparty/detours/include'
$library=Join-Path $SdkSource 'lib/libdetours/Release/libdetours.lib'
if (!(Test-Path -LiteralPath (Join-Path $headers 'detours.h')) -or !(Test-Path -LiteralPath $library)) { throw 'Specify an SDK source folder with the existing x64 Microsoft Detours headers/library.' }
New-Item -ItemType Directory -Force -Path (Join-Path $project 'build') | Out-Null
$compiler='C:\Program Files\Microsoft Visual Studio\18\Community\VC\Auxiliary\Build\vcvars64.bat'
$response=@('/nologo','/std:c++20','/EHsc','/O2','/MT','/W4','/utf-8','/guard:cf','/LD',('/I"'+$headers+'"'),('"'+(Join-Path $project 'atlas_limit.cpp')+'"'),('/Fo"'+(Join-Path $project 'build/atlas_limit.obj')+'"'),('/Fe:"'+(Join-Path $project 'build/resource_s3_atlas_limit.dll')+'"'),('/link "'+$library+'" bcrypt.lib advapi32.lib /DYNAMICBASE /NXCOMPAT /GUARD:CF /LTCG'))
[IO.File]::WriteAllLines((Join-Path $project 'build/compile.rsp'),$response)
$script=@('@echo off',('call "'+$compiler+'" >nul'),'if errorlevel 1 exit /b 1','cl @compile.rsp','exit /b %errorlevel%')
[IO.File]::WriteAllLines((Join-Path $project 'build/compile.cmd'),$script)
Push-Location (Join-Path $project 'build')
try { & cmd.exe /d /c .\compile.cmd; if ($LASTEXITCODE -ne 0) { throw 'Plugin compilation failed.' } } finally {Pop-Location}

