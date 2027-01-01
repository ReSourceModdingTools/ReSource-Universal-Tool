@echo off
rem Builds ResourceRetailRui.dll. Only needed after a change to the source: rui_adapter.py uses the built file beside it.
setlocal
cd /d "%~dp0"
for /f "usebackq delims=" %%I in (`"%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe" -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath`) do set "vs=%%I"
if not defined vs (echo Install the C++ build tools of Visual Studio. & exit /b 1)
call "%vs%\VC\Auxiliary\Build\vcvars64.bat" >nul
if errorlevel 1 exit /b 1
if not defined RUI_ADAPTER_WORK set "RUI_ADAPTER_WORK=%TEMP%"
ml64 /nologo /c /Fo"%RUI_ADAPTER_WORK%\rui_retail_entry.obj" rui_retail_entry.asm || exit /b 1
rem The trimmed source folder and /Brepro keep local paths and dates out of the file.
cl /nologo /LD /O2 /MT /W4 /WX /std:c++20 /EHsc /d1trimfile:"%cd%\\" /Fo"%RUI_ADAPTER_WORK%\\" rui_retail_bridge.cpp ..\..\foundation\plugin_output.cpp "%RUI_ADAPTER_WORK%\rui_retail_entry.obj" /link /Brepro /EXPORT:ResourceRetailRuiEntry1 /IMPLIB:"%RUI_ADAPTER_WORK%\ResourceRetailRui.lib" /OUT:..\..\modules\ReInterface\rui\ResourceRetailRui.dll
exit /b %errorlevel%
