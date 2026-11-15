@echo off
setlocal EnableExtensions DisableDelayedExpansion
set "VSWHERE=%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe"
if not exist "%VSWHERE%" exit /b 1
for /f "usebackq tokens=*" %%i in (`"%VSWHERE%" -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath`) do set "WARRIORS_VS=%%i"
if not defined WARRIORS_VS exit /b 1
call "%WARRIORS_VS%\VC\Auxiliary\Build\vcvars64.bat" >nul
if errorlevel 1 exit /b 1
set "PATH=%ProgramFiles%\LLVM\bin;%ProgramFiles%\CMake\bin;%PATH%"
cmake -S "%~dp0..\native" -B "%~dp0..\build\retail\native" -G Ninja -DCMAKE_BUILD_TYPE=Release -DCMAKE_C_COMPILER=clang -DCMAKE_CXX_COMPILER=clang++
if errorlevel 1 exit /b 1
cmake --build "%~dp0..\build\retail\native" --parallel 2
exit /b %ERRORLEVEL%
