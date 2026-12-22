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
#define TX_WRITE_LIMIT        0     /* 0 持续写，1 仅写一次。作用于主用例和 periodic */
#endif
#ifndef TX_DMA_OFFSET_US
#define TX_DMA_OFFSET_US    100     /* slot3 内 FPGA 开始请求的偏移 */
#endif
#ifndef RX_DMA_OFFSET_US
#define RX_DMA_OFFSET_US    100     /* slot5 内 FPGA 开始请求的偏移 */
#endif
/* 冲突注入只影响主用例，其余批量用例保留作对照。 */
#ifndef INJECT_MODE
#define INJECT_MODE           3     /* 0 关闭，1 仅发送，2 仅接收，3 发送/接收交替 */
#endif
#ifndef INJECT_FIRST
#define INJECT_FIRST          1     /* 首次注入的 cluster 编号，从 0 计 */
#endif
#ifndef INJECT_EVERY
#define INJECT_EVERY          3     /* 间隔多少个集群周期 */
#endif
#ifndef INJECT_CUT
#define INJECT_CUT            0     /* 0 轮换切点，1..24 固定在第几块之后切分 */
#endif
#ifndef PRINT_RX
#define PRINT_RX              1     /* 在日志记录每次读的 50 个字，也可用 --quiet */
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
    bool test = false, help = false, invalid = false;
    unsigned inject = INJECT_MODE;
    for (int i = 1; i < argc; ++i) {
        if (!strcmp(argv[i], "--single")) batch = false;
        else if (!strcmp(argv[i], "--batch")) batch = true;
        else if (!strcmp(argv[i], "--no-inject")) inject = 0;
        else if (!strcmp(argv[i], "--quiet")) print_rx = false;
        else if (!strcmp(argv[i], "--self-test")) test = true;
        else if (!strcmp(argv[i], "--help")) help = true;
        else invalid = true;
    }
    /* 所有诊断及原来的控制台记录写到当前工作目录。 */
    const char *path = help || invalid ? "usage.txt" : test ? "selftest.log" :
                       batch ? "batch.log" : "single.log";
    FILE *log = freopen(path, "w", stderr);
    if (!log) return EXIT_FAILURE;
    if (help || invalid) {
        fputs("Usage: ttp_slot4 [--single|--batch] [--no-inject] [--quiet] [--self-test]\n", log);
        return (fclose(log) != 0 || invalid) ? EXIT_FAILURE : EXIT_SUCCESS;
    }
    if (test) {
        bool passed = self_test();
        return (fclose(log) == 0 && passed) ? EXIT_SUCCESS : EXIT_FAILURE;
    }

    Run runs[MAX_RUNS] = {0};
    const size_t count = build_cases(runs, batch, inject);
    bool ok = true;
    /* 所有用例都先完成内存记录，再集中做文件 I/O。 */
    for (size_t i = 0; i < count; ++i) {
        if (!simulate(&runs[i])) {
            fprintf(stderr, "Cannot simulate %s. Check memory and parameters.\n",
                    runs[i].cfg.name);
            ok = false;
            break;
        }
    }
    if (ok) ok = output_results(runs, count, batch, print_rx, log);
    for (size_t i = 0; i < count; ++i) free(runs[i].rows);
    if (ferror(log)) ok = false;
    if (fclose(log) != 0) ok = false;
    return ok ? EXIT_SUCCESS : EXIT_FAILURE;
}
