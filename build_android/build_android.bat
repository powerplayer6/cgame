@echo off
setlocal

del base.apk
del aligned.apk
del spiral.apk

if not exist "main_android.cpp" (
    echo ERROR: main_android.cpp not found in %CD%
    exit /b 1
)
if not exist "AndroidManifest.xml" (
    echo ERROR: AndroidManifest.xml not found in %CD%
    exit /b 1
)
if not exist "build_android.sh" (
    echo ERROR: build_android.sh not found in %CD%
    exit /b 1
)

rem Strip CR from the shell script so bash doesn't choke on Windows line endings
powershell -NoProfile -Command "$c = Get-Content -Raw 'build_android.sh'; $c = $c -replace \"`r`n\", \"`n\"; [IO.File]::WriteAllText('build_android.sh', $c)"

if not exist "%USERPROFILE%\.android-ndk" mkdir "%USERPROFILE%\.android-ndk"

docker run --rm ^
  -v "%CD%:/work" ^
  -v "%USERPROFILE%\.android-ndk:/ndk-cache" ^
  -w /work androidsdk/android-30 bash build_android.sh

echo.
if exist "spiral.apk" (
    echo OK - spiral.apk built.
) else (
    echo Build FAILED.
    exit /b 1
)