@echo off
REM Close the Arduino IDE, then run this from the FED4 checkout.
REM Optional: link-arduino-library.cmd -Link "C:\...\libraries\FED4" -Target "E:\...\FED4"
setlocal
powershell.exe -NoProfile -ExecutionPolicy Bypass -File "%~dp0link-arduino-library.ps1" %*
exit /b %ERRORLEVEL%
