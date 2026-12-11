# server.c 修改位置

本页的变量名对应已有服务器的含义；原项目文件不在本次工作区，因此不能给出准确行号。`ttp_bulk_sender.c` 和 `ttp_batch.c` 是可直接编译的实现。下面代码段接入已有单线程 select 循环，不需要单独启动发送线程。

## 1. 头文件和服务器状态

```c
#include <errno.h>
#include <fcntl.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>
#include <sys/ioctl.h>
#include "ttp_fifo_uapi.h"
#include "userspace/ttp_bulk_sender.h"

/* 加入服务器结构体 */
int fifo_fd;
int fifo_watch_enabled;
int bulk_started;
struct ttp_bulk_sender bulk;
```

`fifo_fd` 只接收内核数据；1503 的 socket 发送批量帧；1502 的 Modbus 处理继续使用原代码。

## 2. 初始化

```c
server->fifo_fd = open("/dev/ttp", O_RDONLY | O_NONBLOCK);
if (server->fifo_fd < 0) {
    perror("open /dev/ttp");
    /* 进入原有错误清理分支 */
}
if (ttp_bulk_init(&server->bulk, 4U * 1024U * 1024U) < 0) {
    perror("ttp_bulk_init");
    /* 关闭 fifo_fd，再进入原有错误清理分支 */
}
server->fifo_watch_enabled = 0;
server->bulk_started = 0;
```

设备路径改成你的实际字符设备。4 MiB 是**用户态单个批次缓冲**，不等于内核 FIFO 容量；至少要容纳 `16 + 一条最大 entry 的字节数`。容纳不下时驱动返回 `EMSGSIZE`，不会出队。发送辅助函数要求设备 fd 为非阻塞模式。

## 3. 在 handle_configuration() 真正应用配置的分支设置布局

继续保留第一次故意校验失败、第二次真实校验的行为。只在真正通过校验后设置布局。若驱动已由内核采样控制路径设置好布局，就只调用 GET_INFO 确认，不要重复设置。

用户态设置布局示例：

```c
int32_t ids[]  = {1, 2, 3};
int32_t caps[] = {4096, 4096, 8192};
struct ttp_fifo_layout_request request = {
    .node_count = 3,
    .reserved = 0,
    .node_index_ptr = (uint64_t)(uintptr_t)ids,
    .buffer_capacity_ptr = (uint64_t)(uintptr_t)caps,
};

if (ioctl(server->fifo_fd, TTP_FIFO_IOC_INVALIDATE) < 0)
    /* 配置失败，不能返回应用成功 */;

if (ioctl(server->fifo_fd, TTP_FIFO_IOC_SET_LAYOUT, &request) < 0)
    /* 配置失败，不能返回应用成功 */;

/* 按原协议排队“配置成功响应”，此时先不要发送批量数据。 */
```

示例数组应替换成从配置解析出的数组。操作硬件的驱动必须在自己的配置锁下协调停止/同步采样和布局切换；裸 FIFO ioctl 只保证内存安全，不会替你停止 DMA。

若通常已先 INVALIDATE，SET_LAYOUT 中的再次清空仍然保留。失效后设置失败时，布局继续无效。

在配置成功响应已经由旧的发送缓冲完全发出后，启用批量阶段：

```c
/* 同时满足：配置已真实应用，配置成功响应已完全发送。 */
server->bulk_started = 1;
server->fifo_watch_enabled = 1;
```

这里的阶段切换必须由原配置状态机判断，不能在第一次故意校验失败的响应之后启用。

## 4. 原 select() 调用之前

保留监听 socket、Modbus socket、以及配置阶段的数据 socket 收发处理。批量上报进入运行阶段后，按下面逻辑添加描述符：

```c
/* 必须在 select 之前准备下一批。
 * 否则上一批发完而队列又低于门槛时，可能没有事件来推动继续排空。
 */
if (server->bulk_started && server->bulk.draining &&
    !ttp_bulk_pending(&server->bulk)) {
    if (ttp_bulk_read(&server->bulk, server->fifo_fd) < 0) {
        if (errno == ENODATA) {
            server->fifo_watch_enabled = 0;
        } else {
            fprintf(stderr, "FIFO read/encode failed: %s\n", strerror(errno));
            /* 进入原有错误退出分支。 */
        }
    }
}

/* 放在本轮 FD_ZERO、原有 add_socket 之后，select() 之前。 */
if (server->bulk_started && server->fifo_watch_enabled &&
    !server->bulk.draining && !ttp_bulk_pending(&server->bulk)) {
    FD_SET(server->fifo_fd, &reads);
    if (server->fifo_fd > max_fd)
        max_fd = server->fifo_fd;
}

if (server->bulk_started && ttp_bulk_pending(&server->bulk)) {
    FD_SET(data_socket, &writes); /* data_socket 是已 accept 的 1503 socket。 */
    if (data_socket > max_fd)
        max_fd = data_socket;
}
```

Linux select 的 `nfds` 传 `max_fd + 1`。确保所有 fd 小于 FD_SETSIZE；若现有程序可能超过，统一换 poll/epoll。

运行阶段只让 `ttp_bulk_flush()` 向 1503 发送批量帧，不能再调用旧的周期上报 `stream_queue()`，也不能插入旧格式响应到一帧的中间。该版本在初次配置成功后进入纯批量上报阶段；如果需要重新执行网络配置交互，应停止运行阶段并建立双方约定的配置阶段。

## 5. select() 返回后

先按原有代码处理 Modbus 接收/响应和连接断开，再加入：

```c
if (server->bulk_started && server->fifo_watch_enabled &&
    FD_ISSET(server->fifo_fd, &reads)) {
    ttp_bulk_begin_drain(&server->bulk);
}

if (server->bulk_started && FD_ISSET(data_socket, &writes)) {
    if (ttp_bulk_flush(&server->bulk, data_socket, 64U * 1024U) < 0) {
        fprintf(stderr, "TCP 1503 send failed: %s\n", strerror(errno));
        /* 进入原有连接/程序错误退出分支，停止从 FIFO 继续读取。 */
    }
}
```

`draining` 一直保留到设备 read 返回 EAGAIN。FIFO 首次就绪后，下轮循环在 select 之前读批次并登记 socket 可写事件；因此剩余数据即使低于半满，也会继续排空。每轮最多发送 64 KiB，避免单次发送循环长期占用线程。一次较大的 read/CRC 转换仍有 CPU 开销；对 Modbus 响应时间要求很严时，应缩小单批缓冲或把批次准备交给工作线程。

从 FIFO 一直读到空并不等于一个 read 读尽无限增长的数据：每次读取一个缓冲容纳得下的批次，保留并发送完，再读取下批。这样占用的用户态内存有上限。发送积压时不会继续从内核取数据。

删除旧 `200 ms` 采样上报定时器和旧递增数据生成逻辑。这里不周期读取 FIFO，设备的就绪条件驱动首次读取；`draining` 负责把本轮通知后的剩余条目继续取完。select 自身可保留原有周期任务超时，它不是 FIFO 读取周期。

若应用在运行阶段观察到布局失效，应在明确完成新布局设置后重新启用 `fifo_watch_enabled`。不要不断查询无效布局或一直监听其 POLLERR。旧批次已读入用户态的部分默认继续作为旧批次发送；重置 FIFO 无法撤回已经进入 TCP 的字节。若要求接收端立刻丢弃所有旧数据，需要双方关闭连接并重新配置。

## 6. TCP 断连和退出

1503 保留原来的可读监视，用 `recv()` 的 0 返回识别对端正常关闭，接收错误按原逻辑处理。运行阶段不发送应用层确认。TCP 自带的 ACK 仍然存在。

不能仅靠 send 错误保证瞬间发现断网；拔线或对端消失可能要等 TCP 重传/keepalive 才报错。在报错前，内核 FIFO 仍会按容量接收采样；满后 push 返回 ENOSPC，不覆盖旧条目。

你的“网络故障后停止入满 FIFO”策略意味着后续采样不会再被保存，不能同时承诺故障期间仍完整保留全部采样。这里按你的故障策略执行。

退出清理：

```c
ttp_bulk_destroy(&server->bulk);
if (server->fifo_fd >= 0)
    close(server->fifo_fd);
/* 再执行原有 close socket / modbus_free / modbus_mapping_free 等。 */
```

正常计划停止时，先协调驱动停止并同步采样，并在驱动中用 `ttp_fifo_push(fifo, last_time)` 提交最后一条暂存 entry（队列满则由应用先读取、再重试），再调用 `ttp_bulk_begin_drain()` 排空剩余队列，发送最后一个批次完成后再关 socket。否则低于通知门槛的尾部条目会留在 FIFO 中。客户端使用 recv()==0 识别整个上报过程结束；此协议没有额外结束帧。

日志写到 stderr；如果需要从设备串口输出，把应用 stderr 指向实际串口或 `/dev/console`，具体由设备服务启动方式决定。

## 7. 编译链接

```sh
make
# 交叉编译用户态辅助库：
make clean
make CROSS_COMPILE=aarch64-linux-gnu-
```

已有 demo-server 的链接命令在目标对象之后加 `libttp_bulk.a`，并加入本目录头文件搜索路径，例如：

```makefile
demo-server: demo-server.o net.o protocol.o
	$(CC) $(LDFLAGS) -o $@ $^ /path/to/ttp_fifo/libttp_bulk.a $(LIBS)
```

库必须与 demo-server 使用同一个目标平台工具链。`LIBS` 保留原 libmodbus 和其他依赖。

## 8. 接收端必须同步修改

旧 `frame_parse()` 如果仍用 u16 长度或小接收缓冲，不能接收这些批量帧。配置阶段照旧；收到配置成功后，切到新批量解析器。

`ttp_batch_peek(rx, used, limit, &view)`：

- 返回 0：还没收到完整一帧，继续 recv；拿到 8 字节头后 view.frame_bytes 给出所需长度。
- 返回 1：CRC 和各条目布局已经校验，通过 `rx+8` 访问条目；处理后消费 view.frame_bytes 字节，继续解析粘在后面的下一帧。
- 负数：长度/CRC/内容错误，报错并关闭连接；本格式没有帧头标记，不做猜测式重新同步。

接收缓冲须按受限长度增长；limit 必须与发送端批次上限匹配。先处理一帧再处理下一帧，可以避免无限累积。recv()==0 时如果还留有不完整帧，应报告传输被截断。
