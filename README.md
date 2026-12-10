# TTP FIFO 与 TCP 批量上报

包含 Linux 内核 FIFO 源码、驱动接入代码、用户态批量发送辅助库和测试。

- [完整说明](ttp_fifo/README.md)
- [内核驱动接入](ttp_fifo/kernel/driver_integration.md)
- [server.c 修改逻辑](ttp_fifo/userspace/server_integration.md)
- [验证记录](ttp_fifo/VERIFICATION.md)
- [下载源码 ZIP](downloads/ttp_fifo_source.zip)

源码包含 18 个文件。尚未在实际 ARM 目标板上联调，使用范围见验证记录。
