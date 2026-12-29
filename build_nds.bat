@echo off
setlocal

set "SRC=main_nds.cpp"
set "OUT=spiral.nds"
set "IMAGE=skylyrac/blocksds:slim-latest"

rem Work in the folder that contains this .bat file
cd /d "%~dp0"

if not exist "%SRC%" goto :nosource
docker info >nul 2>&1
if errorlevel 1 goto :nodocker

rem The Makefile comes from the SDK's own ARM9 template inside the image
docker run --rm -v "%CD%:/work" -w /work %IMAGE% sh -c "mkdir -p build_nds/source && cp /opt/wonderful/thirdparty/blocksds/core/sys/default_makefiles/rom_arm9/Makefile build_nds/ && cp %SRC% build_nds/source/main.cpp && make -C build_nds BLOCKSDS=/opt/wonderful/thirdparty/blocksds/core NAME=spiral GAME_TITLE=SpiralStairs && cp build_nds/spiral.nds %OUT%"
if errorlevel 1 goto :failed

echo.
echo Built %OUT%
pause
exit /b 0

:nosource
echo Could not find %SRC% next to this .bat file.
pause
exit /b 1

:nodocker
echo Docker is not responding. Start Docker Desktop, wait for it to be ready, and try again.
pause
exit /b 1

:failed
echo.
echo Build failed. See the errors above.
pause
exit /b 1