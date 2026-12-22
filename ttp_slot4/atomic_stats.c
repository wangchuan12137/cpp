/* 只统计 Node2 实际读取的字对，包含 PARTIAL 和 MIXED 帧中的各个块。 */
typedef struct {
    size_t reads, ff, valid, torn;
    size_t repeats, steps, gaps, backwards;
    uint64_t skipped;
    uint32_t first, last;
} BlockStats;

static void observe_pair(BlockStats *s, uint64_t pair)
{
    uint32_t a = (uint32_t)pair, b = (uint32_t)(pair >> 32);
    ++s->reads;
    if (pair == UINT64_MAX) {
        ++s->ff;
        return;             /* FF 不重置上一有效值 */
    }
    if (a != b) {
        ++s->torn;          /* 包括半个字对为 FF 的情况 */
        return;
    }
    if (!s->valid) s->first = a;
    else if (a == s->last) ++s->repeats;
    else if (a < s->last) ++s->backwards;
    else if (a - s->last == 1) ++s->steps;
    else {
        ++s->gaps;
        s->skipped += a - s->last - 1;
    }
    s->last = a;
    ++s->valid;
}

static BlockStats block_stats(const Run *r, unsigned block)
{
    BlockStats s = {0};
    for (size_t i = 0; i < r->used; ++i)
        if (r->rows[i].event == RX_READ)
            observe_pair(&s, r->rows[i].frame.data[block]);
    return s;
}

static const char *verdict(const BlockStats *s)
{
    if (s->torn || s->gaps || s->backwards) return "FAIL";
    if (!s->valid) return "NO_DATA";
    return s->steps ? "PASS" : "NO_CHANGE";
}

/* 按原始时间顺序压缩相邻同值，例 (00000000,00000000)*4。
 * 过滤版先去掉 FF 和异常字对，跨 FF 的相同状态就能合并计数。 */
static void pair_runs(FILE *fp, const Run *r, unsigned block, bool valid_only)
{
    uint64_t last = 0;
    size_t count = 0;
    fputc('"', fp);
    for (size_t i = 0; i < r->used; ++i) {
        const Record *row = &r->rows[i];
        if (row->event != RX_READ) continue;
        uint64_t pair = row->frame.data[block];
        if (valid_only && (pair == UINT64_MAX || (uint32_t)pair != pair >> 32)) continue;
        if (!count || pair != last) {
            if (count) fprintf(fp, "*%zu ", count);
            fprintf(fp, "(%08" PRIX32 ",%08" PRIX32 ")", (uint32_t)pair, (uint32_t)(pair >> 32));
            count = 0;
            last = pair;
        }
        ++count;
    }
    if (count) fprintf(fp, "*%zu", count);
    fputc('"', fp);
}

static bool write_atomic_csv(const Run *runs, size_t count, const char *path)
{
    FILE *fp = fopen(path, "w");
    if (!fp) { perror(path); return false; }
    fputs("case,group,word_a,word_b,reads,valid,ff,torn,first,last,repeats,plus_one,"
          "gaps,skipped,backwards,result,raw_runs,valid_runs\n", fp);
    for (size_t i = 0; i < count; ++i) {
        const Run *r = &runs[i];
        for (unsigned k = 0; k < BLOCKS; ++k) {
            BlockStats s = block_stats(r, k);
            fprintf(fp, "%s,%u,w%02u,w%02u,%zu,%zu,%zu,%zu,", r->cfg.name,
                    k, 2*k, 2*k+1, s.reads, s.valid, s.ff, s.torn);
            if (s.valid) fprintf(fp, "%" PRIu32 ",%" PRIu32, s.first, s.last);
            else fputc(',', fp);
            fprintf(fp, ",%zu,%zu,%zu,%" PRIu64 ",%zu,%s,", s.repeats, s.steps,
                    s.gaps, s.skipped, s.backwards, verdict(&s));
            pair_runs(fp, r, k, false);
            fputc(',', fp);
            pair_runs(fp, r, k, true);
            fputc('\n', fp);
        }
    }
    return finish_file(fp, path);
}

static void block_table(FILE *fp, const Run *r)
{
    fputs(u8"\n\n## 主用例的 25 组原子消息\n\n"
          u8"按每次 CPU 读取逐组检查，包含部分帧和混合帧。两字均为 FFFFFFFF 计空，"
          u8"两字不等计异常。有效值允许重复，变化时必须加一。"
          u8"PASS 表示至少观察到一次递增且未见异常、跳号或回退。"
          u8"NO_DATA 表示无有效值，NO_CHANGE 表示只看到一种有效值。"
          u8"此检查只覆盖观测区间内的状态变化，不能证明每次写入都已送达。"
          u8"各用例的原始字对和有效字对按时间压缩在同名 _atomic.csv 文件中。\n\n"
          u8"| 组 | 字对 | 读取 | 有效 | FF | 两字不等 | 首值 → 末值 | 重复 | 加一 | 跳号 | 回退 | 结果 |\n"
          "|---:|:---|---:|---:|---:|---:|---:|---:|---:|---:|---:|:---|\n", fp);
    for (unsigned k = 0; k < BLOCKS; ++k) {
        BlockStats s = block_stats(r, k);
        fprintf(fp, "| %02u | w%02u, w%02u | %zu | %zu | %zu | %zu | ",
                k, 2*k, 2*k+1, s.reads, s.valid, s.ff, s.torn);
        if (s.valid) fprintf(fp, u8"%" PRIu32 u8" → %" PRIu32, s.first, s.last);
        else fputc('-', fp);
        fprintf(fp, " | %zu | %zu | %zu | %zu | %s |\n",
                s.repeats, s.steps, s.gaps, s.backwards, verdict(&s));
    }
}

/* 报告给出最多前 16 个状态的出现次数。完整长序列另存 CSV。 */
static void state_table(FILE *fp, const Run *r)
{
    enum { DISPLAY_STATES = 16 };
    size_t hits[BLOCKS][DISPLAY_STATES] = {{0}}, other[BLOCKS] = {0}, ff[BLOCKS] = {0};
    unsigned columns = 0;
    for (size_t i = 0; i < r->used; ++i) {
        const Record *row = &r->rows[i];
        if (row->event != RX_READ) continue;
        for (unsigned k = 0; k < BLOCKS; ++k) {
            uint64_t pair = row->frame.data[k];
            uint32_t v = (uint32_t)pair;
            if (v != pair >> 32) continue;
            if (v == UINT32_MAX) ++ff[k];
            else if (v >= DISPLAY_STATES) ++other[k];
            else {
                ++hits[k][v];
                if (columns < v + 1) columns = v + 1;
            }
        }
    }
    fputs(u8"\n## 每组各状态出现次数\n\n列名为十进制状态。"
          u8"例如第 0 列统计 (00000000,00000000)，FF 列只统计 (FFFFFFFF,FFFFFFFF)。"
          u8"两个字不相等的读数单独计入上一表。\n\n| 组 | FF |", fp);
    for (unsigned v = 0; v < columns; ++v) fprintf(fp, " %u |", v);
    fputs(u8" ≥16 |\n|---:|---:|", fp);
    for (unsigned v = 0; v <= columns; ++v) fputs("---:|", fp);
    fputc('\n', fp);
    for (unsigned k = 0; k < BLOCKS; ++k) {
        fprintf(fp, "| %02u | %zu |", k, ff[k]);
        for (unsigned v = 0; v < columns; ++v) fprintf(fp, " %zu |", hits[k][v]);
        fprintf(fp, " %zu |\n", other[k]);
    }
}
