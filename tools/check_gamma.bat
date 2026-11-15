@echo off
setlocal EnableExtensions DisableDelayedExpansion
set "VSWHERE=%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe"
for /f "usebackq tokens=*" %%i in (`"%VSWHERE%" -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath`) do set "WARRIORS_VS=%%i"
if not defined WARRIORS_VS exit /b 1
call "%WARRIORS_VS%\VC\Auxiliary\Build\vcvars64.bat" >nul
if errorlevel 1 exit /b 1
set "PATH=%ProgramFiles%\LLVM\bin;%ProgramFiles%\CMake\bin;%PATH%"
set "WARRIORS_CHECK=%~dp0..\..\temp-recomp\build\native-gamma-driver-check"
set "WARRIORS_GAMMA_FIXTURE=%~dp0..\research\gamma-fixture.json"
if not "%~1"=="" set "WARRIORS_GAMMA_FIXTURE=%~f1"
cmake -S "%~dp0..\..\temp-recomp\tests\native_gamma_driver" -B "%WARRIORS_CHECK%" -G Ninja -DCMAKE_BUILD_TYPE=Release -DCMAKE_CXX_COMPILER=clang++ "-DPython3_EXECUTABLE=%~dp0..\..\xboxrecomp\build\research-venv\Scripts\python.exe" "-DTEMP_GAMMA_FIXTURE=%WARRIORS_GAMMA_FIXTURE%"
if errorlevel 1 exit /b 1
cmake --build "%WARRIORS_CHECK%" --parallel 2
if errorlevel 1 exit /b 1
ctest --test-dir "%WARRIORS_CHECK%" --output-on-failure
exit /b %ERRORLEVEL%
