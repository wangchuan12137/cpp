/* 所有统计都在仿真完成后计算。FF 表示整块读清值，0 是有效状态。 */
static const char *const event_name[] = {"TX_WRITE", "BUS", "RX_READ"};
static const char *const kind_name[] = {"FULL", "FF", "PARTIAL", "MIXED"};

typedef struct {
    Kind kind;
    unsigned valid;
    uint64_t min_tag, max_tag;
} Info;

static Info inspect(const Frame *f)
{
    Info result = {0};
    bool different = false;
    uint64_t first = 0;
    for (unsigned i = 0; i < BLOCKS; ++i) {
        if (f->data[i] == UINT64_MAX) continue;
        if (!result.valid) first = f->data[i];
        else if (first != f->data[i]) different = true;
        result.valid += 8;
        if (!result.min_tag || f->tag[i] < result.min_tag) result.min_tag = f->tag[i];
        if (f->tag[i] > result.max_tag) result.max_tag = f->tag[i];
    }
    if (!result.valid) result.kind = FF;
    else if (result.valid < SLOT_BYTES) result.kind = PARTIAL;
    else result.kind = different ? MIXED : FULL;
    return result;
}

static uint32_t get_word(const Frame *f, unsigned i)
{
    return (uint32_t)(f->data[i / 2] >> (32 * (i % 2)));
}

static double us(Tick t) { return (double)t / TICKS_US; }

static bool finish_file(FILE *fp, const char *path)
{
    bool failed = ferror(fp) != 0;
    if (fclose(fp) != 0) failed = true;
    if (failed) fprintf(stderr, "Failed to write %s\n", path);
    return !failed;
}

#include "atomic_stats.c"

static bool write_csv(const Run *runs, size_t count, const char *path)
{
    FILE *fp = fopen(path, "w");
    if (!fp) { perror(path); return false; }
    fputs("case,event,index,cluster,round,slot,time_us,start_tick,end_tick,"
          "cut_blocks,cpu_wait_ticks,fpga_wait_ticks,kind,valid_bytes,min_tx,max_tx,"
          "release_tick,inject_delay_ticks,target_cut", fp);
    for (unsigned i = 0; i < WORDS; ++i) fprintf(fp, ",w%02u", i);
    fputc('\n', fp);
    for (size_t n = 0; n < count; ++n) {
        const Run *r = &runs[n];
        for (size_t j = 0; j < r->used; ++j) {
            const Record *row = &r->rows[j];
            const Info info = inspect(&row->frame);
            fprintf(fp, "%s,%s,%" PRIu64 ",%" PRIu32 ",%u,%u,%.6f,%" PRIu64
                    ",%" PRIu64 ",%d,%" PRIu64 ",%" PRIu64 ",%s,%u,",
                    r->cfg.name, event_name[row->event], row->index, row->cluster,
                    row->round, row->slot, us(row->time), row->time, row->end, row->cut,
                    row->cpu_wait, row->dma_wait, kind_name[info.kind], info.valid);
            if (info.valid)
                fprintf(fp, "%" PRIu64 ",%" PRIu64, info.min_tag - 1, info.max_tag - 1);
            else fputc(',', fp);
            fprintf(fp, ",%" PRIu64 ",%" PRIu64 ",%u", row->release,
                    row->time - row->release, row->target_cut);
            for (unsigned i = 0; i < WORDS; ++i)
                fprintf(fp, ",%08" PRIX32, get_word(&row->frame, i));
            fputc('\n', fp);
        }
    }
    return finish_file(fp, path);
}

typedef struct {
    size_t writes, reads, tx_cuts, rx_cuts, tx_injected, rx_injected;
    size_t bus[KINDS], rx[KINDS], hidden_bus, hidden_rx;
    size_t observed;
    Tick min_delay, max_delay;
} Stats;

static Stats summarize(const Run *r)
{
    Stats s = {.min_delay = NEVER};
    uint32_t last = 0;
    for (size_t j = 0; j < r->used; ++j) {
        const Record *row = &r->rows[j];
        const bool split = row->cut > 0 && row->cut < BLOCKS;
        if (row->event == TX_WRITE) {
            ++s.writes;
            s.tx_cuts += split;
            s.tx_injected += row->target_cut != 0;
            continue;
        }
        const Info info = inspect(&row->frame);
        const bool hidden = info.kind == FULL && info.min_tag != info.max_tag;
        if (row->event == BUS) {
            ++s.bus[info.kind];
            s.hidden_bus += hidden;
            continue;
        }
        ++s.reads;
        s.rx_cuts += split;
        s.rx_injected += row->target_cut != 0;
        ++s.rx[info.kind];
        s.hidden_rx += hidden;
        if (info.kind == FULL) {
            const uint32_t state = get_word(&row->frame, 0);
            if (!s.observed || state > last) {
                const Tick release = r->cfg.tx_start + (Tick)state * r->cfg.change * r->cfg.tx_period;
                const Tick delay = row->end - release;
                s.min_delay = earlier(s.min_delay, delay);
                if (delay > s.max_delay) s.max_delay = delay;
                ++s.observed;
                last = state;
            }
        }
    }
    return s;
}

static void counts(FILE *fp, const size_t by_kind[KINDS])
{
    fprintf(fp, "%zu / %zu / %zu / %zu", by_kind[FULL], by_kind[FF],
            by_kind[PARTIAL], by_kind[MIXED]);
}

/* 报告中的中文使用 C11 u8 字符串，避免受 -fexec-charset=gbk 影响。 */
/* 按地址顺序列出连续区域。 */
static void regions(FILE *fp, const Frame *frame)
{
    unsigned begin = 0;
    while (begin < BLOCKS) {
        unsigned end = begin + 1;
        while (end < BLOCKS && frame->data[end] == frame->data[begin]) ++end;
        if (begin) fputs(" + ", fp);
        if (frame->data[begin] == UINT64_MAX) fputs("FF", fp);
        else fprintf(fp, "%08" PRIX32, (uint32_t)frame->data[begin]);
        fprintf(fp, " %u B", (end - begin) * 8);
        begin = end;
    }
}

static void once_examples(FILE *fp, const Run *runs, size_t count)
{
    fputs(u8"\n\n## 仅写一次时的数据分布\n\n"
          u8"每格按从低地址到高地址排列。有效字节的值均为 0。"
          u8"两个读数按任务顺序排列，可能在同一集群周期内。\n\n"
          u8"| 用例 | 第 1 帧总线 | 第 2 帧总线 | 第 1 次读 | 第 2 次读 |\n"
          "|:---|:---|:---|:---|:---|\n", fp);
    for (size_t n = 0; n < count; ++n) {
        const Run *r = &runs[n];
        if (strncmp(r->cfg.name, "once_", 5)) continue;
        fprintf(fp, "| %s |", r->cfg.name);
        const Event events[] = {BUS, RX_READ};
        for (unsigned e = 0; e < 2; ++e) {
            unsigned shown = 0;
            for (size_t j = 0; j < r->used && shown < 2; ++j) {
                if (r->rows[j].event != events[e]) continue;
                fputc(' ', fp);
                regions(fp, &r->rows[j].frame);
                fputs(" |", fp);
                ++shown;
            }
            for (; shown < 2; ++shown) fputs(u8" — |", fp);
        }
        fputc('\n', fp);
    }
}

static void injection_examples(FILE *fp, const Run *r, const Stats *s)
{
    const char *modes[] = {u8"关闭", u8"发送", u8"接收", u8"发送与接收交替"};
    const uint32_t first = INJECT_FIRST;
    uint64_t planned = first >= r->cfg.clusters ? 0 :
                       1 + (r->cfg.clusters - 1 - first) / INJECT_EVERY;
    fprintf(fp, u8"\n\n## 冲突注入\n\n从 cluster %" PRIu32 u8" 开始，每隔 %" PRIu32
            u8" 个周期注入一次，模式为%s，切点参数为 %u（0 表示轮换）。"
            u8"计划 %" PRIu64 u8" 次，实际发送 %zu 次、接收 %zu 次。"
            u8"只在当次任务能按期完成时延后访问。CSV 中 target_cut 非零表示主动注入，"
            u8"cut_blocks 为实际仲裁切点。切分可能因两次状态值相同而不可见。",
            first, (uint32_t)INJECT_EVERY, modes[r->cfg.inject], (unsigned)INJECT_CUT,
            planned, s->tx_injected, s->rx_injected);
    if (!s->rx[PARTIAL] && !s->rx[MIXED]) return;
    fputs(u8"\n\n以下显示前 12 次部分帧及前 12 次混合帧。时间为实际开始读 RAM 的时刻。"
          u8"数据按低地址到高地址排列，每段给出十六进制字值和字节数。\n\n"
          u8"| 读序号 | cluster | 时间 ms | 分类 | 数据分布 |\n"
          "|---:|---:|---:|:---|:---|\n", fp);
    unsigned shown[KINDS] = {0};
    for (size_t i = 0; i < r->used; ++i) {
        const Record *row = &r->rows[i];
        if (row->event != RX_READ) continue;
        Kind kind = inspect(&row->frame).kind;
        if ((kind != PARTIAL && kind != MIXED) || shown[kind] >= 12) continue;
        ++shown[kind];
        fprintf(fp, "| %" PRIu64 " | %" PRIu32 " | %.6f | %s | ",
                row->index, row->cluster, us(row->time)/1000, kind_name[kind]);
        regions(fp, &row->frame);
        fputs(" |\n", fp);
    }
}

static bool write_report(const Run *runs, size_t count, const char *path)
{
    FILE *fp = fopen(path, "w");
    if (!fp) { perror(path); return false; }
    const Config *c = &runs[0].cfg;
    const Stats baseline = summarize(&runs[0]);
    fprintf(fp, u8"# TTP slot4 收发仿真报告\n\n"
            u8"共 %zu 组，每组 %" PRIu32 u8" 个集群周期，每周期 16 ms。"
            u8"主用例任务周期 %.3f ms，状态每 %" PRIu32 u8" 次写入更新，"
            u8"发送和接收任务初相分别为 %.6f 和 %.6f us。"
            u8"主用例写入次数上限为 %" PRIu64 u8"（0 表示持续写入）。\n\n"
            u8"FPGA 在 slot3 内 %u us、slot5 内 %u us 请求搬运。"
            u8"每次 CPU 访问 200 字节需 %.6f us，FPGA 搬运需 %.6f us，"
            u8"均未计等待。每块 8 字节，正在操作的块优先完成，随后 FPGA 独占该 RAM。\n\n",
            count, c->clusters, us(c->tx_period) / 1000, c->change,
            us(c->tx_start), us(c->rx_start), c->limit,
            (unsigned)TX_DMA_OFFSET_US, (unsigned)RX_DMA_OFFSET_US,
            us(BLOCKS * CPU_BLOCK), us(DMA_TIME));
    fprintf(fp, u8"## 主用例 %s\n\n"
            u8"Node1 写入 %zu 次，Node2 读取 %zu 次。"
            u8"读到完整同值 %zu 次、全 FF %zu 次、部分 FF %zu 次、新旧值混合 %zu 次。"
            u8"其中 %zu 次完整同值读来自多次写入。",
            c->name, baseline.writes, baseline.reads, baseline.rx[FULL], baseline.rx[FF],
            baseline.rx[PARTIAL], baseline.rx[MIXED], baseline.hidden_rx);
    if (baseline.reads)
        fprintf(fp, u8"完整同值占读取次数的 %.2f%%。", 100.0 * (double)baseline.rx[FULL] / (double)baseline.reads);
    if (baseline.observed)
        fprintf(fp, u8"共完整观察到 %zu 个不同状态，首次完整读出的延迟范围为 %.3f 至 %.3f ms。",
                baseline.observed, us(baseline.min_delay) / 1000, us(baseline.max_delay) / 1000);
    if (c->inject) injection_examples(fp, runs, &baseline);
    block_table(fp, runs);
    state_table(fp, runs);
    if (count > 1) once_examples(fp, runs, count);
    fputs(u8"\n## 分组结果\n\n"
          u8"总线和接收两列按 **完整同值 / 全 FF / 部分 FF / 新旧值混合** 计数。"
          u8"切分指 CPU 在第 1 至 24 块之后被 FPGA 打断。"
          u8"同值多源是完整同值中的子集，表示有效块来自不同次 CPU 写入。\n\n"
          u8"| 用例 | 写 / 读次数 | 发送 / 接收切分 | 总线 | 接收 | 同值多源（总线 / 接收） | 完整观察的状态数 | 最大延迟 ms |\n"
          "|:---|---:|---:|---:|---:|---:|---:|---:|\n", fp);
    for (size_t i = 0; i < count; ++i) {
        const Stats s = summarize(&runs[i]);
        fprintf(fp, "| %s | %zu / %zu | %zu / %zu | ", runs[i].cfg.name,
                s.writes, s.reads, s.tx_cuts, s.rx_cuts);
        counts(fp, s.bus);
        fputs(" | ", fp);
        counts(fp, s.rx);
        fprintf(fp, " | %zu / %zu | %zu | ", s.hidden_bus, s.hidden_rx, s.observed);
        if (s.observed) fprintf(fp, "%.3f", us(s.max_delay) / 1000);
        else fputs(u8"—", fp);
        fputs(" |\n", fp);
    }
    if (count > 1) fputs(u8"\n## 读表与调度建议\n\n"
          u8"- periodic 是关闭主动注入的对照。aligned_16ms 在 slot0 写、slot6 读。"
          u8"其余 16ms 组在发送端、接收端或两端的第 7 块内触发争用。"
          u8"这些对照组保持每次状态变化所需的写入次数，因此状态保持时长随周期改变。\n"
          u8"- once 组只写一次。before 和 after 分别在搬运前完成写入、搬运后开始写入。"
          u8"tx_07、tx_08 分别在 56、64 字节处切分，接收端在 slot6 读取。"
          u8"rx_07 先读旧的 56 字节，再读新的 144 字节，10 ms 后再读。"
          u8"至少观察两个集群周期才能看到跨周期的互补数据。\n"
          u8"- scan 各组使用主用例任务周期持续运行。编号是第一次目标搬运前完成的 8 字节块数，"
          u8"tx、rx、both 分别调整发送、接收和两端初相。定向扫描不代表实际碰撞概率。\n"
          u8"- 延迟从状态首次发布的任务释放时刻算到首次完整同值读取结束。"
          u8"仅统计已完整读到的状态。初始空读、读清后的再次读取和末尾尚未送达的数据不能直接算作丢包。\n"
          u8"- 如需每帧一致，优先同步集群时钟，留出最坏调度抖动和访问时间，"
          u8"在 slot3 搬运前完成写，在 slot5 搬运后读一次。若任务必须自由运行，"
          u8"可在协议中增加版本与整帧校验，验证通过才更新应用缓存，并设置超时。"
          u8"仅有 64 位原子性无法保证整帧来自同一次写入。\n", fp);
    return finish_file(fp, path);
}

#include "terminal.c"

static bool output_results(const Run *runs, size_t count, bool batch, bool print_rx, FILE *log)
{
    const char *csv = batch ? "batch.csv" : "single.csv";
    const char *atomic = batch ? "batch_atomic.csv" : "single_atomic.csv";
    const char *report = batch ? "batch_report.md" : "single_report.md";
    if (!write_csv(runs, count, csv)) {
        terminal(u8"写入 %s 失败。\n", csv);
        return false;
    }
    terminal(u8"\n[TTP slot4] %s测试，%zu 个用例。已更新以下文件\n",
             batch ? u8"批量" : u8"单次", count);
    terminal(u8"  %s  case、event、cluster、slot、time_us、cut_blocks、kind、w00 至 w49\n", csv);
    if (!write_atomic_csv(runs, count, atomic)) {
        terminal(u8"写入 %s 失败。\n", atomic);
        return false;
    }
    terminal(u8"  %s  group、有效值 valid、空读 ff、字对异常 torn、跳号 gaps、回退 backwards、result、有效序列 valid_runs\n", atomic);
    if (!write_report(runs, count, report)) {
        terminal(u8"写入 %s 失败。\n", report);
        return false;
    }
    terminal(u8"  %s  整帧分类、收发切分、状态延迟、25 组检查结果及各状态次数\n", report);
    const Stats s = summarize(&runs[0]);
    fprintf(log, "%s RX: %zu reads, FULL=%zu FF=%zu PARTIAL=%zu MIXED=%zu\n",
            runs[0].cfg.name, s.reads, s.rx[FULL], s.rx[FF], s.rx[PARTIAL], s.rx[MIXED]);
    fprintf(log, "Saved %zu case(s) to %s, %s and %s\n", count, csv, atomic, report);
    if (!print_rx) return true;
    for (size_t i = 0; i < count; ++i) {
        for (size_t j = 0; j < runs[i].used; ++j) {
            const Record *row = &runs[i].rows[j];
            if (row->event != RX_READ) continue;
            fprintf(log, "[%s] t=%.6f us cluster=%" PRIu32 " round=%u slot=%u cut=%d %s",
                    runs[i].cfg.name, us(row->time), row->cluster, row->round, row->slot,
                    row->cut, kind_name[inspect(&row->frame).kind]);
            for (unsigned k = 0; k < WORDS; ++k)
                fprintf(log, " %08" PRIX32, get_word(&row->frame, k));
            fputc('\n', log);
        }
    }
    return true;
}
