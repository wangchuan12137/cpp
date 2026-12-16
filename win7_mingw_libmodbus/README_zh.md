# Win7 + MinGW-w64：FIFO 接收记录版

新版默认对接 Linux FIFO 批量帧，逐条解析并写入二进制和 CSV 索引。按 R 开始/重新开始，按 S 停止写盘，停止时 TCP 继续接收。每次记录新建目录，周期连续性从本次第一条重新建立。

**先读 [FIFO_RECORDING_zh.md](docs/FIFO_RECORDING_zh.md)**，包括新帧格式、全局控制变量、文件布局和验证范围。连接设备：`run_fifo_client.bat 10.135.46.60`。原本地演示用 `run_demo.bat`，或 `bin\demo-client.exe --legacy-demo 127.0.0.1`。

以下保留原工程说明；原小帧演示协议不是新版默认的 FIFO 批量协议。

本工程提供两个可分别运行的演示：GitHub libmodbus 的 unit-test-server/client 本机互联，以及按需求编写的 1502＋1503 双 TCP client/server。`demo-server.exe` 在 PC 上模拟单片机；无需真实单片机即可验证协议。

## 1. 下载适合 Win7 的 MinGW

建议使用历史版 **MinGW-w64 GCC 8.1.0 / i686 / win32 threads / dwarf / runtime v6**，32 位工具链可在 32 位和 64 位 Win7 上运行，生成 32 位程序。

**[下载 i686-8.1.0-release-win32-dwarf-rt_v6-rev0.7z](https://sourceforge.net/projects/mingw-w64/files/Toolchains%20targetting%20Win32/Personal%20Builds/mingw-builds/8.1.0/threads-win32/dwarf/i686-8.1.0-release-win32-dwarf-rt_v6-rev0.7z/download)**

[SourceForge 原项目目录](https://sourceforge.net/projects/mingw-w64/files/Toolchains%20targetting%20Win32/Personal%20Builds/mingw-builds/8.1.0/threads-win32/dwarf/)，文件发布于 2018-05-24，页面显示约 45.1 MB。已实际下载并核对为 7z 文件。本次文件 SHA-256：

```text
28d0a0608d9524868f7feaf9f9ec5daf69669076eafc9e776af02d60ebfba93c
```

请按上面的准确文件名下载，不要点 SourceForge 顶部的 “Download Latest Version”，那里可能是运行库源码。这个独立压缩包不需要在线安装器，也不需要新版 MSYS2。[MSYS2 当前版本已不支持在 Win7 上运行](https://www.msys2.org/docs/windows_support/)。

用 7-Zip 解压，把其中 `mingw32` 文件夹放到 `C:\mingw32`，确认 `C:\mingw32\bin\gcc.exe` 存在。打开 **cmd.exe**：

```bat
set "PATH=C:\mingw32\bin;%PATH%"
gcc --version
gcc -dumpmachine
```

应看到 GCC 8.1.0 和 `i686-w64-mingw32`。也可以通过 `set "MINGW_ROOT=C:\mingw32"` 让构建脚本设置 PATH。工程建议解压到 `C:\modbus_demo\win7_mingw_libmodbus`，便于复制命令。

## 2. 一次编译全部程序

```bat
cd /d C:\modbus_demo\win7_mingw_libmodbus
set "MINGW_ROOT=C:\mingw32"
build.bat
```

只需要工具链自带的 gcc、ar 和 Windows cmd；无需 make、CMake、MSYS、autoconf 或预装 libmodbus。源码、配置头和库都已随包提供。`build.bat` 返回 0 并打印 `BUILD PASS` 后，在 `bin` 下生成四个程序：

| 程序 | 作用 |
|---|---|
| `unit-test-server.exe` | libmodbus 原版测试服务端 |
| `unit-test-client.exe` | 本机演示适配版单元测试客户端 |
| `demo-server.exe` | 新双 TCP 单线程非阻塞服务端 |
| `demo-client.exe` | 新双 TCP 上位机客户端 |

随包的预编译 EXE 信息、构建工具和验证范围见 [验证报告](docs/VALIDATION_zh.md)。如果需要在自己的 Win7 上确认完整构建流程，请用上面的 GCC 8.1.0 重新构建。源码以 Win7 API 和 MSVCRT 为目标；这里没有真实 Win7 物理机/虚拟机实测结果。

## 3. 先跑 libmodbus 单元测试互联

关闭占用 1502 的其他示例，在第一个 cmd 窗口执行：

```bat
bin\unit-test-server.exe tcp 127.0.0.1
```

原版服务端在等待连接时可能没有输出。在第二个 cmd 窗口执行：

```bat
bin\unit-test-client.exe tcp 127.0.0.1
echo %ERRORLEVEL%
```

正常结尾为 `ALL TESTS PASS WITH SUCCESS.`，退出码为 0；服务端随后退出。也可以双击 `run_unit_tests.bat`，等约一秒后按键启动客户端。

**本机演示默认跳过原版依赖公网 `1.2.3.4` 的连接超时用例**，会明确打印 SKIP；其他原版测试继续运行。原版文件完整保存在 `vendor/libmodbus/tests`，差异及原版构建命令见 [来源与适配说明](docs/UPSTREAM_zh.md)。

## 4. 再跑新双 TCP demo

第一个 cmd：

```bat
bin\demo-server.exe 127.0.0.1
```

看到 `READY` 后，在第二个 cmd 执行：

```bat
bin\demo-client.exe --legacy-demo 127.0.0.1
echo %ERRORLEVEL%
```

也可双击 `run_demo.bat`。默认完成 20 次采样，上报阶段约 4 秒，两端均以 0 正常退出。预期看到：

```text
Config response: count=5 status=1 actual_sum=150
Config response: count=5 status=0 actual_sum=150
CONFIG PASS: applied after identical retry
register[0] write=1000 read=1000 PASS
...
register[9] write=1009 read=1009 PASS
Quantity=0 -> remote exception 0x03 PASS
MODBUS PASS: all 10 registers verified, connection usable after exceptions
[business] latest_seq=3 ... overwritten_since_print=2
...
[business final] latest_seq=20 value=20 ...
[client] NORMAL EXIT: received=20 latest=20
```

业务打印的具体序号随操作系统调度略有变化。服务端也应打印 `NORMAL EXIT: samples=20, both peers closed`。

## 5. 在两台电脑之间运行

服务端：`bin\demo-server.exe 0.0.0.0`；客户端：`bin\demo-client.exe 192.168.1.100`，将地址改为服务端的实际 IPv4。Windows 防火墙如弹出提示，允许此程序在相应网络通信；服务端需能接收 TCP 1502、1503。默认绑定 127.0.0.1 时只允许本机连接。程序参数使用数字 IPv4。

## 6. 源码入口与检查

| 文件/目录 | 内容 |
|---|---|
| `src/server.c` | 静态设备寄存器、配置状态机、交替轮询、200ms 任务、正常退出 |
| `src/client.c` | 阻塞配置等待、原样重发、10 个寄存器验证、最新缓存、700ms 读取 |
| `src/net.c` | Winsock/POSIX 适配、部分收发、缓冲、错误处理 |
| `src/protocol.c` | 自定义帧、大小端、CRC32 |
| `src/modbus_codec.c` | libmodbus 内存响应编码适配 |
| `src/settings.h` | 端口、周期、采样次数 |
| `tests/integration.py` | 真实 socket 集成测试，可选 Python 3.8+ |

完整帧格式、同步方式、异常处理、缓存覆盖和退出顺序见 [协议说明](docs/PROTOCOL_zh.md)。默认演示不需要 Python。若 Win7 已安装兼容该系统的 Python 3.8，可执行 `python tests\integration.py`。

`gcc not found` 时检查 PATH；`bind/listen` 报错时检查是否有旧示例占用端口；`connect` 失败时先确认服务端 READY。运行中关闭任一端，会让另一端报告断连并以非零状态退出。配置阶段按需求没有应用层超时，静默断网时可能继续等待系统 TCP 的错误通知。
