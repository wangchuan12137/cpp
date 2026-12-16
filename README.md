# Win7 FIFO 批量接收记录版

本分支增加 Win7 客户端的 FIFO 批量接收、逐条解析和硬盘记录。

- [下载完整工程 ZIP（含 32 位 EXE）](downloads/win7_mingw_fifo_recording.zip)
- [使用说明、TCP 行为和文件格式](win7_mingw_libmodbus/docs/FIFO_RECORDING_zh.md)
- [receive_reports 源码](win7_mingw_libmodbus/src/client.c)
- [全局变量及开始/停止实现](win7_mingw_libmodbus/src/capture.c)
- [验证范围](win7_mingw_libmodbus/docs/VALIDATION_zh.md)

`run_fifo_client.bat 10.135.46.60` 连接真实设备；默认自动记录，R 开始/重新开始，S 停止写盘但继续 TCP 接收。每次开始新建独立目录，周期基准重新建立，保存 samples.bin 和 index.csv。旧本地模拟演示使用 run_demo.bat（--legacy-demo）。

本分支提供可构建的 Win7 源码；完整 ZIP 另含预编译 EXE 和构建/测试记录。未在 Win7 实机执行，验证范围见上方说明。

---

# TTP FIFO 与 TCP 批量上报

包含 Linux 内核 FIFO 源码、驱动接入代码、用户态批量发送辅助库和测试。

- [完整说明](ttp_fifo/README.md)
- [内核驱动接入](ttp_fifo/kernel/driver_integration.md)
- [server.c 修改逻辑](ttp_fifo/userspace/server_integration.md)
- [验证记录](ttp_fifo/VERIFICATION.md)
- [下载源码 ZIP](downloads/ttp_fifo_source.zip)

源码包含 19 个文件。尚未在实际 ARM 目标板上联调，使用范围见验证记录。
