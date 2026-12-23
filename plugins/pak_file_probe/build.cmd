@echo off
call "C:\Program Files\Microsoft Visual Studio\18\Community\VC\Auxiliary\Build\vcvars64.bat" >nul
if errorlevel 1 exit /b 1
cd /d "%~dp0"
cl /nologo /LD /O2 /MT /utf-8 /EHsc /std:c++20 /W4 /I..\.. pak_file_probe.cpp ..\..\formats\guid.cpp /link /OUT:ResourcePakFileProbe.dll
exit /b %errorlevel%
