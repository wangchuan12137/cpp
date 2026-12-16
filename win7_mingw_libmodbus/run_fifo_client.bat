@echo off
setlocal
cd /d "%~dp0"
if not exist bin\demo-client.exe (
  call build.bat
  if errorlevel 1 exit /b 1
)
echo R=start or restart recording, S=stop recording.
bin\demo-client.exe %*
set "RESULT=%ERRORLEVEL%"
echo Client exit code: %RESULT%
pause
exit /b %RESULT%
