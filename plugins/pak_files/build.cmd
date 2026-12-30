@echo off
rem Builds ResourcePakFiles.dll. "build.cmd test" builds its offline tests into the folder PAK_FILES_TEST_OUT instead.
setlocal
cd /d "%~dp0"
rem Keeps local source paths out of the built binaries.
for %%I in ("..\..") do set "root=%%~fI"
call "C:\Program Files\Microsoft Visual Studio\18\Community\VC\Auxiliary\Build\vcvars64.bat" >nul
if errorlevel 1 exit /b 1
set "options=/nologo /MP /O2 /MT /utf-8 /EHsc /std:c++20 /W4 /D_CRT_SECURE_NO_WARNINGS /I..\.. /d1trimfile:"%root%\\""
set "shared=pak_files_core.cpp ..\live_content\live_content_core.cpp ..\..\formats\guid.cpp"
if "%~1"=="test" goto test
if not defined sdkroot set "sdkroot=%RUT_SDK_ROOT%"
if not defined sdkroot (echo Set RUT_SDK_ROOT to your SDK directory. & exit /b 1)
if not defined PAK_FILES_OUT set "PAK_FILES_OUT=%TEMP%"
cl %options% /LD /Fo"%PAK_FILES_OUT%\\" /I"%sdkroot%\src\thirdparty\detours\include" pak_files.cpp %shared% /link "%sdkroot%\lib\libdetours\Release\libdetours.lib" advapi32.lib /IMPLIB:"%PAK_FILES_OUT%\ResourcePakFiles.lib" /OUT:ResourcePakFiles.dll
exit /b %errorlevel%
:test
if not defined PAK_FILES_TEST_OUT (echo Set PAK_FILES_TEST_OUT to a folder for the test program. & exit /b 1)
cl %options% /Fo"%PAK_FILES_TEST_OUT%\\" test\pak_files_tests.cpp %shared% /Fe"%PAK_FILES_TEST_OUT%\pak_files_tests.exe" /link advapi32.lib
exit /b %errorlevel%
