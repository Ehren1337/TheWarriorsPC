@echo off
setlocal EnableExtensions DisableDelayedExpansion
set "GAME_SDK=%~dp0vendor\temp-recomp"
if defined TEMP_RECOMP_SDK (
    set "GAME_SDK=%TEMP_RECOMP_SDK%"
) else (
    rem Use the pinned shared runtime, else a shared SDK beside this folder or beside its parent.
    findstr /b /l /c:"# Build-kit source layout: shared SDK" "%~dp0vendor\temp-recomp\cmake\NativeXboxRuntime.cmake" >nul 2>nul
    if errorlevel 1 (
        set "GAME_SDK=%~dp0..\temp-recomp"
        findstr /b /l /c:"# Build-kit source layout: shared SDK" "%~dp0..\temp-recomp\cmake\NativeXboxRuntime.cmake" >nul 2>nul
        if errorlevel 1 (
            set "GAME_SDK=%~dp0..\..\temp-recomp"
            findstr /b /l /c:"# Build-kit source layout: shared SDK" "%~dp0..\..\temp-recomp\cmake\NativeXboxRuntime.cmake" >nul 2>nul
            if errorlevel 1 goto :missing_shared_sdk
        )
    )
)
if not exist "%GAME_SDK%\scripts\build_game.ps1" (
    echo Build dependencies are missing at "%GAME_SDK%".
    echo Set TEMP_RECOMP_SDK to a complete temp-recomp SDK.
    if not defined TEMP_RECOMP_NO_PAUSE pause
    exit /b 1
)
rem Show requirement checks, installer progress and compiler messages in this CMD window.
powershell.exe -NoProfile -ExecutionPolicy Bypass -File "%GAME_SDK%\scripts\build_game.ps1" -GamePath "%~dp0." %*
set "GAME_BUILD_RESULT=%ERRORLEVEL%"
echo.
if not "%GAME_BUILD_RESULT%"=="0" echo Build stopped. Read the error above.
if not defined TEMP_RECOMP_NO_PAUSE pause
exit /b %GAME_BUILD_RESULT%

:missing_shared_sdk
echo A shared temp-recomp SDK is required.
echo Restore the current SDK bundle or set TEMP_RECOMP_SDK to an extracted SDK.
if not defined TEMP_RECOMP_NO_PAUSE pause
exit /b 1
