@echo off
rem Builds the rules and the game for this PC, for test_rules.py. Needs Visual Studio or its Build Tools with C++.
cd /d "%~dp0"
where cl >nul 2>nul && goto build
for /f "usebackq delims=" %%i in (`"%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe" -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath`) do call "%%i\VC\Auxiliary\Build\vcvars64.bat" >nul 2>nul
:build
cl /nologo /O2 /EHsc /std:c++17 /W3 rules_main.cpp ..\firmware\src\rules.cpp /Fe:rules.exe || exit /b 1
cl /nologo /O2 /EHsc /std:c++17 /W3 /wd4244 /wd4267 /Istubs game_main.cpp ..\firmware\src\game.cpp ..\firmware\src\rules.cpp /Fe:game.exe || exit /b 1
del *.obj
