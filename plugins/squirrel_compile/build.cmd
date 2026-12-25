@echo off
rem Builds ResourceSquirrelCompile.dll, the rewire compile host RUT installs for the duration of a compile.
setlocal
cd /d "%~dp0"
set "vs="
for /f "usebackq delims=" %%I in (`"%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe" -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath`) do set "vs=%%I"
if not defined vs (echo Visual Studio with the x64 C++ tools was not found. & exit /b 1)
call "%vs%\VC\Auxiliary\Build\vcvars64.bat" >nul
if errorlevel 1 exit /b 1
if not defined sdkroot set "sdkroot=%RUT_SDK_ROOT%"
if not defined sdkroot (echo Set RUT_SDK_ROOT to your SDK directory. & exit /b 1)
cl /nologo /LD /O2 /MT /utf-8 /EHsc /std:c++20 /W4 /D_CRT_SECURE_NO_WARNINGS /I"%sdkroot%\src\thirdparty\detours\include" squirrel_compile_host.cpp /link /LTCG "%sdkroot%\lib\libdetours\Release\libdetours.lib" user32.lib advapi32.lib /OUT:ResourceSquirrelCompile.dll
exit /b %errorlevel%
