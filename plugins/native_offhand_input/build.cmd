@echo off
call "C:\Program Files\Microsoft Visual Studio\18\Community\VC\Auxiliary\Build\vcvars64.bat" >nul
if errorlevel 1 exit /b 1
if not defined sdkroot set "sdkroot=%RUT_SDK_ROOT%"
if not defined sdkroot (echo Set RUT_SDK_ROOT to your SDK directory. & exit /b 1)
cl /nologo /LD /O2 /MT /utf-8 /EHsc /std:c++20 /W4 /I"%sdkroot%\src\thirdparty\detours\include" resource_tf2_ordnance_input.cpp /link /LTCG "%sdkroot%\lib\libdetours\Release\libdetours.lib" advapi32.lib /OUT:ResourceTitanfallOrdnanceInput.dll
exit /b %errorlevel%
