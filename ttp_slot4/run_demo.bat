@echo off
setlocal
set "EXE=%~dp0bin\ttp_slot4_x64.exe"
if /i "%PROCESSOR_ARCHITECTURE%"=="x86" if not defined PROCESSOR_ARCHITEW6432 set "EXE=%~dp0bin\ttp_slot4_x86.exe"
if exist "%~dp0ttp_slot4.exe" set "EXE=%~dp0ttp_slot4.exe"
if not exist "%EXE%" (
    call "%~dp0build.bat" || exit /b 1
    set "EXE=%~dp0ttp_slot4.exe"
)
"%EXE%" --self-test || exit /b 1
"%EXE%" --single || exit /b 1
"%EXE%" --batch || exit /b 1
exit /b 0
