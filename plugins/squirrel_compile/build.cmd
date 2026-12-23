@echo off
rem Builds ResourceSquirrelCompile.dll, the rewire compile host RUT installs for the duration of a compile.
setlocal
cd /d "%~dp0"
call "C:\Program Files\Microsoft Visual Studio\18\Community\VC\Auxiliary\Build\vcvars64.bat" >nul
if errorlevel 1 exit /b 1
if not defined sdkroot set "sdkroot=%RUT_SDK_ROOT%"
if not defined sdkroot (echo Set RUT_SDK_ROOT to your SDK directory. & exit /b 1)
cl /nologo /LD /O2 /MT /utf-8 /EHsc /std:c++20 /W4 /D_CRT_SECURE_NO_WARNINGS /I"%sdkroot%\src\thirdparty\detours\include" squirrel_compile_host.cpp /link /LTCG "%sdkroot%\lib\libdetours\Release\libdetours.lib" user32.lib advapi32.lib /OUT:ResourceSquirrelCompile.dll
exit /b %errorlevel%
