@echo off
setlocal

set "SRC=main_psp.cpp"
set "OUT=EBOOT.PBP"

rem Work in the folder that contains this .bat file
cd /d "%~dp0"

if not exist "%SRC%" goto :nosource
docker info >nul 2>&1
if errorlevel 1 goto :nodocker

rem Generate the CMake project in its own folder, so it can't clash with anything else
if not exist build_psp mkdir build_psp
set "CM=build_psp\CMakeLists.txt"
> "%CM%" echo cmake_minimum_required(VERSION 3.5)
>>"%CM%" echo project(spiral CXX)
>>"%CM%" echo set(CMAKE_CXX_FLAGS "${CMAKE_CXX_FLAGS} -O2")
>>"%CM%" echo add_executable(spiral ../%SRC%)
>>"%CM%" echo target_link_libraries(spiral PRIVATE pspgum pspgu pspge pspdisplay pspctrl psppower)
>>"%CM%" echo create_pbp_file(TARGET spiral TITLE "Spiral Staircase" ICON_PATH NULL BACKGROUND_PATH NULL PREVIEW_PATH NULL)

docker run --rm -v "%CD%:/source" -w /source pspdev/pspdev:latest sh -c "apk add --no-cache make cmake >/dev/null && psp-cmake -S build_psp -B build_psp/out -DBUILD_PRX=1 && cmake --build build_psp/out"
if errorlevel 1 goto :failed

copy /y build_psp\out\EBOOT.PBP "%OUT%" >nul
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
