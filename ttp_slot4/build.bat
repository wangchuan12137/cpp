@echo off
setlocal
cd /d "%~dp0"
gcc -std=c11 -O2 -Wall -Wextra -static -s -finput-charset=UTF-8 -fexec-charset=UTF-8 main.c -o ttp_slot4.exe
if errorlevel 1 exit /b 1
ttp_slot4.exe --self-test
exit /b %errorlevel%
