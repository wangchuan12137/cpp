# Win7 FIFO 批量接收与硬盘记录

这一版修改 `src/client.c` 的 `receive_reports()`，对接 Linux FIFO 批量上报。原有 `demo-server.exe` 是旧小帧协议，使用 `--legacy-demo` 才能与它联调。

## 运行

在工程目录打开 cmd，连接已完成配置、正在采样的设备：

```bat
bin\demo-client.exe 10.135.46.60
```

也可以运行 `run_fifo_client.bat 10.135.46.60`。不提供 IP 时使用 `src/settings.h` 的 `DEFAULT_SERVER_IP`（默认为回环地址）。目标设备应同时提供 1502 Modbus 和 1503 批量上报连接。

默认自动开始记录。接收期间：

- R：开始/重新开始记录；每次都是独立新目录，第一条接受的完整 entry 建立新的周期基准。
- S：停止记录，刷新并关闭文件；TCP 接收、校验和解析仍继续，停止期间的数据不写盘。
- 服务端正常关闭 1503：刷新并关闭文件后退出；残留半帧则报告截断错误。

默认真实设备模式不会运行旧 `configure_device()` 的强制失败重试，也不会执行旧 demo 的寄存器写入测试，以免修改真实硬件。设备配置通过你已有的设备配置流程完成。本次未臆造配置帧或配置状态寄存器地址；将现有配置发送逻辑接入时，应与接收器一起放在同一事件循环中。

原来的演示仍可以运行：

```bat
run_demo.bat
rem 等价客户端命令：
bin\demo-client.exe --legacy-demo 127.0.0.1
```

旧模式保留原来的 20 周期、配置重试和最新值显示，不承担 FIFO 大批次记录。

## 控制变量和调用接口

`src/capture.c` 定义全局变量：

```c
volatile LONG g_record_enabled = CAPTURE_AUTO_START; /* Win7 */
```

1 表示请求写盘，0 表示停止。多线程调用方应使用：

```c
capture_start(); /* 修改全局变量，并请求新会话；重复调用也重新开始。 */
capture_stop();  /* 修改全局变量，并请求关闭当前会话。 */
```

二者用临界区保护请求，不在控制线程中操作文件。接收线程在下一次同步点/完整 entry 边界执行请求。仅直接修改全局变量无法识别两次检查之间迅速发生的 0→1，所以需要“每次启动都是新的开始”时使用上述接口。

`capture_control_init()` 已在 main 调用；退出前须保证其他控制线程不再调用接口。R/S 使用同一组接口。停止写盘不会关闭 TCP，不会清空尚未收齐的半帧。

每次启动重置首周期、最后周期和记录计数，保留设备给出的原始 uint32 周期，另保存从 0 开始的相对周期。每次记录期间要求周期严格逐次加 1；缺号、重复或倒序均报错并退出，不自动补零或静默跳过。不考虑 uint32 回绕。重新开始允许第一周期是任意 uint32，不要求从 0/1 开始。

“重新开始”的边界是应用接受的下一条完整 entry，不代表远端 FIFO 和网络中旧数据已被清空。当前已经缓存但尚未处理的数据仍按完整帧解析；需要设备重新采样时，须另外使用设备配置协议协调。

## TCP 特性

1503 仅接收以下上报格式，所有字段为大端：

```text
u32 entry_count + u32 entry_bytes + entry_count * entry_bytes 字节 + u32 CRC
```

CRC 为 IEEE CRC-32，覆盖 8 字节头和全部 entry，排除末尾 CRC。

每条 entry：

```text
u32 cluster_cycle
u32 node_count
int32 node_id[node_count]
u32 sample_count[node_count]
int32 samples[所有节点按顺序拼接]
```

接收器保留 used 字节，下次 recv 追加到剩余空间；不足帧头/帧体继续等待，粘包循环消费。长度先做上限和乘法溢出检查，一帧最大默认 16 MiB。当前完整批次通过 CRC 和所有 entry 布局校验后，才逐条写盘；106 条不是上限，也不固定按 100 条拆帧。

EAGAIN/WSAEWOULDBLOCK 和 EINTR 不丢弃已收数据。连接关闭但留下半帧、连接复位、非法长度/布局/CRC 都报告错误。CRC 错误不猜测重新同步，因为当前协议没有魔数。TCP ACK 由系统处理，不发送应用层确认；断线不会自动重连或续传，重新运行创建新记录会话。

接收和落盘在同一线程，未使用最新值覆盖缓存，也未创建无限内存队列。磁盘慢时 TCP 会施加背压，远端有限 FIFO 仍可能满；完整性取决于持续写盘速度和远端缓冲。磁盘错误立即报错并关闭客户端连接，不宣称记录成功。

## 记录目录

默认相对于程序工作目录：

```text
captures/
  session_<启动时间秒>_<进程ID>_<会话编号>/
    samples.bin
    index.csv
```

通过创建全新目录避免覆盖旧记录。`src/settings.h` 可以修改：

```c
#define CAPTURE_DIRECTORY "captures"
#define CAPTURE_AUTO_START 1
#define CAPTURE_SYNC_EACH_BATCH 1
#define FIFO_MAX_FRAME_BYTES (16U * 1024U * 1024U)
```

绝对路径示例：`"D:\\ttp_capture"`。目录的上级目录必须存在。

## 二进制格式（全部小端，无结构体填充）

16 字节文件头：

```text
8字节 ASCII "TTPCAP01"
u32 文件版本 = 1
u32 文件头字节数 = 16
```

之后连续存放采样记录：

```text
u32 record_bytes       // 包括本字段的整条记录大小
u32 cluster_cycle      // 原始设备周期
u32 relative_cycle     // 相对本次会话第一周期，从 0 开始
u32 node_count
对每个节点依次：
    int32 node_id
    u32 sample_count
    int32 samples[sample_count]
```

这是解析并转换字节序之后的结构化数据，不是原始 TCP 字节直接存档。节点编号和采样值保留有符号 int32 位模式。文件偏移使用 uint64 跟踪，支持超过 4 GiB 的记录文件；需要目标文件系统支持相应大小。

CSV 每节点一行：

```text
record_no,cluster_cycle,relative_cycle,node_id,sample_count,data_offset
```

record_no 从 1 开始；data_offset 是该节点第一个采样值在 samples.bin 中的绝对字节偏移。容量为 0 的节点仍记录元数据，后面没有采样值。

每个完整 TCP 批次处理完后，先 fflush/_commit 数据文件，再刷新索引；停止/重新启动/退出也检查刷新和关闭错误。`CAPTURE_SYNC_EACH_BATCH=0` 时仍 fflush，但不调用 OS 提交，速度与持久化要求由实际磁盘决定。异常断电或进程被强杀可能留下最后一条不完整记录，读取工具会报告截断。

## 查看或导出

可选工具，客户端本身不依赖 Python：

```bat
python tools\read_capture.py captures\session_...
python tools\read_capture.py captures\session_... --export-csv values.csv
```

导出的 values.csv 每个采样值一行，含原周期、相对周期、节点号、采样索引和 int32 值。支持 Python 3.8+（Win7 可用 Python 3.8）。

## 构建和验证

仍使用 `build.bat`，Makefile 也已增加 fifo_reports/capture 对象。Win7 构建推荐沿用原工程的 MinGW-w64 GCC 8.1 工具链。

本次在 Linux 上运行实际 TCP 客户端测试（含落盘结果逐值核对），并使用 MinGW-w64 交叉构建 32 位 Windows EXE；PE 的 OS/subsystem 版本为 6.1，直接依赖仅 KERNEL32.dll、msvcrt.dll、WS2_32.dll。没有可用的 Win7 实机/Wine，因此不声称已经在 Win7 实机执行。
