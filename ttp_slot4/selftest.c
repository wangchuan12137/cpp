/* --self-test 走与正式测试相同的事件循环。即使定义 NDEBUG，检查仍生效。 */
static bool test_run(Run *r, Config cfg)
{
    free(r->rows);
    *r = (Run){.cfg = cfg};
    return simulate(r);
}

static const Record *test_row(const Run *r, Event event, uint64_t index)
{
    for (size_t i = 0; i < r->used; ++i)
        if (r->rows[i].event == event && r->rows[i].index == index)
            return &r->rows[i];
    return NULL;
}

/* 前 k 块来自 a，其余来自 b。来源 0 为空，其余为发送任务编号加一。
 * 分别核对每个块的两个 32 位字和来源，避免同值覆盖掩盖错误。 */
static bool test_frame(const Run *r, Event event, uint64_t index,
                       unsigned k, uint64_t a, uint64_t b)
{
    const Record *row = test_row(r, event, index);
    if (!row) return false;
    for (unsigned i = 0; i < BLOCKS; ++i) {
        uint64_t tag = i < k ? a : b;
        uint32_t word = tag ? (uint32_t)((tag - 1) / r->cfg.change) : UINT32_MAX;
        uint64_t data = row->frame.data[i];
        if (row->frame.tag[i] != tag || (uint32_t)data != word || data >> 32 != word)
            return false;
    }
    return true;
}

static bool test_wait(const Record *row, unsigned k, unsigned offset)
{
    /* 末块恰好在请求时完成时没有争用。若在末块内请求，仅 FPGA 等待。 */
    int cut = k == BLOCKS && offset == 0 ? -1 : (int)k;
    Tick cpu_wait = k == BLOCKS ? 0 : DMA_TIME - (k == 0 ? offset : 0);
    Tick dma_wait = k == 0 ? 0 : offset;
    return row && row->cut == cut && row->cpu_wait == cpu_wait &&
           row->dma_wait == dma_wait &&
           row->end - row->time == BLOCKS * CPU_BLOCK + cpu_wait;
}

static bool self_test(void)
{
    Run r = {0};
    unsigned k = 0, offset = 0;
#define CHECK(expr) do { if (!(expr)) { \
    fprintf(stderr, "FAIL %s:%d (k=%u offset=%u): %s\n", \
            __FILE__, __LINE__, k, offset, #expr); \
    free(r.rows); return false; \
} } while (0)

    /* 穷举 0..25 块的切点和块内每个 tick，包括同刻请求、块内等待。 */
    for (k = 0; k <= BLOCKS; ++k) {
        for (offset = 0; offset < CPU_BLOCK; ++offset) {
            Config c = {.clusters = 3, .change = 1, .limit = 1,
                        .tx_period = CYCLE, .rx_period = CYCLE,
                        .tx_start = TX_AT - k * CPU_BLOCK + offset,
                        .rx_start = 6 * SLOT_TIME};
            CHECK(test_run(&r, c));
            CHECK(test_wait(test_row(&r, TX_WRITE, 0), k, offset));
            CHECK(test_frame(&r, BUS, 0, k, 1, 0));
            CHECK(test_frame(&r, BUS, 1, k, 0, 1));
            CHECK(test_frame(&r, BUS, 2, BLOCKS, 0, 0));
            CHECK(test_frame(&r, RX_READ, 0, k, 1, 0));
            CHECK(test_frame(&r, RX_READ, 1, k, 0, 1));
            CHECK(test_frame(&r, RX_READ, 2, BLOCKS, 0, 0));

            /* 总线整帧，先读到旧前缀和新后缀。第二次读仅剩新前缀。 */
            c.clusters = 1;
            c.tx_start = 0;
            c.rx_start = RX_AT - k * CPU_BLOCK + offset;
            c.rx_period = 2 * SLOT_TIME;
            CHECK(test_run(&r, c));
            CHECK(test_wait(test_row(&r, RX_READ, 0), k, offset));
            CHECK(test_frame(&r, BUS, 0, BLOCKS, 1, 1));
            CHECK(test_frame(&r, RX_READ, 0, k, 0, 1));
            CHECK(test_frame(&r, RX_READ, 1, k, 1, 0));
            CHECK(test_frame(&r, RX_READ, 2, BLOCKS, 0, 0));
        }
    }
    k = offset = 0;
    /* 默认 10 ms 任务，80 ms 后调度相位重复。状态 1 在 120 ms 首次读到。 */
    Config c = {.clusters = 10, .change = 10,
                .tx_period = 10 * SLOT_TIME, .rx_period = 10 * SLOT_TIME};
    CHECK(test_run(&r, c));
    CHECK(r.used == 42);
    const unsigned tags[] = {0, 1, 0, 2, 4, 0, 6, 7};
    for (unsigned i = 0; i < 8; ++i) {
        const Record *row = test_row(&r, RX_READ, i);
        CHECK(row && row->time == i * c.rx_period && row->cluster == i * 10 / 16);
        CHECK(row->slot == i * 10 % 16 && row->round == row->slot / 4);
        CHECK(test_frame(&r, RX_READ, i, BLOCKS, tags[i], tags[i]));
    }
    CHECK(test_frame(&r, TX_WRITE, 10, BLOCKS, 11, 11));
    CHECK(test_frame(&r, RX_READ, 11, BLOCKS, 10, 10));
    CHECK(test_frame(&r, RX_READ, 12, BLOCKS, 12, 12));

    /* 连续写覆盖上周期残留。同值混源在周期 5 出现，周期 25 新 4 混旧 3。 */
    c.clusters = 26;
    c.tx_start = TX_AT - 7 * CPU_BLOCK;
    CHECK(test_run(&r, c));
    CHECK(test_frame(&r, BUS, 0, 7, 1, 0));
    CHECK(test_frame(&r, BUS, 1, BLOCKS, 2, 2));
    CHECK(test_frame(&r, BUS, 5, 7, 9, 8));
    CHECK(test_frame(&r, BUS, 25, 7, 41, 40));
    CHECK(test_frame(&r, RX_READ, 41, 7, 41, 40));

    /* 上次整帧尚未读。CPU 跨越接收搬运时可读到两个非空状态。 */
    c = (Config){.clusters = 2, .change = 1, .tx_period = CYCLE,
                 .rx_period = 2 * SLOT_TIME, .rx_start = CYCLE + RX_AT - 8 * CPU_BLOCK};
    CHECK(test_run(&r, c));
    CHECK(test_frame(&r, RX_READ, 0, 8, 1, 2));
    CHECK(test_frame(&r, RX_READ, 1, 8, 2, 0));
    CHECK(test_frame(&r, RX_READ, 2, BLOCKS, 0, 0));

    /* CPU 恰在 FPGA 搬运结束时访问，无需等待。 */
    c.tx_start = TX_AT + DMA_TIME;
    c.rx_start = RX_AT + DMA_TIME;
    c.rx_period = CYCLE;
    CHECK(test_run(&r, c));
    CHECK(test_row(&r, TX_WRITE, 0) && test_row(&r, TX_WRITE, 0)->cut == -1);
    CHECK(test_row(&r, RX_READ, 0) && test_row(&r, RX_READ, 0)->cut == -1);
    CHECK(test_frame(&r, RX_READ, 0, BLOCKS, 0, 0));
    CHECK(test_frame(&r, RX_READ, 1, BLOCKS, 1, 1));

    /* 测试区间左闭右开，已启动的末次读允许跨越终点完成。 */
    c = (Config){.clusters = 1, .change = 1, .tx_period = CYCLE,
                 .rx_period = CYCLE, .rx_start = CYCLE - 1};
    CHECK(test_run(&r, c));
    CHECK(r.used == 3 && !test_row(&r, TX_WRITE, 1));
    CHECK(test_frame(&r, RX_READ, 0, BLOCKS, 1, 1));
    const Record *last = test_row(&r, RX_READ, 0);
    CHECK(last && last->end == CYCLE - 1 + BLOCKS * CPU_BLOCK);
    free(r.rows);
    r.rows = NULL;
    BlockStats a = {0};
    for (unsigned i = 0; i < 4; ++i) observe_pair(&a, 0);
    observe_pair(&a, UINT64_MAX);
    observe_pair(&a, UINT64_C(0x100000001));
    CHECK(a.reads == 6 && a.valid == 5 && a.ff == 1 && a.repeats == 3 && a.steps == 1);
    CHECK(!strcmp(verdict(&a), "PASS"));
    observe_pair(&a, UINT64_C(0xffffffff00000001));
    observe_pair(&a, UINT64_C(0x400000004));
    observe_pair(&a, 0);
    CHECK(a.torn == 1 && a.gaps == 1 && a.skipped == 2 && a.backwards == 1);
    CHECK(!strcmp(verdict(&a), "FAIL"));
    fputs("PASS: arbitration, RAM clearing, split frames, periodic tasks and atomic statistics.\n", stderr);
    return true;
#undef CHECK
}
