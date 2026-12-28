@echo off
setlocal
cd /d "%~dp0"

rem ===== Locate vcvars64.bat =====
if not defined VCVARS (
  set "VSWHERE=%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe"
  if exist "%VSWHERE%" (
    for /f "usebackq delims=" %%i in (`"%VSWHERE%" -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath`) do set "VSINSTALL=%%i"
    if defined VSINSTALL set "VCVARS=%VSINSTALL%\VC\Auxiliary\Build\vcvars64.bat"
  )
)

if not defined VCVARS (
  echo [BluetoothTray] vcvars64.bat was not found.
  echo [BluetoothTray] Install Visual Studio with the "Desktop development with C++" workload,
  echo [BluetoothTray] or set the environment variable VCVARS first, e.g.:
  echo     set VCVARS=C:\Program Files\Microsoft Visual Studio\2022\Community\VC\Auxiliary\Build\vcvars64.bat
  exit /b 1
)
if not exist "%VCVARS%" (
  echo [BluetoothTray] vcvars64.bat does not exist: %VCVARS%
  exit /b 1
)

echo [BluetoothTray] Using build environment: %VCVARS%
call "%VCVARS%" >nul
if errorlevel 1 (
  echo [BluetoothTray] Failed to run vcvars64.bat
  exit /b 1
)

echo [BluetoothTray] Compiling...
pushd "%~dp0src"
rc /nologo /fo app.res app.rc
if errorlevel 1 goto :fail
cl /nologo /O2 /MT /std:c++17 /utf-8 /EHsc /W3 /DUNICODE /D_UNICODE BluetoothTrayDirect.cpp app.res /link /SUBSYSTEM:WINDOWS /OUT:..\BluetoothTray.exe user32.lib shell32.lib advapi32.lib
if errorlevel 1 goto :fail
del /q BluetoothTrayDirect.obj app.res 2>nul
popd

echo.
echo [BluetoothTray] Build OK: %~dp0BluetoothTray.exe
echo [BluetoothTray] Tip: if you cannot see the tray icon, click the expand button on the taskbar to show hidden icons.
exit /b 0

:fail
popd
echo.
echo [BluetoothTray] Build failed. See the error output above.
exit /b 1
