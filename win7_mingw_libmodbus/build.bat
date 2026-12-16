@echo off
setlocal
cd /d "%~dp0"
if defined MINGW_ROOT set "PATH=%MINGW_ROOT%\bin;%PATH%"
where gcc.exe >nul 2>nul
if errorlevel 1 (
  echo GCC not found. Set MINGW_ROOT=C:\mingw32 or add C:\mingw32\bin to PATH.
  exit /b 1
)
where ar.exe >nul 2>nul
if errorlevel 1 (
  echo ar.exe not found in PATH.
  exit /b 1
)
if not exist build mkdir build
if not exist bin mkdir bin
set "FLAGS=-std=gnu99 -O2 -g -Wall -Wextra -Wno-error=incompatible-pointer-types -D_WIN32_WINNT=0x0601 -DWINVER=0x0601 -D__USE_MINGW_ANSI_STDIO=1 -Iconfig -Ivendor\libmodbus\src -Isrc -include config/config.h"
set "LINK=-static -static-libgcc -Wl,--major-os-version,6,--minor-os-version,1,--major-subsystem-version,6,--minor-subsystem-version,1"
gcc --version
for %%F in (modbus modbus-data modbus-tcp modbus-rtu) do (
  gcc %FLAGS% -c vendor\libmodbus\src\%%F.c -o build\%%F.o
  if errorlevel 1 goto failed
)
ar rcs build\libmodbus.a build\modbus.o build\modbus-data.o build\modbus-tcp.o build\modbus-rtu.o
if errorlevel 1 goto failed
for %%F in (net protocol modbus_codec fifo_reports capture server client) do (
  gcc %FLAGS% -c src\%%F.c -o build\%%F.o
  if errorlevel 1 goto failed
)
gcc %LINK% build\server.o build\modbus_codec.o build\net.o build\protocol.o build\libmodbus.a -lws2_32 -o bin\demo-server.exe
if errorlevel 1 goto failed
gcc %LINK% build\client.o build\fifo_reports.o build\capture.o build\net.o build\protocol.o build\libmodbus.a -lws2_32 -o bin\demo-client.exe
if errorlevel 1 goto failed
gcc %FLAGS% -include config\unit-port.h upstream-demo\unit-test-server.c build\libmodbus.a %LINK% -lws2_32 -o bin\unit-test-server.exe
if errorlevel 1 goto failed
gcc %FLAGS% upstream-demo\unit-test-client.c build\libmodbus.a %LINK% -lws2_32 -o bin\unit-test-client.exe
if errorlevel 1 goto failed
if /i "%~1"=="pristine" (
  gcc %FLAGS% vendor\libmodbus\tests\unit-test-client.c build\libmodbus.a %LINK% -lws2_32 -o bin\unit-test-client-pristine.exe
  if errorlevel 1 goto failed
)
echo BUILD PASS. Executables are in bin\ .
exit /b 0
:failed
echo BUILD FAILED.
exit /b 1
