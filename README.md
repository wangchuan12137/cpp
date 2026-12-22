# TTP 测试与数据采集

## MinGW slot4 收发仿真

模拟 10 ms RTOS 任务访问 FPGA 收发 RAM，检查 64 位原子读写、读清除和跨周期分帧。

- [完整 ZIP，含源码、Windows x86 / x64 程序、单次和批量 CSV 及报告](downloads/ttp_slot4_mingw.zip)
- [VS Code 运行方式、终端结果与宏参数](ttp_slot4/README.md)
- [冲突注入与 25 组原子消息统计](ttp_slot4/samples/single_report.md)
- [83 组批量测试报告](ttp_slot4/samples/batch_report.md)

## TTP FIFO 与 TCP 批量上报

包含 Linux 内核 FIFO 源码、驱动接入代码、用户态批量发送辅助库和测试。

- [完整说明](ttp_fifo/README.md)
- [内核驱动接入](ttp_fifo/kernel/driver_integration.md)
- [server.c 修改逻辑](ttp_fifo/userspace/server_integration.md)
- [验证记录](ttp_fifo/VERIFICATION.md)
- [下载源码 ZIP](downloads/ttp_fifo_source.zip)

源码包含 19 个文件。尚未在实际 ARM 目标板上联调，使用范围见验证记录。
