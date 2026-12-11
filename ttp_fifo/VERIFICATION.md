# 验证记录

本次验证环境：x86_64 Linux，GCC 14.2.0，Debian Linux 6.12.117 内核头文件。

2026-12-11：更新按时间自动组帧版本，并重新执行以下检查。

已通过：

- `make test`，启用 AddressSanitizer / UndefinedBehaviorSanitizer。
- entry 布局偏移、节点匹配/忽略、重复节点、容量越界。
- 固定字节容量向下取整、半满或 100 条阈值。
- 与内核共用的时间组帧函数：首次不提交空 entry、同时间合并、0/U32_MAX、未知节点/空指针不切换、清空新采样数据区、满后保留与重试、末条显式提交及布局重置。
- 1,280,000 次随机环形队列操作，含绕回、满后拒绝入队、内存边界检查。
- 失效、重复重置、直接更换布局、清空旧记录、保持 backing 地址。
- 65552 字节的 entry、u32 大端长度、CRC-32 标准向量和错误检测。
- 批量帧的所有截断位置、两帧粘连、恶意长度/乘积范围检查。
- socketpair 短发送、EAGAIN 后保留发送位置、发送预算、断连错误及不触发 SIGPIPE。
- `make` 生成本机用户态静态辅助库，`-Wall -Wextra -Werror`。
- 内核源码使用 W=1 编译并链接成检查模块，未加载。

检查模块的构建命令（本环境缺少 pahole，因此关闭可选的 BTF 模块元数据生成）：

```sh
make -C /path/to/linux-headers-6.12.117+deb13-amd64 \
    M=/path/to/ttp_fifo/kernel W=1 CONFIG_DEBUG_INFO_BTF_MODULES= modules
```

未验证：目标 ARM64 BSP 编译/加载、实际驱动 ABI、IRQ/DMA 并发、100 Mbps 实网持续吞吐。提供的是接入代码和辅助库，不代表完整硬件驱动已经联调通过。
