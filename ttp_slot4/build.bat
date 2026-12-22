@echo off
setlocal
gcc -std=c11 -O2 -Wall -Wextra -static -s -finput-charset=UTF-8 -fexec-charset=UTF-8 "%~dp0main.c" -o "%~dp0ttp_slot4.exe" >build.log 2>&1
if errorlevel 1 exit /b 1
"%~dp0ttp_slot4.exe" --self-test
exit /b %errorlevel%
