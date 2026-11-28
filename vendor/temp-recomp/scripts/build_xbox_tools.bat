@echo off
setlocal
set "VSWHERE=%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe"
if not exist "%VSWHERE%" (
  echo Visual Studio C++ build tools are required. 1>&2
  exit /b 1
)
for /f "usebackq tokens=*" %%i in (`"%VSWHERE%" -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath`) do set "TEMP_XBOX_VS=%%i"
if not defined TEMP_XBOX_VS (
  echo Visual Studio C++ build tools were not found. 1>&2
  exit /b 1
)
call "%TEMP_XBOX_VS%\VC\Auxiliary\Build\vcvars64.bat" >nul
if errorlevel 1 exit /b 1
where clang++ >nul 2>nul
if errorlevel 1 if exist "%ProgramFiles%\LLVM\bin\clang++.exe" set "PATH=%ProgramFiles%\LLVM\bin;%PATH%"
where clang++ >nul 2>nul
if errorlevel 1 (
  echo Clang is required. Add the LLVM bin directory to PATH. 1>&2
  exit /b 1
)
cmake -S "%~dp0..\tools\xbox" -B "%~dp0..\build\xbox-tools" -G Ninja -DCMAKE_BUILD_TYPE=Release -DCMAKE_C_COMPILER=clang -DCMAKE_CXX_COMPILER=clang++ ^
  -DTEMP_XBOX_SCANNER_ONLY=OFF -DTEMP_XBOX_SOURCE_FINGERPRINT=%TEMP_XBOX_SOURCE_FINGERPRINT% ^
  -U TEMP_XBOX_ZYDIS_SOURCE -U TEMP_XBOX_TOML_INCLUDE -U ZYAN_ZYCORE_PATH
if errorlevel 1 exit /b 1
cmake --build "%~dp0..\build\xbox-tools" --parallel 2
if errorlevel 1 exit /b 1
if "%~1"=="--check" (
  if not defined TEMP_XBOX_PYTHON (
    echo Run this check through py -3 scripts/temp_recomp.py build-xbox-tools --check. 1>&2
    exit /b 1
  )
  "%TEMP_XBOX_PYTHON%" -B "%~dp0..\tests\test_xbox_pipeline.py"
  if errorlevel 1 exit /b 1
)
exit /b 0
