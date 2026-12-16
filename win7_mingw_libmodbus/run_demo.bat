@echo off
setlocal
cd /d "%~dp0"
if not exist bin\demo-server.exe (
  call build.bat
  if errorlevel 1 exit /b 1
)
echo Launching server window. Wait for READY, then press any key here.
start "Dual TCP Server" cmd /k ""%~dp0bin\demo-server.exe" 127.0.0.1"
pause >nul
bin\demo-client.exe --legacy-demo 127.0.0.1
set "RESULT=%ERRORLEVEL%"
echo Client exit code: %RESULT%
pause
exit /b %RESULT%
