/* 终端只显示文件说明和结果摘要，原始数据保留在日志和 CSV。 */
#include <stdarg.h>
#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#else
#include <unistd.h>
#endif

/* 所有格式串和用例名均来自程序内部。Windows 控制台直接写 Unicode，
 * 不改变 PowerShell 的代码页，重定向和管道中仍写 UTF-8。 */
static void terminal(const char *fmt, ...)
{
    char line[1024];
    va_list args;
    va_start(args, fmt);
    int len = vsnprintf(line, sizeof line, fmt, args);
    va_end(args);
    if (len <= 0 || (size_t)len >= sizeof line) return;
#ifdef _WIN32
    HANDLE out = GetStdHandle(STD_OUTPUT_HANDLE);
    DWORD mode, written;
    if (GetConsoleMode(out, &mode)) {
        WCHAR wide[1024];
        int n = MultiByteToWideChar(CP_UTF8, 0, line, len, wide, 1024);
        if (n > 0 && WriteConsoleW(out, wide, (DWORD)n, &written, NULL)) return;
    }
#endif
    fputs(line, stdout);
}

static void show_directory(void)
{
    char path[900];
#ifdef _WIN32
    WCHAR wide[900];
    DWORD n = GetCurrentDirectoryW(900, wide);
    if (n == 0 || n >= 900 ||
        !WideCharToMultiByte(CP_UTF8, 0, wide, -1, path, sizeof path, NULL, NULL)) return;
#else
    if (!getcwd(path, sizeof path)) return;
#endif
    terminal(u8"输出目录  %s\n", path);
}

typedef struct {
    size_t pass, fail, no_change, no_data;
} GroupCounts;

static void conclusions(const Run *runs, size_t count)
{
    const Stats frames = summarize(&runs[0]);
    terminal(u8"\n主用例 %s  读取 %zu 次，FULL %zu，FF %zu，PARTIAL %zu，MIXED %zu\n",
             runs[0].cfg.name, frames.reads, frames.rx[FULL], frames.rx[FF],
             frames.rx[PARTIAL], frames.rx[MIXED]);
    GroupCounts all = {0};
    for (size_t i = 0; i < count; ++i) {
        GroupCounts c = {0};
        unsigned first_failed = BLOCKS;
        uint32_t first = 0, last = 0;
        bool same_range = true;
        for (unsigned k = 0; k < BLOCKS; ++k) {
            BlockStats s = block_stats(&runs[i], k);
            const char *status = verdict(&s);
            if (!strcmp(status, "PASS")) ++c.pass;
            else if (!strcmp(status, "NO_CHANGE")) ++c.no_change;
            else if (!strcmp(status, "NO_DATA")) ++c.no_data;
            else {
                ++c.fail;
                if (first_failed == BLOCKS) first_failed = k;
            }
            if (k == 0) { first = s.first; last = s.last; }
            else if (first != s.first || last != s.last) same_range = false;
        }
        all.pass += c.pass;
        all.fail += c.fail;
        all.no_change += c.no_change;
        all.no_data += c.no_data;
        if (i != 0) continue;
        if (c.pass == BLOCKS) {
            terminal(u8"结论  %u/%u 组 uint64 均通过。忽略全 FF 后，状态可重复，变化时均加一，未见跳号、回退或组内撕裂。\n",
                     (unsigned)BLOCKS, (unsigned)BLOCKS);
            if (same_range)
                terminal(u8"      各组都从状态 %" PRIu32 u8" 连续到 %" PRIu32 u8"。\n", first, last);
        } else {
            terminal(u8"结论  %zu/%u 组 uint64 通过，%zu 组异常，%zu 组状态未变化，%zu 组无有效数据。\n",
                     c.pass, (unsigned)BLOCKS, c.fail, c.no_change, c.no_data);
            if (c.fail) {
                BlockStats s = block_stats(&runs[i], first_failed);
                terminal(u8"      首个异常组 %02u  跳号 %zu 次，回退 %zu 次，两字不等 %zu 次。\n",
                         first_failed, s.gaps, s.backwards, s.torn);
            }
        }
    }
    if (count > 1)
        terminal(u8"批量汇总  %zu 个用例共 %zu 组，PASS %zu，FAIL %zu，NO_CHANGE %zu，NO_DATA %zu。\n",
                 count, count * BLOCKS, all.pass, all.fail, all.no_change, all.no_data);
}

static bool close_log(FILE *log, const char *path)
{
    bool ok = !ferror(log);
    if (fclose(log) != 0) ok = false;
    if (!ok) terminal(u8"写入 %s 失败，请检查磁盘空间和权限。\n", path);
    return ok;
}
