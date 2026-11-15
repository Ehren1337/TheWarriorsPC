@echo off
setlocal EnableExtensions DisableDelayedExpansion
set "VSWHERE=%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe"
for /f "usebackq tokens=*" %%i in (`"%VSWHERE%" -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath`) do set "WARRIORS_VS=%%i"
if not defined WARRIORS_VS exit /b 1
call "%WARRIORS_VS%\VC\Auxiliary\Build\vcvars64.bat" >nul
if errorlevel 1 exit /b 1
set "PATH=%ProgramFiles%\LLVM\bin;%ProgramFiles%\CMake\bin;%PATH%"
set "WARRIORS_SHARED=%~dp0..\..\temp-recomp"
if "%~1"=="routing" goto routing
"%~dp0..\..\xboxrecomp\build\research-venv\Scripts\python.exe" -B "%WARRIORS_SHARED%\tests\test_xbox_pipeline.py" -k audio_sample
if errorlevel 1 exit /b 1
cmake -S "%WARRIORS_SHARED%\tests\native_audio_sample_clock" -B "%WARRIORS_SHARED%\build\native-audio-sample-clock-check" -G Ninja -DCMAKE_BUILD_TYPE=Release -DCMAKE_CXX_COMPILER=clang++
if errorlevel 1 exit /b 1
cmake --build "%WARRIORS_SHARED%\build\native-audio-sample-clock-check" --parallel 2
if errorlevel 1 exit /b 1
ctest --test-dir "%WARRIORS_SHARED%\build\native-audio-sample-clock-check" --output-on-failure
if errorlevel 1 exit /b 1
:routing
cmake -S "%WARRIORS_SHARED%\tests\native_audio_mode" -B "%WARRIORS_SHARED%\build\native-audio-mode-check" -G Ninja -DCMAKE_BUILD_TYPE=Release -DCMAKE_CXX_COMPILER=clang++ "-DPython3_EXECUTABLE=%~dp0..\..\xboxrecomp\build\research-venv\Scripts\python.exe" "-DTEMP_AUDIO_VOICE_FIXTURE=%~dp0..\research\voice-data-fixture.json"
if errorlevel 1 exit /b 1
cmake --build "%WARRIORS_SHARED%\build\native-audio-mode-check" --parallel 2
if errorlevel 1 exit /b 1
ctest --test-dir "%WARRIORS_SHARED%\build\native-audio-mode-check" --output-on-failure
exit /b %ERRORLEVEL%
