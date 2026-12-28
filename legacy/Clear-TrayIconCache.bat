@echo off
reg delete "HKCU\Control Panel\NotifyIconSettings\10180467143614747377" /f
echo.
echo Done. Please start BluetoothTray.exe again.
pause
