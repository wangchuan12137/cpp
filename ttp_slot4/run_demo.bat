@echo off
setlocal
cd /d "%~dp0"
set "EXE=bin\ttp_slot4_x64.exe"
if /i "%PROCESSOR_ARCHITECTURE%"=="x86" if not defined PROCESSOR_ARCHITEW6432 set "EXE=bin\ttp_slot4_x86.exe"
if exist ttp_slot4.exe set "EXE=ttp_slot4.exe"
if not exist "%EXE%" (
    call build.bat
    if errorlevel 1 goto failed
    set "EXE=ttp_slot4.exe"
)
"%EXE%" --self-test || goto failed
"%EXE%" --single --quiet || goto failed
"%EXE%" --batch --quiet || goto failed
echo Done. See single.csv, batch.csv and batch_report.md in this folder.
pause
exit /b 0
:failed
echo Simulation failed.
pause
exit /b 1
