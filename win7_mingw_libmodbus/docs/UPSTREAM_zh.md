# 本版兼容性修改说明

本记录版在 vendor/libmodbus/src/modbus-private.h 定义 `_MODBUS_INVALID_SELECT_FD`，并替换 modbus.c、modbus-tcp.c、modbus-rtu.c 中相关数值范围判断。Windows 的 FD_SETSIZE 限制集合中 socket 数量，不能拿句柄数值与 64 比较；这些位置每次只把一个 socket 放进清空的集合。Linux 保留 fd 数值上限检查。本版 vendor 因此含有明确的本地兼容补丁，不再声明原封不动。

以下保留原工程的上游来源和单元测试适配记录：

# libmodbus 来源和原版单元测试

随包提供完整 Git tag 源码，不需要另装系统 libmodbus，也不需要下载 Git 才能构建。

- 仓库：https://github.com/stephane/libmodbus
- 固定 tag：[v3.1.12](https://github.com/stephane/libmodbus/releases/tag/v3.1.12)
- tag commit：`9af6c16074df566551bca0a7c37443e48f216289`
- 源码压缩包：https://codeload.github.com/stephane/libmodbus/tar.gz/refs/tags/v3.1.12
- 本次下载 SHA-256：`4151177f5223625c6be94230affb096aa8b1cdb0df00fe1f74ce53878a25d15d`

`vendor/libmodbus/` 的文件保持该 tag 原样。`config/modbus-version.h` 和 `config/unit-test.h` 从模板生成；`config/config.h` 明确配置本工程支持的 Windows/Linux 环境，省去 autotools。

## 两份单元测试源码

| 路径 | 含义 |
|---|---|
| `vendor/libmodbus/tests/unit-test-{server,client}.c` | 完全原版，便于阅读、对照和独立构建 |
| `upstream-demo/unit-test-server.c` | 原版服务端的逐字节复制 |
| `upstream-demo/unit-test-client.c` | 默认本机演示客户端，只有外网连接超时测试的适配 |
| `patches/unit-test-client-local-only.patch` | 完整差异，便于审查 |

标准构建生成的 `unit-test-server` 与 `unit-test-client` 使用 `upstream-demo/`。Windows 上额外强制包含 `config/unit-port.h`，仅将原版服务端监听 socket 的 `close(s)` 转为 Winsock 的 `closesocket(s)`；没有改动测试服务端的逻辑。

## 外网超时用例的适配原因

v3.1.12 原版客户端有一项独立的连接测试：连接公网 `1.2.3.4:1502` 并断言一定返回 ETIMEDOUT。路由、防火墙、代理和公网服务可能让它立即返回拒绝或不可达；这不能用来判断 localhost 的 Modbus 通信是否正确。原版还误将该项超时设置在已有 `ctx` 上。

本机演示版默认打印：

```text
8/8 External connection timeout: SKIP (set RUN_EXTERNAL_TIMEOUT_TEST=1 to enable)
```

然后继续执行原版其余本地测试。保留该外网用例，设置环境变量后显式启用；适配版将它的超时设置到正确的临时上下文上，并在断言前释放上下文。

Windows：

```bat
set RUN_EXTERNAL_TIMEOUT_TEST=1
bin\unit-test-client.exe tcp 127.0.0.1
set RUN_EXTERNAL_TIMEOUT_TEST=
```

Ubuntu：

```sh
RUN_EXTERNAL_TIMEOUT_TEST=1 ./bin/unit-test-client tcp 127.0.0.1
```

测试结束输出 `ALL TESTS PASS WITH SUCCESS.` 时，应同时查看是否出现上述 SKIP。交付的测试报告明确区分本机测试通过和未执行外网用例。

## 构建完全原版客户端

Windows：`build.bat pristine`。Ubuntu：`make pristine`。

先启动 `bin/unit-test-server[.exe] tcp 127.0.0.1`，再启动 `bin/unit-test-client-pristine[.exe] tcp 127.0.0.1`。它逐字节使用 vendor 中的原版客户端源码，仍可能在外网超时项失败。

单元测试示例和新双 TCP 示例都占用 1502，需分开运行。原版测试本身包含故意延迟和错误响应，用于测试客户端；新示例的生产式轮询逻辑在 `src/server.c`，不要把原版测试服务端直接当成轮询任务使用。

## 许可证和重新链接

libmodbus 为 LGPL-2.1-or-later，完整声明见 `vendor/libmodbus/COPYING.LESSER`；其测试为 BSD-3-Clause，见 `vendor/libmodbus/tests/LICENSE`。本工程新写的 demo、适配层、脚本和文档见根目录 MIT `LICENSE`。

构建将 libmodbus 编译为静态 `build/libmodbus.a` 后链接，各个程序的源码、配置、构建脚本均随包提供。修改库后运行构建脚本即可重新链接。Windows 使用 `-static -static-libgcc -lws2_32`，生成程序不依赖额外的 libmodbus、libgcc 或 winpthread DLL。
