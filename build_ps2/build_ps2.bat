@echo off
setlocal

set "WORKDIR=%~dp0"
set "WORKDIR=%WORKDIR:~0,-1%"
set "IMAGE=ps2dev/ps2dev:latest"

echo [1/3] Checking %IMAGE%...
docker image inspect %IMAGE% >nul 2>&1
if errorlevel 1 (
  docker pull %IMAGE%
  if errorlevel 1 (
    echo Failed to pull %IMAGE%. Is Docker Desktop running?
    exit /b 1
  )
)

echo [2/3] Compiling SPIRAL.ELF inside Docker...
docker run --rm -v "%WORKDIR%:/src" -w /src %IMAGE% sh -c "set -e; CXX=mips64r5900el-ps2-elf-g++; rm -f SPIRAL.ELF main_ps2.o; \"$CXX\" -O2 -G0 -Wall -D_EE -I\"$PS2SDK/ee/include\" -I\"$PS2SDK/common/include\" -I\"$PS2SDK/ports/include\" -I\"$GSKIT/include\" -c main_ps2.cpp -o main_ps2.o; \"$CXX\" -T\"$PS2SDK/ee/startup/linkfile\" -o SPIRAL.ELF main_ps2.o -L\"$PS2SDK/ee/lib\" -L\"$GSKIT/lib\" -lgskit -ldmakit -lpatches -lpad -lm -lc -lkernel"
if errorlevel 1 (
  echo Build failed.
  exit /b 1
)

echo [3/3] Staging ISO files...
if exist "%WORKDIR%\iso_root" rmdir /s /q "%WORKDIR%\iso_root"
mkdir "%WORKDIR%\iso_root"
if exist "%WORKDIR%\SYSTEM.CNF" copy /y "%WORKDIR%\SYSTEM.CNF" "%WORKDIR%\iso_root\SYSTEM.CNF" >nul
copy /y "%WORKDIR%\SPIRAL.ELF" "%WORKDIR%\iso_root\SPIRAL.ELF" >nul

docker run --rm -v "%WORKDIR%:/src" -w /src %IMAGE% sh -c "command -v mkisofs >/dev/null 2>&1 && mkisofs -l -J -R -V SPIRAL_NTSC -o /src/SPIRAL_NTSC.ISO /src/iso_root || (command -v genisoimage >/dev/null 2>&1 && genisoimage -l -J -R -V SPIRAL_NTSC -o /src/SPIRAL_NTSC.ISO /src/iso_root || echo ISO_TOOL_MISSING)"

if exist "%WORKDIR%\SPIRAL_NTSC.ISO" (
  echo Done! Boot %WORKDIR%\SPIRAL_NTSC.ISO in PCSX2.
) else (
  echo Built %WORKDIR%\SPIRAL.ELF. No ISO tool in container; boot SPIRAL.ELF directly in PCSX2.
)
endlocal