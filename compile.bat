@echo off
setlocal

set "SRC=main.cpp"
set "OUT=canvas_game.exe"

rem Work in the folder that contains this .bat file
cd /d "%~dp0"

rem Find the Visual Studio / Build Tools install that has the C++ compiler
set "VSWHERE=%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe"
if not exist "%VSWHERE%" goto :notools

set "VSDIR="
for /f "usebackq tokens=*" %%i in (`"%VSWHERE%" -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath`) do set "VSDIR=%%i"
if not defined VSDIR goto :notools

rem Same environment as the "x64 Native Tools Command Prompt"
call "%VSDIR%\VC\Auxiliary\Build\vcvars64.bat" >nul
if errorlevel 1 goto :notools

cl /nologo /EHsc /O2 "%SRC%" user32.lib gdi32.lib /Fe:"%OUT%"
if errorlevel 1 goto :failed

echo.
echo Built %OUT%
pause
exit /b 0

:notools
echo Could not find the Visual Studio C++ tools.
pause
exit /b 1

:failed
echo.
echo Build failed. See the errors above.
pause
exit /b 1