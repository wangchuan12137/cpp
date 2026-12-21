/*
 * MinGW-w64: gcc -std=c11 -O2 -Wall -Wextra main.c -o ttp_slot4.exe
 * 只编译本文件。宏也可以通过 gcc -D... 覆盖。
 */
#ifndef TEST_CLUSTERS
#define TEST_CLUSTERS       100     /* 测试的 16 ms 集群周期数 */
#endif
#ifndef TASK_PERIOD_US
#define TASK_PERIOD_US    10000     /* 两端 RTOS 调度周期，单位 us */
#endif
#ifndef STATE_CHANGE_TASKS
#define STATE_CHANGE_TASKS   10     /* 每多少次发送任务将状态值加 1 */
#endif
#ifndef BATCH_MODE
#define BATCH_MODE            0     /* 0 单次，1 批量。也可用 --single / --batch */
#endif
#ifndef TX_PHASE_NS
#define TX_PHASE_NS           0     /* 发送任务首次释放时间，单位 ns */
#endif
#ifndef RX_PHASE_NS
#define RX_PHASE_NS           0     /* 接收任务首次释放时间，单位 ns */
#endif
#ifndef TX_WRITE_LIMIT
#define TX_WRITE_LIMIT        0     /* 0 持续写，1 仅写一次。作用于 periodic */
#endif
#ifndef TX_DMA_OFFSET_US
#define TX_DMA_OFFSET_US    100     /* slot3 内 FPGA 开始请求的偏移 */
#endif
#ifndef RX_DMA_OFFSET_US
#define RX_DMA_OFFSET_US    100     /* slot5 内 FPGA 开始请求的偏移 */
#endif
#ifndef PRINT_RX
#define PRINT_RX              1     /* 仿真结束后输出每次读的 50 个字，也可用 --quiet */
#endif

/* MinGW 的标准 C 格式化支持，包括 64 位计数器。 */
#define __USE_MINGW_ANSI_STDIO 1
#include <inttypes.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "simulation.c"
#include "scenarios.c"
#include "output.c"
#include "selftest.c"

int main(int argc, char **argv)
{
    bool batch = BATCH_MODE != 0, print_rx = PRINT_RX != 0;
    bool test = false;
    for (int i = 1; i < argc; ++i) {
        if (!strcmp(argv[i], "--single")) batch = false;
        else if (!strcmp(argv[i], "--batch")) batch = true;
        else if (!strcmp(argv[i], "--quiet")) print_rx = false;
        else if (!strcmp(argv[i], "--self-test")) test = true;
        else {
            puts("Usage: ttp_slot4 [--single|--batch] [--quiet] [--self-test]");
            return strcmp(argv[i], "--help") ? EXIT_FAILURE : EXIT_SUCCESS;
        }
    }
    if (test) return self_test() ? EXIT_SUCCESS : EXIT_FAILURE;

    Run runs[MAX_RUNS] = {0};
    const size_t count = build_cases(runs, batch);
    bool ok = true;
    /* 所有用例都先完成内存记录，再集中做文件和控制台 I/O。 */
    for (size_t i = 0; i < count; ++i) {
        if (!simulate(&runs[i])) {
            fprintf(stderr, "Cannot simulate %s. Check memory and parameters.\n",
                    runs[i].cfg.name);
            ok = false;
            break;
        }
    }
    if (ok) ok = output_results(runs, count, batch, print_rx);
    for (size_t i = 0; i < count; ++i) free(runs[i].rows);
    return ok ? EXIT_SUCCESS : EXIT_FAILURE;
}
