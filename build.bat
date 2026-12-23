@echo off
setlocal
for /f "usebackq tokens=*" %%i in (`"%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe" -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath`) do set "VS=%%i"
if not defined VS (
  echo Visual Studio with C++ tools was not found.
  exit /b 1
)
call "%VS%\VC\Auxiliary\Build\vcvars64.bat" >nul || exit /b 1
cmake -S "%~dp0." -B "%~dp0build" -G Ninja -DCMAKE_BUILD_TYPE=Release || exit /b 1
cmake --build "%~dp0build" || exit /b 1
echo Built %~dp0build\LOS-Xiaomi17Ultra-Flasher.exe
for /f "tokens=3" %%v in ('findstr /c:"define APP_VERSION_STR" "%~dp0src\version.h"') do echo Release copy %~dp0build\release\LOS-Xiaomi17Ultra-Flasher-%%~v.exe
