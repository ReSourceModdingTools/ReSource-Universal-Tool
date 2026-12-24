@echo off
rem Builds ResourceRpakOnlyMaps.dll. "build.cmd test" builds its offline tests into the folder RPAK_ONLY_MAPS_TEST_OUT instead.
setlocal
cd /d "%~dp0"
rem Keeps local source paths out of the built binaries.
for %%I in ("..\..") do set "root=%%~fI"
call "C:\Program Files\Microsoft Visual Studio\18\Community\VC\Auxiliary\Build\vcvars64.bat" >nul
if errorlevel 1 exit /b 1
set "options=/nologo /MP /O2 /MT /utf-8 /EHsc /std:c++20 /W4 /D_CRT_SECURE_NO_WARNINGS /I..\.. /d1trimfile:"%root%\\""
set "shared=rpak_only_maps_core.cpp ..\..\foundation\plugin_mods.cpp ..\..\formats\guid.cpp"
if "%~1"=="test" goto test
if not defined sdkroot set "sdkroot=%RUT_SDK_ROOT%"
if not defined sdkroot (echo Set RUT_SDK_ROOT to your SDK directory. & exit /b 1)
if not defined RPAK_ONLY_MAPS_OUT set "RPAK_ONLY_MAPS_OUT=%TEMP%"
cl %options% /LD /Fo"%RPAK_ONLY_MAPS_OUT%\\" /I"%sdkroot%\src\thirdparty\detours\include" rpak_only_maps.cpp %shared% /link "%sdkroot%\lib\libdetours\Release\libdetours.lib" advapi32.lib /IMPLIB:"%RPAK_ONLY_MAPS_OUT%\ResourceRpakOnlyMaps.lib" /OUT:ResourceRpakOnlyMaps.dll
exit /b %errorlevel%
:test
if not defined RPAK_ONLY_MAPS_TEST_OUT (echo Set RPAK_ONLY_MAPS_TEST_OUT to a folder for the test program. & exit /b 1)
cl %options% /Fo"%RPAK_ONLY_MAPS_TEST_OUT%\\" ..\..\tests\rpak_only_maps_tests.cpp %shared% /Fe"%RPAK_ONLY_MAPS_TEST_OUT%\rpak_only_maps_tests.exe" /link advapi32.lib
exit /b %errorlevel%
