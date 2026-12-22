@echo off
rem Builds SteamMapIII.asi (32-bit) with Visual Studio 2022 Build Tools
setlocal
cd /d "%~dp0"
set "VSDIR=%ProgramFiles(x86)%\Microsoft Visual Studio\2022\BuildTools"
call "%VSDIR%\VC\Auxiliary\Build\vcvars32.bat" >nul || exit /b 1
cl /nologo /LD /O2 /MT /W3 /std:c++17 /utf-8 SteamMapIII.cpp user32.lib /Fe:SteamMapIII.asi /link /DLL || exit /b 1
echo BUILD OK
