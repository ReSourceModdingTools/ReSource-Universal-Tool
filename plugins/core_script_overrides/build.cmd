@echo off
call "C:\Program Files\Microsoft Visual Studio\18\Community\VC\Auxiliary\Build\vcvars64.bat" >nul
if errorlevel 1 exit /b 1
cl /nologo /LD /O2 /MT /utf-8 /EHsc /std:c++20 /W4 core_script_overrides.cpp /link /OUT:ResourceCoreScriptOverrides.dll
exit /b %errorlevel%
