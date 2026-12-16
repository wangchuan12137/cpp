# FIFO 记录版验证范围

## 实际完成的验证

- Linux 本机 GCC 14.2.0 构建四个程序，新增客户端源文件也通过 -Wall -Wextra -Werror 编译。
- 原演示/上游本机流程：16 项 integration.py 测试通过；客户端使用 --legacy-demo。
- FIFO 记录：9 项 recording.py 测试通过，包括 106 条大 entry（单条 65552 字节）、TCP 拆分/粘连、合法 int32 极值、动态节点布局、CRC 错误、长度越界、非法节点容量和重复节点、缺号/重复周期、EOF 截断、RST、停止期间继续接收、半帧期间重新开始、多次启动各自新文件，以及读取工具导出 CSV。
- 前 8 项 TCP/记录用例额外使用 AddressSanitizer + UndefinedBehaviorSanitizer + 泄漏检测执行，无报告。导出工具用例单独执行通过。
- 测试以真实 socket 和真实客户端进程完成，对二进制记录、周期基准、CSV 偏移和全部采样值进行校验，不仅检查退出码。
- MinGW-w64 i686 GCC 14-win32 构建 32 位 PE EXE；目标 OS/subsystem 版本 6.1。
- EXE 直接依赖 KERNEL32.dll、msvcrt.dll、WS2_32.dll，未依赖 UCRT、libgcc DLL、libwinpthread DLL 或 libmodbus DLL。
- 修正旧 libmodbus 在 Winsock 下把 socket 数值与 FD_SETSIZE 比较的问题；POSIX 数值检查保留。

## 没有完成的验证

没有可用 Win7 实机或 Wine 环境，未声称 Windows 实机执行通过。没有目标板长时间采样或真实硬盘吞吐验收。周期不考虑回绕，网络没有自动重连/续传；源端已经丢弃的数据不能在接收端补回。

## 复现

```sh
make
python3 tests/integration.py
python3 tests/recording.py
```

Win7 按 README 安装原推荐 MinGW GCC 8.1 工具链，再执行 build.bat。预编译 EXE 来自上述 MinGW 交叉编译器，未声称本次已使用 Windows 原生 GCC 8.1 构建。

新的测试/构建记录位于 logs/recording-validation/。旧日志不作为本次记录版的验证证据。
