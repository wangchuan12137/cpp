# TTP 内核 FIFO 与 TCP 批量上报

此包提供可加入现有内核模块的 FIFO 源码、Linux 用户态批量编码/发送辅助库、以及现有驱动和 server.c 的接入代码段。不包含你的实际 PCI/DMA 驱动或此前未附上的完整 libmodbus 工程。

## 文件

- `kernel/ttp_fifo.c/.h`：生命周期、布局、暂存 entry、入队、read/poll/ioctl。
- `kernel/ttp_fifo_core.h`：entry 布局计算和固定槽环形队列；与主机测试共用。
- `ttp_fifo_uapi.h`：驱动与应用共用的 ioctl、read 结构。
- `kernel/driver_integration.md`：现有驱动每处需要加入的代码。
- `userspace/ttp_batch.c/.h`：批量帧编码、CRC、增量接收校验。
- `userspace/ttp_bulk_sender.c/.h`：单线程非阻塞发送，保存短发送进度。
- `userspace/server_integration.md`：现有 server.c 的修改逻辑。
- `tests/`：布局、容量、环绕、长帧、半包、粘包、CRC、短发送、断连测试。

## entry 的实际内存

每个 word 为 4 字节，内核 FIFO 中使用本机字节序：

```text
word[0]                 sample_time（u32，由调用方约定单位）
word[1]                 node_count
word[2 ... 2+n-1]       node_index[n]
word[2+n ... 2+2*n-1]   buffer_capacity[n]（单位：int 的个数）
word[2+2*n ...]         节点 0、节点 1……的采样 int 数据顺序拼接
```

```text
entry_bytes = 4 × (2 + 2×node_count + Σ buffer_capacity[i])
slots       = FIFO分配字节数 / entry_bytes，向下取整
watermark   = min(向上取整(slots/2), 100)
```

`T_TTP_FIFO_ENTRY` 只是内核中的布局视图，两个指针指向暂存 entry 内的数组，不把指针值传给应用或网络。节点 ID 必须唯一，节点数 1～256，capacity 非负，整条 entry 必须装得下 FIFO。

当前实现把固定 FIFO 容量限制在 `1 ... U32_MAX` 字节内，以匹配读出接口与网络格式的 32 位长度；能否成功分配仍取决于设备实际可用内存。

示例一轮采样数据总计 65536 字节，3 个节点：

```text
entry_bytes = 65536 + 4×(2+2×3) = 65568
FIFO 16 MiB：slots=255，watermark=100
每 60 ms 入一条：首次约 6 秒通知（100 条）
固定 FIFO 本身约能存 15.3 秒采样
```

threshold 的“100”是当前排队条数，不是启动以来累计成功入队总数。半满按能存放的完整槽位计算，尾部放不下一个 entry 的字节不使用。

## 状态与调用顺序

```text
create(固定字节数) -> 布局无效
invalidate()      -> 布局无效，队列清空（可重复）
set_layout()      -> 再次清空，布局有效
fill_node(fifo, time, node, data) × 节点数 -> 下一时间自动提交上一条
停止采样后 -> push(last_time) 提交最后一条 -> 应用排空
```

同一 time 填同一暂存 entry；time 变化时旧 entry 自动入队，然后只清零采样数据区。`cur_entry_valid` 支持所有 u32 时间值，含 0 和 UINT_MAX。未知节点不切换时间，FIFO 满时保留旧 entry 并拒绝新时间的数据。调用者必须检查返回值。最后一条要主动 push，时间必须匹配，不能每轮手动 push 后再依赖自动提交。

布局无效时，数据和查询接口返回错误；只允许 set_layout、invalidate/reset，生命周期操作除外。设置布局失败时不改变调用前状态。如果已先 invalidate，设置失败后仍保持无效。

自动入队或主动 push 达到通知门槛时唤醒 poll 等待者。poll 为水平触发，达到门槛就持续可读。read 不要求达到门槛：有条目就可以读取，方便通知后一直排空；空队列的非阻塞 read 返回 EAGAIN，阻塞 read 等待新条目。

read 返回 `16字节原生头 + 若干完整entry`。原生头为 `generation, entry_bytes, entry_count, reserved=0`，每项 u32。本头只在设备 read 接口使用，不上网络。读取时只在 copy_to_user 全部成功后出队；读锁排除布局切换，防止取得旧大小却读到新布局数据。

reset 是逻辑清空，旧存储区字节不会逐字节擦零，但不能被后续 read 读出。FIFO backing 内存在 create 时分配一次；布局调整时可分配/释放暂存 entry。FIFO 满时不覆盖数据，push 返回 ENOSPC；有空间后可以重新入队。

## 网络格式

配置成功响应完全发出后，1503 切到此批量上报格式；1502 Modbus 不变。这里将用户指定格式作为上报帧本身，不套用旧的 u16 长度帧头。

| 字段 | 字节数 | 内容 |
|---|---:|---|
| fifo_entry_num | 4 | 当前帧条目数，u32，大端 |
| fifo_entry_size | 4 | 每条 entry 的字节数，u32，大端 |
| entries | num × size | 连续条目；每个 32 位 word 转为大端，顺序同内核布局 |
| crc | 4 | IEEE CRC-32，大端 |

帧总长 `12 + num×size` 字节。CRC 覆盖从 num 到最后一个 entry 的所有网络序字节，排除 CRC 自身；多项式/初末值见 `ttp_batch.c`。

一帧内所有条目具有同一布局，下一帧允许换布局。entry 里自带 node_count、节点 ID 和容量，所以接收端不依赖之前一帧的布局。负的 int 采样值以原 32 位位模式传输，接收端按 int32_t 解释。

u32 字段不是“允许无上限分配”：双方仍需协商明确的最大帧长。默认发送辅助缓冲 4 MiB 时，最大上报帧略小于 4 MiB。该帧可远超单个以太网包/MTU，TCP 自动分段，接收端负责按上表重组。

## 验证和使用范围

```sh
make test                         # 主机测试，使用 ASan/UBSan
make                              # 本机用户态辅助库
make clean
make CROSS_COMPILE=aarch64-linux-gnu-  # AArch64 用户态辅助库
make kernel-check KDIR=/your/prepared/kernel/build ARCH=arm64 CROSS_COMPILE=aarch64-linux-gnu-
```

随包内核 Makefile 只生成无硬件操作的编译检查模块；实际部署请按 driver_integration.md 合入原驱动。

内核源码面向 Linux 5.4+ 常用 API，本次以 Debian Linux 6.12 头文件做模块编译检查，未在你的 ARM 板卡、BSP 或实际驱动中加载运行。主机测试不能替代目标板的 IRQ/DMA 并发和吞吐测试。

## 数据完整性边界

理想链路下约 1.09 MB/s，100 Mbps 有线网络通常有足够带宽，但仍需实测 CPU 拷贝/CRC 和接收端持续处理能力。生产速度超过长期消费速度时，任何有限 FIFO 都会满。

本实现按指定策略：满后拒绝新入队、保留已排队数据，不覆盖；网络错误后停止继续读取。未实现断网持久化、重连重发或应用层落盘确认。send 成功只表示进入本机 TCP 发送队列，不保证接收应用已保存。

应用正常结束前若要保留尾部数据，先停止并同步采样、push 最后一个暂存 entry，再主动排空，不等待半满/100 条通知。若改布局时还想丢弃已取出的用户态旧批次，应由双方重置会话；内核 invalidate 只能清空内核队列。
