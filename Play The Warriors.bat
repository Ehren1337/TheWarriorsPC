@echo off
setlocal EnableExtensions DisableDelayedExpansion
set "WARRIORS_BUILD=%~dp0build\retail\Release"
set "WARRIORS_EXE=%WARRIORS_BUILD%\warriors_retail.exe"
set "WARRIORS_IMAGE=%~dp0Warriors, The (USA).iso"
if not exist "%WARRIORS_EXE%" (
    echo The Warriors has not been built. See README.md.
    pause
    exit /b 1
)
for %%I in ("%~dp0ISO\*.iso") do (
    if /i "%%~xI"==".iso" if exist "%%~fI" if not exist "%%~fI\" set "WARRIORS_IMAGE=%~dp0ISO"
)
if not exist "%WARRIORS_IMAGE%" (
    echo Put the original USA retail .iso in:
    echo "%~dp0ISO"
    pause
    exit /b 1
)
tasklist /FI "IMAGENAME eq warriors_retail.exe" /NH 2>nul | "%SystemRoot%\System32\find.exe" /I "warriors_retail.exe" >nul
if not errorlevel 1 (
    echo The Warriors is already running.
    pause
    exit /b 1
)
for %%P in (TEMP_RECOMP_ XBE_ URBZ_ TRACY_) do (
    for /f "tokens=1 delims==" %%V in ('set %%P 2^>nul') do set "%%V="
)
rem Esc pauses. Insert saves a frame for a bug report, about 40 MB, in the captures folder here.
set "XBE_CAPTURE_DIR=%~dp0captures"
set "TEMP_RECOMP_ASSETS=%WARRIORS_IMAGE%"
set "TEMP_RECOMP_SHADER_CACHE_DIR=%~dp0build\retail\shader-cache"
pushd "%WARRIORS_BUILD%"
if errorlevel 1 exit /b 1
rem Normal play uses the default Xbox drive folder build\retail\Release\hdd.
rem Numbered hdd2..hdd8 folders belong to test copies started with --instance.
"%WARRIORS_EXE%" %* > "user-play-console.log" 2>&1
set "WARRIORS_RESULT=%ERRORLEVEL%"
popd
if not "%WARRIORS_RESULT%"=="0" (
    echo The Warriors exited with code %WARRIORS_RESULT%.
    echo See "%WARRIORS_BUILD%\user-play-console.log".
    pause
)
exit /b %WARRIORS_RESULT%
