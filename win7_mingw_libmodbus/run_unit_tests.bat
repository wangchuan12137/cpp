@echo off
setlocal
cd /d "%~dp0"
if not exist bin\unit-test-server.exe (
  call build.bat
  if errorlevel 1 exit /b 1
)
echo Stop the dual TCP demo first. Both examples use TCP 1502.
echo Launching upstream unit test server. Wait about one second, then press any key here.
start "libmodbus Unit Test Server" cmd /k ""%~dp0bin\unit-test-server.exe" tcp 127.0.0.1"
pause >nul
bin\unit-test-client.exe tcp 127.0.0.1
set "RESULT=%ERRORLEVEL%"
echo Unit test client exit code: %RESULT%
pause
exit /b %RESULT%
