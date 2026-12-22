@echo off
setlocal
gcc -std=c11 -O2 -Wall -Wextra -static -s -finput-charset=UTF-8 -fexec-charset=UTF-8 "%~dp0main.c" -o "%~dp0main.exe" >build.log 2>&1
if errorlevel 1 (
    echo Build failed. See build.log.
    exit /b 1
)
echo Updated main.exe and build.log.
"%~dp0main.exe" --self-test
exit /b %errorlevel%
