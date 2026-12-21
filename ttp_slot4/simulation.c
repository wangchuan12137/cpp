/* 整数离散事件模型。时间基准为 66 MHz 与 40 MHz 的最小公倍数。 */
typedef uint64_t Tick;
enum {
    NODES = 4, ROUNDS = 4, SLOTS = NODES * ROUNDS,
    SLOT_BYTES = 200, BLOCKS = SLOT_BYTES / 8, WORDS = SLOT_BYTES / 4,
    TICKS_US = 1320, SLOT_TIME = 1000 * TICKS_US, CYCLE = SLOTS * SLOT_TIME,
    CPU_BLOCK = 2 * (TICKS_US / 66), FPGA_BLOCK = 2 * (TICKS_US / 40),
    DMA_TIME = BLOCKS * FPGA_BLOCK,
    TX_AT = 3 * SLOT_TIME + TX_DMA_OFFSET_US * TICKS_US,
    BUS_AT = 4 * SLOT_TIME,
    RX_AT = 5 * SLOT_TIME + RX_DMA_OFFSET_US * TICKS_US
};
#define NEVER UINT64_MAX
_Static_assert(sizeof(int) == 4 && sizeof(uint64_t) == 8, "32-bit int required");
_Static_assert(TEST_CLUSTERS >= 1 && TEST_CLUSTERS <= UINT32_MAX, "invalid cluster count");
_Static_assert(TASK_PERIOD_US >= 3 && TASK_PERIOD_US <= UINT32_MAX, "task period must be 3..4294967295 us");
_Static_assert(STATE_CHANGE_TASKS >= 1 && STATE_CHANGE_TASKS <= UINT32_MAX, "invalid state interval");
_Static_assert(BATCH_MODE == 0 || BATCH_MODE == 1, "BATCH_MODE must be 0 or 1");
_Static_assert(TX_PHASE_NS >= 0 && RX_PHASE_NS >= 0 && TX_PHASE_NS <= UINT32_MAX &&
               RX_PHASE_NS <= UINT32_MAX && TX_WRITE_LIMIT >= 0, "invalid start time or limit");
_Static_assert(TX_DMA_OFFSET_US >= 0 && TX_DMA_OFFSET_US <= 998 &&
               RX_DMA_OFFSET_US >= 0 && RX_DMA_OFFSET_US <= 998, "DMA must finish inside its slot");

/* tag 只存在于仿真器，用于跟踪来源。它不占总线载荷，不参与分类。 */
typedef struct {
    uint64_t data[BLOCKS];
    uint64_t tag[BLOCKS];    /* 0 表示空，其他为 CPU 发送任务序号 + 1 */
} Frame;
_Static_assert(sizeof(((Frame *)0)->data) == SLOT_BYTES, "invalid payload");

typedef enum { TX_WRITE, BUS, RX_READ } Event;
typedef enum { FULL, FF, PARTIAL, MIXED, KINDS } Kind;
typedef struct {
    Tick time, end, cpu_wait, dma_wait;
    uint32_t cluster;
    unsigned slot, round;
    Event event;
    uint64_t index;
    int cut;                 /* -1 无争用，0..25 为搬运前 CPU 已完成块数 */
    Frame frame;
} Record;

typedef struct {
    char name[32];
    uint32_t clusters, change;
    Tick tx_period, rx_period, tx_start, rx_start;
    uint64_t limit;
} Config;

typedef struct {
    Config cfg;
    Record *rows;
    size_t used;
} Run;

typedef struct {
    Tick next, period, dma, free_at;
    uint64_t jobs, limit;
    unsigned block;
    Record *active;
    Frame ram, chip;
} Port;

static void clear_frame(Frame *f)
{
    memset(f->data, 0xff, sizeof f->data);
    memset(f->tag, 0, sizeof f->tag);
}

static void set_state(Frame *f, uint32_t value, uint64_t source)
{
    for (unsigned i = 0; i < BLOCKS; ++i) {
        f->data[i] = ((uint64_t)value << 32) | value;
        f->tag[i] = source;
    }
}

static Record *new_record(Run *r, Event event, Tick t, uint64_t index)
{
    Record *row = &r->rows[r->used++];
    row->time = row->end = t;
    row->event = event;
    row->index = index;
    row->cluster = (uint32_t)(t / CYCLE);
    row->slot = (unsigned)(t / SLOT_TIME % SLOTS);
    row->round = row->slot / NODES;
    row->cut = -1;
    return row;
}

/* 模拟一次 64 位访问。读清除与读取属于同一个不可分割的操作。 */
static void copy_block(Frame *dest, Frame *src, unsigned i, bool consume)
{
    dest->data[i] = src->data[i];
    dest->tag[i] = src->tag[i];
    if (consume) {
        src->data[i] = UINT64_MAX;
        src->tag[i] = 0;
    }
}

/* FPGA 请求先等正在进行的 CPU 块完成，随后独占该 RAM 连搬 25 块。
 * 在独占区间内没有其他观察者，故可一次执行，free_at 保留实际占用时间。 */
static void fpga_move(Port *p, bool transmit)
{
    Tick start = p->free_at > p->dma ? p->free_at : p->dma;
    for (unsigned i = 0; i < BLOCKS; ++i) {
        if (transmit) copy_block(&p->chip, &p->ram, i, true);
        else          copy_block(&p->ram, &p->chip, i, false);
    }
    p->free_at = start + DMA_TIME;
    p->dma += CYCLE;
}

static void cpu_step(Run *r, Port *p, Event event, Tick stop)
{
    const Tick t = p->next;
    if (!p->active) {
        p->active = new_record(r, event, t, p->jobs);
        if (event == TX_WRITE)
            set_state(&p->active->frame, (uint32_t)(p->jobs / r->cfg.change), p->jobs + 1);
        ++p->jobs;
    }
    Record *row = p->active;
    if (t < p->free_at) {  /* 正好遇到 FPGA 独占期，恢复时继续同一块 */
        row->cut = (int)p->block;
        row->cpu_wait = p->free_at - t;
        p->next = p->free_at;
        return;
    }
    if (event == TX_WRITE) copy_block(&p->ram, &row->frame, p->block, false);
    else                   copy_block(&row->frame, &p->ram, p->block, true);

    /* 当前原子块的结果先记入模型。下一个使用者必须等到 free_at。 */
    p->free_at = t + CPU_BLOCK;
    ++p->block;
    if (p->dma < p->free_at) {
        row->dma_wait = p->free_at - p->dma;
        row->cut = (int)p->block;
    }
    if (p->block < BLOCKS) {
        p->next = p->free_at;
    } else {
        row->end = p->free_at;
        p->next = row->time + p->period;
        if (p->next >= stop || (p->limit && p->jobs >= p->limit)) p->next = NEVER;
        p->active = NULL;
        p->block = 0;
    }
}

static uint64_t job_count(Tick first, Tick period, Tick stop, uint64_t limit)
{
    uint64_t n = first < stop ? 1 + (stop - first - 1) / period : 0;
    return limit && limit < n ? limit : n;
}

static Tick earlier(Tick a, Tick b) { return a < b ? a : b; }

static bool simulate(Run *r)
{
    const Config *c = &r->cfg;
    const Tick stop = (Tick)c->clusters * CYCLE;
    const uint64_t writes = job_count(c->tx_start, c->tx_period, stop, c->limit);
    const uint64_t reads = job_count(c->rx_start, c->rx_period, stop, 0);
    const uint64_t count = writes + reads + c->clusters;
    /* FF 预留为空值，不允许状态计数器走到此值。 */
    if ((writes && (writes - 1) / c->change >= UINT32_MAX) ||
        count > SIZE_MAX / sizeof(Record)) return false;
    r->rows = calloc((size_t)count, sizeof(Record));
    if (!r->rows) return false;
    r->used = 0;

    Port tx = {.next = writes ? c->tx_start : NEVER, .period = c->tx_period,
               .limit = c->limit, .dma = TX_AT};
    Port rx = {.next = reads ? c->rx_start : NEVER, .period = c->rx_period,
               .dma = RX_AT};
    clear_frame(&tx.ram);
    clear_frame(&tx.chip);
    clear_frame(&rx.ram);
    clear_frame(&rx.chip);

    /* 只调度 slot4 消息所需的事件，空闲 slot 由整数时间直接跨过。
     * 同一时刻：已启动的 64 位操作完成，FPGA 请求优先于新 CPU 块。 */
    Tick bus = BUS_AT;
    for (;;) {
        Tick t = earlier(earlier(tx.next, rx.next),
                         earlier(bus, earlier(tx.dma, rx.dma)));
        if (t >= stop && !tx.active && !rx.active) break;
        if (t == tx.dma) fpga_move(&tx, true);
        else if (t == rx.dma) fpga_move(&rx, false);
        else if (t == bus) {
            Record *row = new_record(r, BUS, t, t / CYCLE);
            row->frame = tx.chip;
            rx.chip = row->frame;
            bus += CYCLE;
        } else if (t == tx.next) cpu_step(r, &tx, TX_WRITE, stop);
        else cpu_step(r, &rx, RX_READ, stop);
    }
    return r->used == count;
}
