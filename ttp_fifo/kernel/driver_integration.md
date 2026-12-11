# 接入现有 ttp 驱动

这里给出加入现有驱动的代码段，不替换你已有的 PCI/DMA/寄存器操作。假设设备只有一份 FIFO；多设备应把指针放进各自的设备结构体。

## 1. 声明和模块生命周期

```c
#include "ttp_fifo.h"
#include <linux/err.h>

static struct ttp_fifo *g_ttp_fifo;
```

在模块初始化、启用采样之前调用一次，示例容量 16 MiB：

```c
g_ttp_fifo = ttp_fifo_create(16U * 1024U * 1024U);
if (IS_ERR(g_ttp_fifo))
    return PTR_ERR(g_ttp_fifo);
```

初始化后的布局是无效的。后续模块初始化失败时，也要调用 `ttp_fifo_destroy(g_ttp_fifo)` 清理。

卸载模块时，先禁止新访问、停止采样，并等待 IRQ、tasklet、工作队列及现有读者退出，再调用：

```c
ttp_fifo_destroy(g_ttp_fifo);
```

不能在生产者仍可能使用指针时销毁 FIFO。现有 `.owner = THIS_MODULE` 应保留。

## 2. 失效、设置新布局

以下代码在**进程上下文**执行。真实驱动先暂停生产者并等待本轮采样结束，再修改布局；设置成功后恢复生产者。这样不会把旧配置下的 DMA 数据按新长度复制。

```c
int ids[]  = {1, 2, 3};
int caps[] = {4096, 4096, 8192}; /* 单位是 int，不是字节。 */
int rc;

rc = ttp_fifo_invalidate(g_ttp_fifo); /* 无效 + 清空队列 + 释放暂存 entry。 */
if (rc)
    return rc;

rc = ttp_fifo_set_layout(g_ttp_fifo, 3, ids, caps);
if (rc)
    return rc; /* 仍然无效，不应恢复按新布局采样。 */
```

成功设置时会再清空一次队列，重新计算 entry 大小、可用条数和通知门槛。FIFO 的固定存储区不重新分配。

如果未先失效而直接设置，新布局在提交时同样清空旧队列。设置参数非法或分配暂存 entry 失败时，保留调用前的状态。

失效期间：填充、入队、读取、统计查询均返回 `-ENODATA`，`poll` 报 `POLLERR`；只有设置布局、再次失效/重置允许成功。创建、销毁和文件打开/关闭属于生命周期操作。

## 3. 一轮采样的生产者

```c
int rc;

rc = ttp_fifo_fill_node(g_ttp_fifo, sample_time, 1, node1_data);
if (rc < 0)
    return rc;
rc = ttp_fifo_fill_node(g_ttp_fifo, sample_time, 2, node2_data);
if (rc < 0)
    return rc;
rc = ttp_fifo_fill_node(g_ttp_fifo, sample_time, 3, node3_data);
if (rc < 0)
    return rc;

/* 每轮不再手动 push；下一轮的第一个有效节点会提交上一轮。 */
```

`sample_time` 是调用者提供的 32 位值，单位由你的采样系统约定。这里没有额外加入序列号字段。

`fill_node` 返回 1 表示已复制，0 表示节点不在列表中并忽略，负数表示错误。调用者必须保证 data 指向至少对应 capacity 个有效 int；接口本身无法检测源数组实际长度。

`fill_node/push` 不分配内存、不休眠，可以从 IRQ 调用。二者各自加锁，一次采样的多次 fill 必须由**一个生产者顺序调用**，同一轮传相同 sample_time，不能交错提交不同轮数据。布局变化也要和这个采样序列协调。大数据复制会占用关中断时间，推荐在采样工作线程/线程化 IRQ 中执行。

使用 `cur_entry_valid` 区分暂存 entry 是否有未提交的数据，不使用时间哨兵，`0` 和 `UINT_MAX` 都是有效时间。首次填充不入队空 entry；时间与当前暂存 entry 不同才自动入队旧 entry，再清空采样数据区并开始新 entry。布局元数据保留，新一轮未填节点的数据为零。同一时间重复填同一节点会覆盖该节点数据。

未知节点和无效数据指针不触发时间切换。自动入队失败时保留旧 entry，新节点数据未接受；调用者检查错误后决定重试或停止。时间只比较相等，不判断递增，所以旧时间迟到也会触发切换。

停止并同步采样后，必须主动提交最后一个时间的暂存 entry，再让应用排空：

```c
rc = ttp_fifo_push(g_ttp_fifo, last_sample_time);
if (rc)
    return rc;
```

传入时间必须与当前暂存 entry 相同，不同返回 `-EINVAL`；没有待提交 entry 返回 `-ENODATA`。成功提交后清除 `cur_entry_valid`，下次 fill 不会重复提交。满时返回 `-ENOSPC`，保留暂存 entry，可以在应用读走数据后重试。布局失效/重设会清除暂存标志和旧队列。

队列满时返回 `-ENOSPC`，不覆盖旧数据。首次成功入队使队列变满时，只排队打印一次内核警告；后续满队列不反复打印。这个“一次”按 create/destroy 生命周期计算，重置不清除此打印标志。打印通过工作队列执行，避免在 IRQ 内直接输出串口。能否在串口看到取决于内核 console 配置。

## 4. 添加 .read/.poll

```c
static ssize_t ttp_read(struct file *file, char __user *buf,
                        size_t count, loff_t *ppos)
{
    return ttp_fifo_read(g_ttp_fifo, buf, count,
                         (file->f_flags & O_NONBLOCK) != 0);
}

static __poll_t ttp_poll(struct file *file, poll_table *wait)
{
    return ttp_fifo_poll(g_ttp_fifo, file, wait);
}

static const struct file_operations ttp_fops = {
    .owner          = THIS_MODULE,
    .open           = ttp_open,
    .release        = ttp_release,
    .read           = ttp_read,       /* 新增 */
    .poll           = ttp_poll,       /* 新增 */
    .write          = ttp_write,
    .unlocked_ioctl = ttp_ioctl,
};
```

`ppos` 不用于这类连续 FIFO。不要把 `file->private_data` 改掉，保留现有驱动的设备查找逻辑。

## 5. 接入现有 ioctl/write

在已有 `ttp_ioctl()` 的 switch 中加入：

```c
case TTP_FIFO_IOC_SET_LAYOUT:
case TTP_FIFO_IOC_INVALIDATE:
case TTP_FIFO_IOC_GET_INFO:
    return ttp_fifo_ioctl(g_ttp_fifo, cmd, arg);
```

如果要求“布局无效时，已有的其他驱动命令也不能执行”，则在原有 ioctl 命令分支和 `ttp_write()` 操作开始前加入：

```c
struct ttp_fifo_info info;
int rc = ttp_fifo_get_info(g_ttp_fifo, &info);
if (rc)
    return rc;
```

设置布局和失效命令必须先分流，不能放在上述检查之后。若原驱动的 ioctl 本来承担首次设备初始化/配置，也需要把相应逻辑合并进允许的“设置布局”操作，否则会被你要求的限制挡住。跨硬件操作的并发仍由原驱动的配置锁控制。

三个新 ioctl 使用 magic `0xb7`，接入前检查与原驱动命令不冲突。UAPI 用固定宽度字段和 8 字节对齐的用户地址，未暴露内核指针。若需要 32 位 app 访问 64 位内核，再在现有 compat_ioctl 中按 `compat_ptr(arg)` 转交这三个命令，不能不加判断地替换整个旧 compat handler。

## 6. 驱动 Makefile

把 `ttp_fifo.c/.h/ttp_fifo_core.h` 加入现有模块代码目录，把公共 `ttp_fifo_uapi.h` 保持在头文件 include 指定的位置，或相应调整路径。

如果原模块使用组合对象，例如：

```makefile
obj-m += ttp.o
ttp-y := app.o dma.o hs_main.o
```

改为：

```makefile
obj-m += ttp.o
ttp-y := app.o dma.o hs_main.o ttp_fifo.o
```

不要直接把随包提供的编译检查 Makefile 覆盖到实际驱动目录。真正的内核模块必须使用目标板匹配的、已经配置/准备好的 BSP 内核构建目录及 Module.symvers；它与用户态程序的交叉编译 Makefile 不同。
