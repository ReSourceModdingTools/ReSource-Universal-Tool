@echo off
rem Builds ResourceLiveContent.dll. "build.cmd test" builds its tests into the folder LIVE_CONTENT_TEST_OUT instead.
setlocal
cd /d "%~dp0"
rem Keeps local source paths out of the built binaries.
for %%I in ("..\..") do set "root=%%~fI"
call "C:\Program Files\Microsoft Visual Studio\18\Community\VC\Auxiliary\Build\vcvars64.bat" >nul
if errorlevel 1 exit /b 1
set "options=/nologo /MP /O2 /MT /utf-8 /EHsc /std:c++20 /W4 /D_CRT_SECURE_NO_WARNINGS /I..\.. /d1trimfile:"%root%\\""
if "%~1"=="test" goto test
if not defined sdkroot set "sdkroot=%RUT_SDK_ROOT%"
if not defined sdkroot (echo Set RUT_SDK_ROOT to your SDK directory. & exit /b 1)
if not defined LIVE_CONTENT_OUT set "LIVE_CONTENT_OUT=%TEMP%"
cl %options% /LD /Fo"%LIVE_CONTENT_OUT%\\" /I"%sdkroot%\src\thirdparty\detours\include" live_content.cpp live_content_core.cpp ..\..\foundation\plugin_mods.cpp ..\..\formats\guid.cpp /link "%sdkroot%\lib\libdetours\Release\libdetours.lib" advapi32.lib /IMPLIB:"%LIVE_CONTENT_OUT%\ResourceLiveContent.lib" /OUT:ResourceLiveContent.dll
exit /b %errorlevel%
:test
if not defined LIVE_CONTENT_TEST_OUT (echo Set LIVE_CONTENT_TEST_OUT to a folder for the test program. & exit /b 1)
cl %options% /Fo"%LIVE_CONTENT_TEST_OUT%\\" ..\..\tests\live_content_tests.cpp live_content_core.cpp ..\..\foundation\plugin_mods.cpp ..\..\formats\guid.cpp /Fe"%LIVE_CONTENT_TEST_OUT%\live_content_tests.exe"
exit /b %errorlevel%
